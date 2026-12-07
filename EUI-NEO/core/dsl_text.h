#pragma once

// 文本家族头：TextBuilder + Ui::text 工厂定义。
// 家族头之间禁止互相 include（隔离前提）。

#include "core/dsl_builder_base.h"
#include "core/dsl_core.h"
#include "core/dsl_ui.h"

#include <algorithm>
#include <string>
#include <vector>

namespace core::dsl {

/** @brief 文本图元构建器；排版宽度、换行、行数限制与溢出策略独立设置。 */
class TextBuilder : public BuilderBase<TextBuilder> {
public:
    /** @brief 借用 Ui 并保存稳定 id；构建器不拥有 Ui，二者仅在当前组合阶段使用。 */
    TextBuilder(Ui& ui, Element* element) : BuilderBase<TextBuilder>(ui, element) {}

    /** @brief 设置 UTF-8 显示文本；超出布局框时按文本 overflow 策略处理。 */
    TextBuilder& text(const std::string& value) {
        element_->text = value;
        return *this;
    }

    /** @brief 设置字体族或字体文件；无法加载时按字体栈回退。 */
    TextBuilder& fontFamily(const std::string& value) {
        element_->fontFamily = value;
        return *this;
    }

    /** @brief 设置逻辑字号；最终渲染由 Runtime 应用 DPI 与 UI 缩放。 */
    TextBuilder& fontSize(float value) {
        element_->fontSize = std::max(1.0f, value);
        return *this;
    }

    /** @brief 设置字体粗细请求，常用 400 为正常、700 为粗体。 */
    TextBuilder& fontWeight(int value) {
        element_->fontWeight = value;
        return *this;
    }

    /** @brief 指定当前图元颜色；分量使用 0..1 的 RGBA。 */
    TextBuilder& color(const Color& value) {
        element_->textColor = value;
        return *this;
    }

    /** @brief 设置不透明度；0 为透明，1 为完全不透明。 */
    TextBuilder& opacity(float value) {
        element_->opacity = std::clamp(value, 0.0f, 1.0f);
        return *this;
    }

    /** @brief 限制文本排版宽度；换行需启用 wrap，裁剪由 overflow 控制。 */
    TextBuilder& maxWidth(float value) {
        element_->maxWidth = std::max(0.0f, value);
        return *this;
    }

    /** @brief 允许按排版宽度换行；关闭时仍保留原文中的显式换行。 */
    TextBuilder& wrap(bool value = true) {
        element_->wrap = value;
        return *this;
    }

    /// 单行溢出行为。默认 Clip；Ellipsis 需要 wrap(false) + maxWidth > 0。
    TextBuilder& overflow(TextOverflow value) {
        element_->overflow = value;
        return *this;
    }

    /** @brief 限制显示行数；0 表示不限行，换行仍由 wrap 控制。 */
    TextBuilder& maxLines(int value) {
        element_->maxLines = std::max(0, value);
        return *this;
    }

    /** @brief 设置文字相对布局框的水平对齐，不改变布局宽度。 */
    TextBuilder& horizontalAlign(HorizontalAlign value) {
        element_->horizontalAlign = value;
        return *this;
    }

    /** @brief 设置文字相对布局框的垂直对齐，不改变布局高度。 */
    TextBuilder& verticalAlign(VerticalAlign value) {
        element_->verticalAlign = value;
        return *this;
    }

    /** @brief 指定每行逻辑高度；0 使用字号推导的默认行高。 */
    TextBuilder& lineHeight(float value) {
        element_->lineHeight = std::max(0.0f, value);
        return *this;
    }

    /// 字距（px，可负）：每个字形 advance 之后都加、含末字形；终端网格对齐专用（bug516）。
    TextBuilder& letterSpacing(float value) {
        element_->letterSpacing = value;
        return *this;
    }

    /// 追加一个颜色 run（可多次调用，后写覆盖前写；渲染前统一归一化）。
    /// 字节偏移是 .text() 全文的 UTF-8 偏移，未命中 run 的部分用 .color()。
    TextBuilder& run(int byteStart, int byteEnd, const Color& color) {
        element_->textRuns.push_back(core::TextRun{byteStart, byteEnd, color});
        return *this;
    }

    /// 整批设置 runs（语法高亮器产出的标准形态）。
    TextBuilder& runs(std::vector<core::TextRun> value) {
        element_->textRuns = std::move(value);
        return *this;
    }

    /// 清空 runs，回到单色。
    TextBuilder& clearRuns() {
        element_->textRuns.clear();
        return *this;
    }

    /** @brief 用 Unicode 码点设置图标，并使用已配置的图标字体。 */
    TextBuilder& icon(unsigned int codepoint) {
        element_->text = utf8(codepoint);
        element_->fontFamily = "Icon";
        return *this;
    }

    /** @brief 用 UTF-8 字符串设置图标字形，并使用已配置的图标字体。 */
    TextBuilder& icon(const std::string& value) {
        element_->text = value;
        element_->fontFamily = "Icon";
        return *this;
    }
};

inline TextBuilder Ui::text(const std::string& id) {
    return TextBuilder(*this, addElement(ElementKind::Text, id));
}

} // namespace core::dsl
