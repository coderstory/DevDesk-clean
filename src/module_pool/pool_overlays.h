// 池台账浮层：项目切换弹层 + 页面错误条（新增弹窗属 B3）。
#pragma once

#include <functional>
#include <string>
#include <vector>

#include <eui/dsl.h>

#include "core/theme.h"
#include "pool_tool_client.h"

namespace module::pool {

struct RecentRowData {
    std::string path;
    std::string name;
    bool current = false;
    bool unavailable = false;
};

struct PopoverRenderModel {
    std::vector<RecentRowData> rows;  // 调用方已截断 ≤8
    int unavailableCount = 0;
    float rowsScrollOffset = 0.0f;
};

struct PopoverAnchor {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

struct PopoverCallbacks {
    std::function<void(int)> onPickRow;
    std::function<void()> onBrowse;
    std::function<void()> onCleanup;
    std::function<void()> onClose;
    std::function<void(float)> onRowsScroll;
};

void composePopover(eui::Ui& ui, const core::theme::Tokens& t, float pageW, float pageH,
                    const PopoverAnchor& anchor, const PopoverRenderModel& model,
                    const PopoverCallbacks& cb);

void composeErrorBar(eui::Ui& ui, const core::theme::Tokens& t, float pageW, float y,
                     const ErrorView& view, std::function<void()> onAction,
                     std::function<void()> onClose, std::function<void()> onSecondary = {});

} // namespace module::pool