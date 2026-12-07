#pragma once

#include "eui/app.h"
#include "eui/async.h"
#include "eui/platform.h"

#include "core/hotkey/global_hotkey.h"

#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <utility>

namespace app {

struct DslAppConfig {
    std::string titleValue = "App";
    std::string pageIdValue = "app";
    std::string appIdValue;
    eui::Color clearColorValue = {0.16f, 0.18f, 0.20f, 1.0f};
    int windowWidthValue = 800;
    int windowHeightValue = 600;
    // true 时 windowWidth/HeightValue 按 compose 逻辑单位解释（logicalWindowSize() 置位）。
    bool logicalWindowSizeValue = false;
    int windowXValue = 0;
    int windowYValue = 0;
    bool windowPositionSetValue = false;
    int minWindowWidthValue = 0;
    int minWindowHeightValue = 0;
    int maxWindowWidthValue = 0;
    int maxWindowHeightValue = 0;
    bool resizableValue = true;
    bool focusOnShowValue = true;  // 主窗 show 时是否夺取前台焦点（need376）
    bool highDpiValue = true;
    bool decoratedValue = true;
    bool transparentValue = false;
    bool alwaysOnTopValue = false;
    bool maximizedValue = false;
    bool darkTitleBarValue = false;
    core::platform::WindowEffect windowEffectValue = core::platform::WindowEffect::None;
    float uiScaleValue = 1.0f;
#if defined(EUI_DEBUG_BUILD)
    bool showDebugStatsInTitleValue = true;
    bool showDebugOverlayValue = true;
#else
    bool showDebugStatsInTitleValue = false;
    bool showDebugOverlayValue = false;
#endif
    double debugTitleIntervalValue = 1.0;
    std::function<void(eui::Ui&, const eui::Screen&)> debugOverlayCompose;
    double fpsValue = 90.0;
    std::string iconPathValue = "assets/icon.png";
    std::string textFontFileValue;
    std::string iconFontFileValue;
    bool trayEnabledValue = false;
    std::string trayTitleValue;
    std::string trayIconPathValue;
    std::vector<core::platform::TrayMenuItem> trayMenuValue;
    bool trayKeepDefaultMenuValue = true;
    core::platform::TrayMenuRequestedHandler trayMenuRequestedHandlerValue;
    std::function<void(const eui::KeyEvent&)> keyEventHandler;
    std::function<void(const core::hotkey::HotKey&)> globalHotKeyHandler;
    std::function<void()> startHandler;
    std::function<void()> shutdownHandler;
    std::function<void(const std::string&)> openFileHandler;
    // 自绘窗口壳的标题栏命中回调（主窗口安装）：返回 true = 该点属标题栏
    // 拖拽区。仅 customWindowChromeSupported() 平台生效；坐标为逻辑单位
    //（CaptionHitQuery 注释见 eui/app.h）。回调主线程触发，须快速返回
    std::function<bool(const CaptionHitQuery&)> captionHitTestHandlerValue;
    // 首帧启动隐藏查询（托盘态启动：OS 关联启动 .md / --minimized）。非空且
    // 首帧 ready 时返回 true = 主窗不调 glfwShowWindow，直接落托盘态
    //（hiddenToTray），托盘左键/Show 菜单照常唤起（bug259-A：旧路径首帧无条件
    // show，宿主 compose 里再 closeMainWindow 藏回，主窗闪现一帧被用户看见）。
    // 宿主须在 app run 前完成旗标捕获；返回值只消费一次。
    std::function<bool()> mainWindowStartHiddenProvider;

    DslAppConfig& title(std::string value) { titleValue = std::move(value); return *this; }
    DslAppConfig& pageId(std::string value) { pageIdValue = std::move(value); return *this; }
    DslAppConfig& appId(std::string value) { appIdValue = std::move(value); return *this; }
    DslAppConfig& clearColor(const eui::Color& value) { clearColorValue = value; return *this; }
    DslAppConfig& background(const eui::Color& value) { return clearColor(value); }
    DslAppConfig& windowSize(int width, int height) {
        windowWidthValue = width;
        windowHeightValue = height;
        logicalWindowSizeValue = false;
        return *this;
    }
    DslAppConfig& logicalWindowSize(int width, int height) {
        windowWidthValue = width;
        windowHeightValue = height;
        logicalWindowSizeValue = true;
        return *this;
    }
    DslAppConfig& windowWidth(int value) { windowWidthValue = value; return *this; }
    DslAppConfig& windowHeight(int value) { windowHeightValue = value; return *this; }
    DslAppConfig& windowPosition(int x, int y) {
        windowXValue = x;
        windowYValue = y;
        windowPositionSetValue = true;
        return *this;
    }
    DslAppConfig& centerWindow() {
        windowPositionSetValue = false;
        return *this;
    }
    DslAppConfig& minWindowSize(int width, int height) {
        minWindowWidthValue = width;
        minWindowHeightValue = height;
        return *this;
    }
    DslAppConfig& maxWindowSize(int width, int height) {
        maxWindowWidthValue = width;
        maxWindowHeightValue = height;
        return *this;
    }
    DslAppConfig& resizable(bool value = true) { resizableValue = value; return *this; }
    /**
     * @brief 主窗显示时不抢前台焦点（GLFW_FOCUS_ON_SHOW=0）。
     *
     * 用途：测试驱动 / 截图工具这类「自己跑自己的、不该打断用户打字」的宿主
     *（DevDesk need376：全量测试有 13 个 ui_driver 场景串行跑，每个都抢焦点就是
     * 连续 13 次打断输入）。窗口照常可见、照常渲染，只是不夺取键盘焦点。
     */
    DslAppConfig& focusOnShow(bool value = true) { focusOnShowValue = value; return *this; }
    DslAppConfig& highDpi(bool value = true) { highDpiValue = value; return *this; }
    DslAppConfig& decorated(bool value = true) { decoratedValue = value; return *this; }
    /** @brief 请求带 alpha 的 framebuffer（自绘圆角窗口）。平台不支持时 framebufferTransparent 返回 false。 */
    DslAppConfig& transparent(bool value = true) { transparentValue = value; return *this; }
    DslAppConfig& alwaysOnTop(bool value = true) { alwaysOnTopValue = value; return *this; }
    DslAppConfig& maximized(bool value = true) { maximizedValue = value; return *this; }
    /**
     * @brief 标题栏深色模式（窗口非客户区随深浅主题联动，启动时快照）。
     *
     * 仅 Windows（DWMWA_USE_IMMERSIVE_DARK_MODE，Win11 22000+）生效，其他平台
     * 静默忽略。运行时切换请用 app::setTitleBarAppearance（即时生效，
     * 覆盖本启动快照并作用于主窗口 + 全部存活子窗口）。
     */
    DslAppConfig& darkTitleBar(bool value = true) { darkTitleBarValue = value; return *this; }
    /**
     * @brief 窗口效果（启动快照，磨砂设计 Phase B）。
     *
     * 非 None 时主窗口以透明帧缓冲创建（GLFW_TRANSPARENT_FRAMEBUFFER；
     * SDL2 无逐像素透明 flag，Vulkan 在 Windows 上 compositeAlpha 普遍
     * OPAQUE——两者降级 None），clearColor 的 alpha < 1 即整体半透；Acrylic/
     * Mica 的 DWM backdrop 应用在 Phase C。透明 hint 是创建期属性不可关闭，
     * 运行时「任何档 ↔ 关」通过把 clearColor alpha 拉回 1 视觉等价实现，
     * 不重建窗口。Vulkan 后端在 Windows 上降级为 None。半透像素的
     * premultiplied 合成修正由 GL 后端自动完成（对 alpha=1 恒等）。
     */
    DslAppConfig& windowEffect(core::platform::WindowEffect value) {
        windowEffectValue = value;
        return *this;
    }
    DslAppConfig& uiScale(float value) {
        uiScaleValue = value > 0.0f ? value : 1.0f;
        return *this;
    }
    DslAppConfig& showDebugStatsInTitle(bool value = true) {
        showDebugStatsInTitleValue = value;
        return *this;
    }
    DslAppConfig& debugTitleInterval(double value) {
        debugTitleIntervalValue = std::isfinite(value) && value > 0.0 ? value : 1.0;
        return *this;
    }
    DslAppConfig& showDebugOverlay(bool value = true) {
        showDebugOverlayValue = value;
        return *this;
    }
    DslAppConfig& onDebugOverlay(std::function<void(eui::Ui&, const eui::Screen&)> callback) {
        debugOverlayCompose = std::move(callback);
        return *this;
    }
    DslAppConfig& fps(double value) { fpsValue = value; return *this; }
    DslAppConfig& mainWindowStartHidden(std::function<bool()> provider) {
        mainWindowStartHiddenProvider = std::move(provider);
        return *this;
    }
    DslAppConfig& iconPath(std::string value) { iconPathValue = std::move(value); return *this; }
    DslAppConfig& textFont(std::string value) { textFontFileValue = std::move(value); return *this; }
    DslAppConfig& iconFont(std::string value) { iconFontFileValue = std::move(value); return *this; }
    DslAppConfig& fonts(std::string textFont, std::string iconFont = {}) {
        textFontFileValue = std::move(textFont);
        iconFontFileValue = std::move(iconFont);
        return *this;
    }
    DslAppConfig& tray(bool value = true) {
        trayEnabledValue = value;
        return *this;
    }
    DslAppConfig& trayTitle(std::string value) {
        trayTitleValue = std::move(value);
        return *this;
    }
    DslAppConfig& trayIcon(std::string value) {
        trayIconPathValue = std::move(value);
        return *this;
    }
    /**
     * @brief 自定义托盘菜单（text 为 "-" 表示分隔线）。
     *
     * 默认保留内置 Show/Exit 项；keepDefault=false 时仅显示自定义项
     * （此时需自行提供退出入口）。空列表等效于不调用（回退默认菜单）。
     * 菜单回调在主线程触发，可在回调里安全更新 UI 状态并 requestUpdate()。
     */
    DslAppConfig& trayMenu(std::vector<core::platform::TrayMenuItem> items, bool keepDefault = true) {
        trayMenuValue = std::move(items);
        trayKeepDefaultMenuValue = keepDefault;
        return *this;
    }
    /**
     * @brief 托盘菜单接管回调（当前仅 Windows 触发；见
     *        core::platform::setTrayMenuRequestedHandler 语义）。
     *
     * 托盘按下（左/右键）时先于原生菜单弹出调用 handler(x, y, leftButton)：
     * 返回 true = 上层已自行展示菜单（如 components::showStyledMenu），原生
     * 菜单跳过；返回 false = 照常弹 trayMenu() 注册的原生菜单（降级路径）。
     * 坐标为光标物理像素，主线程回调。未注册 = 行为与本参数不存在时一致。
     */
    DslAppConfig& onTrayMenu(std::function<bool(int x, int y, bool leftButton)> handler) {
        trayMenuRequestedHandlerValue = std::move(handler);
        return *this;
    }
    DslAppConfig& onKeyEvent(std::function<void(const eui::KeyEvent&)> handler) {
        keyEventHandler = std::move(handler);
        return *this;
    }
    /**
     * @brief 全局热键回调（need556）：宿主经 core::hotkey::registerHotKey
     * 注册的组合触发时，事件队列由主循环每帧 drain 后统一回调本 handler
     *（占位注册形态：registerHotKey 传空 cb，触发走这里集中分发）。
     *
     * 回调在主线程（drain 点 = 帧开始、pollOpenFiles 旁），可以安全切换
     * 页面/窗口显隐。未注册 = 行为与本参数不存在时一致。
     */
    DslAppConfig& onGlobalHotKey(std::function<void(const core::hotkey::HotKey&)> handler) {
        globalHotKeyHandler = std::move(handler);
        return *this;
    }
    /**
     * @brief 打开文件回调：Finder 双击 / 右键「打开方式」/ 拖到 Dock 图标 / 系统打开请求。
     *
     * 回调在主线程、每帧的输入处理之前触发（早于 compose），可以安全地切换页面或加载数据。
     * macOS 走 kAEOpenDocuments Apple Event；其他平台目前不会触发（队列 API 仍可用）。
     */
    DslAppConfig& onOpenFile(std::function<void(const std::string& path)> handler) {
        openFileHandler = std::move(handler);
        return *this;
    }
    /** @brief 主窗口和 Runtime 初始化后、首次 compose 前，在 UI/渲染线程调用一次。 */
    DslAppConfig& onStart(std::function<void()> handler) {
        startHandler = std::move(handler);
        return *this;
    }
    /** @brief UI/渲染线程退出回调，在主窗口 GPU 设备销毁前释放应用资源引用。 */
    DslAppConfig& onShutdown(std::function<void()> handler) {
        shutdownHandler = std::move(handler);
        return *this;
    }
    /**
     * @brief 自绘窗口壳：主窗口标题栏命中回调（与 decorated(false) 配套）。
     *
     * 回调对每次鼠标移动触发（WM_NCHITTEST），返回 true 即该点为拖拽区
     *（HTCAPTION）——系统原生接管拖拽/Aero Snap；双击最大化与边缘八向
     * resize 由框架层自理，回调只管「这块是不是标题栏」。入参为客户区
     * 逻辑坐标（CaptionHitQuery）。仅 customWindowChromeSupported() 平台
     * 安装；不支持平台设置本回调无效果（窗口也不应请求 undecorated）。
     */
    DslAppConfig& onCaptionHitTest(std::function<bool(const CaptionHitQuery&)> handler) {
        captionHitTestHandlerValue = std::move(handler);
        return *this;
    }
};

struct DslWindowConfig {
    std::string titleValue = "Window";
    std::string pageIdValue = "window";
    eui::Color clearColorValue = {0.16f, 0.18f, 0.20f, 1.0f};
    int windowWidthValue = 640;
    int windowHeightValue = 420;
    // true 时 windowWidth/HeightValue 按 compose 逻辑单位解释（logicalWindowSize() 置位）。
    bool logicalWindowSizeValue = false;
    // 最小/最大尺寸约束（0 = 不约束，与 WindowCreateRequest 同语义）。
    // 只做透传：底层 window_backend.cpp 早已调 glfwSetWindowSizeLimits，
    // 缺的是 DSL 这一层通道（记事本模块 need263 需要 720×480 下限，
    // 否则可拖到任意小、断点布局失效）。
    int minWidthValue = 0;
    int minHeightValue = 0;
    int maxWidthValue = 0;
    int maxHeightValue = 0;
    bool modalValue = false;
    // ---- 子窗口配置（桌宠设计 §2.6 G1/G2/G4/G5）----
    int windowXValue = 0;
    int windowYValue = 0;
    bool windowPositionSetValue = false;
    bool decoratedValue = true;
    bool alwaysOnTopValue = false;
    bool resizableValue = true;
    bool focusOnShowValue = true;
    bool clickThroughValue = false;
    bool hideFromTaskbarValue = false;
    bool transparentFramebufferValue = false;
    bool ignoreClearColorOverrideValue = false;
    // nullopt = 跟随全局档位；显式值 = 本窗口固定档位（见 windowEffect()）
    std::optional<core::platform::WindowEffect> windowEffectOverrideValue;
    // nullopt = 跟随全局标题栏外观；显式值 = 本窗口内容是否延伸进标题栏
    //（见 titlebarExtendContent()）
    std::optional<bool> titlebarExtendContentValue;
    std::function<void(core::window::Handle)> windowCreatedHandler;
    std::function<void(core::window::Handle)> windowDestroyedHandler;
    // 子窗口关闭裁决回调（need272）：关闭请求（点 X / Alt+F4 /
    // requestWindowClose）到达时先问它——返回 true = 允许关闭，false =
    // 拦截本次关闭（窗口保留，可弹「未保存」确认）。仅子窗路径生效。
    std::function<bool(core::window::Handle)> closeRequestedHandler;
    std::function<void(core::window::Handle, bool focused)> windowFocusChangedHandler;

    DslWindowConfig& title(std::string value) { titleValue = std::move(value); return *this; }
    DslWindowConfig& pageId(std::string value) { pageIdValue = std::move(value); return *this; }
    DslWindowConfig& clearColor(const eui::Color& value) { clearColorValue = value; return *this; }
    DslWindowConfig& background(const eui::Color& value) { return clearColor(value); }
    DslWindowConfig& windowSize(int width, int height) {
        windowWidthValue = width;
        windowHeightValue = height;
        return *this;
    }
    /** @brief 初始客户区使用 compose 逻辑单位；继承主应用的 uiScale。 */
    DslWindowConfig& logicalWindowSize(int width, int height) {
        windowSize(width, height); logicalWindowSizeValue = true; return *this;
    }
    /** @brief 设置初始客户区宽度，保留当前原生或逻辑尺寸模式。 */
    DslWindowConfig& windowWidth(int value) { windowWidthValue = value; return *this; }
    /** @brief 设置初始客户区高度，保留当前原生或逻辑尺寸模式。 */
    DslWindowConfig& windowHeight(int value) { windowHeightValue = value; return *this; }
    /**
     * @brief 窗口最小尺寸（拖拽/程序化缩放的硬下限；0 = 不约束）。
     * 透传到 WindowCreateRequest.minWidth/minHeight → 后端 glfwSetWindowSizeLimits。
     */
    DslWindowConfig& minSize(int width, int height) {
        minWidthValue = width;
        minHeightValue = height;
        return *this;
    }
    /** @brief 窗口最大尺寸（0 = 不约束）。 */
    DslWindowConfig& maxSize(int width, int height) {
        maxWidthValue = width;
        maxHeightValue = height;
        return *this;
    }
    DslWindowConfig& windowPosition(int x, int y) {
        windowXValue = x;
        windowYValue = y;
        windowPositionSetValue = true;
        return *this;
    }
    /** @brief 指定子窗口是否阻止父窗口输入。 */
    DslWindowConfig& modal(bool value = true) { modalValue = value; return *this; }
    /** @brief 无边框（GLFW_DECORATED=0；桌宠/覆盖类窗口） */
    DslWindowConfig& decorated(bool value = true) { decoratedValue = value; return *this; }
    /** @brief 置顶（GLFW_FLOATING；失焦仍保持置顶） */
    DslWindowConfig& alwaysOnTop(bool value = true) { alwaysOnTopValue = value; return *this; }
    DslWindowConfig& resizable(bool value = true) { resizableValue = value; return *this; }
    /** @brief 显示时不抢前台焦点（GLFW_FOCUS_ON_SHOW=0；SDL2 后端忽略） */
    DslWindowConfig& focusOnShow(bool value = true) { focusOnShowValue = value; return *this; }
    /**
     * @brief 创建期整窗鼠标穿透（GLFW_MOUSE_PASSTHROUGH，仅无边框窗口生效）。
     * 运行时切换用 core::window::setWindowMousePassthrough。
     */
    DslWindowConfig& clickThrough(bool value = true) { clickThroughValue = value; return *this; }
    /**
     * @brief 任务栏/Alt+Tab 隐藏（Windows WS_EX_TOOLWINDOW；macOS/Linux
     * 静默降级——子窗口本就不进 Dock）。
     */
    DslWindowConfig& hideFromTaskbar(bool value = true) { hideFromTaskbarValue = value; return *this; }
    /**
     * @brief 逐像素透明帧缓冲（GLFW_TRANSPARENT_FRAMEBUFFER，创建期属性）。
     *
     * clearColor alpha=0 的 sprite 覆盖窗（桌宠）必设：不透明帧缓冲上透明底
     * 呈现为黑底。与 app 级窗口效果档位解耦（setWindowEffect(None) 不影响
     * 本窗口的透明能力）；Vulkan/SDL2 后端静默降级。
     */
    DslWindowConfig& transparentFramebuffer(bool value = true) {
        transparentFramebufferValue = value;
        return *this;
    }
    /**
     * @brief 不跟随 app::setClearColor 的全局广播（默认 false = 跟随）。
     * 桌宠这类自管背景色的覆盖窗口（clearColor alpha=0 的 sprite 窗）应设
     * true，否则全局主题/窗口效果切档会把透明底冲成主窗口底色。
     */
    DslWindowConfig& ignoreClearColorOverride(bool value = true) {
        ignoreClearColorOverrideValue = value;
        return *this;
    }
    /**
     * @brief 本窗口的窗口效果（DWM backdrop）档位，不跟随全局切换。
     *
     * 默认（不调用）= 跟随 app::setWindowEffect 的全局广播与启动档位。
     * 自管背景的覆盖窗（桌宠 sprite 窗：clearColor alpha=0 逐像素透出
     * 桌面）应显式传 None——否则全局磨砂/半透档会把系统 backdrop 材质
     * 画在窗口后面，透明像素透出的是材质色（灰）而非桌面。透明帧缓冲
     * hint 由 transparentFramebuffer(true) 单独保证，不受本档位影响。
     */
    DslWindowConfig& windowEffect(core::platform::WindowEffect value) {
        windowEffectOverrideValue = value;
        return *this;
    }
    /**
     * @brief 本窗口是否把内容延伸进标题栏（FSCV），不跟随全局设置。
     *
     * 默认（不调用）= 跟随全局 TitleBarAppearance（宿主主窗自绘壳会把
     * extendContentIntoTitleBar 设为全局真，glfw_app_main 建子窗/运行时联动
     * 都会继承它）。独立普通窗（如记事本窗）需要原生标题栏条（标题文字 +
     * 交通灯在条内、GL 内容从条下开始）应传 false——否则全局自绘壳态会把
     * 子窗铺成满窗内容、交通灯叠进客户区（bug282）。
     */
    DslWindowConfig& titlebarExtendContent(bool value) {
        titlebarExtendContentValue = value;
        return *this;
    }
    /** @brief 子窗口创建成功回调（Handle 可用于 setWindowPos / 穿透切换等） */
    DslWindowConfig& onWindowCreated(std::function<void(core::window::Handle)> handler) {
        windowCreatedHandler = std::move(handler);
        return *this;
    }
    /**
     * @brief 子窗口销毁前回调（与 onWindowCreated 对称；传入句柄在回调
     * 期间仍有效，回调返回后窗口即被销毁）。覆盖所有销毁路径
     *（requestWindowClose / 窗口关闭事件（Alt+F4）/ 应用退出）。
     * 典型用途：宿主清空缓存的窗口句柄，避免悬垂引用。
     */
    DslWindowConfig& onWindowDestroyed(std::function<void(core::window::Handle)> handler) {
        windowDestroyedHandler = std::move(handler);
        return *this;
    }
    /**
     * @brief 子窗口关闭裁决回调（need272）：关闭请求（点 X / Alt+F4 /
     * requestWindowClose）到达时先问它——返回 true = 允许关闭（继续原
     * prune/destroy 逻辑），false = 拦截本次关闭（窗口保留，可弹「未保存」
     * 确认，用户确认后再调 core::window::requestWindowClose）。仅子窗路径
     * 生效；主窗托盘语义不经过此回调。主线程触发，不得在回调内等待。
     */
    DslWindowConfig& onCloseRequested(std::function<bool(core::window::Handle)> handler) {
        closeRequestedHandler = std::move(handler);
        return *this;
    }
    /**
     * @brief 窗口焦点变化回调（WM_KILLFOCUS / WM_ACTIVATE(deactivate) /
     *        焦点转到其他窗口，经平台 focus 事件统一抽象）。
     *
     * focused=false 在失焦当拍同步触发（早于任何 compose 轮询）——弹出类
     * 窗口（styledMenu 独立菜单窗等）用它做「点击别处即收」的直连关闭链，
     * 不再依赖「失焦→请求重绘→下一帧 compose 检查」的轮询链（托盘驻留等
     * 场景下 compose 会被饿死，菜单不消失）。回调内可安全调用
     * core::window::requestWindowClose（Windows 走 WM_CLOSE 置 shouldClose，
     * 真正销毁仍由主循环 prune 统一做，不在回调内销毁窗口）。主线程触发。
     */
    DslWindowConfig& onWindowFocusChanged(std::function<void(core::window::Handle, bool focused)> handler) {
        windowFocusChangedHandler = std::move(handler);
        return *this;
    }
    /** @brief 绑定键盘逻辑键回调；文字与 IME 输入走独立接口。 */
    DslWindowConfig& onKeyEvent(std::function<void(const eui::KeyEvent&)> handler) {
        keyEventHandler = std::move(handler);
        return *this;
    }
    std::function<void(const eui::KeyEvent&)> keyEventHandler;
};

/** @brief 由应用实现并返回生命周期稳定的启动配置引用。 */
const DslAppConfig& dslAppConfig();
/** @brief 由应用声明本帧界面；screen 为当前可用逻辑尺寸。 */
void compose(eui::Ui& ui, const eui::Screen& screen);

/** @brief 提交子窗口创建请求；composeFn 在子窗口的 UI 更新阶段执行。 */
void openWindow(const DslWindowConfig& config, DslWindowCompose composeFn);
/** @brief 提交子窗口创建请求；composeFn 在子窗口的 UI 更新阶段执行。 */
void openWindow(const char* title, int width, int height, DslWindowCompose composeFn);

} // namespace app
