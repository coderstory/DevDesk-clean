// src/ui_kit/confirm_window_shell.h
// 独立置顶确认子窗壳（wallpaper_delete_bridge / quit_save_bridge 共用）：
// 收拢 #156 三段式布局、按钮测宽与居中置顶 DslWindowConfig 模板，避免多桥复制。
#pragma once

#include <eui/dsl_base.h>
#include <eui/dsl_app.h>

#include <functional>
#include <string>

namespace ui_kit {

struct ConfirmWindowContentSpec {
    std::string idPrefix;     // 元素前缀（如 "app.wallpaperdelete" / "app.quitsave"）
    std::string title;
    std::string mainTextId;   // 保持既有探针/测试元素 id 不变
    std::string mainText;
    std::string subTextId;
    std::string subText;
    std::string confirmLabel;
    bool confirmDanger = true;  // true = error 警示红底；false = primary 主色底
    std::function<void()> onConfirm;
    std::string cancelLabel;
    std::function<void()> onCancel;
};

float confirmWindowButtonWidth(const std::string& label);

void composeConfirmWindowShell(eui::Ui& ui, const eui::Screen& screen,
                               const ConfirmWindowContentSpec& spec);

app::DslWindowConfig makeConfirmWindowConfig(const std::string& title,
                                             const std::string& pageId);

}  // namespace ui_kit
