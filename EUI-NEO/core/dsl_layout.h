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

} // namespace core::dsl
