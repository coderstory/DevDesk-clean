#pragma once

// eui:: 门面别名块——全 include/eui/ 门面的公共底座（eui::utf8 仅此一处定义，
// 禁止在其它头重复定义该 inline 函数；using 别名可跨头重复）。
// 消费方最小组合：家族门面（eui/dsl_text.h 等）已含本头，无需重复 include。

#include "core/dsl_ui.h"

#include <string>

namespace eui {

using Ui = core::dsl::Ui;
using Screen = core::dsl::Screen;

inline std::string utf8(unsigned int codepoint) {
    std::string result;
    if (codepoint <= 0x7F) {
        result.push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7FF) {
        result.push_back(static_cast<char>(0xC0 | ((codepoint >> 6) & 0x1F)));
        result.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint <= 0xFFFF) {
        result.push_back(static_cast<char>(0xE0 | ((codepoint >> 12) & 0x0F)));
        result.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        result.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else {
        result.push_back(static_cast<char>(0xF0 | ((codepoint >> 18) & 0x07)));
        result.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
        result.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        result.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    }
    return result;
}

namespace dsl {

using HitTestMode = core::dsl::HitTestMode;

} // namespace dsl

using LoaderMode = core::dsl::LoaderMode;

} // namespace eui
