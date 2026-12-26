#pragma once

// dsl 拆分层最底层：元素数据模型与公共类型。所有 dsl_* 子头都依赖本头；
// 本头不得依赖（include）任何 dsl_* 子头，依赖方向单向。

#include <core/render/shadertoy.h>

#include "core/layout.h"
#include "core/animation.h"
#include "core/accessibility.h"
#include "core/input/input_types.h"
#include "core/render/render_types.h"
#include "core/render/image_stream.h"
#include "core/render/gpu_image.h"
#include "core/render/text.h"
#include "core/render/text_types.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <type_traits>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace core::dsl {

/** @copydoc core::AnimProperty */
using AnimProperty = core::AnimProperty;
/** @copydoc core::Ease */
using Ease = core::Ease;
/** @copydoc core::Transition */
using Transition = core::Transition;

/** @brief 把 Unicode codepoint 编码为 UTF-8 字符串。 */
inline std::string utf8(unsigned int codepoint) {
    std::string result;
    if (codepoint <= 0x7F) {
        result.push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7FF) {
        result.push_back(static_cast<char>(0xC0 | ((codepoint >> 6) & 0x1F)));
        result.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint <= 0xFFFF) {
        result.push_back(static_cast<char>(0xE0 | ((codepoint >> 12) & 0x0F)));
        result.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        result.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else {
        result.push_back(static_cast<char>(0xF0 | ((codepoint >> 18) & 0x07)));
        result.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
        result.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        result.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    }
    return result;
}

enum class ElementKind {
    Row,
    Column,
    Stack,
    Flow,
    Rect,
    Polygon,
    Text,
    Image,
    Svg,
    Shadertoy
};

enum class HitTestMode {
    Layout,
    Transformed,
    None
};

enum class LoaderMode {
    DestroyOnHide,
    KeepAlive
};

struct Screen {
    float width = 0.0f;
    float height = 0.0f;
    // U1 尺度契约第一版（纯增量）：内容缩放系数，物理像素 = 逻辑像素 * scale。
    // width/height 是逻辑像素，scale 是当帧生效值（app::update 的
    // dpiScale * app::uiScale()），与 app::contentScale()、PointerEvent::scale
    // 同源同值。不填（手工构造 Screen，如测试）时退化为 1.0 = 100% 无缩放。
    // 注意 scale 方向：**物理 = 逻辑 * scale**（scale 恒 > 0）。
    float scale = 1.0f;
};

struct DragEvent {
    double x = 0.0;
    double y = 0.0;
    double deltaX = 0.0;
    double deltaY = 0.0;
    double totalX = 0.0;
    double totalY = 0.0;
    PointerButton button = PointerButton::None;
    PointerButtons buttons;
    KeyModifiers modifiers;
    // ---- U1 尺度契约第一版（纯增量；上面既有字段语义不变）----
    // scale 同 Screen::scale（物理 = 逻辑 * scale）；space 为本事件
    // x/y/deltaX/deltaY/totalX/totalY 所处的空间——框架派发固定为 Physical
    // （与 DragEvent 既有语义一致，delta 是帧缓冲像素）。第二版统一语义时
    // 才可能改派 Logical，届时只换本说明。
    float scale = 1.0f;
    core::PointerSpace space = core::PointerSpace::Physical;
};

struct Element {
    ElementKind kind = ElementKind::Stack;
    std::string id;

    bool hasX = false;
    bool hasY = false;
    float x = 0.0f;
    float y = 0.0f;
    SizeValue width = SizeValue::wrapContent();
    SizeValue height = SizeValue::wrapContent();
    EdgeInsets margin;
    EdgeInsets padding;
    float spacing = 0.0f;
    float lineSpacing = 0.0f;
    Align mainAlign = Align::START;
    Align crossAlign = Align::START;
    LayoutRect frame;
    int zIndex = 0;
    bool clip = false;
    float minLayoutWidth = 0.0f;
    float minLayoutHeight = 0.0f;
    float maxLayoutWidth = 0.0f;
    float maxLayoutHeight = 0.0f;
    float flexGrow = 0.0f;
    float flexShrink = 0.0f;
    bool ignoreLayout = false;

    Color color = {1.0f, 1.0f, 1.0f, 1.0f};
    Gradient gradient;
    Border border;
    Shadow shadow;
    Transform transform;
    float radius = 0.0f;
    float blur = 0.0f;
    float opacity = 1.0f;
    /// retained 层离屏纹理目标缩放（need217）。1.0（缺省）=全分辨率，渲染行为与
    /// 旧版逐值一致；(0,1) 开区间 = 纹理按 scale 建小、层内按逻辑尺寸投影、合成时
    /// 双线性放大（朦胧观感）；<=0 或 >=1 一律按 1.0 处理。子树 blur/border 的表观
    /// 厚度会随放大变厚 1/scale，含重 blur/描边的内容 opt-in 前需自评。
    float retainedLayerScale = 1.0f;
    /// retained 层签名降频（need217）：签名/几何失配后仍沿用旧纹理的帧数窗口。
    /// 0（缺省）=失配即走既有 pending 稳帧重建路径；>0 =窗口内陈旧复用（计入
    /// retainedLayerHits），到期按 stableFrameThreshold 档重建并跳过 16 帧几何
    /// 稳定等待——连续漂移内容无稳态可等，只适合容忍陈旧帧的装饰性背景。
    int retainedLayerReuseFrames = 0;
    std::vector<Vec2> polygonPoints;
    float strokeWidth = 0.0f;

    std::string text;
    std::string fontFamily;
    float fontSize = 16.0f;
    int fontWeight = 400;
    Color textColor = {1.0f, 1.0f, 1.0f, 1.0f};
    float maxWidth = 0.0f;
    bool wrap = false;
    /// 单行溢出行为。默认 Clip（不截断）；Ellipsis 只在 wrap == false 且
    /// maxWidth > 0 时把行尾换成 U+2026。
    TextOverflow overflow = TextOverflow::Clip;
    HorizontalAlign horizontalAlign = HorizontalAlign::Left;
    VerticalAlign verticalAlign = VerticalAlign::Top;
    float lineHeight = 0.0f;
    float letterSpacing = 0.0f;  // px：每字形 advance 后加（含末字形），终端网格对齐（bug516）
    // maxLines 0=不限行；overflow 用上方 TextOverflow（默认 Clip）。
    int maxLines = 0;
    /// 行内颜色 runs（styled text）。空 = 旧单色路径。乱序/重叠/越界允许，
    /// runtime 消费前会 normalizeTextRuns 归一化；keyed（dirtyKey）调用方需
    /// 自行把 runs 变化编进 dirtyKey。
    std::vector<core::TextRun> textRuns;

    /** @brief 图片文件或 URL 来源。 */
    std::string imageSource;
    /** @brief 共享拥有的动态帧通道。 */
    std::shared_ptr<core::render::ImageStream> imageStream;
    /** @brief 保持外部 GPU 图像有效的共享引用。 */
    std::shared_ptr<const core::render::GpuImage> gpuImage;
    /** @brief 同一 GPU 图像内容变化版本。 */
    std::uint64_t gpuImageRevision = 0;
    /** @brief SVG 源文档。 */
    std::string svgSource;
    /** @brief 是否纵向翻转图像。 */
    bool imageFlipVertically = false;
    /** @brief 图像铺放与纵横比策略。 */
    ImageFit imageFit = ImageFit::Cover;
    /** @brief 是否指定了独立 cover 裁剪窗口。 */
    bool imageHasCoverViewport = false;
    /** @brief cover 裁剪窗口逻辑尺寸。 */
    Vec2 imageCoverViewportSize;
    /** @brief cover 裁剪窗口相对图像区域的逻辑偏移。 */
    Vec2 imageCoverViewportOffset;

    /** @brief Shadertoy pass graph 配置。 */
    core::render::ShaderToyGraph shaderToyGraph;
    /** @brief Shadertoy 离屏分辨率倍率。 */
    float shaderToyResolutionScale = 1.0f;
    /** @brief Shadertoy 时间倍率。 */
    float shaderToyTimeScale = 1.0f;
    /** @brief 是否暂停 Shadertoy 时间推进。 */
    bool shaderToyPaused = false;
    /** @brief 变化时重置反馈状态的键。 */
    std::uint64_t shaderToyResetKey = 0;
    /** @brief Shadertoy 校验和编译错误回调。 */
    std::function<void(const core::render::ShaderToyError&)> onShaderToyError;

    /** @brief 是否参与指针交互命中。 */
    bool interactive = false;
    /** @brief 是否可接受键盘焦点。 */
    bool focusable = false;
    /** @brief 是否参与 Tab 焦点顺序。 */
    bool tabStop = true;
    /** @brief 是否形成子树焦点作用域。 */
    bool focusScope = false;
    /** @brief 是否从语义快照隐藏。 */
    bool accessibleHidden = false;
    /** @brief 语义角色配置。 */
    AccessibleRole accessibleRole = AccessibleRole::None;
    /** @brief 语义名称，不应依赖视觉装饰理解。 */
    std::string accessibleName;
    /** @brief 语义值；密码输入不暴露原文。 */
    std::string accessibleValue;
    /** @brief 语义勾选状态。 */
    bool accessibleChecked = false;
    /** @brief 语义选择状态。 */
    bool accessibleSelected = false;
    /** @brief 语义展开状态。 */
    bool accessibleExpanded = false;
    /** @brief 同组焦点导航标记。 */
    std::string focusGroup;
    /** @brief 聚焦后是否接受默认激活动作。 */
    bool activateOnFocus = true;
    /** @brief 绑定作用域的关闭请求回调。 */
    std::function<void()> onDismiss;
    /** @brief 按下时是否保留已有键盘焦点。 */
    bool preserveFocusOnPress = false;
    /** @brief 禁用状态标记。 */
    bool disabled = false;
    /** @brief 可触发本节点交互的按钮集合。 */
    PointerButtons acceptedButtons = PointerButton::Left;
    /** @brief 开始拖动前的最小逻辑距离。 */
    float dragThreshold = 2.0f;
    /** @brief 布局或视觉变换命中策略。 */
    HitTestMode hitTestMode = HitTestMode::Layout;
    /** @brief 是否显式提供了 IME 定位区域。 */
    bool hasImeRect = false;
    /** @brief 相对节点的 IME 逻辑定位矩形。 */
    Rect imeRect;
    /** @brief 指针命中该交互节点时请求的光标形状。 */
    CursorShape cursor = CursorShape::Arrow;
    /** @brief 悬停状态填充颜色。 */
    Color hoverColor = {1.0f, 1.0f, 1.0f, 1.0f};
    /** @brief 按下状态填充颜色。 */
    Color pressedColor = {1.0f, 1.0f, 1.0f, 1.0f};
    /** @brief 是否提供正常、悬停和按下颜色。 */
    bool hasStateColors = false;
    /** @brief 未显式提供悬停色时，随普通填充色更新。 */
    bool inheritHoverColor = false;
    /** @brief 未显式提供按下色时，沿用悬停色或普通填充色。 */
    bool inheritPressedColor = false;
    /** @brief 是否对状态颜色进行平滑过渡。 */
    bool smoothStateColors = true;
    /** @brief 绑定点击回调；回调被保存，在 Runtime 派发时调用。 */
    std::function<void()> onClick;
    /** @brief 绑定被接受的指针按下回调。 */
    std::function<void(const PointerEvent&, const Rect&)> onPress;
    /** @brief 绑定捕获指针释放回调。 */
    std::function<void(const PointerEvent&, const Rect&)> onRelease;
    /** @brief 绑定指针移动回调；bool 返回值用于报告是否处理。 */
    std::function<bool(const PointerEvent&, const Rect&)> onMove;
    /** @brief 绑定上下文菜单请求；事件中包含指针位置与按钮。 */
    std::function<void(const PointerEvent&, const Rect&)> onContextMenu;
    /** @brief 指针悬停状态改变通知。 */
    std::function<void(bool)> onHoverChanged;
    /** @brief 绑定键盘焦点获得或失去的通知。 */
    std::function<void(bool)> onFocusChanged;
    /** @brief 绑定键盘逻辑键回调；文字与 IME 输入走独立接口。 */
    std::function<bool(const KeyEvent&)> onKeyEvent;
    /** @brief 绑定文字、粘贴与 IME 输入回调，不用于处理逻辑键。 */
    std::function<void(const TextInputEvent&)> onTextInput;
    /** @brief 绑定滚轮或触摸滚动回调。 */
    std::function<void(const ScrollEvent&)> onScroll;
    /** @brief 绑定多指平移、缩放和旋转手势回调。 */
    std::function<void(const GestureEvent&)> onGesture;
    /** @brief 绑定 Runtime 滚动偏移变化通知。 */
    std::function<void(float)> onScrollOffsetChanged;
    /** @brief 绑定拖动回调；捕获按钮与增量由事件携带。 */
    std::function<void(const DragEvent&)> onDrag;
    /** @brief 绑定定时触发回调；间隔使用秒。 */
    std::function<void()> onTimer;
    /** @brief 注册每帧更新回调；参数为本帧秒数，启用时会持续请求更新。 */
    std::function<void(float)> onFrame;
    /** @brief 定时回调间隔秒数。 */
    float timerSeconds = 0.0f;
    /** @brief 提供 hover 和按压状态的交互来源 id。 */
    std::string visualStateSourceId;
    /** @brief 提供悬停状态的交互节点 id。 */
    std::string hoverOpacitySourceId;
    /** @brief 指针变换的交互来源 id。 */
    std::string pointerRuntimeSourceId;
    /** @brief 组件所属的稳定滚动状态 id。 */
    std::string scrollStateId;
    /** @brief 驱动内容平移的滚动状态 id。 */
    std::string scrollContentSourceId;
    /** @brief 接收拖动输入的滚动状态 id。 */
    std::string scrollDragSourceId;
    /** @brief 驱动滚动条滑块位置的状态 id。 */
    std::string scrollThumbSourceId;
    /** @brief Runtime 滚动变化时是否重新组合子内容。 */
    bool composeOnScrollOffsetChange = false;
    /** @brief Runtime 滑块状态 id。 */
    std::string sliderStateId;
    /** @brief 接收指针输入的 Runtime 滑块 id。 */
    std::string sliderInputSourceId;
    /** @brief 驱动填充长度的 Runtime 滑块 id。 */
    std::string sliderFillSourceId;
    /** @brief 驱动旋钮位置的 Runtime 滑块 id。 */
    std::string sliderKnobSourceId;
    /** @brief 按压状态视觉缩放系数。 */
    float pressedScale = 1.0f;
    /** @brief 非悬停时目标不透明度。 */
    float hoverHiddenOpacity = 0.0f;
    /** @brief 悬停时目标不透明度。 */
    float hoverVisibleOpacity = 1.0f;
    /** @brief 悬停保持该秒数后才生效；0 = 立即（tooltip 600ms 延迟用）。 */
    float hoverDelaySeconds = 0.0f;
    /** @brief 指针驱动变换的强度。 */
    float pointerRuntimeAmount = 0.0f;
    /** @brief 指针驱动的最大 X 轴旋转弧度。 */
    float pointerRuntimeMaxRotateX = 0.0f;
    /** @brief 指针驱动的最大 Y 轴旋转弧度。 */
    float pointerRuntimeMaxRotateY = 0.0f;
    /** @brief 指针进入时的视觉缩放。 */
    float pointerRuntimeHoverScale = 1.0f;
    /** @brief 是否由指针驱动平移。 */
    Vec2 pointerRuntimeTranslate = {0.0f, 0.0f};
    /** @brief 当前纵向逻辑滚动偏移。 */
    float scrollOffset = 0.0f;
    /** @brief 允许的最大纵向逻辑滚动偏移。 */
    float scrollMaxOffset = 0.0f;
    /** @brief 滚动一步对应的逻辑距离。 */
    float scrollStep = 48.0f;
    /** @brief 拖动映射可移动逻辑距离。 */
    float scrollDragTravel = 0.0f;
    /** @brief 滚动条滑块可移动逻辑距离。 */
    float scrollThumbTravel = 0.0f;
    // 横向滚动轴（DevDesk git 管理器 F-07⑥ 真横滚，2026-11-13）：默认 false=纵向
    //（既有语义不变）。true 时该元素的 scrollState 偏移沿 X 轴生效——内容平移
    // translate.x、thumb 位移沿宽度、thumb 拖拽映射 dragDeltaX（见
    // scrollTransformForElement / updateRuntimeScrollDrag）。滚轮仍只作用纵向
    //（ScrollEvent.y）；横向靠拖拽 thumb / 悬停横向条上滚轮。
    bool scrollHorizontal = false;
    /** @brief 归一化滑块当前值，0..1。 */
    float sliderValue = 0.0f;
    /** @brief 归一化滑块步长，0 为连续值。 */
    float sliderStep = 0.0f;
    /** @brief 滑块轨道逻辑宽度。 */
    float sliderWidth = 0.0f;
    /** @brief 滑块旋钮逻辑尺寸。 */
    float sliderKnobSize = 0.0f;
    /** @brief Runtime 归一化滑块值改变回调。 */
    std::function<void(float)> onSliderValueChanged;
    /** @brief 属性变化的动画过渡配置。 */
    Transition transition;
    /** @brief 是否显式启用布局框过渡。 */
    bool explicitFrameAnimation = false;
    /** @brief 内容变化比较键；正文变化时必须同步改变。 */
    std::string dirtyKey;

    /** @brief 拥有的子节点或子菜单项目。 */
    std::vector<std::unique_ptr<Element>> children;
    /** @brief 按绘制层级排序的借用子节点列表。 */
    std::vector<const Element*> orderedChildren;
    /** @brief 是否隔离子树 z 层级。 */
    bool stackingContext = false;
    /** @brief 绑定节点区域之外的按下通知，用于关闭弹层。 */
    std::function<void()> onOutsidePress;
    /** @brief 子树是否需要 Runtime 更新。 */
    bool subtreeNeedsUpdate = true;
    /** @brief 子树是否依赖外部视觉状态。 */
    bool subtreeHasDependentVisuals = false;
    /** @brief 子树是否含背景模糊。 */
    bool subtreeHasBackdropBlur = false;
    /** @brief 子树是否含有阻止独立保留层合并的特征。 */
    bool subtreeBlocksRetainedLayer = true;
    // 子树 zIndex 上界（含自身）：兄弟排序键。让嵌套弹层（dropdown/contextmenu
    // 等设了高 zIndex 的组件）能把整个所在子树抬到后续兄弟之上——弹层不必
    // 强制渲染在 UI 根层也能盖住后面绘制的兄弟内容（CSS 非 stacking context
    // 的 z-index 逃逸同款语义）。非重叠布局下排序结果与旧行为一致
    /** @brief 子树有效的最高绘制层级。 */
    int subtreeMaxZIndex = 0;

    /** @brief 把 DSL 元素类别映射为布局容器类型。 */
    LayoutType layoutType() const {
        if (kind == ElementKind::Row) {
            return LayoutType::Row;
        }
        if (kind == ElementKind::Column) {
            return LayoutType::Column;
        }
        if (kind == ElementKind::Flow) {
            return LayoutType::Flow;
        }
        return LayoutType::Stack;
    }
};

/** @brief 按稳定作用域键和类型保存组件实例状态；释放作用域会销毁对应对象。 */
class StateStore {
public:
    /** @brief 按作用域键与 T 类型取得状态；首次访问默认构造并由 StateStore 拥有。 */
    template <typename T>
    T& get(const std::string& key) {
        const std::string typedKey = key + "#" + stateTypeKey<T>();
        auto it = entries_.find(typedKey);
        if (it == entries_.end()) {
            auto entry = std::make_unique<StateEntry<T>>();
            T* value = &entry->value;
            entries_.emplace(typedKey, std::move(entry));
            return *value;
        }
        return static_cast<StateEntry<T>*>(it->second.get())->value;
    }

    /** @brief 销毁给定作用域前缀下保存的状态与子作用域。 */
    void releasePrefix(const std::string& prefix) {
        if (prefix.empty()) {
            return;
        }
        const std::string childPrefix = prefix + ".";
        const std::string statePrefix = prefix + "#";
        for (auto it = entries_.begin(); it != entries_.end(); ) {
            const std::string& key = it->first;
            if (key == prefix ||
                key.rfind(childPrefix, 0) == 0 ||
                key.rfind(statePrefix, 0) == 0) {
                it = entries_.erase(it);
            } else {
                ++it;
            }
        }
    }

    /** @brief 移除当前容器或状态存储的全部内容。 */
    void clear() {
        entries_.clear();
    }

private:
    struct StateEntryBase {
        virtual ~StateEntryBase() = default;
    };

    template <typename T>
    struct StateEntry : StateEntryBase {
        T value;
    };

    template <typename T>
    static std::string stateTypeKey() {
        static int token = 0;
        return std::to_string(reinterpret_cast<std::uintptr_t>(&token));
    }

    std::unordered_map<std::string, std::unique_ptr<StateEntryBase>> entries_;
};

} // namespace core::dsl
