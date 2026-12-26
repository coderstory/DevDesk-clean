#pragma once

#include "components/theme.h"
#include "core/dsl.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace components {

/** @brief 悬停提示的颜色、尺寸及效果参数；使用 style 应用到组件。 */
struct TooltipStyle {
    /** @brief 初始化组件样式；传入主题时从对应 token 推导视觉参数。 */
    TooltipStyle() : TooltipStyle(theme::dark()) {}

    /** @brief 初始化组件样式；传入主题时从对应 token 推导视觉参数。 */
    explicit TooltipStyle(const theme::ThemeColorTokens& tokens) {
        background = tokens.dark
            ? core::mixColor(tokens.surface, theme::color(0.0f, 0.0f, 0.0f), 0.18f)
            : theme::color(1.0f, 1.0f, 1.0f, 0.96f);
        text = tokens.text;
        border = theme::withOpacity(tokens.border, 0.76f);
        radius = tokens.metrics.radius.tooltip;
    }

    /** @brief 背景填充色。 */
    core::Color background;
    /** @brief 文字颜色，RGBA 分量使用 0..1。 */
    core::Color text;
    /** @brief 边框样式或颜色。 */
    core::Color border;
    /** @brief 外阴影参数。 */
    core::Shadow shadow = {true, {0.0f, 4.0f}, 12.0f, 0.0f, theme::color(0.0f, 0.0f, 0.0f, 0.16f)};
    /** @brief 圆角逻辑半径。 */
    float radius = 9.0f;
};

namespace detail {
/// 粗略估算文本在给定宽度下的行数（CJK 按全角、其余半角；上限 maxLines）。
inline int estimateLines(const std::string& text, float width, float fontSize, int maxLines) {
    if (width <= 0.0f) return 1;
    int lines = 1;
    float x = 0.0f;
    for (size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        unsigned int cp = c;
        size_t len = 1;
        if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
        for (size_t k = 1; k < len && i + k < text.size(); ++k)
            cp = (cp << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
        i += len;
        if (cp == '\n') {
            if (++lines >= maxLines) return maxLines;
            x = 0.0f;
            continue;
        }
        const float adv = cp >= 0x2E80 ? fontSize : fontSize * 0.56f;
        if (x > 0.0f && x + adv > width) {
            if (++lines >= maxLines) return maxLines;
            x = adv;
        } else {
            x += adv;
        }
    }
    return std::min(lines, maxLines);
}
} // namespace detail

/** @brief 悬停提示声明构建器；借用 Ui，build 将配置转换为本次界面节点。 */
class TooltipBuilder {
public:
    /** @brief 借用 Ui 并保存稳定 id；构建器不拥有 Ui，二者仅在当前组合阶段使用。 */
    TooltipBuilder(core::dsl::Ui& ui, std::string id)
        : ui_(ui), id_(std::move(id)) {}

    /** @brief 指定图片或 SVG 来源；支持情况由图元类型决定。 */
    TooltipBuilder& source(const std::string& value) { sourceId_ = value; return *this; }
    /** @brief 设置提示框显示的 UTF-8 文本。 */
    TooltipBuilder& value(const std::string& value) { text_ = value; return *this; }
    /** @brief 指定提示框所指向的逻辑位置。 */
    TooltipBuilder& anchor(float x, float y) { anchorX_ = x; anchorY_ = y; return *this; }
    /** @brief 设置提示框定位允许使用的窗口逻辑宽高。 */
    TooltipBuilder& bounds(float width, float height) { boundsWidth_ = width; boundsHeight_ = height; return *this; }
    // 面板宽度档（默认 86-112 是 barchart 短标签档）；长句提示（页面说明类）
    // 经此放宽，否则单行 112px 装不下会截断。
    TooltipBuilder& minWidth(float value) { minWidth_ = value; return *this; }
    TooltipBuilder& maxWidth(float value) { maxWidth_ = value; return *this; }
    /** @brief 应用组件的样式值；不转移业务状态所有权。 */
    TooltipBuilder& style(const TooltipStyle& value) { style_ = value; return *this; }
    /** @brief 由主题 token 更新组件视觉与尺寸参数；之后仍可逐项覆盖。 */
    TooltipBuilder& theme(const theme::ThemeColorTokens& tokens) {
        style_ = TooltipStyle(tokens);
        metrics_ = tokens.metrics;
        return *this;
    }
    /** @brief 指定绘制与命中层级，不参与尺寸计算。 */
    TooltipBuilder& zIndex(int value) { zIndex_ = value; return *this; }
    /** @brief 提示文本最多行数（>1 时换行 + 末行省略号，面板高度随行数增长）。 */
    TooltipBuilder& maxLines(int lines) { maxLines_ = std::max(1, lines); return *this; }

    /** @brief 把当前配置声明到 Ui；在本次 compose 中调用以生成组件节点。 */
    void build() {
        const float tooltipWidth = std::min(maxWidth_, std::max(minWidth_, boundsWidth_ - metrics_.control.control));
        const float innerW = std::max(0.0f, tooltipWidth - textPaddingX_ * 2.0f);
        if (maxLines_ > 1) {
            const float lineH = metrics_.typography.hint + metrics_.typography.lineGapTight;
            panelHeight_ = std::max(32.0f, static_cast<float>(
                detail::estimateLines(text_, innerW, metrics_.typography.hint, maxLines_)) * lineH + 16.0f);
        }
        const float stackHeight = panelHeight_ + pointerHeight_;
        const float leftLimit = margin_;
        const float rightLimit = std::max(margin_, boundsWidth_ - tooltipWidth - margin_);
        const float tooltipX = std::clamp(anchorX_ - tooltipWidth * 0.5f, leftLimit, rightLimit);
        const bool belowAnchor = anchorY_ - stackHeight - gap_ < topLimit_;
        const float wantedY = belowAnchor ? anchorY_ + gap_ : anchorY_ - stackHeight - gap_;
        const float bottomLimit = std::max(topLimit_, boundsHeight_ - stackHeight - bottomMargin_);
        const float tooltipY = std::clamp(wantedY, topLimit_, bottomLimit);
        const float panelY = belowAnchor ? pointerHeight_ : 0.0f;
        const float pointerY = belowAnchor ? 0.0f : panelHeight_;
        const float pointerX = std::clamp(
            anchorX_ - tooltipX,
            pointerHalfWidth_ + metrics_.typography.lineGapRelaxed,
            tooltipWidth - pointerHalfWidth_ - metrics_.typography.lineGapRelaxed);

        // ignoreLayout：tooltip 画进行/列闭包时不再占流式布局槽位（幽灵占位
        // 机制层根修；此前依赖宿主把 tooltip 挪到根作用域规避，如 DevDesk
        // md.help.icon.tooltip，bug149）。布局侧 layoutOverlayChildren 仍按
        // 自报 x/y 相对容器定位——stack/根作用域下位置逐位不变；行/列闭包下
        // 从「被流式排布」变为「按 x/y 悬浮」，现无宿主处于该形态
        // （2026-11-07 波及面核验：DevDesk 6 处 + EUI 图表 3 处全在 stack）。
        // 延迟由源节点 hoverDelay 决定（source 的 hoverDelaySeconds>0 才走二元可见性），
        // hoverOpacity 取源节点二值；tooltip 自身不再设延迟。
        ui_.stack(id_)
            .x(tooltipX)
            .y(tooltipY)
            .size(tooltipWidth, stackHeight)
            .ignoreLayout()
            .zIndex(zIndex_)
            .hoverOpacityFrom(sourceId_)
            .content([&] {
                const std::vector<core::Vec2> pointerPoints = belowAnchor
                    ? std::vector<core::Vec2>{
                        {pointerX, 0.0f},
                        {pointerX + pointerHalfWidth_, pointerHeight_},
                        {pointerX - pointerHalfWidth_, pointerHeight_}
                    }
                    : std::vector<core::Vec2>{
                        {pointerX - pointerHalfWidth_, 0.0f},
                        {pointerX + pointerHalfWidth_, 0.0f},
                        {pointerX, pointerHeight_}
                    };

                ui_.polygon(id_ + ".pointer")
                    .y(pointerY)
                    .size(tooltipWidth, pointerHeight_)
                    .points(pointerPoints)
                    .color(style_.background)
                    .radius(pointerRadius_)
                    .build();

                ui_.rect(id_ + ".bg")
                    .y(panelY)
                    .size(tooltipWidth, panelHeight_)
                    .color(style_.background)
                    .radius(style_.radius)
                    .border(metrics_.spacing.hairline, style_.border)
                    .shadow(style_.shadow)
                    .build();

                if (maxLines_ > 1) {
                    ui_.text(id_ + ".text")
                        .x(textPaddingX_)
                        .y(panelY)
                        .size(innerW, panelHeight_)
                        .text(text_)
                        .fontSize(metrics_.typography.hint)
                        .lineHeight(metrics_.typography.hint + metrics_.typography.lineGapTight)
                        .wrap(true)
                        .maxLines(maxLines_)
                        .overflow(core::TextOverflow::Ellipsis)
                        .color(style_.text)
                        .verticalAlign(core::VerticalAlign::Center)
                        .build();
                } else {
                    ui_.text(id_ + ".text")
                        .x(textPaddingX_)
                        .y(panelY)
                        .size(innerW, panelHeight_)
                        .text(text_)
                        .fontSize(metrics_.typography.hint)
                        .lineHeight(metrics_.typography.hint + metrics_.typography.lineGapTight)
                        .color(style_.text)
                        .horizontalAlign(core::HorizontalAlign::Center)
                        .verticalAlign(core::VerticalAlign::Center)
                        .build();
                }
            })
            .build();
    }

private:
    core::dsl::Ui& ui_;
    std::string id_;
    std::string sourceId_;
    std::string text_;
    TooltipStyle style_;
    theme::ThemeMetricTokens metrics_;
    float anchorX_ = 0.0f;
    float anchorY_ = 0.0f;
    float boundsWidth_ = 206.0f;
    float boundsHeight_ = 236.0f;
    float minWidth_ = 86.0f;
    float maxWidth_ = 112.0f;
    float panelHeight_ = 32.0f;
    float pointerHeight_ = 8.0f;
    float pointerHalfWidth_ = 7.0f;
    float pointerRadius_ = 2.8f;
    float textPaddingX_ = 10.0f;
    float margin_ = 12.0f;
    float bottomMargin_ = 14.0f;
    float topLimit_ = 44.0f;
    float gap_ = 0.0f;
    int zIndex_ = 10;
    int maxLines_ = 1;
};

/** @brief 创建悬停提示构建器；id 在页面作用域内需唯一且跨帧稳定。 */
inline TooltipBuilder tooltip(core::dsl::Ui& ui, const std::string& id) {
    return TooltipBuilder(ui, id);
}

} // namespace components
