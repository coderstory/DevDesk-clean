#include "core/render/render_backend.h"

#include "core/render/opengl/opengl_backend.h"

namespace core::render {

namespace {

thread_local RenderBackend* activeRenderBackendValue = nullptr;
thread_local RenderFrameStats currentRenderFrameStatsValue;
thread_local RenderFrameStats lastRenderFrameStatsValue;

} // namespace

RenderBackend*& activeRenderBackendSlot() {
    return activeRenderBackendValue;
}

RenderBackend* activeRenderBackend() {
    return activeRenderBackendSlot();
}

RenderFrameStats& currentRenderFrameStats() {
    return currentRenderFrameStatsValue;
}

RenderFrameStats& lastRenderFrameStatsSlot() {
    return lastRenderFrameStatsValue;
}

void beginRenderFrameStats(int framebufferWidth, int framebufferHeight) {
    RenderFrameStats& stats = currentRenderFrameStats();
    stats = {};
    stats.rendered = true;
    stats.framebufferWidth = framebufferWidth;
    stats.framebufferHeight = framebufferHeight;
}

void publishRenderFrameStats() {
    lastRenderFrameStatsSlot() = currentRenderFrameStats();
}

const RenderFrameStats& lastRenderFrameStats() {
    return lastRenderFrameStatsSlot();
}

void initializeRenderBackendLoader() {}

core::window::RenderApi windowRenderApi() {
    return core::window::RenderApi::OpenGL;
}

std::unique_ptr<RenderBackend> createRenderBackend(core::window::Handle window, RenderBackend* shareBackend, bool transparent) {
    (void)transparent; // GL composites through the framebuffer alpha channel as-is.
    return std::make_unique<opengl::OpenGLRenderBackend>(window, shareBackend);
}

} // namespace core::render
