// 应用装配层：装配顺序/门控接线/退出接线可无头单测（devdesk_tests 不含 main.cpp）。
// 装配顺序（结构保证，勿改）：preStart → registerAppRouter → 门控注册 → startAll → armExitHook；
// preStart 里的 ClaudeService 创建+setGlobal 必须先于任何模块 onStart（onStart 经 global() 取单例）
#pragma once

#include "app_registry.h"
#include "core/module_interface.h"
#include "core/router.h"
#include "core/tray_menu_spec.h"
#include "settings_config.h"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace app::assembly {

// 待注册清单（buildGatedEntries 产出，调用方按 page 填实例后传 assembleAndStart）；生命周期由
// 调用方持有（须长于 Router 且先于 armExitHook 构造）
struct GatedEntry {
    ::core::PageId page;      // 表行页（供调用方按页装实例/断言表序）
    const char* gatingKey;    // nullptr = 恒注册（表行原样透传）
    ::core::Module* module;   // nullptr = 容错跳过（registerModule 同款）
};

// 表 → 待注册清单（纯转换+门控，不触 onStart/不调工厂）：门控行 moduleEnabled 才含，序=表序
std::vector<GatedEntry> buildGatedEntries(
    const module::settings::SettingsConfig& cfg,
    const ::app::registry::ModuleEntry* table, std::size_t tableSize);

// 前置装配回调：早于一切模块注册/onStart。生产传 Claude 前置段，测试传记账闭包
using PreStartHook = std::function<void()>;

// 装配并启动（不抛异常），返回实际注册的 PageId 顺序（供顺序断言）；关闭的模块不注册 =
// onStart/compose/菜单项不可达（结构性保证）
std::vector<::core::PageId> assembleAndStart(
    ::core::Router& router, const module::settings::SettingsConfig& cfg,
    const std::vector<GatedEntry>& modules, const PreStartHook& preStart);

// 导航到托盘指定页；模块未注册时唤起主窗 + toast 解释后仍落到首页（不静默回退）
void navigateFromTray(::core::Router* router, ::core::PageId page);

// EUI-NEO 无 onExit：关窗与托盘 Exit 汇合于同一 return；须在全部模块静态对象构造完成后调用
//（LIFO：stopAll 时模块仍活着，onStop 可还原 settings.json）
// 非 Router 托管组件（如 AgentModule）的退出前置停机钩子：runExitHook() 在
// router->stopAll() 与数据库注销之前调用，须幂等。
using ExtraExitStopHandler = void (*)();
void setExtraExitStopHandler(ExtraExitStopHandler fn);
bool armExitHook();    // 幂等：已挂过返回 false（不重复挂 atexit）
bool exitHookArmed();  // 供断言/排查
void runExitHook();    // handler 主体：先停非 Router 组件，再 Router::stopAll

// 测试缝：回翻「退出接线已挂」记账门（atexit 不可撤销，只能翻记账位），用例间隔离用
void resetAssemblyGlobals();

// 待打开文件（Finder「打开方式」/argv 两条来源写这里），dispatchFileOpen 读它分发
std::string& pendingOpenFilePath();

// 从 argv 捕获要打开的文件（仅首次执行；须在 setupLogging 之后否则 LOG_INFO 丢失）
void captureOpenFileFromArgv();

// 测试缝：argv 来源参数化（UTF-8 数组，argv[0]=exe；取 argv[1]、跳过 '-' 开头 flag），仅供单测
void captureOpenFileFromArgv(const std::vector<std::string>& utf8Args);

// 测试缝：复位「已捕获」门（幂等状态是进程级的）
void resetArgvCaptureForTest();

// ── --minimized 启动旗标（UAT6 开机自启动）──
// 开机自启动注册项带 --minimized；命中则启动后主窗保持托盘态（不显示、仅托盘，
// 点托盘恢复）。这里只捕获；执行须等主窗句柄由 EUI-NEO 主循环回写后，由
// app::compose 首帧经 consumePendingMinimizedStartup 取走、走 close-to-tray 同款
// WM_CLOSE→隐藏路径（见 app_sidebar.cpp compose 顶部）。
void captureMinimizedFlagFromArgv();

// 测试缝：argv 来源参数化（UTF-8 数组，argv[0]=exe）；返回本次捕获是否命中旗标。
// 生产捕获同款幂等；须在 setupLogging 之后调用（命中时记 LOG）
bool captureMinimizedFlagFromArgv(const std::vector<std::string>& utf8Args);

// 测试缝：回翻捕获门与待执行旗标（用例间隔离）
void resetMinimizedFlagForTest();

// 首帧一次性取走「--minimized 启动」待执行请求（取走即清，compose 侧每帧调用无害）
bool consumePendingMinimizedStartup();

// OS 关联启动（首实例 argv 带 .md → 仅查看器窗，用户双击文件场景）：pendingOpenFilePath
// 命中 markdown 扩展名时置 minimized 待执行旗标（复用 --minimized 同一状态位，compose
// 首帧藏主窗）。须在 captureOpenFileFromArgv 之后、首帧之前调用；未捕获/非 .md 不置旗标
//（.txt/.json 等在主窗内打开，主窗必须正常弹出）。
void armTrayIfViewerOnlyLaunch();

// 关联启动 arm 的通道无关实现（bug283）：argv 通道走 armTrayIfViewerOnlyLaunch；
// odoc 通道（macOS Apple Event 冷启）由 main 的 handleAppleEventOpenFile 在
// 「主窗首帧 compose 前送达」的启动窗口期内调用。非清单扩展名 = no-op。
void armTrayForNotepadAssociation(const std::string& path, const char* channel);

// 主窗首帧 compose 闩（bug283 启动窗口期判据）：sidebar compose 首帧置位；之前
// odoc 首文件送达 = 冷启关联启动（可 arm），之后 = 温开（不得抢隐藏）。
void markMainWindowComposed();
bool mainWindowStartupArmingWindowOpen();

// 主窗「启动即托盘态」闩值（bug259-A）：armTrayIfViewerOnlyLaunch /
// captureMinimizedFlagFromArgv 命中时置位，进程内不清。消费方 = EUI-NEO 首帧
// ready 缝（mainWindowStartHiddenProvider）——首帧【不 show】主窗直接落托盘态。
// 不复用 g_minimizedStartupPending：那一位在 compose 首帧被取走，首帧 ready 回调
// 晚于 compose 读不到。宿主须在 app run 前完成两个捕获。
bool mainWindowStartsHidden();

// ── F-01 第二实例路径队列（Windows 单实例监听线程送达）──
// 线程契约：写入 = 单实例监听线程（platform::single_instance::setOpenPathsHandler 回调
// 送达），读取 = 主线程 compose 顶部 drain。跨线程 → 实现内互斥；「取走即清」形态同
// consumePendingMinimizedStartup（那边进程内单线程免锁，这边必须加锁）。
void enqueueSecondInstancePaths(std::vector<std::string> paths);

// OS 打开漏斗注入：main 启动装配期注册一次（handleAppleEventOpenFile 同一漏斗）。
// 未注册时 drain 保留队列不消费（极早帧不丢路径，注册后的下一帧送达）
void setOsOpenFunnel(std::function<void(const std::string& path)> funnel);

// compose 顶部每帧调用（空队列零开销无害）：取走第二实例送达路径，按送达序逐个过
// OS 打开漏斗
void drainPendingSecondInstanceFiles();

// 唤醒裁决（bug270，纯判据供单测直测）：送达路径里是否含「需要主窗承接」的类型
//（非记事本清单扩展名）。纯清单内送达 = 关联启动，只开记事本窗、不唤主窗（与冷
// 启动 armTrayIfViewerOnlyLaunch 同一裁决）；任一其它类型返回 true（主窗承接）。
bool secondInstancePathsNeedMainWindow(const std::vector<std::string>& paths);

// 测试缝：清队列 + 摘漏斗（用例间隔离）
void resetSecondInstanceFilesForTest();

// OS 打开漏斗（need:273 记事本改造）：清单扩展名（含 .md/.markdown，bug:544 回
// 记事本窗）→ 独立记事本窗（查重聚焦/新窗在 session 层内收）；未注册 →
// navigateTo(Home)。notesDir 参数保留 = 签名不变，当前实现不用（OS 双击不拷贝进
// 笔记目录；应用内笔记 "open:" 通道不经漏斗、零影响）
void dispatchFileOpen(::core::Router* router, const std::string& path,
                      const std::filesystem::path& notesDir);

// 导航类托盘动作 → 目标页；非导航动作（显示主窗口/退出/None）→ nullopt
std::optional<::core::PageId> pageForTrayAction(::core::tray::TrayMenuAction action);

// 页名（关闭模块的提示文案用）
const char* trayPageDisplayName(::core::PageId page);

// 导航到托盘指定页；模块未注册时唤起主窗 + toast 解释后仍落到首页（不静默回退）
void navigateFromTray(::core::Router* router, ::core::PageId page);

// 托盘动作委托：Navigate* → pageForTrayAction + navigateFromTray 返回 true；其余返回 false 由调用方处理
bool dispatchTrayNavigation(::core::tray::TrayMenuAction action,
                            ::core::Router& router);

// 模块实例查找缝：PageId → 模块对象指针（表新增页不在持有集 → nullptr）
using ModuleLookup = ::core::Module* (*)(::core::PageId page);

// 模块开关即时生效执行体：on = registerModule → onStart；off = onStop（运行线程 join）→
// unregisterModule，当前页==该页时再 navigateTo(Home)+notice；未知/恒开模块 → LOG_WARN+no-op
void dispatchModuleToggle(const std::string& moduleId, bool on,
                          ::core::Router& router, ModuleLookup lookup);

// 数据库初始化（applySchema）失败弹窗文案构造（need:291）：纯函数便于单测锁
// 「含数据根/库路径/恢复指引」；消费点 main.cpp openAppDatabase 的
// DatabaseMigrationFailed 分支（msgbox 单按钮 → 退出）
std::string migrationFailMessage(const std::string& dbPath,
                                 const std::string& dataDir);

// 启动打开失败弹窗文案（need:300③）：非损坏（权限/磁盘）打开失败的用户指引；
// 纯函数便于单测。消费点 main.cpp openAppDatabase quickCheck 判非损坏分支。
std::string openFailMessage(const std::string& dbPath);

} // namespace app::assembly
