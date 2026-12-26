#pragma once

#include <cstdio> // ImeTrace 临时诊断（bug245；删诊断时连同 updateImeCursorRect 内打印块移除）
#include "core/platform/ime_bridge.h" // eui_ime_trace_log（win 落 ime-trace.log，其余 no-op）

namespace core::dsl {

inline void Runtime::dismissOutsidePress(const std::string& targetId) {
    std::vector<std::function<void()>> callbacks;
    const auto visit = [&](const auto& self, const Element& element) -> bool {
        if (element.disabled || element.accessibleHidden || element.opacity <= 0) return false;
        bool contains = element.id == targetId;
        for (const auto& child : element.children) contains = self(self, *child) || contains;
        if (!contains && element.onOutsidePress) callbacks.push_back(element.onOutsidePress);
        return contains;
    };
    for (const auto& root : ui_.roots()) visit(visit, *root);
    for (const auto& callback : callbacks) callback();
    if (!callbacks.empty()) composeRequested_ = paintRequested_ = true;
}

inline std::string Runtime::capturedInteractionId() const {
    for (const auto& item : instances_.interactions) {
        if (item.second.state.active && ui_.find(item.first) && !isElementInDisabledTree(item.first)) {
            return item.first;
        }
    }
    return {};
}

inline bool Runtime::isElementInDisabledTree(const std::string& id) const {
    if (id.empty()) {
        return false;
    }

    bool disabledTree = false;
    const std::string resolvedId = ui_.resolveId(id);
    const std::vector<const Element*>& roots = ui_.orderedRoots();
    for (const Element* root : roots) {
        if (findElementDisabledState(*root, resolvedId, false, disabledTree)) {
            return disabledTree;
        }
    }
    return false;
}

inline bool Runtime::findElementDisabledState(
    const Element& element,
    const std::string& id,
    bool ancestorDisabled,
    bool& disabledTree) const {
    const bool currentDisabledTree = ancestorDisabled || element.disabled || element.accessibleHidden || element.opacity <= 0;
    if (element.id == id) {
        disabledTree = currentDisabledTree;
        return true;
    }

    for (const auto& child : element.children) {
        if (findElementDisabledState(*child, id, currentDisabledTree, disabledTree)) {
            return true;
        }
    }
    return false;
}

inline std::string Runtime::hitTestInteractive(const PointerEvent& event, float dpiScale) const {
    return hitTest(event, dpiScale, [](const Element& element) {
        return element.interactive && !element.disabled;
    });
}

inline std::string Runtime::hitTestInteractiveAt(double x, double y, float dpiScale) const {
    // 测试/驱动设施专用只读查询：逻辑坐标按 dpiScale 换算成物理像素后直接调
    // hitTestInteractive 纯查询。不走 resolveHoverTarget——它写 hover 缓存，有副作用。
    PointerEvent event;
    event.x = x * dpiScale;
    event.y = y * dpiScale;
    event.action = PointerAction::Move;
    return hitTestInteractive(event, dpiScale);
}

inline std::string Runtime::hitTestFocusable(const PointerEvent& event, float dpiScale) const {
    std::string targetId;
    const RenderTransform identity;
    const std::vector<const Element*>& roots = ui_.orderedRoots();
    for (auto it = roots.rbegin(); it != roots.rend(); ++it) {
        if (hitTestFocusableElement(**it, event, dpiScale, identity, false, {}, false, targetId)) {
            break;
        }
    }
    return targetId;
}

inline std::string Runtime::hitTestScrollable(const PointerEvent& event, float dpiScale) const {
    return hitTest(event, dpiScale, [](const Element& element) {
        return (!element.scrollStateId.empty() || static_cast<bool>(element.onScroll)) && !element.disabled;
    });
}

inline std::string Runtime::resolveHoverTarget(const PointerEvent& event, float dpiScale, bool inputEnabled) {
    const std::string capturedId = capturedInteractionId();
    if (!capturedId.empty()) {
        hoverTargetCacheValid_ = false;
        return capturedId;
    }

    if (inputEnabled && canReuseHoverTarget(event, dpiScale)) {
        return hoverTargetCacheId_;
    }

    const std::string targetId = inputEnabled ? hitTestInteractive(event, dpiScale) : std::string{};
    hoverTargetCacheValid_ = inputEnabled;
    hoverTargetCacheEvent_ = event;
    hoverTargetCacheDpiScale_ = dpiScale;
    hoverTargetCacheId_ = targetId;
    return targetId;
}

inline bool Runtime::canReuseHoverTarget(const PointerEvent& event, float dpiScale) const {
    if (!hoverTargetCacheValid_ ||
        fullTreeUpdateRequested_ ||
        pruneInstancesRequested_ ||
        previousFrameAnimating_ ||
        !closeEnough(hoverTargetCacheDpiScale_, dpiScale) ||
        hoverTargetCacheEvent_.x != event.x ||
        hoverTargetCacheEvent_.y != event.y ||
        event.deltaX != 0.0 ||
        event.deltaY != 0.0 ||
        hoverTargetCacheEvent_.buttons != event.buttons ||
        event.action != PointerAction::Move) {
        return false;
    }

    return hoverTargetCacheId_.empty() || ui_.find(hoverTargetCacheId_) != nullptr;
}

template <typename Predicate>
inline std::string Runtime::hitTest(const PointerEvent& event, float dpiScale, Predicate&& predicate) const {
    std::string targetId;
    const RenderTransform identity;
    const std::vector<const Element*>& roots = ui_.orderedRoots();
    for (auto it = roots.rbegin(); it != roots.rend(); ++it) {
        if (hitTestElement(**it, event, dpiScale, identity, predicate, false, {}, false, targetId)) {
            break;
        }
    }
    return targetId;
}

template <typename Predicate>
inline bool Runtime::hitTestElement(
    const Element& element,
    const PointerEvent& event,
    float dpiScale,
    const RenderTransform& inheritedTransform,
    Predicate& predicate,
    bool hasClip,
    const Rect& clipRect,
    bool ancestorDisabled,
    std::string& targetId) const {
    const bool disabledTree = ancestorDisabled || element.disabled;
    const RenderTransform renderTransform = instances_.renderTransform(element, dpiScale, inheritedTransform);
    Rect effectiveClip = clipRect;
    bool effectiveHasClip = hasClip;
    const Rect bounds = toPixelRect(element.frame, dpiScale);
    if (element.clip) {
        const Rect clipBounds = applyRenderTransform(bounds, renderTransform);
        if (effectiveHasClip) {
            if (!intersectRect(effectiveClip, clipBounds, effectiveClip)) {
                return false;
            }
        } else {
            effectiveClip = clipBounds;
            effectiveHasClip = true;
        }
    }

    if (effectiveHasClip && !effectiveClip.contains(event.x, event.y)) {
        return false;
    }

    const std::vector<const Element*>& children = element.orderedChildren;
    for (auto it = children.rbegin(); it != children.rend(); ++it) {
        if (hitTestElement(**it, event, dpiScale, renderTransform, predicate, effectiveHasClip, effectiveClip, disabledTree, targetId)) {
            return true;
        }
    }

    if (!disabledTree && predicate(element) && hitContains(element, event, dpiScale, bounds, renderTransform)) {
        targetId = element.id;
        return true;
    }
    return false;
}

inline bool Runtime::hitTestFocusableElement(
    const Element& element,
    const PointerEvent& event,
    float dpiScale,
    const RenderTransform& inheritedTransform,
    bool hasClip,
    const Rect& clipRect,
    bool ancestorDisabled,
    std::string& targetId) const {
    const bool disabledTree = ancestorDisabled || element.disabled;
    const RenderTransform renderTransform = instances_.renderTransform(element, dpiScale, inheritedTransform);
    Rect effectiveClip = clipRect;
    bool effectiveHasClip = hasClip;
    const Rect bounds = toPixelRect(element.frame, dpiScale);
    if (element.clip) {
        const Rect clipBounds = applyRenderTransform(bounds, renderTransform);
        if (effectiveHasClip) {
            if (!intersectRect(effectiveClip, clipBounds, effectiveClip)) {
                return false;
            }
        } else {
            effectiveClip = clipBounds;
            effectiveHasClip = true;
        }
    }

    if (effectiveHasClip && !effectiveClip.contains(event.x, event.y)) {
        return false;
    }

    const std::vector<const Element*>& children = element.orderedChildren;
    for (auto it = children.rbegin(); it != children.rend(); ++it) {
        if (hitTestFocusableElement(**it, event, dpiScale, renderTransform, effectiveHasClip, effectiveClip, disabledTree, targetId)) {
            return true;
        }
    }

    if (disabledTree) {
        return false;
    }
    if (!hitContains(element, event, dpiScale, bounds, renderTransform)) {
        return false;
    }
    if (element.preserveFocusOnPress) {
        targetId = focusedId_;
        return true;
    }
    if (element.focusable && !element.disabled) {
        targetId = element.id;
        return true;
    }
    if (element.interactive && !element.disabled) {
        targetId.clear();
        return true;
    }
    return false;
}

inline void Runtime::setFocusVisible(bool visible) {
    if (focusVisible_ == visible) return;
    focusVisible_ = visible;
    ui_.setFocusVisible(visible);
    // 输入方式切换时，即使焦点 ID 不变，也必须重建或移除焦点框。
    composeRequested_ = true;
    paintRequested_ = true;
}

inline void Runtime::setFocusedId(const std::string& id) {
    if (focusedId_ == id) {
        return;
    }

    const std::string oldId = focusedId_;
    focusedId_ = id;
    imeCursorRectValid_ = false;
    ui_.setFocusedId(focusedId_);

    if (const Element* oldElement = ui_.find(oldId)) {
        if (oldElement->onFocusChanged) {
            oldElement->onFocusChanged(false);
        }
    }
    if (const Element* newElement = ui_.find(focusedId_)) {
        if (newElement->onFocusChanged) {
            newElement->onFocusChanged(true);
        }
    }
    composeRequested_ = true;
    paintRequested_ = true;
}

inline void Runtime::updateScroll(const ScrollEvent& event, const std::string& targetId, float dpiScale) {
    const Element* element = targetId.empty() ? nullptr : ui_.find(targetId);
    const std::string activeScrollStateId = element != nullptr && !element->disabled
        ? element->scrollStateId
        : std::string{};
    for (auto& entry : instances_.scrollStates) {
        if (entry.first != activeScrollStateId) {
            entry.second.velocity = 0.0f;
        }
    }

    if (element != nullptr) {
        if (!element->scrollStateId.empty() && !element->disabled) {
            if (event.pixelY != 0.0) {
                auto state = instances_.scrollStates.find(element->scrollStateId);
                if (state != instances_.scrollStates.end()) {
                    state->second.velocity = 0.0f;
                    setScrollOffset(element->scrollStateId,
                                    state->second.offset - static_cast<float>(event.pixelY /
                                                                              (dpiScale > 0.0f ? dpiScale : 1.0f)));
                }
            }
            if (event.y != 0.0) {
                applyRuntimeScroll(*element, -static_cast<float>(event.y) * scrollStepFor(*element));
            }
            return;
        }
        if (element->onScroll && !element->disabled) {
            element->onScroll(event);
            composeRequested_ = true;
            paintRequested_ = true;
        }
    }
}

inline void Runtime::updateGesture(const GestureEvent& event, float dpiScale) {
    PointerEvent position;
    position.x = event.x;
    position.y = event.y;
    if (event.phase == GesturePhase::Begin) {
        gestureTargetId_ = hitTest(position, dpiScale, [](const Element& element) {
            // 透明交互遮罩同样阻挡手势，避免缩放、旋转穿透弹层。
            return (element.interactive || static_cast<bool>(element.onGesture)) && !element.disabled;
        });
    }

    const Element* element = gestureTargetId_.empty() ? nullptr : ui_.find(gestureTargetId_);
    if (element != nullptr && element->onGesture &&
        !isElementInDisabledTree(gestureTargetId_)) {
        element->onGesture(event);
        composeRequested_ = true;
        paintRequested_ = true;
    }

    if (event.phase == GesturePhase::End || event.phase == GesturePhase::Cancel) {
        gestureTargetId_.clear();
    }
}

inline void Runtime::updateTextInput(const TextInputEvent& event) {
    if (focusedId_.empty()) {
        return;
    }

    if (isElementInDisabledTree(focusedId_)) {
        setFocusedId({});
        return;
    }

    if (const Element* element = ui_.find(focusedId_)) {
        if (element->onTextInput && !element->disabled) {
            element->onTextInput(event);
            composeRequested_ = true;
            paintRequested_ = true;
        }
    }
}

inline std::vector<std::string> Runtime::focusOrder() const {
    std::vector<std::string> order;
    const std::string scope = focusScopes_.empty() ? std::string{} : focusScopes_.back().first;
    const auto visit = [&](const auto& self, const Element& element, bool inScope) -> void {
        if (element.disabled || element.opacity <= 0.0f || element.accessibleHidden) return;
        inScope = inScope || element.id == scope;
        if (inScope && element.focusable && element.tabStop && element.frame.width > 0 && element.frame.height > 0)
            order.push_back(element.id);
        for (const auto& child : element.children) self(self, *child, inScope);
    };
    for (const auto& root : ui_.roots()) visit(visit, *root, scope.empty());
    return order;
}

inline void Runtime::moveFocus(bool backwards) {
    const auto order = focusOrder();
    if (order.empty()) { setFocusedId({}); return; }
    const auto it = std::find(order.begin(), order.end(), focusedId_);
    const auto count = static_cast<std::ptrdiff_t>(order.size());
    const auto index = it == order.end() ? (backwards ? count - 1 : 0)
        : (std::distance(order.begin(), it) + (backwards ? count - 1 : 1)) % count;
    setFocusedId(order[static_cast<std::size_t>(index)]);
}

inline void Runtime::synchronizeFocusScope() {
    std::vector<std::string> active;
    const auto visit = [&](const auto& self, const Element& element) -> void {
        if (element.disabled || element.opacity <= 0 || element.accessibleHidden) return;
        if (element.focusScope) active.push_back(element.id);
        for (const Element* child : element.orderedChildren) self(self, *child);
    };
    for (const Element* root : ui_.orderedRoots()) visit(visit, *root);
    const std::string top = active.empty() ? std::string{} : active.back();
    while (!focusScopes_.empty() && focusScopes_.back().first != top &&
           std::find(active.begin(), active.end(), focusScopes_.back().first) == active.end()) {
        const auto* closingScope = ui_.find(focusScopes_.back().first);
        const auto containsFocus = [&](const auto& self, const Element& element) -> bool {
            if (element.id == focusedId_) return true;
            for (const auto& child : element.children) if (self(self, *child)) return true;
            return false;
        };
        // 外部按下可能已经转移了焦点；仅在旧焦点仍属于关闭范围或已失效时恢复。
        const auto* focused = ui_.find(focusedId_);
        const bool restoreFocus = !focused || !focused->focusable || isElementInDisabledTree(focusedId_) ||
                                  (closingScope && containsFocus(containsFocus, *closingScope));
        const auto restore = focusScopes_.back().second;
        focusScopes_.pop_back();
        if (restoreFocus) {
            setFocusedId(ui_.find(restore) && !isElementInDisabledTree(restore) ? restore : std::string{});
        }
    }
    if (!top.empty() && (focusScopes_.empty() || focusScopes_.back().first != top)) {
        focusScopes_.push_back({top, focusedId_});
        setFocusedId({});
        moveFocus(false);
    }
    const auto order = focusOrder();
    if (!focusScopes_.empty() && std::find(order.begin(), order.end(), focusedId_) == order.end()) {
        setFocusedId({});
        moveFocus(false);
    }
}

inline void Runtime::updateKeyInput(const std::vector<KeyEvent>& events) {

    for (const KeyEvent& key : events) {
        if (key.isDown() && !key.modifiers.control && !key.modifiers.alt && !key.modifiers.super) {
            switch (key.key) {
            case InputKey::Tab:
            case InputKey::Left: case InputKey::Right: case InputKey::Up: case InputKey::Down:
            case InputKey::Home: case InputKey::End: case InputKey::PageUp: case InputKey::PageDown:
            case InputKey::Enter: case InputKey::Space:
                setFocusVisible(true);
                break;
            default:
                break;
            }
        }
        const Element* focused = focusedId_.empty() ? nullptr : ui_.find(focusedId_);
        if (focused && isElementInDisabledTree(focusedId_)) { setFocusedId({}); focused = nullptr; }
        bool handled = false;
        // Tab 焦点循环的例外（DevDesk bug#601）：焦点元素 tabStop=false（自管 Tab 的
        // 入口，如终端网格/代码编辑器）时，Tab 是该元素的输入而非遍历键——不在此
        // moveFocus 吞掉，落下方常规 onKeyEvent 派发；元素未处理也不回退遍历
        //（退出循环 = 把 Tab 的语义交给它，终端里裸 Tab 必须恒为 \t）。
        const bool tabTraversable = !(focused != nullptr && !focused->tabStop);
        if (tabTraversable && key.isDown() && key.key == InputKey::Tab &&
            !key.modifiers.control && !key.modifiers.alt && !key.modifiers.super) {
            moveFocus(key.modifiers.shift);
            continue;
        }
        if (key.action == KeyAction::Press && key.key == InputKey::Escape && !focusScopes_.empty()) {
            const Element* scope = ui_.find(focusScopes_.back().first);
            if (scope && scope->onDismiss) {
                auto dismiss = scope->onDismiss;
                dismiss();
                composeRequested_ = paintRequested_ = true;
                continue;
            }
        }
        if (focused != nullptr && focused->onKeyEvent) {
            handled = focused->onKeyEvent(key);
            if (handled) {
                composeRequested_ = true;
                paintRequested_ = true;
            }
        }
        if (!handled && focused && focused->onClick && key.action == KeyAction::Press &&
            (key.key == InputKey::Enter || key.key == InputKey::Space) &&
            !key.modifiers.control && !key.modifiers.alt && !key.modifiers.super) {
            auto activate = focused->onClick;
            activate();
            handled = true;
            composeRequested_ = paintRequested_ = true;
        }
        if (!handled && focused && !focused->focusGroup.empty() && key.isDown() &&
            (key.key == InputKey::Left || key.key == InputKey::Right || key.key == InputKey::Up || key.key == InputKey::Down)) {
            std::vector<std::string> group;
            for (const auto& id : focusOrder()) {
                if (ui_.find(id)->focusGroup == focused->focusGroup) group.push_back(id);
            }
            const auto it = std::find(group.begin(), group.end(), focusedId_);
            if (it != group.end()) {
                const bool backwards = key.key == InputKey::Left || key.key == InputKey::Up;
                const auto index = (std::distance(group.begin(), it) + (backwards ? group.size() - 1 : 1)) % group.size();
                setFocusedId(group[index]);
                const auto activate = ui_.find(focusedId_)->onClick;
                if (activate && ui_.find(focusedId_)->activateOnFocus) activate();
                handled = true;
            }
        }
        if (!handled && keyEventHandler_) {
            keyEventHandler_(key);
            composeRequested_ = true;
            paintRequested_ = true;
        }
    }
}

inline void Runtime::updateImeCursorRect(core::window::Handle window, float dpiScale) {
    if (window == nullptr) {
        imeCursorRectValid_ = false;
        return;
    }
    if (focusedId_.empty()) {
        imeCursorRectValid_ = false;
        return;
    }

    const Element* element = ui_.find(focusedId_);
    if (element == nullptr || isElementInDisabledTree(focusedId_) || !element->hasImeRect) {
        imeCursorRectValid_ = false;
        return;
    }

    // bug363/379：聚焦可经 requestFocus（compose 帧末取件）到达，之后用户直接
    // 打字——没有指针事件帧，updateElementTree 不跑，focusedElementRenderTransformValid_
    // 保持假。旧实现在此直接放弃 → setImeCursorRect 永不发出 → Win32 IME 落
    // 输入上下文默认位（编辑器=窗体左上）。改为按需沿树累计解析聚焦元素的
    // RenderTransform（与 updateElementTree 同一 instances_.renderTransform 口径），
    // 锚定链不再依赖指针帧。
    if (!focusedElementRenderTransformValid_ &&
        !resolveFocusedElementRenderTransform(dpiScale)) {
        imeCursorRectValid_ = false;
        return;
    }

    const Rect elementBounds = toPixelRect(element->frame, dpiScale);
    const TransformMatrix transform = hitMatrixForElement(
        *element,
        dpiScale,
        elementBounds,
        focusedElementRenderTransform_);
    Rect pixelRect = imeCursorPixelRect(*element, dpiScale, transform);
    // bug570（DevDesk）：光标滚出视口的聚焦元素（长文档滚动）会给出负/越界
    // 客户区坐标，OS IMM 无系统级钳制 → 候选窗画到应用窗体外。进缓存/下发
    // 前统一钳进本窗口可视区（logicalWidth_/Height_ 每帧 compose 维护，与
    // pixelRect 同为 物理 = 逻辑×dpiScale）。
    pixelRect = clampImeRectToViewport(pixelRect,
                                       logicalWidth_ * dpiScale,
                                       logicalHeight_ * dpiScale);
    if (imeCursorRectValid_ &&
        imeCursorWindow_ == window &&
        closeEnough(imeCursorRect_, pixelRect)) {
        return;
    }
    imeCursorWindow_ = window;
    imeCursorRect_ = pixelRect;
    imeCursorRectValid_ = true;
    {
        // ImeTrace 段2（bug245 临时诊断，≤30 条；EUI 侧最终像素 rect，落 ime-trace.log）
        static int imeTraceN = 0;
        if (imeTraceN < 30) {
            ++imeTraceN;
            char traceLine[160];
            std::snprintf(traceLine, sizeof(traceLine),
                          "ImeTrace: eui pixelRect x=%.1f y=%.1f w=%.1f h=%.1f dpiScale=%.3f",
                          static_cast<double>(pixelRect.x), static_cast<double>(pixelRect.y),
                          static_cast<double>(pixelRect.width),
                          static_cast<double>(pixelRect.height), static_cast<double>(dpiScale));
            eui_ime_trace_log(traceLine);
        }
    }
    core::platform::setImeCursorRect(
        window,
        pixelRect.x,
        pixelRect.y,
        pixelRect.width,
        pixelRect.height);
}

// bug363/379：requestFocus 路径的聚焦没有指针事件帧，updateElementTree 的
// 聚焦元素 transform 采样（runtime_update.h 帧内同一处）不会跑——IME 锚定
// 需要它，此处按需补一次：从根沿 orderedChildren 累计 instances_.renderTransform，
// 命中 focusedId_ 即写入 focusedElementRenderTransform_（与 updateElementTree
// 行为一致，只是触发时机多一个）。只在 transform 失效且聚焦元素带 imeRect 时
// 走到这里，每帧成本一次树的线性走查。
inline bool Runtime::resolveFocusedElementRenderTransform(float dpiScale) {
    if (focusedId_.empty()) {
        return false;
    }
    const RenderTransform identity;
    const std::vector<const Element*>& roots = ui_.orderedRoots();
    for (const Element* root : roots) {
        if (resolveElementRenderTransform(*root, dpiScale, identity)) {
            return true;
        }
    }
    return false;
}

inline bool Runtime::resolveElementRenderTransform(
    const Element& element,
    float dpiScale,
    const RenderTransform& inheritedTransform) {
    const RenderTransform renderTransform =
        instances_.renderTransform(element, dpiScale, inheritedTransform);
    if (element.id == focusedId_) {
        focusedElementRenderTransform_ = renderTransform;
        focusedElementRenderTransformValid_ = true;
        return true;
    }
    for (const Element* child : element.orderedChildren) {
        if (resolveElementRenderTransform(*child, dpiScale, renderTransform)) {
            return true;
        }
    }
    return false;
}

inline void Runtime::updateInteraction(
    const Element& element,
    const PointerEvent& event,
    float deltaSeconds,
    float dpiScale,
    const std::string& hoverTargetId,
    const RenderTransform& inheritedTransform) {
    if (!element.interactive && instances_.interactions.find(element.id) == instances_.interactions.end()) {
        return;
    }

    runtime::InteractionInstance& instance = instances_.interaction(element.id);
    const Rect bounds = toPixelRect(element.frame, dpiScale);
    const RenderTransform renderTransform = instances_.renderTransform(element, dpiScale, inheritedTransform);
    const bool enabled = element.interactive && !element.disabled;
    const bool topmostHover = enabled && element.id == hoverTargetId;
    const bool wasHover = instance.state.hover;
    const Rect interactionBounds = applyTransformMatrix(
        bounds,
        hitMatrixForElement(element, dpiScale, bounds, renderTransform));
    instance.state.update(interactionBounds, event, topmostHover,
                          element.acceptedButtons, element.dragThreshold, enabled);

    if (enabled && instance.state.hover) {
        instance.hoverHeldSeconds += deltaSeconds;
    } else {
        instance.hoverHeldSeconds = 0.0f;
    }
    instance.hoverDelaySeconds = element.hoverDelaySeconds;
    const bool hoverVisible =
        enabled && instance.state.hover && instance.hoverHeldSeconds >= element.hoverDelaySeconds;
    if (instance.hoverVisible != hoverVisible) {
        instance.hoverVisible = hoverVisible;
        if (element.hoverDelaySeconds > 0.0f) paintRequested_ = true;
    }

    if (enabled && wasHover != instance.state.hover && element.onHoverChanged) {
        element.onHoverChanged(instance.state.hover);
        composeRequested_ = true;
        paintRequested_ = true;
    }

    if (enabled && instance.state.hover) {
        if (element.cursor == CursorShape::Hand) {
            wantsHandCursor_ = true;
        } else if (element.cursor == CursorShape::IBeam) {
            wantsIBeamCursor_ = true;
        }
    }

    if (enabled && topmostHover && element.onMove &&
        (event.deltaX != 0.0 || event.deltaY != 0.0 || wasHover != instance.state.hover)) {
        PointerEvent logicalEvent = event;
        logicalEvent.x /= dpiScale;
        logicalEvent.y /= dpiScale;
        logicalEvent.deltaX /= dpiScale;
        logicalEvent.deltaY /= dpiScale;
        const Rect logicalBounds{
            interactionBounds.x / dpiScale,
            interactionBounds.y / dpiScale,
            interactionBounds.width / dpiScale,
            interactionBounds.height / dpiScale
        };
        // U1 尺度契约第一版（纯增量）：本事件坐标是逻辑像素（上面已除过 dpiScale），
        // scale 仍带窗口内容缩放系数，故把 space 标成 Logical，消费方可双向换算。
        logicalEvent.space = PointerSpace::Logical;
        if (element.onMove(logicalEvent, logicalBounds)) {
            composeRequested_ = true;
            paintRequested_ = true;
        }
    }

    if (enabled && topmostHover && event.isPress(PointerButton::Right) && element.onContextMenu) {
        instance.contextActive = true;
        instance.contextDragged = false;
        instance.contextStartX = event.x;
        instance.contextStartY = event.y;
    }
    if (instance.contextActive && event.isDown(PointerButton::Right) &&
        (std::fabs(event.x - instance.contextStartX) > element.dragThreshold ||
         std::fabs(event.y - instance.contextStartY) > element.dragThreshold)) {
        instance.contextDragged = true;
    }
    const bool contextEnded = instance.contextActive && event.button == PointerButton::Right &&
        (event.action == PointerAction::Release || event.action == PointerAction::Cancel);
    if (enabled && topmostHover && contextEnded && event.action == PointerAction::Release &&
        !instance.contextDragged && element.onContextMenu) {
        PointerEvent logicalEvent = event;
        logicalEvent.x /= dpiScale;
        logicalEvent.y /= dpiScale;
        logicalEvent.deltaX /= dpiScale;
        logicalEvent.deltaY /= dpiScale;
        const Rect logicalBounds{
            interactionBounds.x / dpiScale,
            interactionBounds.y / dpiScale,
            interactionBounds.width / dpiScale,
            interactionBounds.height / dpiScale
        };
        // U1 尺度契约第一版：同 onMove，坐标已除过 dpiScale，标 Logical。
        logicalEvent.space = PointerSpace::Logical;
        element.onContextMenu(logicalEvent, logicalBounds);
        composeRequested_ = true;
        paintRequested_ = true;
    }
    if (contextEnded) {
        instance.contextActive = false;
        instance.contextDragged = false;
    }

    if (enabled && instance.state.pressStarted && !element.scrollDragSourceId.empty()) {
        beginRuntimeScrollDrag(element);
        paintRequested_ = true;
    }

    if (enabled && instance.state.pressStarted && !element.sliderInputSourceId.empty()) {
        updateRuntimeSlider(element, event.x, dpiScale, true);
        paintRequested_ = true;
        return;
    }

    if (enabled && instance.state.pressStarted && element.onPress) {
        element.onPress(event, interactionBounds);
        composeRequested_ = true;
        paintRequested_ = true;
    }

    if (enabled && instance.state.clicked && element.onClick &&
        !(event.touch && touchScrollMoved_)) {
        element.onClick();
        composeRequested_ = true;
        paintRequested_ = true;
    }

    if (enabled && instance.state.released && element.onRelease) {
        element.onRelease(event, interactionBounds);
        composeRequested_ = true;
        paintRequested_ = true;
    }

    if (enabled && instance.state.released && !element.sliderInputSourceId.empty()) {
        if (auto state = instances_.sliderStates.find(element.sliderInputSourceId); state != instances_.sliderStates.end()) {
            state->second.dragging = false;
        }
        composeRequested_ = true;
        paintRequested_ = true;
        return;
    }

    if (enabled && instance.state.pressed && !element.scrollDragSourceId.empty() &&
        (event.deltaX != 0.0 || event.deltaY != 0.0 || instance.state.drag)) {
        updateRuntimeScrollDrag(element, instance.state.dragDeltaX, instance.state.dragDeltaY,
                                dpiScale);
        return;
    }

    if (enabled && instance.state.pressed && !element.sliderInputSourceId.empty() &&
        (event.deltaX != 0.0 || event.deltaY != 0.0 || instance.state.drag)) {
        updateRuntimeSlider(element, event.x, dpiScale, true);
        return;
    }

    if (enabled && instance.state.pressed && element.onDrag &&
        (event.deltaX != 0.0 || event.deltaY != 0.0 || instance.state.drag)) {
        element.onDrag({
            event.x,
            event.y,
            event.deltaX,
            event.deltaY,
            instance.state.dragDeltaX,
            instance.state.dragDeltaY,
            instance.state.activeButton,
            event.buttons,
            event.modifiers,
            // U1 尺度契约第一版（纯增量）：与源指针事件同空间（Physical）、
            // 同内容缩放系数；既有字段语义不变。
            event.scale,
            event.space
        });
        composeRequested_ = true;
        paintRequested_ = true;
    }
}

inline Transform Runtime::currentElementTransform(const Element& element) const {
    if (element.kind == ElementKind::Rect) {
        const auto instance = instances_.rects.find(element.id);
        if (instance != instances_.rects.end()) {
            return instance->second.transform.value();
        }
    } else if (element.kind == ElementKind::Polygon) {
        const auto instance = instances_.polygons.find(element.id);
        if (instance != instances_.polygons.end()) {
            return instance->second.transform.value();
        }
    } else if (element.kind == ElementKind::Text) {
        const auto instance = instances_.texts.find(element.id);
        if (instance != instances_.texts.end()) {
            return instance->second.transform.value();
        }
    } else if (element.kind == ElementKind::Image || element.kind == ElementKind::Svg) {
        const auto instance = instances_.images.find(element.id);
        if (instance != instances_.images.end()) {
            return instance->second.transform.value();
        }
    } else if (element.kind == ElementKind::Shadertoy) {
        const auto instance = instances_.shaderToys.find(element.id);
        if (instance != instances_.shaderToys.end()) {
            return instance->second.transform.value();
        }
    } else if (element.kind == ElementKind::Row ||
               element.kind == ElementKind::Column ||
               element.kind == ElementKind::Stack) {
        const auto instance = instances_.layouts.find(element.id);
        if (instance != instances_.layouts.end()) {
            return instance->second.transform.value();
        }
    }
    return element.transform;
}

inline TransformMatrix Runtime::hitMatrixForElement(const Element& element, float dpiScale, const Rect& bounds, const RenderTransform& renderTransform) const {
    if (element.kind == ElementKind::Rect ||
        element.kind == ElementKind::Polygon ||
        element.kind == ElementKind::Text ||
        element.kind == ElementKind::Image || element.kind == ElementKind::Svg ||
        element.kind == ElementKind::Shadertoy) {
        return combinedPrimitiveMatrix(renderTransform, bounds, scaleTransform(currentElementTransform(element), dpiScale));
    }
    return renderTransform.matrix;
}

inline bool Runtime::hitContains(
    const Element& element,
    const PointerEvent& event,
    float dpiScale,
    const Rect& bounds,
    const RenderTransform& renderTransform) const {
    if (element.hitTestMode == HitTestMode::None) {
        return false;
    }
    if (element.hitTestMode == HitTestMode::Transformed || renderTransform.active) {
        TransformMatrix inverse;
        if (!inverseMatrix(hitMatrixForElement(element, dpiScale, bounds, renderTransform), inverse)) {
            return false;
        }
        PointerEvent localEvent = event;
        const Vec2 local = core::transformPoint(inverse, static_cast<float>(event.x), static_cast<float>(event.y));
        localEvent.x = local.x;
        localEvent.y = local.y;
        if (element.kind == ElementKind::Polygon) {
            return polygonContains(element, localEvent.x, localEvent.y, dpiScale, bounds);
        }
        return bounds.contains(localEvent.x, localEvent.y);
    }
    if (element.kind == ElementKind::Polygon) {
        return polygonContains(element, event.x, event.y, dpiScale, bounds);
    }
    return bounds.contains(event.x, event.y);
}

} // namespace core::dsl
