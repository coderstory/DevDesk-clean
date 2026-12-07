#pragma once

#include "components/layout.h"

#include "components/theme.h"
#include "core/dsl.h"

#include <algorithm>
#include <string>
#include <utility>

namespace components {

/** @brief 滚动区域的颜色、尺寸及效果参数；使用 style 应用到组件。 */
struct ScrollStyle {
    /** @brief 初始化组件样式；传入主题时从对应 token 推导视觉参数。 */
    ScrollStyle() : ScrollStyle(theme::dark()) {}

    /** @brief 初始化组件样式；传入主题时从对应 token 推导视觉参数。 */
    explicit ScrollStyle(const theme::ThemeColorTokens& tokens) {
        // UAT6 M 批：轨道近不可见，thumb 品牌绿浅档半透、hover/拖动加深
        track = theme::withOpacity(tokens.surfaceHover, 0.08f);  // 近不可见
        thumb = theme::withOpacity(tokens.primary, tokens.dark ? 0.32f : 0.26f);  // 品牌绿半透
        thumbHover = theme::withOpacity(tokens.primary, tokens.dark ? 0.44f : 0.38f);
        thumbPressed = theme::withOpacity(theme::buttonPressed(tokens, tokens.primary), 0.68f);
        radius = tokens.metrics.radius.full;
    }

    /** @brief 轨道颜色。 */
    core::Color track;
    /** @brief 滚动条滑块颜色。 */
    core::Color thumb;
    /** @brief 滚动条悬停色。 */
    core::Color thumbHover;
    /** @brief 滚动条拖动色。 */
    core::Color thumbPressed;
    /** @brief 圆角逻辑半径。 */
    float radius = 999.0f;
};

/** @brief 滚动区域声明构建器；借用 Ui，build 将配置转换为本次界面节点。 */
class ScrollBuilder : public ComponentLayout<ScrollBuilder> {
public:
    /** @brief 借用 Ui 并保存稳定 id；构建器不拥有 Ui，二者仅在当前组合阶段使用。 */
    ScrollBuilder(core::dsl::Ui& ui, std::string id)
        : ui_(ui), id_(std::move(id)) {}

    /** @brief 指定相对父容器的横向逻辑坐标；流式布局仍由父容器定位。 */
    ScrollBuilder& x(float value) { x_ = value; hasX_ = true; return *this; }
    /** @brief 指定相对父容器的纵向逻辑坐标；流式布局仍由父容器定位。 */
    ScrollBuilder& y(float value) { y_ = value; hasY_ = true; return *this; }
    /** @brief 指定逻辑坐标；Stack 中覆盖自动对齐位置。 */
    ScrollBuilder& position(float xValue, float yValue) {
        x_ = xValue;
        y_ = yValue;
        hasX_ = true;
        hasY_ = true;
        return *this;
    }
    /** @brief 指定宽高；UI 几何尺寸使用逻辑单位。 */
    ScrollBuilder& size(float width, float height) { width_ = width; height_ = height; return *this; }
    /** @brief 指定组件复用的 Runtime 滚动状态 id。 */
    ScrollBuilder& scrollStateId(const std::string& id) { stateId_ = id; return *this; }
    /** @brief 设置纵向逻辑滚动偏移；0 表示顶部。 */
    ScrollBuilder& offset(float value) { offset_ = std::max(0.0f, value); return *this; }
    /** @brief 设置滚动视口的逻辑高度，用于计算可见比例。 */
    ScrollBuilder& viewport(float value) { viewport_ = std::max(0.0f, value); return *this; }
    /** @brief 设置完整滚动内容的逻辑高度，用于计算最大偏移和滑块比例。 */
    ScrollBuilder& content(float value) { content_ = std::max(0.0f, value); return *this; }
    /** @brief 设置数值变化的步长。 */
    ScrollBuilder& step(float value) { step_ = std::max(1.0f, value); return *this; }
    // 横向滚动条（DevDesk git 管理器 F-07⑥，2026-11-13）：thumb 沿宽度布局，
    // 拖拽映射水平位移；scrollState 偏移语义不变（调用方持有横向 offset）
    ScrollBuilder& horizontal(bool value = true) { horizontal_ = value; return *this; }
    ScrollBuilder& onChange(std::function<void(float)> callback) {
        onChange_ = std::move(callback);
        return *this;
    }
    /** @brief 指定绘制与命中层级，不参与尺寸计算。 */
    ScrollBuilder& zIndex(int value) { zIndex_ = value; return *this; }
    /** @brief 应用组件的样式值；不转移业务状态所有权。 */
    ScrollBuilder& style(const ScrollStyle& value) { style_ = value; return *this; }
    /** @brief 由主题 token 更新组件视觉与尺寸参数；之后仍可逐项覆盖。 */
    ScrollBuilder& theme(const theme::ThemeColorTokens& tokens) {
        style_ = ScrollStyle(tokens);
        metrics_ = tokens.metrics;
        return *this;
    }
    /** @brief 配置状态变化的过渡；duration 使用秒。 */
    ScrollBuilder& transition(const core::Transition& value) { transition_ = value; return *this; }
    /** @brief 配置状态变化的过渡；duration 使用秒。 */
    ScrollBuilder& transition(float duration, core::Ease ease = core::Ease::OutCubic) {
        transition_ = core::Transition::make(duration, ease);
        return *this;
    }

    /** @brief 把当前配置声明到 Ui；在本次 compose 中调用以生成组件节点。 */
    void build() {
        const float width = width_ >= 0.0f ? width_ : metrics_.control.scrollbar;
        const float maxOffset = std::max(0.0f, content_ - viewport_);
        const bool scrollable = maxOffset > 0.0f && viewport_ > 0.0f && content_ > 0.0f;
        // thumb 主轴尺寸：纵向沿高度 / 横向沿宽度（同一 viewport/content 比例）
        const float thumbMain = scrollable
            ? std::clamp((horizontal_ ? width : height_) * (viewport_ / content_),
                         std::min(horizontal_ ? width : height_, metrics_.control.switchHeight),
                         horizontal_ ? width : height_)
            : (horizontal_ ? width : height_);
        const float travel = (horizontal_ ? width : height_) - thumbMain;
        const float currentOffset = std::clamp(offset_, 0.0f, maxOffset);
        const float scrollStep = step_ > 0.0f ? step_ : metrics_.control.control;
        const std::string runtimeStateId = stateId_.empty() ? id_ : stateId_;

        auto root = layoutRoot(ui_.stack(id_))
            .size(width, height_)
            .zIndex(zIndex_)
            .scrollState(runtimeStateId, currentOffset, maxOffset, scrollStep);
        if (onChange_) {
            root.onScrollOffsetChanged(onChange_);
        }
        if (horizontal_) {
            root.scrollHorizontal();
        }
        if (hasX_) {
            root.x(x_);
        }
        if (hasY_) {
            root.y(y_);
        }
        root.content([&] {
                ui_.rect(id_ + ".track")
                    .size(width, height_)
                    .color(style_.track)
                    .radius(style_.radius)
                    .scrollState(runtimeStateId, currentOffset, maxOffset, scrollStep)
                    .build();

                auto thumb = ui_.rect(id_ + ".thumb")
                    .states(style_.thumb, style_.thumbHover, style_.thumbPressed)
                    .radius(style_.radius)
                    .cursor(core::CursorShape::Hand)
                    .transition(transition_)
                    .animate(core::AnimProperty::Color)
                    .scrollDragFrom(runtimeStateId, travel)
                    .scrollThumbFrom(runtimeStateId, travel)
                    .transformedHitTest();
                if (horizontal_) {
                    thumb.scrollHorizontal().size(thumbMain, height_);
                } else {
                    thumb.size(width, thumbMain);
                }
                thumb.build();
            })
            .build();
    }

private:
    core::dsl::Ui& ui_;
    std::string id_;
    std::string stateId_;
    ScrollStyle style_;
    theme::ThemeMetricTokens metrics_;
    core::Transition transition_ = core::Transition::make(0.12f, core::Ease::OutCubic);
    std::function<void(float)> onChange_;
    float width_ = -1.0f;
    float height_ = 180.0f;
    float viewport_ = 180.0f;
    float content_ = 180.0f;
    float offset_ = 0.0f;
    float step_ = 0.0f;
    bool horizontal_ = false;
    float x_ = 0.0f;
    float y_ = 0.0f;
    bool hasX_ = false;
    bool hasY_ = false;
    int zIndex_ = 0;
};

/** @brief 创建滚动区域构建器；id 在页面作用域内需唯一且跨帧稳定。 */
inline ScrollBuilder scroll(core::dsl::Ui& ui, const std::string& id) {
    return ScrollBuilder(ui, id);
}

} // namespace components
