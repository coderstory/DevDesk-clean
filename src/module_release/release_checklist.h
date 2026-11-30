// 可配置上线检查单（need388：老板 2026-11-22「上线模块简化：收敛为可配置检查单」）。
//
// 存储：每任务一份，落 app_config 单键 `release.checklist.<taskId>`，值用行格式（每行
// `1\t文字` / `0\t文字`，1 = 已完成）——条目只有「文本 + 勾选」两字段，行格式比 JSON 少
// 一层依赖与样板。顺序 = 行序，不另存 order（禁第二真相源）；文本里的 \t / 换行写入前换
// 成空格，保证「一行一条目」。与旧流程：只新增检查单，不替代 release_task 九表流程
//（被详情页 / 提醒引擎 / schedule 只读源依赖，强删即断链）。
#pragma once

#include "release_checkbox.h"
#include "core/app_config.h"
#include "core/component_theme.h"
#include "core/result.h"
#include "core/theme.h"
#include <components/input.h>
#include <eui/dsl.h>
#include <ui_kit/button.h>
#include <ui_kit/materials.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace module::release {

struct ChecklistItem { std::string text; bool done = false; };

// 「x/y 完成」的唯一口径（UI 汇总行与用例共用）。
inline int checklistDone(const std::vector<ChecklistItem>& v) {
    int n = 0;
    for (const auto& it : v) if (it.done) ++n;
    return n;
}

// 去首尾空白；全空白 → 空串（「空条目不是条目」的唯一判据）。
inline std::string trimChecklistText(const std::string& s) {
    const auto b = s.find_first_not_of(" \t\r\n");
    return b == std::string::npos ? std::string() : s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
}

// 相邻交换（delta = ±1）；越界 / 非法 delta → false，调用方据此不写库。
inline bool moveChecklistItem(std::vector<ChecklistItem>& v, std::size_t i, int delta) {
    if ((delta != -1 && delta != 1) || i >= v.size()) return false;
    const long t = static_cast<long>(i) + delta;
    if (t < 0 || t >= static_cast<long>(v.size())) return false;
    std::swap(v[i], v[static_cast<std::size_t>(t)]);
    return true;
}

// 行格式编解码（纯函数）。坏行 / 空条目跳过，不连坐整份。
inline std::string checklistEncode(const std::vector<ChecklistItem>& v) {
    std::string out;
    for (const auto& it : v) {
        std::string text = it.text;
        for (char& c : text) if (c == '\t' || c == '\n' || c == '\r') c = ' ';
        out += (it.done ? "1\t" : "0\t") + text + '\n';
    }
    return out;
}

inline std::vector<ChecklistItem> checklistDecode(const std::string& text) {
    std::vector<ChecklistItem> out;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const auto nl = text.find('\n', pos);
        const auto end = nl == std::string::npos ? text.size() : nl;
        const auto tab = text.find('\t', pos);
        if (tab != std::string::npos && tab < end) {
            auto body = trimChecklistText(text.substr(tab + 1, end - tab - 1));
            if (!body.empty()) out.push_back({std::move(body), text[pos] == '1'});
        }
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return out;
}

// 键不存在 = 该任务还没检查单（正常初态 → 空单）；其它错误原样上抛。
inline std::string checklistKey(std::int64_t id) { return "release.checklist." + std::to_string(id); }
inline core::Result<std::vector<ChecklistItem>> loadChecklist(core::data::SqliteDb& db, std::int64_t taskId) {
    using Out = std::vector<ChecklistItem>;
    if (taskId <= 0) return core::Result<Out>::fail(core::ErrorCode::ValidationError, "taskId 非法");
    auto raw = core::appconfig::get(db, checklistKey(taskId));
    if (raw.isFail()) {
        if (raw.errorCode() == core::ErrorCode::NotFound) return core::Result<Out>::ok({});
        return core::Result<Out>::fail(raw.errorCode(), "读检查单失败: " + raw.errorMessage());
    }
    return core::Result<Out>::ok(checklistDecode(raw.value()));
}

// 整份覆盖写（一次 UPSERT 即一次提交）；空表照写（删光条目是合法状态）。
inline core::Result<void> saveChecklist(core::data::SqliteDb& db, std::int64_t taskId,
                                        const std::vector<ChecklistItem>& v) {
    if (taskId <= 0) return core::Result<void>::fail(core::ErrorCode::ValidationError, "taskId 非法");
    return core::appconfig::set(db, checklistKey(taskId), checklistEncode(v));
}

// apply 收「应用后的完整列表」由调用方落库；notify 回显空条目等校验失败。
// 反重构警告：元素回调必须**按值**持有 items/apply；捕获循环临时量一帧后悬垂（实测 SIGSEGV）。
inline void drawReleaseChecklist(
    eui::Ui& ui, float width, const std::vector<ChecklistItem>& items, std::string& draft,
    bool editable, const std::function<void(const std::vector<ChecklistItem>&)>& apply,
    const std::function<void(const std::string&)>& notify) {
    const auto& t = core::theme::current();
    const auto tokens = core::theme::componentTokensWeChat(t);
    const int total = static_cast<int>(items.size());
    const int done = checklistDone(items);
    const float cardH = 72.0f + (total ? static_cast<float>(total) * 40.0f : 40.0f) +
                        (editable ? 52.0f : 0.0f);
    const float actsW = editable ? 112.0f : 0.0f;

    auto emit = [apply](std::vector<ChecklistItem> n) { if (apply) apply(n); };
    auto append = [items, &draft, emit, notify]() {
        const std::string text = trimChecklistText(draft);
        if (text.empty()) {
            if (notify) notify("检查项不能为空");
            return;
        }
        auto next = items;
        next.push_back({text, false});
        draft.clear();
        emit(next);
    };
    auto iconBtn = [&](const std::string& id, const char* glyph, float x, float y,
                       const eui::Color& fg, std::function<void()> onClick) {
        ui_kit::ButtonOptions o{std::move(onClick), true, fg};
        ui_kit::button(ui, id, glyph, ui_kit::ButtonLevel::Text, x, y, 32.0f,
                       ui_kit::kButtonHeight, t, o);
    };
    ui.stack("release.checklist.section").size(width, 36.0f + cardH).content([&] {
        ui.text("release.checklist.title").position(0.0f, 0.0f).size(600.0f, 24.0f)
            .text("检查单").fontSize(t.sizes.fontSizeLarge).lineHeight(24.0f).fontWeight(600).color(t.colors.textPrimary).build();
        ui.text("release.checklist.summary").position(std::max(0.0f, width - 160.0f), 0.0f).size(160.0f, 24.0f)
            .text(std::to_string(done) + "/" + std::to_string(total) + " 完成")
            .fontSize(t.sizes.fontSizeSmall).lineHeight(24.0f).horizontalAlign(eui::HorizontalAlign::Right)
            .verticalAlign(eui::VerticalAlign::Center)
            .color(total && done == total ? t.colors.success : t.colors.textTertiary).build();
        ui.rect("release.checklist.card").position(0.0f, 36.0f).size(width, cardH)
            .color(ui_kit::itemSurface(t)).border(1.0f, t.colors.borderDefault).radius(t.sizes.radiusLarge).build();
        if (items.empty())
            ui.text("release.checklist.empty").position(16.0f, 52.0f).size(std::max(0.0f, width - 32.0f), 40.0f)
                .text("还没有检查项").fontSize(t.sizes.fontSizeBody).lineHeight(40.0f)
                .verticalAlign(eui::VerticalAlign::Center).color(t.colors.textTertiary).build();
        for (int i = 0; i < total; ++i) {
            const std::string base = "release.checklist.item." + std::to_string(i);
            const float rowY = 52.0f + static_cast<float>(i) * 40.0f;
            ReleaseCheckboxOptions c{.checked = items[i].done, .enabled = editable,
                                     .label = items[i].text, .boxSize = 16.0f,
                                     .fontSize = t.sizes.fontSizeBody,
                                     .width = std::max(0.0f, width - 32.0f - actsW),
                                     .height = 40.0f, .inset = 0.0f, .gap = 10.0f};
            drawReleaseCheckboxAt(ui, base + ".check", 16.0f, rowY, c,
                                  [snap = items, i, emit, editable]() {
                                      if (!editable) return;
                                      auto n = snap;
                                      n[i].done = !n[i].done;
                                      emit(n);
                                  }, t);
            if (!editable) continue;
            const float bx = width - 16.0f - actsW;
            const auto move = [snap = items, i, emit](int d) {
                auto n = snap;
                if (moveChecklistItem(n, i, d)) emit(n);
            };
            iconBtn(base + ".up", "↑", bx, rowY + 4.0f,
                    i == 0 ? t.colors.textDisabled : t.colors.textSecondary, [move] { move(-1); });
            iconBtn(base + ".down", "↓", bx + 36.0f, rowY + 4.0f,
                    i + 1 >= total ? t.colors.textDisabled : t.colors.textSecondary, [move] { move(1); });
            iconBtn(base + ".del", "✕", bx + 72.0f, rowY + 4.0f, t.colors.errorText,
                    [snap = items, i, emit] {
                        auto n = snap;
                        n.erase(n.begin() + i);
                        emit(n);
                    });
        }
        if (!editable) return;
        const float inputY = 52.0f + static_cast<float>(total) * 40.0f + 8.0f;
        components::input(ui, "release.checklist.input").position(16.0f, inputY)
            .size(std::max(0.0f, width - 112.0f), 44.0f).value(draft)
            .placeholder("新增检查项…").fontSize(t.sizes.fontSizeBody).theme(tokens)
            .onChange([&draft](const std::string& v) { draft = v; }).onEnter(append).build();
        ui_kit::ButtonOptions addOpt;
        addOpt.onClick = append;
        ui_kit::button(ui, "release.checklist.add", "添加", ui_kit::ButtonLevel::Primary,
                       width - 88.0f, inputY, 72.0f, 44.0f, t, addOpt);
    }).build();
}

}  // namespace module::release
