// Todo 看板区绘制：drawHeader/drawBoard/drawColumn/drawColumnContent/drawCard（数据显式入参 BoardView + BoardActions 回写）
#include "todo_ui_board.h"

#include "todo_ui_common.h"

#include <core/component_theme.h>
#include <core/render/text.h>
#include <core/theme.h>
#include <core/platform_info.h>

#include <components/button.h>
#include <components/card.h>
#include <components/input.h>
#include <components/scrollview.h>
#include <components/tooltip.h>
#include <ui_kit/card.h>
#include <ui_kit/glass.h>
#include <ui_kit/empty_state.h>
#include <ui_kit/jelly.h>  // jellyFrame（E1-c 卡果冻 hover 时间线，need297 批次E）
#include <ui_kit/selection_bar.h>  // kSelectionBarAccentWidth（§4.3 选中态 2px 竖线宽度）

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace module::todo::ui {

// 列/列内容/卡片绘制仅文件内互调（对外只有 drawHeader/drawBoard）
void drawColumn(eui::Ui& ui, const std::string& id, const Column& col,
                float width, float height, const core::theme::Tokens& t,
                size_t colIndex, const BoardView& v, BoardPlate& plate);
void drawColumnContent(eui::Ui& ui, const std::string& id, const Column& col,
                       float width, float height, const core::theme::Tokens& t,
                       size_t colIndex, const BoardView& v, BoardPlate& plate);
void drawCard(eui::Ui& ui, const std::string& id, float x, float y, float width,
              const core::theme::Tokens& t, const Task& task,
              int colIndex, int colCount, int cardIndex,
              const BoardView& v, BoardPlate& plate);

// ---- UAT6 misc2：卡内水平内边距收紧（真机反馈：标题/标签可视字符太少）----
// 只动水平，垂直排版零改动（groupTop/行高/行距不动）。旧值：标题双侧 40
// （todo_ui_logic.h kCardTitleBoxInset）、chip 行左 16 / 右 12、完成角标 24px。
// 让位公式不变：标题右内边距 = chip 右边距 + 角标宽 + 4px 间隙
// （旧 40 = 12 + 24 + 4；新 28 = 8 + 16 + 4），标题框右缘永不压完成角标。
// 常量收敛在本文件（卡片专属几何），不动 todo_ui_logic.h——该头与详情弹窗批共用。
constexpr float kCardPadX = 12.0f;         // 标题框左右内边距（S3.3 收紧至 12）
constexpr float kCardChipPadX = 12.0f;    // chip 行左内边距
constexpr float kCardChipPadRight = 12.0f; // chip 行/完成角标右内边距
constexpr float kCardDoneBadgeW = 16.0f;  // 完成角标宽（旧 24，右缘对齐 chip 右边距）

// ---- H16（2026-10-23 用户拍板覆盖 S6#5「禁止整卡涂色」）：卡面优先级浅染 ----
// 真机 0.5.0 实测卡面全白、优先级色丢失。surface 白底向优先级色混 kTodoTintAlpha
// 恢复轻微彩色半透质感（量级 0.10-0.15，可调）。色源按用户指定板：
// 高=error #EF4444 / 中=warning #F59E0B / 低=success #10B981；None 档无 tint 保持纯白。
// 与左侧 3px 色条（priorityColor 表）原为「硬标识 + 氛围」双载体——need368
//（老板令 2026-11-19「删除todo卡片左侧的加粗竖线」）色条已删，优先级信息
// 仅由卡面浅染承载；浅染 Low 走 success 祖母绿 #10B981（原色条 Low 走
// primary 薄荷绿 #36D399 的独立色源随之退役）。
constexpr float kTodoTintAlpha = 0.12f;

// 归档折叠竖条的 hover / focus 态：回调写、compose 读（同 app_sidebar 关闭钮先例）。
// 只是视觉态不是模块状态；同一时刻至多一根归档列，单 bool 足够。
// 折叠窄态 hover/focus 记忆（need#169 起按列记：多列同时折叠互不串态）
std::map<size_t, bool> gCompactHovered;
std::map<size_t, bool> gCompactFocused;

inline eui::Color cardFaceColor(Priority p, const core::theme::Tokens& t) {
    const eui::Color* src = nullptr;
    switch (p) {
        case Priority::Low: src = &t.colors.success; break;
        case Priority::Medium: src = &t.colors.warning; break;
        case Priority::High: src = &t.colors.error; break;
        case Priority::None: break;
    }
    // H15：基底 surface 叠加 kCardGlassAlpha 轻微半透，H16 浅染在其上混色
    return src == nullptr ? ui_kit::cardSurface(t)
                          : eui::mixColor(ui_kit::cardSurface(t), *src, kTodoTintAlpha);
}

// 截止日整卡着色（老板 2026-11-16）：逾期未完成 = 整卡红；今日到期 = 整卡橙黄
//（今天 16 号截止的 16 号卡片不算逾期，17 号才转红）。判据在 todo_ui_logic 的
// isOverdue/isDueToday；此处只做色面，不动优先级色条（保留硬标识）。
inline eui::Color dueFaceColor(Priority p, const core::theme::Tokens& t,
                               bool overdue, bool dueToday) {
    const eui::Color base = ui_kit::cardSurface(t);
    if (overdue) return eui::mixColor(base, t.colors.error, 0.26f);
    if (dueToday) return eui::mixColor(base, t.colors.warning, 0.26f);
    return cardFaceColor(p, t);
}

// 列内逾期数（列头「· 逾期 N」）：只统计当前渲染集（搜索过滤后），与可见卡一致
inline size_t overdueCountIn(const std::vector<const Task*>& tasks) {
    size_t n = 0;
    for (const Task* t : tasks) {
        if (isOverdue(*t)) ++n;
    }
    return n;
}

// ---- H20：动作区按真实控件重算（不再留 560 死值）----
// 搜索框 240×40 → 逾期 chip 88×28 → 「新建任务」120×40（页头按钮统一 40 档，
// need294 批次C），控件间 2×spacingSmall。
// 「+ 列」入口按固定四列设计删除（列模型不可增删）。
constexpr float kHeaderSearchW = 240.0f;
// 搜索框可收窄下限：内容宽不足时先收搜索框，把宽度让给标题（bug311——820 档
// 内容宽 536 时标题只剩 80px，「Todo 看板」被截成「Todo 看」）。1000 档内容宽
// 716 → 收窄公式不触发，搜索框恒 240。
constexpr float kHeaderSearchMinW = 140.0f;
// 标题可读下限（「Todo 看板」≈110px，留余量）；经 scaled() 随字号档缩放
constexpr float kHeaderTitleMinW = 148.0f;
constexpr float kHeaderOverdueW = 88.0f;
constexpr float kHeaderNewTaskW = 120.0f;

// 归档展开态渲染上限（最近 20 张），超出部分只在列底提示一行。
constexpr size_t kArchiveRenderLimit = 20;
constexpr float kArchiveLimitH = 44.0f;
// 列容器圆角（原型 --radius-col: 12px）
constexpr float kColumnRadius = 12.0f;

void drawHeader(eui::Ui& ui, float contentW, float headerH, float bodyH,
                const core::theme::Tokens& t, const BoardView& v) {
    (void)bodyH;
    const auto componentTheme = core::theme::componentTokensWeChat(t);
    // 右侧固定组 = 逾期 chip + 新建任务 + 两处 gap；搜索框按可用宽在上限 240 /
    // 下限 140 之间收窄，保证标题至少 kHeaderTitleMinW（bug311）
    // 逾期 chip 宽随字号档缩放：200% 档固定 88 装不下 24px 的「逾期 12」
    const float overdueW = core::theme::scaled(kHeaderOverdueW);
    // 搜索态在搜索框与逾期 chip 之间插「命中 N / 共 M」，让隐藏总量可见
    const bool showSearchCount = v.searchActive;
    const float searchCountW = showSearchCount ? core::theme::scaled(96.0f) : 0.0f;
    const float fixedActionsW = overdueW + kHeaderNewTaskW + searchCountW +
                                t.sizes.spacingSmall * (showSearchCount ? 3.0f : 2.0f);
    const float searchW = std::min(kHeaderSearchW,
                                   std::max(core::theme::scaled(kHeaderSearchMinW),
                                            contentW -
                                                core::theme::scaled(kHeaderTitleMinW) -
                                                fixedActionsW));
    const float actionsW = searchW + fixedActionsW;
    // 标题区可用宽 = 内容宽 − 动作区实际宽；极窄窗口钳到 0 防负宽
    const float titleW = std::max(0.0f, contentW - actionsW);
    ui.row("todo.header")
        .size(contentW, headerH)
        .alignItems(eui::Align::CENTER)
        .content([&] {
            ui.column("todo.title")
                .size(titleW, headerH)
                .gap(2.0f)
                .content([&] {
                    // UAT5 全局顶部收紧：headerH 64→40，标题行 24
                    ui.text("todo.h1")
                        .size(titleW, core::theme::scaled(24.0f))
                        .text("Todo 看板")
                        .fontSize(t.sizes.fontSizeTitle)
                        .lineHeight(core::theme::scaled(24.0f))
                        .fontWeight(600)
                        .color(t.colors.textPrimary)
                        .build();
                })
                .build();

            ui.row("todo.actions")
                .size(actionsW, 40.0f)
                .justifyContent(eui::Align::END)
                .alignItems(eui::Align::CENTER)
                .gap(t.sizes.spacingSmall)
                .content([&] {
// 搜索框：Enter 无副作用（不绑 onEnter）；包 stack 才能在流式 row 里叠 FA 图标浮层
                    ui.stack("todo.search.wrap")
                        .size(searchW, 40.0f)
                        .content([&] {
                            components::input(ui, "todo.search")
                                .size(searchW, 40.0f)
                                .value(v.searchQuery)
                                // 2026-11-01：同 md 搜索框——固定宽度容器里
                                // 放大后的提示文字会溢出被裁，就地收敛文案。
                                .placeholder("搜索")
                                .fontSize(t.sizes.fontSizeSmall)
                                .inset(30.0f)
                                .theme(componentTheme)
                                .onChange([cb = v.act.searchChanged](
                                              const std::string& text) {
                                    cb(text);
                                })
                                .onCancel([cb = v.act.searchCancelled] { cb(); })
                                .onEnter([cb = v.act.searchSubmitted] { if (cb) cb(); })
                                .build();
                            ui.text("todo.search.icon")
                                .position(14.0f, 12.0f)
                                .size(core::theme::scaled(16.0f), core::theme::scaled(16.0f))
                                .icon(0xF002)  // fa-magnifying-glass
                                .fontSize(core::theme::scaled(12.0f))
                                .lineHeight(core::theme::scaled(16.0f))
                                .color(t.colors.textTertiary)
                                .build();
                            // B-8：搜索框清除钮（有词才显示；清空走与 Esc 同一路径，
                            // 立即提交=清空搜索并刷新）
                            if (!v.searchQuery.empty()) {
                                ui.rect("todo.search.clear.bg")
                                    .position(searchW - 30.0f, 8.0f)
                                    .size(24.0f, 24.0f)
                                    .color(eui::Color{0.0f, 0.0f, 0.0f, 0.0f})
                                    .hoverColor(t.colors.primarySoftBg)
                                    .radius(6.0f)
                                    .onClick([cb = v.act.searchCancelled] { cb(); })
                                    .build();
                                ui.text("todo.search.clear")
                                    .position(searchW - 30.0f, 8.0f)
                                    .size(24.0f, core::theme::scaled(24.0f))
                                    .icon(0xF00D)  // fa-xmark
                                    .fontSize(core::theme::scaled(12.0f))
                                    .lineHeight(core::theme::scaled(24.0f))
                                    .horizontalAlign(eui::HorizontalAlign::Center)
                                    .verticalAlign(eui::VerticalAlign::Center)
                                    .color(t.colors.textTertiary)
                                    .onClick([cb = v.act.searchCancelled] { cb(); })
                                    .build();
                            }
                        })
                        .build();

                    // 逾期入口：chip 小标签（S3.3 #5）；0 时置灰不可点；有逾期时微信绿高亮可点
                    const bool hasOverdue = v.overdueCount > 0;
                    ui.stack("todo.btn.overdue.wrap")
                        .size(overdueW, 28.0f)
                        .content([&] {
                            ui.rect("todo.btn.overdue.bg")
                                .position(0.0f, 0.0f)
                                .size(overdueW, 28.0f)
                                .color(hasOverdue ? t.colors.primarySoftBg : t.colors.hover)
                                .radius(14.0f)
                                .build();
                            ui.text("todo.btn.overdue.text")
                                .position(0.0f, 0.0f)
                                .size(overdueW, core::theme::scaled(28.0f))
                                .text("逾期 " + std::to_string(v.overdueCount))
                                .fontSize(core::theme::scaled(12.0f))
                                .lineHeight(core::theme::scaled(28.0f))
                                .horizontalAlign(eui::HorizontalAlign::Center)
                                .verticalAlign(eui::VerticalAlign::Center)
                                .color(hasOverdue ? t.colors.primary : t.colors.textTertiary)
                                .fontWeight(600)
                                .build();
                            if (hasOverdue) {
                                ui.rect("todo.btn.overdue.hit")
                                    .position(0.0f, 0.0f)
                                    .size(overdueW, 28.0f)
                                    .color(eui::Color{0,0,0,0})
                                    .onClick([cb = v.act.overdueClicked] { cb(); })
                                    .build();
                            }
                        })
                        .build();

                    if (showSearchCount) {
                        ui.text("todo.search.count")
                            .size(searchCountW, 40.0f)
                            .text("命中 " + std::to_string(v.searchMatchIds.size()) +
                                 " / 共 " + std::to_string(v.tasks.size()))
                            .fontSize(t.sizes.fontSizeSmall)
                            .lineHeight(core::theme::scaled(40.0f))
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .verticalAlign(eui::VerticalAlign::Center)
                            .color(t.colors.textTertiary)
                            .build();
                    }

                    // H20：唯一创建入口（列头 + / 空列添加入口已删除），走富创建弹窗
                    components::button(ui, "todo.btn.add")
                        .size(kHeaderNewTaskW, 40.0f)
                        .text("新建任务")
                        .fontSize(t.sizes.fontSizeBody)
                        .colors(t.colors.primary, t.colors.primaryHover,
                                t.colors.primaryPressed)
                        .textColor(t.colors.onPrimary)
                        .radius(t.sizes.radius)
                        .onClick([cb = v.act.addTaskClicked] { cb(); })
                        .build();
                    // C-13：快捷键可发现入口（hover 才显，不占布局）
                    components::tooltip(ui, "todo.btn.add.tooltip")
                        .theme(componentTheme)
                        .source("todo.btn.add.bg")
                        .anchor(kHeaderNewTaskW * 0.5f, 20.0f)
                        .bounds(kHeaderNewTaskW, 40.0f)
                        .minWidth(200.0f)
                        .maxWidth(260.0f)
                        .value("新建任务（" +
                               ::core::platform_info::shortcutModifierLabel() +
                               "N）｜完成 " + ::core::platform_info::shortcutModifierLabel() +
                               "D｜移列 [" + "]｜移动 ↑↓")
                        .build();
                })
                .build();
        })
        .build();
}

namespace {

// 骨架 pulse（UI-A §8：opacity 0.45↔1、1.2s ease-in-out；与 git_views skeleton 同相位口径）
float skeletonPulseOpacity() {
    using namespace std::chrono;
    const double t =
        duration<double>(steady_clock::now().time_since_epoch()).count();
    const double phase = std::fmod(t, 1.2) / 1.2;
    const double tri = phase < 0.5 ? phase * 2.0 : 2.0 - phase * 2.0;
    const double eased = 0.5 - 0.5 * std::cos(tri * 3.14159265358979323846);
    return static_cast<float>(0.45 + 0.55 * eased);
}

// 骨架砖：底 borderMuted + pulse；onFrame 空体让骨架在屏期间持续出帧驱动 pulse
void skeletonBrick(eui::Ui& ui, const std::string& id, float x, float y, float w,
                   float h, const core::theme::Tokens& t, float radius) {
    ui.rect(id)
        .position(x, y)
        .size(w, h)
        .color(t.colors.borderMuted)
        .radius(radius)
        .opacity(skeletonPulseOpacity())
        .onFrame([](float) {})
        .build();
}

// 后台重载骨架板（池405）：列模型固定四列，取 boardColumnWidths 等宽口径；列头 + 卡砖占位。
// 几何同步写进 plate，拖拽命中换算拿到与真板一致的口径
void drawSkeletonBoard(eui::Ui& ui, float contentW, float bodyH,
                       const core::theme::Tokens& t, BoardPlate& plate) {
    const float colGap = t.sizes.spacingLarge;
    const BoardColumnWidths widths = boardColumnWidths(contentW, colGap, 4, -1, 1.0f);
    plate.height = bodyH;
    plate.columnX.assign(4, 0.0f);
    plate.columnWidth.assign(4, widths.normal);
    float cursorX = 0.0f;
    for (size_t ci = 0; ci < 4; ++ci) {
        plate.columnX[ci] = cursorX;
        cursorX += widths.normal + colGap;
    }
    const float brickW = std::max(0.0f, widths.normal - kColumnContentInset * 2.0f);
    ui.row("todo.skeleton")
        .size(contentW, bodyH)
        .gap(colGap)
        .content([&] {
            for (size_t ci = 0; ci < 4; ++ci) {
                const std::string id = "todo.skeleton.col." + std::to_string(ci);
                ui.stack(id)
                    .size(widths.normal, bodyH)
                    .content([&] {
                        ui.rect(id + ".bg")
                            .size(widths.normal, bodyH)
                            .color(ui_kit::glassPanelFill(t))
                            .radius(kColumnRadius)
                            .build();
                        skeletonBrick(ui, id + ".head", kColumnContentInset,
                                      kColumnHeaderHeight * 0.5f - 8.0f, brickW, 16.0f,
                                      t, 4.0f);
                        for (int row = 0; row < 3; ++row) {
                            const float y = kColumnHeaderHeight +
                                static_cast<float>(row) * (kCardHeight + kCardGap);
                            if (y + kCardHeight > bodyH) break;
                            skeletonBrick(ui, id + ".card." + std::to_string(row),
                                          kColumnContentInset, y, brickW, kCardHeight,
                                          t, t.sizes.radius);
                        }
                    })
                    .build();
            }
        })
        .build();
}

} // namespace

void drawBoard(eui::Ui& ui, float contentW, float bodyH,
               const core::theme::Tokens& t, const BoardView& v, BoardPlate& plate) {
    // 后台重载在途（池405）：板先出骨架，数据到位下一帧整板替换——不在 UI 线程同步全量重查
    if (v.loading) {
        drawSkeletonBoard(ui, contentW, bodyH, t, plate);
        return;
    }
    // 错误态（服务未就绪/读取失败）：与空态区分，给文案 + 重试按钮
    if (!v.hasService || !v.loadError.empty()) {
        const std::string msg = !v.hasService
            ? "数据库尚未就绪，数据未加载"
            : "数据加载失败：" + v.loadError;
        ui.stack("todo.error")
            .size(contentW, bodyH)
            .content([&] {
                ui.text("todo.error.text")
                    .position(0.0f, bodyH / 2.0f - core::theme::scaled(36.0f))
                    .size(contentW, core::theme::scaled(24.0f))
                    .text(msg + "（点击重试）")
                    .fontSize(t.sizes.fontSizeBody)
                    .lineHeight(core::theme::scaled(24.0f))
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .color(t.colors.errorText)
                    // 「点击重试」必须真的可点：整行（含括号文案）与下方按钮同一动作
                    .onClick([cb = v.act.retryClicked] { cb(); })
                    .build();
                components::button(ui, "todo.error.retry")
                    .position(contentW / 2.0f - 60.0f, bodyH / 2.0f)
                    .size(120.0f, 40.0f)
                    .text("重试")
                    .fontSize(t.sizes.fontSizeBody - 1.0f)
                    .colors(t.colors.primary, t.colors.primaryHover,
                            t.colors.primaryPressed)
                    .textColor(t.colors.onPrimary)
                    .radius(t.sizes.radius)
                    .onClick([cb = v.act.retryClicked] { cb(); })
                    .build();
            })
            .build();
        return;
    }

    if (v.columns.empty()) {
        plate.columnX.clear();
        plate.columnWidth.clear();
        // 2026-11-01 R3：走全站统一空态组件（图标 + 主句 + 引导句，整体居中）。
        // 此前是单行裸文字——与 release / agent / mcp / memory 各页形态都不一致。
        ui_kit::EmptyStateOptions opts;
        opts.message = "还没有任何列";
        // 固定四列后「新建任务时按分类自动建列」已不存在（方案 B 收窄）：零列 =
        // 数据异常态而不是引导态，文案只说事实与下一步（不再承诺自动建列）。
        opts.guide = "列是任务的分组；当前没有列，启动时会自动补回默认四列。";
        opts.icon = 0xF00B;  // fa-table-columns
        ui_kit::emptyState(ui, "todo.empty", opts, 0.0f, 0.0f, contentW,
                           bodyH, t);
        return;
    }

    const float colGap = t.sizes.spacingLarge;
    // H20 列宽派生：展开 W=(contentW−3×gap)/4；归档 = lerp(W×25%, W, archiveT)；
    // 其余三列 = (contentW−3×gap−archiveW)/3。位置由 row 流式重排，随插值宽度逐帧生效。
    int archiveIndex = -1;
    for (size_t ci = 0; ci < v.columns.size(); ++ci) {
        if (v.columns[ci].kind == "archive") {
            archiveIndex = static_cast<int>(ci);
            break;
        }
    }
    const BoardColumnWidths widths = boardColumnWidths(
        contentW, colGap, v.columns.size(), archiveIndex, v.archiveT);
    // need#169 全列折叠泛化：普通列折叠进度取 v.columnCollapseT（缺省展开），归档位仍以
    // v.archiveT 为准（模块同源）。Σ列宽恒等于 span，回流无空洞/重叠由函数构造保证。
    std::vector<float> ts(v.columns.size(), 1.0f);
    for (size_t ci = 0; ci < v.columns.size(); ++ci) {
        if (static_cast<int>(ci) != archiveIndex && ci < v.columnCollapseT.size()) {
            ts[ci] = v.columnCollapseT[ci];
        }
    }
    const std::vector<float> colWs = boardColumnWidthsFlex(
        contentW, colGap, v.columns.size(), archiveIndex, v.archiveT, ts);

    // 板面几何快照（拖拽命中换算用；compose 每帧刷新）。
    // 逐列实际几何（含归档折叠动画宽度）写入 columnX/columnWidth
    plate.height = bodyH;
    plate.columnX.resize(v.columns.size());
    plate.columnWidth.resize(v.columns.size());
    plate.columnTwo.assign(v.columns.size(), false);
    plate.columnCardW.resize(v.columns.size());
    float cursorX = 0.0f;
    for (size_t ci = 0; ci < v.columns.size(); ++ci) {
        const float colW = ci < colWs.size() ? colWs[ci] : widths.normal;
        plate.columnX[ci] = cursorX;
        plate.columnWidth[ci] = colW;
        // 空列/折叠列不跑 scrollView 回调时的兜底（单列卡宽）
        plate.columnCardW[ci] = cardWidthFor(colW, false);
        cursorX += colW + colGap;
    }

    ui.row("todo.body")
        .size(contentW, bodyH)
        .gap(colGap)
        .content([&] {
            for (size_t ci = 0; ci < v.columns.size(); ++ci) {
                drawColumn(ui, "todo.col." + std::to_string(ci),
                           v.columns[ci], plate.columnWidth[ci], bodyH, t, ci, v, plate);
            }
        })
        .build();
}

void drawColumn(eui::Ui& ui, const std::string& id, const Column& col,
                float width, float height, const core::theme::Tokens& t,
                size_t colIndex, const BoardView& v, BoardPlate& plate) {
    // 包一层 stack：position() 只在 stack 内生效，作为 row 子元素会被流式横排（列头/卡片错位）
    ui.stack(id)
        .size(width, height)
        .content([&] {
            drawColumnContent(ui, id, col, width, height, t, colIndex, v, plate);
        })
        .build();
}

void drawColumnContent(eui::Ui& ui, const std::string& id, const Column& col,
                       float width, float height,
                       const core::theme::Tokens& t, size_t colIndex,
                       const BoardView& v, BoardPlate& plate) {
    // 拖动中指针所在列高亮（drop 目标提示）
    const bool dropHover = v.dragActive &&
        v.dragHoverColumn == static_cast<int>(colIndex);

    // 拖拽插入位占位条（半透主色条）。barY 在滚动内容坐标系（与卡片同帧）；row=0 顶格、row=列卡数=列尾追加
    const bool showDropBar = v.dragActive &&
        v.dragHoverColumn == static_cast<int>(colIndex) && v.dragHoverRow >= 0;
    auto drawDropBar = [&](eui::Ui& inner, float barX, float barY, float barW) {
        eui::Color barColor = t.colors.primary;
        barColor.a = 0.55f;  // 高亮占位（半透微信绿，§4 拖拽绿色占位线）
        // ignoreLayout：scrollView 内容列按流式排布、position 无效；置位后走 overlay 绝对定位
        inner.rect(id + ".dropbar")
            .position(barX, barY)
            .ignoreLayout()
            .size(barW, kCardGap)
            .color(barColor)
            .radius(t.sizes.radiusSmall)
            .build();
    };

    ui.rect(id + ".bg")
        .position(0.0f, 0.0f)
        .size(width, height)
        // 列容器 = 玻璃 L1 面板（0.55 半透）：比列内卡片更透一档，卡才浮得起来形成两层深度。
        // 用 background 实色时列与页面底同色，列边界只能靠 1px 描边硬划。
        // H20：归档折叠态就是同一根普通列收窄，底色/边/圆角与其他列一致，不做独立白条/阴影。
        // 拖拽悬停目标列 = 浅绿底 + 主色边（原型 .column.is-drop-target）。
        .color(dropHover ? t.colors.primarySoftBg : ui_kit::glassPanelFill(t))
        .radius(kColumnRadius)
        .border(dropHover ? 2.0f : 1.0f,
                dropHover ? t.colors.primary : ui_kit::glassBorder(t))
        .build();

    auto colTasks = tasksInColumn(v.tasks, col.id);
    // 搜索激活时只显示命中卡（命中集来自 service_->search）
    colTasks = filterBySearch(colTasks, v.searchMatchIds, v.searchActive);
    // 归档列语义走 kind；按标题判会在重命名后失效
    const bool isArchive = (col.kind == "archive");
    // 归档列排序强制按 archived_at DESC（最近的在最上面），忽略手动 position——列内拖拽排序无效化
    auto archiveTasks = isArchive ? tasksInArchiveColumn(v.tasks, col.id) : std::vector<const Task*>{};
    auto archiveFiltered = isArchive
        ? filterBySearch(archiveTasks, v.searchMatchIds, v.searchActive)
        : std::vector<const Task*>{};
    const auto& renderTasks = isArchive ? archiveFiltered : colTasks;
    const size_t taskCount = renderTasks.size();

    // ---- 列折叠动画（need#169 全列泛化；曲线/时长/阈值与 H20 归档列同一组）----
    // 进度输入：归档位 = v.archiveT（H20 口径不变），普通列 = v.columnCollapseT[colIndex]。
    // 窄态 <0.5；展开列头 0.5→0.65 淡入。展开态普通列各 alpha 与旧「非归档恒 1」逐值相同。
    const float colT = isArchive
        ? std::clamp(v.archiveT, 0.0f, 1.0f)
        : (colIndex < v.columnCollapseT.size()
               ? std::clamp(v.columnCollapseT[colIndex], 0.0f, 1.0f)
               : 1.0f);
    const bool expanded = isArchive
        ? v.archiveExpanded
        : (colIndex < v.columnExpanded.size() ? v.columnExpanded[colIndex] : true);
    const float compactAlpha = 1.0f - smoothStep(0.35f, 0.5f, colT);
    const float headAlpha = smoothStep(0.5f, 0.65f, colT);
    // colT 已含 easeOutCubic；反解出线性时间 p（展开 240ms / 收起 200ms），
    // 内容淡入按 p∈[0.4,0.9]、收起按 p<0.3 淡出，与原型时长对齐。
    const float easedT = std::clamp(expanded ? colT : 1.0f - colT, 0.0f, 1.0f);
    const float linearP = 1.0f - std::cbrt(1.0f - easedT);
    const float contentAlpha = expanded ? smoothStep(0.4f, 0.9f, linearP)
                                        : 1.0f - smoothStep(0.0f, 0.3f, linearP);
    // 结构口径（目标态为真时即便动画帧未推进也保留展开结构，供无头用例/首帧落位）：
    const bool headerOn = expanded || colT >= 0.5f;
    const bool cardsOn = expanded || colT >= 0.4f;
    // 窄态元素在交叉淡化后移除时框架不会补发 hover(false)：此处主动复位，
    // 防下次折叠回来文字停在主色 hover 态。
    if (compactAlpha <= 0.01f) {
        gCompactHovered.erase(colIndex);
        gCompactFocused.erase(colIndex);
    }

    // 列头（折叠窄态不画普通列头，整列让位给窄态条）
    if (headerOn) {
        // 列头热区保留；透明底防深色主题刷白（右键菜单入口已随固定四列删除）。
        // 归档列整条列头即折叠开关（2026-10-31 反馈：原先只有右侧 32px 箭头可点）；
        // 箭头保留自身热区与 hover，命中优先级更高（顶层优先），不会双触发。
        auto head = ui.rect(id + ".head")
            .position(0.0f, 0.0f)
            .size(width, kColumnHeaderHeight)
            .color(eui::Color{0.0f, 0.0f, 0.0f, 0.0f})
            .radius(t.sizes.radiusSmall);
        if (isArchive) {
            head.hoverColor(t.colors.primarySoftBg)
                .onClick([cb = v.act.archiveToggle] { cb(); });
        } else {
            // 普通列列头只做 hover 高亮，不绑折叠：整宽热区误触率高（想点空白也折叠）。
            // 折叠只由右侧箭头触发（与归档列同口径，见下方 drawHeadContent）。
            head.hoverColor(t.colors.primarySoftBg);
        }
        head.build();

        auto drawHeadContent = [&](eui::Ui& target) {
            // 列颜色点（10px 圆点，token→hex 见 ui::columnDotColor）
            const auto colDot = columnDotColor(col.color);
            if (colDot.has_value()) {
                target.rect(id + ".dot")
                    .position(16.0f, 22.0f)
                    .size(8.0f, 8.0f)
                    .color(*colDot)
                    .radius(4.0f)
                    .build();
            }
            const float titleX = colDot.has_value() ? 34.0f : 16.0f;
            // 归档列右侧留 32px 收起钮 + 12px 内边距；普通列只留 16px
            const float titleW = width - titleX - (isArchive ? 44.0f : 16.0f);
            target.text(id + ".title")
                .position(titleX, 16.0f)
                .size(titleW, core::theme::scaled(20.0f))
                .text(col.title + " (" + std::to_string(taskCount) + ")" +
                      (overdueCountIn(renderTasks) > 0
                           ? " · 逾期 " + std::to_string(overdueCountIn(renderTasks))
                           : std::string()))
                .fontSize(t.sizes.fontSizeWeChat)
                .lineHeight(core::theme::scaled(20.0f))
                .fontWeight(600)
                // 省略号三件套：列名 + 计数超宽时截断，不压右侧按钮
                .maxWidth(titleW)
                .overflow(core::TextOverflow::Ellipsis)
                .color(t.colors.textPrimary)
                .build();

            if (isArchive) {
                // 同一个 chevron 旋转 180°：折叠竖条的 chevron-left → 展开态指向右
                target.rect(id + ".archivetoggle.bg")
                    .position(width - 44.0f, 14.0f)
                    .size(32.0f, 32.0f)
                    .color(eui::Color{0, 0, 0, 0})
                    .hoverColor(t.colors.primarySoftBg)
                    .radius(6.0f)
                    .onClick([cb = v.act.archiveToggle] { cb(); })
                    .build();
                target.text(id + ".archivetoggle.icon")
                    .position(width - 44.0f, 14.0f)
                    .size(32.0f, 32.0f)
                    .icon(0xF053)  // fa-chevron-left
                    .rotate(3.14159265f)
                    .fontSize(core::theme::scaled(14.0f))
                    .lineHeight(core::theme::scaled(14.0f))
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .verticalAlign(eui::VerticalAlign::Center)
                    .color(t.colors.primary)
                    .build();
                // C-1：收起钮说明（EUI tooltip 挂 hover 源，不占布局）
                components::tooltip(target, id + ".archivetoggle.tooltip")
                    .theme(core::theme::componentTokensWeChat(t))
                    .source(id + ".archivetoggle.bg")
                    .anchor(width - 28.0f, 30.0f)
                    .bounds(width, kColumnHeaderHeight)
                    .value("收起归档")
                    .build();
            } else {
                // 普通列折叠开关：右侧 32px 箭头（原整条列头热区收窄到这里）
                target.rect(id + ".collapsetoggle.bg")
                    .position(width - 44.0f, 14.0f)
                    .size(32.0f, 32.0f)
                    .color(eui::Color{0, 0, 0, 0})
                    .hoverColor(t.colors.primarySoftBg)
                    .radius(6.0f)
                    .onClick([cb = v.act.columnToggle, colIndex] {
                        if (cb) cb(colIndex);
                    })
                    .build();
                target.text(id + ".collapsetoggle.icon")
                    .position(width - 44.0f, 14.0f)
                    .size(32.0f, 32.0f)
                    .icon(0xF053)  // fa-chevron-left（展开态指向左 = 收起）
                    .fontSize(core::theme::scaled(14.0f))
                    .lineHeight(core::theme::scaled(14.0f))
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .verticalAlign(eui::VerticalAlign::Center)
                    .color(t.colors.primary)
                    .build();
                components::tooltip(target, id + ".collapsetoggle.tooltip")
                    .theme(core::theme::componentTokensWeChat(t))
                    .source(id + ".collapsetoggle.bg")
                    .anchor(width - 28.0f, 30.0f)
                    .bounds(width, kColumnHeaderHeight)
                    .value("收起「" + col.title + "」")
                    .build();
            }
        };
        if (isArchive) {
            // 归档列头与窄态按 alpha 交叉淡化：整块随 headAlpha 渐显
            ui.stack(id + ".headwrap")
                .position(0.0f, 0.0f)
                .size(width, kColumnHeaderHeight)
                .opacity(headAlpha)
                .content([&] { drawHeadContent(ui); })
                .build();
        } else {
            drawHeadContent(ui);
        }
    }

    // 折叠窄态（need#169 全列泛化）：竖排「列名 / 已归档」+ 计数 pill + chevron-left；
    // 整列可点、hover 浅绿底 + 主色字。归档位回调/文案保持 H20 原样（无头用例契约）。
    // 容器仍是同一根普通列（列 bg 已画），这里只是列内内容层，不做独立白条/阴影。
    if (compactAlpha > 0.01f) {
        const bool hover = gCompactHovered[colIndex];
        const eui::Color labelColor =
            hover ? t.colors.primary : t.colors.textSecondary;
        const eui::Color countColor =
            hover ? t.colors.primary : t.colors.textPrimary;
        // 归档列走 archiveToggle（H20 口径），普通列走 columnToggle(列下标)。
        // 回调一律按值拷进 std::function：元素生命周期可能长于本帧 BoardView，禁按引用捕获。
        std::function<void()> toggleNow;
        if (isArchive) {
            toggleNow = v.act.archiveToggle;
        } else {
            std::function<void(size_t)> cb = v.act.columnToggle;
            const size_t idx = colIndex;
            toggleNow = [cb, idx] { if (cb) cb(idx); };
        }

        // 整列命中层：hover 浅绿底，键盘 Enter/Space 切换，focus 画 2px 主色框
        ui.rect(id + ".expand.bg")
            .position(0.0f, 0.0f)
            .size(width, height)
            .color(eui::Color{0.0f, 0.0f, 0.0f, 0.0f})
            .hoverColor(t.colors.primarySoftBg)
            .radius(kColumnRadius)
            .border(gCompactFocused[colIndex] ? 2.0f : 0.0f, t.colors.primary)
            .onHover([colIndex](bool hovered) { gCompactHovered[colIndex] = hovered; })
            .onFocusChanged([colIndex](bool focused) { gCompactFocused[colIndex] = focused; })
            .onKeyEvent([toggleNow](const eui::KeyEvent& ev) {
                if (ev.action != eui::KeyAction::Press) return false;
                if (ev.key != eui::InputKey::Enter && ev.key != eui::InputKey::Space) {
                    return false;
                }
                toggleNow();
                return true;
            })
            .onClick([toggleNow] { toggleNow(); })
            .build();

        // 横排「已归档」：列宽恒 ≥ kArchiveMinCollapsedW(96)，本就按横排算的
        //（12 pad + 3 字×13 + 12 pad ≈ 63）。旧版逐字竖排是为更窄的 25% 列写的，
        // 96 保底落地后竖排会左右各空 30px，看着像布局坏了。
        float glyphY = 16.0f;
        ui.text(id + ".compact.label")
            .position(0.0f, glyphY)
            .size(width, core::theme::scaled(18.0f))
            .text(isArchive ? std::string("已归档") : col.title)
            .fontSize(core::theme::scaled(13.0f))
            .lineHeight(core::theme::scaled(18.0f))
            .fontWeight(600)
            .horizontalAlign(eui::HorizontalAlign::Center)
            .color(labelColor)
            .opacity(compactAlpha)
            .build();
        glyphY += 18.0f;

        // 计数 pill（#E6FBF2 底圆角）：宽随位数走，窄列钳到列宽 - 6
        const std::string countText = std::to_string(taskCount);
        const float pillW = std::min(
            std::max(18.0f, 12.0f + static_cast<float>(countText.size()) * 7.0f),
            width - 6.0f);
        const float pillX = (width - pillW) / 2.0f;
        const float pillY = glyphY + 6.0f;
        ui.rect(id + ".compact.pill")
            .position(pillX, pillY)
            .size(pillW, 18.0f)
            .color(t.colors.primarySoftBg)
            .radius(9.0f)
            .opacity(compactAlpha)
            .build();
        ui.text(id + ".compact.count")
            .position(pillX, pillY)
            .size(pillW, core::theme::scaled(18.0f))
            .text(countText)
            .fontSize(core::theme::scaled(12.0f))
            .lineHeight(core::theme::scaled(18.0f))
            .fontWeight(600)
            .horizontalAlign(eui::HorizontalAlign::Center)
            .verticalAlign(eui::VerticalAlign::Center)
            .color(countColor)
            .opacity(compactAlpha)
            .build();

        // 底部 chevron-left（14px 主色）；展开列头的收起按钮是同一图标旋转 180°
        ui.text(id + ".compact.chev")
            .position(0.0f, std::max(0.0f, height - 28.0f))
            .size(width, core::theme::scaled(14.0f))
            .icon(0xF053)  // fa-chevron-left
            .fontSize(core::theme::scaled(14.0f))
            .lineHeight(core::theme::scaled(14.0f))
            .horizontalAlign(eui::HorizontalAlign::Center)
            .color(t.colors.primary)
            .opacity(compactAlpha)
            .build();

        components::tooltip(ui, id + ".compact.tooltip")
            .theme(core::theme::componentTokensWeChat(t))
            .source(id + ".expand.bg")
            .anchor(width * 0.5f, 36.0f)
            .bounds(width, height)
            .value(isArchive ? std::string("展开归档")
                             : "展开「" + col.title + "」")
            .build();

        if (!cardsOn) return;
    }


    if (taskCount == 0) {
        // 空列无滚动容器，占位条直接画在列内容层首卡位（内容高 0，滚动恒 0）
        if (v.dragActive && v.dragHoverColumn == static_cast<int>(colIndex) &&
            v.dragHoverRow >= 0) {
            // 空列 hoverRow 恒 0：条落卡区首卡位（列头下方），宽与非空列卡槽同源
            drawDropBar(ui, kColumnContentInset, kColumnHeaderHeight,
                        contentCardWidth(width));
        }
        // S2.8：空态走 ui_kit::emptyState；2026-11-07 池170：空列只留单行主句
        //（引导句按老板令移除；搜索无命中态保留 guide——非「空列」语义）
        ui_kit::EmptyStateOptions opts;
        if (v.searchActive) {
            opts.message = "无命中任务";
            opts.guide = "换个关键词，或清掉搜索条件。";
        } else if (isArchive) {
            opts.message = "暂无归档";
        } else {
            opts.message = "暂无任务";
        }
        ui_kit::emptyState(ui, id + ".empty", opts, 0.0f,
                           kColumnHeaderHeight + 8.0f, width, 72.0f, t);
        // H20：空列「+ 添加任务」入口删除——创建入口唯一（页头「新建任务」）
        return;
    }

    // 列内滚动（scrollView）；滚动位置按列索引记忆（vector resize 保留旧值）
    const auto componentTheme = core::theme::componentTokensWeChat(t);
    // 归档超出 20 张时列底留一行提示（计入容器高度，不遮卡片）
    const bool showArchiveLimit =
        isArchive && cardsOn && !v.archiveShowAll &&
        taskCount > kArchiveRenderLimit;
    const float cardsH =
        height - kColumnHeaderHeight - (showArchiveLimit ? kArchiveLimitH : 0.0f);
    // 列内容容器 = 卡片落位淡入载体：opacity 门控 dragActive（跟手中整列 0.6 调暗，松手 0.6→1.0 淡回），
    // 归档列再乘 contentAlpha（线性时间口径的淡入淡出）
    ui.stack(id + ".cards")
        .position(0.0f, kColumnHeaderHeight)
        .size(width, cardsH)
        .opacity((v.dragActive ? 0.6f : 1.0f) * contentAlpha)
        .transition(core::Transition::make(0.12f, core::Ease::OutQuad))
        .animate(core::AnimProperty::Opacity)
        .content([&] {
            components::scrollView(ui, id + ".scroll")
                .position(0.0f, 0.0f)
                .size(width, cardsH)
                .gap(kCardGap)
                .step(60.0f)
                .theme(componentTheme)
                .scrollbarOverlay()  // UAT6 K 批：覆盖式不占内容宽
                .contentKey(id + ".scroll." + std::to_string(taskCount))
                .offset(columnScrollOffset(v.columns, v.columnScrolls, colIndex))
                .onChange([cb = v.act.columnScrollChanged, colIndex](float value) {
                    cb(colIndex, value);
                })
                .content([&](eui::Ui& inner, float contentWidth,
                             float viewportHeight) {
                    // 归档展开最多渲染最近 20 张；其余列全量进入虚拟化窗口
                    const size_t renderLimit = (isArchive && cardsOn)
                                                   ? (v.archiveShowAll
                                                          ? taskCount
                                                          : std::min(taskCount, kArchiveRenderLimit))
                                                   : (isArchive ? size_t(0) : taskCount);
                    // 双列判据（纯函数）：单列估算高 > 列可视高 → 本列双列；逐列独立。
                    // 只吃入参、不看当前渲染态（scrollHeight 反馈会振荡），可用宽不足 268 保持单列
                    const bool twoColumn =
                        columnWantsTwoColumn(renderLimit, viewportHeight, contentWidth);
                    // 卡槽几何（卡与占位条唯一来源）：单列 = 内容宽 − 双侧 inset；双列 = (可用宽 − 8)/2
                    const float cardW = cardWidthFor(contentWidth, twoColumn);
                    if (colIndex < plate.columnTwo.size()) {
                        plate.columnTwo[colIndex] = twoColumn;
                        plate.columnCardW[colIndex] = cardW;
                    }
                    // H20 虚拟化：卡片定高 pitch，只构建可视区 + 上下各 3 行缓冲（双列一行两卡）。
                    // 内容总高仍按行数×pitch（归档展开按 20 张）由占位元素撑出，
                    // 让 scrollView 的滚动范围不受本帧构建多少张影响。
                    const auto visibleCards = virtualCardRange(
                        renderLimit,
                        columnScrollOffset(v.columns, v.columnScrolls, colIndex),
                        viewportHeight, kCardHeight + kCardGap, twoColumn);
                    const size_t firstCard = visibleCards.first;
                    const size_t lastCard = visibleCards.second;

                    // 占位：唯一参与流式布局的子元素，高度 = 全量卡槽高（不含末尾 gap）
                    inner.stack(id + ".vspacer")
                        .size(contentWidth, columnContentHeight(renderLimit, twoColumn))
                        .build();

                    // 占位条与卡片同帧布局（随列滚动跟手）；双列时 hoverRow 是任务插入位置，落到对应卡槽
                    if (showDropBar) {
                        if (twoColumn) {
                            const int hoverPos = v.dragHoverRow;
                            const float barY = std::max(
                                0.0f, static_cast<float>(hoverPos / 2) *
                                          (kCardHeight + kCardGap) - kCardGap);
                            drawDropBar(inner,
                                        cardSlotX(static_cast<size_t>(hoverPos), true,
                                                  contentWidth),
                                        barY, cardW);
                        } else {
                            const float barY = std::max(
                                0.0f, static_cast<float>(v.dragHoverRow) *
                                          (kCardHeight + kCardGap) - kCardGap);
                            drawDropBar(inner, kColumnContentInset, barY, cardW);
                        }
                    }
                    for (size_t i = firstCard; i < lastCard; ++i) {
                        const std::string cardId =
                            id + ".card." + std::to_string(i);
                        // overlay 定位（ignoreLayout）：卡片不参与流式布局，y 按行槽位；
                        // 容器宽仍占满内容宽，卡在 wrap 内按卡槽 x 落位（双列右卡补一卡宽 + 间距）
                        inner.stack(cardId + ".wrap")
                            .position(0.0f, cardSlotY(i, twoColumn))
                            .ignoreLayout()
                            .size(contentWidth, kCardHeight)
                            .content([&] {
                                drawCard(inner, cardId,
                                         cardSlotX(i, twoColumn, contentWidth),
                                         0.0f, cardW, t,
                                         *renderTasks[i],
                                         static_cast<int>(colIndex),
                                         static_cast<int>(v.columns.size()),
                                         static_cast<int>(i), v, plate);
                            })
                            .build();
                    }
                })
                .build();
        })
        .build();

    if (showArchiveLimit) {
        const std::string limitText =
            "仅展示最近 " + std::to_string(kArchiveRenderLimit) + " 张，另有 " +
            std::to_string(taskCount - kArchiveRenderLimit) +
            " 张较早归档未展示";
        const float limitY = height - kArchiveLimitH + 6.0f;
        constexpr float kSeeAllW = 64.0f;
        ui.rect(id + ".archivelimit.bg")
            .position(12.0f, limitY)
            .size(width - 24.0f, 32.0f)
            .color(t.colors.hover)
            .radius(7.0f)
            .opacity(contentAlpha)
            .build();
        ui.text(id + ".archivelimit.text")
            .position(12.0f, limitY)
            .size(std::max(0.0f, width - 24.0f - kSeeAllW), core::theme::scaled(32.0f))
            .text(limitText)
            .fontSize(core::theme::scaled(12.0f))
            .lineHeight(core::theme::scaled(16.0f))
            .horizontalAlign(eui::HorizontalAlign::Center)
            .verticalAlign(eui::VerticalAlign::Center)
            .color(t.colors.textTertiary)
            .opacity(contentAlpha)
            .build();
        // B-9：看全部（本次会话解除 20 张上限；模块停用复位）
        const float seeAllX = width - 12.0f - kSeeAllW;
        ui.text("todo.archive.seeall")
            .position(seeAllX, limitY)
            .size(kSeeAllW, core::theme::scaled(32.0f))
            .text("看全部")
            .fontSize(core::theme::scaled(12.0f))
            .lineHeight(core::theme::scaled(32.0f))
            .horizontalAlign(eui::HorizontalAlign::Center)
            .verticalAlign(eui::VerticalAlign::Center)
            .fontWeight(600)
            .color(t.colors.primary)
            .opacity(contentAlpha)
            .onClick([cb = v.act.archiveSeeAll] { if (cb) cb(); })
            .build();
        ui.rect("todo.archive.seeall.hit")
            .position(seeAllX, limitY)
            .size(kSeeAllW, 32.0f)
            .color(eui::Color{0.0f, 0.0f, 0.0f, 0.0f})
            .hoverColor(t.colors.primarySoftBg)
            .radius(6.0f)
            .opacity(contentAlpha)
            .onClick([cb = v.act.archiveSeeAll] { if (cb) cb(); })
            .build();
    }
}

// x 只作用于卡片容器——卡内元素坐标一律相对卡内容原点，不得再加 x（重复平移 = 双倍偏移）
void drawCard(eui::Ui& ui, const std::string& id, float x, float y, float width,
              const core::theme::Tokens& t, const Task& task,
              int colIndex, int colCount, int cardIndex,
              const BoardView& v, BoardPlate& plate) {
    (void)colCount;
    const bool done = task.completedAt.has_value();
    // 拖拽中间态：被拖卡片半透明（拖动只记录，松手才落库）
    const bool dragging = v.dragActive && v.dragTaskId == task.id;
    // B-1：选中态（点击卡片/右键/详情即记录 selectedTaskId）——可见主色描边 + 浅染
    const bool selected = v.selectedTaskId != 0 && v.selectedTaskId == task.id;
    const float cardOpacity = dragging ? 0.45f : 1.0f;
    // 拖拽期只认源卡宽：副本宽度跟源卡，不被后画的卡覆盖；非拖拽期记录最后卡宽（dpi 探针）
    if (!v.dragActive || task.id == v.dragTaskId) plate.cardW = width;
    const auto componentTheme = core::theme::componentTokensWeChat(t);

    // 卡片骨架用 card 组件；选中/未选中边框挂卡内交互层 .bg（挂 card 上会被不透明 .bg 盖住）
    // 2026-10-31：骨架底必须透明——card 组件默认底是不透明 cardColor，会把内层 0.92 半透卡面
    // 「垫实」成纯白（用户反馈的半透丢失）。卡面唯一载体 = 内层 .bg（kCardGlassAlpha + H16 浅染）。
    // need338 迁 need334 范式：果冻 transform/zIndex 施加在**整卡 wrapper**（.jelly，
    // 与卡同几何 → transformOrigin(0.5,0.5)=卡中心）。曾挂内层 .bg 时色条/文本/chip 是
    // .bg 兄弟，dsl.h 兄弟排序按 subtreeMaxZIndex 把玻璃面排到内容之上（hover 白罩），
    // 且 bg 独缩内容不缩（卡内固定尺寸错位露灰底）。CardBuilder 不外露 scale/transform
    // 缝 → 包一层 wrapper 承载形变，卡组件骨架/命中面/回调零改动。
    const bool cardHovered = plate.hoverCards.count(id) > 0;
    const ui_kit::JellyPose pose =
        ui_kit::jellyFrame(id, cardHovered, v.reducedMotion);
    const core::Transition jellyTr =
        v.reducedMotion
            ? core::Transition::make(0.001f, core::Ease::Linear)
            : (pose.active ? core::Transition::make(0.035f, core::Ease::Linear)
                           : core::Transition::make(0.18f, core::Ease::OutBack));
    ui.stack(id + ".jelly")
        .position(x, y)
        .size(width, kCardHeight)
        .transformOrigin(0.5f, 0.5f)   // 果冻坑③：缩放中心=卡中心
        .scale(pose.sx, pose.sy)       // 坑②：逐轴目标每帧重给
        .zIndex(pose.active ? 20 : 0)  // 动画期盖邻卡；走完回落 0
        .transition(jellyTr)
        .animate(core::AnimProperty::Transform)
        .content([&] {
    components::card(ui, id + ".card")
        .position(0.0f, 0.0f)
        .size(width, kCardHeight)
        .radius(t.sizes.radius)
        .color(eui::Color{0.0f, 0.0f, 0.0f, 0.0f})
        .theme(core::theme::componentTokensWeChat(t))
        .padding(0.0f)  // 卡内坐标以 content 原点为基准
        .border(0.0f, t.colors.borderDefault)  // 边框职责已移到内部交互层
        .content([&] {

    // S3.3：玻璃层退役 + 白底优先级色条替代整卡涂色（§S6.1 玻璃退役 / §S6.5 优先级色条）；
    // H16 覆盖：卡面白底改为优先级浅染（cardFaceColor），色条保留作硬标识
    // 归档卡灰化：透明度 0.7（§4 已归档卡片），与拖拽半透明叠加（浅染随卡整体变灰）
    const bool isArchiveCard = colIndex >= 0 &&
        static_cast<size_t>(colIndex) < v.columns.size() &&
        v.columns[static_cast<size_t>(colIndex)].kind == "archive";
    const bool isDoneCard = colIndex >= 0 &&
        static_cast<size_t>(colIndex) < v.columns.size() &&
        v.columns[static_cast<size_t>(colIndex)].kind == "done";
    // 归档/已完成列不参与逾期着色（与页头逾期计数口径一致）
    const bool overdueTint = !isArchiveCard && !isDoneCard && isOverdue(task);
    // 今日到期（未完成、未逾期）：整卡橙黄警示（老板 2026-11-16 口径）
    const bool dueTodayTint = !isArchiveCard && !isDoneCard && !overdueTint &&
                              isDueToday(task);
    const float finalCardOpacity = cardOpacity * (isArchiveCard ? 0.7f : 1.0f);
    // 锚点 = 卡片中心：单列时 x+width/2 恰为列中线，双列左/右卡各取自己卡位中心
    const float menuAnchorX =
        plate.originX +
        plate.columnX[static_cast<size_t>(colIndex)] +
        x + width * 0.5f;
    // E1-c（need297 批次E）卡果冻：hover 时间线走 jellyFrame 缝（pose/jellyTr 已在
    // wrapper 段计算）。need338：zIndex/scale 迁整卡 wrapper（缩放越出布局矩形时由
    // wrapper 的 z=20 盖过邻卡），.bg 只留 radius 形变（仍随主题半径平移）——bg 不再
    // 抬 z/缩放，内容/命中面随卡同形变，白罩/露灰底两错乱同根消除。
    ui.rect(id + ".bg")
        .position(0.0f, y)
        .size(width, kCardHeight)
        .color(selected
                   ? eui::mixColor(dueFaceColor(task.priority, t, overdueTint, dueTodayTint),
                                   t.colors.primary, 0.10f)
                   : dueFaceColor(task.priority, t, overdueTint, dueTodayTint))
        .shadow(components::theme::shadow(componentTheme, 3.0f, 1.0f, 0.06f, 0.03f))
        .border(selected ? 2.0f : 1.0f,
                selected ? t.colors.primary
                         : (overdueTint ? t.colors.error
                                        : (dueTodayTint ? t.colors.warning
                                                        : t.colors.borderDefault)))
        .radius(pose.radius + (t.sizes.radius - ui_kit::JellyOptions::kRestRadius))
        .transition(jellyTr)
        .animate(core::AnimProperty::Radius)
        .opacity(finalCardOpacity)
        .onClick([cb = v.act.cardClicked, task] { cb(task); })
        .onContextMenu([cb = v.act.cardMenu, task, colIndex, cardIndex, menuAnchorX](
                           const eui::PointerEvent&, const eui::Rect&) {
            cb(task, colIndex, cardIndex, menuAnchorX);
        })
        // drop 语义：拖动中无落库，松手按指针落点决定
        .onPress([cb = v.act.cardPressed, task, colIndex, cardIndex](
                     const eui::PointerEvent&, const eui::Rect& bounds) {
            cb(task, colIndex, cardIndex, bounds);
        })
        .onDrag([cb = v.act.cardDragged](const core::dsl::DragEvent& ev) {
            // totalX/totalY（按下点起累计位移）转交模块侧换算（ui::dragGhostAnchor）
            cb(ev.x, ev.y, ev.totalX, ev.totalY);
        })
        .onRelease([cb = v.act.cardReleased](
                       const eui::PointerEvent& ev, const eui::Rect&) {
            cb(ev.x, ev.y, ev.action == eui::PointerAction::Release);
        })
        // E1-c：hover 边沿喂果冻时间线（写 plate.hoverCards，下帧 drawCard 读）
        .onHover([&plate, id](bool h) {
            if (h) {
                plate.hoverCards.insert(id);
            } else {
                plate.hoverCards.erase(id);
            }
        })
        .build();

    // need368：3px 优先级色条（白底左侧竖线）按老板令删除；优先级信息仍由
    // 卡面浅染（dueFaceColor/priorityTintBg）承载。

    // 卡内文本居中（need368 后左缘无竖线，卡面浅染承载优先级）；chip 行先算后画（自适应宽与绘制共用同一清单），chipX 保持卡内相对坐标
    struct PendingChip {
        std::string id;
        float w;
        std::string text;
        eui::Color fg;
    };
    std::vector<PendingChip> pendingChips;
    float chipX = kCardChipPadX;

    // H31 关联文档小图标：有关联才显示；仅提示不可点（跳转只从详情进）。
    // 占 chip 行首槽（16 宽 + 6 缝），极窄列放不下则不画图标、chips 照常。
    constexpr float kDocIconW = 16.0f;
    constexpr float kDocIconGap = 6.0f;
    const bool hasDocIcon = !task.docPath.empty();
    const bool docIconFits =
        hasDocIcon && chipX + kDocIconW + kCardChipPadRight <= width;
    if (docIconFits) {
        chipX += kDocIconW + kDocIconGap;
    }

    // 截止 chip：列宽无下限（≥6-7 列时 colW 跌破 130），固定 66px 会越出卡右缘——自适应剩余空间，放不下就跳过。
    // need557 起文案带周几（如 12-05 周五），宽度按文字估宽不再钉 66px
    if (task.dueAt.has_value()) {
        const std::string dueText = formatDueWd(task.dueAt.value());
        const float dueMaxW = std::max(0.0f, width - kCardChipPadRight - chipX);
        const float dueW = std::min(chipWidth(dueText), dueMaxW);
        if (dueW >= 24.0f) {
            pendingChips.push_back({id + ".due", dueW, dueText,
                                    overdueTint ? t.colors.errorText
                                                : (dueTodayTint
                                                       ? t.colors.warningText
                                                       : t.colors.textTertiary)});
            chipX += dueW + 6.0f;  // 自适应宽 + 6 间距
        }
    }
    // 周期徽标（need557）：每周/每月 chip，绿字（primaryText 档），无截止的周期任务也显示
    if (task.period != module::todo::Period::None) {
        const char* periodText =
            task.period == module::todo::Period::Weekly ? "每周" : "每月";
        const float periodW = chipWidth(periodText);
        const float avail = std::max(0.0f, width - kCardChipPadRight - chipX);
        if (periodW <= avail) {
            pendingChips.push_back({id + ".period", periodW, periodText,
                                    t.colors.primaryText});
            chipX += periodW + 6.0f;
        }
    }

    // tags chip（前 2 个 + 超出 +N；完整编辑在详情弹窗）
    // 归档列卡片显示归档时间戳（muted textTertiary，pill 形）
    const bool showArchivedChip = colIndex >= 0 &&
        static_cast<size_t>(colIndex) < v.columns.size() &&
        v.columns[static_cast<size_t>(colIndex)].kind == "archive" &&
        task.archivedAt.has_value();
    if (showArchivedChip) {
        // 原型 chip 格式：MM-DD 归档（formatDue 复用同一日期口径）
        const std::string archText = formatDue(task.archivedAt.value()) + " 归档";
        const float archW = chipWidth(archText);
        const float avail = std::max(0.0f, width - kCardChipPadRight - chipX);
        if (archW <= avail) {
            pendingChips.push_back({id + ".archived", archW, archText,
                                    t.colors.textSecondary});
        }
    }
    if (!task.tags.empty()) {
        size_t shown = 0;
        for (size_t ti = 0; ti < task.tags.size() && shown < 2; ++ti) {
            const float tw = chipWidth(task.tags[ti]);
            if (chipX + tw > width - kCardChipPadRight) break;
            pendingChips.push_back({id + ".tag." + std::to_string(ti), tw,
                                    task.tags[ti], t.colors.info});
            chipX += tw + 6.0f;
            ++shown;
        }
        if (task.tags.size() > shown) {
            const std::string more = "+" + std::to_string(task.tags.size() - shown);
            const float moreW = chipWidth(more);
            // 放不下就不画
            if (chipX + moreW <= width - kCardChipPadRight) {
                pendingChips.push_back({id + ".tag.more", moreW, more,
                                        t.colors.textTertiary});
            }
        }
    }

    // 内容组垂直居中：组 = 标题（1..2 行）+（有 chip 或文档图标时）chip 行（常量全走 todo_ui_logic.h）
    const bool chipRow = !pendingChips.empty() || docIconFits;
    // 标题两行硬截断：行数（1..2）由 EUI-NEO 同一排版规则测得（maxLines 封顶），
    // 组顶随真实行数居中；字体不可用（测高 0）退 1 行
    const float titleW = width - 2.0f * kCardPadX;
    core::TextStyle titleMeasure;
    titleMeasure.text = task.title;
    titleMeasure.fontSize = t.sizes.fontSizeBody;
    titleMeasure.fontWeight = 600;
    titleMeasure.lineHeight = kCardTitleLineH;
    titleMeasure.wrap = true;
    titleMeasure.maxWidth = titleW;
    titleMeasure.overflow = core::TextOverflow::Clip;
    titleMeasure.maxLines = kCardTitleMaxLines;
    const float measuredTitleH = core::TextPrimitive::measureTextSize(titleMeasure).y;
    const int titleLines = std::clamp(
        static_cast<int>(std::lround(measuredTitleH / kCardTitleLineH)), 1,
        kCardTitleMaxLines);
    const float titleH = kCardTitleLineH * static_cast<float>(titleLines);
    const float groupTop = cardContentGroupTop(chipRow, titleLines);
    const float chipY = y + groupTop + titleH + kCardTitleToChipGap;

    // 文档小图标（chip 行首）：纯提示，不挂 onClick（跳转只从详情弹窗进）
    if (docIconFits) {
        ui.text(id + ".docicon")
            .position(kCardChipPadX, chipY)
            .size(kDocIconW, kChipHeight)
            .icon(0xF15B)  // fa-file
            .fontSize(t.sizes.fontSizeBody - 1.0f)
            .lineHeight(kChipHeight)
            .horizontalAlign(eui::HorizontalAlign::Center)
            .color(t.colors.textTertiary)
            .opacity(finalCardOpacity)
            .build();
        // C-1：关联文档图标说明（完整相对路径，只提示不可点）
        components::tooltip(ui, id + ".docicon.tooltip")
            .theme(componentTheme)
            .source(id + ".docicon")
            .anchor(kCardChipPadX + kDocIconW * 0.5f, chipY + kChipHeight * 0.5f)
            .bounds(width, kCardHeight)
            .minWidth(140.0f)
            .maxWidth(320.0f)
            .value("关联文档：" + task.docPath)
            .build();
    }

    // 序号徽章已移除（§4 卡片构成 = 标题+优先级+截止，不含序号）；标题可用全宽
    // 标题换行最多 2 行，超出整行丢弃（硬截断、无省略号）；overflow 必须 Clip（Ellipsis 只在 !wrap 生效）
    ui.text(id + ".title")
        .position(kCardPadX, y + groupTop)
        .size(titleW, titleH)
        .text(task.title)
        .fontSize(t.sizes.fontSizeBody)
        .lineHeight(kCardTitleLineH)
        .fontWeight(600)
        .horizontalAlign(eui::HorizontalAlign::Center)
        .wrap(true)
        .maxLines(kCardTitleMaxLines)
        .maxWidth(titleW)
        .overflow(core::TextOverflow::Clip)
        // S3.3：逾期标题红；归档标题二级灰（textSecondary）；常规标题走主题一级文字
        .color(isArchiveCard ? t.colors.textSecondary
                             : (overdueTint ? t.colors.errorText
                                            : t.colors.textPrimary))
        // done 0.78：textPrimary 压白卡 7.2:1（0.6 仅 4.04，低于正文 4.5 档）
        .opacity(done ? 0.78f : finalCardOpacity)
        .build();
    // C-1：标题省略时悬停看全文（tooltip 挂标题 hover，不占布局）
    if (!task.title.empty()) {
        components::tooltip(ui, id + ".title.tooltip")
            .theme(componentTheme)
            .source(id + ".title")
            .value(task.title)
            .anchor(width * 0.5f, groupTop + titleH * 0.5f)
            .bounds(width, kCardHeight)
            .minWidth(140.0f)
            .maxWidth(360.0f)
            .build();
    }

    // chip 行按清单绘制（x 从左往右，y 随内容组；左内边距 16→10）
    float drawX = kCardChipPadX;
    for (const auto& chip : pendingChips) {
        drawChip(ui, chip.id, drawX, chipY, chip.w, t, chip.text, chip.fg,
                 t.colors.hover, finalCardOpacity);
        drawX += chip.w + 6.0f;  // 自适应宽 + 6 间距
    }

    // 完成打勾（标题行尾角标：y 随标题行走内容组顶）。UAT6 misc2：角标 24→16px、
    // 右缘随 chip 右边距右移（width-36 → width-24）；标题框右缘（width-28）到
    // 角标左缘（width-24）保持 4px 间隙，让位公式同文件头常量注释。
    if (done) {
        ui.text(id + ".done")
            .position(width - kCardChipPadRight - kCardDoneBadgeW, y + groupTop)
            .size(kCardDoneBadgeW, core::theme::scaled(kCardTitleLineH))
            .icon(0xF00C)  // fa-check（✓ 字符混排正文不可行，走 icon 通道）
            .fontSize(t.sizes.fontSizeBody - 1.0f)
            .lineHeight(core::theme::scaled(kCardTitleLineH))
            .horizontalAlign(eui::HorizontalAlign::Center)
            .color(t.colors.success)
            .fontWeight(700)  // 老板 2026-11-18 裁决豁免：完成角标保留 700
            .opacity(finalCardOpacity)
            .build();
    }

        })
        .build();
        })  // need338：整卡 wrapper（.jelly）content 收口
        .build();
}

// 副本透明度 0.85：插入位占位条与跟手副本几何重叠，全不透明会把条吃掉；0.85 让条透出且保住「实体被拎起」观感
constexpr float kDragGhostAlpha = 0.85f;
// 副本 z = 100：> 看板子树内最大 z、< 弹窗栈底（PopupStack::kBaseZ = 1000）——否则被列盖住或压住弹窗
constexpr int kDragGhostZIndex = 100;

// 页面级副本而非列内卡片 translate：列内容在 scrollView 根 stack 里无条件 .clip()，列内 translate
// 跨列拖时被切；页面顶层 root 一步解决被目标列盖住与被源列 0.6 调暗吃掉。只画底 + 标题，副本不可交互
void drawDragGhost(eui::Ui& ui, const core::theme::Tokens& t,
                   const BoardView& v, const BoardPlate& plate) {
    if (!v.dragGhostOn) return;
    const float w = plate.cardW;  // 本帧 drawCard 写入的 compose 卡宽
    if (w <= 0.0f) return;        // 无卡片几何（错误态/空板）→ 无可拖对象
    const Task* task = findTask(v.tasks, v.dragTaskId);
    if (task == nullptr) return;

    ui.stack("todo.dragghost")
        .position(v.dragGhostX, v.dragGhostY)
        .size(w, kCardHeight)
        .zIndex(kDragGhostZIndex)
        .opacity(kDragGhostAlpha)
        .content([&] {
            // 骨架复用 card 组件（与真卡同一份 radius/panelShadow/token）
            // 骨架底透明：卡面唯一载体 = 内层 .bg（否则不透明默认底会把半透垫实）
            components::card(ui, "todo.dragghost.card")
                .position(0.0f, 0.0f)
                .size(w, kCardHeight)
                .radius(t.sizes.radius)
                .color(eui::Color{0.0f, 0.0f, 0.0f, 0.0f})
                .theme(core::theme::componentTokensWeChat(t))
                .padding(0.0f)
                .border(0.0f, t.colors.borderDefault)
                .content([&] {
            // S3.3：副本匹配新卡风——白底 + Sm 阴影（同 drawCard；need368 优先级
            // 色条已删）；H16：副本底同真卡走优先级浅染（cardFaceColor）
                    const auto ghostComponentTheme = core::theme::componentTokensWeChat(t);
                    ui.rect("todo.dragghost.bg")
                        .position(0.0f, 0.0f)
                        .size(w, kCardHeight)
                        .color(cardFaceColor(task->priority, t))
                        .shadow(components::theme::shadow(ghostComponentTheme, 3.0f, 1.0f, 0.06f, 0.03f))
                        .border(1.0f, t.colors.borderDefault)
                        .radius(8.0f)
                        .build();
                    // 标题同真卡契约（两行换行硬截断、无省略号），组顶按实测行数居中；副本不画 chips
                    const float ghostTitleW = w - 2.0f * kCardPadX;
                    core::TextStyle ghostTitleMeasure;
                    ghostTitleMeasure.text = task->title;
                    ghostTitleMeasure.fontSize = t.sizes.fontSizeBody - 1.0f;
                    ghostTitleMeasure.fontWeight = 600;
                    ghostTitleMeasure.lineHeight = kCardTitleLineH;
                    ghostTitleMeasure.wrap = true;
                    ghostTitleMeasure.maxWidth = ghostTitleW;
                    ghostTitleMeasure.overflow = core::TextOverflow::Clip;
                    ghostTitleMeasure.maxLines = kCardTitleMaxLines;
                    const float ghostMeasuredH =
                        core::TextPrimitive::measureTextSize(ghostTitleMeasure).y;
                    const int ghostTitleLines = std::clamp(
                        static_cast<int>(std::lround(ghostMeasuredH / kCardTitleLineH)), 1,
                        kCardTitleMaxLines);
                    const float ghostTitleH =
                        kCardTitleLineH * static_cast<float>(ghostTitleLines);
                    ui.text("todo.dragghost.title")
                        .position(kCardPadX, cardContentGroupTop(false, ghostTitleLines))
                        .size(ghostTitleW, ghostTitleH)
                        .text(task->title)
                        .fontSize(t.sizes.fontSizeBody - 1.0f)
                        .lineHeight(kCardTitleLineH)
                        .fontWeight(600)
                        .horizontalAlign(eui::HorizontalAlign::Center)
                        .wrap(true)
                        .maxLines(kCardTitleMaxLines)
                        .maxWidth(ghostTitleW)
                        .overflow(core::TextOverflow::Clip)
                        .color(t.colors.textPrimary)
                        .build();
                })
                .build();
        })
        .build();
}

} // namespace module::todo::ui
