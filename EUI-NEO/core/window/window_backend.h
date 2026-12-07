#pragma once

#include "core/window/window_types.h"
#include "core/platform/window_effect.h"

#include <functional>
#include <string>
#include <vector>

namespace core::window {

/** @brief 按请求创建原生窗口；失败返回空句柄，使用 destroyWindow 释放。 */
Handle createWindow(const WindowCreateRequest& request);
/** @brief 销毁原生窗口；应先释放依赖该窗口的 GPU 与输入资源。 */
void destroyWindow(Handle window);
/** @brief 查询后端对应的原生互操作句柄，不转移其所有权。 */
NativeWindowInfo nativeWindowInfo(Handle window);
#if defined(EUI_WINDOW_BACKEND_SDL2)
/** @brief 查询 SDL2 Linux X11 窗口的 Xft.dpi / 96 缩放；非 X11 后端返回 0。 */
float x11ContentScale(Handle window);
#endif

/** @brief 查询当前图形上下文的缓存身份。 */
ContextKey currentContextKey();
/** @brief 读取窗口后端提供的单调时间，单位为秒。 */
double timeSeconds();
/** @brief 唤醒正在等待事件的窗口主循环。 */
void postEmptyEvent();

/** @brief 读取原生窗口客户区中的指针坐标；缩放由调用方按窗口度量处理。 */
void getCursorPosition(Handle window, double& x, double& y);
/** @brief 读取系统剪贴板文本，无法读取时返回空串。 */
std::string clipboardText(Handle window);
/** @brief 把 UTF-8 文本提交到系统剪贴板。 */
void setClipboardText(const std::string& text);

/** @brief 创建后端标准光标；调用方在不再使用时 destroyCursor。 */
CursorHandle createStandardCursor(CursorType type);
/** @brief 指定指针悬停在交互节点上时的光标形状。 */
void setCursor(Handle window, CursorHandle cursor);
/** @brief 释放 createStandardCursor 创建的光标句柄。 */
void destroyCursor(CursorHandle cursor);

/** @brief 设置窗口 RGBA8 图标；width/height 为像素，调用期间 pixels 必须有效。 */
void setWindowIcon(Handle window, int width, int height, unsigned char* pixels);
/** @brief 提供 IME 候选框的窗口定位矩形，单位遵循窗口输入桥接接口。 */
void setImeCursorRect(Handle window, float x, float y, float width, float height);

// ---- 桌宠/子窗口扩展（桌宠设计 §2.6 G3/G4）----
// 运行时移动/读取窗口位置（屏幕坐标，GLFW 语义两平台一致为左上原点）
void setWindowPos(Handle window, int x, int y);
void getWindowPos(Handle window, int& x, int& y);
// U3（2026-09-28 DevDesk UI 现代化）：运行期改窗客户区尺寸（物理像素，
// 同 createWindow 的 request.width/height 口径）。styled 菜单组头折叠/
// 展开时按实际行数即时回收/补高窗高（此前窗口尺寸创建期定死）。
void setWindowSize(Handle window, int width, int height);
// 改尺寸上下限（0 = 不限制）。Win 物理像素（WM_GETMINMAXINFO 钳一切改尺寸，
// 先缩后放须先降下限）；mac 内容点。
void setWindowSizeLimits(Handle window, int minWidth, int minHeight, int maxWidth, int maxHeight);
// 原子改位置与尺寸（GLFW 语义）：mac setFrame:display:NO、win SetWindowPos、其余两次调用。
void setWindowRect(Handle window, int x, int y, int width, int height);
// key 是否由窗内按下引起（当拍调用）；无法判定 = false
bool windowActivatedByPointerPress(Handle window);
// 请求关闭窗口（子窗口：主循环下一帧走正常 prune/destroy 路径；
// 主窗口：等同用户点关闭按钮——托盘模式下走隐藏到托盘语义）
void requestWindowClose(Handle window);
// 请求把已有窗口带到前台并聚焦（need272 记事本子窗唤起）：最小化态先解除
// 最小化（macOS deminiaturize / Windows SW_RESTORE）再抢前台。返回 false =
// 未能抢到前台（Windows 前台锁在别的进程，已尽力——此时已闪任务栏提示用户）。
bool requestWindowFocus(Handle window);
// 运行时改窗口标题（need272 记事本「文件名 — 记事本」联动）：GLFW/SDL2
// 原生 API 直透，跨平台一致；无边框窗同样生效（标题进 Mission Control 等
// 窗口列表）。主窗口的调试 FPS 标题（showDebugStatsInTitle）会周期覆盖之，
// 宿主需运行时改标题的主窗应关闭该开关。
void setWindowTitle(Handle window, const char* title);
/**
 * @brief 窗口当前是否持有系统输入焦点（styledMenu 等弹出窗失焦自关需要）。
 *
 * Windows（GLFW/SDL2 两后端）：GetForegroundWindow() 与窗口 HWND 比对，
 * 同步查询、无回调依赖。非 Windows 平台暂无统一查询，恒返回 true——
 * 调用方按"永不失焦"降级（弹出窗只靠选中/Esc/再次打开关闭）。
 * handle 为空返回 false（窗口已销毁语义）。
 */
bool windowIsFocused(Handle window);
// 运行时切换鼠标穿透（整窗点击透到下层；仅无边框窗口有意义）
void setWindowMousePassthrough(Handle window, bool enabled);
// 运行时切换置顶（提醒窗「先置顶抢注意、8 秒后让位」类场景；主线程调用）
void setWindowAlwaysOnTop(Handle window, bool onTop);
// 主显示器工作区（不含任务栏/Dock），供应用把持久化位置钳制回屏幕内
void getPrimaryMonitorWorkArea(int& x, int& y, int& width, int& height);
// 单个显示器的工作区矩形（屏幕坐标，与 getPrimaryMonitorWorkArea 同一坐标系）
struct MonitorWorkArea {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};
// 枚举全部显示器的工作区（不含任务栏/Dock），主显示器必在结果内。
// 查询失败（无头 / 未初始化 / 无显示器）返回空 vector——调用方按「无工作区
// 信息」原样处理，语义与 getPrimaryMonitorWorkArea 失败返回 0 宽高一致。
// 供宿主按位置选对应显示器钳制（多显示器副屏坐标可能为负/超出主屏边界，
// 只按主屏钳会吞掉副屏位置——DevDesk 桌宠 M2 需求）
std::vector<MonitorWorkArea> getMonitorWorkAreas();
/**
 * @brief 显示器「逻辑单位 → 窗口（物理像素）单位」换算系数：包含屏幕点
 *        (x, y)（物理像素，同 getMonitorWorkAreas 坐标系）的显示器 DPI / 96。
 *
 * 为什么需要：窗口创建尺寸直达后端 glfwCreateWindow / SDL_CreateWindow 的
 * **客户区物理像素**，而 compose/render 侧按 framebuffer / (dpiScale ×
 * uiScale) 折算逻辑坐标空间——两侧口径不同。把逻辑单位量出来的尺寸（如
 * styledMenu 面板高：行高/inset/margin 全按逻辑单位定义）直接当窗尺寸传，
 * 高 DPI 显示器上窗会比内容小一个缩放比（125% 下菜单末行文字溢出到窗底
 * 之外、长菜单项被截）。乘本系数后两侧口径一致。
 *
 * Windows：GetDpiForMonitor（shcore.dll，运行期解析符号，不引链接期依赖）；
 * 查询失败（无显示器 / 系统不支持）返回 1.0f，按 1:1 降级。
 * 其他平台恒 1.0f——macOS 窗口单位是点（content scale=2 时乘会双倍放大）、
 * X11 无独立物理/逻辑分层，均不该换算（保持既有行为）。
 *
 * 纯查表，不依赖窗口/GL 初始化，可在无头环境调用（供单测）。
 */
float windowScaleForPoint(float x, float y);

// Reports whether the created framebuffer actually carries alpha (GLFW
// honors the transparent request; SDL2 and compositor-less X11 do not).
/** @brief 查询实际 framebuffer 是否支持 alpha；请求透明并不保证后端支持。 */
bool framebufferTransparent(Handle window);
// Hand an interactive move/resize to the window manager (EWMH
// _NET_WM_MOVERESIZE on X11 or xdg_toplevel on bundled GLFW/Wayland). Per-frame
// programmatic moves arrive as ConfigureRequests and can be clamped back into
// the workarea, so undecorated windows should delegate title-bar drags this
// way. Wayland calls require an xdg-shell-backed window and an active left
// pointer press. Returns false when the current platform/backend cannot
// delegate; callers keep their own fallback.
/** @brief 把拖动交给窗口管理器；Wayland 需当前有效左键按下 serial，不支持返回 false。 */
bool beginWindowMove(Handle window);
/** @brief 把指定边或角的交互缩放交给窗口管理器；不支持返回 false。 */
bool beginWindowResize(Handle window, WindowResizeEdge edge);
/** @brief 为窗口安装框架输入桥接，交由窗口入口调用。 */
void installInputCallbacks(Handle window);
/** @brief 卸载窗口输入桥接，销毁窗口前调用。 */
void uninstallInputCallbacks(Handle window);
/** @brief 按指针比例转换并收集当前窗口的触摸输入。 */
void pollTouchInput(Handle window, float pointerScale);
/** @brief 清理当前窗口触点与手势状态，窗口销毁前调用。 */
void resetTouchInput(Handle window);
/** @brief 查询平台 IME 组合文本和是否仍在组合；不支持时返回 false。 */
bool queryImeComposition(Handle window, std::string& text, bool& composing);

// ---- 自绘窗口壳（undecorated 主窗口的自绘标题栏；DevDesk UAT3 D-R3-1）----
// 与 decorated=false 配套：去掉系统标题栏后，拖拽/双击最大化/边缘 resize 在
// Windows 由本层 WndProc 子类链接管，宿主只声明「哪块区域算标题栏拖拽区」。
// macOS 保持系统标题栏（GLFW borderless 无红绿灯/不可 resize/不可拖拽，
// customWindowChromeSupported() 恒 false，宿主据此不请求 undecorated）。

// 本平台是否支持自绘窗口壳。纯平台查询（无窗口/GL 依赖，可在任何时刻调用）：
// Windows（GLFW，WM_NCHITTEST 接管）与 macOS（GLFW，NSView 覆盖层接管，
// need:140 路线 B）= true；Linux / SDL2 = false。
bool customWindowChromeSupported();

// 自绘窗口钮是否由平台层（macOS NSView 覆盖层）承担渲染与交互：macOS = true
//（宿主 DSL 只画品牌文本，钮热区让位给系统层）；Windows = false（宿主 DSL
// 画钮，本层 WM_NCHITTEST 接管）。纯平台查询。
bool customWindowChromeButtonsNative();

// 窗口控制三键的运行时动作（自绘标题栏按钮消费；等价系统标题栏语义，两后端均可用）。
// restoreWindow 同时承担「还原最大化」与「解除最小化」两个语义（GLFW/SDL 同构）。
void maximizeWindow(Handle window);
void restoreWindow(Handle window);
void iconifyWindow(Handle window);
// 窗口当前是否最大化（自绘按钮切换 maximize/还原图标用；handle 空恒 false）。
bool windowIsMaximized(Handle window);
// 主窗是否处于原生全屏（mac 原生 fullscreen / Windows 亦返回 false）。
// 宿主据此在自绘壳全屏态让出标题条占位（need:140）。
bool windowIsFullscreen(Handle window);

// 标题栏命中（物理像素，左上原点）：true = 拖拽区 → HTCAPTION。仅 Windows；
// 边缘热区优先于本回调；主线程高频调用须快返回；空 handler = 卸载。
using CaptionHitTestHandler = std::function<bool(int x, int y, int width, int height, bool maximized)>;
void setWindowCaptionHitTestHandler(Handle window, CaptionHitTestHandler handler, bool resizable);

// 模态拖拽循环的活渲染回调（真机反馈「窗体缩放很卡」修复）：SC_SIZE/SC_MOVE
// 模态循环阻塞在事件泵的消息派发里（glfwWaitEvents 不返回），主渲染循环回不
// 了环——期间零帧渲染、DWM 只能拉伸上一帧（卡顿/模糊根因）。壳子类在
// WM_ENTERSIZEMOVE..WM_EXITSIZEMOVE 区间内的每个 WM_SIZE/WM_MOVE（几何已
// 落定后）重入调用本回调渲染一帧；区间外（程序化 SetWindowPos）不触发，主循
// 环既有渲染路径零行为变化。回调在主线程 WndProc 内触发，必须快速返回（禁
// 等待/事件泵/长任务）。须在 setWindowCaptionHitTestHandler 之后注册（仅自绘
// 壳窗口存在模态拖拽循环，其余注册为无操作）；空函数 = 注销。非 Windows 平
// 台无该模态循环问题，恒无操作。
using LiveRenderHandler = std::function<void()>;
void setWindowLiveRenderHandler(Handle window, LiveRenderHandler handler);

// 最小化裁决：SC_MINIMIZE 前询问，true = 吞掉；非 Windows 无操作。
using MinimizeRequestHandler = std::function<bool()>;
void setWindowMinimizeRequestHandler(Handle window, MinimizeRequestHandler handler);

// 标题区双击裁决：true = 宿主接管，不执行默认最大化/还原；非 Windows 无操作。
using CaptionDoubleClickHandler = std::function<bool()>;
void setWindowCaptionDoubleClickHandler(Handle window, CaptionDoubleClickHandler handler);

// macOS 自绘窗口壳（need:140 路线 B）：隐藏原生红绿灯 + NSView 覆盖层自绘钮/
// 拖拽/双击 + 重挂钩子；色值经 setCustomTitlebarSkin 注入（宿主主题 token）。
// 仅 macOS 实装，其余平台无操作；install 须在窗口 show 之前调用（首帧无闪现）。
// 详见 core/platform/window_effect.h 同名契约区。
void installCustomWindowChrome(Handle window);
void setCustomTitlebarSkin(Handle window, const core::platform::CustomTitlebarSkin& skin);
// 自绘壳「整窗面」+ 指针回调（仅 macOS，须先 installCustomWindowChrome）：true 时
// 覆盖层撑满整窗、钮区隐藏、reapply 不回落 40pt；非 macOS/未装壳无操作。
void setCustomWindowChromeSurface(Handle window, bool fullWindow,
                                  core::platform::CustomChromeSurfaceCallbacks callbacks);

} // namespace core::window
