// 终端网格右键菜单纯数据模型与指针锚点换算（零 EUI 渲染依赖，doctest 直测）。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/ui_geometry.h"

namespace terminal {

enum class TerminalCtxAction {
    Copy,
    Paste,
    OpenInGit,
    OpenInFileManager,
    CopyPath,
    Clear,
    Search,
    JumpPrevCommand,
    JumpNextCommand,
    CopyLastCommandOutput,
};

struct TerminalCtxEntry {
    bool isSeparator = false;
    TerminalCtxAction action = TerminalCtxAction::Copy;
    std::string label;
    uint32_t icon = 0;
    bool disabled = false;
};

// 菜单 7 项 + 2 条分组分隔线（顺序：复制 / 粘贴 / ─ / 在 Git 模块打开 /
// 在访达|资源管理器中打开 / 复制当前路径 / ─ / 清屏 / 搜索）。
// hasCommands（OSC 133 有记录）时在「复制当前路径」后插一组命令跳转/复制，
// 分隔线随组出现；无记录保持原 9 行（Windows libvterm 恒无记录）。
// 平台文案由调用方经 platform::file_open::openInFileManagerLabel() 注入，零平台宏。
inline std::vector<TerminalCtxEntry> buildTerminalContextMenuEntries(
    bool hasSelection, const std::string& openInFileManagerLabel, bool hasCommands = false) {
    const std::string fmLabel =
        openInFileManagerLabel.empty() ? std::string("在文件管理器中打开") : openInFileManagerLabel;
    std::vector<TerminalCtxEntry> entries = {
        {false, TerminalCtxAction::Copy, "复制", 0xF0C5, !hasSelection},        // fa-copy
        {false, TerminalCtxAction::Paste, "粘贴", 0xF0EA, false},               // fa-paste
        {true, TerminalCtxAction::Copy, {}, 0, false},                          // separator
        {false, TerminalCtxAction::OpenInGit, "在 Git 模块打开", 0xF126, false}, // fa-code-branch
        {false, TerminalCtxAction::OpenInFileManager, fmLabel, 0xF07C, false},  // fa-folder-open
        {false, TerminalCtxAction::CopyPath, "复制当前路径", 0xF0C1, false},    // fa-link
    };
    if (hasCommands) {
        entries.push_back({true, TerminalCtxAction::Copy, {}, 0, false});
        entries.push_back(
            {false, TerminalCtxAction::JumpPrevCommand, "跳上一条命令", 0xF062, false});
        entries.push_back(
            {false, TerminalCtxAction::JumpNextCommand, "跳下一条命令", 0xF063, false});
        entries.push_back({false, TerminalCtxAction::CopyLastCommandOutput,
                           "复制上一条命令输出", 0xF0C5, false});
    }
    entries.push_back({true, TerminalCtxAction::Copy, {}, 0, false});  // separator
    entries.push_back({false, TerminalCtxAction::Clear, "清屏", 0xF12D, false});   // fa-eraser
    entries.push_back({false, TerminalCtxAction::Search, "搜索", 0xF002, false});  // fa-magnifying-glass
    return entries;
}

// 终端右键菜单锚点换算：X 与 Y 同步扣页面原点（Router::pageOriginX / pageOriginY）；
// 若事件处于物理像素空间（PointerEvent::space != Logical），先按 scale 折回逻辑像素。
inline core::MenuAnchor terminalMenuAnchorForPointer(
    double evX, double evY, bool physicalSpace, double evScale,
    float pageOriginX, float pageOriginY) {
    const float scale =
        (physicalSpace && evScale > 0.0) ? static_cast<float>(evScale) : 1.0f;
    return core::menuAnchorForPointer(static_cast<float>(evX),
                                      static_cast<float>(evY),
                                      pageOriginX, pageOriginY, scale);
}

} // namespace terminal
