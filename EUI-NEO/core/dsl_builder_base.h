#pragma once

// Builder 模板基类（BuilderBase/ShapeBuilderBase）。只依赖 dsl_core.h；
// Ui 在此仅前向声明——依赖 Ui 完整型的离线成员定义（content/scrollState/
// sliderState 等）在 dsl_ui.h 末尾，勿移回本头（会造环）。

#include "core/dsl_core.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>

namespace core::dsl {

class Ui;
class LoaderBuilder;
class LayoutBuilder;
class RectBuilder;
class ShadertoyBuilder;
class PolygonBuilder;
class TextBuilder;
class ImageBuilder;
class SvgBuilder;

/** @brief DSL 通用属性构建器；借用 Ui 与元素，不拥有二者，返回派生构建器以支持链式调用。 */
template <typename Derived>
class BuilderBase {
public:
    /** @brief 将子树内部层级限制在当前节点内；父容器仅使用此节点的 zIndex 排序。 */
    Derived& stackingContext(bool value = true) {
        element_->stackingContext = value;
        return self();
    }
    /** @brief 指定相对父容器的横向逻辑坐标；流式布局仍由父容器定位。 */
    Derived& x(float value) {
        element_->hasX = true;
        element_->x = value;
        return self();
    }

    /** @brief 指定相对父容器的纵向逻辑坐标；流式布局仍由父容器定位。 */
    Derived& y(float value) {
        element_->hasY = true;
        element_->y = value;
        return self();
    }

    /** @brief 指定逻辑坐标；Stack 中覆盖自动对齐位置。 */
    Derived& position(float xValue, float yValue) {
        element_->hasX = true;
        element_->hasY = true;
        element_->x = xValue;
        element_->y = yValue;
        return self();
    }

    Derived& width(float value) {
        element_->width = SizeValue::fixed(value);
        return self();
    }

    Derived& width(SizeValue value) {
        element_->width = value;
        return self();
    }

    Derived& height(float value) {
        element_->height = SizeValue::fixed(value);
        return self();
    }

    Derived& height(SizeValue value) {
        element_->height = value;
        return self();
    }

    Derived& size(float widthValue, float heightValue) {
        element_->width = SizeValue::fixed(widthValue);
        element_->height = SizeValue::fixed(heightValue);
        return self();
    }

    Derived& size(SizeValue widthValue, SizeValue heightValue) {
        element_->width = widthValue;
        element_->height = heightValue;
        return self();
    }

    Derived& retainedLayerScale(float value) {
        element_->retainedLayerScale = value;
        return self();
    }

    Derived& retainedLayerReuseFrames(int value) {
        element_->retainedLayerReuseFrames = std::max(0, value);
        return self();
    }

    Derived& fill() {
        element_->width = SizeValue::fill();
        element_->height = SizeValue::fill();
        return self();
    }

    Derived& wrapContent() {
        element_->width = SizeValue::wrapContent();
        element_->height = SizeValue::wrapContent();
        return self();
    }

    Derived& margin(float value) {
        element_->margin = EdgeInsets::all(std::max(0.0f, value));
        return self();
    }

    Derived& margin(float horizontal, float vertical) {
        element_->margin = {
            std::max(0.0f, horizontal),
            std::max(0.0f, vertical),
            std::max(0.0f, horizontal),
            std::max(0.0f, vertical)
        };
        return self();
    }

    /** @brief 设置外边距；参数依次为左、上、右、下距离。 */
    Derived& margin(float left, float top, float right, float bottom) {
        element_->margin = {
            std::max(0.0f, left),
            std::max(0.0f, top),
            std::max(0.0f, right),
            std::max(0.0f, bottom)
        };
        return self();
    }

    /** @brief 指定同一布局行或列中相邻内容的逻辑间距。 */
    Derived& gap(float value) {
        element_->spacing = std::max(0.0f, value);
        return self();
    }

    /** @brief 指定 Flow 相邻行的逻辑间距。 */
    Derived& lineGap(float value) {
        element_->lineSpacing = std::max(0.0f, value);
        return self();
    }

    /** @brief 设置内边距；四边使用同一逻辑距离。 */
    Derived& padding(float value) {
        element_->padding = EdgeInsets::all(std::max(0.0f, value));
        return self();
    }

    /** @brief 设置内边距；参数依次为水平、垂直距离。 */
    Derived& padding(float horizontal, float vertical) {
        element_->padding = {
            std::max(0.0f, horizontal),
            std::max(0.0f, vertical),
            std::max(0.0f, horizontal),
            std::max(0.0f, vertical)
        };
        return self();
    }

    /** @brief 设置内边距；参数依次为左、上、右、下距离。 */
    Derived& padding(float left, float top, float right, float bottom) {
        element_->padding = {
            std::max(0.0f, left),
            std::max(0.0f, top),
            std::max(0.0f, right),
            std::max(0.0f, bottom)
        };
        return self();
    }

    /** @brief 设置主轴对齐；Row 为横向，Column 为纵向。 */
    Derived& justifyContent(Align value) {
        element_->mainAlign = value;
        return self();
    }

    /** @brief 设置交叉轴对齐；Row 为纵向，Column 为横向。 */
    Derived& alignItems(Align value) {
        element_->crossAlign = value;
        return self();
    }

    /** @brief 同时指定主轴与交叉轴对齐，不改变子项尺寸。 */
    Derived& align(Align main, Align cross) {
        element_->mainAlign = main;
        element_->crossAlign = cross;
        return self();
    }

    /** @brief 设置布局最小逻辑宽度。 */
    Derived& minWidth(float value) {
        element_->minLayoutWidth = std::max(0.0f, value);
        return self();
    }

    /** @brief 设置布局最小逻辑高度。 */
    Derived& minHeight(float value) {
        element_->minLayoutHeight = std::max(0.0f, value);
        return self();
    }

    /** @brief 限制布局的最小宽高；数值使用逻辑单位。 */
    Derived& minSize(float widthValue, float heightValue) {
        element_->minLayoutWidth = std::max(0.0f, widthValue);
        element_->minLayoutHeight = std::max(0.0f, heightValue);
        return self();
    }

    /** @brief 限制布局最大逻辑宽度；非正值表示不限制。 */
    Derived& maxWidth(float value) {
        element_->maxLayoutWidth = std::max(0.0f, value);
        return self();
    }

    /** @brief 设置布局最大逻辑高度；非正值表示不设置上限。 */
    Derived& maxHeight(float value) {
        element_->maxLayoutHeight = std::max(0.0f, value);
        return self();
    }

    /** @brief 限制布局的最大宽高；0 表示对应方向不设置上限。 */
    Derived& maxSize(float widthValue, float heightValue) {
        element_->maxLayoutWidth = std::max(0.0f, widthValue);
        element_->maxLayoutHeight = std::max(0.0f, heightValue);
        return self();
    }

    /** @brief 按权重分配父 Row/Column 主轴上的剩余空间。 */
    Derived& flexGrow(float value = 1.0f) {
        element_->flexGrow = std::max(0.0f, value);
        return self();
    }

    /** @brief 按权重收缩父布局主轴空间；0 不参与收缩。 */
    Derived& flexShrink(float value = 1.0f) {
        element_->flexShrink = std::max(0.0f, value);
        return self();
    }

    /** @brief 同时设置主轴空间的扩张与收缩权重。 */
    Derived& flex(float grow, float shrink = 1.0f) {
        element_->flexGrow = std::max(0.0f, grow);
        element_->flexShrink = std::max(0.0f, shrink);
        return self();
    }

    /** @brief 脱离父容器的流式测量；适合叠放背景和弹层。 */
    Derived& ignoreLayout(bool value = true) {
        element_->ignoreLayout = value;
        return self();
    }

    /** @brief 指定绘制与命中层级，不参与尺寸计算。 */
    Derived& zIndex(int value) {
        element_->zIndex = value;
        return self();
    }

    /** @brief 按自身布局框裁剪自身及子树的绘制和命中区域。 */
    Derived& clip(bool value = true) {
        element_->clip = value;
        return self();
    }

    /** @brief 设置按压时的视觉缩放系数，1 不缩放。 */
    Derived& pressedScale(float value) {
        element_->pressedScale = std::clamp(value, 0.80f, 1.0f);
        return self();
    }

    /** @brief 开启本节点的指针交互命中。 */
    Derived& interactive(bool value = true) {
        element_->interactive = value;
        if (value) {
            element_->cursor = CursorShape::Hand;
        }
        return self();
    }

    // Participate in hit testing without implying an action or hand cursor.
    // Use for transparent modal/popup surfaces that intentionally block input
    // from reaching the content behind them.
    /** @brief 使节点拦截指针命中，避免事件穿透到下层。 */
    Derived& blockPointer(bool value = true) {
        element_->interactive = value;
        if (value) {
            element_->cursor = CursorShape::Arrow;
        }
        return self();
    }

    /** @brief 允许节点获得键盘焦点。 */
    Derived& focusable(bool value = true) {
        element_->focusable = value;
        element_->interactive = value || element_->interactive;
        return self();
    }

    /** @brief 按下该交互节点时保留已有键盘焦点。 */
    Derived& preserveFocusOnPress(bool value = true) {
        element_->preserveFocusOnPress = value;
        return self();
    }

    /** @brief 设置控件语义，name 应描述用途而非装饰图标。 */
    Derived& accessible(AccessibleRole role, std::string name, std::string value = {}) {
        element_->accessibleRole = role;
        element_->accessibleName = std::move(name);
        element_->accessibleValue = std::move(value);
        return self();
    }
    /** @brief 设置语义快照中的勾选状态。 */
    Derived& accessibleChecked(bool value) { element_->accessibleChecked = value; return self(); }
    /** @brief 设置语义快照中的选择状态。 */
    Derived& accessibleSelected(bool value) { element_->accessibleSelected = value; return self(); }
    /** @brief 设置面向辅助技术的控件名称，避免仅依赖图标或占位符。 */
    Derived& accessibleName(std::string value) { element_->accessibleName = std::move(value); return self(); }
    /** @brief 设置语义快照中的展开状态。 */
    Derived& accessibleExpanded(bool value) { element_->accessibleExpanded = value; return self(); }
    /** @brief 从语义快照中隐藏本节点。 */
    Derived& accessibleHidden(bool value = true) { element_->accessibleHidden = value; return self(); }
    /** @brief 排除 Tab 停靠，不影响鼠标交互。 */
    Derived& tabStop(bool value) { element_->tabStop = value; return self(); }
    /** @brief 标记同组焦点导航节点，名称在页面内保持稳定。 */
    Derived& focusGroup(const std::string& id);
    /** @brief 方向键切换 focusGroup 成员时是否激活；菜单应关闭，单选组选项保持开启。 */
    Derived& activateOnFocus(bool value) { element_->activateOnFocus = value; return self(); }
    /** @brief 活动 scope 约束键盘焦点；关闭后恢复之前的焦点。 */
    Derived& focusScope(bool value = true) { element_->focusScope = value; return self(); }
    /** @brief 绑定作用域的关闭请求回调。 */
    Derived& onDismiss(std::function<void()> callback) { element_->onDismiss = std::move(callback); return self(); }
    /** @brief 点击目标位于整个子树之外时调用；不吞掉目标控件的正常点击。 */
    Derived& onOutsidePress(std::function<void()> callback) { element_->onOutsidePress = std::move(callback); return self(); }

    /** @brief 指定 IME 候选框定位区域；使用节点局部逻辑坐标。 */
    Derived& imeRect(float xValue, float yValue, float widthValue, float heightValue) {
        element_->hasImeRect = true;
        element_->imeRect = {
            xValue,
            yValue,
            std::max(0.0f, widthValue),
            std::max(0.0f, heightValue)
        };
        return self();
    }

    /** @brief 设置禁用状态，阻止该控件的正常用户操作。 */
    Derived& disabled(bool value = true) {
        element_->disabled = value;
        return self();
    }

    /** @brief 指定指针悬停在交互节点上时的光标形状。 */
    Derived& cursor(CursorShape value) {
        element_->cursor = value;
        return self();
    }

    /** @brief 选择布局框命中、视觉变换命中或不命中。 */
    Derived& hitTestMode(HitTestMode value) {
        element_->hitTestMode = value;
        return self();
    }

    /** @brief 按视觉变换后的区域命中；默认命中仍使用布局框。 */
    Derived& transformedHitTest(bool value = true) {
        element_->hitTestMode = value ? HitTestMode::Transformed : HitTestMode::Layout;
        return self();
    }

    /** @brief 设置不透明度；0 为透明，1 为完全不透明。 */
    Derived& opacity(float value) {
        element_->opacity = std::clamp(value, 0.0f, 1.0f);
        return self();
    }

    /** @brief 设置视觉平移，不改变父布局分配的空间。 */
    Derived& translate(float xValue, float yValue) {
        element_->transform.translate = {xValue, yValue};
        return self();
    }

    /** @brief 设置三维视觉平移，不改变布局尺寸。 */
    Derived& translate3d(float xValue, float yValue, float zValue) {
        element_->transform.translate = {xValue, yValue};
        element_->transform.translateZ = zValue;
        return self();
    }

    /** @brief 设置横向视觉平移，不重新排列兄弟节点。 */
    Derived& translateX(float value) {
        element_->transform.translate.x = value;
        return self();
    }

    /** @brief 设置纵向视觉平移，不重新排列兄弟节点。 */
    Derived& translateY(float value) {
        element_->transform.translate.y = value;
        return self();
    }

    /** @brief 设置深度方向视觉平移；配合透视变换使用。 */
    Derived& translateZ(float value) {
        element_->transform.translateZ = value;
        return self();
    }

    /** @brief 设置缩放系数；1 表示原尺寸。 */
    Derived& scale(float value) {
        element_->transform.scale = {value, value};
        return self();
    }

    /** @brief 设置缩放系数；1 表示原尺寸。 */
    Derived& scale(float xValue, float yValue) {
        element_->transform.scale = {xValue, yValue};
        return self();
    }

    /** @brief 设置平面视觉旋转，角度使用弧度。 */
    Derived& rotate(float radians) {
        element_->transform.rotate = radians;
        return self();
    }

    /** @brief 设置绕 X 轴的视觉旋转，使用弧度。 */
    Derived& rotateX(float radians) {
        element_->transform.rotateX = radians;
        return self();
    }

    /** @brief 设置绕 Y 轴的视觉旋转，使用弧度。 */
    Derived& rotateY(float radians) {
        element_->transform.rotateY = radians;
        return self();
    }

    /** @brief 设置绕 Z 轴的视觉旋转，使用弧度。 */
    Derived& rotateZ(float radians) {
        element_->transform.rotate = radians;
        return self();
    }

    /** @brief 设置透视距离，配合三维视觉变换使用。 */
    Derived& perspective(float value) {
        element_->transform.perspective = std::max(0.0f, value);
        return self();
    }

    /** @brief 设置变换原点相对布局框的比例坐标。 */
    Derived& transformOrigin(float xValue, float yValue) {
        element_->transform.origin = {xValue, yValue};
        return self();
    }

    /** @brief 控制 hover 与 press 状态颜色是否平滑过渡。 */
    Derived& smoothStates(bool value = true) {
        element_->smoothStateColors = value;
        return self();
    }

    /** @brief 关闭状态颜色平滑，在状态变化时立即切换。 */
    Derived& instantStates() {
        element_->smoothStateColors = false;
        return self();
    }

    /** @brief 绑定点击回调；回调被保存，在 Runtime 派发时调用。 */
    Derived& onClick(std::function<void()> callback) {
        element_->interactive = true;
        element_->cursor = CursorShape::Hand;
        element_->onClick = std::move(callback);
        if (element_->onClick) {
            element_->focusable = true;
            if (element_->accessibleRole == AccessibleRole::None) element_->accessibleRole = AccessibleRole::Button;
        }
        return self();
    }

    /** @brief 绑定被接受的指针按下回调。 */
    Derived& onPress(std::function<void(const PointerEvent&, const Rect&)> callback) {
        element_->interactive = true;
        element_->cursor = CursorShape::Hand;
        element_->onPress = std::move(callback);
        return self();
    }

    /** @brief 绑定捕获指针释放回调。 */
    Derived& onRelease(std::function<void(const PointerEvent&, const Rect&)> callback) {
        element_->interactive = true;
        element_->cursor = CursorShape::Hand;
        element_->onRelease = std::move(callback);
        return self();
    }

    /** @brief 绑定指针移动回调；bool 返回值用于报告是否处理。 */
    Derived& onMove(std::function<bool(const PointerEvent&, const Rect&)> callback) {
        element_->interactive = true;
        element_->cursor = CursorShape::Hand;
        element_->onMove = std::move(callback);
        return self();
    }

    /** @brief 绑定指针移动通知，回调执行后按已处理事件上报。 */
    template <typename Callback,
              typename = std::enable_if_t<!std::is_convertible_v<Callback, std::function<bool(const PointerEvent&, const Rect&)>>>>
    Derived& onMove(Callback callback) {
        element_->interactive = true;
        element_->cursor = CursorShape::Hand;
        element_->onMove = [callback = std::move(callback)](const PointerEvent& event, const Rect& bounds) mutable {
            callback(event, bounds);
            return true;
        };
        return self();
    }

    /** @brief 绑定上下文菜单请求；事件中包含指针位置与按钮。 */
    Derived& onContextMenu(std::function<void(const PointerEvent&, const Rect&)> callback) {
        element_->interactive = true;
        element_->cursor = CursorShape::Hand;
        element_->onContextMenu = std::move(callback);
        return self();
    }

    /** @brief 绑定悬停状态变化回调，参数表示是否进入。 */
    Derived& onHover(std::function<void(bool)> callback) {
        element_->interactive = true;
        element_->onHoverChanged = std::move(callback);
        return self();
    }

    /** @brief 绑定键盘焦点获得或失去的通知。 */
    Derived& onFocusChanged(std::function<void(bool)> callback) {
        element_->focusable = true;
        element_->interactive = true;
        element_->onFocusChanged = std::move(callback);
        return self();
    }

    /** @brief 指定允许触发交互的鼠标按钮集合；默认接受左键。 */
    Derived& acceptedButtons(PointerButtons buttons) {
        element_->interactive = true;
        element_->acceptedButtons = buttons;
        return self();
    }

    /** @brief 指定识别拖动前的最小逻辑距离。 */
    Derived& dragThreshold(float value) {
        element_->dragThreshold = std::max(0.0f, value);
        return self();
    }

    /** @brief 绑定键盘逻辑键回调；文字与 IME 输入走独立接口。 */
    Derived& onKeyEvent(std::function<bool(const KeyEvent&)> callback) {
        element_->focusable = true;
        element_->interactive = true;
        element_->onKeyEvent = std::move(callback);
        return self();
    }

    /** @brief 绑定文字、粘贴与 IME 输入回调，不用于处理逻辑键。 */
    Derived& onTextInput(std::function<void(const TextInputEvent&)> callback) {
        element_->focusable = true;
        element_->interactive = true;
        element_->onTextInput = std::move(callback);
        return self();
    }

    /** @brief 绑定滚轮或触摸滚动回调。 */
    Derived& onScroll(std::function<void(const ScrollEvent&)> callback) {
        element_->interactive = true;
        element_->onScroll = std::move(callback);
        return self();
    }

    /** @brief 绑定多指平移、缩放和旋转手势回调。 */
    Derived& onGesture(std::function<void(const GestureEvent&)> callback) {
        element_->interactive = true;
        element_->onGesture = std::move(callback);
        return self();
    }

    /** @brief 绑定 Runtime 滚动偏移变化通知。 */
    Derived& onScrollOffsetChanged(std::function<void(float)> callback) {
        element_->interactive = true;
        element_->onScrollOffsetChanged = std::move(callback);
        return self();
    }

    /** @brief 指定滚动位置变化是否请求重新组合子内容。 */
    Derived& composeOnScrollOffsetChange(bool value = true) {
        element_->composeOnScrollOffsetChange = value;
        return self();
    }

    /** @brief 绑定拖动回调；捕获按钮与增量由事件携带。 */
    Derived& onDrag(std::function<void(const DragEvent&)> callback) {
        element_->interactive = true;
        element_->onDrag = std::move(callback);
        return self();
    }

    /** @brief 绑定定时触发回调；间隔使用秒。 */
    Derived& onTimer(float seconds, std::function<void()> callback) {
        element_->timerSeconds = std::max(0.0f, seconds);
        element_->onTimer = std::move(callback);
        return self();
    }

    /** @brief 注册每帧更新回调；参数为本帧秒数，启用时会持续请求更新。 */
    Derived& onFrame(std::function<void(float)> callback) {
        element_->onFrame = std::move(callback);
        return self();
    }

    /** @brief 借用指定交互节点的状态驱动视觉反馈，避免重复建立交互区域。 */
    Derived& visualStateFrom(const std::string& id, float pressedScaleValue = 0.965f);
    /** @brief 根据指定节点的 hover 状态驱动透明度。 */
    Derived& hoverOpacityFrom(const std::string& id, float hiddenOpacity = 0.0f, float visibleOpacity = 1.0f);
    /** @brief 让 Runtime 根据指针状态更新视觉变换，避免每次移动重新 compose。 */
    Derived& runtimePointerTransformFrom(const std::string& id,
                                         float maxRotateXRadians = 0.0f,
                                         float maxRotateYRadians = 0.0f,
                                         float hoverScale = 1.0f,
                                         float maxTranslateX = 0.0f,
                                         float maxTranslateY = 0.0f);
    /** @brief 让 Runtime 从指定指针区域计算倾斜反馈。 */
    Derived& runtimePointerTiltFrom(const std::string& id, float maxTiltRadians, float hoverScale = 1.0f);
    /** @brief 声明 Runtime 管理的滚动偏移、上限与步长。 */
    Derived& scrollState(const std::string& id, float offset, float maxOffset, float step = 48.0f);
    /** @brief 让内容位置跟随指定 Runtime 滚动状态。 */
    Derived& scrollContentFrom(const std::string& id);
    /** @brief 将指针拖动映射为指定滚动状态的偏移。 */
    Derived& scrollDragFrom(const std::string& id, float travel);
    /** @brief 让滚动条滑块位置跟随指定 Runtime 状态；travel 为可移动逻辑距离。 */
    Derived& scrollThumbFrom(const std::string& id, float travel);
    Derived& scrollHorizontal(bool value = true);
    /** @brief 声明 Runtime 滑块状态；value 与回调值使用 0..1。 */
    Derived& sliderState(const std::string& id,
                         float value,
                         float width,
                         float knobSize,
                         std::function<void(float)> callback = {}, float step = 0.0f);
    /** @brief 将当前区域的指针位置映射为指定 Runtime 滑块值。 */
    Derived& sliderInputFrom(const std::string& id);
    /** @brief 让填充长度跟随指定 Runtime 滑块值。 */
    Derived& sliderFillFrom(const std::string& id);
    /** @brief 让旋钮位置跟随指定 Runtime 滑块值。 */
    Derived& sliderKnobFrom(const std::string& id);

    /** @brief 配置状态变化的过渡；duration 使用秒。 */
    Derived& transition(const Transition& value) {
        element_->transition = value;
        return self();
    }

    /** @brief 配置状态变化的过渡；duration 使用秒。 */
    Derived& transition(float durationSeconds, Ease ease = Ease::OutCubic) {
        element_->transition = Transition::make(durationSeconds, ease);
        return self();
    }

    /** @brief 指定内容变化键；键不变时允许复用内容缓存，正文改变必须更新键。 */
    Derived& dirtyKey(std::string value) {
        element_->dirtyKey = std::move(value);
        return self();
    }

    /** @brief 选择参与过渡的属性位集合。 */
    Derived& animate(AnimProperty property) {
        element_->transition.enabled = true;
        element_->transition.properties = property;
        if (hasAnimProperty(property, AnimProperty::Frame)) {
            element_->explicitFrameAnimation = true;
        }
        return self();
    }

    /** @brief 注册子内容组合函数；捕获的引用须在函数执行时仍有效。 */
    template <typename Fn>
    Derived& content(Fn&& compose);

    /** @brief 把当前配置声明到 Ui；在本次 compose 中调用以生成组件节点。 */
    void build() {}

protected:
    BuilderBase(Ui& ui, Element* element) : ui_(&ui), element_(element) {}

    Derived& self() {
        return static_cast<Derived&>(*this);
    }

    Ui* ui_ = nullptr;
    Element* element_ = nullptr;
};

/** @brief 形状视觉属性构建器；与具体图元共享填充、边框和变换配置。 */
template <typename Derived>
class ShapeBuilderBase : public BuilderBase<Derived> {
public:
    using BuilderBase<Derived>::BuilderBase;

    /** @brief 指定当前图元颜色；分量使用 0..1 的 RGBA。 */
    Derived& color(const Color& value) {
        this->element_->color = value;
        return this->self();
    }

    /** @brief 指定渐变颜色与方向。 */
    Derived& gradient(const Gradient& value) {
        this->element_->gradient = value;
        return this->self();
    }

    /** @brief 指定渐变颜色与方向。 */
    Derived& gradient(const Color& start, const Color& end, GradientDirection direction = GradientDirection::Vertical) {
        this->element_->gradient = {true, start, end, direction};
        return this->self();
    }

    /** @brief 设置圆角的逻辑半径。 */
    Derived& radius(float value) {
        this->element_->radius = std::max(0.0f, value);
        return this->self();
    }

    /** @brief 设置边框宽度与颜色；宽度使用逻辑单位。 */
    Derived& border(float widthValue, const Color& colorValue) {
        this->element_->border = {std::max(0.0f, widthValue), colorValue};
        return this->self();
    }

    /** @brief 设置边框宽度与颜色；宽度使用逻辑单位。 */
    Derived& border(const Border& value) {
        this->element_->border = value;
        return this->self();
    }

    /** @brief 设置外阴影；模糊、偏移与扩张均使用逻辑单位。 */
    Derived& shadow(float blur, float offsetY, const Color& colorValue) {
        this->element_->shadow = {true, {0.0f, offsetY}, std::max(0.0f, blur), 0.0f, colorValue, false};
        return this->self();
    }

    /** @brief 设置外阴影；模糊、偏移与扩张均使用逻辑单位。 */
    Derived& shadow(float blur, float offsetX, float offsetY, const Color& colorValue) {
        this->element_->shadow = {true, {offsetX, offsetY}, std::max(0.0f, blur), 0.0f, colorValue, false};
        return this->self();
    }

    /** @brief 设置向形状内部绘制的阴影。 */
    Derived& insetShadow(float blur, float offsetY, const Color& colorValue) {
        this->element_->shadow = {true, {0.0f, offsetY}, std::max(0.0f, blur), 0.0f, colorValue, true};
        return this->self();
    }

    /** @brief 设置向形状内部绘制的阴影。 */
    Derived& insetShadow(float blur, float offsetX, float offsetY, const Color& colorValue) {
        this->element_->shadow = {true, {offsetX, offsetY}, std::max(0.0f, blur), 0.0f, colorValue, true};
        return this->self();
    }

    /** @brief 设置外阴影；模糊、偏移与扩张均使用逻辑单位。 */
    Derived& shadow(const Shadow& value) {
        this->element_->shadow = value;
        return this->self();
    }

    /** @brief 设置模糊半径；使用逻辑单位。 */
    Derived& blur(float value) {
        this->element_->blur = std::max(0.0f, value);
        return this->self();
    }

    /** @brief 设置不透明度；0 为透明，1 为完全不透明。 */
    Derived& opacity(float value) {
        this->element_->opacity = std::clamp(value, 0.0f, 1.0f);
        return this->self();
    }

    /** @brief 设置视觉平移，不改变父布局分配的空间。 */
    Derived& translate(float xValue, float yValue) {
        this->element_->transform.translate = {xValue, yValue};
        return this->self();
    }

    /** @brief 设置三维视觉平移，不改变布局尺寸。 */
    Derived& translate3d(float xValue, float yValue, float zValue) {
        this->element_->transform.translate = {xValue, yValue};
        this->element_->transform.translateZ = zValue;
        return this->self();
    }

    /** @brief 设置横向视觉平移，不重新排列兄弟节点。 */
    Derived& translateX(float value) {
        this->element_->transform.translate.x = value;
        return this->self();
    }

    /** @brief 设置纵向视觉平移，不重新排列兄弟节点。 */
    Derived& translateY(float value) {
        this->element_->transform.translate.y = value;
        return this->self();
    }

    /** @brief 设置深度方向视觉平移；配合透视变换使用。 */
    Derived& translateZ(float value) {
        this->element_->transform.translateZ = value;
        return this->self();
    }

    /** @brief 设置缩放系数；1 表示原尺寸。 */
    Derived& scale(float value) {
        this->element_->transform.scale = {value, value};
        return this->self();
    }

    /** @brief 设置缩放系数；1 表示原尺寸。 */
    Derived& scale(float xValue, float yValue) {
        this->element_->transform.scale = {xValue, yValue};
        return this->self();
    }

    /** @brief 设置平面视觉旋转，角度使用弧度。 */
    Derived& rotate(float radians) {
        this->element_->transform.rotate = radians;
        return this->self();
    }

    /** @brief 设置绕 X 轴的视觉旋转，使用弧度。 */
    Derived& rotateX(float radians) {
        this->element_->transform.rotateX = radians;
        return this->self();
    }

    /** @brief 设置绕 Y 轴的视觉旋转，使用弧度。 */
    Derived& rotateY(float radians) {
        this->element_->transform.rotateY = radians;
        return this->self();
    }

    /** @brief 设置绕 Z 轴的视觉旋转，使用弧度。 */
    Derived& rotateZ(float radians) {
        this->element_->transform.rotate = radians;
        return this->self();
    }

    /** @brief 设置透视距离，配合三维视觉变换使用。 */
    Derived& perspective(float value) {
        this->element_->transform.perspective = std::max(0.0f, value);
        return this->self();
    }

    /** @brief 设置变换原点相对布局框的比例坐标。 */
    Derived& transformOrigin(float xValue, float yValue) {
        this->element_->transform.origin = {xValue, yValue};
        return this->self();
    }

    /** @brief 开启本节点的指针交互命中。 */
    Derived& interactive(bool value = true) {
        this->element_->interactive = value;
        if (value) {
            this->element_->cursor = CursorShape::Hand;
        }
        return this->self();
    }

    /** @brief 设置悬停状态的填充颜色。 */
    Derived& hoverColor(const Color& value) {
        if (!this->element_->hasStateColors) {
            this->element_->inheritPressedColor = true;
        }
        this->element_->hoverColor = value;
        this->element_->inheritHoverColor = false;
        this->element_->hasStateColors = true;
        return this->self();
    }

    /** @brief 设置按下状态的填充颜色。 */
    Derived& pressedColor(const Color& value) {
        if (!this->element_->hasStateColors) {
            this->element_->inheritHoverColor = true;
        }
        this->element_->pressedColor = value;
        this->element_->inheritPressedColor = false;
        this->element_->hasStateColors = true;
        return this->self();
    }

    /** @brief 设置正常、悬停与按下三种状态的填充颜色。 */
    Derived& states(const Color& normal, const Color& hover, const Color& pressed) {
        this->element_->color = normal;
        this->element_->hoverColor = hover;
        this->element_->pressedColor = pressed;
        this->element_->inheritHoverColor = false;
        this->element_->inheritPressedColor = false;
        this->element_->hasStateColors = true;
        this->element_->interactive = true;
        this->element_->cursor = CursorShape::Hand;
        return this->self();
    }

    /** @brief 绑定点击回调；回调被保存，在 Runtime 派发时调用。 */
    Derived& onClick(std::function<void()> callback) {
        this->element_->interactive = true;
        this->element_->cursor = CursorShape::Hand;
        this->element_->onClick = std::move(callback);
        if (this->element_->onClick) {
            this->element_->focusable = true;
            if (this->element_->accessibleRole == AccessibleRole::None) this->element_->accessibleRole = AccessibleRole::Button;
        }
        return this->self();
    }

    /** @brief 绑定指针移动回调；bool 返回值用于报告是否处理。 */
    Derived& onMove(std::function<bool(const PointerEvent&, const Rect&)> callback) {
        this->element_->interactive = true;
        this->element_->cursor = CursorShape::Hand;
        this->element_->onMove = std::move(callback);
        return this->self();
    }

    /** @brief 绑定指针移动通知，回调执行后按已处理事件上报。 */
    template <typename Callback,
              typename = std::enable_if_t<!std::is_convertible_v<Callback, std::function<bool(const PointerEvent&, const Rect&)>>>>
    Derived& onMove(Callback callback) {
        this->element_->interactive = true;
        this->element_->cursor = CursorShape::Hand;
        this->element_->onMove = [callback = std::move(callback)](const PointerEvent& event, const Rect& bounds) mutable {
            callback(event, bounds);
            return true;
        };
        return this->self();
    }

    /** @brief 绑定上下文菜单请求；事件中包含指针位置与按钮。 */
    Derived& onContextMenu(std::function<void(const PointerEvent&, const Rect&)> callback) {
        this->element_->interactive = true;
        this->element_->cursor = CursorShape::Hand;
        this->element_->onContextMenu = std::move(callback);
        return this->self();
    }

};

} // namespace core::dsl
