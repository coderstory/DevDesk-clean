// core/hotkey/global_hotkey_win.cpp
// Windows 实现：RegisterHotKey(NULL, id, mods, vk) 全局热键 + 专用泵线程。
//
// 模型（调研报告 B 节 + POC P2 实证）：NULL hWnd 的 WM_HOTKEY 投递到**注册
// 调用线程**的消息队列——因此全部 Win32 注册/注销/探测任务经自定义消息
//（WM_APP+1，任务指针）post 到泵线程执行（泵线程内调用 Register/Unregister，
// WM_HOTKEY 自然挂本线程队列），结果经 std::promise 回传调用线程：
//   · 泵线程 GetMessage 专泵 WM_HOTKEY（命中按 id 查表）→ 事件入线程安全队列
//   · drainPendingEvents 由宿主主循环每帧消费，回调跑主线程，泵线程绝不直调
//   · 注册/注销语义同步（等待泵线程确认），调用方无须关心线程归属
//   · 全部热键挂在泵线程 → 线程退出 = OS 自动注销全部（POC P1 实证）
//
// id 段 1..0x3FFF 内部维护；键空间→id 不暴露，外部只见 HotKey。
// MOD_NOREPEAT（F11 验收：按住不连发）注册时恒带。
//
// InputKey→VK 映射私有：显式 switch 覆盖设备输入常用键（字母/数字/F 键/
// 编辑键/方向键/小键盘/Space），其余（顶层字符键等语义依赖 shift 层，
// 全局热键场景由录制侧禁绑规则排除，PRD §5.3）返回 0 → 注册失败，天然兜底。
#include "core/hotkey/global_hotkey.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>  // std::atexit（泵线程退出兜底停泵，见 ensurePumpThread）
#include <deque>
#include <future>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

// InputKey 枚举值（core/input/input_types.h 内嵌 enum class，无稳定数值契约；
// 近端 = 本文件的映射表数字化，防两处漂移 —— 若枚举重排，编译期有对照即可）
#include "core/input/input_types.h"

namespace core::hotkey {
namespace {

// 泵线程任务（PostThreadMessageW 载荷；泵线程执行后 delete）
struct PumpTask {
    enum class Kind { Register, Unregister, Probe };
    Kind kind;
    int id = 0;                      // Register/Unregister 用
    uint32_t mods = 0;
    int vk = 0;
    std::promise<bool> result;       // 泵线程执行完 set
};

constexpr UINT kTaskMessage = WM_APP + 1;  // 自定义任务消息（泵线程队列）

struct RegisteredEntry {
    HotKey combo;
    HotKeyHandler handler;
};

std::mutex g_registryMutex;
std::map<int, RegisteredEntry> g_registry;  // hotkey id → 条目
int g_nextId = 1;                           // 1..0x3FFF 循环分配

// 事件队列：泵线程入队，主线程 drain 消费（互斥保护）。
std::mutex g_eventMutex;
std::deque<int> g_pendingIds;
// 占位注册（cb 为空）组合的本次触发清单：drain 时填入，takeTriggeredEvents 取走。
std::vector<HotKey> g_triggeredPlaceholder;

std::thread g_pumpThread;
bool g_pumpRunning = false;
bool g_pumpReady = false;
bool g_pumpExitStopArmed = false;  // 退出兜底 atexit 只注册一次（见 ensurePumpThread）
DWORD g_pumpThreadId = 0;  // 泵线程 Win 线程 id（任务消息投递目标）
std::mutex g_pumpLifeMutex;
std::condition_variable g_pumpCv;

// InputKey → VK 映射（私有，只覆盖全局热键合法键空间）。返回 0 = 不支持。
int virtualKeyForInputKey(int key) {
    switch (static_cast<InputKey>(key)) {
        case InputKey::Space: return VK_SPACE;
        case InputKey::Enter: return VK_RETURN;
        case InputKey::Tab: return VK_TAB;
        case InputKey::Backspace: return VK_BACK;
        case InputKey::Delete: return VK_DELETE;
        case InputKey::Insert: return VK_INSERT;
        case InputKey::Home: return VK_HOME;
        case InputKey::End: return VK_END;
        case InputKey::PageUp: return VK_PRIOR;
        case InputKey::PageDown: return VK_NEXT;
        case InputKey::Left: return VK_LEFT;
        case InputKey::Right: return VK_RIGHT;
        case InputKey::Up: return VK_UP;
        case InputKey::Down: return VK_DOWN;
        case InputKey::PrintScreen: return VK_SNAPSHOT;
        case InputKey::ScrollLock: return VK_SCROLL;
        case InputKey::Pause: return VK_PAUSE;
        case InputKey::CapsLock: return VK_CAPITAL;
        case InputKey::NumLock: return VK_NUMLOCK;
        // A..Z / Digit0..9：枚举段内连续（input_types.h 声明序），偏移到
        // ASCII 码即 VK（字母/数字 VK = 大写字符码）
        case InputKey::A ... InputKey::Z:
            return key - static_cast<int>(InputKey::A) + 'A';
        case InputKey::Digit0 ... InputKey::Digit9:
            return key - static_cast<int>(InputKey::Digit0) + '0';
        case InputKey::F1 ... InputKey::F12:
            return VK_F1 + (key - static_cast<int>(InputKey::F1));
        case InputKey::Numpad0 ... InputKey::Numpad9:
            return VK_NUMPAD0 + (key - static_cast<int>(InputKey::Numpad0));
        case InputKey::NumpadDecimal: return VK_DECIMAL;
        case InputKey::NumpadDivide: return VK_DIVIDE;
        case InputKey::NumpadMultiply: return VK_MULTIPLY;
        case InputKey::NumpadSubtract: return VK_SUBTRACT;
        case InputKey::NumpadAdd: return VK_ADD;
        case InputKey::NumpadEnter: return VK_RETURN;  // 与主回车同 VK
        default: return 0;
    }
}

uint32_t winModifiersFor(uint32_t modifiers) {
    uint32_t mods = 0;
    if (modifiers & HotKeyModControl) mods |= MOD_CONTROL;
    if (modifiers & HotKeyModAlt) mods |= MOD_ALT;
    if (modifiers & HotKeyModShift) mods |= MOD_SHIFT;
    if (modifiers & HotKeyModSuper) mods |= MOD_WIN;
    return mods;
}

void runPumpTask(PumpTask* task) {
    switch (task->kind) {
        case PumpTask::Kind::Register:
            task->result.set_value(
                RegisterHotKey(nullptr, task->id, task->mods,
                               static_cast<UINT>(task->vk)) != 0);
            break;
        case PumpTask::Kind::Unregister:
            UnregisterHotKey(nullptr, task->id);
            task->result.set_value(true);
            break;
        case PumpTask::Kind::Probe: {
            // 探测：泵线程注册 → 成功即可用 → 立即注销
            const BOOL ok = RegisterHotKey(nullptr, task->id, task->mods,
                                           static_cast<UINT>(task->vk));
            if (ok) UnregisterHotKey(nullptr, task->id);
            task->result.set_value(ok != 0);
            break;
        }
    }
    delete task;
}

// 泵线程主体：先 PeekMessage 创建本线程消息队列（PostThreadMessageW 前置），
// 再 GetMessage 专泵；WM_APP+1 = 任务（注册/注销/探测），WM_HOTKEY = 触发事件。
void pumpThreadMain() {
    g_pumpThreadId = GetCurrentThreadId();
    MSG seed{};
    PeekMessageW(&seed, nullptr, 0, 0, PM_NOREMOVE);  // 创建消息队列
    {
        std::lock_guard<std::mutex> lock(g_pumpLifeMutex);
        g_pumpReady = true;
    }
    g_pumpCv.notify_all();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == kTaskMessage && msg.wParam != 0) {
            runPumpTask(reinterpret_cast<PumpTask*>(msg.wParam));
        } else if (msg.message == WM_HOTKEY) {
            const int id = static_cast<int>(msg.wParam);
            std::lock_guard<std::mutex> lock(g_eventMutex);
            g_pendingIds.push_back(id);
        }
        // 其余消息不派发——本线程无窗口，无 UI 消息需要处理
    }
    {
        std::lock_guard<std::mutex> lock(g_pumpLifeMutex);
        g_pumpRunning = false;
    }
    g_pumpCv.notify_all();
}

bool pumpsEnabledAndReady() {
    std::lock_guard<std::mutex> lock(g_pumpLifeMutex);
    return g_pumpRunning && g_pumpReady;
}

// 确保泵线程在跑（首个任务前启动；等待队列就绪后才可 post 任务消息）。
void stopPumpThread();  // 定义在下方；atexit 退出兜底在此引用需前置声明

bool ensurePumpThread() {
    std::unique_lock<std::mutex> lock(g_pumpLifeMutex);
    if (g_pumpRunning) {
        return g_pumpReady;
    }
    // 退出兜底（DevDesk 139 根治）：atexit 与静态析构共用同一 LIFO 栈——本注册晚于
    // g_pumpThread（命名空间静态，main 前登记）的析构入栈，退出时必先于其析构执行；
    // 届时泵已停（join 或卡死 500ms 兜底 detach，皆非 joinable），线程对象析构不再
    // 触发 std::terminate。运行期停泵仍归 maybeStopPumpAfterUnregister，本钩子只兜
    // 「退出时仍活着」的泵。arm 与注册在 g_pumpLifeMutex 内完成，幂等。
    if (!g_pumpExitStopArmed) {
        g_pumpExitStopArmed = true;
        std::atexit(&stopPumpThread);
    }
    g_pumpThreadId = 0;
    g_pumpReady = false;
    g_pumpThread = std::thread(&pumpThreadMain);
    g_pumpRunning = true;
    const bool ready = g_pumpCv.wait_for(
        lock, std::chrono::milliseconds(2000),
        [&] { return g_pumpReady || !g_pumpRunning; });
    if (!ready || !g_pumpRunning) {
        // 启动失败兜底（不应发生）：detach 防 join 未启动线程
        if (g_pumpThread.joinable()) g_pumpThread.detach();
        g_pumpRunning = false;
        return false;
    }
    return true;
}

void stopPumpThread() {
    std::unique_lock<std::mutex> lock(g_pumpLifeMutex);
    if (!g_pumpRunning) return;
    // 投 WM_QUIT 终止 GetMessageW 阻塞（PostThreadMessageW 不需要窗口）
    if (g_pumpThreadId != 0) {
        PostThreadMessageW(g_pumpThreadId, WM_QUIT, 0, 0);
    }
    if (g_pumpCv.wait_for(lock, std::chrono::milliseconds(500),
                          [&] { return !g_pumpRunning; })) {
        g_pumpThread.join();
    } else {
        // 泵线程卡死兜底：detach，进程退出时 OS 回收注册表与线程
        g_pumpThread.detach();
        g_pumpRunning = false;
    }
    g_pumpThreadId = 0;
    g_pumpReady = false;
}

// 任务消息投递 + 同步等待结果（调用线程非泵线程时；泵线程内调用会死锁，
// 当前所有任务都来自宿主导线程/设置模块，无此场景）
bool postTaskAndWait(std::unique_ptr<PumpTask> task) {
    if (!ensurePumpThread()) return false;
    auto future = task->result.get_future();
    const DWORD tid = [&] {
        std::lock_guard<std::mutex> lock(g_pumpLifeMutex);
        return g_pumpThreadId;
    }();
    if (tid == 0) return false;
    if (!PostThreadMessageW(tid, kTaskMessage,
                            reinterpret_cast<WPARAM>(task.release()), 0)) {
        return false;
    }
    return future.get();
}

// 注销后注册表空的场景：停泵（泵线程退出 = OS 自动注销剩余热键）
void maybeStopPumpAfterUnregister() {
    std::lock_guard<std::mutex> lock(g_registryMutex);
    if (g_registry.empty()) {
        stopPumpThread();
    }
}

} // namespace

bool registerHotKey(const HotKey& hotkey, HotKeyHandler cb) {
    if (hotkey.key <= 0) return false;
    const int vk = virtualKeyForInputKey(hotkey.key);
    if (vk == 0) return false;
    const uint32_t mods = winModifiersFor(hotkey.modifiers);

    std::lock_guard<std::mutex> lock(g_registryMutex);
    // 同进程重复注册（同一组合已在表 = 本进程占用）→ false（应用内域冲突
    // 由 DevDesk 注册表先查，这里是 OS 域兜底）
    for (const auto& [id, entry] : g_registry) {
        if (entry.combo.key == hotkey.key &&
            entry.combo.modifiers == hotkey.modifiers) {
            return false;
        }
    }
    // 找空闲 id
    int id = g_nextId;
    while (g_registry.count(id) != 0) {
        ++id;
        if (id > 0x3FFF) id = 1;
        if (id == g_nextId) return false;  // 空间耗尽（不应发生）
    }
    g_nextId = id + 1 <= 0x3FFF ? id + 1 : 1;

    auto task = std::make_unique<PumpTask>();
    task->kind = PumpTask::Kind::Register;
    task->id = id;
    task->mods = mods;
    task->vk = vk;
    // 泵线程执行 RegisterHotKey（WM_HOTKEY 才挂泵线程队列）——先置注册表，
    // 失败回滚
    g_registry[id] = RegisteredEntry{hotkey, std::move(cb)};
    const bool ok = postTaskAndWait(std::move(task));
    if (!ok) {
        g_registry.erase(id);
        return false;
    }
    return true;
}

bool unregisterHotKey(const HotKey& hotkey) {
    int id = -1;
    {
        std::lock_guard<std::mutex> lock(g_registryMutex);
        for (const auto& [tid, entry] : g_registry) {
            if (entry.combo.key == hotkey.key &&
                entry.combo.modifiers == hotkey.modifiers) {
                id = tid;
                break;
            }
        }
        if (id >= 0) {
            g_registry.erase(id);
        }
    }
    if (id >= 0 && pumpsEnabledAndReady()) {
        auto task = std::make_unique<PumpTask>();
        task->kind = PumpTask::Kind::Unregister;
        task->id = id;
        (void)postTaskAndWait(std::move(task));  // 注销失败也清表（OS 兜底回收）
    }
    maybeStopPumpAfterUnregister();
    return true;  // 未注册 = 空操作（POC P1 实测：UnregisterHotKey 未注册返回
                  // 0 + 1419，属预期，不算失败）
}

bool isAvailable(const HotKey& hotkey) {
    if (hotkey.key <= 0) return false;
    const int vk = virtualKeyForInputKey(hotkey.key);
    if (vk == 0) return false;
    const uint32_t mods = winModifiersFor(hotkey.modifiers);
    auto task = std::make_unique<PumpTask>();
    task->kind = PumpTask::Kind::Probe;
    task->id = 0x7FFF;  // 探测用固定 id 避开注册表（用户热键 id 段外缘）
    task->mods = mods;
    task->vk = vk;
    return postTaskAndWait(std::move(task));
}

bool isPermissionGranted() {
    return true;  // Windows 无辅助功能权限概念
}

void drainPendingEvents() {
    std::deque<int> ids;
    {
        std::lock_guard<std::mutex> lock(g_eventMutex);
        ids.swap(g_pendingIds);
        g_triggeredPlaceholder.clear();
    }
    if (ids.empty()) return;
    for (const int id : ids) {
        HotKey combo;
        HotKeyHandler handler;
        {
            std::lock_guard<std::mutex> lock(g_registryMutex);
            const auto it = g_registry.find(id);
            if (it == g_registry.end()) continue;
            combo = it->second.combo;
            handler = it->second.handler;
        }
        if (handler) {
            handler(combo);
        } else {
            std::lock_guard<std::mutex> lock(g_eventMutex);
            g_triggeredPlaceholder.push_back(combo);
        }
    }
}

std::vector<HotKey> takeTriggeredEvents() {
    std::lock_guard<std::mutex> lock(g_eventMutex);
    std::vector<HotKey> out;
    out.swap(g_triggeredPlaceholder);
    return out;
}

} // namespace core::hotkey