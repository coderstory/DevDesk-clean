// core/platform/window_effect_macos.mm —— macOS 窗口磨砂实现
//（2026-09-28 macos-three-features 设计 §5.2；磨砂全链见
// 2026-09-22-eui-window-frost-design.md）
//
// 视图结构（2026-09-29 二版，**材质贯通标题栏 + 几何零位移**）：
//   material 档：① 内容区 = 一版结构（contentView 换成材质视图，GL 视图降为其子
//                  视图、frame 恒等于客户端矩形，一字不动）
//                ② 标题栏 = 额外一条同材质的 NSVisualEffectView，作为内容区材质的
//                  子视图顶出内容矩形那一条 —— 让标题栏与内容区走同一套合成
//   None/实色档：两处材质视图都摘除；GL 视图始终是 contentView（GLFW 创建期结构）
// 这样 GLFW 的窗口/帧缓冲尺寸（都读 [window->ns.view frame]）与 compose 侧
// logical 尺寸在任何档位下都不变；标题栏条只占非客户区那一条，不碰 GL 几何。
//（为什么需要标题栏条、挂哪儿、两次失败的结构尝试：见 attachMaterialView 注释。）
//
// 标题栏（非客户区）**不由本层自绘**，靠三处窗口属性让 AppKit 把标题栏画对
//（真机取证定案，详证见 docs/平台能力.md「macOS 标题栏底机制」）：
//  1. 窗口背景不能是 `[NSColor clearColor]`：AppKit 对背景为 clearColor 的非不透明窗
//     **不画标题栏底**，整条标题栏（含交通灯那行）透出桌面/下层窗口，黑壁纸下与
//     「全透明」无异 —— 用户原始投诉即此。两种取值：宿主给了自定义底色（customColor）
//     就用它（含 alpha，标题栏与内容区同色同透明度，DevDesk 需求「和 content 融为一体」）；
//     没给就退回「全透明但非 clear」的具体色（alpha=0，不引入任何着色）。
//  2. 给了自定义底色时另把 `titlebarAppearsTransparent` 设为 YES：AppKit 不画自画
//     标题栏材质 → 标题栏区域直接透出上面的窗口背景色（= 内容区底色）；未给自定义
//     色时该位为 NO，标题栏由 AppKit 材质画出。二版起标题栏底下还垫着本层的
//     NSVisualEffectView（material 档），故标题栏观感 = 材质叠窗口背景色，与内容区同源。
//  3. `applyTitleBarAppearance` 落到窗口 `NSAppearance`（浅 Aqua / 深 DarkAqua）：
//     标题栏材质/交通灯默认只跟随**系统外观**，应用浅色 + 系统深色时标题栏发暗，
//     同样像「全透明」；设窗口外观后即跟随宿主主题（Windows 侧同语义 =
//     USE_IMMERSIVE_DARK_MODE）。
// 曾尝试 `NSWindowStyleMaskFullSizeContentView` + contentView 容器 + 主题色条底让材质
// 贯通标题栏 —— 真机实测 **FSCV 会把 GL surface 整体下移一个标题栏高（32pt）**：内容
// 位移、底部被裁、标题栏与内容间留全透明空带（亮段 114/219pt → 143/244pt；空带
// 66..95pt）。二分实测容器重挂载本身不偏移 → 偏移由 FSCV 引入且无法从本侧可靠纠正，
// 故**不启用 FSCV**（几何零位移优先）。二版改用「材质视图当 NSThemeFrame 底层兄弟」
// 达成同一目的，不碰 FSCV、不碰 GL 视图（见 attachMaterialView 注释）。
//
// 不引任何 vibrancy crate（设计 D-2）：ObjC++ 直挂 NSVisualEffectView。
// Tahoe 风险门（设计 D-3）：挂载失败（异常/无效句柄）→ 返回 false → 上层既有
// 降级链（glfw_app_main applyWindowEffectToWindow → degradedWindowEffect →
// activeWindowEffect 回写）自动降级 Transparent，不崩、不阻塞。
#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>

#include "platform.h"
#include "window_effect.h"

#include <cstdio>
#include <cstdlib>

// 标题栏条材质视图必须**事件透明**：它铺在红绿灯/标题底下，一旦参与命中判定就会
// 吃掉标题栏拖拽、双击缩放与按钮点击（命中判定落到它下面的 NSThemeFrame / 按钮视图
// 才是 AppKit 原生行为）。视图本身只负责画，不需要接收任何事件。
// ⚠ 只给标题栏条用：内容区材质是 contentView（GL 视图的父视图），覆写它的 hitTest
// 会让整棵内容区子树收不到鼠标事件（真机实测侧边栏点击全失效）。
@interface EUIPassthroughMaterialView : NSVisualEffectView
@end

@implementation EUIPassthroughMaterialView
- (NSView*)hitTest:(NSPoint)point {
    (void)point;
    return nil;
}
@end

// ---- 自绘窗口壳覆盖层（need:140 路线 B）----
// 条带 40 逻辑 px（与宿主 titlebarHeight() 契约同值）；左缘三钮热区 46×40 连排
// x∈[0,138)，其余整条 = 拖拽/双击区。覆盖层位于 GL 视图上方，吞掉条带事件不转
// responder 链 → GLFW 输入层从未进入按下态，无「mouse-up 不送达」问题。
const void* kCustomChromeOverlayKey = &kCustomChromeOverlayKey;
@class EUIWindowChromeOverlayView;

// 主题皮肤快照（宿主经 setCustomTitlebarSkin 注入；主线程单线程读写）
core::platform::CustomTitlebarSkin g_titlebarSkin;
// 已挂覆盖层弱引用集合（按窗口关联对象各存一份，此处只做皮肤更新广播；weak 表
// 随窗口释放自动清空——不学全局单例，互抢教训见 kMaterialViewKey 注释）
NSHashTable* g_chromeOverlays;

namespace core::platform {
NSColor* euiChromeColor(std::uint32_t rgba);
void euiChromeButtonColors(NSInteger kind, BOOL pressed, BOOL active, BOOL focused,
                           std::uint32_t& fill, std::uint32_t& symbol);
std::uint32_t euiChromeStrokeFor(NSInteger kind);
}  // namespace core::platform

constexpr CGFloat kChromeBarHeight = 40.0;
constexpr CGFloat kChromeButtonW = 46.0;
constexpr CGFloat kChromeButtonCount = 3.0;
constexpr CGFloat kChromeDotDiameter = 12.0;
constexpr CGFloat kChromeSymbolSize = 8.0;

// 三钮重隐（幂等）：setHidden:YES 禁 removeFromSuperview（remove 后
// standardWindowButton 返 nil、performClose/performMiniaturize 蜂鸣——Apple 语义）。
// Tietze 实证：改 .resizable / styleMask 变更 / setTitle: 会自动重显已隐藏钮，
// 所有重挂钩子都汇到这里。
// macOS 全屏规则（老板 2026-11-06）：全屏态**交还系统**——显示原生红绿灯，
// 由 AppKit 自己处理「鼠标移到屏幕顶部浮现系统标题栏」的原生行为；不自绘任何
// 全屏退出钮。非全屏态才隐藏原生钮、用自绘两钮（Windows 同款）。
// macOS 全屏规则（老板 2026-11-06）：全屏态必须撤掉自绘壳的 FSCV 三连，
// 让 AppKit 用**原生全屏标题栏**（鼠标移顶部浮现，内含红绿灯 + 标题）。
// 不撤的话 titlebarAppearsTransparent + titleVisibility=Hidden 会让全屏条
// 透明且无内容 = 「浮现出来啥都没有」。
void euiApplyFullscreenTitlebar(NSWindow* nsWindow, BOOL fullscreen) {
    if (nsWindow == nil) {
        return;
    }
    // **幂等闩（P0 回归修复 2026-11-06）**：本函数被 euiChromeReapply 调用，而
    // reapply 挂在 NSWindowDidUpdateNotification = 每事件循环触发。无条件调
    // setStyleMask: 会每帧重建窗口视图层级 → UI 全部点击失效（老板实测）。
    // 只在「全屏态相对上次记录发生变化」时才真正切换 styleMask。
    static const void* kAppliedFullscreenKey = &kAppliedFullscreenKey;
    NSNumber* applied = objc_getAssociatedObject(nsWindow, kAppliedFullscreenKey);
    if (applied != nil && applied.boolValue == (fullscreen != NO)) {
        return;  // 状态未变：不碰 styleMask
    }
    objc_setAssociatedObject(nsWindow, kAppliedFullscreenKey, @(fullscreen != NO),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (fullscreen) {
        // 撤自绘壳三连 → 系统全屏条恢复原生外观与红绿灯
        [nsWindow setTitlebarAppearsTransparent:NO];
        [nsWindow setTitleVisibility:NSWindowTitleVisible];
        NSUInteger mask = [nsWindow styleMask];
        mask &= ~NSWindowStyleMaskFullSizeContentView;
        [nsWindow setStyleMask:mask];
    } else {
        [nsWindow setStyleMask:[nsWindow styleMask] | NSWindowStyleMaskFullSizeContentView];
        [nsWindow setTitlebarAppearsTransparent:YES];
        [nsWindow setTitleVisibility:NSWindowTitleHidden];
    }
}

void euiSetNativeWindowButtonsHidden(NSWindow* nsWindow, BOOL hidden) {
    if (nsWindow == nil) {
        return;
    }
    NSButton* buttons[3] = {
        [nsWindow standardWindowButton:NSWindowCloseButton],
        [nsWindow standardWindowButton:NSWindowMiniaturizeButton],
        [nsWindow standardWindowButton:NSWindowZoomButton],
    };
    for (NSButton* button : buttons) {
        if (button != nil && button.isHidden != hidden) {
            button.hidden = hidden;
        }
    }
}

// 兼容旧调用名（drawRect 兜底防线用）：非全屏才隐藏
void euiHideNativeWindowButtons(NSWindow* nsWindow) {
    if (nsWindow == nil) {
        return;
    }
    const bool fullscreen =
        ([nsWindow styleMask] & NSWindowStyleMaskFullScreen) != 0;
    if (!fullscreen) {
        euiSetNativeWindowButtonsHidden(nsWindow, YES);
    }
}

// 幂等重挂：重隐三钮 + overlay frame 同步 + 重绘（全屏中 overlay 保持退场）。
// 定义在 OverlayView @implementation 之后（需完整类型）；此前仅前向声明。
void euiChromeReapply(NSWindow* nsWindow);

@interface EUIWindowChromeButtonView : NSView
@property (nonatomic, assign) NSInteger kind;  // 0=close 1=minimize 2=fullscreen 3=exit-fullscreen
@end

@implementation EUIWindowChromeButtonView {
    BOOL _hovered;
    BOOL _pressed;
    NSTrackingArea* _tracking;
}

- (BOOL)isFlipped {
    return YES;  // 顶左坐标，与宿主 DSL 布局同系
}

- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_tracking != nil) {
        [self removeTrackingArea:_tracking];
    }
    _tracking = [[NSTrackingArea alloc]
        initWithRect:self.bounds
             options:NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways
               owner:self
            userInfo:nil];
    [self addTrackingArea:_tracking];
}

- (void)mouseEntered:(NSEvent*)event {
    (void)event;
    _hovered = YES;
    [self setNeedsDisplay:YES];
}

- (void)mouseExited:(NSEvent*)event {
    (void)event;
    _hovered = NO;
    _pressed = NO;
    [self setNeedsDisplay:YES];
}

// 首点仅激活（macOS 原生语义）：非 key 窗首次点击只激活窗口，不触发钮动作。
- (void)mouseDown:(NSEvent*)event {
    (void)event;
    NSWindow* win = self.window;
    if (win != nil && !win.keyWindow) {
        [win makeKeyWindow];
        return;
    }
    _pressed = YES;
    [self setNeedsDisplay:YES];
}

- (void)mouseUp:(NSEvent*)event {
    if (!_pressed) {
        return;
    }
    _pressed = NO;
    [self setNeedsDisplay:YES];
    NSWindow* win = self.window;
    if (win == nil) {
        return;
    }
    NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    if (!NSPointInRect(point, self.bounds)) {
        return;  // 按住拖出 = 取消
    }
    switch (self.kind) {
    case 0:
        // performClose: → GLFW windowShouldClose delegate → 宿主 close 回调（可 veto）
        [win performClose:nil];
        break;
    case 1:
        [win miniaturize:nil];  // = glfwIconifyWindow 同链（cocoa_window.m miniaturize:）
        break;
    default:
        [win toggleFullScreen:nil];
        break;
    }
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSWindow* win = self.window;
    // 兜底防线：drawRect 顺带确认钮隐藏态（Tietze 重显的最后一道网）
    euiHideNativeWindowButtons(win);
    const bool focused = win != nil && win.keyWindow;
    uint32_t fill = 0, symbol = 0;
    const bool active = focused && (_hovered || _pressed);
    core::platform::euiChromeButtonColors(self.kind, _pressed, active, focused, fill,
                                          symbol);
    if (fill == 0 && symbol == 0) {
        return;  // 主题未注入：不画（避免黑块），色值到达后下一帧补
    }
    NSRect bounds = self.bounds;
    CGFloat cx = bounds.size.width / 2.0;
    CGFloat cy = bounds.size.height / 2.0;

    // Windows 同款（need:140，老板 2026-11-06 改口径）：整格矩形底（常态透明，
    // hover 灰底 / 关闭钮 hover 红底）+ 居中线性图标。取代原红绿灯圆点+描边。
    if (focused && fill != 0) {
        // 底色内缩 2px：贴窗口右缘的钮若整格铺满，hover 块会顶到窗口边界
        //（老板 2026-11-06 实测「跑窗口外面」）；内缩留呼吸位也与 Windows 观感一致
        [core::platform::euiChromeColor(fill) setFill];
        NSRectFill(NSInsetRect(bounds, 2.0, 2.0));
    }

    // 图标：色取 symbol（失焦态=textDisabled 灰）
    NSBezierPath* glyph = [NSBezierPath bezierPath];
    glyph.lineWidth = 1.2;
    [core::platform::euiChromeColor(symbol) setStroke];
    CGFloat s = kChromeSymbolSize / 2.0;
    if (self.kind == 0) {
        // 关闭 = ×
        [glyph moveToPoint:NSMakePoint(cx - s, cy - s)];
        [glyph lineToPoint:NSMakePoint(cx + s, cy + s)];
        [glyph moveToPoint:NSMakePoint(cx - s, cy + s)];
        [glyph lineToPoint:NSMakePoint(cx + s, cy - s)];
    } else if (self.kind == 1) {
        // 最小化 = −
        [glyph moveToPoint:NSMakePoint(cx - s, cy)];
        [glyph lineToPoint:NSMakePoint(cx + s, cy)];
    } else {
        // 最大化/还原 = 空心方框（Windows 同款语义；mac 走 zoom）
        [glyph appendBezierPathWithRect:NSMakeRect(cx - s, cy - s, s * 2.0, s * 2.0)];
    }
    [glyph stroke];
}

// VoiceOver（F-07）：随 NSView 层叠免费拿的可达性
- (BOOL)isAccessibilityElement {
    return YES;
}

- (NSAccessibilityRole)accessibilityRole {
    return NSAccessibilityButtonRole;
}

- (NSString*)accessibilityLabel {
    return self.kind == 0 ? @"关闭" : (self.kind == 1 ? @"最小化" : @"全屏");
}

@end

@interface EUIWindowChromeOverlayView : NSView
// 整窗面模式的指针回调（仅 fullWindow 模式触发）
- (void)setSurfaceCallbacks:(const core::platform::CustomChromeSurfaceCallbacks&)callbacks;
- (void)setSurfaceMode:(BOOL)fullWindow;
- (BOOL)isSurfaceMode;
@end

@implementation EUIWindowChromeOverlayView {
    // true = 整窗面；reapply 读它，防 resize 回落条带
    BOOL _surfaceMode;
    core::platform::CustomChromeSurfaceCallbacks _surfaceCallbacks;
    NSTrackingArea* _surfaceTracking;
}

- (BOOL)isFlipped {
    return YES;
}

- (void)setSurfaceMode:(BOOL)fullWindow {
    _surfaceMode = fullWindow;
    if (self.window != nil) {
        euiChromeReapply(self.window);
    }
}

- (BOOL)isSurfaceMode {
    return _surfaceMode;
}

- (void)setSurfaceCallbacks:(const core::platform::CustomChromeSurfaceCallbacks&)callbacks {
    _surfaceCallbacks = callbacks;
}

// ActiveAlways：非 key 窗也收 mouseMoved；bounds 变化重装
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_surfaceTracking != nil) {
        [self removeTrackingArea:_surfaceTracking];
    }
    _surfaceTracking = [[NSTrackingArea alloc]
        initWithRect:self.bounds
             options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited |
                     NSTrackingActiveAlways
               owner:self
            userInfo:nil];
    [self addTrackingArea:_surfaceTracking];
}


// 条带其余区域归本层；条带之外必须透给 GL 视图（P0：曾整窗吞掉事件）
- (NSView*)hitTest:(NSPoint)point {
    // **P0 根因修复（2026-11-06 老板实测「整个窗体双击都全屏 / 点击全无反应」）**：
    // 旧实现 `return hit != nil ? hit : self` —— 当点落在本视图 frame 之外时
    // [super hitTest:] 返回 nil，旧代码仍返回 self ⇒ **整个窗口的点击都被本层吞掉**。
    // 正确语义：点不在条带内一律返回 nil（事件穿透给 GL 内容视图）。
    // 注意 point 是**父视图坐标系**，故用 self.frame 判定（不是 bounds）。
    if (!NSPointInRect(point, self.frame)) {
        return nil;
    }
    NSView* hit = [super hitTest:point];
    return hit != nil ? hit : self;   // 条带内空白区归本层（拖拽/双击）
}

- (void)mouseMoved:(NSEvent*)event {
    if (_surfaceMode && _surfaceCallbacks.onHover) {
            NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
        _surfaceCallbacks.onHover(p.x, p.y);
    }
}

// 离开本面：宿主复位 hover 底色
- (void)mouseExited:(NSEvent*)event {
    (void)event;
    if (_surfaceMode && _surfaceCallbacks.onHoverEnd) {
        _surfaceCallbacks.onHoverEnd();
    }
}

- (void)mouseDown:(NSEvent*)event {
    NSWindow* win = self.window;
    if (win == nil) {
        return;
    }
    // 整窗面：先通知宿主，单击再交系统原生拖拽
    if (_surfaceMode) {
        if (_surfaceCallbacks.onPress) {
            _surfaceCallbacks.onPress();
        }
        if (event.clickCount >= 2) {
            // 双击不进拖拽模态循环（否则宿主展开后被拖走）
            if (_surfaceCallbacks.onDoubleClick) {
                _surfaceCallbacks.onDoubleClick();
            }
            return;
        }
        [win performWindowDragWithEvent:event];
        return;
    }
    if (event.clickCount >= 2) {
        // 老板 2026-11-06 最终口径：双击标题栏 = 进/出全屏（与 Windows 双击=
        // 最大化/还原 对应；Windows 侧无全屏钮，mac 侧亦不设全屏钮）。
        // 全屏态下 overlay 保留在条带位置，双击仍可达 → 可再次双击退出。
        [win toggleFullScreen:nil];
        return;
    }
    [win performWindowDragWithEvent:event];
}

// 重挂钩子统一入口：全屏进出 / resize / key 变化 / 系统属性变更 / title KVO
- (void)chromeWindowNotification:(NSNotification*)notification {
    // 遮挡状态翻转（锁屏 / 被完全遮挡 / 切回原 Space）时主循环通常正阻塞在等
    // 事件，而这类翻转本身可能不产生任何 NSEvent：不在这里请求一帧，挂在帧上
    // 的重估就要等到下一次用户输入才发生。本回调由 AppKit 在主线程派发。
    if ([notification.name isEqualToString:NSWindowDidChangeOcclusionStateNotification]) {
        core::platform::requestUiUpdate();
    }
    euiChromeReapply(self.window);
}

- (void)dealloc {
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    // 非 ARC：带 C++ 成员须显式回父类
    [super dealloc];
}

@end

// 幂等重挂（定义在此：需 OverlayView 完整类型；被通知回调与 install 调用）
void euiChromeReapply(NSWindow* nsWindow) {
    if (nsWindow == nil) {
        return;
    }
    const bool isFullscreenNow =
        ([nsWindow styleMask] & NSWindowStyleMaskFullScreen) != 0;
    // 全屏=交还系统（撤 FSCV 三连 + 显示原生钮，AppKit 管顶部浮现标题栏）；
    // 非全屏=自绘壳（加回 FSCV 三连 + 隐藏原生钮）
    euiApplyFullscreenTitlebar(nsWindow, isFullscreenNow ? YES : NO);
    euiSetNativeWindowButtonsHidden(nsWindow, isFullscreenNow ? NO : YES);
    EUIWindowChromeOverlayView* overlay = objc_getAssociatedObject(
        nsWindow, kCustomChromeOverlayKey);
    if (overlay == nil) {
        return;
    }
    const bool fullscreen =
        ([nsWindow styleMask] & NSWindowStyleMaskFullScreen) != 0;
    // 老板 2026-11-06 最终口径：两钮（关/最小）、无全屏钮；全屏走双击标题栏。
    // **全屏态完全交还 macOS**：overlay 整条退场、不画任何自绘钮，原生红绿灯由
    // 上一段恢复可见 → AppKit 自己处理「鼠标移到屏幕顶部浮现系统标题栏」。
    if (overlay.hidden != (BOOL)fullscreen) {
        overlay.hidden = (BOOL)fullscreen;
    }
    if (!fullscreen) {
        NSRect bounds = [nsWindow contentView].bounds;
        // 整窗面优先于条带：撑满整窗、隐藏三钮
        const BOOL surfaceMode = [overlay isSurfaceMode];
        NSRect frame;
        if (surfaceMode) {
            frame = bounds;
            for (NSView* child in overlay.subviews) {
                child.hidden = YES;
            }
        } else {
            frame = overlay.frame;
            frame.size.width = bounds.size.width;
            // 高度必须显式复位：整窗面模式会把 frame 撑成 bounds，高度若不重置
            // 会残留整窗高，条带从标题栏位置向上溢出窗口，两钮落到窗口外看不见
            frame.size.height = kChromeBarHeight;
            frame.origin.y = bounds.size.height - kChromeBarHeight;
            for (NSView* child in overlay.subviews) {
                child.hidden = NO;
            }
        }
        if (!NSEqualRects(frame, overlay.frame)) {
            overlay.frame = frame;
        }
        // setNeedsDisplay 不递归子视图（非 layer-backed view 各有绘制面）：
        // 子钮不重画会出现「注入后仍空点」的时序缺帧
        [overlay setNeedsDisplay:YES];
        for (NSView* child in overlay.subviews) {
            [child setNeedsDisplay:YES];
        }
    }
}

namespace core::platform {

namespace {

// —— 材质 alpha 取值 ——
// ⚠️ 与宿主 clearColor alpha 是**两层叠加**，调观感时只能动一层：
//   窗口最终不透明度 ≈ clearColorAlpha + (1 − clearColorAlpha) × materialAlphaValue
// 磨砂档取值改运行时可设：core::platform::materialWindowOpacity()（缺省 240/255，
// 与 Win 侧 LWA 字节同取值源；宿主改值经 GLFW 主循环 revision 漏斗触发
// attachMaterialView 幂等更新两处 alphaValue）。
// 半透档：DevDesk 映射 WindowEffect::None（显式关 backdrop）→ 材质视图整条摘除
// → kTranslucentMaterialAlpha 在 DevDesk 的半透档**不参与合成**，该档观感 100%
// 由 clearColor alpha 决定（要更不透明只能改 DevDesk 侧那个数）。此值仅在宿主
// 显式请求 WindowEffect::Transparent 档时生效。
constexpr float kTranslucentMaterialAlpha = 0.4f;

// 关联对象键：状态按窗口各存一份（进程级单例会让多窗互抢同一视图——桌宠子窗
// apply(None) 曾把主窗已挂的材质视图摘走，真机取证见提交说明）
const void* kMaterialViewKey = &kMaterialViewKey;             // 内容区材质 NSVisualEffectView
const void* kHostedContentViewKey = &kHostedContentViewKey;   // GLFWContentView
const void* kTitleBarMaterialKey = &kTitleBarMaterialKey;     // 标题栏条材质视图
const void* kTitleBarColorKey = &kTitleBarColorKey;           // NSNumber(BOOL) 已设自定义底色

// —— 诊断（EUI_FX_DEBUG=1 时输出 stderr）——
// macOS 窗口效果没有可断言的客观量可看（材质是否真挂上、几何是否位移），且
// screencapture 曾长期被 TCC 拦——诊断行即为验收手段：[fxdiag] 每行含不透明度/
// 背景/标题栏透明位/styleMask/窗口 frame/客户端矩形/内容视图与 GL 视图 frame/
// 材质参数，可逐条判定「哪一层生效、几何有没有动」。
bool fxDebug() {
    static const bool enabled = []() {
        const char* v = std::getenv("EUI_FX_DEBUG");
        return v != nullptr && *v != '\0';
    }();
    return enabled;
}

const char* fxCls(NSView* view) {
    return view == nil ? "(nil)" : [[[view class] description] UTF8String];
}

void fxRectTo(char* out, size_t size, NSRect rect) {
    std::snprintf(out,
                  size,
                  "(%.0f,%.0f,%.0f,%.0f)",
                  (double)NSMinX(rect),
                  (double)NSMinY(rect),
                  (double)NSWidth(rect),
                  (double)NSHeight(rect));
}

void fxColorDescTo(char* out, size_t size, NSColor* color) {
    if (color == nil) {
        std::snprintf(out, size, "(nil)");
        return;
    }
    NSColor* srgb = [color colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
    if (srgb == nil) {
        std::snprintf(out, size, "%s", [[color description] UTF8String]);
        return;
    }
    std::snprintf(out,
                  size,
                  "srgb(%.3f,%.3f,%.3f,%.3f)",
                  (double)[srgb redComponent],
                  (double)[srgb greenComponent],
                  (double)[srgb blueComponent],
                  (double)[srgb alphaComponent]);
}

void fxDump(const char* tag, NSWindow* w) {
    if (!fxDebug()) {
        return;
    }
    NSVisualEffectView* material = objc_getAssociatedObject(w, kMaterialViewKey);
    NSVisualEffectView* tbMaterial = objc_getAssociatedObject(w, kTitleBarMaterialKey);
    NSView* content = [w contentView];
    NSView* glSuper = content != nil ? [content superview] : nil;
    char winFrame[64];
    char contentRect[64];
    char layoutRect[64];
    char contentFrame[64];
    char glSuperFrame[64];
    char materialFrame[64];
    char tbMaterialFrame[64];
    char bgDesc[96];
    fxRectTo(winFrame, sizeof(winFrame), [w frame]);
    fxRectTo(contentRect, sizeof(contentRect), [w contentRectForFrameRect:[w frame]]);
    fxRectTo(layoutRect, sizeof(layoutRect), [w contentLayoutRect]);
    fxRectTo(contentFrame, sizeof(contentFrame), content != nil ? [content frame] : NSZeroRect);
    fxRectTo(glSuperFrame, sizeof(glSuperFrame), glSuper != nil ? [glSuper frame] : NSZeroRect);
    fxRectTo(materialFrame, sizeof(materialFrame),
             material != nil ? [material frame] : NSZeroRect);
    fxRectTo(tbMaterialFrame, sizeof(tbMaterialFrame),
             tbMaterial != nil ? [tbMaterial frame] : NSZeroRect);
    fxColorDescTo(bgDesc, sizeof(bgDesc), [w backgroundColor]);
    std::fprintf(
        stderr,
        "[fxdiag] %s win=%p isOpaque=%d bg=%s bgIsClear=%d tbTransparent=%d styleMask=0x%lx "
        "appearance=%s frame=%s contentRect=%s layoutRect=%s | contentView=%s frame=%s "
        "glSuper=%s frame=%s | material=%p alpha=%.2f onWindow=%d sv=%s frame=%s materialValue=%ld "
        "blending=%ld state=%ld | tbMaterial=%p alpha=%.2f sv=%s frame=%s\n",
        tag,
        (void*)w,
        [w isOpaque] ? 1 : 0,
        bgDesc,
        [[w backgroundColor] isEqual:[NSColor clearColor]] ? 1 : 0,
        [w titlebarAppearsTransparent] ? 1 : 0,
        (unsigned long)[w styleMask],
        [[[w effectiveAppearance] name] UTF8String],
        winFrame,
        contentRect,
        layoutRect,
        fxCls(content),
        contentFrame,
        fxCls(glSuper),
        glSuperFrame,
        (void*)material,
        material != nil ? (double)[material alphaValue] : 0.0,
        (material != nil && [material window] == w) ? 1 : 0,
        fxCls(material != nil ? [material superview] : nil),
        materialFrame,
        material != nil ? (long)[material material] : 0,
        material != nil ? (long)[material blendingMode] : 0,
        material != nil ? (long)[material state] : 0,
        (void*)tbMaterial,
        tbMaterial != nil ? (double)[tbMaterial alphaValue] : 0.0,
        fxCls(tbMaterial != nil ? [tbMaterial superview] : nil),
        tbMaterialFrame);
    std::fflush(stderr);
}

// —— 标题栏底（真机取证 2026-09-29）——
// 窗口带透明帧缓冲 hint 时 GLFW 把窗口背景设成 `[NSColor clearColor]`，而 AppKit
// **对背景为 clearColor 的非不透明窗不画标题栏底** → 整条标题栏（含交通灯那行）
// 透出下层窗口/桌面；在黑壁纸下与「全透明」无法区分（用户原始投诉）。
// —— 内容区延伸进标题栏（FSCV）——
//
// 背景：macOS 的标题栏是 AppKit 非客户区，宿主的逐帧绘制（动态背景）进不去，
// 标题栏只能是 applyTitleBarAppearance 给的一块**静态底色** → 与内容区里流动的
// 背景割裂（用户投诉「标题栏固定白，和窗体不协调」）。
//
// 做法：NSWindowStyleMaskFullSizeContentView + 标题栏透明，让 contentView 铺满
// 整窗；并把 **GL 视图的 frame 同步放大到整窗** —— GLFW 的 _glfwGetWindowSizeCocoa
// 与 _glfwGetFramebufferSizeCocoa 都读 [window->ns.view frame]，故窗口逻辑尺寸与
// 帧缓冲尺寸一并放大，宿主的绘制坐标系随之覆盖标题栏（背景连续）。
//
// 为什么必须显式对齐 frame：FSCV 单独设置时 AppKit 只让 contentView「可以」
// 延伸，不会自动把它和其下的 GL 视图放大 —— 只加 styleMask 会出现「GL 视图仍
// 停在客户区矩形」的不一致（本仓历史记录：只加 styleMask 会让 GL surface 相对
// 窗口偏移一个标题栏高）。显式把两者 frame 对齐到整窗即消除该偏移。
//
// 关联对象标记：本窗口是否已启用 FSCV —— 挂/摘材质视图（attachMaterialView）会
// 重排 contentView 的子视图并改 GL 视图 frame，那一步之后必须重新对齐。
static const void* kExtendContentIntoTitleBarKey = &kExtendContentIntoTitleBarKey;

bool contentExtendsIntoTitleBar(NSWindow* nsWindow) {
    return nsWindow != nil &&
           objc_getAssociatedObject(nsWindow, kExtendContentIntoTitleBarKey) != nil;
}

// 把 contentView 与其下的 GL 视图一并对齐到整窗（幂等，可反复调用）。
void alignContentToFullWindow(NSWindow* nsWindow) {
    if (nsWindow == nil) {
        return;
    }
    NSView* content = [nsWindow contentView];
    if (content == nil) {
        return;
    }
    // contentView 的父是 frameView，其坐标系原点在窗口左上角 —— 故只取 window.frame
    // 的**尺寸**、origin 归零。（直接用 nsWindow.frame 会带上它在屏幕上的位置，
    // 把整个内容视图搬偏。）
    const NSRect winFrame = [nsWindow frame];
    content.frame = NSMakeRect(0.0, 0.0, winFrame.size.width, winFrame.size.height);
    content.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;

    // GL 视图：GLFW 的 GLView（NSOpenGLView 子类）。无材质视图时 contentView 本身
    // 就是它；挂了材质视图时它降为 contentView 的子视图。
    NSView* glView = nil;
    if ([content isKindOfClass:[NSOpenGLView class]]) {
        glView = content;
    } else {
        for (NSView* sub in [content subviews]) {
            if ([sub isKindOfClass:[NSOpenGLView class]]) {
                glView = sub;
                break;
            }
        }
    }
    if (glView != nil) {
        glView.frame = content.bounds;
        glView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    }
    [nsWindow layoutIfNeeded];
}

void enableContentExtensionIntoTitleBar(NSWindow* nsWindow) {
    if (nsWindow == nil) {
        return;
    }
    objc_setAssociatedObject(nsWindow, kExtendContentIntoTitleBarKey, @YES,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    [nsWindow setStyleMask:[nsWindow styleMask] | NSWindowStyleMaskFullSizeContentView];
    [nsWindow setTitlebarAppearsTransparent:YES];
    // 标题文字由宿主自绘（DevDesk 侧栏品牌区），系统标题隐藏避免同名重复；
    // 红绿灯保留（macOS 原生交互语义）。
    [nsWindow setTitleVisibility:NSWindowTitleHidden];
    alignContentToFullWindow(nsWindow);
}

// 两套取值，二者互斥，由 applyTitleBarAppearance 决定：
//   a) 宿主给了自定义底色（customColor）→ 窗口背景 = 该色（含 alpha），标题栏
//      `titlebarAppearsTransparent=YES` → 标题栏区域直接透出窗口背景色，与内容区
//      同色同透明度（DevDesk 需求：三档窗口效果下标题栏都要和 content 融为一体）。
//   b) 宿主没给 → 全透明但非 clearColor 的具体色（alpha=0，不引入任何着色）+ 标题栏
//      恢复 AppKit 自画材质（深浅随窗口 NSAppearance = 宿主主题深浅）。alpha=0 组
//      内容区像素与不设时逐项相同（242,242,238 / 250,249,245）。
// 判据证据（同一构建，磨砂档）：不设时标题栏行 = 下层窗口颜色（浅色窗 250,249,245 /
// 深色窗 59,58,56 随背景变），设 alpha=0 后 = (255,255,255) 恒定（浅色外观）；用
// 半透明红@0.5 做对照时内容区被染成 (242,217,210) → 故兜底必须 alpha=0。
void applyFallbackTitleBarBackground(NSWindow* nsWindow) {
    [nsWindow setBackgroundColor:[NSColor colorWithSRGBRed:0.0
                                                     green:0.0
                                                      blue:0.0
                                                     alpha:0.0]];
}

// 是否已由 applyTitleBarAppearance 挂了宿主自定义标题栏底色（按窗口存，理由同上方
// 材质视图的关联对象）。设了就不许 applyWindowEffect 的 alpha=0 兜底覆盖——那会把
// 底色抹掉退回 AppKit 自画材质（= 本批要修的「标题栏恒纯白、不跟主题」）。
// 两条路径在启动期与运行时都会走（glfw_app_main：先 applyTitleBarAppearanceToWindow
// 再 applyWindowEffectToWindow，标题栏外观变更也早于窗口效果变更块）。
bool hasCustomTitleBarColor(NSWindow* nsWindow) {
    return objc_getAssociatedObject(nsWindow, kTitleBarColorKey) != nil;
}

// 材质视图：按窗口各一份（关联对象挂 NSWindow，随窗口释放）——
NSVisualEffectView* materialViewFor(NSWindow* nsWindow, bool create) {
    if (nsWindow == nil) {
        return nil;
    }
    NSVisualEffectView* view = objc_getAssociatedObject(nsWindow, kMaterialViewKey);
    if (view == nil && create) {
        // ⚠ 内容区材质**必须用普通 NSVisualEffectView**（默认 hitTest）：它同时是
        // contentView（GL 视图的父视图），一旦 hitTest 返回 nil，整棵内容区子树
        // （含 GL 视图）就不再接收鼠标事件——真机实测：侧边栏点击全失效。
        // 事件透明只对「标题栏条」那一份有意义（见 EUIPassthroughMaterialView）。
        view = [[NSVisualEffectView alloc] initWithFrame:NSZeroRect];
        // classic 材质组合（设计 §5.2；⚠️ 材质观感待 Mac 实机定，spec §13-2）：
        // HUDWindow 深色高对比 / UnderWindowBackground 通用背景二选一（可换）
        [view setMaterial:NSVisualEffectMaterialHUDWindow];
        [view setBlendingMode:NSVisualEffectBlendingModeBehindWindow];
        [view setState:NSVisualEffectStateActive];
        [view setAutoresizingMask:NSViewWidthSizable | NSViewHeightSizable];
        objc_setAssociatedObject(nsWindow, kMaterialViewKey, view,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return view;
}

// 标题栏条材质视图（2026-09-29 二版新增）：与内容区材质**同材质/同混合/同 state**，
// 单独一份（frame 只有标题栏那一条），按窗口各存一份（关联对象）。
NSVisualEffectView* titleBarMaterialViewFor(NSWindow* nsWindow, bool create) {
    if (nsWindow == nil) {
        return nil;
    }
    NSVisualEffectView* view = objc_getAssociatedObject(nsWindow, kTitleBarMaterialKey);
    if (view == nil && create) {
        view = [[EUIPassthroughMaterialView alloc] initWithFrame:NSZeroRect];
        [view setMaterial:NSVisualEffectMaterialHUDWindow];
        [view setBlendingMode:NSVisualEffectBlendingModeBehindWindow];
        [view setState:NSVisualEffectStateActive];
        // 贴在标题栏那一条：宽度跟随窗口、下边距弹性 → 窗口变高时留在顶部
        [view setAutoresizingMask:NSViewWidthSizable | NSViewMinYMargin];
        objc_setAssociatedObject(nsWindow, kTitleBarMaterialKey, view,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return view;
}

// 材质挂载/摘除。
//
// 内容区（一版结构保持不动）：材质视图成为 contentView，原 contentView（GL 视图）
// 降为其子视图、frame 保持客户端矩形 —— GLFW 的 _glfwGetWindowSizeCocoa /
// _glfwGetFramebufferSizeCocoa 都读 [window->ns.view frame]，故窗口/帧缓冲/compose
// 逻辑尺寸零位移。摘除时逐字段回滚（GL 视图复位为 contentView）。
//
// 标题栏条（二版新增，**为什么必须加**）：标题栏（非客户区）在二版之前
// **没有任何材质**，它的观感 = 窗口背景色一层（theme×alpha）叠在壁纸上；而内容区
// = clearColor 纱 + 材质 + 窗口背景色三层。alpha 一压低（磨砂档 0.30）两者立刻
// 劈叉：黑壁纸实测标题栏 (75,75,74) vs 内容区 (180,181,179)，差 105/255 —— 观感上
// 标题栏像另一块面板（用户原始投诉）。补上这一条材质后，标题栏与内容区走同一套
// 合成（材质 + 窗口背景色），差值只剩 clearColor 纱那一层（α×|主题色 − 材质输出|），
// 可用两处 alpha 分别标定压到 ≤ 20/255（DevDesk 侧实测 8.7）。
//
// 挂哪儿（2026-09-29 真机取证，两次失败尝试记录在案，勿重走）：
//   ① 不用 FSCV：实测把 GL surface 整体下移 32pt（撤回，见文件头）。
//   ② 不用「把材质视图挂到 NSThemeFrame 上（铺满整窗或只盖标题栏）」：真机实测
//      **AppKit 把窗口标题画到最左缘、与红绿灯重叠**——全窗 / 条状两种 frame ×
//      relativeTo:nil / relativeTo:contentView 两种插入点 × 含/不含 hitTest 覆写，
//      四组合全复现 → 该路线整体弃用。
//   最终采用：内容区那份一字不动（contentView 结构，几何零位移已验收），标题栏条
//   作为**内容区材质的子视图**挂在内容矩形之上（frame.y = 内容高，顶出去那一条，
//   由窗口自身的绘制边界裁剪）→ 不往 NSThemeFrame 里加任何视图，标题布局正常。
//
// 事件：标题栏条铺在红绿灯/标题底下，必须事件透明（EUIPassthroughMaterialView
// 的 hitTest 恒 nil），否则标题栏拖拽会被它吃掉；它 z 序在 GL 视图之上、但在
// titlebar 容器之下 → 按钮与标题仍压在它上面。
bool attachMaterialView(NSWindow* nsWindow, bool enabled, float alpha) {
    if (nsWindow == nil) {
        return false;
    }
    NSVisualEffectView* material = materialViewFor(nsWindow, enabled);
    if (material == nil) {
        if (!enabled) {
            fxDump("material:off", nsWindow);
            return true;   // 未挂且本次要关：无操作（关 backdrop 是受支持操作）
        }
        return false;      // 分配失败 → false → 走既有降级链
    }
    NSVisualEffectView* strip = titleBarMaterialViewFor(nsWindow, enabled);
    if (!enabled) {
        // 摘除两处：标题栏条 + 内容区材质（后者要把 GL 视图复位为 contentView）
        if (strip != nil && [strip superview] != nil) {
            [strip removeFromSuperview];
        }
        if ([nsWindow contentView] == material) {
            NSView* hosted = objc_getAssociatedObject(material, kHostedContentViewKey);
            if (hosted != nil) {
                [hosted removeFromSuperview];
                [nsWindow setContentView:hosted];
                objc_setAssociatedObject(material, kHostedContentViewKey, nil,
                                         OBJC_ASSOCIATION_ASSIGN);
            } else {
                [material removeFromSuperview];
            }
        } else {
            [material removeFromSuperview];
        }
        fxDump("material:off", nsWindow);
        return true;
    }
    NSView* content = [nsWindow contentView];
    if (content == nil || strip == nil) {
        return false;   // 异常窗口形态 → false → 走既有降级链
    }
    if (content == material) {
        // 已挂（幂等重复 apply）：只更新两处透明度
        [material setAlphaValue:alpha];
        [strip setAlphaValue:alpha];
        fxDump("material:on:update", nsWindow);
        return true;
    }
    // —— 内容区：一版结构 ——
    const NSRect clientRect = [content frame];
    [material setAlphaValue:alpha];
    [nsWindow setContentView:material];       // 材质视图占内容矩形，不侵入标题栏
    [content setAutoresizingMask:NSViewWidthSizable | NSViewHeightSizable];
    [content setFrame:NSMakeRect(0.0, 0.0, NSWidth(clientRect), NSHeight(clientRect))];
    [material addSubview:content];
    objc_setAssociatedObject(material, kHostedContentViewKey, content,
                             OBJC_ASSOCIATION_ASSIGN);
    // —— 标题栏条：材质视图挂在内容区材质之上（子视图），frame 顶出内容矩形 ——
    // ⚠ 不挂 NSThemeFrame：真机实测**任何**额外挂在 NSThemeFrame 上的子视图都会让
    // AppKit 把窗口标题画到最左缘、与红绿灯重叠（全窗矩形 / 只盖标题栏 两种 frame、
    // relativeTo:nil / relativeTo:contentView 两种插入点、含/不含 hitTest 覆写，
    // 四种组合全复现）→ 该路线弃用。改为挂在内容区材质下：不动 titlebar 视图层级，
    // 标题布局恢复正常（真机复验）；材质铺到 y = 内容高..内容高+标题栏高 那一条，
    // 由窗口自身的绘制边界裁剪。
    const CGFloat contentHeight = NSHeight(clientRect);
    const NSRect windowFrame = [nsWindow frame];
    const NSRect contentRect = [nsWindow contentRectForFrameRect:windowFrame];
    const CGFloat barHeight = NSHeight(windowFrame) - NSHeight(contentRect);
    if (barHeight > 0.0) {
        [strip setAlphaValue:alpha];
        [strip setFrame:NSMakeRect(0.0, contentHeight, NSWidth(windowFrame), barHeight)];
        [strip setAutoresizingMask:NSViewWidthSizable | NSViewMinYMargin];
        [material addSubview:strip];
    }
    fxDump("material:on", nsWindow);
    // 本函数改过 contentView 的子视图结构与 GL 视图 frame → 若该窗口已启用
    // FSCV（内容区延伸进标题栏），必须重新把两者对齐到整窗，否则背景在标题栏处断掉。
    if (contentExtendsIntoTitleBar(nsWindow)) {
        alignContentToFullWindow(nsWindow);
    }
    return true;
}

} // namespace

bool applyWindowEffect(void* nativeHandle, WindowEffect effect) {
    if (fxDebug()) {
        std::fprintf(stderr, "[fxdiag] applyWindowEffect enter handle=%p effect=%d\n",
                     nativeHandle, static_cast<int>(effect));
        std::fflush(stderr);
    }
    if (nativeHandle == nullptr) {
        return false;   // M0-1 未合入前恒发生：空句柄 → 走既有降级链
    }
    // M0 的 nativeWindowHandle 在 __APPLE__ 分支已用 glfwGetCocoaWindow 解析为
    // NSWindow*（glfw_app_main.cpp:252-267）——句柄即 NSWindow，直接桥接（与
    // window_effect_win.cpp 把句柄当 HWND 一致）；禁止再把它当 GLFWwindow*
    // 二次 glfwGetCocoaWindow（会把 NSWindow 内存当 GLFW 窗口结构解引用）
    NSWindow* nsWindow = (__bridge NSWindow*)nativeHandle;
    if (nsWindow == nil) {
        return false;
    }
    // 标题栏底兜底（见 applyFallbackTitleBarBackground 上方注释）：宿主未给自定义
    // 底色时才铺「全透明非 clear」色；已给则由 applyTitleBarAppearance 全权决定窗口
    // 背景（本函数不得覆盖，否则标题栏退回 AppKit 自画材质）。只对标题窗生效：
    // 无边框 sprite 窗（桌宠）保持 GLFW 的 clearColor，避免影响其逐像素透明。
    // 窗口结构、GL 视图 frame、窗口/帧缓冲尺寸一概不动（几何零风险）。
    if (([nsWindow styleMask] & NSWindowStyleMaskTitled) != 0 &&
        !hasCustomTitleBarColor(nsWindow)) {
        applyFallbackTitleBarBackground(nsWindow);
    }
    @autoreleasepool {
        @try {
            switch (effect) {
            case WindowEffect::None:
                // 实色/半透档共用 None（backdrop 关掉，透明/实色由 clearColor alpha 定）
                return attachMaterialView(nsWindow, false, materialWindowOpacity());
            case WindowEffect::Transparent:
                // 半透档材质视图整体半透明（kTranslucentMaterialAlpha；DevDesk 当前
                // 不请求本档，见文件头 alpha 注释）
                return attachMaterialView(nsWindow, true, kTranslucentMaterialAlpha);
            case WindowEffect::Acrylic:
            case WindowEffect::Mica:
            case WindowEffect::MicaAlt:
                // Frosted 语义 = Acrylic 档（DevDesk settings_config 映射）；
                // Mica 族同挂同一材质视图（观感差异并入实机复核项）
                return attachMaterialView(nsWindow, true, materialWindowOpacity());
            }
        } @catch (NSException* exception) {
            // Tahoe 风险门：AppKit 异常（材质不受支持等）→ false → 既有降级链
            if (fxDebug()) {
                std::fprintf(stderr, "[fxdiag] applyWindowEffect EXCEPTION name=%s reason=%s\n",
                             [[exception name] UTF8String],
                             [[exception reason] UTF8String]);
                std::fflush(stderr);
            }
            return false;
        }
    }
    return false;
}

bool applyTitleBarAppearance(void* nativeHandle,
                             const TitleBarAppearance& appearance) {
    if (nativeHandle == nullptr) {
        return false;
    }
    NSWindow* nsWindow = (__bridge NSWindow*)nativeHandle;
    if (nsWindow == nil) {
        return false;
    }
    @autoreleasepool {
        // 与 Windows 侧 applyTitleBarAppearance 语义对齐：Windows 用 appearance.dark
        // → DWMWA_USE_IMMERSIVE_DARK_MODE（标题栏深浅跟**应用主题**），macOS 的等价物
        // 是给窗口设 NSAppearance —— 标题栏的深浅/交通灯随宿主主题取浅/深两套
        //（Aqua / DarkAqua）。customColor 两平台都属**可选增强**：Windows 走
        // DWMWA_CAPTION_COLOR、macOS 走「窗口背景色 + titlebarAppearsTransparent」
        //（见下），失败/未给时不影响 dark 主开关，也不因此返回 false。
        //
        // 口径变更（2026-09-29，设计 §9「不做 titlebarAppearsTransparent 联动」解禁）：
        // 当时「不做」的前提是「本批不做窗口效果，标题栏无所谓」；现在用户明确要求
        // 窗口效果档位下标题栏**可见且跟随 DevDesk 主题**。真机取证证明 AppKit 标题栏
        // 材质默认只跟随**系统外观**：应用浅色 + 系统深色时标题栏发暗，在纯黑壁纸下与
        // 「全透明」难以区分（用户原始投诉「titlebar 还是全透的」即此，实测对照：
        // 深色主题应用在浅色系统下拿到的是浅色标题栏 (250,249,245)，反之同理）。
        // 本实现不碰窗口结构（不动 contentView / GL 视图 / FullSizeContentView），
        // 几何零风险；这也是它优于「FSCV + 主题色条底」方案（实测会把 GL surface
        // 下移 32pt）的原因。
        NSAppearanceName name = appearance.dark ? NSAppearanceNameDarkAqua
                                               : NSAppearanceNameAqua;
        [nsWindow setAppearance:[NSAppearance appearanceNamed:name]];

        // 标题栏底色（2026-09-29 真机取证，DevDesk 需求「标题栏与 content 融为一体」）：
        // customColor 在 macOS **有**对应物（不再是「无对应 API、忽略」）——窗口背景色
        // 就是标题栏区域在 `titlebarAppearsTransparent=YES` 下透出的那一层：
        //   setBackgroundColor(宿主主题底色, alpha) + setTitlebarAppearsTransparent(YES)
        // → 标题栏 = 宿主主题底色，三档窗口效果都取到该档的 alpha
        //（实色 1.0 / 半透 0.90 / 磨砂 0.55，由宿主把 clearColor 的 alpha 传下来）。
        // 真机实测残差（实色档标题栏与内容区逐项相同，另两档见 docs/平台能力.md
        //「已知限制」）：内容区的实际不透明度 = 1−(1−clearAlpha)(1−colorAlpha) ≥ 标题栏
        //（半透档 0.99 vs 0.90），磨砂档内容区的材质本身不透明（1.00）而标题栏取 0.55。
        // 只碰窗口属性：不动 contentView / GL 视图 / FullSizeContentView → 几何零风险
        //（对照：FSCV 方案实测把 GL surface 下移 32pt，已撤回）。
        // 宿主没给自定义色时**必须**回到 alpha=0 兜底 + 关掉 titlebarAppearsTransparent，
        // 否则「标题栏整条透出桌面」的老缺陷会被这段代码重新引入。
        // 内容区延伸进标题栏（宿主显式要求时）：FSCV + 标题栏透明 + GL 视图对齐整窗。
        // 只对标题窗生效：无边框 sprite 窗（桌宠）的逐像素透明不能被窗口背景污染，
        // 且不该被拉成整窗内容。
        if (appearance.extendContentIntoTitleBar &&
            ([nsWindow styleMask] & NSWindowStyleMaskTitled) != 0) {
            enableContentExtensionIntoTitleBar(nsWindow);
        }

        // 只对标题窗生效：无边框 sprite 窗（桌宠）的逐像素透明不能被窗口背景污染。
        if (([nsWindow styleMask] & NSWindowStyleMaskTitled) != 0) {
            if (appearance.customColor) {
                // COLORREF(0x00BBGGRR) → sRGB 分量（低字节是 R，别写反）；alpha 来自宿主
                //（窗口效果档）。真机取证：写反会把 #FAF9F5 渲染成 (246,249,250)，肉眼
                // 极难分辨、只有取像素均值才看得出。
                const CGFloat red = (appearance.colorAbgr & 0xFFu) / 255.0;
                const CGFloat green = ((appearance.colorAbgr >> 8) & 0xFFu) / 255.0;
                const CGFloat blue = ((appearance.colorAbgr >> 16) & 0xFFu) / 255.0;
                const CGFloat alpha = appearance.colorAlpha < 0.0f
                    ? 0.0
                    : (appearance.colorAlpha > 1.0f ? 1.0 : (CGFloat)appearance.colorAlpha);
                [nsWindow setBackgroundColor:[NSColor colorWithSRGBRed:red
                                                                 green:green
                                                                  blue:blue
                                                                 alpha:alpha]];
                // 关掉 AppKit 自画的标题栏材质 → 标题栏区域直接透出上面的窗口背景色
                [nsWindow setTitlebarAppearsTransparent:YES];
                objc_setAssociatedObject(nsWindow, kTitleBarColorKey, @YES,
                                         OBJC_ASSOCIATION_RETAIN_NONATOMIC);
            } else {
                [nsWindow setTitlebarAppearsTransparent:NO];
                applyFallbackTitleBarBackground(nsWindow);
                objc_setAssociatedObject(nsWindow, kTitleBarColorKey, nil,
                                         OBJC_ASSOCIATION_ASSIGN);
            }
        }
    }
    if (fxDebug()) {
        std::fprintf(stderr, "[fxdiag] titlebar appearance dark=%d custom=%d abgr=0x%06x alpha=%.2f -> %s\n",
                     appearance.dark ? 1 : 0,
                     appearance.customColor ? 1 : 0,
                     (unsigned)(appearance.colorAbgr & 0xFFFFFFu),
                     (double)appearance.colorAlpha,
                     appearance.dark ? "DarkAqua" : "Aqua");
        std::fflush(stderr);
    }
    return true;
}

// ---- 自绘窗口壳桥接（接口契约见 window_effect.h）----

NSColor* euiChromeColor(std::uint32_t rgba) {
    return [NSColor
        colorWithSRGBRed:((rgba >> 24) & 255) / 255.0
                   green:((rgba >> 16) & 255) / 255.0
                    blue:((rgba >> 8) & 255) / 255.0
                   alpha:(rgba & 255) / 255.0];
}

// kind×态 → 填充色与符号色（设计 §5 状态表）：失焦全灰点（textDisabled）；
// 符号仅 hover/pressed 显现且关闭钮用白符号、最小化/全屏符号=底色挖空。
void euiChromeButtonColors(NSInteger kind, BOOL pressed, BOOL active, BOOL focused,
                           std::uint32_t& fill, std::uint32_t& symbol) {
    const CustomTitlebarButtonSkin& skin = kind == 0   ? g_titlebarSkin.close
                                           : kind == 1 ? g_titlebarSkin.minimize
                                                       : g_titlebarSkin.fullscreen;
    if (!focused) {
        // 失焦：不铺底（Windows 同款），图标走 unfocused 灰
        fill = 0;
        symbol = g_titlebarSkin.unfocused;
        return;
    }
    fill = pressed && skin.pressed != 0 ? skin.pressed
           : active && skin.hover != 0  ? skin.hover
                                        : skin.normal;
    if (!active) {
        // 常态（非 hover）：无底色，图标用 iconNormal（Windows 同款常驻可见）。
        // iconNormal=0 时沿用旧彩点语义（不画图标），保持向后兼容。
        symbol = g_titlebarSkin.iconNormal;
        return;
    }
    // hover/pressed：关闭钮图标=白（closeSymbol，红底白叉）；其余用 iconHover
    //（旧实现取 fill=底色 → 矩形覆盖后图标同色不可见，老板 2026-11-06 实测）
    if (kind == 0) {
        symbol = g_titlebarSkin.closeSymbol;
    } else {
        symbol = g_titlebarSkin.iconHover != 0 ? g_titlebarSkin.iconHover
                                               : g_titlebarSkin.iconNormal;
    }
}

std::uint32_t euiChromeStrokeFor(NSInteger kind) {
    const CustomTitlebarButtonSkin& skin = kind == 0   ? g_titlebarSkin.close
                                           : kind == 1 ? g_titlebarSkin.minimize
                                                       : g_titlebarSkin.fullscreen;
    return skin.stroke;
}

bool customWindowChromeOverlaySupported() {
    return true;
}

void setCustomTitlebarSkin(void* nativeWindowHandle, const CustomTitlebarSkin& skin) {
    (void)nativeWindowHandle;
    g_titlebarSkin = skin;
    if (g_chromeOverlays == nil) {
        return;
    }
    for (NSView* overlay in g_chromeOverlays) {
        [overlay setNeedsDisplay:YES];
        for (NSView* child in overlay.subviews) {
            [child setNeedsDisplay:YES];
        }
    }
}

void setCustomWindowChromeSurface(void* nativeWindowHandle, bool fullWindow,
                                  CustomChromeSurfaceCallbacks callbacks) {
    NSWindow* nsWindow = (__bridge NSWindow*)nativeWindowHandle;
    if (nsWindow == nil) {
        return;
    }
    EUIWindowChromeOverlayView* overlay = objc_getAssociatedObject(
        nsWindow, kCustomChromeOverlayKey);
    if (overlay == nil) {
        return;  // 未装自绘壳：无覆盖层可设，静默无操作
    }
    [overlay setSurfaceCallbacks:callbacks];
    // setSurfaceMode 内部 reapply 按模式位重摆
    [overlay setSurfaceMode:(fullWindow ? YES : NO)];
}

bool setNativeWindowRect(void* nativeWindowHandle, int x, int y, int width, int height) {
    NSWindow* nsWindow = (__bridge NSWindow*)nativeWindowHandle;
    if (nsWindow == nil || width <= 0 || height <= 0) {
        return false;
    }
    // display:NO 让主循环随几何事件出帧且豁免 contentMinSize（POC：72×72 不被钳）；
    // 按客户区 top 差平移到 AppKit 左下系。
    // 与 GLFW _glfwTransformYCocoa 同源；两处 −1 在本折算里相消
    const CGFloat screenHeight = CGDisplayBounds(CGMainDisplayID()).size.height;
    const NSRect frame = [nsWindow frame];
    const int curX = (int)frame.origin.x;
    const int curY = (int)(screenHeight - (frame.origin.y + frame.size.height));
    NSRect target = [nsWindow contentRectForFrameRect:frame];
    target.origin.x += x - curX;
    target.origin.y += target.size.height - height - (y - curY);
    target.size.width = width;
    target.size.height = height;
    [nsWindow setFrame:[nsWindow frameRectForContentRect:target] display:NO];
    return true;
}

bool nativeWindowActivatedByPointerPress(void* nativeWindowHandle) {
    NSWindow* nsWindow = (__bridge NSWindow*)nativeWindowHandle;
    if (nsWindow == nil) {
        return false;
    }
    // become key 与 mouseDown 先后不可靠：当拍查「左键按下 + 光标在框内」
    if (([NSEvent pressedMouseButtons] & 1UL) == 0UL) {
        return false;
    }
    const NSPoint cursor = [NSEvent mouseLocation];  // 屏幕坐标，左下原点
    const NSRect frame = [nsWindow frame];
    return cursor.x >= frame.origin.x && cursor.x < frame.origin.x + frame.size.width &&
           cursor.y >= frame.origin.y && cursor.y < frame.origin.y + frame.size.height;
}

void installCustomWindowChrome(void* nativeWindowHandle) {
    NSWindow* nsWindow = (__bridge NSWindow*)nativeWindowHandle;
    if (nsWindow == nil) {
        return;
    }
    if (objc_getAssociatedObject(nsWindow, kCustomChromeOverlayKey) != nil) {
        euiChromeReapply(nsWindow);  // 幂等重入
        return;
    }
    // FSCV 三连 + GL 视图对齐整窗（既有能力；回退 = 不调本函数即现状）
    enableContentExtensionIntoTitleBar(nsWindow);
    euiHideNativeWindowButtons(nsWindow);

    NSView* content = [nsWindow contentView];
    if (content == nil) {
        return;
    }
    EUIWindowChromeOverlayView* overlay =
        [[EUIWindowChromeOverlayView alloc] initWithFrame:NSMakeRect(
             0.0, content.bounds.size.height - kChromeBarHeight,
             content.bounds.size.width, kChromeBarHeight)];
    overlay.wantsLayer = NO;
    // Windows 同款布局（need:140 老板 2026-11-06 最终口径）：**两钮**置右缘连排，
    // 自右向左 = 关闭(0) / 最小化(1)——与 Windows 完全同构（Windows 侧亦无全屏钮）。
    // 全屏走「双击标题栏」（Windows 侧双击=最大化，mac 侧双击=进/出全屏），
    // 故不设第三钮、也不设全屏态退出钮。
    for (NSInteger i = 0; i < 2; ++i) {
        const CGFloat w = content.bounds.size.width;
        EUIWindowChromeButtonView* button = [[EUIWindowChromeButtonView alloc]
            initWithFrame:NSMakeRect(w - kChromeButtonW * (i + 1), 0.0, kChromeButtonW,
                                     kChromeBarHeight)];
        button.kind = i;
        button.autoresizingMask = NSViewMinXMargin;
        [overlay addSubview:button];
    }
    overlay.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [content addSubview:overlay positioned:NSWindowAbove relativeTo:nil];
    objc_setAssociatedObject(nsWindow, kCustomChromeOverlayKey, overlay,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (g_chromeOverlays == nil) {
        g_chromeOverlays = [NSHashTable weakObjectsHashTable];
    }
    [g_chromeOverlays addObject:overlay];

    // 重挂钩子（全部汇到 euiChromeReapply：重隐三钮 + frame 同步；F-05）：
    // 全屏进出（Tietze：styleMask 重写自动重显钮）、resize、key 变化（失焦灰点）、
    // backing/occlusion 变化（space/显示器切换）。
    // **NSWindowDidUpdateNotification 已移除（P0 回归 2026-11-06 老板实测）**：
    // 该通知在每次事件循环迭代都发，reapply 内 setNeedsDisplay 会排重绘 → 又触发
    // DidUpdate → 无限重绘循环，事件队列被淹没导致**全 UI 点击失效**。
    // 其余 9 个钩子已覆盖所有真实需要的重挂时机（全屏进出 4 个 + resize + key 2 个
    // + backing + occlusion），无需每事件循环兜底。
    NSNotificationCenter* center = [NSNotificationCenter defaultCenter];
    NSArray<NSString*>* names = @[
        NSWindowWillEnterFullScreenNotification,
        NSWindowDidEnterFullScreenNotification,
        NSWindowWillExitFullScreenNotification,
        NSWindowDidExitFullScreenNotification,
        NSWindowDidResizeNotification,
        NSWindowDidBecomeKeyNotification,
        NSWindowDidResignKeyNotification,
        NSWindowDidChangeBackingPropertiesNotification,
        NSWindowDidChangeOcclusionStateNotification,
    ];
    for (NSString* name in names) {
        [center addObserver:overlay
                   selector:@selector(chromeWindowNotification:)
                       name:name
                     object:nsWindow];
    }
    [overlay setNeedsDisplay:YES];
}

} // namespace core::platform
