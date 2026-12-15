// 多会话管理单测（need241 v2）：fake TerminalBackend 注入 fail/exit/wake 序列 +
// 多会话建/切/关路由语义。
#include "doctest.h"
#include "git_open_bridge.h"
#include "module_terminal/module_terminal.h"
#include "module_terminal/terminal_search.h"
#include "module_terminal/terminal_text_util.h"
#include "module_terminal/terminal_quit_guard.h"
#include "module_terminal/terminal_settings.h"
#include "module_terminal/terminal_session_controller.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>

namespace {

class FakeHandle : public platform::TerminalSessionHandle {
public:
    static int destroyedCount;
    static int terminatedTotal;  // 静态累计：实例析构后仍可断言
    ~FakeHandle() override { destroyedCount++; }
    int generation = 0;
    int exitCodeValue = 0;
    bool exitedValue = false;
    int writeCount = 0;
    int resizeCount = 0;
    int terminateCount = 0;
    platform::TerminalFrame nextFrame;
    platform::TerminalFrame frame_;
    int scrollbackN = 0;
    uint64_t scrollbackPushed = 0;
    // bundle 覆写：分离接口（scrollbackCount/totalPushed/poll）故意与 readSnapshot
    // 不一致，用来断言 controller 采信一致性 bundle 而不是分开读。
    int readSnapshotCalls = 0;
    bool overrideBundle = false;
    int bundleCount = 0;
    uint64_t bundlePushed = 0;
    bool overrideBundleFrame = false;
    platform::TerminalFrame bundleFrame;
    // bug#667：播种记录（seedDefaultColors / installHandle_ 消费断言）
    int defaultColorCalls = 0;
    uint32_t lastDefaultFg = 0;
    uint32_t lastDefaultBg = 0;
    bool lastDefaultIsDark = false;

    bool readSnapshot(platform::TerminalReadSnapshot& out) override {
        ++readSnapshotCalls;
        out.frame = overrideBundleFrame ? bundleFrame : nextFrame;
        out.scrollbackCount = overrideBundle ? bundleCount : scrollbackN;
        out.totalPushed = overrideBundle ? bundlePushed : scrollbackPushed;
        return true;
    }

    core::Result<void> write(const uint8_t*, int32_t, bool) override {
        writeCount++;
        return core::Result<void>::ok();
    }
    core::Result<void> resize(const platform::TerminalSize& size) override {
        resizeCount++;
        frame_.rows = size.rows;
        frame_.cols = size.cols;
        return core::Result<void>::ok();
    }
    // bug#667：OSC 10/11 动态默认色播种透传记录
    void setDefaultColors(uint32_t fgRGBA, uint32_t bgRGBA, bool isDark) override {
        defaultColorCalls++;
        lastDefaultFg = fgRGBA;
        lastDefaultBg = bgRGBA;
        lastDefaultIsDark = isDark;
    }

    void terminate() override {
        terminateCount++;
        terminatedTotal++;
    }
    bool exited(int32_t* code) override {
        *code = exitCodeValue;
        return exitedValue;
    }
    platform::TerminalFrame poll() override { return nextFrame; }
    int pendingGeneration() override { return generation; }
    int scrollbackCount() override { return scrollbackN; }
    uint64_t scrollbackTotalPushed() const override { return scrollbackPushed; }
    bool scrollbackLine(int, std::string&) override { return false; }
    bool selectionText(int, int, int, int, std::string&) override { return false; }
    uint32_t takeBells() override {
        const uint32_t out = pendingBells;
        pendingBells = 0;
        return out;
    }
    uint32_t pendingBells = 0;
    std::string reportedWorkDir;
    mutable int workingDirCalls = 0;
    std::string workingDirectory() const override {
        ++workingDirCalls;
        return reportedWorkDir;
    }
    std::string oscTitle;  // bug#599：OSC 0/2 上报标题（pollAll 采信口）
    std::string title() const override { return oscTitle; }
    // bug249 输出/退出唤醒缝：与平台后端同形状（reader 线程调一次 → 宿主出这一帧）
    std::function<void()> notify_;
    int notifyCalls = 0;
    void setOutputNotify(std::function<void()> notify) override { notify_ = std::move(notify); }
    bool supportsOutputNotify() const override { return true; }
    void emitOutput() {  // 模拟 reader 线程：新输出/子进程退出后唤醒一次
        notifyCalls++;
        if (notify_) notify_();
    }
};

class FakeBackend : public platform::TerminalBackend {
public:
    bool failSpawn = false;
    FakeHandle* last = nullptr;

    core::Result<std::unique_ptr<platform::TerminalSessionHandle>> spawn(
        const std::string&, const platform::TerminalSize&, const std::string&) override {
        if (failSpawn) {
            return core::Result<std::unique_ptr<platform::TerminalSessionHandle>>::fail(
                core::ErrorCode::Internal, "spawn 注入失败");
        }
        auto h = std::make_unique<FakeHandle>();
        last = h.get();
        return core::Result<std::unique_ptr<platform::TerminalSessionHandle>>::ok(
            std::move(h));
    }
    bool available() const override { return true; }
    const char* unavailableReason() const override { return ""; }
};

int FakeHandle::destroyedCount = 0;
int FakeHandle::terminatedTotal = 0;

} // namespace

REGISTER_TEST(controllerSessionLifecycle,
              "terminal controller: startSession→Running→exit→Exited(N)（单会话链路）", {
    FakeBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    DOCTEST_CHECK(c.empty());
    DOCTEST_CHECK(c.activeIndex() == -1);

    const int idx = c.startSession();
    DOCTEST_CHECK(idx == 0);
    DOCTEST_CHECK(c.activeIndex() == 0);
    DOCTEST_CHECK(c.at(0)->state == terminal::SessionState::Running);
    DOCTEST_CHECK(backend.last != nullptr);
    DOCTEST_CHECK(c.at(0)->titleNumber == 1);

    // generation 不变 → poll 不拉帧
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->frame.rows == 0);
    // generation 变化 → 拉帧
    backend.last->generation = 1;
    backend.last->nextFrame.rows = 10;
    backend.last->nextFrame.cols = 80;
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->frame.rows == 10);
    DOCTEST_CHECK(c.at(0)->frame.cols == 80);

    // 子进程退出 → Exited(N)
    backend.last->exitedValue = true;
    backend.last->exitCodeValue = 2;
    backend.last->generation = 2;
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->state == terminal::SessionState::Exited);
    DOCTEST_CHECK(c.at(0)->exitCode == 2);
    return true;
})

REGISTER_TEST(controllerFailThenStart,
              "terminal controller: spawn 失败会话 Failed 占位，后续会话不受牵连", {
    FakeBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    backend.failSpawn = true;
    const int bad = c.startSession();
    DOCTEST_CHECK(bad == 0); // 失败也占位（TAB 圆点红 + 覆盖卡错误详情）
    DOCTEST_CHECK(c.at(0)->state == terminal::SessionState::Failed);
    DOCTEST_CHECK(c.at(0)->error.find("注入失败") != std::string::npos);

    backend.failSpawn = false;
    const int good = c.startSession();
    DOCTEST_CHECK(good == 1);
    DOCTEST_CHECK(c.activeIndex() == 1);
    DOCTEST_CHECK(c.at(1)->state == terminal::SessionState::Running);
    DOCTEST_CHECK(c.at(1)->titleNumber == 2); // 序号递增不复用
    return true;
})

REGISTER_TEST(controllerMultiSession,
              "terminal controller: 多会话切换/关闭右邻优先/关末位空态/scrollback 按会话记忆", {
    FakeBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    c.startSession();
    c.startSession();
    c.startSession();
    DOCTEST_CHECK(c.count() == 3);
    DOCTEST_CHECK(c.activeIndex() == 2);

    // 每会话独立 scrollback 偏移记忆
    c.at(0)->scrollOffset = 5;
    c.at(1)->scrollOffset = 0;
    c.at(2)->scrollOffset = 3;
    c.setActive(0);
    c.setActive(1);
    c.setActive(2);
    DOCTEST_CHECK(c.at(0)->scrollOffset == 5);
    DOCTEST_CHECK(c.at(2)->scrollOffset == 3);

    // 写路由只达激活会话
    FakeHandle* h1 = backend.last;  // 会话 2 的句柄（startSession 顺序尾）
    c.setActive(1);
    c.writeToActive(reinterpret_cast<const uint8_t*>("ls"), 2);
    DOCTEST_CHECK(h1->writeCount == 0);

    // 关闭激活会话（idx1）→ 右邻（原 idx2）成为新激活
    FakeHandle* h2 = h1;
    c.closeSession(1);
    DOCTEST_CHECK(c.count() == 2);
    DOCTEST_CHECK(c.activeIndex() == 1);          // 右邻左移一位
    DOCTEST_CHECK(c.at(1)->titleNumber == 3);     // 原「终端 3」
    DOCTEST_CHECK(FakeHandle::terminatedTotal >= 1);

    // 关闭末位 → 激活左邻
    c.closeSession(1);
    DOCTEST_CHECK(c.count() == 1);
    DOCTEST_CHECK(c.activeIndex() == 0);

    // 关最后一个 → 空态
    const int destroyedBefore = FakeHandle::destroyedCount;
    c.closeSession(0);
    DOCTEST_CHECK(c.empty());
    DOCTEST_CHECK(c.activeIndex() == -1);
    DOCTEST_CHECK(FakeHandle::destroyedCount == destroyedBefore + 1);
    (void)h2;
    return true;
})

REGISTER_TEST(controllerCloseInactiveKeepsFocus,
              "terminal controller: 关非激活 TAB 不换焦点（左邻删=索引平移/右邻删=不动）"
              "+ setActive→write 正向路由", {
    FakeBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    c.startSession();
    FakeHandle* h0 = backend.last;
    c.startSession();
    FakeHandle* h1 = backend.last;
    c.startSession();
    FakeHandle* h2 = backend.last;
    DOCTEST_CHECK(c.activeIndex() == 2);

    // setActive(1) → write 正向路由：只达会话 1
    c.setActive(1);
    c.writeToActive(reinterpret_cast<const uint8_t*>("a"), 1);
    DOCTEST_CHECK(h1->writeCount == 1);
    DOCTEST_CHECK(h0->writeCount == 0);
    DOCTEST_CHECK(h2->writeCount == 0);

    // 关非激活左邻（idx0）：焦点会话不变，仅索引随删左移一位
    c.closeSession(0);
    DOCTEST_CHECK(c.count() == 2);
    DOCTEST_CHECK(c.activeIndex() == 0);
    DOCTEST_CHECK(c.at(0)->titleNumber == 2); // 焦点会话=原「终端 2」（h1）
    c.writeToActive(reinterpret_cast<const uint8_t*>("b"), 1);
    DOCTEST_CHECK(h1->writeCount == 2);       // 仍路由原会话 1
    DOCTEST_CHECK(h2->writeCount == 0);

    // 关非激活右邻（现 idx1）：焦点不动
    // 计数走静态累计：closeSession 已 reset handle → 上面的 h2 是悬垂指针，
    // 读它等于读已释放内存（曾在本机与 CI 上随机红/绿）。
    const int terminatedBefore = FakeHandle::terminatedTotal;
    c.closeSession(1);
    DOCTEST_CHECK(c.count() == 1);
    DOCTEST_CHECK(c.activeIndex() == 0);
    DOCTEST_CHECK(c.at(0)->titleNumber == 2);
    DOCTEST_CHECK(FakeHandle::terminatedTotal == terminatedBefore + 1);

    // 关激活末位 → 空态
    c.closeSession(0);
    DOCTEST_CHECK(c.empty());
    DOCTEST_CHECK(c.activeIndex() == -1);
    return true;
})

REGISTER_TEST(controllerRestartAndGuards,
              "terminal controller: restartSession 回 Running；无会话时写/resize 静默", {
    FakeBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);

    // 无会话：write/resize 静默丢弃
    c.writeToActive(reinterpret_cast<const uint8_t*>("x"), 1);
    c.resizeActive(24, 80);
    DOCTEST_CHECK(backend.last == nullptr);

    c.startSession();
    c.resizeActive(30, 100);
    DOCTEST_CHECK(backend.last->resizeCount == 1);
    DOCTEST_CHECK(backend.last->frame_.rows == 30);
    DOCTEST_CHECK(backend.last->frame_.cols == 100);

    // Exited → restart 回 Running（同会话序号不换）；P3-1：回滚偏移/余量随重启清零
    const int title = c.at(0)->titleNumber;
    c.at(0)->scrollOffset = 7;
    c.at(0)->scrollRemainder = 2.5f;
    backend.last->exitedValue = true;
    backend.last->exitCodeValue = 1;
    backend.last->generation = 9;
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->state == terminal::SessionState::Exited);
    c.restartSession(0);
    DOCTEST_CHECK(c.at(0)->state == terminal::SessionState::Running);
    DOCTEST_CHECK(c.at(0)->titleNumber == title);
    DOCTEST_CHECK(c.at(0)->scrollOffset == 0);
    DOCTEST_CHECK(c.at(0)->scrollRemainder == 0.0f);
    DOCTEST_CHECK(FakeHandle::terminatedTotal >= 1);
    return true;
})

#if defined(__APPLE__)
// F-07 失败注入（决策 8）：DEVDESK_TERMINAL_SHELL=/nonexistent → spawn 失败 → Failed
// 卡消息可达（真 mac 后端链路：env 注入 → resolveDefaultShell → 核心 PTYError）。
REGISTER_TEST(controllerMacSpawnInjection,
              "terminal controller: mac 真后端失败注入 env → Failed 消息可达", {
    ::setenv("DEVDESK_TERMINAL_SHELL", "/nonexistent", 1);
    FakeBackend realOwner;  // 占位满足编译面；真后端直接取单例
    terminal::SessionController c;
    c.setBackend(platform::terminalBackendMac());
    c.startSession();
    ::unsetenv("DEVDESK_TERMINAL_SHELL");
    DOCTEST_CHECK(c.at(0)->state == terminal::SessionState::Failed);
    DOCTEST_CHECK(!c.at(0)->error.empty());  // 消息非空即可达（原文含核心 PTYError 描述）
    c.closeSession(0);
    DOCTEST_CHECK(c.empty());
    return true;
})
#endif

// bug247（老板 2026-11-05：打开软件别默认创建终端）+ need#511（进页也不建）：
// onStart / onPageEnter 都不建会话，空态是进页默认第一印象；onStop 清空。
// 会话 spawn 失败也占位数 1（Failed 占位语义），故计数断言与机器可用性解耦。
REGISTER_TEST(moduleTerminalNoSessionAtStart,
              "terminal module: onStart/onPageEnter 都不建会话（bug247 + need#511）", {
    // 复审 P2：注入 fake backend——缺省构造即接平台真后端，进页会在 doctest
    // 里真实 spawn pwsh（ConPTY 进程泄漏 + 测试变慢）
    FakeBackend backend;
    terminal::TerminalModule m(&backend);
    DOCTEST_CHECK(m.sessionCount() == 0); // 未进页：0
    m.onStart();
    DOCTEST_CHECK(m.sessionCount() == 0); // 回归锚：开机不建
    m.onPageEnter();
    DOCTEST_CHECK(m.sessionCount() == 0); // need#511：进页也不建（空态可被看到）
    m.onPageEnter();
    DOCTEST_CHECK(m.sessionCount() == 0); // 幂等不建
    m.onStop();
    DOCTEST_CHECK(m.sessionCount() == 0);
    return true;
})

// bug#569：模块级 Ctrl+V 兜底——无焦点时 EUI pasteText 不派发（只送聚焦元素），
// 键经 main.cpp 全局键兜底落到 TerminalModule::onKeyEvent：必须消费（return
// true）且不向会话泄脏字节。doctest 环境无 GLFW 窗口 → clipboardText 读空 →
// 零写入；真剪贴板读写链（读剪贴板 → writePaste bracketed）由
// terminal_paste_probe 在真窗口里验证。两修饰位同置与 terminal_interaction_probe
// 同口径（win shortcut=control / mac shortcut=super）。
REGISTER_TEST(moduleCtrlVPasteFallbackConsumes,
              "terminal module: 无焦点 Ctrl+V 模块兜底消费、零字节、Release 不吃（bug#569）", {
    FakeBackend backend;
    terminal::TerminalModule m(&backend);
    m.controllerForTest().startSession();
    DOCTEST_CHECK(m.sessionCount() == 1);
    DOCTEST_CHECK(backend.last != nullptr);
    backend.last->writeCount = 0;
    eui::KeyEvent v;
    v.key = eui::InputKey::V;
    v.action = eui::KeyAction::Press;
    v.modifiers.control = true;
    v.modifiers.super = true;
    DOCTEST_CHECK(m.onKeyEvent(v));
    DOCTEST_CHECK(backend.last->writeCount == 0);  // 剪贴板读空：不写、不泄 \x16
    v.action = eui::KeyAction::Release;            // isDown 门：Release 不吃
    DOCTEST_CHECK(!m.onKeyEvent(v));
    // 非粘贴键保持原样透传（模块无 V 外新增分支回归锚）：
    eui::KeyEvent other = v;
    other.key = eui::InputKey::G;
    other.action = eui::KeyAction::Press;
    DOCTEST_CHECK(!m.onKeyEvent(other));
    return true;
})

// bug#599：标题比较跳过 emoji/符号类码点——CLI 状态符轮换（✳/✢、⏺、emoji、盲文进度、
// 箭头、变体选择符）不算变化；文字/数字/标点、零宽连接符与 CJK/假名/韩文变化照常算。
REGISTER_TEST(titleTextEqualSkipsStatusGlyphs,
              "terminal text util: 标题比较跳过 emoji/符号类码点（bug#599）", {
    DOCTEST_CHECK(terminal::titleTextEqual("\xE2\x9C\xB3 Task A", "\xE2\x9C\xA2 Task A"));
    DOCTEST_CHECK(terminal::titleTextEqual("\xE2\x8F\xBA Task A", "\xE2\x9C\xB3 Task A"));
    DOCTEST_CHECK(terminal::titleTextEqual("build \xF0\x9F\x9A\x80", "build \xF0\x9F\x94\xA5"));
    DOCTEST_CHECK(terminal::titleTextEqual("\xE2\xA0\x8B 12%", "\xE2\xA0\x99 12%"));
    DOCTEST_CHECK(!terminal::titleTextEqual("a\xE2\x80\x8D" "b", "ab"));       // ZWJ 属文字，不跳
    DOCTEST_CHECK(terminal::titleTextEqual("x\u2764\xEF\xB8\x8F", "x"));         // VS16
    DOCTEST_CHECK(terminal::titleTextEqual("\xE2\x86\x92" "go", "go"));      // 箭头
    DOCTEST_CHECK(terminal::titleTextEqual("\xF0\x9F\x9A\x80", "\xE2\x9C\xB3")); // 都只剩状态符
    DOCTEST_CHECK(terminal::titleTextEqual("", ""));
    DOCTEST_CHECK(!terminal::titleTextEqual("\xE2\x9C\xB3 Task A", "\xE2\x9C\xB3 Task B"));
    DOCTEST_CHECK(!terminal::titleTextEqual("12%", "13%"));
    DOCTEST_CHECK(!terminal::titleTextEqual("", "x"));
    DOCTEST_CHECK(!terminal::titleTextEqual("\xE7\xBB\x88\xE7\xAB\xAF", "\xE7\xBB\x88\xE7\xAB\xAF "));
    DOCTEST_CHECK(!terminal::titleTextEqual("\xE3\x81\x82", "\xE3\x81\x84"));            // あ/い
    DOCTEST_CHECK(!terminal::titleTextEqual("\xED\x95\x9C\xEA\xB8\x80", "\xED\x95\x9C\xEA\xB8\x80\xEC\x96\xB4"));
    // 截断的尾字节不是合法序列：按原字节参与比较（不越界读）
    DOCTEST_CHECK(!terminal::titleTextEqual("a\xE2\x9C", "a\xE2\x9D"));
    DOCTEST_CHECK(terminal::titleTextEqual("a\xE2\x9C", "a\xE2\x9C"));
    return true;
})

// bug#599：OSC 标题纯状态符轮换不采纳——tab 文本不闪、测宽不随字形回退漂移、整栏 tab
// 不平移；文字变化照常生效并推进改名代数（页标题缓存失效信号）。
REGISTER_TEST(oscTitleGlyphOnlyChangeIgnored,
              "terminal controller: OSC 标题纯符号轮换不刷新、文字变化照常（bug#599）", {
    FakeBackend backend;
    terminal::TerminalModule m(&backend);
    auto& c = m.controllerForTest();
    c.startSession();
    DOCTEST_CHECK(backend.last != nullptr);
    if (backend.last == nullptr) return false;
    FakeHandle* h = backend.last;
    const int rev0 = c.titleRevision();
    h->oscTitle = "\xE2\x9C\xB3 Task A"; // ✳ Task A
    ++h->generation;
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->oscTitle == h->oscTitle);
    DOCTEST_CHECK(c.titleRevision() == rev0 + 1);
    h->oscTitle = "\xE2\x9C\xA2 Task A"; // ✢ Task A：仅状态符轮换
    ++h->generation;
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->oscTitle == "\xE2\x9C\xB3 Task A");
    DOCTEST_CHECK(c.titleRevision() == rev0 + 1);
    h->oscTitle = "\xE2\x9C\xA2 Task B"; // 文字变了
    ++h->generation;
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->oscTitle == h->oscTitle);
    DOCTEST_CHECK(c.titleRevision() == rev0 + 2);
    return true;
})

// bug249/bug305（2026-11-18）：出帧策略。有 Running 会话之前用常驻 onFrame 泵兜底
// （EUI 契约 onFrame 每帧置 composeRequested → 空闲也 60fps 空转）；平台提供输出通知
// 路径后必须按需出帧（泵不挂）。无 Running 会话（含 exit 收割后）零帧。
REGISTER_TEST(terminalFramePumpPolicy,
              "terminal frames: 有输出通知路径不挂常驻泵；无 Running 会话零帧（bug249/305）", {
    DOCTEST_CHECK(terminal::needsFramePump(false, false) == false); // 空态零帧
    DOCTEST_CHECK(terminal::needsFramePump(false, true) == false);  // 空态零帧（有通知）
    DOCTEST_CHECK(terminal::needsFramePump(true, false) == true);   // 无通知路径→兜底泵
    DOCTEST_CHECK(terminal::needsFramePump(true, true) == false);   // 按需出帧：泵必须不挂
    return true;
})

// 唤醒链路：reader 输出/退出 → 唤醒出口（生产=core::platform::requestUiUpdate）；
// idle 反复 pollAll 不请求帧（空闲零出帧）；退出收割后 state=Exited 且无 Running。
REGISTER_TEST(controllerOutputWakeExit,
              "terminal controller: 输出/退出唤醒一次；idle 零请求；exit 后无 Running", {
    FakeBackend backend;
    terminal::SessionController c;
    int wakes = 0;
    c.setBackend(&backend);
    c.setOutputWake([&wakes] { wakes++; });
    c.startSession();
    DOCTEST_CHECK(c.outputNotifyAvailable());
    // idle（会话 Running、后端无新输出）：反复 pollAll 不产生任何帧请求
    for (int i = 0; i < 5; i++) c.pollAll();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    c.pollAll();
    DOCTEST_CHECK(wakes == 0);
    // reader 产出新输出：每批一次唤醒，消费（pollAll）后不续帧
    backend.last->emitOutput();
    DOCTEST_CHECK(wakes == 1);
    c.pollAll();
    DOCTEST_CHECK(wakes == 1);
    DOCTEST_CHECK(backend.last->notifyCalls == 1);
    // 子进程退出：后端 exited + 唤醒一次 → pollAll 迁移 Exited → 无 Running → 无泵
    backend.last->exitedValue = true;
    backend.last->emitOutput();
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->state == terminal::SessionState::Exited);
    bool anyRunning = false;
    for (int i = 0; i < c.count(); i++) {
        if (c.at(i)->state == terminal::SessionState::Running) anyRunning = true;
    }
    DOCTEST_CHECK(anyRunning == false);
    DOCTEST_CHECK(terminal::needsFramePump(anyRunning, c.outputNotifyAvailable()) == false);
    DOCTEST_CHECK(terminal::needsIdleTick(anyRunning, c.outputNotifyAvailable()) == false);
    return true;
})

// bug305/306（2026-11-18）：Running 期间的低频自唤醒（有通知路径时）。它是「光标闪烁
// 相位」与「子进程退出巡检」的唯一帧源（ConPTY 退出不断管道，pollAll 靠这一帧发现退
// 出），且必须 ≤2fps——不得回到 60fps 常驻出帧（bug249 验收口径）。
REGISTER_TEST(terminalIdleTickPolicy,
              "terminal frames: Running+通知路径挂低频自唤醒（≤2fps），退出后零帧（bug305/306）",
              {
    DOCTEST_CHECK(terminal::needsIdleTick(false, true) == false);  // 空态/退出后零帧
    DOCTEST_CHECK(terminal::needsIdleTick(false, false) == false); // 空态零帧
    DOCTEST_CHECK(terminal::needsIdleTick(true, true) == true);    // 通知路径→低频帧
    DOCTEST_CHECK(terminal::needsIdleTick(true, false) == false);  // 无通知路径走常驻泵
    // 帧率硬上限：≤2fps（1000/550 ≈ 1.8 帧/s；60fps 的 16ms 档必须不成立）
    DOCTEST_CHECK(terminal::kIdleFrameTickMs >= 500);
    DOCTEST_CHECK(terminal::kIdleFrameTickMs <= 1000);
    // 两路永不并存：Running 时必有（且只有）一路帧源，否则闪烁/退出巡检断供
    DOCTEST_CHECK(!(terminal::needsFramePump(true, true) && terminal::needsIdleTick(true, true)));
    DOCTEST_CHECK((terminal::needsFramePump(true, false) || terminal::needsIdleTick(true, false)) ==
                  true);
    return true;
})

// ── 池#365：终端历史搜索纯函数 ─────────────────────────────────────────
namespace {
// ASCII 行 → cells 网格（行间按最长行补空格对齐，防 cols 越行读越界）
platform::TerminalFrame frameFromLines(const std::vector<std::string>& lines) {
    platform::TerminalFrame f;
    size_t cols = 0;
    for (const auto& l : lines) cols = std::max(cols, l.size());
    f.rows = static_cast<int>(lines.size());
    f.cols = static_cast<int>(cols);
    for (const auto& l : lines) {
        for (size_t i = 0; i < cols; ++i) {
            platform::TerminalCell c;
            c.cp = i < l.size() ? static_cast<uint32_t>(
                                      static_cast<unsigned char>(l[i]))
                                : static_cast<uint32_t>(' ');
            f.cells.push_back(c);
        }
    }
    return f;
}
} // namespace

REGISTER_TEST(terminalSearchCollectMatches,
              "terminal search: collectMatchLines 历史行+屏上行/大小写不敏感/空查询（池#365）",
              {
    using terminal::collectMatchLines;
    const std::vector<std::string> sb = {"hello world", "foo bar", "Hello again"};
    auto scrollbackLine = [&sb](int idx, std::string& out) {
        if (idx < 0 || idx >= static_cast<int>(sb.size())) return false;
        out = sb[static_cast<size_t>(idx)];
        return true;
    };
    const platform::TerminalFrame frame =
        frameFromLines({"tail line", "FOO tail"});
    const int sbCount = 3;
    const int total = sbCount + 2;  // 全局行号空间：0..2 历史 + 3..4 屏上

    // 历史行 + 大小写不敏感（hello / Hello 同命中）
    auto m1 = collectMatchLines("hello", total, sbCount, scrollbackLine, frame);
    DOCTEST_REQUIRE(m1.size() == 2);
    DOCTEST_CHECK(m1[0] == 0 && m1[1] == 2);
    // 历史小写 / 屏上大写同命中
    auto m2 = collectMatchLines("foo", total, sbCount, scrollbackLine, frame);
    DOCTEST_REQUIRE(m2.size() == 2);
    DOCTEST_CHECK(m2[0] == 1 && m2[1] == 4);
    // 屏上行内容来自 frame cells（rowSliceText 拼串）
    auto m3 = collectMatchLines("tail", total, sbCount, scrollbackLine, frame);
    DOCTEST_REQUIRE(m3.size() == 2);
    DOCTEST_CHECK(m3[0] == 3 && m3[1] == 4);
    // 空查询 / 无命中 → 空
    DOCTEST_CHECK(collectMatchLines("", total, sbCount, scrollbackLine, frame).empty());
    DOCTEST_CHECK(collectMatchLines("zzz", total, sbCount, scrollbackLine, frame).empty());
    // 历史行取不到（false）→ 空串参与，不中断整表扫描
    auto none = [](int, std::string&) { return false; };
    DOCTEST_CHECK(
        collectMatchLines("foo", 3, 3, none, platform::TerminalFrame{}).empty());
    return true;
})

REGISTER_TEST(terminalSearchScrollCenter,
              "terminal search: scrollOffsetToCenter 居中跳转与两端钳制（池#365）", {
    using terminal::scrollOffsetToCenter;
    // 100 行总量、视口 10 行、maxOffset=90：命中 50 → 顶行 45 → 偏移 45（居中）
    DOCTEST_CHECK_EQ(scrollOffsetToCenter(50, 100, 10, 90), 45);
    // 底部命中 → 负偏移钳 0（贴底）
    DOCTEST_CHECK_EQ(scrollOffsetToCenter(99, 100, 10, 90), 0);
    // 顶部命中 → 钳 maxOffset（滚到最老）
    DOCTEST_CHECK_EQ(scrollOffsetToCenter(0, 100, 10, 90), 90);
    // 无溢出（视口 ≥ 总量）→ 恒 0
    DOCTEST_CHECK_EQ(scrollOffsetToCenter(3, 5, 10, 0), 0);
    return true;
})

// ── bug406：后台建会话（进页帧不被 ConPTY 创建阻塞）───────────────────
namespace {
// spawn 可被闸门挂起的后端：用于断言 onPageEnter / startSessionAsync 在 spawn 完成前
// 返回（同步实现在此必挂死，即测试自身的红灯）。
class GateBackend : public platform::TerminalBackend {
public:
    // 闸门放在可用性检查（spawn 之前的最后可取消点）：closeSession 置取消旗后放行，
    // worker 在 spawnHandle_ 内看到旗子就整单丢弃——才能断言「关闭后零 spawn」。
    mutable std::mutex mu;
    mutable std::condition_variable cv;
    bool open = false;  // true=放行
    std::atomic<int> spawns{0};

    core::Result<std::unique_ptr<platform::TerminalSessionHandle>> spawn(
        const std::string&, const platform::TerminalSize&, const std::string&) override {
        spawns.fetch_add(1);
        std::unique_ptr<platform::TerminalSessionHandle> h(new FakeHandle());
        return core::Result<std::unique_ptr<platform::TerminalSessionHandle>>::ok(std::move(h));
    }
    void release() {
        {
            std::lock_guard<std::mutex> lock(mu);
            open = true;
        }
        cv.notify_all();
    }
    bool available() const override {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait(lock, [this] { return open; });
        return true;
    }
    const char* unavailableReason() const override { return ""; }
};

// UI 线程等价循环：生产由 compose → pollAll 收割；测试手动驱动（上限防挂死）
void waitSettled(terminal::SessionController& c, int index) {
    for (int i = 0; i < 400; i++) {
        c.pollAll();
        const terminal::Session* s = c.at(index);
        if (s != nullptr && s->state != terminal::SessionState::Starting) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}
} // namespace

// bug406（池#406，实测进页 14.4ms）：建会话不能同步等 spawn。need#511 后 onPageEnter
// 完全不建会话，异步语义的守卫点移到显式新建（startSessionAsync）：骨架态 = 会话已
// 占位（Starting，页面出「正在启动终端…」）+ 句柄未接入；就绪后同帧接网格。
REGISTER_TEST(moduleTerminalEnterAsyncNonBlocking,
              "terminal module: 异步建会话不等 spawn（Starting 骨架）；后台就绪转 Running（bug406）", 
              {
    GateBackend backend;
    terminal::TerminalModule m(&backend);
    m.onPageEnter(); // need#511：进页不建会话（原同步实现会在此行挂死）
    auto& c = m.controllerForTest();
    DOCTEST_CHECK(m.sessionCount() == 0);
    c.startSessionAsync(); // 显式新建 = 工具栏「＋」/ 空态主按钮同一条异步通道
    DOCTEST_CHECK(m.sessionCount() == 1);  // 占位即计数（骨架可渲染）
    DOCTEST_CHECK(c.at(0)->titleNumber == 1);
    DOCTEST_CHECK(c.at(0)->state == terminal::SessionState::Starting);
    DOCTEST_CHECK(c.at(0)->handle == nullptr); // 句柄尚未接入（同步路径的根本差异）
    DOCTEST_CHECK(c.at(0)->error.empty());

    backend.release();
    waitSettled(c, 0);
    DOCTEST_CHECK(c.at(0)->state == terminal::SessionState::Running);
    DOCTEST_CHECK(c.at(0)->handle != nullptr);

    // 幂等锚：进页不因已有会话而增删（会话生命周期只由显式新建/关闭驱动）
    m.onPageEnter();
    DOCTEST_CHECK(m.sessionCount() == 1);
    m.onStop();
    DOCTEST_CHECK(m.sessionCount() == 0);
    return true;
})

// 失败必须可见（不静默）：后台 spawn 失败 → Failed 态 + error 文案（走既有覆盖卡）
REGISTER_TEST(moduleTerminalEnterAsyncFailVisible,
              "terminal module: 后台建会话失败 → Failed 带错误文案（不静默，bug406）", {
    FakeBackend backend;
    backend.failSpawn = true;
    terminal::TerminalModule m(&backend);
    m.onPageEnter();
    auto& c = m.controllerForTest();
    c.startSessionAsync(); // need#511：显式新建（进页不再建）
    DOCTEST_CHECK(c.at(0)->state == terminal::SessionState::Starting); // 先骨架
    waitSettled(c, 0);
    DOCTEST_CHECK(c.at(0)->state == terminal::SessionState::Failed);
    DOCTEST_CHECK(c.at(0)->error.find("注入失败") != std::string::npos);
    DOCTEST_CHECK(c.at(0)->handle == nullptr);
    return true;
})

// 建会话期间被关闭：后台结果丢弃、句柄不接入（不留孤儿进程，不因索引平移错位）
REGISTER_TEST(controllerAsyncCloseDropsResult,
              "terminal controller: 建会话中途关闭 → 后台结果丢弃（bug406）", {
    GateBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    c.startSessionAsync();
    DOCTEST_CHECK(c.at(0)->state == terminal::SessionState::Starting);
    c.closeSession(0);
    DOCTEST_CHECK(c.empty());

    backend.release();
    // 行为契约：关闭 Starting 会话后 worker 不再 spawn——请求仍在队列则已被摘除，
    // 已出队则在 spawn 前的取消检查处丢弃。两条路径都不会拉起子进程。
    DOCTEST_CHECK(backend.spawns.load() == 0);
    c.pollAll(); // 收割：无同位会话 → 丢弃（不崩）
    DOCTEST_CHECK(c.empty());
    DOCTEST_CHECK(c.activeIndex() == -1);
    return true;
})

// Starting 必须有帧源：否则后台结果只能在用户下一次交互时才被收割（失败态不可见）；
// 且只能走低频档，不能把常驻 60fps 泵拉回来
REGISTER_TEST(terminalStartingKeepsFrameFlow,
              "terminal frames: Starting 进低频帧档、不进常驻泵档（bug406）", {
    // 仅 Starting：通知能力未知也要有帧（worker 唤醒是主路，低频帧兜底）
    DOCTEST_CHECK(terminal::needsStartingFrameTick(true, false, false) == true);
    DOCTEST_CHECK(terminal::needsStartingFrameTick(true, false, true) == true);
    // Starting + Running：沿用原文口径（有通知→低频帧；无通知→常驻泵兜底）
    DOCTEST_CHECK(terminal::needsStartingFrameTick(true, true, true) == true);
    // 无 Starting 时口径不变：无 Running → 零帧（空闲/收起零出帧不动）
    DOCTEST_CHECK(terminal::needsStartingFrameTick(false, false, true) == false);
    DOCTEST_CHECK(terminal::needsStartingFrameTick(false, false, false) == false);
    DOCTEST_CHECK(terminal::needsStartingFrameTick(false, true, true) == true);
    return true;
})

REGISTER_TEST(terminalSearchMatchColumns,
              "terminal search: 子串命中列区间（ASCII 多命中 / 大小写 / CJK 宽字 / 无命中）", {
    using terminal::findMatchColumns;
    // ASCII：两处命中，列区间升序
    auto ascii = findMatchColumns("abc ABC xabc", "abc");
    DOCTEST_CHECK_EQ(ascii.size(), 3u);
    if (ascii.size() == 3u) {
        DOCTEST_CHECK_EQ(ascii[0].colBegin, 0);
        DOCTEST_CHECK_EQ(ascii[0].colEnd, 3);
        DOCTEST_CHECK_EQ(ascii[1].colBegin, 4);
        DOCTEST_CHECK_EQ(ascii[1].colEnd, 7);
        DOCTEST_CHECK_EQ(ascii[2].colBegin, 9);
        DOCTEST_CHECK_EQ(ascii[2].colEnd, 12);
    }
    // CJK：宽字按 2 列计——"杭州" 占 4 列
    auto cjk = findMatchColumns("x杭州杭州", "杭州");
    DOCTEST_CHECK_EQ(cjk.size(), 2u);
    if (cjk.size() == 2u) {
        DOCTEST_CHECK_EQ(cjk[0].colBegin, 1);
        DOCTEST_CHECK_EQ(cjk[0].colEnd, 5);
        DOCTEST_CHECK_EQ(cjk[1].colBegin, 5);
        DOCTEST_CHECK_EQ(cjk[1].colEnd, 9);
    }
    // 正则按字符匹配：CJK 宽字不能被 "." 拆成半个字形
    auto cjkRegex = findMatchColumns("x杭州杭州", "杭.", false, true);
    DOCTEST_CHECK_EQ(cjkRegex.size(), 2u);
    if (cjkRegex.size() == 2u) {
        DOCTEST_CHECK_EQ(cjkRegex[0].colBegin, 1);
        DOCTEST_CHECK_EQ(cjkRegex[0].colEnd, 5);
        DOCTEST_CHECK_EQ(cjkRegex[1].colBegin, 5);
        DOCTEST_CHECK_EQ(cjkRegex[1].colEnd, 9);
    }
    auto dotCjk = findMatchColumns("杭州", ".", false, true);
    DOCTEST_CHECK_EQ(dotCjk.size(), 2u);
    if (dotCjk.size() == 2u) {
        DOCTEST_CHECK_EQ(dotCjk[0].colBegin, 0);
        DOCTEST_CHECK_EQ(dotCjk[0].colEnd, 2);
        DOCTEST_CHECK_EQ(dotCjk[1].colBegin, 2);
        DOCTEST_CHECK_EQ(dotCjk[1].colEnd, 4);
    }
    auto digits = findMatchColumns("ab12cd", "\\d+", false, true);
    DOCTEST_CHECK_EQ(digits.size(), 1u);
    if (digits.size() == 1u) {
        DOCTEST_CHECK_EQ(digits[0].colBegin, 2);
        DOCTEST_CHECK_EQ(digits[0].colEnd, 4);
    }
    // 非法正则回退子串（不抛、仍能命中）
    auto invalid = findMatchColumns("a(b", "a(b", false, true);
    DOCTEST_CHECK_EQ(invalid.size(), 1u);
    if (invalid.size() == 1u) {
        DOCTEST_CHECK_EQ(invalid[0].colBegin, 0);
        DOCTEST_CHECK_EQ(invalid[0].colEnd, 3);
    }
    // 空查询 / 无命中 / 查询比行还长
    DOCTEST_CHECK_TRUE(findMatchColumns("abc", "").empty());
    DOCTEST_CHECK_TRUE(findMatchColumns("abc", "zzz").empty());
    DOCTEST_CHECK_TRUE(findMatchColumns("ab", "abc").empty());
    return true;
})

REGISTER_TEST(terminalTextWordBounds,
              "terminal text util: 双击选词列区间（ASCII 词/CJK/标点/空白）", {
    using terminal::textDisplayColumns;
    using terminal::wordBoundsAt;
    // "foo bar(x)"：foo=0..3、bar=4..7、(=7
    auto w1 = wordBoundsAt("foo bar(x)", 1);
    DOCTEST_CHECK_EQ(w1.first, 0);
    DOCTEST_CHECK_EQ(w1.second, 3);
    auto w2 = wordBoundsAt("foo bar(x)", 5);
    DOCTEST_CHECK_EQ(w2.first, 4);
    DOCTEST_CHECK_EQ(w2.second, 7);
    // 标点处按单列
    auto w3 = wordBoundsAt("foo bar(x)", 7);
    DOCTEST_CHECK_EQ(w3.first, 7);
    DOCTEST_CHECK_EQ(w3.second, 8);
    // CJK：宽字每字 2 列，"杭州" = 0..4；第二列落在同一字
    DOCTEST_CHECK_EQ(textDisplayColumns("杭x"), 3);
    auto w4 = wordBoundsAt("杭州 x", 2);
    DOCTEST_CHECK_EQ(w4.first, 0);
    DOCTEST_CHECK_EQ(w4.second, 4);
    auto w5 = wordBoundsAt("杭州 x", 5);
    DOCTEST_CHECK_EQ(w5.first, 5);
    DOCTEST_CHECK_EQ(w5.second, 6);
    // 空串/越界
    auto w6 = wordBoundsAt("", 3);
    DOCTEST_CHECK_EQ(w6.first, 3);
    DOCTEST_CHECK_EQ(w6.second, 4);
    return true;
})

REGISTER_TEST(terminalQuitConfirmDecision,
              "terminal quit guard: 只有 Running 会话需要关闭/退出确认", {
    using terminal::stateNeedsCloseConfirm;
    DOCTEST_CHECK_TRUE(stateNeedsCloseConfirm(terminal::SessionState::Running));
    DOCTEST_CHECK_FALSE(stateNeedsCloseConfirm(terminal::SessionState::Idle));
    DOCTEST_CHECK_FALSE(stateNeedsCloseConfirm(terminal::SessionState::Starting));
    DOCTEST_CHECK_FALSE(stateNeedsCloseConfirm(terminal::SessionState::Exited));
    DOCTEST_CHECK_FALSE(stateNeedsCloseConfirm(terminal::SessionState::Failed));
    return true;
})

REGISTER_TEST(terminalMoveSessionReorder,
              "terminal controller: 标签拖拽排序——会话跟随、activeIndex 重映射", {
    FakeBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    const int a = c.startSession();
    const int b = c.startSession();
    const int d = c.startSession();
    DOCTEST_CHECK_EQ(c.count(), 3);
    c.setActive(b); // 活动 = 中间那个
    // 把第一个拖到最后：a,c,d,b? 顺序 a(0) b(1) d(2) → move(0,2) ⇒ b d a
    c.moveSession(0, 2);
    DOCTEST_CHECK_EQ(c.count(), 3);
    // 活动会话对象仍是 b（原 index 1）→ 移动后 index 0
    DOCTEST_CHECK_EQ(c.activeIndex(), 0);
    DOCTEST_CHECK_TRUE(c.active() != nullptr);
    DOCTEST_CHECK_EQ(c.active()->titleNumber, 2);
    // 把活动会话拖到末尾：b d a → d a b，活动 index 2
    c.moveSession(0, 2);
    DOCTEST_CHECK_EQ(c.activeIndex(), 2);
    DOCTEST_CHECK_EQ(c.active()->titleNumber, 2);
    (void)a;
    (void)d;
    return true;
})


// bug512（老板 2026-11-29 报修）：关窗/退出确认的判据错在「shell 活着」而不是
// 「shell 之下有程序」。空提示符会话零负载也必须不拦（当前实现会拦 = 误报）。
// 注入面：句柄拿不到 pid（fake 默认 -1）时子孙查询 fail-open → 不拦。
REGISTER_TEST(terminalQuitGuardEmptySessionNoConfirm,
              "terminal quit guard: 空会话不需要关窗确认（shell 自己活着不算，bug512）", {
    FakeBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    const int idx = c.startSession();
    DOCTEST_REQUIRE(idx == 0);
    DOCTEST_CHECK(c.at(idx)->state == terminal::SessionState::Running); // shell 已起来
    DOCTEST_CHECK_FALSE(terminal::anyRunningSession(c)); // 零负载 → 不该拦
    return true;
})

#if defined(__APPLE__)
// 真后端链路根因实证（与 controllerMacSpawnInjection 同款真 mac backend）：
// zsh 空提示符（shell 无后代）不拦；`sleep 30` 前台子进程出现后才拦。
// CI ASan/Debug 档首跑即红 [42ms]（2026-12-04 run 47258991013，42ms=死于写命令前
// 的早退）：spawn 就位与空提示符就位两处对慢环境敏感——shell 启动期的瞬态子进程
// 在 ASan 慢机上活得更久，首查即撞上就误报忙。修法与下文 busy 轮询同款 ≤3s 有界
// 等待，原断言语义不变（空档不拦 / 有真子进程才拦）。
REGISTER_TEST(terminalQuitGuardBusyChildConfirm,
              "terminal quit guard: shell 之下有子进程才需要关窗确认（bug512）", {
    terminal::SessionController c;
    c.setBackend(platform::terminalBackendMac());
    const int idx = c.startSession();
    DOCTEST_REQUIRE(idx == 0);
    bool running = false;
    for (int i = 0; i < 120 && !running; ++i) {  // ≤3s 有界等 spawn 就位（慢机窗口）
        c.pollAll();
        running = c.at(idx)->state == terminal::SessionState::Running;
        if (!running) std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    DOCTEST_REQUIRE_MESSAGE(running,
                            "shell 3s 内未到 Running：spawn 链路问题（非判据回归）");
    bool idle = false;
    for (int i = 0; i < 120 && !idle; ++i) {  // ≤3s 有界等空提示符就位（瞬态子进程退场）
        c.pollAll();
        idle = !terminal::anyRunningSession(c);
        if (!idle) std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    DOCTEST_CHECK_MESSAGE(idle,
                          "shell 就位 3s 后仍判忙：空提示符误报（瞬态子进程未退或误判）");
    const std::string cmd = "sleep 30\n";
    c.writeToActive(reinterpret_cast<const uint8_t*>(cmd.data()),
                    static_cast<int32_t>(cmd.size()));
    bool busy = false;
    for (int i = 0; i < 120 && !busy; ++i) { // ≤3s 有界等子进程出现
        c.pollAll();
        busy = terminal::anyRunningSession(c);
        if (!busy) std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    DOCTEST_CHECK_MESSAGE(busy, "起 sleep 30 后仍判无子进程：子孙查询未生效");
    c.closeSession(idx);
    return true;
})
#endif

REGISTER_TEST(terminalBellBadge,
              "terminal controller: 后台 bell 累计并在切到该会话时清零（M2 Task 6）", {
    FakeBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    const int a = c.startSession();
    const int b = c.startSession();
    c.setActive(a);
    backend.last->pendingBells = 2; // 模拟两次响铃
    c.pollAll();
    DOCTEST_CHECK_EQ(c.at(b)->bells, 2u);
    DOCTEST_CHECK_EQ(c.at(a)->bells, 0u);
    c.setActive(b); // 查看即清
    DOCTEST_CHECK_EQ(c.at(b)->bells, 0u);
    return true;
})

REGISTER_TEST(terminalWorkingDirectoryTracking,
              "terminal controller: 当前目录优先取后端实时上报，无上报回落启动目录", {
    FakeBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    // 用仓库当前真实存在的目录避免 workDirUsableForSpawn 拦截
    const std::string startDir = ".";
    c.setNewSessionOptions("", startDir, 1000);
    const int idx = c.startSession();
    DOCTEST_REQUIRE(idx == 0);
    // 无 OSC 7 上报 → 回落启动目录
    DOCTEST_CHECK_EQ(c.activeWorkingDirectory(), startDir);
    // 后端上报新 cwd → 优先返回实时目录并同步会话 workDir 缓存
    backend.last->reportedWorkDir = "/tmp/live-cwd";
    c.pollAll();
    DOCTEST_CHECK_EQ(c.at(idx)->workDir, "/tmp/live-cwd");
    DOCTEST_CHECK_EQ(c.activeWorkingDirectory(), "/tmp/live-cwd");
    return true;
})

REGISTER_TEST(terminalIdleFramesDoNotPollWorkingDirectory,
              "terminal controller: P1-1 空闲帧不调 workingDirectory（防每帧 proc_pidinfo）", {
    FakeBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    const int idx = c.startSession();
    DOCTEST_REQUIRE(idx == 0);
    // 首帧（gen 0 != lastGeneration -1）完成初始同步
    c.pollAll();
    DOCTEST_CHECK_EQ(backend.last->workingDirCalls, 1);

    // 连续空闲帧（pendingGeneration 未变）：零次调用 workingDirectory
    backend.last->workingDirCalls = 0;
    for (int i = 0; i < 10; ++i) {
        c.pollAll();
    }
    DOCTEST_CHECK_EQ(backend.last->workingDirCalls, 0);
    return true;
})

// P0：Starting 上 restart 不得再派一份 spawn（旧实现会双 spawn：原请求 + 同步重建）。
REGISTER_TEST(controllerRestartWhileStartingNoDoubleSpawn,
              "terminal controller: Starting 上 restartSession 被忽略，不产生第二次 spawn", {
    GateBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    c.startSessionAsync();
    DOCTEST_REQUIRE(c.count() == 1);
    DOCTEST_CHECK(c.at(0)->state == terminal::SessionState::Starting);
    const int title = c.at(0)->titleNumber;
    c.restartSession(0); // 必须无操作：原请求尚未落地
    DOCTEST_CHECK(c.at(0)->state == terminal::SessionState::Starting);
    DOCTEST_CHECK(c.at(0)->titleNumber == title);
    DOCTEST_CHECK(c.at(0)->handle == nullptr);

    backend.release();
    waitSettled(c, 0);
    DOCTEST_CHECK(c.at(0)->state == terminal::SessionState::Running);
    DOCTEST_CHECK(backend.spawns.load() == 1); // 单 spawn：restart 没有插队
    return true;
})

// P0：关闭后重开同序号 → 旧后台结果按 spawnId 丢弃，不得串到新会话。
REGISTER_TEST(controllerStaleSpawnOutcomeDropped,
              "terminal controller: 关闭后重开的同序号会话不接收旧后台结果（spawnId 校验）", {
    GateBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    c.startSessionAsync(); // 终端 1（旧请求）
    c.closeSession(0);     // 取消旧请求
    c.startSessionAsync(); // 终端 2（新请求，index 0）
    DOCTEST_REQUIRE(c.count() == 1);
    DOCTEST_CHECK(c.at(0)->titleNumber == 2);
    backend.release();
    waitSettled(c, 0);
    DOCTEST_CHECK(c.at(0)->state == terminal::SessionState::Running);
    DOCTEST_CHECK(c.at(0)->titleNumber == 2);
    DOCTEST_CHECK(backend.spawns.load() == 1); // 旧请求被取消，只有新请求 spawn
    DOCTEST_CHECK(c.count() == 1);
    return true;
})

// 回滚满上限后 push+trim 同帧：count 不再增长，锚定必须改按累计推入增量，否则
// 用户上滚看历史时新输出会把内容在视口里整体下漂（用户实测 bug）。
REGISTER_TEST(controllerScrollAnchorAtScrollbackCap,
              "terminal controller: 回滚满上限后按累计推入数锚定（count 不变/裁旧 clamp）", {
    FakeBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    DOCTEST_REQUIRE(c.startSession() == 0);
    FakeHandle* h = backend.last;

    // 满上限：count 封顶 10000，推入数与之一致
    h->scrollbackN = 10000;
    h->scrollbackPushed = 10000;
    c.pollAll(); // 基线
    c.at(0)->scrollOffset = 40;

    // 新推入 5 行、同帧裁掉 5 行 → count 仍是 10000（真实后端 push 必伴 generation 递增）
    h->scrollbackPushed = 10005;
    ++h->generation;
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->scrollOffset == 45); // 视口随内容上移 5 行

    // 贴底跟随新输出，不加偏移
    c.at(0)->scrollOffset = 0;
    h->scrollbackPushed = 10020;
    ++h->generation;
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->scrollOffset == 0);

    // 上限收窄：count 缩到 100，pushed 继续涨 → 偏移按 pushed 增量上移后 clamp 到 count
    c.at(0)->scrollOffset = 90;
    h->scrollbackN = 100;
    h->scrollbackPushed = 10100;
    ++h->generation;
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->scrollOffset == 100);

    // 后端未接 totalPushed（恒 0）回落 count 增量
    h->scrollbackPushed = 0;
    h->scrollbackN = 100;
    ++h->generation;
    c.pollAll(); // 基线重定（pushed 0）
    c.at(0)->scrollOffset = 10;
    h->scrollbackN = 115;
    ++h->generation;
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->scrollOffset == 25);
    return true;
})

// P1：回看锚定——scrollback 增长时视口跟着内容走；贴底保持 0；越界每帧钳制。
REGISTER_TEST(controllerScrollAnchorOnScrollbackGrowth,
              "terminal controller: scrollback 增长锚定回看视口，贴底不漂，偏移钳制", {
    FakeBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    DOCTEST_REQUIRE(c.startSession() == 0);
    FakeHandle* h = backend.last;

    h->scrollbackN = 20;
    c.pollAll(); // 基线
    c.at(0)->scrollOffset = 5;
    h->scrollbackN = 23; // 增长 3
    ++h->generation;
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->scrollOffset == 8); // 5 + 3：原视口那几行仍在原处

    c.at(0)->scrollOffset = 0; // 贴底
    h->scrollbackN = 30;
    ++h->generation;
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->scrollOffset == 0); // 跟随新输出

    c.at(0)->scrollOffset = 999; // 越界
    ++h->generation;
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->scrollOffset == 30); // clamp 到当前 scrollback 行数
    return true;
})

// 接缝 bug：frame 与回滚计数/累计推入分开读会跨 generation 混源。readSnapshot 须
// 一次取齐；controller 只许采信 bundle，不得回头读分离接口。
REGISTER_TEST(controllerUsesReadSnapshotBundle,
              "terminal controller: readSnapshot bundle 优先于分离接口（锚定/缓存同源）", {
    FakeBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    DOCTEST_REQUIRE(c.startSession() == 0);
    FakeHandle* h = backend.last;

    h->scrollbackN = 5;
    h->scrollbackPushed = 5;
    h->generation = 1;
    c.pollAll(); // 基线 bundle 5/5
    c.at(0)->scrollOffset = 10; // 非法偏移，等下帧 clamp

    // 分离接口故意给出不同的旧/新值：若 controller 分开读，就会用 9999/9999
    h->scrollbackN = 9999;
    h->scrollbackPushed = 9999;
    h->overrideBundle = true;
    h->bundleCount = 100;
    h->bundlePushed = 200;
    const int callsBefore = h->readSnapshotCalls;
    h->generation = 2;
    c.pollAll();

    DOCTEST_CHECK(h->readSnapshotCalls == callsBefore + 1); // 每代只读一次 bundle
    DOCTEST_CHECK(c.activeScrollbackCountCached() == 100);  // 采信 bundle
    DOCTEST_CHECK(c.activeScrollbackTotalPushedCached() == 200);
    // 偏移按 bundle 增量 5→200 (+195) 平移后 clamp 到 bundle count 100
    DOCTEST_CHECK(c.at(0)->scrollOffset == 100);
    // 旧 live 接口保留（页面未改造前仍可用），值来自分离接口
    DOCTEST_CHECK(c.activeScrollbackCount() == 9999);
    DOCTEST_CHECK(c.activeScrollbackTotalPushed() == 9999);
    // generation 未变 → 不再读 bundle（避免空闲帧重拷网格）
    const int callsStable = h->readSnapshotCalls;
    c.pollAll();
    DOCTEST_CHECK(h->readSnapshotCalls == callsStable);
    return true;
})

// reflow / 尺寸变化：本帧 rows/cols 与上帧不同时，累计推入增量不得平移回看偏移
//（reflow 只重排不推入新行），否则正常 resize 会把历史整块跳走。
REGISTER_TEST(controllerReflowSizeChangeKeepsScrollOffset,
              "terminal controller: 尺寸变化不按 pushed 增量平移，只 clamp；同尺寸正常锚定", {
    FakeBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    DOCTEST_REQUIRE(c.startSession() == 0);
    FakeHandle* h = backend.last;

    h->nextFrame.rows = 10;
    h->nextFrame.cols = 40;
    h->scrollbackN = 100;
    h->scrollbackPushed = 100;
    h->generation = 1;
    c.pollAll(); // 基线 10x40
    DOCTEST_CHECK(c.at(0)->lastFrameRows == 10);
    DOCTEST_CHECK(c.at(0)->lastFrameCols == 40);

    // 同尺寸正常增长：40 + 5
    c.at(0)->scrollOffset = 40;
    h->scrollbackPushed = 105;
    h->scrollbackN = 105;
    h->generation = 2;
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->scrollOffset == 45);

    // 尺寸变化（20x40）且 pushed 涨 5：不追加偏移，只 clamp
    h->nextFrame.rows = 20;
    h->scrollbackPushed = 110;
    h->scrollbackN = 110;
    h->generation = 3;
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->scrollOffset == 45);

    // 尺寸稳定后恢复增量锚定：45 + 3
    h->scrollbackPushed = 113;
    h->scrollbackN = 113;
    h->generation = 4;
    c.pollAll();
    DOCTEST_CHECK(c.at(0)->scrollOffset == 48);
    return true;
})

// TAB 拖拽稳定标识：序号查位，序号不复用 → 中途增删不会串到别的会话。
REGISTER_TEST(controllerIndexOfTitleNumber,
              "terminal controller: indexOfTitleNumber 按进程内不复用序号查位", {
    FakeBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    c.startSession();
    c.startSession();
    c.startSession();
    DOCTEST_CHECK(c.indexOfTitleNumber(1) == 0);
    DOCTEST_CHECK(c.indexOfTitleNumber(2) == 1);
    DOCTEST_CHECK(c.indexOfTitleNumber(3) == 2);
    c.closeSession(0); // 删最左：序号 2/3 前移到 0/1
    DOCTEST_CHECK(c.indexOfTitleNumber(1) == -1); // 不复用
    DOCTEST_CHECK(c.indexOfTitleNumber(2) == 0);
    DOCTEST_CHECK(c.indexOfTitleNumber(3) == 1);
    DOCTEST_CHECK(c.indexOfTitleNumber(99) == -1);
    return true;
})

REGISTER_TEST(terminalGitOpenBridgeForwarding,
              "git_open_bridge: 默认桩返回 false，注入 handler 后转发非空路径并透传结果", {
    static std::string received;
    static int calls = 0;
    static bool nextResult = true;
    received.clear();
    calls = 0;
    nextResult = true;

    app::git_open::setHandler(nullptr);
    DOCTEST_CHECK_FALSE(app::git_open::openRepo("/tmp/ignored"));
    DOCTEST_CHECK_EQ(calls, 0);

    app::git_open::setHandler(+[](const std::string& path) -> bool {
        received = path;
        ++calls;
        return nextResult;
    });
    DOCTEST_CHECK_FALSE(app::git_open::openRepo(""));  // 空路径不转发
    DOCTEST_CHECK_EQ(calls, 0);
    DOCTEST_CHECK(app::git_open::openRepo("/Users/dev/DevDesk"));
    DOCTEST_CHECK_EQ(calls, 1);
    DOCTEST_CHECK_EQ(received, "/Users/dev/DevDesk");

    nextResult = false;
    DOCTEST_CHECK_FALSE(app::git_open::openRepo("/Users/dev/DevDesk"));
    DOCTEST_CHECK_EQ(calls, 2);

    app::git_open::setHandler(nullptr);
    return true;
})

REGISTER_TEST(terminalSearchMatchColumnsNonOverlapping,
              "terminal search: 重叠命中按契约互不重叠（aaaa 搜 aa → 0..2 / 2..4）", {
    using terminal::findMatchColumns;
    auto spans = findMatchColumns("aaaa", "aa");
    DOCTEST_REQUIRE(spans.size() == 2u);
    DOCTEST_CHECK_EQ(spans[0].colBegin, 0);
    DOCTEST_CHECK_EQ(spans[0].colEnd, 2);
    DOCTEST_CHECK_EQ(spans[1].colBegin, 2);
    DOCTEST_CHECK_EQ(spans[1].colEnd, 4);

    // 奇数长度残留尾巴不成命中；相邻字符仍各自匹配
    auto odd = findMatchColumns("aaaaa", "aa");
    DOCTEST_REQUIRE(odd.size() == 2u);
    DOCTEST_CHECK_EQ(odd[1].colBegin, 2);
    DOCTEST_CHECK_EQ(odd[1].colEnd, 4);

    // 框线前缀单宽：─abc 搜 abc → 从第 1 列起（旧宽字口径会错成 2）
    auto box = findMatchColumns("\xE2\x94\x80" "abc", "abc");
    DOCTEST_REQUIRE(box.size() == 1u);
    DOCTEST_CHECK_EQ(box[0].colBegin, 1);
    DOCTEST_CHECK_EQ(box[0].colEnd, 4);
    return true;
})

REGISTER_TEST(terminalSearchCaseInsensitiveOnly,
              "terminal search: 默认口径大小写不敏感（开关见新用例），非 ASCII 按字节比较", {
    using terminal::collectMatchLines;
    using terminal::findMatchColumns;

    // 查询小写命中大写与混合大小写原文；列区间取原文
    const auto spans = findMatchColumns("AbC abc", "abc");
    DOCTEST_REQUIRE(spans.size() == 2u);
    DOCTEST_CHECK_EQ(spans[0].colBegin, 0);
    DOCTEST_CHECK_EQ(spans[0].colEnd, 3);
    DOCTEST_CHECK_EQ(spans[1].colBegin, 4);
    DOCTEST_CHECK_EQ(spans[1].colEnd, 7);
    DOCTEST_CHECK(findMatchColumns("ABC", "abc").size() == 1u);
    DOCTEST_CHECK(findMatchColumns("abc", "ABC").size() == 1u);

    // collectMatchLines 同一折算口径（行号扫描不区分大小写）
    const std::vector<std::string> sb = {"HELLO world", "nothing here"};
    auto scrollbackLine = [&sb](int idx, std::string& out) {
        if (idx < 0 || idx >= static_cast<int>(sb.size())) return false;
        out = sb[static_cast<size_t>(idx)];
        return true;
    };
    const auto lines = collectMatchLines("hello", 2, 2, scrollbackLine,
                                         platform::TerminalFrame{});
    DOCTEST_REQUIRE(lines.size() == 1u);
    DOCTEST_CHECK_EQ(lines[0], 0);

    // 非 ASCII 不做大小写折叠（ASCII-only 折算）→ 字节不同即不命中
    DOCTEST_CHECK(findMatchColumns("\xC3\x84", "\xC3\xA4").empty()); // Ä vs ä
    return true;
})

REGISTER_TEST(controllerSearchRebaseOnScrollbackGrowth,
              "terminal search: scrollback 增长后按 controller scrollOffset 重基准命中行", {
    using terminal::rebaseSearchMatchLine;

    FakeBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    DOCTEST_REQUIRE(c.startSession() == 0);
    FakeHandle* h = backend.last;

    h->scrollbackN = 100;
    const int sb0 = c.activeScrollbackCount();
    h->scrollbackN = 103;
    const int growth = c.activeScrollbackCount() - sb0; // 控制器读到的真实增长
    DOCTEST_CHECK_EQ(growth, 3);

    // 贴底（offset=0）：新输出把视口推走，命中行同量下移保持相对位置
    c.at(0)->scrollOffset = 0;
    DOCTEST_CHECK_EQ(
        rebaseSearchMatchLine(40, growth, c.at(0)->scrollOffset), 43);

    // 回看中（offset>0）：pollAll 已按增量补 offset、视口顶不动，命中行不动
    c.at(0)->scrollOffset = 5;
    DOCTEST_CHECK_EQ(
        rebaseSearchMatchLine(40, growth, c.at(0)->scrollOffset), 40);

    // 无增长 / 无命中 → 原值
    DOCTEST_CHECK_EQ(rebaseSearchMatchLine(40, 0, 0), 40);
    DOCTEST_CHECK_EQ(rebaseSearchMatchLine(-1, growth, 0), -1);
    return true;
})

REGISTER_TEST(terminalSearchEmptyQueryAndWrapEndpoints,
              "terminal search: 空查询/无命中为空；首尾环绕端点=升序首末且居中跳转钳制", {
    using terminal::collectMatchLines;
    using terminal::findMatchColumns;
    using terminal::scrollOffsetToCenter;

    // 98 历史行 + 2 屏上行，命中分布 0 / 50 / 99（首/中/末）
    const int sbCount = 98;
    std::vector<std::string> sb(static_cast<size_t>(sbCount), "filler");
    sb[0] = "hit first";
    sb[50] = "hit mid";
    auto scrollbackLine = [&sb](int idx, std::string& out) {
        if (idx < 0 || idx >= static_cast<int>(sb.size())) return false;
        out = sb[static_cast<size_t>(idx)];
        return true;
    };
    const platform::TerminalFrame frame = frameFromLines({"plain", "hit last"});
    const int total = sbCount + 2;

    const auto matches = collectMatchLines("hit", total, sbCount, scrollbackLine, frame);
    DOCTEST_REQUIRE(matches.size() == 3u);
    DOCTEST_CHECK_EQ(matches[0], 0);
    DOCTEST_CHECK_EQ(matches[1], 50);
    DOCTEST_CHECK_EQ(matches[2], 99);
    DOCTEST_CHECK(matches[0] < matches[1] && matches[1] < matches[2]); // 升序→环绕有定义

    // 首处居中 → 贴顶（offset=maxOffset）；末处 → 贴底（offset=0）
    DOCTEST_CHECK_EQ(scrollOffsetToCenter(matches.front(), total, 10, 90), 90);
    DOCTEST_CHECK_EQ(scrollOffsetToCenter(matches.back(), total, 10, 90), 0);

    // 空查询：两个入口都空（不产生「全行命中」）
    DOCTEST_CHECK(findMatchColumns("abc", "").empty());
    DOCTEST_CHECK(collectMatchLines("", total, sbCount, scrollbackLine, frame).empty());
    // 无命中 / 查询长于行
    DOCTEST_CHECK(collectMatchLines("nope", total, sbCount, scrollbackLine, frame).empty());
    DOCTEST_CHECK(findMatchColumns("abc", "zzz").empty());
    DOCTEST_CHECK(findMatchColumns("ab", "abc").empty());
    return true;
})

REGISTER_TEST(terminalSearchCaseSensitiveToggle,
              "terminal search: 区分大小写开关（默认不区分；开启后只命中原文大小写）", {
    using terminal::collectMatchLines;
    using terminal::findMatchColumns;

    const auto insensitive = findMatchColumns("AbC abc", "abc");
    DOCTEST_REQUIRE(insensitive.size() == 2u);  // 默认口径不变
    const auto sensitive = findMatchColumns("AbC abc", "abc", true);
    DOCTEST_REQUIRE(sensitive.size() == 1u);
    DOCTEST_CHECK_EQ(sensitive[0].colBegin, 4);
    DOCTEST_CHECK_EQ(sensitive[0].colEnd, 7);
    DOCTEST_CHECK(findMatchColumns("AbC", "abc", true).empty());

    const std::vector<std::string> sb = {"HELLO world", "hello world", "Hello"};
    auto scrollbackLine = [&sb](int idx, std::string& out) {
        if (idx < 0 || idx >= static_cast<int>(sb.size())) return false;
        out = sb[static_cast<size_t>(idx)];
        return true;
    };
    const auto all = collectMatchLines("hello", 3, 3, scrollbackLine,
                                      platform::TerminalFrame{});
    DOCTEST_CHECK_EQ(all.size(), 3u);
    const auto exact = collectMatchLines("hello", 3, 3, scrollbackLine,
                                         platform::TerminalFrame{}, true);
    DOCTEST_REQUIRE(exact.size() == 1u);
    DOCTEST_CHECK_EQ(exact[0], 1);
    return true;
})

REGISTER_TEST(terminalSearchRegexMode,
              "terminal search: 正则模式命中/大小写/非重叠契约（std::regex）", {
    using terminal::collectMatchLines;
    using terminal::findMatchColumns;
    using terminal::searchPatternUsable;

    DOCTEST_CHECK(searchPatternUsable("\\d+", true));
    const auto digits = findMatchColumns("foo123 bar45", "\\d+", false, true);
    DOCTEST_REQUIRE(digits.size() == 2u);
    DOCTEST_CHECK_EQ(digits[0].colBegin, 3);
    DOCTEST_CHECK_EQ(digits[0].colEnd, 6);
    DOCTEST_CHECK_EQ(digits[1].colBegin, 10);
    DOCTEST_CHECK_EQ(digits[1].colEnd, 12);

    // 正则 + 区分大小写：默认 icase 命中两处，开启后只命中原文大写
    DOCTEST_CHECK_EQ(findMatchColumns("abc ABC", "ABC", false, true).size(), 2u);
    const auto cs = findMatchColumns("abc ABC", "ABC", true, true);
    DOCTEST_REQUIRE(cs.size() == 1u);
    DOCTEST_CHECK_EQ(cs[0].colBegin, 4);

    // 非重叠契约与子串一致：aaaa 搜 aa → 0..2 / 2..4
    const auto nonOverlap = findMatchColumns("aaaa", "aa", false, true);
    DOCTEST_REQUIRE(nonOverlap.size() == 2u);
    DOCTEST_CHECK_EQ(nonOverlap[0].colBegin, 0);
    DOCTEST_CHECK_EQ(nonOverlap[1].colBegin, 2);
    DOCTEST_CHECK_EQ(nonOverlap[1].colEnd, 4);

    // 行级收集同一口径
    const std::vector<std::string> sb = {"id=42", "no digits"};
    auto scrollbackLine = [&sb](int idx, std::string& out) {
        if (idx < 0 || idx >= static_cast<int>(sb.size())) return false;
        out = sb[static_cast<size_t>(idx)];
        return true;
    };
    const auto lines = collectMatchLines("\\d+", 2, 2, scrollbackLine,
                                         platform::TerminalFrame{}, false, true);
    DOCTEST_REQUIRE(lines.size() == 1u);
    DOCTEST_CHECK_EQ(lines[0], 0);
    return true;
})

REGISTER_TEST(terminalSearchRegexFallback,
              "terminal search: 非法/超长正则与超长单行退回子串，不抛异常且提示位可判", {
    using terminal::findMatchColumns;
    using terminal::kSearchPatternMaxBytes;
    using terminal::searchPatternUsable;

    // 非法正则：不可用 → 匹配退回字面子串
    DOCTEST_CHECK_FALSE(searchPatternUsable("a[b", true));
    const auto literal = findMatchColumns("a[b", "a[b", false, true);
    DOCTEST_REQUIRE(literal.size() == 1u);
    DOCTEST_CHECK_EQ(literal[0].colBegin, 0);
    DOCTEST_CHECK_EQ(literal[0].colEnd, 3);

    // 超长模式（>128 字节）→ 退回子串；等长文本仍可命中
    const std::string longPattern(kSearchPatternMaxBytes + 1, 'x');
    DOCTEST_CHECK_FALSE(searchPatternUsable(longPattern, true));
    const auto longLiteral = findMatchColumns(longPattern, longPattern, false, true);
    DOCTEST_REQUIRE(longLiteral.size() == 1u);
    DOCTEST_CHECK_EQ(longLiteral[0].colEnd, static_cast<int>(longPattern.size()));

    // 单行超 8KB：正则不再执行，退回字面子串（"^h" 含元字符 → 找不到）
    std::string longLine = "hit" + std::string(8193, ' ');
    DOCTEST_CHECK(searchPatternUsable("^h", true));
    DOCTEST_CHECK(findMatchColumns(longLine, "^h", false, true).empty());

    // 关闭正则开关时同名模式按子串处理（对照）
    const auto off = findMatchColumns("a[b", "a[b", false, false);
    DOCTEST_REQUIRE(off.size() == 1u);
    return true;
})

REGISTER_TEST(terminalSearchNestedQuantifierGuard,
              "terminal search: 嵌套量词模式判不可用并回退子串，安全模式仍走正则", {
    using terminal::findMatchColumns;
    using terminal::searchPatternUsable;

    // 量词作用于自身含量词的组 → 拒绝（保守启发式）
    DOCTEST_CHECK_FALSE(searchPatternUsable("(a+)+$", true));
    DOCTEST_CHECK_FALSE(searchPatternUsable("(a*)*", true));
    DOCTEST_CHECK_FALSE(searchPatternUsable("(\\w+\\s?)*", true));
    // 组内无嵌套量词 / 组前缀不是量词 → 可用
    DOCTEST_CHECK(searchPatternUsable("(ab)+", true));
    DOCTEST_CHECK(searchPatternUsable("\\d+", true));
    DOCTEST_CHECK(searchPatternUsable("(a|b)+", true));
    DOCTEST_CHECK(searchPatternUsable("(?:ab)+", true));
    // 转义与字符类里的量词字符不算量词
    DOCTEST_CHECK(searchPatternUsable("\\++", true));
    DOCTEST_CHECK(searchPatternUsable("[*+?]+", true));

    // 不安全模式退回字面子串：文本里出现字面 "(a+)+$" 才命中
    const auto literal = findMatchColumns("x(a+)+$y", "(a+)+$", false, true);
    DOCTEST_REQUIRE(literal.size() == 1u);
    DOCTEST_CHECK_EQ(literal[0].colBegin, 1);
    DOCTEST_CHECK_EQ(literal[0].colEnd, 7);
    // 安全模式仍按正则语义匹配 "(ab)+" 的重复
    const auto grouped = findMatchColumns("abab", "(ab)+", false, true);
    DOCTEST_REQUIRE(grouped.size() == 1u);
    DOCTEST_CHECK_EQ(grouped[0].colBegin, 0);
    DOCTEST_CHECK_EQ(grouped[0].colEnd, 4);
    return true;
})

REGISTER_TEST(terminalSearchRegexZeroLengthConsistency,
              "terminal search: 零长命中行不算命中且不高亮，非零命中正常（与高亮同口径）", {
    using terminal::collectMatchLines;
    using terminal::findMatchColumns;

    const std::vector<std::string> sb = {"foo", "baaa", "bbb"};
    auto scrollbackLine = [&sb](int idx, std::string& out) {
        if (idx < 0 || idx >= static_cast<int>(sb.size())) return false;
        out = sb[static_cast<size_t>(idx)];
        return true;
    };
    const int total = static_cast<int>(sb.size());

    // `^` 每行只有零长命中 → 0 行（旧实现每行都算命中）
    DOCTEST_CHECK(collectMatchLines("^", total, total, scrollbackLine,
                                    platform::TerminalFrame{}, false, true)
                      .empty());
    // `^foo` 非零命中仍算
    const auto anchored = collectMatchLines("^foo", total, total, scrollbackLine,
                                            platform::TerminalFrame{}, false, true);
    DOCTEST_REQUIRE(anchored.size() == 1u);
    DOCTEST_CHECK_EQ(anchored[0], 0);
    // `a*` 在 "baaa" 命中、"bbb" 只有零长 → 只算前者
    const auto starred = collectMatchLines("a*", total, total, scrollbackLine,
                                           platform::TerminalFrame{}, false, true);
    DOCTEST_REQUIRE(starred.size() == 1u);
    DOCTEST_CHECK_EQ(starred[0], 1);

    // 高亮同口径：零长被跳过，"baaa" 只出 "aaa" 一段
    const auto spans = findMatchColumns("baaa", "a*", false, true);
    DOCTEST_REQUIRE(spans.size() == 1u);
    DOCTEST_CHECK(spans[0].colBegin < spans[0].colEnd);
    DOCTEST_CHECK_EQ(spans[0].colBegin, 1);
    DOCTEST_CHECK_EQ(spans[0].colEnd, 4);
    DOCTEST_CHECK(findMatchColumns("bbb", "a*", false, true).empty());
    return true;
})

REGISTER_TEST(controllerSeedDefaultColors,
              "terminal controller: 播种动态默认色——重播全部/幂等/新会话落地（bug#667）", {
    FakeBackend backend;
    terminal::SessionController c;
    c.setBackend(&backend);
    c.startSession();
    c.startSession();
    FakeHandle* f0 = static_cast<FakeHandle*>(c.at(0)->handle.get());
    FakeHandle* f1 = static_cast<FakeHandle*>(c.at(1)->handle.get());
    DOCTEST_REQUIRE(f0 != nullptr);
    DOCTEST_REQUIRE(f1 != nullptr);

    // 未播种 → 新建会话不猜色（installHandle_ 零调用）
    DOCTEST_CHECK_EQ(f0->defaultColorCalls, 0);
    DOCTEST_CHECK_EQ(f1->defaultColorCalls, 0);

    // 首次播种 → 全部既有会话重播
    c.seedDefaultColors(0x112233, 0x445566, true);
    DOCTEST_CHECK_EQ(f0->defaultColorCalls, 1);
    DOCTEST_CHECK_EQ(f1->defaultColorCalls, 1);
    DOCTEST_CHECK_EQ(f0->lastDefaultFg, 0x112233u);
    DOCTEST_CHECK_EQ(f0->lastDefaultBg, 0x445566u);
    DOCTEST_CHECK(f0->lastDefaultIsDark);

    // 幂等重放（页面每帧送）→ 不重复下发
    c.seedDefaultColors(0x112233, 0x445566, true);
    DOCTEST_CHECK_EQ(f0->defaultColorCalls, 1);

    // 值变化（色板/主题换档沿）→ 全部会话再重播
    c.seedDefaultColors(0xF0E1D2, 0x0A0B0C, false);
    DOCTEST_CHECK_EQ(f0->defaultColorCalls, 2);
    DOCTEST_CHECK_EQ(f1->defaultColorCalls, 2);
    DOCTEST_CHECK_EQ(f1->lastDefaultFg, 0xF0E1D2u);
    DOCTEST_CHECK_FALSE(f1->lastDefaultIsDark);

    // 新会话在 installHandle_ 落当前播种态
    c.startSession();
    auto* f2 = static_cast<FakeHandle*>(c.at(2)->handle.get());
    DOCTEST_REQUIRE(f2 != nullptr);
    DOCTEST_CHECK_EQ(f2->defaultColorCalls, 1);
    DOCTEST_CHECK_EQ(f2->lastDefaultFg, 0xF0E1D2u);
    DOCTEST_CHECK_EQ(f2->lastDefaultBg, 0x0A0B0Cu);
    return true;
})
