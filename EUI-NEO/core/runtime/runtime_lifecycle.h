#pragma once

namespace core::dsl {

inline bool Runtime::initialize() {
    return true;
}

inline bool Runtime::initialize(core::window::Handle window) {
    core::window::installInputCallbacks(window);
    return true;
}

template <typename ComposeFn>
inline void Runtime::compose(const std::string& pageId, float logicalWidth, float logicalHeight, ComposeFn&& composeFn) {
    // 旧签名转发（U1 向后兼容）：不传 contentScale 的调用方 Screen::scale = 1.0f。
    compose(pageId, logicalWidth, logicalHeight, 1.0f, std::forward<ComposeFn>(composeFn));
}

template <typename ComposeFn>
inline void Runtime::compose(const std::string& pageId, float logicalWidth, float logicalHeight, float contentScale, ComposeFn&& composeFn) {
    // 上游 2029926 焦点补组合契约的一半：标志只在「组合期内焦点又变」时置真、
    // 驱动一次补组合；必须每次组合开始清零。缺本行时焦点变过一次后标志永真 →
    // 每帧置组合请求（旁路 setScrollOffset 的位移步长节流）+ isAnimating 永真
    // （帧循环永不休眠）。合并 ddfa2da 搬机制时曾漏掉本行（DevDesk bug#587）。
    focusComposePending_ = false;
    // 审计 [38] 性能：previousStructure 仅作本帧比较基线，elementStructure_ 随后被
    // collectElementStructure() 无条件重新赋值——move 拿走旧值即可，省去整棵元素结构
    // （含每个元素 id 字符串）的深拷贝；语义不变。
    auto previousStructure = std::move(elementStructure_);
    // U1 尺度契约第一版：Screen::scale = 本帧内容缩放系数（物理 = 逻辑 * scale）。
    const Screen screen{logicalWidth, logicalHeight, contentScale};
    ui_.begin(pageId);
    // 注入窗口尺幅（本 Runtime 所属窗口的完整逻辑尺幅，不是页面区尺幅）：嵌套
    // 组件据此把浮层提升到窗口级、逃逸页面裁剪；页面区尺幅由宿主另行传给页面
    // compose。
    ui_.setWindowScreen(screen);
    ui_.setFocusedId(focusedId_);
    ui_.setFocusVisible(focusVisible_);
    composeFn(ui_, screen);
    ui_.end();
    ui_.layout(screen);
    const auto composedFocus = focusedId_;
    synchronizeFocusScope();
    if (!ui_.focusRequest_.empty()) {
        const auto request = std::move(ui_.focusRequest_);
        ui_.focusRequest_.clear();
        const auto order = focusOrder();
        if (std::find(order.begin(), order.end(), request) != order.end()) setFocusedId(request);
    }
    if (focusedId_ != composedFocus) {
        // 焦点依赖的内容在本次 compose 中仍看到旧焦点；保留下一轮组合请求，直到实际执行。
        focusComposePending_ = true;
        ui_.end();
        ui_.layout(screen);
    }
    elementStructure_ = collectElementStructure();
    syncScrollStateBindings();
    // setScrollOffset() 帧末消费（core/dsl.h Ui::setScrollOffset）：在
    // syncScrollStateBindings 之后（scroll state 实例已建好），与
    // consumePendingFocusId 同级的帧末消费点；解析与下发见
    // Runtime::consumePendingScrollOffsets（runtime_update.h）。
    consumePendingScrollOffsets();
    for (const std::string& scope : ui_.consumeReleasedStateScopes()) {
        const std::string childPrefix = scope + ".";
        if (focusedId_ == scope || focusedId_.rfind(childPrefix, 0) == 0) {
            focusedId_.clear();
            ui_.setFocusedId(focusedId_);
        }
    }
    // requestFocus() 帧末消费（core/dsl.h Ui::requestFocus）：元素树与索引
    // 已就位，按解析后的真实 id 移焦；本帧不存在该元素则丢弃请求。放在
    // disabled 校验之前，请求指向禁用子树时当帧即被下面的既有逻辑清掉。
    if (const std::string focusTarget = ui_.consumePendingFocusId(); !focusTarget.empty()) {
        if (const Element* target = ui_.find(focusTarget)) {
            setFocusedId(target->id);
        }
    }
    // 只在禁用子树清焦；元素消失不清焦（DevDesk 已验收契约：md 块合并瞬间
    // 焦点静默恢复不丢焦；上游 6daac64 的元素消失即清焦语义不吸收）。
    if (!focusedId_.empty() && isElementInDisabledTree(focusedId_)) {
        setFocusedId({});
    }

    if (elementStructure_ != previousStructure) {
        paintRequested_ = true;
        fullPaintRequested_ = true;
        pruneInstancesRequested_ = true;
    }

    if (logicalWidth_ != logicalWidth || logicalHeight_ != logicalHeight) {
        paintRequested_ = true;
        fullPaintRequested_ = true;
    }
    fullTreeUpdateRequested_ = true;
    logicalWidth_ = logicalWidth;
    logicalHeight_ = logicalHeight;
}

inline bool Runtime::update(core::window::Handle window, float deltaSeconds, float pointerScale, float dpiScale, bool inputEnabled) {
    ++updateFrameToken_;
    if (updateFrameToken_ == 0) {
        ++updateFrameToken_;
    }
    if (inputEnabled) {
        core::window::pollTouchInput(window, pointerScale);
    } else {
        cancelInput(window);
        touchScrollMoved_ = false;
        touchScrollDistance_ = 0.0;
    }
    std::vector<std::uint64_t> pointerSequences;
    std::vector<std::uint64_t> gestureSequences;
    std::vector<PointerEvent> pointerEvents = consumePointerEvents(window, pointerScale, &pointerSequences);
    std::vector<KeyEvent> keyEvents = consumeKeyEvents(window);
    TextInputEvent textInputEvent = consumeTextInput(window);
    ScrollEvent scrollEvent = consumeScrollInput(window);
    std::vector<GestureEvent> gestureEvents = consumeGestureInput(window, pointerScale, &gestureSequences);
    for (const PointerEvent& event : pointerEvents) {
        if (event.touch && event.isPress(PointerButton::Left)) {
            touchScrollMoved_ = false;
            touchScrollDistance_ = 0.0;
        }
    }
    if (scrollEvent.pixelX != 0.0 || scrollEvent.pixelY != 0.0) {
        touchScrollDistance_ += std::hypot(scrollEvent.pixelX, scrollEvent.pixelY);
        touchScrollMoved_ = touchScrollDistance_ >= 6.0 * (dpiScale > 0.0f ? dpiScale : 1.0f);
    }
    if (!inputEnabled) {
        for (PointerEvent& event : pointerEvents) {
            event.x = -1000000.0;
            event.y = -1000000.0;
            event.deltaX = 0.0;
            event.deltaY = 0.0;
            event.modifiers = {};
        }
        keyEvents.clear();
        textInputEvent = {};
        scrollEvent = {};
    }
    animating_ = false;
    composeRequested_ = focusComposePending_;
    wantsHandCursor_ = false;
    wantsIBeamCursor_ = false;
    // U1 尺度契约第一版（纯增量）：本帧全部指针事件由框架在此标注"坐标空间 +
    // 内容缩放系数"，随事件下推到各回调（onPress/onRelease/onMove/onContextMenu/
    // onDrag）。只填新字段，既有坐标语义不变——原始事件是物理像素；
    // onMove/onContextMenu 仍在派发点翻成逻辑像素并同步把 space 标成 Logical。
    for (PointerEvent& event : pointerEvents) {
        event.scale = dpiScale;
        event.space = PointerSpace::Physical;
    }
    if (pruneInstancesRequested_) {
        instances_.markInstancesUnseen();
    }
    instances_.markTimersUnseen();
    if (ImagePrimitive::consumeRemoteImageReady()) {
        fullPaintRequested_ = true;
        paintRequested_ = true;
    }

    syncScrollStateBindings();
    if (scrollEvent.active()) {
        updateScroll(scrollEvent, hitTestScrollable(pointerEvents.back(), dpiScale), dpiScale);
        hoverTargetCacheValid_ = false;
    }
    updateScrollMotion(deltaSeconds);

    // bug#659：帧泵（onFrame/onTimer）此前只在指针/手势事件帧经 updateElementTree 推进；
    // 纯键盘交互帧（打字/快捷键）不产生指针事件 → 依赖帧推进的计时逻辑（防抖/倒计时/
    // 自动保存/toast 计时）键盘输入后停摆到下一次指针事件。判据统一为「有输入事件的帧」，
    // 无输入且无动画时仍无帧可派（不进本分支）→ 不引入空转。
    bool hasTreeEvent = false;
    std::size_t pointerIndex = 0;
    std::size_t gestureIndex = 0;
    while (pointerIndex < pointerEvents.size() || gestureIndex < gestureEvents.size()) {
        if (gestureIndex < gestureEvents.size() &&
            (pointerIndex == pointerEvents.size() ||
             gestureSequences[gestureIndex] < pointerSequences[pointerIndex])) {
            const GestureEvent& event = gestureEvents[gestureIndex++];
            if (inputEnabled || event.phase == GesturePhase::Cancel) {
                updateGesture(event, dpiScale);
            }
            continue;
        }
        const PointerEvent& event = pointerEvents[pointerIndex];
        if (inputEnabled && event.action == PointerAction::Press) {
            setFocusVisible(false);
            dismissOutsidePress(hitTestInteractive(event, dpiScale));
        }
        if (event.isPress(PointerButton::Left)) {
            setFocusedId(hitTestFocusable(event, dpiScale));
        }
        const std::string hoverTargetId = resolveHoverTarget(event, dpiScale, inputEnabled);
        const float eventDeltaSeconds = pointerIndex + 1 == pointerEvents.size() ? deltaSeconds : 0.0f;
        updateElementTree(event, eventDeltaSeconds, dpiScale, hoverTargetId);
        lastPointerEvent_ = event;
        hasTreeEvent = true;
        ++pointerIndex;
    }
    if (!hasTreeEvent && (!keyEvents.empty() || textInputEvent.hasInput())) {
        // 合成帧沿用上一枚真实指针事件与 hover 缓存：灌默认 Move(0,0)+空 hover id 会让
        // 所有元素 topmostHover=false → 打字期间真实悬停被清零，直到鼠标再动才恢复。
        updateElementTree(lastPointerEvent_, deltaSeconds, dpiScale, hoverTargetCacheId_);
    }
    for (const PointerEvent& event : pointerEvents) {
        if (event.touch && (event.action == PointerAction::Release || event.action == PointerAction::Cancel)) {
            touchScrollMoved_ = false;
            touchScrollDistance_ = 0.0;
            break;
        }
    }
    updateDependentVisualDirtyRegions(dpiScale);

    if (!keyEvents.empty()) {
        updateKeyInput(keyEvents);
    }
    if (textInputEvent.hasInput()) {
        updateTextInput(textInputEvent);
    }
    instances_.releaseUnseenTimers();
    updateImeCursorRect(window, dpiScale);
    applyCursor(window);

    promoteBackdropBlurDirtyRegions(dpiScale);
    if (pruneInstancesRequested_) {
        instances_.releaseUnseenInstances();
        pruneInstancesRequested_ = false;
    }
    fullTreeUpdateRequested_ = false;
    previousFrameAnimating_ = animating_;

    const bool result = paintRequested_;
    paintRequested_ = false;
    return result;
}

inline bool Runtime::isAnimating() const {
    return animating_ || focusComposePending_;
}

inline bool Runtime::composeRequested() const {
    return composeRequested_;
}

inline bool Runtime::paintRequested() const {
    return paintRequested_;
}

inline void Runtime::requestFullPaint() {
    fullPaintRequested_ = true;
    paintRequested_ = true;
}

inline void Runtime::render(int windowWidth, int windowHeight, float dpiScale, const Color& clearColor) {
    core::render::RenderBackend* renderBackend = core::render::activeRenderBackend();
    if (renderBackend == nullptr) {
        return;
    }

    core::render::beginRenderFrameStats(windowWidth, windowHeight);
    ImagePrimitive::beginRenderFrame();
    core::render::RenderFrameStats& stats = core::render::currentRenderFrameStats();

    const bool hasRenderableContent = !ui_.roots().empty();
    const auto releasePrunedRetainedLayers = [&] {
        instances_.releaseUnseenRetainedLayers();
    };
    if (!hasRenderableContent) {
        ++stats.clearCalls;
        renderBackend->clear(clearColor);
        dirtyRects_.clear();
        fullPaintRequested_ = false;
        releasePrunedRetainedLayers();
        core::render::publishRenderFrameStats();
        return;
    }

    if (!renderBackend->ensureRenderCache(windowWidth, windowHeight)) {
        ++stats.clearCalls;
        renderBackend->clear(clearColor);
        ++stats.renderDirectPasses;
        RuntimeRenderer(ui_, instances_).renderDirect(
            *renderBackend, windowWidth, windowHeight, dpiScale);
        dirtyRects_.clear();
        fullPaintRequested_ = false;
        releasePrunedRetainedLayers();
        core::render::publishRenderFrameStats();
        return;
    }
    stats.usedRenderCache = true;
    if (renderBackend->renderCacheWasRecreated()) {
        fullPaintRequested_ = true;
        stats.renderCacheRecreated = true;
    }

    if (!fullPaintRequested_ && dirtyRects_.empty()) {
        renderBackend->blitRenderCache(windowWidth, windowHeight, core::render::RenderCacheBlitMode::Existing);
        releasePrunedRetainedLayers();
        core::render::publishRenderFrameStats();
        return;
    }

    stats.fullPaint = fullPaintRequested_;
    const std::vector<Rect> dirtyRects = fullPaintRequested_
        ? std::vector<Rect>{}
        : core::dsl::resolveDirtyRects(dirtyRects_, windowWidth, windowHeight, dpiScale);
    if (!fullPaintRequested_ && dirtyRects.empty()) {
        dirtyRects_.clear();
        renderBackend->blitRenderCache(windowWidth, windowHeight, core::render::RenderCacheBlitMode::Existing);
        releasePrunedRetainedLayers();
        core::render::publishRenderFrameStats();
        return;
    }
    stats.dirtyRectCount = static_cast<int>(dirtyRects.size());
    for (const Rect& dirty : dirtyRects) {
        const float width = std::max(0.0f, dirty.width);
        const float height = std::max(0.0f, dirty.height);
        stats.dirtyPixels += static_cast<std::uint64_t>(width * height);
    }

    renderBackend->beginRenderCacheFrame(windowWidth, windowHeight, dirtyRects);

    if (fullPaintRequested_) {
        renderBackend->setScissor(false, {}, windowHeight);
        ++stats.clearCalls;
        renderBackend->clear(clearColor);
        ++stats.renderDirectPasses;
        RuntimeRenderer(ui_, instances_).renderDirect(
            *renderBackend, windowWidth, windowHeight, dpiScale);
    } else {
        for (const Rect& dirty : dirtyRects) {
            renderBackend->setScissor(true, dirty, windowHeight);
            ++stats.clearCalls;
            renderBackend->clear(clearColor);
            ++stats.renderDirectPasses;
            RuntimeRenderer(ui_, instances_).renderDirect(
                *renderBackend, windowWidth, windowHeight, dpiScale, &dirty);
        }
        renderBackend->setScissor(false, {}, windowHeight);
    }

    renderBackend->endRenderCacheFrame();
    renderBackend->blitRenderCache(windowWidth,
                                   windowHeight,
                                   fullPaintRequested_ ? core::render::RenderCacheBlitMode::Full
                                                       : core::render::RenderCacheBlitMode::Dirty,
                                   dirtyRects);
    const bool retainedLayerWarmupNeeded =
        stats.retainedLayerMisses > 0 && stats.retainedLayerRebuilds == 0;
    dirtyRects_.clear();
    fullPaintRequested_ = retainedLayerWarmupNeeded;
    paintRequested_ = retainedLayerWarmupNeeded;
    releasePrunedRetainedLayers();
    core::render::publishRenderFrameStats();
}

inline void Runtime::render(int windowWidth, int windowHeight, float dpiScale) {
    core::render::RenderBackend* renderBackend = core::render::activeRenderBackend();
    if (renderBackend == nullptr) {
        return;
    }

    ImagePrimitive::beginRenderFrame();

    RuntimeRenderer(ui_, instances_).renderDirect(
        *renderBackend, windowWidth, windowHeight, dpiScale);
    instances_.releaseUnseenRetainedLayers();
}

inline void Runtime::shutdown(bool releaseCachedImageTextures) {
    focusScopes_.clear();
    focusComposePending_ = false;
    focusVisible_ = false;
    ui_.setFocusVisible(false);
    releaseGraphicsResources(releaseCachedImageTextures);
    instances_.clear();
    elementStructure_.clear();
    hoverTargetCacheValid_ = false;
    gestureTargetId_.clear();
    // 元素与回调也可能持有外部 GPU 资源，不能留到设备销毁后的 Runtime 析构。
    ui_.begin();
    ui_.end();
    ui_.clearState();
    keyEventHandler_ = {};
}

inline void Runtime::releaseGraphicsResources(bool releaseCachedImageTextures) {
    instances_.releaseGraphicsResources(releaseCachedImageTextures);
    destroyCursors();
    fullPaintRequested_ = true;
    paintRequested_ = true;
}

inline void Runtime::applyCursor(core::window::Handle window) {
    if (!arrowCursor_) {
        arrowCursor_ = core::window::createStandardCursor(core::window::CursorType::Arrow);
    }
    if (!handCursor_) {
        handCursor_ = core::window::createStandardCursor(core::window::CursorType::Hand);
    }
    if (!ibeamCursor_) {
        ibeamCursor_ = core::window::createStandardCursor(core::window::CursorType::IBeam);
    }

    core::window::CursorHandle target = arrowCursor_;
    if (wantsHandCursor_ && handCursor_) {
        target = handCursor_;
    }
    if (wantsIBeamCursor_ && ibeamCursor_) {
        target = ibeamCursor_;
    }
    if (target != currentCursor_) {
        core::window::setCursor(window, target);
        currentCursor_ = target;
    }
}

inline void Runtime::destroyCursors() {
    if (arrowCursor_) {
        core::window::destroyCursor(arrowCursor_);
        arrowCursor_ = nullptr;
    }
    if (handCursor_) {
        core::window::destroyCursor(handCursor_);
        handCursor_ = nullptr;
    }
    if (ibeamCursor_) {
        core::window::destroyCursor(ibeamCursor_);
        ibeamCursor_ = nullptr;
    }
    currentCursor_ = nullptr;
}

} // namespace core::dsl
