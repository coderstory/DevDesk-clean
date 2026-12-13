#pragma once

// 布局家族头：LayoutBuilder + Ui::row/column/flow/stack 工厂定义。
// 家族头之间禁止互相 include（隔离前提）。

#include "core/dsl_builder_base.h"
#include "core/dsl_core.h"
#include "core/dsl_ui.h"

#include <string>

namespace core::dsl {

class LayoutBuilder : public BuilderBase<LayoutBuilder> {
public:
    LayoutBuilder(Ui& ui, Element* element) : BuilderBase<LayoutBuilder>(ui, element) {}
};

inline LayoutBuilder Ui::row(const std::string& id) {
    return LayoutBuilder(*this, addElement(ElementKind::Row, id));
}

inline LayoutBuilder Ui::column(const std::string& id) {
    return LayoutBuilder(*this, addElement(ElementKind::Column, id));
}

inline LayoutBuilder Ui::flow(const std::string& id) {
    return LayoutBuilder(*this, addElement(ElementKind::Flow, id));
}

inline LayoutBuilder Ui::stack(const std::string& id) {
    return LayoutBuilder(*this, addElement(ElementKind::Stack, id));
}

inline LayoutBuilder Ui::rootStack(const std::string& id) {
    return LayoutBuilder(*this, addElement(ElementKind::Stack, id, true));
}

inline LayoutBuilder Ui::overlayStack(const std::string& id, float pageWidth, float pageHeight,
                                      float x, float y) {
    const Screen& windowScreen = windowScreen_;
    if (!(windowScreen.width > 0.0f && windowScreen.height > 0.0f)) {
        return stack(id);
    }
    Element* element = addElement(ElementKind::Stack, id, true);
    element->hasX = true;
    element->hasY = true;
    element->x = std::max(0.0f, windowScreen.width - pageWidth) + std::max(0.0f, x);
    element->y = std::max(0.0f, windowScreen.height - pageHeight) + std::max(0.0f, y);
    return LayoutBuilder(*this, element);
}

} // namespace core::dsl
