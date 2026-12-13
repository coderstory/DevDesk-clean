#pragma once

#include "components/button.h"
#include "components/theme.h"
#include "components/layout.h"
#include "core/dsl.h"
#include "eui/signal.h"

#include <algorithm>
#include <functional>
#include <string>
#include <utility>

namespace components {

/** @brief 模态对话框的颜色、尺寸及效果参数；使用 style 应用到组件。 */
struct DialogStyle {
    /** @brief 初始化组件样式；传入主题时从对应 token 推导视觉参数。 */
    DialogStyle() : DialogStyle(theme::dark()) {}

    /** @brief 初始化组件样式；传入主题时从对应 token 推导视觉参数。 */
    explicit DialogStyle(const theme::ThemeColorTokens& tokens) {
        backdrop = theme::color(0.0f, 0.0f, 0.0f, tokens.dark ? 0.46f : 0.28f);
        surface = tokens.surface;
        border = theme::withOpacity(tokens.border, 0.82f);
        title = theme::pageVisuals(tokens).titleColor;
        message = theme::pageVisuals(tokens).bodyColor;
        primary = tokens.primary;
        secondary = tokens.surfaceHover;
        primaryHover = theme::buttonHover(tokens, primary);
        primaryPressed = theme::buttonPressed(tokens, primary);
        secondaryHover = theme::buttonHover(tokens, secondary);
        secondaryPressed = theme::buttonPressed(tokens, secondary);
        shadow = theme::panelShadow(tokens);
        radius = tokens.metrics.radius.section;
    }

    /** @brief 覆盖页面的遮罩色。 */
    core::Color backdrop;
    /** @brief 主内容表面色。 */
    core::Color surface;
    /** @brief 边框样式或颜色。 */
    core::Color border;
    /** @brief 标题颜色，RGBA 分量使用 0..1。 */
    core::Color title;
    /** @brief 正文颜色，RGBA 分量使用 0..1。 */
    core::Color message;
    /** @brief 主操作或主题强调色。 */
    core::Color primary;
    /** @brief 次操作填充色。 */
    core::Color secondary;
    /** @brief 主操作悬停色。 */
    core::Color primaryHover;
    /** @brief 主操作按下色。 */
    core::Color primaryPressed;
    /** @brief 次操作悬停色。 */
    core::Color secondaryHover;
    /** @brief 次操作按下色。 */
    core::Color secondaryPressed;
    /** @brief 外阴影参数。 */
    core::Shadow shadow;
    /** @brief 圆角逻辑半径。 */
    float radius = 18.0f;
};

/** @brief 模态对话框声明构建器；借用 Ui，build 将配置转换为本次界面节点。 */
class DialogBuilder {
public:
    /** @brief 借用 Ui 并保存稳定 id；构建器不拥有 Ui，二者仅在当前组合阶段使用。 */
    DialogBuilder(core::dsl::Ui& ui, std::string id)
        : ui_(ui), id_(std::move(id)) {}

    /** @brief 设置弹层展开状态；受控用法需保存 onOpenChange 通知的新值。 */
    DialogBuilder& open(bool value = true) { open_ = value; return *this; }
    /** @brief 双向绑定弹层开关；Signal 必须在回调期间有效。 */
    DialogBuilder& bindOpen(eui::Signal<bool>& signal) {
        open(signal.get());
        onOpenChange([&signal](bool value) { signal.set(value); });
        return *this;
    }
    /** @brief 提供屏幕逻辑宽高（页面区尺幅），用于把浮层约束在页面区内。 */
    DialogBuilder& screen(float width, float height) { screenWidth_ = width; screenHeight_ = height; return *this; }
    /** @brief 覆盖页面区原点在窗口坐标中的偏移（缺省 = 窗口尺幅 − 页面尺幅，
     *  即「页面区锚窗口右下角」的宿主布局）。宿主布局不同（如页面区锚窗口左上）
     *  时必须显式传，否则遮罩/面板静默错位。 */
    DialogBuilder& origin(float x, float y) { originX_ = x; originY_ = y; return *this; }
    /** @brief 指定宽高；UI 几何尺寸使用逻辑单位。 */
    DialogBuilder& size(float width, float height) { width_ = width; height_ = height; return *this; }
    /** @brief 设置窗口或组件标题文本。 */
    DialogBuilder& title(const std::string& value) { title_ = value; return *this; }
    /** @brief 设置对话框或提示中的正文。 */
    DialogBuilder& message(const std::string& value) { message_ = value; return *this; }
    /** @brief 设置主操作按钮标签。 */
    DialogBuilder& primaryText(const std::string& value) { primaryText_ = value; return *this; }
    /** @brief 设置次操作按钮标签。 */
    DialogBuilder& secondaryText(const std::string& value) { secondaryText_ = value; return *this; }
    /** @brief 应用组件的样式值；不转移业务状态所有权。 */
    DialogBuilder& style(const DialogStyle& value) { style_ = value; return *this; }
    /** @brief 由主题 token 更新组件视觉与尺寸参数；之后仍可逐项覆盖。 */
    DialogBuilder& theme(const theme::ThemeColorTokens& tokens) {
        style_ = DialogStyle(tokens);
        metrics_ = tokens.metrics;
        tokens_ = tokens;
        return *this;
    }
    /** @brief 配置状态变化的过渡；duration 使用秒。 */
    DialogBuilder& transition(const core::Transition& value) { transition_ = value; return *this; }
    /** @brief 指定绘制与命中层级，不参与尺寸计算。 */
    DialogBuilder& zIndex(int value) { zIndex_ = value; return *this; }
    /** @brief 注册子内容组合函数；捕获的引用须在函数执行时仍有效。 */
    DialogBuilder& content(std::function<void()> callback) { content_ = std::move(callback); return *this; }
    /** @brief 绑定对话框主操作按钮的回调。 */
    DialogBuilder& onPrimary(std::function<void()> callback) { onPrimary_ = std::move(callback); return *this; }
    /** @brief 绑定对话框次操作按钮的回调。 */
    DialogBuilder& onSecondary(std::function<void()> callback) { onSecondary_ = std::move(callback); return *this; }
    /** @brief 绑定弹层展开或关闭通知；受控用法需同步保存新值。 */
    DialogBuilder& onOpenChange(std::function<void(bool)> callback) { onOpenChange_ = std::move(callback); return *this; }

    /** @brief 把当前配置声明到 Ui；在本次 compose 中调用以生成组件节点。 */
    void build() {
        const float width = std::min(width_, std::max(0.0f, screenWidth_ - metrics_.spacing.overlay));
        const float height = std::min(height_, std::max(0.0f, screenHeight_ - metrics_.spacing.overlay));
        const float x = std::max(metrics_.spacing.panel, (screenWidth_ - width) * 0.5f);
        const float y = std::max(metrics_.spacing.panel, (screenHeight_ - height) * 0.5f);
        // 窗口级提升：用宿主（Runtime）注入的窗口尺幅把遮罩与面板提升到窗口级；
        // 未注入 = 旧行为（遮罩与页面同尺寸，仍被 app.page clip 到页面区）。
        const core::dsl::Screen& windowScreen = ui_.windowScreen();
        const bool windowLevel = windowScreen.width > 0.0f && windowScreen.height > 0.0f;
        const float windowW = windowScreen.width;
        const float windowH = windowScreen.height;
        // 页面区原点在窗口坐标中的偏移：缺省反推（页面区锚窗口右下角），
        // 可用 origin() 显式覆盖（见 origin 契约注释）。
        const float originX = windowLevel ? (originX_ >= 0.0f ? originX_ : std::max(0.0f, windowW - screenWidth_)) : 0.0f;
        const float originY = windowLevel ? (originY_ >= 0.0f ? originY_ : std::max(0.0f, windowH - screenHeight_)) : 0.0f;
        const float contentWidth = std::max(0.0f, width - metrics_.spacing.overlay);
        const float buttonGap = metrics_.spacing.content;
        const float buttonWidth = std::max(96.0f, std::min(150.0f, (contentWidth - buttonGap) * 0.5f));
        const float buttonRowWidth = buttonWidth * 2.0f + buttonGap;
        const float visible = open_ ? 1.0f : 0.0f;
        const float panelScale = open_ ? 1.0f : 0.965f;
        const float panelOffsetY = open_ ? 0.0f : 14.0f;
        const std::function<void()> requestClose = closeCallback();
        const std::function<void()> onPrimary = onPrimary_;
        const std::function<void()> onSecondary = onSecondary_ ? onSecondary_ : requestClose;

        // 窗口级外框锚在窗口原点、尺寸=窗口尺幅：遮罩与命中区覆盖全窗（含侧栏/
        // 标题条），面板仍在页面区居中（下面 x/y 补 origin）。锚在 (0,0) 而非
        // (originX,originY) 是刻意的：外框不 clip，遮罩要越出页面区。
        auto outer = windowLevel ? ui_.rootStack(id_) : ui_.stack(id_);
        outer.accessible(core::AccessibleRole::Dialog, title_)
            .accessibleHidden(!open_)
            .focusScope(open_)
            .onDismiss(requestClose)
            .size(windowLevel ? windowW : screenWidth_,
                  windowLevel ? windowH : screenHeight_)
            .zIndex(zIndex_)
            .content([&] {
                ui_.rect(id_ + ".backdrop")
                    .position(0.0f, 0.0f)
                    .size(windowLevel ? windowW : screenWidth_,
                          windowLevel ? windowH : screenHeight_)
                    .states(style_.backdrop, style_.backdrop, style_.backdrop)
                    .opacity(visible)
                    .transition(transition_)
                    .animate(core::AnimProperty::Opacity)
                    .disabled(!open_)
                    .onClick(requestClose)
                    .tabStop(false)
                    .preserveFocusOnPress()
                    .onScroll([](const core::ScrollEvent&) {})
                    .build();

                ui_.stack(id_ + ".panel")
                    .x(windowLevel ? originX + x : x)
                    .y(windowLevel ? originY + y : y)
                    .size(width, height)
                    .opacity(visible)
                    .translateY(panelOffsetY)
                    .scale(panelScale)
                    .transformOrigin(0.5f, 0.5f)
                    .transition(transition_)
                    .animate(core::AnimProperty::Opacity | core::AnimProperty::Transform)
                    .disabled(!open_)
                    .content([&] {
                        ui_.rect(id_ + ".panel.bg")
                            .size(width, height)
                            .color(style_.surface)
                            .radius(style_.radius)
                            .border(metrics_.spacing.hairline, style_.border)
                            .shadow(style_.shadow)
                            .build();

                        ui_.rect(id_ + ".panel.hit")
                            .size(width, height)
                            .states(theme::color(0.0f, 0.0f, 0.0f, 0.0f),
                                    theme::color(0.0f, 0.0f, 0.0f, 0.0f),
                                    theme::color(0.0f, 0.0f, 0.0f, 0.0f))
                            .blockPointer()
                            .build();

                        if (content_) {
                            content_();
                        } else {
                            ui_.text(id_ + ".title")
                                .x(metrics_.spacing.panel)
                                .y(16.0f)  // 规格 §三.4：标题上缘距弹窗顶 ≤16px（原 metrics_.control.indicator=22）
                                .size(contentWidth, metrics_.spacing.header + metrics_.spacing.micro)
                                .text(title_)
                                .fontSize(metrics_.typography.heading)
                                .lineHeight(metrics_.typography.heading + metrics_.typography.lineGapLoose)
                                .color(style_.title)
                                .build();

                            ui_.text(id_ + ".message")
                                .x(metrics_.spacing.panel)
                                .y(56.0f)  // 规格 §三.4：标题下缘距内容首元素 ≤12px（原 64）
                                .size(contentWidth, std::max(0.0f, height - 138.0f))
                                .text(message_)
                                .fontSize(metrics_.typography.input)
                                .lineHeight(metrics_.typography.input + metrics_.typography.lineGapComfortable)
                                .maxWidth(contentWidth)
                                .wrap(true)
                                .color(style_.message)
                                .build();

                            ui_.row(id_ + ".actions")
                                .x(std::max(metrics_.spacing.panel, width - buttonRowWidth - metrics_.spacing.panel))
                                .y(std::max(88.0f, height - 58.0f))
                                .size(buttonRowWidth, metrics_.control.control)
                                .gap(buttonGap)
                                .content([&] {
                                    components::button(ui_, id_ + ".secondary")
                                        .theme(tokens_, false)
                                        .size(buttonWidth, metrics_.control.control)
                                        .text(secondaryText_)
                                        .fontSize(metrics_.typography.body)
                                        .colors(style_.secondary,
                                                style_.secondaryHover,
                                                style_.secondaryPressed)
                                        .textColor(style_.title)
                                        .iconColor(style_.title)
                                        .radius(metrics_.radius.popup)
                                        .border(metrics_.spacing.hairline, style_.border)
                                        .shadow(0.0f, 0.0f, 0.0f, theme::color(0.0f, 0.0f, 0.0f, 0.0f))
                                        .disabled(!open_)
                                        .onClick(onSecondary)
                                        .build();

                                    components::button(ui_, id_ + ".primary")
                                        .theme(tokens_, true)
                                        .size(buttonWidth, metrics_.control.control)
                                        .text(primaryText_)
                                        .fontSize(metrics_.typography.body)
                                        .colors(style_.primary,
                                                style_.primaryHover,
                                                style_.primaryPressed)
                                        .radius(metrics_.radius.popup)
                                        .border(1.0f, theme::withAlpha(style_.primary, 0.64f))
                                        .shadow(10.0f, 0.0f, 3.0f, theme::withAlpha(style_.primary, 0.18f))
                                        .disabled(!open_)
                                        .onClick(onPrimary)
                                        .build();
                                })
                                .build();
                        }
                    })
                    .build();
            })
            .build();
    }

private:
    std::function<void()> closeCallback() const {
        const std::function<void(bool)> onOpenChange = onOpenChange_;
        return [onOpenChange] {
            if (onOpenChange) {
                onOpenChange(false);
            }
        };
    }

    core::dsl::Ui& ui_;
    std::string id_;
    DialogStyle style_;
    theme::ThemeMetricTokens metrics_;
    theme::ThemeColorTokens tokens_ = theme::dark();
    core::Transition transition_ = core::Transition::make(0.16f, core::Ease::OutCubic);
    std::function<void()> onPrimary_;
    std::function<void()> onSecondary_;
    std::function<void(bool)> onOpenChange_;
    std::function<void()> content_;
    std::string title_ = "Dialog";
    std::string message_ = "Use dialogs for focused confirmation or short blocking workflows.";
    std::string primaryText_ = "Confirm";
    std::string secondaryText_ = "Cancel";
    bool open_ = false;
    float screenWidth_ = 800.0f;
    float screenHeight_ = 600.0f;
    float originX_ = -1.0f;   // <0 = 缺省反推（窗口尺幅 − 页面尺幅）
    float originY_ = -1.0f;
    float width_ = 420.0f;
    float height_ = 220.0f;
    int zIndex_ = layer::Dialog;
};

/** @brief 创建模态对话框构建器；id 在页面作用域内需唯一且跨帧稳定。 */
inline DialogBuilder dialog(core::dsl::Ui& ui, const std::string& id) {
    return DialogBuilder(ui, id);
}

} // namespace components
