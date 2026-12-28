#pragma once

// Ui 装配器。工厂方法（row/text/rect/…）声明在类内、定义在各家族头——
// 本头不得 include 任何家族头（dsl_layout/dsl_loader/dsl_shapes/dsl_text/
// dsl_image.h），否则家族间隔离失效；把工厂体挪回类内同罪。
// 末尾是 BuilderBase 离线模板成员定义（依赖本文件内已完整的 Ui）。

#include "core/dsl_core.h"
#include "core/dsl_builder_base.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace core::dsl {

/** @brief 每个 Runtime 的声明式界面构建上下文；begin/end 组织一次组合，稳定 id 用于跨帧状态复用。 */
class Ui {
public:
    /** @brief 开始一次指定页面的 UI 声明；同一页面的 id 在帧间保持稳定。 */
    void begin(const std::string& pageId = "") {
        pageId_ = pageId;
        roots_.clear();
        orderedRoots_.clear();
        hasDependentVisuals_ = false;
        hasBackdropBlur_ = false;
        stack_.clear();
        scopeStack_.clear();
        index_.clear();
        generatedId_ = 0;
        windowScreen_ = Screen{};
    }

    void end() {
        stack_.clear();
    }

    // 工厂方法族：调用某个家族工厂前，对应家族头必须已包含
    //（ui.text() → dsl_text.h，详见各家族头）。
    LayoutBuilder row(const std::string& id = "");
    LayoutBuilder column(const std::string& id = "");
    LayoutBuilder flow(const std::string& id = "");
    LayoutBuilder stack(const std::string& id = "");
    // 根级 stack：在嵌套 content 里声明也挂到窗口根（不受任一祖先 clip 约束），
    // 供模态浮层逃逸页面裁剪用。
    LayoutBuilder rootStack(const std::string& id = "");
    // 窗口级浮层根（contextmenu/toast/datepicker 等）：宿主注入了窗口尺幅时挂到
    // 窗口根、并把页面原点偏移（窗口尺幅 − 页面尺幅）锚好，子节点继续用页面相对
    // 坐标；x/y = 浮层自身在页面坐标里的位置（已并入原点偏移）。未注入窗口尺幅
    // 时退回普通 stack（旧行为）。浮层因此与页面根同层排序，不被页面子树吸收的
    // z 上界顶到弹窗之上。
    LayoutBuilder overlayStack(const std::string& id, float pageWidth, float pageHeight,
                               float x = 0.0f, float y = 0.0f);
    LoaderBuilder loader(const std::string& id);
    RectBuilder rect(const std::string& id);
    ShadertoyBuilder shadertoy(const std::string& id);
    PolygonBuilder polygon(const std::string& id);
    TextBuilder text(const std::string& id);
    ImageBuilder image(const std::string& id);
    SvgBuilder svg(const std::string& id);

    /** @brief 按给定逻辑宽高完成测量与定位，更新元素的 frame。 */
    void layout(float width, float height) {
        for (const auto& root : roots_) {
            std::vector<std::pair<Element*, Node*>> links;
            std::unique_ptr<Node> layoutRoot = buildLayoutNode(*root, links);
            layoutRoot->measure(width, height);
            layoutRoot->layout(root->hasX ? root->x : 0.0f, root->hasY ? root->y : 0.0f);
            for (const auto& link : links) {
                link.first->frame = link.second->frame();
            }
        }
        rebuildOrderedElements();
    }

    void layout(const Screen& screen) {
        layout(screen.width, screen.height);
    }

    // 本帧窗口逻辑尺幅（Runtime 每次 compose 注入）：嵌套组件据此把浮层提升到
    // 窗口级，缺省 0 = 宿主未提供，组件退回自身 screen 语义。
    void setWindowScreen(const Screen& value) { windowScreen_ = value; }
    const Screen& windowScreen() const { return windowScreen_; }

    // 本帧元素总数（index_ 即当帧元素集合，O(1)）。性能诊断用（bug259 每帧建元数
    // 取证），也为后续布局告警/容量画像留通用缝。
    std::size_t elementCount() const { return index_.size(); }

    Element* find(const std::string& id) {
        const auto it = index_.find(resolveId(id));
        return it == index_.end() ? nullptr : it->second;
    }

    const Element* find(const std::string& id) const {
        const auto it = index_.find(resolveId(id));
        return it == index_.end() ? nullptr : it->second;
    }

    const std::vector<std::unique_ptr<Element>>& roots() const {
        return roots_;
    }

    const std::vector<const Element*>& orderedRoots() const {
        return orderedRoots_;
    }

    bool hasDependentVisuals() const {
        return hasDependentVisuals_;
    }

    bool hasBackdropBlur() const {
        return hasBackdropBlur_;
    }

    bool isFocused(const std::string& id) const {
        return !focusedId_.empty() && focusedId_ == resolveId(id);
    }

    // 最近一次聚焦来自键盘（Tab/方向/Enter/Space）；鼠标按下即置假。供「仅键盘聚焦显示
    // 焦点环」类样式判定（#28 §3.1）。
    bool isFocusVisible() const {
        return focusVisible_;
    }

    // 请求把焦点移动到一个元素（点击之外的编程式聚焦，如「新建笔记后自动
    // 聚焦编辑器」）。id 用与 state()/isFocused() 一致的相对写法；请求挂到
    // 帧末由 Runtime::compose 消费：
    //   - 本帧元素树里没有该元素 → 请求丢弃（不排队等待后续帧）
    //   - 同一帧多次请求 → 最后一次生效
    //   - 派发回调（onClick/onKeyEvent 等）与 compose 内调用均安全
    void requestFocus(const std::string& id) {
        pendingFocusId_ = id;
    }

    // 编程式滚动跟随（如「caret 滚出安全区后把视口拉回来」）。id 用与
    // scrollView/state() 一致的相对写法，**存 raw id**、不在请求时解析
    // （scope 上下文错配时请求时 resolve 会静默 no-op，见 requestFocus
    // 同款语义——审计 minor）；请求挂到帧末由 Runtime::compose 消费
    // （Runtime::consumePendingScrollOffsets → Runtime::setScrollOffset）：
    //   - 本帧元素树里没有该元素 → 请求丢弃（不排队等待后续帧）
    //   - 同一帧内同 id 多次请求 → 只保留最后一个 offset（per-id 去重，
    //     避免多次 onChange / 脏标 / 击穿一次性标志）
    //   - 派发回调（onScrollOffsetChanged 等）与 compose 内调用均安全
    void setScrollOffset(const std::string& id, float offset) {
        for (auto& [pendingId, pendingOffset] : pendingScrollOffsets_) {
            if (pendingId == id) {
                pendingOffset = offset;  // 同 id 覆盖 offset，不新增条目
                return;
            }
        }
        pendingScrollOffsets_.emplace_back(id, offset);
    }

    template <typename T>
    T& state(const std::string& id) {
        return stateStore_.get<T>(resolveId(id));
    }

    void releaseStateScope(const std::string& id) {
        const std::string scope = resolveId(id);
        stateStore_.releasePrefix(scope);
        releasedStateScopes_.push_back(scope);
    }

    void clearState() {
        stateStore_.clear();
        releasedStateScopes_.clear();
    }

private:
    friend class Runtime;
    friend class LoaderBuilder;
    friend class BuilderBase<LayoutBuilder>;
    friend class BuilderBase<RectBuilder>;
    friend class BuilderBase<ShadertoyBuilder>;
    friend class BuilderBase<PolygonBuilder>;
    friend class BuilderBase<TextBuilder>;
    friend class BuilderBase<ImageBuilder>;

    void setFocusedId(const std::string& id) {
        focusedId_ = id;
    }

    // requestFocus() 的请求取件口（Runtime::compose 帧末消费，取出即清空）
    std::string consumePendingFocusId() {
        std::string id;
        pendingFocusId_.swap(id);
        return id;
    }

    void setFocusVisible(bool visible) {
        focusVisible_ = visible;
    }

    std::vector<std::string> consumeReleasedStateScopes() {
        std::vector<std::string> scopes = std::move(releasedStateScopes_);
        releasedStateScopes_.clear();
        return scopes;
    }

    Element* addElement(ElementKind kind, const std::string& id, bool root = false) {
        auto element = std::make_unique<Element>();
        element->kind = kind;
        element->id = id.empty() ? makeGeneratedId(kind) : resolveId(id);
        Element* raw = element.get();

        if (root || stack_.empty()) {
            // 根层即堆叠上下文：根元素的子树 z 上界不外泄到根层兄弟排序，
            // 否则页面里任一高 z 浮层会把整棵页面根顶到弹窗根之上（z 序反转）。
            raw->stackingContext = true;
            roots_.push_back(std::move(element));
        } else {
            stack_.back()->children.push_back(std::move(element));
        }

        index_[raw->id] = raw;
        return raw;
    }

    void push(Element* element) {
        stack_.push_back(element);
    }

    void pop() {
        if (!stack_.empty()) {
            stack_.pop_back();
        }
    }

    void pushScope(const std::string& id) {
        const std::string scope = normalizeScopeId(id);
        if (!scope.empty()) {
            scopeStack_.push_back(scope);
        }
    }

    void popScope() {
        if (!scopeStack_.empty()) {
            scopeStack_.pop_back();
        }
    }

    std::string resolveId(const std::string& id) const {
        if (id.empty()) {
            return id;
        }

        std::string scopePrefix = pageId_;
        for (const std::string& scope : scopeStack_) {
            if (!scopePrefix.empty()) {
                scopePrefix += ".";
            }
            scopePrefix += scope;
        }
        if (scopePrefix.empty()) {
            return id;
        }

        const std::string prefix = scopePrefix + ".";
        if (id.rfind(prefix, 0) == 0) {
            return id;
        }
        return scopePrefix + "." + id;
    }

    std::string normalizeScopeId(const std::string& id) const {
        if (id.empty()) {
            return {};
        }
        const std::string pagePrefix = pageId_.empty() ? std::string{} : pageId_ + ".";
        std::string scope = id;
        if (!pagePrefix.empty() && scope.rfind(pagePrefix, 0) == 0) {
            scope = scope.substr(pagePrefix.size());
        }
        for (const std::string& parent : scopeStack_) {
            const std::string parentPrefix = parent + ".";
            if (scope.rfind(parentPrefix, 0) == 0) {
                scope = scope.substr(parentPrefix.size());
            }
        }
        return scope;
    }

    std::string makeGeneratedId(ElementKind kind) {
        const char* prefix = "__stack";
        if (kind == ElementKind::Row) {
            prefix = "__row";
        } else if (kind == ElementKind::Column) {
            prefix = "__column";
        } else if (kind == ElementKind::Rect) {
            prefix = "__rect";
        } else if (kind == ElementKind::Shadertoy) {
            prefix = "__shadertoy";
        } else if (kind == ElementKind::Polygon) {
            prefix = "__polygon";
        } else if (kind == ElementKind::Text) {
            prefix = "__text";
        } else if (kind == ElementKind::Image) {
            prefix = "__image";
        } else if (kind == ElementKind::Svg) {
            prefix = "__svg";
        }
        return resolveId(std::string(prefix) + "." + std::to_string(generatedId_++));
    }

    static std::unique_ptr<Node> buildLayoutNode(Element& element, std::vector<std::pair<Element*, Node*>>& links) {
        auto node = std::make_unique<Node>(element.layoutType());
        node->setWidth(element.width);
        node->setHeight(element.height);
        node->setMargin(element.margin);
        node->setPadding(element.padding);
        node->setPosition(element.x, element.y, element.hasX, element.hasY);
        node->setSpacing(element.spacing);
        node->setLineSpacing(element.lineSpacing);
        node->setMainAlign(element.mainAlign);
        node->setCrossAlign(element.crossAlign);
        node->setMinWidth(element.minLayoutWidth);
        node->setMinHeight(element.minLayoutHeight);
        node->setMaxWidth(element.maxLayoutWidth);
        node->setMaxHeight(element.maxLayoutHeight);
        node->setFlexGrow(element.flexGrow);
        node->setFlexShrink(element.flexShrink);
        node->setIgnoreLayout(element.ignoreLayout);
        if (element.kind == ElementKind::Text) {
            TextStyle style;
            style.text = element.text;
            style.fontFamily = element.fontFamily;
            style.fontSize = element.fontSize;
            style.fontWeight = element.fontWeight;
            style.maxWidth = element.maxWidth;
            style.wrap = element.wrap;
            style.overflow = element.overflow;
            style.lineHeight = element.lineHeight;
            style.maxLines = element.maxLines;
            node->setMeasureFunction([style = std::move(style), constrain = element.maxLines > 0](float width, float) mutable {
                if (style.wrap || constrain) {
                    TextStyle constrained = style;
                    if (width > 0.0f) {
                        constrained.maxWidth = style.maxWidth > 0.0f ? std::min(width, style.maxWidth) : width;
                    }
                    const Vec2 size = TextPrimitive::measureTextSize(constrained);
                    return LayoutRect{0.0f, 0.0f, size.x, size.y};
                }
                const Vec2 size = TextPrimitive::measureTextSize(style);
                return LayoutRect{0.0f, 0.0f, size.x, size.y};
            });
        }

        Node* raw = node.get();
        links.push_back({&element, raw});
        for (auto& child : element.children) {
            raw->addChild(buildLayoutNode(*child, links));
        }
        return node;
    }

    void rebuildOrderedElements() {
        orderedRoots_.clear();
        orderedRoots_.reserve(roots_.size());
        hasDependentVisuals_ = false;
        hasBackdropBlur_ = false;
        for (const auto& root : roots_) {
            orderedRoots_.push_back(root.get());
            rebuildOrderedChildren(*root);
            hasDependentVisuals_ = hasDependentVisuals_ || root->subtreeHasDependentVisuals;
            hasBackdropBlur_ = hasBackdropBlur_ || root->subtreeHasBackdropBlur;
        }
        std::stable_sort(orderedRoots_.begin(), orderedRoots_.end(), [](const Element* a, const Element* b) {
            return a->subtreeMaxZIndex < b->subtreeMaxZIndex;
        });
    }

    static void rebuildOrderedChildren(Element& element) {
        element.orderedChildren.clear();
        element.orderedChildren.reserve(element.children.size());
        element.subtreeNeedsUpdate = elementNeedsUpdate(element);
        element.subtreeMaxZIndex = element.zIndex;
        element.subtreeHasDependentVisuals = elementHasDependentVisuals(element);
        element.subtreeHasBackdropBlur = elementHasBackdropBlur(element);
        element.subtreeBlocksRetainedLayer = elementBlocksRetainedLayer(element);
        // 自身 zIndex 起步，逐子树取上界（子树已先算好——递归在后序完成）。
        // stackingContext = 子树 z 上界到此为止（不外泄到父的兄弟排序）；根层
        // 恒为堆叠上下文（见 addElement），故页面内高 z 浮层只抬页面子树内部，
        // 不抬整棵页面根。
        element.subtreeMaxZIndex = element.zIndex;
        for (const auto& child : element.children) {
            element.orderedChildren.push_back(child.get());
            rebuildOrderedChildren(*child);
            if (!element.stackingContext) {
                element.subtreeMaxZIndex = std::max(element.subtreeMaxZIndex, child->subtreeMaxZIndex);
            }
            element.subtreeNeedsUpdate = element.subtreeNeedsUpdate || child->subtreeNeedsUpdate;
            element.subtreeHasDependentVisuals = element.subtreeHasDependentVisuals || child->subtreeHasDependentVisuals;
            element.subtreeHasBackdropBlur = element.subtreeHasBackdropBlur || child->subtreeHasBackdropBlur;
            element.subtreeBlocksRetainedLayer = element.subtreeBlocksRetainedLayer || child->subtreeBlocksRetainedLayer;
        }
        // 兄弟排序用子树上界（弹层逃逸）；稳定排序保持 DOM 顺序平局语义
        std::stable_sort(element.orderedChildren.begin(), element.orderedChildren.end(), [](const Element* a, const Element* b) {
            return a->subtreeMaxZIndex < b->subtreeMaxZIndex;
        });
    }

    static bool elementNeedsUpdate(const Element& element) {
        return element.interactive ||
               element.focusable ||
               element.disabled ||
               element.hasImeRect ||
               element.onClick ||
               element.onPress ||
               element.onRelease ||
               element.onMove ||
               element.onContextMenu ||
               element.onHoverChanged ||
               element.onFocusChanged ||
               element.onTextInput ||
               element.onScroll ||
               element.onScrollOffsetChanged ||
               element.onDrag ||
               element.onTimer ||
               element.onFrame ||
               element.timerSeconds > 0.0f ||
               element.transition.enabled ||
               !element.visualStateSourceId.empty() ||
               !element.hoverOpacitySourceId.empty() ||
               !element.pointerRuntimeSourceId.empty() ||
               !element.scrollStateId.empty() ||
               !element.scrollContentSourceId.empty() ||
               !element.scrollDragSourceId.empty() ||
               !element.scrollThumbSourceId.empty() ||
               !element.sliderStateId.empty() ||
               !element.sliderInputSourceId.empty() ||
               !element.sliderFillSourceId.empty() ||
               !element.sliderKnobSourceId.empty() ||
               !element.dirtyKey.empty() ||
               element.kind == ElementKind::Shadertoy ||
               (element.kind == ElementKind::Image &&
                (!element.imageSource.empty() || element.imageStream != nullptr || element.gpuImage != nullptr)) ||
               element.kind == ElementKind::Svg;
    }

    static bool elementHasDependentVisuals(const Element& element) {
        return !element.visualStateSourceId.empty() || !element.hoverOpacitySourceId.empty();
    }

    static bool elementHasBackdropBlur(const Element& element) {
        return element.kind == ElementKind::Rect &&
               (element.blur > 0.0f ||
                (element.transition.enabled && hasAnimProperty(element.transition.properties, AnimProperty::Blur)));
    }

    static bool elementBlocksRetainedLayer(const Element& element) {
        return element.clip ||
               (element.kind == ElementKind::Text && element.overflow == TextOverflow::Ellipsis) ||
               element.interactive ||
               element.focusable ||
               element.hasImeRect ||
               element.onClick ||
               element.onPress ||
               element.onRelease ||
               element.onMove ||
               element.onContextMenu ||
               element.onHoverChanged ||
               element.onFocusChanged ||
               element.onTextInput ||
               element.onScroll ||
               element.onScrollOffsetChanged ||
               element.onDrag ||
               element.onTimer ||
               element.onFrame ||
               element.timerSeconds > 0.0f ||
               !element.visualStateSourceId.empty() ||
               !element.hoverOpacitySourceId.empty() ||
               !element.pointerRuntimeSourceId.empty() ||
               !element.scrollStateId.empty() ||
               !element.scrollContentSourceId.empty() ||
               !element.scrollDragSourceId.empty() ||
               !element.scrollThumbSourceId.empty() ||
               !element.sliderStateId.empty() ||
               !element.sliderInputSourceId.empty() ||
               !element.sliderFillSourceId.empty() ||
               !element.sliderKnobSourceId.empty() ||
               !element.dirtyKey.empty() ||
               element.kind == ElementKind::Shadertoy ||
               (element.kind == ElementKind::Image && element.imageStream != nullptr);
    }

    std::string pageId_;
    Screen windowScreen_;
    std::vector<std::string> scopeStack_;
    std::vector<std::unique_ptr<Element>> roots_;
    std::vector<const Element*> orderedRoots_;
    bool hasDependentVisuals_ = false;
    bool hasBackdropBlur_ = false;
    std::vector<Element*> stack_;
    std::unordered_map<std::string, Element*> index_;
    std::string focusedId_;
    std::string pendingFocusId_;  // requestFocus() 挂起请求（Runtime 帧末取件）
    // setScrollOffset() 挂起请求（Runtime 帧末取件；per-id 去重只留最后值）
    std::vector<std::pair<std::string, float>> pendingScrollOffsets_;
    bool focusVisible_ = false;
    StateStore stateStore_;
    std::vector<std::string> releasedStateScopes_;
    std::string focusRequest_;
    std::string generatedFocusRingOwner_;
    std::size_t generatedId_ = 0;
};

template <typename Derived>
template <typename Fn>
Derived& BuilderBase<Derived>::content(Fn&& compose) {
    ui_->push(element_);
    std::forward<Fn>(compose)();
    ui_->pop();
    return self();
}

template <typename Derived>
Derived& BuilderBase<Derived>::focusGroup(const std::string& id) {
    element_->focusGroup = ui_->resolveId(id);
    return self();
}

template <typename Derived>
Derived& BuilderBase<Derived>::visualStateFrom(const std::string& id, float pressedScaleValue) {
    element_->visualStateSourceId = ui_->resolveId(id);
    element_->pressedScale = std::clamp(pressedScaleValue, 0.80f, 1.0f);
    return self();
}

template <typename Derived>
Derived& BuilderBase<Derived>::hoverOpacityFrom(const std::string& id, float hiddenOpacity, float visibleOpacity) {
    element_->hoverOpacitySourceId = ui_->resolveId(id);
    element_->hoverHiddenOpacity = std::clamp(hiddenOpacity, 0.0f, 1.0f);
    element_->hoverVisibleOpacity = std::clamp(visibleOpacity, 0.0f, 1.0f);
    return self();
}

template <typename Derived>
Derived& BuilderBase<Derived>::hoverDelay(float seconds) {
    element_->hoverDelaySeconds = std::max(0.0f, seconds);
    return self();
}

template <typename Derived>
Derived& BuilderBase<Derived>::runtimePointerTransformFrom(const std::string& id,
                                                           float maxRotateXRadians,
                                                           float maxRotateYRadians,
                                                           float hoverScale,
                                                           float maxTranslateX,
                                                           float maxTranslateY) {
    element_->pointerRuntimeSourceId = ui_->resolveId(id);
    element_->pointerRuntimeMaxRotateX = std::clamp(maxRotateXRadians, -0.80f, 0.80f);
    element_->pointerRuntimeMaxRotateY = std::clamp(maxRotateYRadians, -0.80f, 0.80f);
    element_->pointerRuntimeAmount = std::max({
        std::abs(element_->pointerRuntimeMaxRotateX),
        std::abs(element_->pointerRuntimeMaxRotateY),
        std::abs(maxTranslateX),
        std::abs(maxTranslateY)
    });
    element_->pointerRuntimeHoverScale = std::clamp(hoverScale, 0.50f, 2.0f);
    element_->pointerRuntimeTranslate = {maxTranslateX, maxTranslateY};
    return self();
}

template <typename Derived>
Derived& BuilderBase<Derived>::runtimePointerTiltFrom(const std::string& id, float maxTiltRadians, float hoverScale) {
    const float tilt = std::clamp(maxTiltRadians, 0.0f, 0.80f);
    runtimePointerTransformFrom(id, tilt, tilt, hoverScale);
    return self();
}

template <typename Derived>
Derived& BuilderBase<Derived>::scrollState(const std::string& id, float offset, float maxOffset, float step) {
    element_->scrollStateId = ui_->resolveId(id);
    element_->scrollOffset = std::max(0.0f, offset);
    element_->scrollMaxOffset = std::max(0.0f, maxOffset);
    element_->scrollStep = std::max(1.0f, step);
    element_->interactive = true;
    return self();
}

template <typename Derived>
Derived& BuilderBase<Derived>::scrollContentFrom(const std::string& id) {
    element_->scrollContentSourceId = ui_->resolveId(id);
    return self();
}

template <typename Derived>
Derived& BuilderBase<Derived>::scrollDragFrom(const std::string& id, float travel) {
    element_->scrollDragSourceId = ui_->resolveId(id);
    element_->scrollDragTravel = std::max(0.0f, travel);
    element_->interactive = true;
    return self();
}

template <typename Derived>
Derived& BuilderBase<Derived>::scrollThumbFrom(const std::string& id, float travel) {
    element_->scrollThumbSourceId = ui_->resolveId(id);
    element_->scrollThumbTravel = std::max(0.0f, travel);
    return self();
}

template <typename Derived>
Derived& BuilderBase<Derived>::scrollHorizontal(bool value) {
    element_->scrollHorizontal = value;
    return self();
}

template <typename Derived>
Derived& BuilderBase<Derived>::sliderState(const std::string& id,
                                           float value,
                                           float width,
                                           float knobSize,
                                           std::function<void(float)> callback, float step) {
    element_->sliderStateId = ui_->resolveId(id);
    element_->sliderValue = std::clamp(value, 0.0f, 1.0f);
    element_->sliderStep = std::isfinite(step) && step > 0 ? step : 0;
    element_->sliderWidth = std::max(0.0f, width);
    element_->sliderKnobSize = std::max(0.0f, knobSize);
    element_->onSliderValueChanged = std::move(callback);
    return self();
}

template <typename Derived>
Derived& BuilderBase<Derived>::sliderInputFrom(const std::string& id) {
    element_->sliderInputSourceId = ui_->resolveId(id);
    element_->interactive = true;
    return self();
}

template <typename Derived>
Derived& BuilderBase<Derived>::sliderFillFrom(const std::string& id) {
    element_->sliderFillSourceId = ui_->resolveId(id);
    return self();
}

template <typename Derived>
Derived& BuilderBase<Derived>::sliderKnobFrom(const std::string& id) {
    element_->sliderKnobSourceId = ui_->resolveId(id);
    return self();
}

} // namespace core::dsl
