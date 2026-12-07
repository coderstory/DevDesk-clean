#pragma once

// 形状家族头：RectBuilder / ShadertoyBuilder / PolygonBuilder + 对应 Ui 工厂定义。
// 家族头之间禁止互相 include（隔离前提）。

#include "core/dsl_builder_base.h"
#include "core/dsl_core.h"
#include "core/dsl_ui.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace core::dsl {

class RectBuilder : public ShapeBuilderBase<RectBuilder> {
public:
    RectBuilder(Ui& ui, Element* element) : ShapeBuilderBase<RectBuilder>(ui, element) {}
};

class ShadertoyBuilder : public ShapeBuilderBase<ShadertoyBuilder> {
public:
    ShadertoyBuilder(Ui& ui, Element* element) : ShapeBuilderBase<ShadertoyBuilder>(ui, element) {}

    ShadertoyBuilder& graph(core::render::ShaderToyGraph value) {
        element_->shaderToyGraph = std::move(value);
        return *this;
    }

    ShadertoyBuilder& resolutionScale(float value) {
        element_->shaderToyResolutionScale = std::clamp(value, 0.125f, 4.0f);
        return *this;
    }

    ShadertoyBuilder& timeScale(float value) {
        element_->shaderToyTimeScale = std::max(0.0f, value);
        return *this;
    }

    ShadertoyBuilder& paused(bool value = true) {
        element_->shaderToyPaused = value;
        return *this;
    }

    ShadertoyBuilder& resetKey(std::uint64_t value) {
        element_->shaderToyResetKey = value;
        return *this;
    }

    ShadertoyBuilder& onCompileError(std::function<void(const core::render::ShaderToyError&)> callback) {
        element_->onShaderToyError = std::move(callback);
        return *this;
    }
};

class PolygonBuilder : public ShapeBuilderBase<PolygonBuilder> {
public:
    PolygonBuilder(Ui& ui, Element* element) : ShapeBuilderBase<PolygonBuilder>(ui, element) {}

    PolygonBuilder& points(std::vector<Vec2> value) {
        element_->polygonPoints = std::move(value);
        return *this;
    }

    /** @brief 正值以折线描边绘制点列；NaN 点断开路径，0 恢复填充多边形。 */
    PolygonBuilder& strokeWidth(float value) { element_->strokeWidth = std::max(0.0f, value); return *this; }

    PolygonBuilder& point(float x, float y) {
        element_->polygonPoints.push_back({x, y});
        return *this;
    }

    PolygonBuilder& clearPoints() {
        element_->polygonPoints.clear();
        return *this;
    }
};

inline RectBuilder Ui::rect(const std::string& id) {
    return RectBuilder(*this, addElement(ElementKind::Rect, id));
}

inline ShadertoyBuilder Ui::shadertoy(const std::string& id) {
    return ShadertoyBuilder(*this, addElement(ElementKind::Shadertoy, id));
}

inline PolygonBuilder Ui::polygon(const std::string& id) {
    return PolygonBuilder(*this, addElement(ElementKind::Polygon, id));
}

} // namespace core::dsl
