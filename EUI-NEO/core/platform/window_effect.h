// core/platform/window_effect.h
// 窗口非客户区（标题栏）外观的平台无关接口。
// 设计来源：docs/superpowers/specs/2026-09-22-eui-window-frost-design.md Phase A
//（DevDesk 需要标题栏主题联动：深浅主题切换即时影响窗体顶部标题栏区域）。
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>

namespace core::platform {

// 窗口效果（磨砂设计文档 §3.1）。Phase B 落地 Transparent（透明帧缓冲 +
// clearColor alpha 半透）；Acrylic/Mica 的 DWM backdrop 应用在 Phase C
//（applyWindowEffect），枚举值先占位以稳定 WindowCreateRequest ABI。
enum class WindowEffect {
    None,        // 实色窗口（默认，行为与历史版本逐像素一致）
    Transparent, // 透明帧缓冲，clearColor alpha < 1 时整体半透
    Acrylic,     // DWM SYSTEMBACKDROP TRANSIENTWINDOW（Phase C）
    Mica,        // DWM SYSTEMBACKDROP MAINWINDOW（Phase C）
    MicaAlt      // DWM SYSTEMBACKDROP TABBEDWINDOW（Phase C）
};

// 标题栏外观。Phase A 只做深浅开关；customColor 预留自定义标题栏底色
//（Windows DWMWA_CAPTION_COLOR），默认不启用——留 API 不默认用，backdrop /
// 材质贯通标题栏时应让系统自绘（Phase C 起见）。
struct TitleBarAppearance {
    bool dark = false;
    bool customColor = false;     // true 时把 colorAbgr 设为标题栏底色
    std::uint32_t colorAbgr = 0;  // COLORREF（0x00BBGGRR）；0xFFFFFFFF 复位系统默认
    // 自定义底色的 alpha（0..1，缺省 1 = 不透明）。Windows 的 DWMWA_CAPTION_COLOR
    // 没有 alpha 概念（忽略本字段）；macOS 用它把标题栏底做到与内容区**同透明度**
    //（宿主窗口效果档：实色 1.0 / 半透 0.90 / 磨砂 0.55，即窗口 clearColor 的 alpha）。
    float colorAlpha = 1.0f;
    // macOS 专属：把**内容区延伸进标题栏**（NSWindowStyleMaskFullSizeContentView）。
    // 关（默认）：标题栏是 AppKit 非客户区，宿主的逐帧绘制进不去 → 标题栏只能是
    //     一块静态底色，与内容区里流动的背景割裂。
    // 开：contentView 铺满整窗，GL 视图的 frame 同步放大 → GLFW 的窗口/帧缓冲尺寸
    //     一并放大 → 宿主的绘制坐标系覆盖标题栏，背景连续。
    // Windows 无对应概念（自绘标题栏本就在客户区内），忽略此字段。
    bool extendContentIntoTitleBar = false;

    friend bool operator==(const TitleBarAppearance& a, const TitleBarAppearance& b) {
        return a.dark == b.dark && a.customColor == b.customColor &&
               a.colorAbgr == b.colorAbgr && a.colorAlpha == b.colorAlpha &&
               a.extendContentIntoTitleBar == b.extendContentIntoTitleBar;
    }
    friend bool operator!=(const TitleBarAppearance& a, const TitleBarAppearance& b) {
        return !(a == b);
    }
};

// 把标题栏外观应用到平台原生窗口句柄（Windows: HWND；其他平台/SDL2 后端由
// 调用方决定是否传入）。幂等、可运行时反复调用；返回是否实际生效
//（平台/系统版本不支持或句柄无效 → false，静默降级不抛不刷日志）。
bool applyTitleBarAppearance(void* nativeWindowHandle, const TitleBarAppearance& appearance);

// 把窗口效果（DWM backdrop 档位）应用到平台原生窗口句柄（磨砂设计 Phase C）。
// None/Transparent 显式设 DWMSBT_NONE（关 backdrop，透明/实色由帧缓冲 hint 与
// clearColor alpha 决定）；Acrylic/Mica/MicaAlt 设对应 SYSTEMBACKDROP 材质。
// 幂等、可运行时反复调用；返回是否实际生效（系统 < Win11 22621、非 Windows
// 平台或句柄无效 → false，静默降级不抛不刷日志；能力缓存避免逐帧重试）。
bool applyWindowEffect(void* nativeWindowHandle, WindowEffect effect);

// ---- 材质窗不透明度（运行时可设；宿主滑杆的取值源）----
// 磨砂材质档（Acrylic/Mica 族）的整层不透明度：Windows = WS_EX_LAYERED +
// LWA_ALPHA 均匀层叠（字节 = 值×255 四舍五入）；macOS = 内容区与标题栏条两处
// NSVisualEffectView 的 alphaValue。None/Transparent 档材质不在合成链，值 inert。
// 缺省 240/255（≈0.94 不透明，桌面透出 6%）。setMaterialWindowOpacity 钳 [0,1]
// 存值并递增 revision，**不在此重挂**——重挂走 GLFW 主循环 revision 漏斗
//（glfw_app_main.cpp：revision 变更即强制重应用 applyWindowEffect，幂等，与
// setWindowEffect「下一帧应用」同语义）。SDL2 后端无该漏斗：切值后宿主须显式
// 重调 setWindowEffect 才重挂。
void setMaterialWindowOpacity(float opacity);
float materialWindowOpacity();
std::uint64_t materialWindowOpacityRevision();

namespace detail {
inline std::atomic<float>& materialOpacityValue() {
    // inline 函数内 static 跨 TU 单实例（C++ 语义保证），win/mac/stub 三实现共享
    static std::atomic<float> value{240.0f / 255.0f};
    return value;
}
inline std::atomic<std::uint64_t>& materialOpacityRevisionCounter() {
    static std::atomic<std::uint64_t> revision{0};
    return revision;
}
}  // namespace detail

inline void setMaterialWindowOpacity(float opacity) {
    const float clamped = opacity < 0.0f ? 0.0f : (opacity > 1.0f ? 1.0f : opacity);
    detail::materialOpacityValue().store(clamped, std::memory_order_relaxed);
    detail::materialOpacityRevisionCounter().fetch_add(1, std::memory_order_relaxed);
}
inline float materialWindowOpacity() {
    return detail::materialOpacityValue().load(std::memory_order_relaxed);
}
inline std::uint64_t materialWindowOpacityRevision() {
    return detail::materialOpacityRevisionCounter().load(std::memory_order_relaxed);
}

// ---- macOS 自绘窗口壳（need:140 路线 B：隐藏红绿灯 + NSView 层叠自绘钮）----
// 机制全在本平台层（window_effect_macos.mm）：三钮 setHidden:YES（禁 removeFromSuperview，
// 保 performClose/performMiniaturize 语义）+ 覆盖层 NSView 渲染彩点钮/拖拽/双击 +
// 全屏进出/setTitle/styleMask 变更的重挂钩子。色值零硬编码，宿主经 setCustomTitlebarSkin
// 注入主题 token。非 macOS 平台全部无操作（宿主按 customWindowChromeOverlaySupported()
// 分流，Windows 走既有 WM_NCHITTEST 自绘壳，行为不变）。

// 单钮皮肤：normal/hover/pressed 三态底色 + stroke（1px 常驻描边，= hover 深档）。
struct CustomTitlebarButtonSkin {
    std::uint32_t normal = 0;   // 0xRRGGBBAA
    std::uint32_t hover = 0;
    std::uint32_t pressed = 0;
    std::uint32_t stroke = 0;
};

// 三钮皮肤 + 关闭钮符号色（白）+ 失焦灰点色（宿主 textDisabled）。
struct CustomTitlebarSkin {
    CustomTitlebarButtonSkin close;
    CustomTitlebarButtonSkin minimize;
    CustomTitlebarButtonSkin fullscreen;
    std::uint32_t closeSymbol = 0;  // 关闭钮 hover/pressed 符号色（符号最小化/全屏钮=底色挖空）
    std::uint32_t unfocused = 0;    // 窗口非 key 时三钮统一灰点
    // 常态图标色（Windows 同款线性钮必需）：常态无底色 → 图标必须常驻可见。
    // 0 = 沿用旧彩点语义（非 hover 态不画图标）。
    std::uint32_t iconNormal = 0;
    // hover 时非关闭钮的图标色：hover 有底色，图标须用高对比深色才可见
    //（旧「符号=底色挖空」在矩形底色上同色自盖 = 图标消失，2026-11-06 老板实测）。
    std::uint32_t iconHover = 0;
    friend bool operator==(const CustomTitlebarSkin& a, const CustomTitlebarSkin& b) {
        const auto eq = [](const CustomTitlebarButtonSkin& x, const CustomTitlebarButtonSkin& y) {
            return x.normal == y.normal && x.hover == y.hover && x.pressed == y.pressed &&
                   x.stroke == y.stroke;
        };
        return eq(a.close, b.close) && eq(a.minimize, b.minimize) &&
               eq(a.fullscreen, b.fullscreen) && a.closeSymbol == b.closeSymbol &&
               a.unfocused == b.unfocused && a.iconNormal == b.iconNormal &&
               a.iconHover == b.iconHover;
    }
    friend bool operator!=(const CustomTitlebarSkin& a, const CustomTitlebarSkin& b) {
        return !(a == b);
    }
};

// 本平台是否由平台层承担自绘窗口钮的渲染与交互（macOS = true，NSView 覆盖层；
// Windows = false——自绘钮由宿主 DSL 绘制、WM_NCHITTEST 接管）。纯平台查询。
bool customWindowChromeOverlaySupported();

// 注入/更新自绘钮皮肤（宿主主题切换后调用；幂等）。仅 macOS 实装，其他平台无操作。
void setCustomTitlebarSkin(void* nativeWindowHandle, const CustomTitlebarSkin& skin);

// 安装自绘窗口壳：隐藏原生三钮 + 挂覆盖层 + 挂重挂钩子。须在窗口 show 之前调用
//（启动首帧无红绿灯闪现）。幂等、仅 macOS 实装，其他平台无操作；仅主窗调用
//（macOS 子窗不套自绘壳，保留系统标题栏——开放 6a/6b 留 PM 拍板）。
void installCustomWindowChrome(void* nativeWindowHandle);

// 自绘壳「整窗面」模式（仅 macOS）：true = 覆盖层撑满整窗、钮区隐藏并重摆；
// false = 默认 40pt 条带、回调不触发（行为不变）。回调客户区逻辑点（左上原点）。
struct CustomChromeSurfaceCallbacks {
    std::function<void(double x, double y)> onHover;        // 指针在本面上移动
    std::function<void()> onPress;                          // 左键在本面上按下
    std::function<void()> onRelease;                        // 左键抬起/拖动/取消，按压反馈收口
    std::function<void()> onDoubleClick;                    // 左键双击本面
    std::function<void()> onHoverEnd;                       // 指针离开本面
    // 右键抬键本面；坐标为屏幕物理像素（菜单锚口径，与 lParam 同空间）。
    // Windows 实现（bug#595）；mac 覆盖层未接线（默认空 = 不触发）。
    std::function<void(double screenX, double screenY)> onContextMenu;
};
// 设置/清除整窗面模式与回调（幂等；未装覆盖层时无操作）。
void setCustomWindowChromeSurface(void* nativeWindowHandle, bool fullWindow,
                                  CustomChromeSurfaceCallbacks callbacks);

// 原生矩形/激活来源（仅 macOS；纯 C++ 后端不得引 AppKit）。坐标同 setWindowRect；
// false = 未落位（空句柄/尺寸非正）。
bool setNativeWindowRect(void* nativeWindowHandle, int x, int y, int width, int height);
// key 是否由窗内按下引起（当拍调用）；无法判定 = false
bool nativeWindowActivatedByPointerPress(void* nativeWindowHandle);

// WindowEffect → DWM_SYSTEMBACKDROP_TYPE 值（纯函数，单测/实现共用）。
// spike 结论（2026-09-22）：DWMSBT_AUTO(0) 不可靠（只画默认标题栏后面、可能
// 被内部启发式关掉），必须显式选 NONE/材质档之一。
inline int systemBackdropValue(WindowEffect effect) {
    switch (effect) {
    case WindowEffect::Mica:    return 2; // DWMSBT_MAINWINDOW
    case WindowEffect::Acrylic: return 3; // DWMSBT_TRANSIENTWINDOW
    case WindowEffect::MicaAlt: return 4; // DWMSBT_TABBEDWINDOW
    default:                    return 1; // DWMSBT_NONE（None/Transparent：显式关）
    }
}

// applyWindowEffect 返回 false 时的降级语义（纯函数，单测/主循环共用）：
// 透明帧缓冲 hint 在创建期开启且不可逆——hint 实际生效（含 GLFW 静默回查通过）
// 则视觉上仍是 Transparent 半透档，否则 None。与请求的档位无关（失败的请求
// 只剩「能透/不能透」两种落点）。
inline WindowEffect degradedWindowEffect(WindowEffect /*desired*/, bool transparentFramebufferActive) {
    return transparentFramebufferActive ? WindowEffect::Transparent : WindowEffect::None;
}

// applyWindowEffect 的判定纯函数（debt268 P2-4 抽取，单测/实现共用）：
// 「材质挂过」（per-hwnd materialAppliedMap，见 window_effect_win.cpp）× 目标
// SYSTEMBACKDROP 值 → 行为枚举。键语义：写过含 NONE 在内的任何 SYSTEMBACKDROP
// 都会让 DWM 接管合成、拒收后续 blur-behind（Win11 24H2 实测），故「从未写过」
// 的窗口在关材质档必须完全不动该属性。
enum class BackdropTransition {
    KeepUntouched,   // 从未挂材质 + 关材质档：完全不动 SYSTEMBACKDROP（保 GLFW 创建期逐像素 alpha）
    ApplyMaterial,   // 从未挂材质 + 材质档：写档位并置「已挂」
    SwitchMaterial,  // 已挂材质 + 材质档：换档位，「已挂」保持
    ReleaseMaterial, // 已挂材质 + 关材质档：写 NONE 关材质 + AUTO(0) 复位 + blur-behind 恢复
};
inline BackdropTransition backdropTransitionFor(bool materialApplied,
                                                int backdropValue) {
    const bool none = backdropValue == systemBackdropValue(WindowEffect::None);
    if (materialApplied) {
        return none ? BackdropTransition::ReleaseMaterial
                    : BackdropTransition::SwitchMaterial;
    }
    return none ? BackdropTransition::KeepUntouched
                : BackdropTransition::ApplyMaterial;
}
// 过渡后的「材质挂过」标记（KeepUntouched 不写表，调用方原值恒 false）。
inline bool materialAppliedAfter(BackdropTransition transition) {
    return transition == BackdropTransition::ApplyMaterial ||
           transition == BackdropTransition::SwitchMaterial;
}

// 窗口销毁清 per-hwnd 材质态（debt268 P2-2）：HWND 数值销毁后可能被系统复用成
// 新窗，materialAppliedMap 残留会让复用窗误走「已挂材质」路径（半透偶发变实色
// 的根因之一）。GLFW 销毁路径（window_backend.cpp destroyWindow）在 HWND 失效
// 前调用；与 uninstallChromeHitTest 同缝同语义。仅 Windows 实装。
void clearWindowMaterialState(void* nativeWindowHandle);

// macOS 侧补充说明（2026-09-29 真机取证定案）：
// 1. `applyTitleBarAppearance` 在 macOS 有实现（不再是恒 false）：appearance.dark →
//    `[NSWindow setAppearance: Aqua/DarkAqua]`，与 Windows 侧 `DWMWA_USE_IMMERSIVE_
//    DARK_MODE` 同语义（标题栏深浅跟随**宿主主题**而非系统外观）。customColor 在
//    macOS 同样生效（不再是「无对应 API、忽略」）：窗口背景 = 该色（含 colorAlpha）
//    + `titlebarAppearsTransparent=YES` → 标题栏区域透出窗口背景色 = 宿主主题底色，
//    与内容区同色（DevDesk 需求「标题栏和 content 融为一体」）。
//    调用方 `applyTitleBarAppearanceToWindow` 是 void、丢弃返回值，故返回值语义变化
//    无调用方需要改。
// 2. 标题栏（非客户区）**不由本平台层自绘**，窗口背景色有两条互斥取值（见
//    window_effect_macos.mm 的 applyFallbackTitleBarBackground 注释）：宿主给了
//    customColor → 用它（标题栏 = 内容区底色）；没给 → 「全透明但非 clear」色，让
//    AppKit 恢复画自画标题栏材质 —— AppKit 对背景为 clearColor 的非不透明窗不画
//    标题栏底，整条标题栏会透出桌面/下层窗口（黑壁纸下与「全透明」无异，用户原始
//    投诉即此）。两条取值下标题栏都不再是「恒纯白」。
// 3. 曾试 `NSWindowStyleMaskFullSizeContentView` + 容器 + 主题色条底让材质贯通标题栏，
//    真机实测 FSCV 把 GL surface 整体下移一个标题栏高（32pt，内容位移/底部被裁/留
//    全透明空带），与「内容区几何零位移」冲突 → 撤回；材质贯通标题栏属已知未解需求，
//    证据与候选方案见 docs/平台能力.md「窗口效果」。
// 4. macOS 上 `GLFW_TRANSPARENT_FRAMEBUFFER` 由 `![NSWindow isOpaque]` 推导，而 GL
//    后端把该属性缓存在首帧选 blit 路径 —— 平台层不得在运行期改 `isOpaque`。
// 5. 已知残差（真机实测，详见 docs/平台能力.md）：窗口背景同时位于 GL 内容之后，
//    故内容区不透明度 = 1−(1−clearAlpha)(1−colorAlpha) ≥ 标题栏（半透档 0.99 vs
//    0.90）；磨砂档内容区的 NSVisualEffectView 材质本身不透明（1.00）而标题栏取
//    clearAlpha=0.55。三档中最贴合的仍是实色档（标题栏与内容区逐项相同）。

} // namespace core::platform
