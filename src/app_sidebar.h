// 常驻侧边栏 + 折叠/展开（无头单测经 core::appRouter() 驱动，不经 main.cpp 的真实装配）
#pragma once

#include "core/module_interface.h"  // PageId（分组树展开态）

#include <eui/app.h>  // CaptionHitQuery（自绘标题栏命中回调）
#include <eui/dsl_base.h>

#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace app {

// 宽度 token：展开 200（need372 老板 2026-11-19「缩小一点：右侧空白很多 + 右侧
// 布局自带左边距」220→200；2026-11-01 曾 208→220 防图标+文字并置拥挤，本档
// 图标 28 + 内边距 12 + 最长菜单文字余量仍足），折叠 72 = 图标 28 + 余量
constexpr float kSidebarWidthExpanded = 200.0f;
constexpr float kSidebarWidthCollapsed = 72.0f;

// ---- 自绘标题栏（UAT3 D-R3-1，仅本文件实现）----
// 标题条高度（逻辑 px）。仅 customTitlebarActive() 为 true 时参与布局。
float titlebarHeight();
// 自绘标题栏是否参与本进程布局：默认 = 平台能力（Windows 自绘壳 = true，
// macOS 保系统标题栏 = false）；测试经 setCustomTitlebarMode 显式钉两态
//（不钉 = 跟平台走——compose 几何断言必须确定性，不允许按测试运行平台漂移）
bool customTitlebarActive();
// 测试缝：nullopt = 跟平台能力；显式 true/false = 钉住（用例收尾必须复位 nullopt，
// 进程级状态跨用例存活）
void setCustomTitlebarMode(std::optional<bool> mode);
// EUI-NEO 标题栏命中回调的实现（main.cpp dslAppConfig 挂接）：窗口客户区
// 逻辑坐标 → 该点是否拖拽区（标题条带内、右缘窗口钮热区左侧之外）
bool titlebarCaptionHit(const CaptionHitQuery& query);

// 运行时折叠状态（进程内单值，启动由 main 从 app_config 表恢复）
bool sidebarCollapsed();

// collapsed = 目标态。persist=true 时同时落库（app_config 表；core::appDatabase() 为 null 时只改内存），
// 默认 false = 只改内存（启动恢复、纯内存翻转不该顺手写库）
void setSidebarCollapsed(bool collapsed, bool persist = false);

// 终端全屏态（need:122 F-05）：侧栏压至 0 宽（不可达），退出时恢复进入前折叠态。
// 双向记忆由壳层持有（进入前 g_sidebarCollapsed 快照），页面切走切回不丢。
void setSidebarHiddenForFullscreen(bool hidden);

// 测试缝：侧边栏宽度状态回厂（展开）+ 分组展开集合回厂（空 = 默认折叠）+ 导航
// 滚动 offset 回厂（§11），纯内存零持久化
void resetSidebarGlobals();

// 测试缝：预置导航滚动区 offset（need186 §11；无头测试驱动「滚到底」场景）。
// 写入值在下一次 drawSidebar 按 [0, contentH−viewportH] clamp（§11.2 收敛语义）；
// 生产路径 offset 由 scrollView onChange 回写，不经此口
void setNavScrollOffsetForTests(float offset);

// ---- 侧边栏二级菜单（分组父项）----
// 只有登记表 parent 列非空的模块才进入分组树；无 parent 的顶级模块走原平铺路径。
// 展开态是进程内单值（默认折叠：首帧只显示父项、子项隐藏；不落库）；分组父项本身
// 不可导航（点击只切换展开）。当前页在组内时不自动展开，由父项选中态承载「当前页在此组内」。
bool sidebarGroupExpanded(::core::PageId parent);
void toggleSidebarGroup(::core::PageId parent);

// ---- 动态背景（UAT6 主窗活体流质）----
// 运行时镜像（配置真值在 SettingsStore 的 fluidBackgroundEnabled）：首帧惰性
// 读库一次并缓存（此后每帧零 DB 查询），设置页拨动经 setFluidBackgroundEnabled
// 写镜像（持久化由设置侧 persist 落库）；库未就绪按默认值，不刷 ERROR 日志。
bool fluidBackgroundEnabled();
void setFluidBackgroundEnabled(bool enabled);
// 浓度（need#578，% = 晕层 alpha 链乘数，[80,170] 默认 120）：取值路径与开关
// 同款（惰性读库缓存 + 设置页滑杆经 setFluidBackgroundIntensity 写镜像）；
// fluidIntensityBoost = percent/100，drawFluidBackground 每帧一读。
int fluidBackgroundIntensityPercent();
void setFluidBackgroundIntensity(int percent);
float fluidIntensityBoost();
// 相位钟（秒）：壁钟 elapsed，不随泵暂停冻结——暂停期照走，恢复后按当前位置
// 继续（不补帧、不回放）。测试/调试读口。
float fluidPhaseSeconds();
// 测试缝：探头直接调用流体背景绘制（不依赖完整 compose/appRouter 装配）。
// 消费方需自行 eui::Ui::begin/end/layout，然后 ui.find("app.fluid.halo.N") 读帧位。
void drawFluidBackground(eui::Ui& ui, const eui::Screen& screen);
// 测试缝：窗可见态覆写（nullopt = 跟平台查询走；显式值 = 钉住不可见/可见，
// 锁「不可见帧不挂泵不推进」铁律）。用例收尾必须复位 nullopt（进程级状态跨
// 用例存活）
void setFluidWindowVisibleMode(std::optional<bool> mode);
// 测试缝：复位动态背景全部进程级状态（镜像/可见态覆写/相位钟），纯内存零持久化
void resetFluidBackgroundForTests();

// 测试缝：20fps 泵当前是否应激活（bug#194；drawFluidBackground 每帧按门控写入，
// 旧 onFrame 驱动元素已退役，树内无泵元素可断言）
bool fluidPumpActiveForTests();

// need506 首页动画（实现见 app_fluid.cpp）：泵首页档源旗标 / 双源全关查询 / 回厂
bool fluidPumpHomeSourceForTests();
bool fluidPumpIdleForTests();
// need#558：泵门控里的两个原子态（本体被藏 / 测试强制可见性档位）读口——
// 回厂用例据此断言 resetFluidBackgroundForTests 清干净，不留跨用例污染。
bool fluidPumpBodyHiddenForTests();
bool fluidPumpVisibilityForcedForTests();
void resetFluidPumpSourcesForTests();

// 窗体本体不可见探针（宿主注入 logo 坍缩态）：返回 true = 两个动画一律暂停。
void setAnimBodyHiddenProbe(std::function<bool()> probe);

// 当前侧边栏宽度 / 模块内容区宽度（compose 布局与单测共用同一真值）
float sidebarWidth();
float pageContentWidth(float windowWidth);
// 展开态品牌 logo 边长 = 槽位可用空间（扣内边距后的宽高取小）的 70%，下限 40
float expandedLogoSize(float slotW, float slotH);

// 侧边栏自绘（模块导航 + 折叠态图标栏 + 折叠开关按钮）
void drawSidebar(eui::Ui& ui, const eui::Screen& screen, float bodyTop);

// 应用根布局 row(侧边栏, 页面内容)，EUI-NEO app main 每帧回调。
// customTitlebarActive() 时顶层先画自绘标题条（40px），根布局与页面内容整体下移
void compose(eui::Ui& ui, const eui::Screen& screen);

// 应用级 toast 通知：不属于任何页面模块的反馈（如托盘入口）经此通道显示。调用方只写状态，
// compose 顶层每帧绘制，自动消失后 clearAppNotice
void showAppNotice(const std::string& title, const std::string& message);
void clearAppNotice();
bool appNoticeVisible();
// 当前通知内容（测试/调试断言；无通知时为空串）
std::string appNoticeTitle();
std::string appNoticeMessage();

} // namespace app
