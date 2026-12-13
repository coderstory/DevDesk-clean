// Todo 浮层区绘制 + 提交：6 个对话框 + 右键菜单 + datepicker。
// 每个对话框的「表单字段 → 提交」与其绘制紧邻定义（入参 DialogSet/DialogHost）。
#include "todo_dialogs.h"

#include "todo_ui_common.h"

#include <core/component_theme.h>
#include <core/router.h>
#include <core/str_util.h>
#include <core/theme.h>
#include <core/ui_geometry.h>
#include <core/platform_info.h>
#include <ui_kit/dialog_form.h>
#include <ui_kit/dialog_shell.h>
#include <ui_kit/metrics.h>

#include <components/button.h>
#include <components/contextmenu.h>
#include <components/datepicker.h>
#include <components/dialog.h>
#include <components/input.h>
#include <components/scrollview.h>
#include <components/stepper.h>

#include <ctime>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace module::todo::ui {

namespace {

// —— UAT5 弹窗重设计共用小件（视觉基准 = 用户拍板的 demo
// task-new-dialog-redesign.html，尺寸/圆角/色值照抄；调用方仅限本 TU 的三个弹窗）——

// 弹性宽契约（用户口述定案）：demo 里的 px 是最小档；实际宽 = 按窗口比例放缩
// ——窗口的一半（clamp 下限 = demo 最小宽，无上限；窄于最小档不缩）。行/列/
// textarea 由此按 innerW / 双列各半 比例分宽。
float elasticDialogW(float screenW, float demoMinW) {
    return std::max(demoMinW, screenW * 0.5f);
}

// segment 选项钮（demo .seg .op）：未选 = pageBg 底 + dividerPrimary 边 + textPrimary
// 字；选中 = 主绿底 + 白字（主按钮同语言）。iconCode 0 = 无图标（截止档传
// 0xF133 fa-calendar——demo 的 📅，test_module_icons 钉住 .icon 节点）。
// 只读/禁用态 = 调用方传空 onClick
void drawSegOp(eui::Ui& ui, const std::string& id, float x, float y, float w, float h,
               const std::string& label, bool on, const core::theme::Tokens& t,
               std::function<void()> onClick, unsigned iconCode = 0,
               bool disabled = false) {
    auto btn = components::button(ui, id)
        .position(x, y)
        .size(w, h)
        .text(label)
        .fontSize(t.sizes.fontSizeSmall - 1.0f)   // demo .op 12px
        .disabled(disabled);
    if (iconCode != 0) {
        btn.icon(iconCode);
    }
    btn
        .colors(on ? t.colors.primary : t.colors.background,
                on ? t.colors.primaryHover : t.colors.hover,
                on ? t.colors.primaryPressed : t.colors.primarySoftBg)
        .textColor(on ? t.colors.onPrimary : t.colors.textPrimary)
        .radius(t.sizes.radius)   // demo .op border-radius:8px
        .border(1.0f, on ? t.colors.primary : t.colors.borderDefault)
        .onClick(disabled ? std::function<void()>{} : std::move(onClick))
        .build();
}

// 行标签（demo .lbl：12px 灰）
void drawFieldLabel(eui::Ui& ui, const std::string& id, float x, float y, float w,
                    const std::string& text, const core::theme::Tokens& t) {
    ui.text(id)
        .position(x, y)
        .size(w, core::theme::scaled(16.0f))
        .text(text)
        .fontSize(t.sizes.fontSizeSmall - 1.0f)
        .lineHeight(core::theme::scaled(16.0f))
        .color(t.colors.textTertiary)
        .build();
}

// 弹窗内标签 chip（demo .chip.pri：浅绿底 #E8F7EE + 深绿字 #067036 + 绿边；
// 右缘内嵌 × 删除钮——整枚是一枚胶囊）。宽 = 文字估宽 + × 槽（22 钮 + 2 缝）。
void drawDialogChip(eui::Ui& ui, const std::string& id, float x, float y,
                    const core::theme::Tokens& t, const std::string& text,
                    std::function<void()> onRemove) {
    const float textW = chipWidth(text);
    const float w = textW + 24.0f;
    const float h = 28.0f;
    const eui::Color bg = eui::mixColor(t.colors.surface,
                                        t.colors.primary, 0.12f);
    const eui::Color border = eui::mixColor(t.colors.surface,
                                            t.colors.primary, 0.24f);
    ui.rect(id + ".bg")
        .position(x, y)
        .size(w, h)
        .color(bg)
        .radius(t.sizes.radiusPill)
        .border(1.0f, border)
        .build();
    ui.text(id + ".text")
        .position(x, y)
        .size(textW, h)
        .text(text)
        .fontSize(t.sizes.fontSizeSmall - 1.0f)
        .lineHeight(h)
        .horizontalAlign(eui::HorizontalAlign::Center)
        .verticalAlign(eui::VerticalAlign::Center)
        .color(t.colors.primaryText)
        .build();
    components::button(ui, id + ".x")
        .position(x + textW + 2.0f, y + 3.0f)
        .size(22.0f, 22.0f)
        .text("×")
        .fontSize(t.sizes.fontSizeSmall)
        .colors(t.colors.surface, t.colors.hover,
                t.colors.primarySoftBg)
        .textColor(t.colors.primaryText)
        .radius(t.sizes.radiusSmall)
        .onClick(std::move(onRemove))
        .build();
}

// 弹窗底部按钮对（demo .btn：高 34 / 圆角 8，右对齐自然宽；取消 = 浅灰描边钮，
// 确认 = 微信绿主钮）。h = 弹窗高
void drawDialogFooterButtons(eui::Ui& ui, const std::string& idBase, float w, float h,
                             const std::string& confirmLabel,
                             std::function<void()> onCancel,
                             std::function<void()> onConfirm,
                             const core::theme::Tokens& t) {
    const float bw = 96.0f;
    const float bh = 34.0f;
    const float y = h - 58.0f;
    components::button(ui, idBase + ".cancel")
        .position(w - ui_kit::kDialogBodyInsetX - bw * 2.0f - 8.0f, y)
        .size(bw, bh)
        .text("取消")
        .fontSize(t.sizes.fontSizeSmall)
        .colors(t.colors.background, t.colors.hover,
                t.colors.primarySoftBg)
        .textColor(t.colors.textPrimary)
        .radius(t.sizes.radius)
        .border(1.0f, t.colors.borderDefault)
        .onClick(std::move(onCancel))
        .build();
    components::button(ui, idBase + ".confirm")
        .position(w - ui_kit::kDialogBodyInsetX - bw, y)
        .size(bw, bh)
        .text(confirmLabel)
        .fontSize(t.sizes.fontSizeSmall)
        .colors(t.colors.primary, t.colors.primaryHover,
                t.colors.primaryPressed)
        .textColor(t.colors.onPrimary)
        .radius(t.sizes.radius)
        .onClick(std::move(onConfirm))
        .build();
}

// 优先级 segment 短文案（demo：无/低/中/高——不带看板卡 priorityLabel 的 ● 前缀）
const char* prioritySegLabel(Priority p) {
    switch (p) {
        case Priority::None: return "无";
        case Priority::Low: return "低";
        case Priority::Medium: return "中";
        case Priority::High: return "高";
    }
    return "?";
}
// 周期 segment 短文案（need557 三选）
const char* periodSegLabel(Period p) {
    switch (p) {
        case Period::None: return "无";
        case Period::Weekly: return "每周";
        case Period::Monthly: return "每月";
    }
    return "?";
}

// 今天/明天的本地日历日 epoch（供截止快选；day 溢出由 mktime 归一）
int64_t dayShiftEpoch(int dayOffset) {
    std::tm tmv{};
    const std::time_t now = std::time(nullptr);
    core::time::localTime(now, &tmv);
    return ymdToEpoch(tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday + dayOffset);
}

} // namespace

// B-6：草稿判定 = 任意字段有值（含未回车的标签输入）。列归属不算草稿。
bool NewTaskDialog::hasDraft() const {
    return !title.empty() || !description.empty() || priority != Priority::None ||
           dueAt.has_value() || period != Period::None || !tags.empty() ||
           !tagInput.empty();
}

// 遮罩/Esc 共用的关闭守卫：第一次只警告不关（状态条），第二次才真关。
// 「取消」按钮走显式放弃（不看守卫），保证按钮文案与行为一致。
bool NewTaskDialog::requestClose(PopupStack& popups, const DialogHost& host) {
    if (hasDraft() && !discardArmed) {
        discardArmed = true;
        if (host.warn) {
            host.warn("有未保存内容：再点一次遮罩/Esc 放弃，或点「取消」");
        }
        return false;
    }
    discardArmed = false;
    popups.close(Popup::NewTask);
    return true;
}

// 提交失败（空标题/服务错误）→ 弹窗内嵌红字、弹窗不关；成功 → 关窗。
// 方案 A 富创建：描述/优先级/截止随标题一次落库（NewTaskAttributes），标签建成
// 后由模块侧补一次 update（见 DialogHost::createTask 注释）。
void NewTaskDialog::submit(PopupStack& popups, const DialogHost& host) {
    const int64_t col = columnId;
    const std::string text = title;
    NewTaskAttributes attrs;
    if (!description.empty()) attrs.description = description;
    attrs.priority = priority;
    attrs.dueAt = dueAt;
    attrs.period = period;
    attrs.periodAnchor = periodAnchor;   // need558 二级锚点随周期落库
    const std::string err = host.createTask(col, text, attrs, tags);
    if (!err.empty()) {
        error = err;
        return;
    }
    popups.close(Popup::NewTask);
}

// 方案 A 富创建（UAT5 重设计，demo 最小档 640×470；need557 加周期行 → 最小档 640×510）：
// 标题大输入（回车直接创建）→ 描述可选 → 优先级|截止 双列 segment → 周期（截止列下）→
// 标签行 → 底部 hint + 取消|创建。元素 id 沿用旧契约（input/confirm/cancel/error），新字段
// 用 .desc / .prio.N / .due.N / .period.N / .tag.* 后缀。
void drawNewTaskDialog(eui::Ui& ui, const eui::Screen& screen,
                       const core::theme::Tokens& t, DialogSet& d,
                       const DialogHost& host) {
    const auto themeTokens = core::theme::componentTokensWeChat(t);
    const float w = elasticDialogW(screen.width, 640.0f);
    // 高随可用视口收：最小窗 640 下 550 会被 dialog 组件夹到「视口−48」，
    // 内容 y 是绝对值不随夹高滚动 → 底部按钮带被顶出内容。
    const float anchorShift = (d.newTask.period != Period::None) ? 40.0f : 0.0f;
    const float availH = std::max(0.0f, screen.height - themeTokens.metrics.spacing.overlay);
    const float h = std::min(510.0f + anchorShift, availH);
    const float innerW = w - ui_kit::kDialogBodyInsetX;   // 弹性：随窗口放缩
    const float x0 = ui_kit::kDialogInsetX;

    // 关闭态也常驻构建（EUI 内建 0.16s 收起过渡依赖节点存在；test_ui_modern 钉住）
    components::dialog(ui, "todo.dialog.newtask")
        .open(d.popups.isOpen(Popup::NewTask))
        .screen(screen.width, screen.height)
        .size(w, h)
        .theme(themeTokens)
        .zIndex(d.popups.zOf(Popup::NewTask))
        .onOpenChange([&d, &host](bool v) {
            if (!v) d.newTask.requestClose(d.popups, host);
        })
        .content([&] {
            ui_kit::drawDialogTitle(ui, "todo.dialog.newtask.title", w, "新建任务",
                                    ui_kit::kDialogTitleFontSize, t.colors.textPrimary,
                                    {.y = 16.0f, .height = 28.0f, .lineHeight = 28.0f});

            std::string colName = "?";
            for (const auto& c : *host.columns) {
                if (c.id == d.newTask.columnId) colName = c.title;
            }
            ui_kit::drawDialogText(ui, "todo.dialog.newtask.col", w,
                                   "将创建在「" + colName + "」列（点右侧列名可换列）",
                                   t.sizes.fontSizeSmall - 1.0f, t.colors.textTertiary,
                                   {.y = 52.0f, .height = 16.0f, .lineHeight = 16.0f});
            // 建到哪一列（B 面「新建无列选择器」）：点标签循环切到下一列
            components::button(ui, "todo.dialog.newtask.colpick")
                .position(w - ui_kit::kDialogBodyInsetX - 64.0f, 50.0f)
                .size(64.0f, 20.0f)
                .text("换列")
                .fontSize(t.sizes.fontSizeSmall - 1.0f)
                .colors(t.colors.background, t.colors.hover,
                        t.colors.primarySoftBg)
                .textColor(t.colors.textTertiary)
                .radius(t.sizes.radiusSmall)
                .border(1.0f, t.colors.borderDefault)
                .onClick([&d, &host] {
                    if (host.columns == nullptr || host.columns->empty()) return;
                    size_t idx = 0;
                    for (size_t i = 0; i < host.columns->size(); ++i) {
                        if ((*host.columns)[i].id == d.newTask.columnId) {
                            idx = i;
                            break;
                        }
                    }
                    d.newTask.columnId =
                        (*host.columns)[(idx + 1) % host.columns->size()].id;
                })
                .build();

            // 标题大输入（demo .titleinput）：回车直接创建
            components::input(ui, "todo.dialog.newtask.input")
                .position(x0, 74.0f)
                .size(innerW, 44.0f)
                .value(d.newTask.title)
                .placeholder("任务标题，回车直接创建")
                .fontSize(t.sizes.fontSizeBody + 1.0f)
                .theme(themeTokens)
                .onChange([&d](const std::string& text) {
                    d.newTask.title = text;
                    d.newTask.error.clear();  // 错误随任一字段变更清除
                })
                .onEnter([&d, &host] { d.newTask.submit(d.popups, host); })
                .onCancel([&d, &host] {
                    // Esc 与遮罩同一守卫：首次有草稿只警告不关
                    d.newTask.requestClose(d.popups, host);
                })
                .build();

            // 描述（可选）textarea
            drawFieldLabel(ui, "todo.dialog.newtask.dlabel", x0, 128.0f, 120.0f,
                           "描述（可选）", t);
            components::input(ui, "todo.dialog.newtask.desc")
                .position(x0, 148.0f)
                .size(innerW, 52.0f)
                .value(d.newTask.description)
                .placeholder("补充说明…")
                .fontSize(t.sizes.fontSizeSmall)
                .multiline(true)
                .theme(themeTokens)
                .onChange([&d](const std::string& text) {
                    d.newTask.description = text;
                    d.newTask.error.clear();
                })
                .build();

            // 优先级 | 截止日期 双列（列宽各半按弹窗宽弹性分）
            const float colGap = 16.0f;
            const float colW = (innerW - colGap) * 0.5f;
            const float col2X = x0 + colW + colGap;
            drawFieldLabel(ui, "todo.dialog.newtask.plabel", x0, 212.0f, 120.0f,
                           "优先级", t);
            drawFieldLabel(ui, "todo.dialog.newtask.duelabel", col2X, 212.0f, 120.0f,
                           "截止日期", t);

            // 优先级 segment 四选（选中 = 绿底白字；「无」即不设优先级）
            const Priority prios[4] = {Priority::None, Priority::Low,
                                       Priority::Medium, Priority::High};
            {
                constexpr float kGap = 6.0f;   // demo .seg gap:6px
                const float opW = (colW - kGap * 3.0f) / 4.0f;
                for (int i = 0; i < 4; ++i) {
                    drawSegOp(ui, "todo.dialog.newtask.prio." + std::to_string(i),
                              x0 + static_cast<float>(i) * (opW + kGap), 232.0f, opW,
                              32.0f, prioritySegLabel(prios[i]),
                              d.newTask.priority == prios[i], t,
                              [&d, p = prios[i]] {
                                  d.newTask.priority = p;
                                  d.newTask.error.clear();
                              });
                }
            }
            // 截止 segment 三选：今天/明天/选择…（选择… = datepicker；再点选中档 = 取消）
            {
                constexpr float kGap = 6.0f;
                const float opW = (colW - kGap * 2.0f) / 3.0f;
                const bool hasDue = d.newTask.dueAt.has_value();
                // need558 互斥：选了周期 → 截止控件禁用（周期优先，截止由 anchor 推算）
                const bool dueDisabled = d.newTask.period != Period::None;
                drawSegOp(ui, "todo.dialog.newtask.due.0",
                          col2X, 232.0f, opW, 32.0f, "今天",
                          hasDue && d.newTask.dueChoice == DueChoice::Today, t,
                          [&d] {
                              d.newTask.error.clear();
                              if (d.newTask.dueAt.has_value() &&
                                  d.newTask.dueChoice == DueChoice::Today) {
                                  d.newTask.dueAt = std::nullopt;   // 再点 = 取消
                              } else {
                                  d.newTask.dueAt = dayShiftEpoch(0);
                                  d.newTask.dueChoice = DueChoice::Today;
                              }
                          },
                          0xF133,   // fa-calendar（demo 📅 今天）
                          dueDisabled);
                drawSegOp(ui, "todo.dialog.newtask.due.1",
                          col2X + opW + kGap, 232.0f, opW, 32.0f, "明天",
                          hasDue && d.newTask.dueChoice == DueChoice::Tomorrow, t,
                          [&d] {
                              d.newTask.error.clear();
                              if (d.newTask.dueAt.has_value() &&
                                  d.newTask.dueChoice == DueChoice::Tomorrow) {
                                  d.newTask.dueAt = std::nullopt;
                              } else {
                                  d.newTask.dueAt = dayShiftEpoch(1);
                                  d.newTask.dueChoice = DueChoice::Tomorrow;
                              }
                          },
                          0, dueDisabled);
                const std::string pickLabel =
                    hasDue && d.newTask.dueChoice == DueChoice::Custom
                        ? formatDueWd(d.newTask.dueAt.value())   // 带周几（need557）
                        : "选择…";
                drawSegOp(ui, "todo.dialog.newtask.due.2",
                          col2X + (opW + kGap) * 2.0f, 232.0f, opW, 32.0f, pickLabel,
                          hasDue && d.newTask.dueChoice == DueChoice::Custom, t,
                          [&d] {
                              d.newTask.error.clear();
                              d.datePickOwner = DatePickOwner::NewTask;
                              d.popups.open(Popup::DatePick);
                          },
                          0, dueDisabled);
            }
            // 周期 segment 三选（need557）：无/每周/每月，随截止列下方（周期语义
            // 依附截止日期）；落库走 NewTaskAttributes.period（独立表）。
            // need558 互斥：选周期即清空截止（截止由 anchor 推算首个）；选回「无」恢复。
            drawFieldLabel(ui, "todo.dialog.newtask.periodlabel", col2X, 276.0f,
                           120.0f, "周期", t);
            {
                constexpr float kGap = 6.0f;
                const float opW = (colW - kGap * 2.0f) / 3.0f;
                const Period periods[3] = {Period::None, Period::Weekly,
                                           Period::Monthly};
                for (int i = 0; i < 3; ++i) {
                    drawSegOp(ui, "todo.dialog.newtask.period." + std::to_string(i),
                              col2X + static_cast<float>(i) * (opW + kGap), 296.0f,
                              opW, 32.0f, periodSegLabel(periods[i]),
                              d.newTask.period == periods[i], t,
                              [&d, p = periods[i]] {
                                  d.newTask.error.clear();
                                  d.newTask.period = p;
                                  // 互斥：选周期 → 清空截止；anchor 未设时按今天给默认
                                  //（每周=今天 ISO 周几 / 每月=今天几号）
                                  if (p != Period::None) {
                                      d.newTask.dueAt = std::nullopt;
                                      d.newTask.dueChoice = DueChoice::Today;
                                      if (!periodAnchorValid(
                                              p, d.newTask.periodAnchor)) {
                                          std::tm tmv{};
                                          core::time::localTime(
                                              std::time(nullptr), &tmv);
                                          d.newTask.periodAnchor =
                                              (p == Period::Weekly)
                                                  ? (tmv.tm_wday == 0 ? 7
                                                                      : tmv.tm_wday)
                                                  : tmv.tm_mday;
                                      }
                                  }
                              });
                }
            }
            // 二级锚点行（need558）：选中周期后出现——每周 7 选（周一..周日）/ 每月 1..31
            if (d.newTask.period != Period::None) {
                if (d.newTask.period == Period::Weekly) {
                    constexpr float kGap = 6.0f;
                    const float opW = (colW - kGap * 6.0f) / 7.0f;
                    for (int i = 0; i < 7; ++i) {
                        const int anchor = i + 1;   // ISO 1=周一..7=周日
                        drawSegOp(ui, "todo.dialog.newtask.period.anchor." +
                                          std::to_string(i),
                                  col2X + static_cast<float>(i) * (opW + kGap),
                                  336.0f, opW, 32.0f,
                                  weekdayName(anchor % 7),
                                  d.newTask.periodAnchor == anchor, t,
                                  [&d, anchor] {
                                      d.newTask.periodAnchor = anchor;
                                      d.newTask.error.clear();
                                  });
                    }
                } else {
                    ui.stack("todo.dialog.newtask.period.anchor.month.w")
                        .position(col2X, 336.0f)
                        .size(160.0f, 32.0f)
                        .content([&] {
                            components::stepper(
                                ui, "todo.dialog.newtask.period.anchor.month")
                                .size(160.0f, 32.0f)
                                .theme(themeTokens)
                                .min(1)
                                .max(31)
                                .step(1)
                                .value(d.newTask.periodAnchor)
                                .onChange([&d](long long v) {
                                    d.newTask.periodAnchor =
                                        static_cast<int>(v);
                                    d.newTask.error.clear();
                                })
                                .build();
                        })
                        .build();
                }
            }

            // 标签：已选 chips（单行，放不下截断）+ 添加输入行
            drawFieldLabel(ui, "todo.dialog.newtask.taglabel", x0,
                           344.0f + anchorShift, 120.0f, "标签", t);
            float chipX = x0;
            for (size_t ti = 0; ti < d.newTask.tags.size(); ++ti) {
                const float cw = chipWidth(d.newTask.tags[ti]) + 24.0f;
                if (chipX + cw > w - x0) break;   // 单行不换行，放不下即截断
                const std::string cid =
                    "todo.dialog.newtask.tag." + std::to_string(ti);
                drawDialogChip(ui, cid, chipX, 364.0f + anchorShift, t,
                               d.newTask.tags[ti],
                               [&d, ti] {
                                   if (ti < d.newTask.tags.size()) {
                                       d.newTask.tags.erase(d.newTask.tags.begin() +
                                                            static_cast<long>(ti));
                                   }
                               });
                chipX += cw + 8.0f;
            }
            const float tagInputY =
                d.newTask.tags.empty() ? 364.0f + anchorShift
                                       : 400.0f + anchorShift;
            components::input(ui, "todo.dialog.newtask.tag.input")
                .position(x0, tagInputY)
                .size(innerW, 34.0f)
                .value(d.newTask.tagInput)
                .placeholder("+ 添加标签，回车添加")
                .fontSize(t.sizes.fontSizeSmall)
                .theme(themeTokens)
                .onChange([&d](const std::string& text) {
                    d.newTask.tagInput = text;
                    d.newTask.error.clear();
                })
                .onEnter([&d] { d.newTask.addTag(); })
                .onCancel([&d] { d.newTask.tagInput.clear(); })
                .build();

            // 内嵌红字错误行（校验/创建失败就地可见，弹窗不关）；位置随锚点行，
            // 并随「高随视口收」下沉——钉死 444 会在最小窗把红字顶出按钮带之上
            ui_kit::drawDialogText(ui, "todo.dialog.newtask.error", w, d.newTask.error,
                                   t.sizes.fontSizeSmall, t.colors.errorText,
                                   {.y = std::min(444.0f + anchorShift, h - 88.0f),
                                    .height = 16.0f, .lineHeight = 16.0f,
                                    .skipIfEmpty = true});
            // C-13：快捷键提示（与页头 tooltip 同源口径）
            ui_kit::drawDialogText(
                ui, "todo.dialog.newtask.shortcuts", w,
                "快捷键：" + ::core::platform_info::shortcutModifierLabel() +
                    "N 新建任务｜" + ::core::platform_info::shortcutModifierLabel() +
                    "D 完成｜" + ::core::platform_info::shortcutModifierLabel() +
                    "[ / ] 移列｜" + ::core::platform_info::shortcutModifierLabel() +
                    "↑ / ↓ 移动",
                t.sizes.fontSizeSmall - 2.0f, t.colors.textTertiary,
                {.y = h - 24.0f, .height = 14.0f, .lineHeight = 14.0f});

            // 底部：hint 左 + 取消|创建 右（demo .dlgf）
            ui_kit::drawDialogText(
                ui, "todo.dialog.newtask.hint", w, "创建后可在详情里继续编辑",
                t.sizes.fontSizeSmall - 2.0f, t.colors.textTertiary,
                {.y = h - 70.0f, .height = 16.0f, .lineHeight = 16.0f});
            drawDialogFooterButtons(ui, "todo.dialog.newtask", w, h, "创建",
                                    [&d] {
                                        // 取消 = 显式放弃草稿（不受守卫；文案与行为一致）
                                        d.newTask.discardArmed = false;
                                        d.popups.close(Popup::NewTask);
                                    },
                                    [&d, &host] { d.newTask.submit(d.popups, host); },
                                    t);
        })
        .build();
}

// 右键菜单。菜单项点击分发（onContextSelectPath）留在模块：编排各弹窗打开与写操作，非菜单自身状态
void drawContextMenu(eui::Ui& ui, const eui::Screen& screen,
                     const core::theme::Tokens& t, DialogSet& d,
                     const DialogHost& host,
                     const std::map<int64_t, float>& columnScrolls) {
    const auto themeTokens = core::theme::componentTokensWeChat(t);
    // 列右键菜单入口已随固定四列删除，此处只构建任务菜单
    if (d.ctx.taskId == 0) return;
    std::vector<components::ContextMenuItem> items;
    // 显示序 → 模块 onContextSelect 契约索引（0/1/2/3+i/删除末项）。归档卡隐藏
    // 上移/下移后显示序与契约序错位，必须经此表映射，不能把显示下标直传模块。
    std::vector<int> actions;
    {
        const Task* self = findTask(*host.tasks, d.ctx.taskId);
        if (self == nullptr) return;
        const Column* selfCol = findColumn(*host.columns, self->columnId);
        // 归档列只读排序（archived_at DESC）：上移/下移写 position 无效，模块会报
        // 「不支持手动移动」→ 菜单层直接不显示无效项，与详情只读态对称
        const bool archived = selfCol != nullptr && selfCol->kind == "archive";
        items.push_back({archived ? "查看" : "编辑"});
        actions.push_back(0);
        if (!archived) {
            items.push_back({"上移"});
            actions.push_back(1);
            items.push_back({"下移"});
            actions.push_back(2);
        }
        int moveCode = 3;
        for (const auto& c : *host.columns) {
            if (c.id == self->columnId) continue;
            items.push_back({"移动到「" + c.title + "」"});
            actions.push_back(moveCode++);
        }
        items.push_back({"删除"});
        actions.push_back(moveCode);   // = 3 + 其他列数（模块 deleteIndex 同式）
    }

    const BoardGeom g = boardGeom(t);
    // 锚点统一经 core::menuAnchorForPointer：x 取列中芯、y 取卡片视觉底（未滚几何），滚动偏移经 scrollOffsetY 叠加
    const float x = d.ctx.anchorX;
    const float scrollY = d.ctx.cardIndex >= 0
        ? columnScrollOffset(*host.columns, columnScrolls,
                             static_cast<size_t>(d.ctx.columnIndex))
        : 0.0f;
    const float y = d.ctx.cardIndex >= 0
        ? cardTop(g, d.ctx.cardIndex) + kCardHeight + 4.0f
        : g.boardTop + 4.0f;
    const ::core::Router* router = ::core::appRouter();
    const core::MenuAnchor anchor = core::menuAnchorForPointer(
        x + (router ? router->pageOriginX() : 0.0f), y,
        router ? router->pageOriginX() : 0.0f, scrollY, 1.0f);

    components::contextMenu(ui, "todo.ctx")
        .open(d.popups.isOpen(Popup::Ctx))
        .screen(screen.width, screen.height)
        .position(anchor.x, anchor.y)
        .autoWidth()
        .items(std::move(items))
        .theme(themeTokens)
        .zIndex(d.popups.zOf(Popup::Ctx))
        .onSelectPath([&host, actions = std::move(actions)](
                          const std::vector<int>& path) {
            if (path.empty() || !host.contextSelectPath) return;
            const int shownIdx = path.front();
            if (shownIdx < 0 ||
                shownIdx >= static_cast<int>(actions.size())) {
                return;
            }
            host.contextSelectPath(
                {actions[static_cast<size_t>(shownIdx)]});
        })
        .onOpenChange([&d](bool v) { d.popups.setOpen(Popup::Ctx, v); })
        .build();
}

// 删除任务确认弹窗提交：确认后才关详情弹窗（取消路径不关，回到弹窗）
void ConfirmDeleteDialog::confirm(DialogSet& d, const DialogHost& host) {
    const int64_t id = taskId;
    d.popups.close(Popup::Confirm);
    taskId = 0;
    // 详情弹窗发起的删除：确认后才关详情（取消路径不关，回到弹窗）
    d.popups.close(Popup::Detail);
    d.detail.discardArmed = false;
    host.deleteTask(id);
}

void drawConfirmDeleteDialog(eui::Ui& ui, const eui::Screen& screen,
                             const core::theme::Tokens& t, DialogSet& d,
                             const DialogHost& host) {
    const auto themeTokens = core::theme::componentTokensWeChat(t);
    const std::string title = "删除任务";
    const std::string body = "将删除任务「" + d.confirm.taskTitle + "」，不可恢复。";

    // need156：迁标准弹窗壳（头区分隔线 + 底区细线 + 右锚按钮对）；危险主钮走
    // dangerConfirm（原 DialogButtonStyle::DangerThemed）。
    // need531：内容驱动高（原定高 240）：正文 40 + 动作下拉行到 y+66 高 16 = 82。
    ui_kit::DialogShellSpec shell;
    shell.id = "todo.dialog.delcol";
    shell.width = ui_kit::DialogWidth::Standard;
    shell.contentHeightProvider = ui_kit::dialogAutoHeight(82.0f);
    shell.open = d.popups.isOpen(Popup::Confirm);
    // 从详情发起的删除确认叠在详情之上（z 由打开顺序给出）
    shell.zIndex = d.popups.zOf(Popup::Confirm);
    shell.title = title;
    shell.cancel = {"取消", [&d] { d.popups.close(Popup::Confirm); }};
    shell.confirm = {"删除", [&d, &host] { d.confirm.confirm(d, host); }};
    shell.dangerConfirm = true;
    shell.onOpenChange = [&d](bool v) { d.popups.setOpen(Popup::Confirm, v); };

    ui_kit::drawDialogShell(ui, screen, shell, t, themeTokens,
                            [&](const ui_kit::DialogContentArea& area) {
        // drawDialogText 的 dialogWidth 口径 = 文本宽 + 48（旧「宽 = 传参 − 48」）
        ui_kit::drawDialogText(ui, "todo.dialog.delcol.body",
                               area.w + ui_kit::kDialogBodyInsetX, body,
                               t.sizes.fontSizeBody - 1.0f, t.colors.textSecondary,
                               {.x = area.x, .y = area.y, .height = 40.0f,
                                .lineHeight = 20.0f});
    });
}

// 截止日期选择（datepicker 滚轮，可选任意日期）。锚点/写回按 datePickOwner 路由
//（详情「选择日期…」与新建「选择…」两个入口）。
// 「默认当天」机制（UAT5，不动 EUI-NEO 组件、只动本包装层）：
// ① 组件滚轮草稿只在「未激活」时才吃 .date() 提交值（syncDraft 守卫），而本层关闭态
//   根本不建组件 → 草稿 active 恒 true、第二次打开滚轮停在上一次位置而非本卡锚点。
//   → 每个打开会话首帧 releaseStateScope 放掉旧草稿，滚轮按锚点（有 due 用 due、
//   无 due 用当天）重新初始化。
// ② 组件「确定」只在「滚轮草稿 ≠ 提交值」时回调 onChange——首帧喂锚点后直接确定
//   永远不回调（无 due 的卡就此设不上「今天」）。→ 首帧喂锚点，后续帧喂 1900 哨兵
//   提交值（滚轮草稿在打开期间不被 syncDraft 重置，哨兵不进显示），使「打开不滚
//   直接确定」也回调 onChange(滚轮当前值)=当天/原值。
// ③ 确认路径帧无关（UAT6 真机实锤）：真机是事件驱动循环，无输入不合成帧——
//   「打开→不动→确定」只合成得到首帧（锚点），哨兵提交值等不到帧，组件判
//   「草稿==提交值」不回调 onChange，截止日期设不上（无头测试泵了帧所以绿）。
//   → done 钩子兜底：本次会话组件没回调过 onChange（= 用户没动过滚轮）时，
//   确认直接提交锚点——有 due 维持原值；无 due = 今天（确认时点取系统日期，
//   不依赖任何 compose 帧）。首帧视觉锚定保留，但赋值一律走 ③ 的系统时钟，
//   不取首帧喂的锚点值。
// 帧计数在「关闭态每帧」归零——Esc/确定/遮罩/任何 popups.close 路径全覆盖。
void drawDatePicker(eui::Ui& ui, const eui::Screen& screen,
                    const core::theme::Tokens& t, DialogSet& d,
                    const DialogHost& host) {
    (void)host;
    if (!d.popups.isOpen(Popup::DatePick)) {
        d.datePickDrawn = 0;
        return;
    }
    const auto themeTokens = core::theme::componentTokensWeChat(t);
    // 锚点与确定写回按归属弹窗路由（详情/新建可同时在栈上，见 DatePickOwner）
    const bool forNewTask = d.datePickOwner == DatePickOwner::NewTask;
    const std::optional<int64_t> ownerDue =
        forNewTask ? d.newTask.dueAt : d.detail.dueAt;
    int year = 0, month = 0, day = 0;
    if (!epochToYmd(ownerDue.value_or(0), year, month, day)) {
        epochToYmd(static_cast<int64_t>(std::time(nullptr)), year, month, day);
    }
    const bool firstFrame = d.datePickDrawn == 0;
    ++d.datePickDrawn;
    // 「本次会话组件是否已回调 onChange」：放 ui.state（帧间存活；新会话首帧归零）。
    // done 钩子据此判断「用户没动过滚轮」（哨兵机制在真机等不到帧，见 ③）。
    bool& confirmed = ui.state<bool>("todo.datepicker.confirmed");
    if (firstFrame) {
        ui.releaseStateScope("todo.datepicker.draft");
        confirmed = false;
    } else {
        year = 1900;   // 哨兵提交值：合法日期（.date() clamp 不炸）且真实任务
        month = 1;     // 永远选不到 1900-01-01 →「确定」必回调 onChange
        day = 1;
    }
    components::datePicker(ui, "todo.datepicker")
        .open(true)
        .screen(screen.width, screen.height)
        .size(380.0f, 260.0f)
        .date(year, month, day)
        .theme(themeTokens)
        .zIndex(d.popups.zOf(Popup::DatePick))  // 由打开顺序给出
        .onChange([&d, forNewTask, &confirmed](int yy, int mm, int dd) {
            confirmed = true;   // 组件回调过 = 有真实赋值，done 钩子不再兜底
            const int64_t epoch = ymdToEpoch(yy, mm, dd);
            if (forNewTask) {
                d.newTask.dueAt = epoch;
                d.newTask.dueChoice = DueChoice::Custom;
            } else {
                d.detail.dueAt = epoch;
            }
        })
        .onOpenChange([&d](bool v) { d.popups.setOpen(Popup::DatePick, v); })
        .build();
    // ③ done 钩子：组件原 onClick 只在「草稿 ≠ 提交值」时回调 onChange 并关面板；
    // 零交互时（真机等不到哨兵帧）不回调 → 本层兜底提交锚点（帧无关）。
    // 原回调先行（含关面板），再按 confirmed 决定是否补写。
    if (core::dsl::Element* doneEl = ui.find("todo.datepicker.done.bg");
        doneEl != nullptr && doneEl->onClick) {
        auto original = doneEl->onClick;
        doneEl->onClick = [&d, forNewTask, &confirmed, ownerDue,
                           original]() {
            original();
            if (confirmed) return;
            // 没动过滚轮 = 提交「今天」；已有 due 的卡维持原值（滚轮所见即所得）。
            // 无 due 时取确认时点的系统日期（dayShiftEpoch(0)），不依赖 compose 帧。
            const int64_t fallback = ownerDue.value_or(dayShiftEpoch(0));
            if (forNewTask) {
                d.newTask.dueAt = fallback;
                d.newTask.dueChoice = DueChoice::Custom;   // 与 onChange 同语义
            } else {
                d.detail.dueAt = fallback;
            }
        };
    }
}

// 逾期任务弹窗。数据源 listOverdue()（模块打开时刷新）；行点击 = 关本弹窗 + 开详情
void drawOverdueDialog(eui::Ui& ui, const eui::Screen& screen,
                       const core::theme::Tokens& t, DialogSet& d,
                       const DialogHost& host) {
    const auto themeTokens = core::theme::componentTokensWeChat(t);
    const float rowH = 44.0f;
    constexpr float kMaxDialogH = 552.0f;     // UAT6 弹窗收口：bodyH=600→avail≈552
    // need156 壳几何：内容区净高 = h−158；提示行 16 + 隙 8 后逐行 44。
    // B-2：不再按 8 行截断——全部行装进内容区 scrollView（封顶高内滚动可达），
    // 请求高 = 182 + min(全部行高, 封顶剩余)；小窗由壳夹高后行区按 area.h 收。
    const size_t n = d.overdue.tasks.size();
    const float naturalRowsH = rowH * static_cast<float>(n);
    const float desiredViewportH = std::min(naturalRowsH, kMaxDialogH - 182.0f);
    const float h = 182.0f + desiredViewportH;

    // need156：迁标准弹窗壳。旧版无按钮（行点击跳详情 / 遮罩 / Esc 关），壳两槽留空。
    // 警告三角与 errorText 标题色经壳 titleIcon/titleColor 承接（need156 批B收尾）。
    ui_kit::DialogShellSpec shell;
    shell.id = "todo.dialog.overdue";
    shell.width = ui_kit::DialogWidth::Wide;
    shell.height = h;
    shell.open = d.popups.isOpen(Popup::Overdue);
    shell.zIndex = d.popups.zOf(Popup::Overdue);
    shell.title = "逾期任务（" + std::to_string(d.overdue.tasks.size()) + "）";
    shell.titleIcon = 0xF071;  // fa-triangle-exclamation
    shell.titleColor = t.colors.errorText;
    shell.onOpenChange = [&d](bool v) { d.popups.setOpen(Popup::Overdue, v); };

    ui_kit::drawDialogShell(ui, screen, shell, t, themeTokens,
                            [&](const ui_kit::DialogContentArea& area) {
            // 行区高按壳夹后的内容区算（小窗 640 时不伸进底呼吸隙）
            const float viewportH =
                std::max(0.0f, std::min(naturalRowsH, area.h - 24.0f));
            ui_kit::drawDialogText(ui, "todo.dialog.overdue.hint",
                                   area.w + ui_kit::kDialogBodyInsetX,
                                   "任务名 · 所属列 · 截止 · 逾期天数，点击行跳转详情",
                                   t.sizes.fontSizeSmall - 2.0f, t.colors.textTertiary,
                                   {.x = area.x, .y = area.y, .height = 16.0f,
                                    .lineHeight = 16.0f});
            if (n == 0 || viewportH <= 0.0f) return;

            const int64_t now = static_cast<int64_t>(std::time(nullptr));
            // 测量缓存键：行数（行高定长，内容高只随行数变）
            const std::string scrollKey =
                "todo.dialog.overdue.scroll.n" + std::to_string(n);
            // 行 stack 直接进 scroll content（同 docpick 可用写法；不套 column，
            // 否则行元素不进 UI 树，ui.find 找不到 row.N）
            components::scrollView(ui, "todo.dialog.overdue.scroll")
                .position(area.x, area.y + 24.0f)
                .size(area.w, viewportH)
                .theme(themeTokens)
                .contentKey(scrollKey)
                .content([&](eui::Ui& inner, float cw, float) {
                    // C-10 列宽：右缘 逾期天 72（三位数不溢出）+ 截止 64 +
                    // 列名 120，另留 8 缝；标题吃剩余宽并 Ellipsis
                    constexpr float kDaysW = 72.0f;
                    constexpr float kDueW = 64.0f;
                    constexpr float kColW = 120.0f;
                    constexpr float kGap = 8.0f;
                    constexpr float kPadL = 12.0f;
                    const float daysX = cw - kDaysW;
                    const float dueX = daysX - kGap - kDueW;
                    const float colX = dueX - kGap - kColW;
                    const float titleW = std::max(0.0f, colX - kPadL - kGap);
                    for (size_t i = 0; i < n; ++i) {
                        const Task& task = d.overdue.tasks[i];
                        inner.stack("todo.dialog.overdue.roww." + std::to_string(i))
                            .size(cw, rowH)
                            .content([&] {
                                const std::string rowId =
                                    "todo.dialog.overdue.row." + std::to_string(i);
                                const Column* col =
                                    findColumn(*host.columns, task.columnId);
                                inner.rect(rowId)
                                    .position(0.0f, 0.0f)
                                    .size(cw, rowH - 6.0f)
                                    .states(t.colors.hover, t.colors.hover,
                                            t.colors.primarySoftBg)
                                    .radius(t.sizes.radius)
                                    .onClick([&d, &host, taskId = task.id] {
                                        d.popups.close(Popup::Overdue);
                                        if (const Task* found =
                                                findTask(*host.tasks, taskId)) {
                                            host.openDetail(*found);
                                        }
                                    })
                                    .build();
                                inner.text(rowId + ".title")
                                    .position(kPadL, 10.0f)
                                    .size(titleW, core::theme::scaled(20.0f))
                                    .text(task.title)
                                    .fontSize(t.sizes.fontSizeSmall)
                                    .lineHeight(core::theme::scaled(20.0f))
                                    .fontWeight(600)
                                    // 省略号三件套：长任务名截断，不压右侧三列
                                    .maxWidth(titleW)
                                    .overflow(core::TextOverflow::Ellipsis)
                                    .color(t.colors.textPrimary)
                                    .build();
                                inner.text(rowId + ".col")
                                    .position(colX, 10.0f)
                                    .size(kColW, core::theme::scaled(20.0f))
                                    .text(col != nullptr ? col->title : "?")
                                    .fontSize(t.sizes.fontSizeSmall)
                                    .lineHeight(core::theme::scaled(20.0f))
                                    .maxWidth(kColW)
                                    .overflow(core::TextOverflow::Ellipsis)
                                    .color(t.colors.textSecondary)
                                    .build();
                                inner.text(rowId + ".due")
                                    .position(dueX, 10.0f)
                                    .size(kDueW, core::theme::scaled(20.0f))
                                    .text(task.dueAt.has_value()
                                              ? formatDueWd(task.dueAt.value())   // 带周几（need557）
                                              : "-")
                                    .fontSize(t.sizes.fontSizeSmall)
                                    .lineHeight(core::theme::scaled(20.0f))
                                    .maxWidth(kDueW)
                                    .overflow(core::TextOverflow::Ellipsis)
                                    .color(t.colors.textSecondary)
                                    .build();
                                inner.text(rowId + ".days")
                                    .position(daysX, 10.0f)
                                    .size(kDaysW, core::theme::scaled(20.0f))
                                    // 入选按秒级，日历日差可能为 0（1 秒前到期）
                                    // → 行文案至少 1 天；三位数天 Ellipsis 兜底
                                    .text("逾期" +
                                          std::to_string(std::max(
                                              1, overdueDays(
                                                     task.dueAt.value_or(0), now))) +
                                          "天")
                                    .fontSize(t.sizes.fontSizeSmall)
                                    .lineHeight(core::theme::scaled(20.0f))
                                    .maxWidth(kDaysW)
                                    .overflow(core::TextOverflow::Ellipsis)
                                    .color(t.colors.errorText)
                                    .build();
                            })
                            .build();
                    }
                })
                .build();
    });
}

void DetailDialog::reset(const Task& task) {
    taskId = task.id;
    title = task.title;  // 不装载列（详情内无「移动到」）
    description = task.description.value_or("");
    priority = task.priority;
    // need558 互斥：有周期时截止控件禁用并清空（截止由 anchor 推算，读侧板卡照常显示）
    dueAt = task.period != Period::None ? std::nullopt : task.dueAt;
    period = task.period;   // need557 周期档位
    periodAnchor = task.periodAnchor;   // need558 二级锚点载入
    completed = task.completedAt.has_value();
    tags = task.tags;
    tagInput.clear();
    docPath = task.docPath;
    // docTitle 不落库：打开时按路径回落显示（选择/再选时由选择器写入）
    docTitle = task.docPath;
    discardArmed = false;
}

// 表单与库中任务是否有差异（backdrop 关闭守卫用）；任务不在内存时按不脏处理
bool DetailDialog::dirty(const std::vector<Task>& tasks) const {
    const Task* orig = findTask(tasks, taskId);
    if (orig == nullptr) return false;
    return orig->title != title ||
           orig->description.value_or("") != description ||
           orig->priority != priority ||
           // 有周期时截止由 anchor 推算（表单互斥清空了 dueAt），不比 dueAt
           (period == Period::None && orig->dueAt != dueAt) ||
           orig->period != period ||
           orig->periodAnchor != periodAnchor ||
           orig->completedAt.has_value() != completed ||
           orig->tags != tags ||
           orig->docPath != docPath;
}

// 表单字段 → Task（保留原列/position——编辑不改序不切列；completedAt 取当前态）
Task DetailDialog::collect(const std::vector<Task>& tasks) const {
    const Task* orig = findTask(tasks, taskId);
    Task updated;
    updated.id = taskId;
    updated.columnId = orig != nullptr ? orig->columnId : 0;
    updated.title = title;
    if (!description.empty()) {
        updated.description = description;
    }
    updated.priority = priority;
    updated.dueAt = dueAt;
    updated.period = period;   // need557 随全字段落库（service updateTask 同步独立表）
    updated.periodAnchor = periodAnchor;   // need558 二级锚点随全字段落库
    // completed_at 是事实记录：完成态没变就保留原值，不得重写成 now。否则
    // 每次编辑都会把完成时间改成当下（显示错），且下次冷启动逃过自动归档
    //（archiveDoneTasksBeforeToday 判据 = completed_at < 今日零点）。
    const bool wasCompleted = orig != nullptr && orig->completedAt.has_value();
    if (orig != nullptr && wasCompleted == completed) {
        updated.completedAt = orig->completedAt;  // 完成态没变：完成时间是事实，不得重写
    } else {
        updated.completedAt = completed
            ? std::optional<int64_t>(static_cast<int64_t>(std::time(nullptr)))
            : std::nullopt;
    }
    updated.tags = tags;
    updated.docPath = docPath;
    // 保留原 position（硬编码 0 会把任务顶到列首）
    updated.position = orig != nullptr ? orig->position : 0;
    return updated;
}

// 表单原样落库；false = 保存失败（已 setStatus 报错），调用方保持弹窗打开
bool DetailDialog::save(const DialogHost& host) const {
    if (core::str::trimAscii(title).empty()) {
        if (host.warn) host.warn("标题不能为空");
        return false;  // 弹窗保持打开，不改库
    }
    return host.updateTask(collect(*host.tasks));
}

// 详情弹窗关闭统一入口（Esc 兜底与 backdrop 点击共用同一份守卫，避免语义漂移）；false = 被未存改动守卫拦下
bool DetailDialog::requestClose(PopupStack& popups, const DialogHost& host) {
    // 有未存改动时第一次只警告不关，再触发一次才关（dialog 无 dismissable 开关，两击语义是组件能力下的守卫）
    if (dirty(*host.tasks) && !discardArmed) {
        discardArmed = true;
        host.warn("有未保存修改：点「保存」落库，或再点一次遮罩放弃");
        return false;
    }
    discardArmed = false;
    popups.close(Popup::Detail);
    return true;
}

namespace {

// 只读输入框态（B-6）：只读不能只靠空 onChange「丢弃」——要显式 readOnly
// 拦掉粘贴/删除等内建编辑，并把字/底/边框降灰（textTertiary / borderMuted）
components::InputStyle roInputStyle(const components::theme::ThemeColorTokens& tk,
                                    const core::theme::Tokens& t) {
    components::InputStyle s(tk);
    s.text = t.colors.textTertiary;
    s.placeholder = t.colors.textTertiary;
    s.cursor = t.colors.textTertiary;
    s.border = t.colors.borderMuted;
    s.focusBorder = t.colors.borderMuted;
    return s;
}

} // namespace

// 任务详情弹窗重设计（UAT5，demo task-new-dialog-redesign.html 详情面板）：
// 删除/标记完成上移头部（危险操作与保存分离）；标题/描述直接可编辑；
// 优先级|截止 segment 双列（与新建弹窗同一语言）；标签 = 可删 chips + 添加输入；
// 底部只留 取消|保存。元素 id 沿用旧契约（input.title / prio.N / due.pick / due.clear /
// tag.N / delete / toggle / save / close——无头用例按 id 定位与触发）。
//
// UAT6 框底钉定（真机 1000×640 偶发「取消/保存出框」根治）：根因是
// components::dialog 内建把 panel 尺寸 clamp 到「窗口 − overlay(48)」，而内容子节点
// 此前按未 clamp 的请求尺寸（高 600 / 弹性宽）定位，且 panel stack 不裁剪——窗口
// 逻辑高被 DPI 缩放/小窗压小后实际 frame < 600，按 600 定位的按钮落在 frame 外。
// 修法：① w/h 在此先按组件同式 clamp，子布局全部按 clamp 后的「实际 frame 尺寸」走；
// ② 取消/保存钉 frame 底固定偏移（frame 底 − 18 − 按钮高），与内容高度彻底解耦；
// ③ 标题/描述/优先级|截止/标签装进限高滚动容器（frame 高 − 头部 − 按钮带 − 缝），
//    chips 多行换行（替掉旧单行截断）、任意内容形态超高都由本区滚动兜底。
void drawDetailDialog(eui::Ui& ui, const eui::Screen& screen,
                      const core::theme::Tokens& t, DialogSet& d,
                      const DialogHost& host) {
    const auto themeTokens = core::theme::componentTokensWeChat(t);
    // 宽：弹性契约 max(640 最小档, 窗口/2)，再夹窗口可用宽（与 components::dialog
    // 内建 clamp 同式同源 metrics.spacing.overlay，组件里再 clamp 一次结果不变）。
    const float w = std::max(0.0f, std::min(elasticDialogW(screen.width, 640.0f),
                                           screen.width -
                                               themeTokens.metrics.spacing.overlay));
    const bool ro = d.detail.readOnly;
    const components::InputStyle roStyle = roInputStyle(themeTokens, t);
    // 关联文档存在性（H31）：只对已关联任务判定；提供方缺回调按存在处理（详情不
    // 灰态）。每帧判定——改名/删除后下一帧即灰。
    const bool docLinked = !d.detail.docPath.empty();
    // 提供方缺失（Markdown 模块被禁用）≠ 文档不存在：灰态文案分别给
    // 「模块未启用」/「文档不存在」——前者文件可能还在，说「不存在」是误导
    //（与选择器入口「需要 Markdown 模块启用」状态提示同口径）。
    const bool sourceMissing =
        docLinked && host.notesSourceAvailable && !host.notesSourceAvailable();
    const bool docMissing =
        docLinked && !sourceMissing && host.docExists &&
        !host.docExists(d.detail.docPath);
    // 完成时间行（done 列卡片）/ 归档时间行（归档列卡片）占同一槽位（互斥：卡片
    // 不可能同时在两列）；有一项即整体下移一档让位。
    const Task* detailTask =
        (host.tasks != nullptr) ? findTask(*host.tasks, d.detail.taskId) : nullptr;
    bool inDoneColumn = false;
    if (detailTask != nullptr && host.columns != nullptr) {
        const Column* col = findColumn(*host.columns, detailTask->columnId);
        inDoneColumn = (col != nullptr && col->kind == "done");
    }
    const bool showMetaLine = ro || inDoneColumn;
    const float offY = showMetaLine ? 18.0f : 0.0f;
    const float x0 = ui_kit::kDialogInsetX;
    // 底部按钮带：贴 frame 底固定偏移（frame 底 − 18 − 按钮高），任何内容高度与
    // 窗口高度下都不越框（UAT6 前随请求高 600 定位，frame 被 clamp 矮后被顶出框）
    constexpr float kFooterLift = 18.0f;   // 按钮底缘 → frame 底
    constexpr float kFooterBtnH = 34.0f;
    constexpr float kFooterBtnW = 96.0f;
    constexpr float kContentGapAboveFooter = 12.0f;   // 内容滚动区底 → 按钮带顶
    const float contentTop = 58.0f + offY;

    // —— frame 高 = 内容驱动（UAT6 真机反馈「底部空白太多」）——
    // 高 = 头部(contentTop) + 实际内容高 + 按钮带(缝+钮+lift)，上限仍钳
    // min(600, 窗−48)：内容少则框矮、按钮带紧跟内容，不再恒 600 一截空尾；
    // 内容多仍钳到上限、由内容区滚动兜底。各块定高 = 下方 stack .size 同源
    //（改块高必须同步两处）。
    constexpr float kBlockTitleH = 54.0f;     // 标题输入 44 + 到描述标签 10 缝
    constexpr float kBlockDescH = 104.0f;     // 标签 16 + 4 缝 + textarea 72 + 12 缝
    constexpr float kBlockPrioH = 64.0f;      // 双列标签 16 + 4 缝 + segment 32 + 12 缝
    constexpr float kBlockPeriodH = 64.0f;    // 周期块（need557）：标签 16 + 4 缝 + segment 32 + 12 缝
    // need558 二级锚点行（48 = 行 32 + 12 缝 + 4 起点缝）：选周期时并入周期块推算高度
    const float anchorRowH = (d.detail.period != Period::None) ? 48.0f : 0.0f;
    constexpr float kBlockTagLabelH = 20.0f;  // 标签行标签 16 + 4 缝
    constexpr float kBlockTagInputH = 34.0f;  // 标签添加输入行（末块无尾缝）
    constexpr float kBlockDocH = 64.0f;       // 关联文档块（H31）：标签 16 + 4 缝 + 操作行 32 + 12 缝
    // chips 块高预排（与内容 lambda 内 wrap 同式：cw2 = chipWidth+24、行右界
    // x0+sw、行高 28+行缝 8）。sw 取无滚动条口径（w−56）——短内容不出滚动条
    // 时与运行时精确一致；出滚动条时 frame 高已被上限钳住，估算差只进滚动量。
    float chipsBottomEst = 0.0f;
    {
        const float sw = std::max(0.0f, w - ui_kit::kDialogBodyInsetX);
        float chipX = x0;
        float chipRowY = 0.0f;
        for (const auto& tg : d.detail.tags) {
            const float cw2 = chipWidth(tg) + 24.0f;
            if (cw2 > sw) continue;   // 单枚超行宽跳过（旧「不横向溢出」语义）
            if (chipX + cw2 > x0 + sw) {   // 本行放不下 → 换行
                chipX = x0;
                chipRowY += 28.0f + 8.0f;
            }
            chipsBottomEst = std::max(chipsBottomEst, chipRowY + 28.0f);
            chipX += cw2 + 8.0f;
        }
    }
    const float chipsBlockH = chipsBottomEst > 0.0f ? chipsBottomEst + 8.0f : 0.0f;
    const float contentH = kBlockTitleH + kBlockDescH + kBlockPrioH +
                           kBlockPeriodH + anchorRowH + kBlockTagLabelH +
                           kBlockTagInputH + kBlockDocH + chipsBlockH;
    const float h = std::max(0.0f,
                             std::min(contentTop + contentH +
                                          kContentGapAboveFooter + kFooterBtnH +
                                          kFooterLift,
                                      std::min(600.0f,
                                               screen.height -
                                                   themeTokens.metrics.spacing
                                                       .overlay)));
    const float btnY = h - kFooterLift - kFooterBtnH;
    const float viewportH =
        std::max(0.0f, btnY - kContentGapAboveFooter - contentTop);

    // —— 弹窗面板背景 = 该任务优先级 tint（UAT6 用户拍板）——
    // 复用看板卡的 priorityColor 成员指针表 + 混色公式（priorityTintBg），强度走
    // 大面板档（卡强度 ×0.5：Low 0.20 / Medium 0.25 / High 0.275；None 无 tint 原
    // 底早退，同卡片 None 语义）。公式与 AA 实测数字见 todo_ui_logic.h 的
    // priorityPanelTintStrength 注释（textPrimary 在三档 tint 底上 14.5/12.4/12.5:1）。
    components::DialogStyle panelStyle(themeTokens);
    panelStyle.surface = priorityTintBg(d.detail.priority, t, themeTokens.surface,
                                        priorityPanelTintStrength(d.detail.priority));

    // 关闭态也常驻构建（收起过渡依赖节点存在）
    components::dialog(ui, "todo.dialog.detail")
        .open(d.popups.isOpen(Popup::Detail))
        .screen(screen.width, screen.height)
        .size(w, h)
        .theme(themeTokens)
        // surface 覆写为优先级 tint；backdrop/边框/阴影/圆角仍与 theme() 同源
        .style(panelStyle)
        .zIndex(d.popups.zOf(Popup::Detail))
        // backdrop 点击（dialog 唯一外部关闭通道）→ 与 Esc 兜底共用 requestClose
        .onOpenChange([&d, &host](bool v) {
            if (!v) d.detail.requestClose(d.popups, host);
        })
        .content([&] {
            ui_kit::drawDialogTitle(ui, "todo.dialog.detail.title", w,
                                    ro ? "任务详情（只读）" : "任务详情",
                                    ui_kit::kDialogTitleFontSize, t.colors.textPrimary,
                                    {.y = 16.0f, .height = 28.0f, .lineHeight = 28.0f});

            // 头部右缘动作 chips（demo：🗑 删除 灰 / ✔ 标记完成 绿）——从底部按钮区上移，
            // 危险操作不再与取消/保存挤一行；只读态不渲染
            if (!ro) {
                const float chipY = 18.0f;
                const float toggleW = 104.0f;
                const float deleteW = 76.0f;
                const float archiveW = 64.0f;
                // E1-a（need297 批次E）：「归档」chip = 显式归档入口（拖拽之外的第
                // 三条归档路径）。先落表单再归档（编辑改动不被丢弃，同 toggle chip
                // 口径）；归档后关详情（归档列详情只读，留在编辑态没有意义）
                components::button(ui, "todo.dialog.detail.archive")
                    .position(w - ui_kit::kDialogBodyInsetX - toggleW - 8.0f -
                                  deleteW - 8.0f - archiveW, chipY)
                    .size(archiveW, 28.0f)
                    .icon(0xF187)   // fa-box-archive
                    .text("归档")
                    .fontSize(t.sizes.fontSizeSmall - 1.0f)
                    .colors(t.colors.background, t.colors.hover,
                            t.colors.primarySoftBg)
                    .textColor(t.colors.textSecondary)
                    .iconColor(t.colors.textSecondary)
                    .radius(t.sizes.radiusSmall)   // 胶囊（同删除 chip）
                    .border(1.0f, t.colors.borderDefault)
                    .onClick([&d, &host] {
                        const int64_t taskId = d.detail.taskId;
                        if (!d.detail.save(host)) return;  // 落表单失败保持弹窗
                        host.archiveTask(taskId);
                        d.popups.close(Popup::Detail);
                        d.detail.discardArmed = false;
                    })
                    .build();
                components::button(ui, "todo.dialog.detail.delete")
                    .position(w - ui_kit::kDialogBodyInsetX - toggleW - 8.0f - deleteW,
                              chipY)
                    .size(deleteW, 28.0f)
                    .icon(0xF2ED)   // fa-trash
                    .text("删除")
                    .fontSize(t.sizes.fontSizeSmall - 1.0f)
                    .colors(t.colors.background, t.colors.hover,
                            t.colors.primarySoftBg)
                    .textColor(t.colors.textSecondary)
                    .iconColor(t.colors.textSecondary)
                    .radius(t.sizes.radiusSmall)   // 胶囊（demo .chip border-radius:99px）
                    .border(1.0f, t.colors.borderDefault)
                    // 与右键菜单删除同路径：先弹确认（Popup::Confirm），不关详情弹窗
                    .onClick([&d] {
                        d.confirm.openForTask(d.detail.taskId, d.detail.title);
                        d.popups.open(Popup::Confirm);
                    })
                    .build();
                components::button(ui, "todo.dialog.detail.toggle")
                    .position(w - ui_kit::kDialogBodyInsetX - toggleW, chipY)
                    .size(toggleW, 28.0f)
                    .icon(d.detail.completed ? 0xF021 : 0xF00C)  // fa-arrows-rotate / fa-check
                    .text(d.detail.completed ? "取消完成" : "标记完成")
                    .fontSize(t.sizes.fontSizeSmall - 1.0f)
                    // 未完成 = demo .chip.pri（浅绿底绿字）；已完成 = 中性灰（弱化）
                    .colors(d.detail.completed
                                ? t.colors.hover
                                : eui::mixColor(t.colors.surface,
                                                t.colors.primary, 0.12f),
                            t.colors.hover,
                            t.colors.primarySoftBg)
                    .textColor(d.detail.completed ? t.colors.textSecondary
                                                   : t.colors.primaryText)
                    .iconColor(d.detail.completed ? t.colors.textSecondary
                                                   : t.colors.primaryText)
                    .radius(t.sizes.radiusSmall)
                    .border(1.0f, d.detail.completed
                                      ? t.colors.borderDefault
                                      : eui::mixColor(t.colors.surface,
                                                      t.colors.primary, 0.24f))
                    .onClick([&d, &host] {
                        const int64_t taskId = d.detail.taskId;
                        const bool wasDone = d.detail.completed;
                        // 先落表单再切完成态（编辑改动不被丢弃）；保存失败保持弹窗
                        if (!d.detail.save(host)) return;
                        d.popups.close(Popup::Detail);
                        d.detail.discardArmed = false;
                        if (wasDone) host.uncompleteTask(taskId);
                        else host.completeTask(taskId);
                    })
                    .build();
            }

            // 归档时间戳（归档列任务显示）；非归档列不占位
            if (ro) {
                const Task* orig = findTask(*host.tasks, d.detail.taskId);
                if (orig != nullptr && orig->archivedAt.has_value()) {
                    const std::string archStr =
                        "归档时间: " + formatArchivedAt(orig->archivedAt.value());
                    ui_kit::drawDialogText(
                        ui, "todo.dialog.detail.archived", w, archStr,
                        t.sizes.fontSizeSmall - 1.0f, t.colors.textTertiary,
                        {.y = 52.0f, .height = 18.0f, .lineHeight = 18.0f});
                }
            }

            // 完成时间（UAT6.2 H30，done 列卡片显示；非 done 列不占位）。
            // 无值显示「—」：标记完成后又取消完成、卡留在 done 列的状态。
            if (inDoneColumn && detailTask != nullptr) {
                const std::string doneStr =
                    detailTask->completedAt.has_value()
                        ? "完成时间: " +
                              formatArchivedAt(detailTask->completedAt.value())
                        : std::string("完成时间: —");
                ui_kit::drawDialogText(
                    ui, "todo.dialog.detail.completed", w, doneStr,
                    t.sizes.fontSizeSmall - 1.0f, t.colors.textTertiary,
                    {.y = 52.0f, .height = 18.0f, .lineHeight = 18.0f});
            }

            // 标题下分隔线 + 底区细线（need294 批次C：与 drawDialogShell 弹窗
            // 语言归一——shell 头线 borderDefault 在标题带下、底线 borderMuted
            // 在按钮带上；本弹窗头部有 chips/meta 行，线位随 contentTop/btnY
            // 让位，均落在内容滚动区之外不重叠）
            ui.rect("todo.dialog.detail.title.line")
                .position(0.0f, contentTop - 6.0f)
                .size(w, 1.0f)
                .color(t.colors.borderDefault)
                .build();
            ui.rect("todo.dialog.detail.footer.line")
                .position(0.0f, btnY - 6.0f)
                .size(w, 1.0f)
                .color(t.colors.borderMuted)
                .build();

            // —— 内容区（UAT6 限高滚动容器）——
            // 视口 = frame 高 − 头部 − 按钮带 − 12 缝（contentTop/viewportH 在
            // frame 高计算处预算，见函数头）；标题/描述/优先级|截止/
            // 标签全部装进本区（board 列内滚动同款 scrollView 先例），chips 换行、
            // 任意形态内容超高都由本区滚动兜底，按钮带不受内容高度影响。
            // 测量缓存键：标签数 + 逐标签字节数（chips 换行数随两者变 → 内容高变）；
            // 周期锚点行出现与否也改变内容高（need558）
            std::string scrollKey =
                "todo.dialog.detail.scroll.t" +
                std::to_string(d.detail.tags.size()) + ".d" + d.detail.docPath +
                ".e" + (docMissing ? "1" : "0") +
                ".p" + std::to_string(static_cast<int>(d.detail.period)) +
                std::to_string(d.detail.periodAnchor);
            for (const auto& tg : d.detail.tags) {
                scrollKey += "." + std::to_string(tg.size());
            }
            components::scrollView(ui, "todo.dialog.detail.scroll")
                .position(0.0f, contentTop)
                .size(w, viewportH)
                .theme(themeTokens)
                .contentKey(scrollKey)
                .content([&](eui::Ui& inner, float cw, float) {
                    // 内容有效宽（= 旧 innerW 契约：宽 − 双侧 56；出滚动条时 scrollView
                    // 已把 cw 扣减滚动条宽，长内容自动让位）
                    const float sw = std::max(0.0f, cw - ui_kit::kDialogBodyInsetX);
                    const float colGap = 16.0f;
                    const float colW = (sw - colGap) * 0.5f;
                    const float col2X = x0 + colW + colGap;

                    // 流式 wrap stack（board 卡片同款先例）：scrollView 内容列里
                    // .position 会被流式布局接管，块内子元素才用绝对定位；块高含到
                    // 下一块的缝 → 不滚动时各元素绝对 y 与旧版逐像素一致
                    // （76/130/150/234/254/298/318|354）。
                    inner.stack("todo.dialog.detail.scroll.title.w")
                        .size(cw, kBlockTitleH)
                        .content([&] {
                            // 标题大输入（直接可编辑；demo .titleinput）
                            components::input(inner, "todo.dialog.detail.input.title")
                                .position(x0, 0.0f)
                                .size(sw, 44.0f)
                                .value(d.detail.title)
                                .placeholder("任务标题…")
                                .fontSize(t.sizes.fontSizeBody + 1.0f)
                                .theme(themeTokens)
                                .readOnly(ro)
                                .style(ro ? roStyle
                                          : components::InputStyle(themeTokens))
                                .onChange(ro ? std::function<void(const std::string&)>{}
                                             : [&d](const std::string& text) {
                                                   d.detail.title = text;
                                               })
                                .build();
                        })
                        .build();

                    inner.stack("todo.dialog.detail.scroll.desc.w")
                        .size(cw, kBlockDescH)
                        .content([&] {
                            // 描述 textarea（直接可编辑）
                            drawFieldLabel(inner, "todo.dialog.detail.dlabel", x0,
                                           0.0f, 120.0f, "描述", t);
                            components::input(inner, "todo.dialog.detail.input.desc")
                                .position(x0, 20.0f)
                                .size(sw, 72.0f)
                                .value(d.detail.description)
                                .placeholder("补充说明…（可多行）")
                                .fontSize(t.sizes.fontSizeSmall)
                                .multiline(true)
                                .scrollbar(true)
                                .theme(themeTokens)
                                .readOnly(ro)
                                .style(ro ? roStyle
                                          : components::InputStyle(themeTokens))
                                .onChange(ro ? std::function<void(const std::string&)>{}
                                             : [&d](const std::string& text) {
                                                   d.detail.description = text;
                                               })
                                .build();
                        })
                        .build();

                    inner.stack("todo.dialog.detail.scroll.prio.w")
                        .size(cw, kBlockPrioH)
                        .content([&] {
                            // 优先级 | 截止日期 双列 segment（列宽各半，随弹窗宽弹性分）
                            drawFieldLabel(inner, "todo.dialog.detail.plabel", x0,
                                           0.0f, 120.0f, "优先级", t);
                            drawFieldLabel(inner, "todo.dialog.detail.dlabel2", col2X,
                                           0.0f, 120.0f, "截止日期", t);

                            // 优先级 segment 四选（选中 = 绿底白字，与新建弹窗同语言）
                            const Priority prios[4] = {Priority::None, Priority::Low,
                                                       Priority::Medium, Priority::High};
                            {
                                constexpr float kGap = 6.0f;
                                const float opW = (colW - kGap * 3.0f) / 4.0f;
                                for (int i = 0; i < 4; ++i) {
                                    drawSegOp(inner,
                                              "todo.dialog.detail.prio." +
                                                  std::to_string(i),
                                              x0 + static_cast<float>(i) * (opW + kGap),
                                              20.0f, opW, 32.0f,
                                              prioritySegLabel(prios[i]),
                                              d.detail.priority == prios[i], t,
                                              ro ? std::function<void()>{}
                                                 : [&d, p = prios[i]] {
                                                       d.detail.priority = p;
                                                   });
                                }
                            }
                            // 截止 segment：有 due = [📅 MM-DD（选中，点开换）| 清除]；
                            // 无 due = [选择日期…]；need558 互斥：选周期时截止控件禁用
                            const bool hasDue = d.detail.dueAt.has_value();
                            const bool dueDisabled =
                                d.detail.period != Period::None;
                            {
                                constexpr float kGap = 6.0f;
                                const int nOps = hasDue ? 2 : 1;
                                const float opW =
                                    (colW - kGap * static_cast<float>(nOps - 1)) /
                                    static_cast<float>(nOps);
                                const std::string pickLabel =
                                    (hasDue ? formatDueWd(d.detail.dueAt.value())   // 带周几（need557）
                                            : "选择日期…");
                                drawSegOp(inner, "todo.dialog.detail.due.pick", col2X,
                                          20.0f, opW, 32.0f, pickLabel, hasDue, t,
                                          ro ? std::function<void()>{}
                                             : [&d] {
                                                   d.datePickOwner =
                                                       DatePickOwner::Detail;
                                                   d.popups.open(Popup::DatePick);
                                               },
                                          0xF133,   // fa-calendar（demo 📅；
                                                    // module_icons 钉 .icon）
                                          dueDisabled);
                                if (hasDue) {
                                    drawSegOp(inner, "todo.dialog.detail.due.clear",
                                              col2X + opW + kGap, 20.0f, opW, 32.0f,
                                              "清除", false, t,
                                              ro ? std::function<void()>{}
                                                 : [&d] { d.detail.dueAt = std::nullopt; },
                                              0, dueDisabled);
                                }
                            }
                        })
                        .build();

                    // 周期 segment（need557）：无/每周/每月 三选，双列布局第二行
                    // need558 二级锚点行并入本块：选周期 → 下方出现周一..周日 / 1..31
                    inner.stack("todo.dialog.detail.scroll.period.w")
                        .size(cw, kBlockPeriodH + anchorRowH)
                        .content([&] {
                            drawFieldLabel(inner, "todo.dialog.detail.periodlabel",
                                           x0, 0.0f, 120.0f, "周期", t);
                            {
                                constexpr float kGap = 6.0f;
                                const float opW = (colW - kGap * 2.0f) / 3.0f;
                                const Period periods[3] = {Period::None,
                                                           Period::Weekly,
                                                           Period::Monthly};
                                for (int i = 0; i < 3; ++i) {
                                    drawSegOp(inner,
                                              "todo.dialog.detail.period." +
                                                  std::to_string(i),
                                              x0 + static_cast<float>(i) *
                                                       (opW + kGap),
                                              20.0f, opW, 32.0f,
                                              periodSegLabel(periods[i]),
                                              d.detail.period == periods[i], t,
                                              ro ? std::function<void()>{}
                                                 : [&d, p = periods[i]] {
                                                       d.detail.period = p;
                                                       // 互斥：选周期 → 清空截止；
                                                       // anchor 未设时按今天给默认
                                                       if (p != Period::None) {
                                                           d.detail.dueAt =
                                                               std::nullopt;
                                                           if (!periodAnchorValid(
                                                                   p, d.detail
                                                                         .periodAnchor)) {
                                                               std::tm tmv{};
                                                               core::time::
                                                                   localTime(
                                                                       std::time(
                                                                           nullptr),
                                                                       &tmv);
                                                               d.detail
                                                                   .periodAnchor =
                                                                   (p == Period::
                                                                        Weekly)
                                                                       ? (tmv
                                                                                  .tm_wday ==
                                                                              0
                                                                              ? 7
                                                                              : tmv
                                                                                    .tm_wday)
                                                                       : tmv
                                                                             .tm_mday;
                                                           }
                                                       }
                                                   });
                                }
                            }
                            // 二级锚点行（need558）：选中周期后出现
                            if (d.detail.period != Period::None) {
                                if (d.detail.period == Period::Weekly) {
                                    constexpr float kGap = 6.0f;
                                    const float opW =
                                        (cw - x0 * 2.0f - kGap * 6.0f) / 7.0f;
                                    for (int i = 0; i < 7; ++i) {
                                        const int anchor = i + 1;
                                        drawSegOp(inner,
                                                  "todo.dialog.detail.period."
                                                  "anchor." +
                                                      std::to_string(i),
                                                  x0 + static_cast<float>(i) *
                                                           (opW + kGap),
                                                  64.0f, opW, 32.0f,
                                                  weekdayName(anchor % 7),
                                                  d.detail.periodAnchor == anchor,
                                                  t,
                                                  ro ? std::function<void()>{}
                                                     : [&d, anchor] {
                                                           d.detail.periodAnchor =
                                                               anchor;
                                                       });
                                    }
                                } else {
                                    inner.stack("todo.dialog.detail.period.anchor.month.w")
                                        .position(x0, 64.0f)
                                        .size(160.0f, 32.0f)
                                        .content([&] {
                                            components::stepper(
                                                inner,
                                                "todo.dialog.detail.period."
                                                "anchor.month")
                                                .size(160.0f, 32.0f)
                                                .theme(themeTokens)
                                                .min(1)
                                                .max(31)
                                                .step(1)
                                                .value(d.detail.periodAnchor)
                                                .onChange([&d](long long v) {
                                                    d.detail.periodAnchor =
                                                        static_cast<int>(v);
                                                })
                                                .build();
                                        })
                                        .build();
                                }
                            }
                        })
                        .build();

                    inner.stack("todo.dialog.detail.scroll.taglabel.w")
                        .size(cw, kBlockTagLabelH)
                        .content([&] {
                            drawFieldLabel(inner, "todo.dialog.detail.taglabel", x0,
                                           0.0f, 120.0f, "标签", t);
                        })
                        .build();

                    // 标签 chips：多行换行（UAT6 前是单行截断 break——放不下的整尾
                    // 不渲染）；单枚超行宽仍跳过，保留旧「不横向溢出」语义。
                    // y<0 = 该标签被跳过；其余 (x, 行内 y)，行高 28 + 行缝 8。
                    std::vector<std::pair<float, float>> chipXY(d.detail.tags.size(),
                                                                {-1.0f, -1.0f});
                    float chipX = x0;
                    float chipRowY = 0.0f;
                    for (size_t ti = 0; ti < d.detail.tags.size(); ++ti) {
                        const float cw2 = chipWidth(d.detail.tags[ti]) + 24.0f;
                        if (cw2 > sw) continue;
                        if (chipX + cw2 > x0 + sw) {   // 本行放不下 → 换行
                            chipX = x0;
                            chipRowY += 28.0f + 8.0f;
                        }
                        chipXY[ti] = {chipX, chipRowY};
                        chipX += cw2 + 8.0f;
                    }
                    float chipsBottom = 0.0f;
                    size_t chipCount = 0;
                    for (const auto& pos : chipXY) {
                        if (pos.second >= 0.0f) {
                            ++chipCount;
                            chipsBottom = std::max(chipsBottom, pos.second + 28.0f);
                        }
                    }
                    if (chipCount > 0) {
                        // chips 块高 = 末行底 + 到添加输入行的 8 缝（旧 318→354 同律）
                        inner.stack("todo.dialog.detail.scroll.chips.w")
                            .size(cw, chipsBottom + 8.0f)
                            .content([&] {
                                for (size_t ti = 0; ti < d.detail.tags.size(); ++ti) {
                                    if (chipXY[ti].second < 0.0f) continue;
                                    const std::string cid =
                                        "todo.dialog.detail.tag." + std::to_string(ti);
                                    drawDialogChip(inner, cid, chipXY[ti].first,
                                                   chipXY[ti].second, t,
                                                   d.detail.tags[ti],
                                                   ro ? std::function<void()>{}
                                                      : [&d, ti] {
                                                            if (ti <
                                                                d.detail.tags.size()) {
                                                                d.detail.tags.erase(
                                                                    d.detail.tags
                                                                        .begin() +
                                                                    static_cast<long>(
                                                                        ti));
                                                            }
                                                        });
                                }
                            })
                            .build();
                    }

                    inner.stack("todo.dialog.detail.scroll.taginput.w")
                        .size(cw, kBlockTagInputH)
                        .content([&] {
                            components::input(inner, "todo.dialog.detail.tag.input")
                                .position(x0, 0.0f)
                                .size(sw, 34.0f)
                                .value(d.detail.tagInput)
                                .placeholder(ro ? "（只读）" : "+ 添加标签，回车添加")
                                .fontSize(t.sizes.fontSizeSmall)
                                .theme(themeTokens)
                                .readOnly(ro)
                                .style(ro ? roStyle
                                          : components::InputStyle(themeTokens))
                                .onChange(ro ? std::function<void(const std::string&)>{}
                                             : [&d](const std::string& text) {
                                                   d.detail.tagInput = text;
                                               })
                                .onEnter(ro ? std::function<void()>{}
                                            : [&d] { d.detail.addTag(); })
                                // Esc=丢弃标签草稿（不关详情弹窗——整窗关断由取消
                                // 按钮/backdrop 负责）
                                .onCancel(ro ? std::function<void()>{}
                                              : [&d] { d.detail.tagInput.clear(); })
                                .build();
                        })
                        .build();

                    // —— 关联文档块（UAT6.2 H31）——
                    // 未关联：选择入口；已关联：文档名（点击 = 跳转 Markdown 打开该
                    // 文档，只从详情进）+ 解除；文档不存在 / 提供方缺失：灰态
                    // 「文档不存在」/「模块未启用」，点击不跳转（缺回调同灰），
                    // 不自动解除关联。
                    inner.stack("todo.dialog.detail.scroll.doc.w")
                        .size(cw, kBlockDocH)
                        .content([&] {
                            drawFieldLabel(inner, "todo.dialog.detail.doclabel", x0,
                                           0.0f, 120.0f, "关联文档", t);
                            if (!docLinked) {
                                drawSegOp(inner, "todo.dialog.detail.doc.pick", x0,
                                          20.0f, 140.0f, 32.0f, "选择文档…", false,
                                          t,
                                          (ro || !host.openDocPicker)
                                              ? std::function<void()>{}
                                              : [&host] { host.openDocPicker(); },
                                          0xF15B);  // fa-file
                                return;
                            }
                            const std::string showName =
                                d.detail.docTitle.empty() ? d.detail.docPath
                                                          : d.detail.docTitle;
                            const float gapW = 8.0f;
                            const float unlinkW = 86.0f;
                            const float missingW = 76.0f;
                            // 名称宽自适应：给灰态标签与解除按钮让位
                            const float nameW = std::max(
                                120.0f,
                                std::min(sw * 0.62f,
                                         sw - unlinkW - gapW - missingW - gapW));
                            const float unlinkX = (docMissing || sourceMissing)
                                ? x0 + nameW + gapW + missingW + gapW
                                : x0 + nameW + gapW;
                            // 文档名按钮：灰态禁用点击（跳转只对存在的文档有意义）
                            components::button(inner, "todo.dialog.detail.doc.open")
                                .position(x0, 20.0f)
                                .size(nameW, 32.0f)
                                .icon(0xF15B)  // fa-file
                                .text(showName)
                                .fontSize(t.sizes.fontSizeSmall - 1.0f)
                                .colors(t.colors.background, t.colors.hover,
                                        t.colors.primarySoftBg)
                                .textColor((docMissing || sourceMissing)
                                               ? t.colors.textTertiary
                                               : t.colors.textPrimary)
                                .iconColor((docMissing || sourceMissing)
                                               ? t.colors.textTertiary
                                               : t.colors.textSecondary)
                                .radius(t.sizes.radius)
                                .border(1.0f, t.colors.borderDefault)
                                .disabled(docMissing || sourceMissing ||
                                          !host.openLinkedDoc)
                                .onClick(docMissing || sourceMissing ||
                                                 !host.openLinkedDoc
                                             ? std::function<void()>{}
                                             : [&d, &host] {
                                                   host.openLinkedDoc(d.detail.docPath);
                                               })
                                .build();
                            // 灰态标签（文档不存在 / 模块未启用）：只提示，不解除关联
                            if (docMissing || sourceMissing) {
                                inner.text("todo.dialog.detail.doc.missing")
                                    .position(x0 + nameW + gapW, 20.0f)
                                    .size(missingW, core::theme::scaled(32.0f))
                                    .text(sourceMissing ? "模块未启用"
                                                        : "文档不存在")
                                    .fontSize(t.sizes.fontSizeSmall - 1.0f)
                                    .lineHeight(core::theme::scaled(32.0f))
                                    .color(t.colors.textTertiary)
                                    .build();
                            }
                            components::button(inner,
                                               "todo.dialog.detail.doc.unlink")
                                .position(unlinkX, 20.0f)
                                .size(unlinkW, 32.0f)
                                .text("解除关联")
                                .fontSize(t.sizes.fontSizeSmall - 1.0f)
                                .colors(t.colors.background, t.colors.hover,
                                        t.colors.primarySoftBg)
                                .textColor(t.colors.textSecondary)
                                .radius(t.sizes.radius)
                                .border(1.0f, t.colors.borderDefault)
                                .onClick(ro ? std::function<void()>{}
                                            : [&d] {
                                                  d.detail.docPath.clear();
                                                  d.detail.docTitle.clear();
                                              })
                                .build();
                        })
                        .build();
                })
                .build();

            // 底部：只读 = 关闭；编辑 = 取消|保存 右对齐（demo .dlgf justify-end）。
            // 钉 frame 底（btnY 预计算 = frame 高 − 18 − 按钮高），内容再高/窗口再矮
            // 也不越框
            if (ro) {
                components::button(ui, "todo.dialog.detail.close")
                    .position(w - ui_kit::kDialogBodyInsetX - kFooterBtnW, btnY)
                    .size(kFooterBtnW, kFooterBtnH)
                    .text("关闭")
                    .fontSize(t.sizes.fontSizeSmall)
                    .colors(t.colors.primary, t.colors.primaryHover,
                            t.colors.primaryPressed)
                    .textColor(t.colors.onPrimary)
                    .radius(t.sizes.radius)
                    .onClick([&d] {
                        d.popups.close(Popup::Detail);
                        d.detail.discardArmed = false;
                    })
                    .build();
            } else {
                components::button(ui, "todo.dialog.detail.cancel")
                    .position(w - ui_kit::kDialogBodyInsetX - kFooterBtnW * 2.0f - 8.0f,
                              btnY)
                    .size(kFooterBtnW, kFooterBtnH)
                    .text("取消")
                    .fontSize(t.sizes.fontSizeSmall)
                    .colors(t.colors.background, t.colors.hover,
                            t.colors.primarySoftBg)
                    .textColor(t.colors.textPrimary)
                    .radius(t.sizes.radius)
                    .border(1.0f, t.colors.borderDefault)
                    // 与 backdrop/Esc 共用未存改动守卫（先警告一次，再点放弃）
                    .onClick([&d, &host] { d.detail.requestClose(d.popups, host); })
                    .build();
                components::button(ui, "todo.dialog.detail.save")
                    .position(w - ui_kit::kDialogBodyInsetX - kFooterBtnW, btnY)
                    .size(kFooterBtnW, kFooterBtnH)
                    .text("保存")
                    .fontSize(t.sizes.fontSizeSmall)
                    .colors(t.colors.primary, t.colors.primaryHover,
                            t.colors.primaryPressed)
                    .textColor(t.colors.onPrimary)
                    .radius(t.sizes.radius)
                    .onClick([&d, &host] {
                        // 表单组装 + 落库统一走 DetailDialog::save；保存失败保持弹窗
                        if (!d.detail.save(host)) return;
                        d.popups.close(Popup::Detail);
                        d.detail.discardArmed = false;
                    })
                    .build();
            }
        })
        .build();
}

// 关联文档选择器（UAT6.2 H31）：清单由模块 openDocPicker 时从
// IMarkdownNotesSource 拉取并填入 d.docPickNotes。行点击 = 选中一篇：写
// detail.docPath/docTitle 后关本弹窗（详情弹窗仍在栈上）。列表装进 scrollView：
// 笔记多于视口容量时滚动可达，不做固定行数截断（曾截断 10 行、第 11 篇起不可选）。
void drawDocPickerDialog(eui::Ui& ui, const eui::Screen& screen,
                         const core::theme::Tokens& t, DialogSet& d,
                         const DialogHost& host) {
    (void)host;
    const auto themeTokens = core::theme::componentTokensWeChat(t);
    const float rowH = 44.0f;
    constexpr float kMaxDialogH = 552.0f;
    const size_t n = d.docPickNotes.size();
    // C-11：请求高按封顶行区预算；小窗下壳会把高夹到「视口−96」，行区实际高
    // 在 content 里按 area.h 重算（列表不伸进底呼吸隙）。
    const float naturalRowsH = rowH * static_cast<float>(n);
    const float viewportH = std::min(naturalRowsH, kMaxDialogH - 182.0f);
    const float h = 182.0f + viewportH;

    // need156：迁标准弹窗壳。列表仍装进 scrollView（内容区唯一内滚区），行数不截断。
    ui_kit::DialogShellSpec shell;
    shell.id = "todo.dialog.docpick";
    shell.width = ui_kit::DialogWidth::Wide;
    shell.height = h;
    shell.open = d.popups.isOpen(Popup::DocPick);
    shell.zIndex = d.popups.zOf(Popup::DocPick);
    shell.title = "关联文档";
    shell.onOpenChange = [&d](bool v) { d.popups.setOpen(Popup::DocPick, v); };

    ui_kit::drawDialogShell(ui, screen, shell, t, themeTokens,
                            [&](const ui_kit::DialogContentArea& area) {
        std::string hint = "选择一篇笔记作为任务的详细说明（点击即关联）";
        if (d.docPickNotes.empty()) {
            hint = "无可用笔记（Markdown 模块未启用或笔记目录为空）";
        }
        ui_kit::drawDialogText(ui, "todo.dialog.docpick.hint",
                               area.w + ui_kit::kDialogBodyInsetX, hint,
                               t.sizes.fontSizeSmall - 2.0f, t.colors.textTertiary,
                               {.x = area.x, .y = area.y, .height = 16.0f,
                                .lineHeight = 16.0f});
        if (n > 0) {
            // C-11：行区高按壳夹后的内容区算（小窗 640 时 listH 收窄，不越底隙）
            const float listH =
                std::max(0.0f, std::min(naturalRowsH, area.h - 24.0f));
            if (listH <= 0.0f) return;
            // 测量缓存键：行数 + 逐行 relPath 字节数（内容高随两者变）
            std::string scrollKey =
                "todo.dialog.docpick.scroll.n" + std::to_string(n);
            for (const auto& note : d.docPickNotes) {
                scrollKey += "." + std::to_string(note.relPath.size());
            }
            components::scrollView(ui, "todo.dialog.docpick.scroll")
                .position(area.x, area.y + 24.0f)
                .size(area.w, listH)
                .theme(themeTokens)
                .contentKey(scrollKey)
                .content([&](eui::Ui& inner, float cw, float) {
                    for (size_t i = 0; i < n; ++i) {
                        const ::core::NoteRef& note = d.docPickNotes[i];
                        inner.stack("todo.dialog.docpick.row." + std::to_string(i))
                            .size(cw, rowH)
                            .content([&] {
                                const std::string rowId =
                                    "todo.dialog.docpick.item." + std::to_string(i);
                                const bool isCurrent =
                                    (note.relPath == d.detail.docPath);
                                inner.rect(rowId)
                                    .position(0.0f, 0.0f)
                                    .size(cw, rowH - 6.0f)
                                    .states(t.colors.hover, t.colors.hover,
                                            t.colors.primarySoftBg)
                                    .radius(t.sizes.radius)
                                    .border(1.0f, isCurrent ? t.colors.primary
                                                            : t.colors.borderDefault)
                                    .onClick([&d, note] {
                                        d.detail.docPath = note.relPath;
                                        d.detail.docTitle = note.title;
                                        d.popups.close(Popup::DocPick);
                                    })
                                    .build();
                                inner.text(rowId + ".title")
                                    .position(12.0f, 6.0f)
                                    .size(cw - 280.0f, core::theme::scaled(20.0f))
                                    .text(note.title.empty() ? note.relPath
                                                             : note.title)
                                    .fontSize(t.sizes.fontSizeSmall)
                                    .lineHeight(core::theme::scaled(20.0f))
                                    .fontWeight(600)
                                    .color(t.colors.textPrimary)
                                    .overflow(core::TextOverflow::Ellipsis)
                                    .build();
                                inner.text(rowId + ".path")
                                    .position(12.0f, 26.0f)
                                    .size(cw - 60.0f, core::theme::scaled(14.0f))
                                    .text(note.relPath)
                                    .fontSize(t.sizes.fontSizeSmall - 2.0f)
                                    .lineHeight(core::theme::scaled(14.0f))
                                    .color(t.colors.textTertiary)
                                    .overflow(core::TextOverflow::Ellipsis)
                                    .build();
                            })
                            .build();
                    }
                })
                .build();
        }
    });
}

} // namespace module::todo::ui
