// 智能体任务详情弹窗：接入 ui_kit::drawDialogShell 标准壳与 6 个聚焦子函数。
// 布局契约：标准壳头/底固定、内容区顶锚定事实带 + 下划线 Tab、主体为唯一内滚区；
// 所有列宽与行高均由文本度量与字号派生，不使用字面像素列宽或行高。
#include "agent_module.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <iterator>
#include <string>
#include <vector>

#include <components/button.h>
#include <components/scrollview.h>
#include <components/theme.h>
#include <core/render/text.h>
#include <core/window/window_backend.h>
#include <eui/dsl_layout.h>
#include <eui/dsl_shapes.h>
#include <eui/dsl_text.h>
#include <ui_kit/dialog_shell.h>
#include <ui_kit/metrics.h>
#include <ui_kit/text_metrics.h>
#include <ui_kit/toast.h>

#include "core/component_theme.h"
#include "core/logging.h"
#include "core/router.h"
#include "core/theme.h"
#include "core/time.h"
#include "module_agent/agent_time_text.h"
#include "module_agent/agent_ui_shared.h"
#include "module_agent/message_blocks.h"
#include "module_agent/task_draft_parse.h"
#include "module_agent/trigger_config.h"
#include "platform/tool_kit.h"

namespace module::agent {

namespace {

constexpr eui::Color kTransparent{0.0f, 0.0f, 0.0f, 0.0f};
constexpr float kFactGapY = 8.0f;
constexpr float kTabGapY = 12.0f;
constexpr float kCardPadX = 14.0f;
constexpr float kCardPadY = 12.0f;
constexpr float kCardGap = 8.0f;
constexpr float kGroupGap = 14.0f;
constexpr float kSectionGap = 12.0f;

float factStripHeight(const core::theme::Tokens& t) {
    return std::max(40.0f, std::ceil(t.sizes.fontSizeBody * 2.7f));
}
float tabBarHeight(const core::theme::Tokens& t) {
    return std::max(36.0f, std::ceil(t.sizes.fontSizeBody * 2.4f));
}
float statusPillHeight(const core::theme::Tokens& t) {
    return std::max(22.0f, std::ceil(t.sizes.fontSizeSmall * 1.75f));
}
// 概览卡带顶细分隔线的分段行高（触发来源行 / 计划对照行估高与绘制共用）
float detailDividerSectionHeight(const core::theme::Tokens& t) {
    return 1.0f + 8.0f + statusPillHeight(t);
}
float dayHeaderHeight(const core::theme::Tokens& t) {
    return std::max(20.0f, std::ceil(t.sizes.fontSizeSmall * 1.5f));
}
float msgsHeaderHeight(const core::theme::Tokens& t) {
    return std::max(42.0f, std::ceil(t.sizes.fontSizeBody * 2.8f));
}
float detailActionBtnHeight(const core::theme::Tokens& t) {
    return std::max(26.0f, std::ceil(t.sizes.fontSizeSmall * 2.1f));
}
// 错误卡「上下滚动查看全文」提示行高（概览估高与绘制共用）
float errScrollHintLh() {
    return std::ceil(core::theme::scaled(11.0f) * 1.4f);
}
// 执行消息行高（消息卡估高与绘制共用）
float messageLineHeight(const core::theme::Tokens& t) {
    return std::max(t.sizes.fontSizeSmall * 1.4f, 20.0f);
}
eui::Color cardSurface(const core::theme::Tokens& t) {
    return t.isDark ? t.colors.surfaceElevated : t.colors.background;
}
eui::Color errorSoftBg(const core::theme::Tokens& t) {
    return core::mixColor(t.colors.surface, t.colors.error, t.isDark ? 0.14f : 0.06f);
}

// 状态胶囊与状态字专用文字槽（浅底对比度 ≥4.5:1）
eui::Color statusTextColor(const std::string& status, const core::theme::Tokens& t) {
    if (status == "completed") return t.colors.successText;
    if (status == "failed") return t.colors.errorText;
    if (status == "limited") return t.colors.warningText;
    if (status == "running") return t.colors.info;
    return status.empty() ? t.colors.textTertiary : t.colors.textSecondary;
}

eui::Color statusPillBg(const std::string& status, const core::theme::Tokens& t) {
    if (status.empty()) return t.colors.hover;
    return core::mixColor(t.colors.surface, statusDotColor(status, t),
                          t.isDark ? 0.16f : 0.12f);
}

struct SelectedRunStyle {
    eui::Color accent;
    eui::Color bg;
    eui::Color border;
};

SelectedRunStyle selectedRunStyle(const std::string& status,
                                  const core::theme::Tokens& t) {
    if (status == "completed") {
        return {t.colors.success,
                core::mixColor(t.colors.surface, t.colors.success, t.isDark ? 0.14f : 0.06f),
                components::theme::withOpacity(t.colors.success, 0.35f)};
    }
    if (status == "failed") {
        return {t.colors.error,
                core::mixColor(t.colors.surface, t.colors.error, t.isDark ? 0.14f : 0.06f),
                components::theme::withOpacity(t.colors.error, 0.35f)};
    }
    if (status == "running") {
        return {t.colors.info,
                core::mixColor(t.colors.surface, t.colors.info, t.isDark ? 0.16f : 0.08f),
                components::theme::withOpacity(t.colors.info, 0.38f)};
    }
    if (status == "limited") {
        return {t.colors.warning,
                core::mixColor(t.colors.surface, t.colors.warning, t.isDark ? 0.14f : 0.08f),
                components::theme::withOpacity(t.colors.warning, 0.38f)};
    }
    return {t.colors.textTertiary, t.colors.hover, t.colors.borderDefault};
}

void drawFlexSpacer(eui::Ui& ui, const std::string& id) {
    ui.rect(id).height(1.0f).flexGrow(1.0f).color(kTransparent)
        .hitTestMode(core::dsl::HitTestMode::None).build();
}

void drawInlineText(eui::Ui& ui, const std::string& id, const std::string& txt,
                    float fs, int weight, float lh, eui::Color col,
                    bool passHit = false, float marginLeft = 0.0f) {
    auto b = ui.text(id);
    if (marginLeft > 0.0f) b.margin(marginLeft, 0.0f, 0.0f, 0.0f);
    b.text(txt).fontSize(fs).fontWeight(weight).lineHeight(lh)
        .verticalAlign(eui::VerticalAlign::Center).color(col).wrapContent();
    if (passHit) b.hitTestMode(core::dsl::HitTestMode::None);
    b.build();
}

void drawEllipsisText(eui::Ui& ui, const std::string& id, const std::string& txt,
                      float w, float h, float fs, int weight, eui::Color col) {
    ui.text(id).size(w, h).maxWidth(w).text(txt).fontSize(fs).fontWeight(weight)
        .lineHeight(h).wrap(false).overflow(core::TextOverflow::Ellipsis)
        .verticalAlign(eui::VerticalAlign::Center).color(col).build();
}

template <typename Fn>
void drawCardBox(eui::Ui& ui, const std::string& id, float w, float h,
                 eui::Color bg, eui::Color border, float radius, Fn&& body) {
    ui.stack(id).size(w, h).content([&] {
        ui.rect(id + ".bg").size(w, h).color(bg).radius(radius).border(1.0f, border).build();
        body();
    }).build();
}

std::vector<size_t> utf8Boundaries(const std::string& s) {
    std::vector<size_t> pos;
    pos.reserve(s.size() + 1);
    for (size_t i = 0; i < s.size();) {
        pos.push_back(i);
        const unsigned char c = static_cast<unsigned char>(s[i]);
        size_t step = 1;
        if ((c & 0xE0u) == 0xC0u) step = 2;
        else if ((c & 0xF0u) == 0xE0u) step = 3;
        else if ((c & 0xF8u) == 0xF0u) step = 4;
        i = std::min(s.size(), i + step);
    }
    pos.push_back(s.size());
    return pos;
}

struct WrappedTextResult {
    std::string text;
    int lineCount = 0;
    bool truncated = false;
};

// 按渲染引擎实际像素宽折行；maxLines > 0 时超出即在末行尾加「…」并置 truncated=true
WrappedTextResult wrapTextToWidth(const std::string& raw, float maxW,
                                  float fontSize, int weight, int maxLines) {
    WrappedTextResult res;
    if (raw.empty()) return res;
    const float limitW = std::max(24.0f, maxW);
    std::vector<std::string> lines;
    size_t paraStart = 0;
    bool hitLimit = false;

    while (paraStart <= raw.size() && !hitLimit) {
        const size_t nl = raw.find('\n', paraStart);
        const size_t paraEnd = (nl == std::string::npos) ? raw.size() : nl;
        std::string para = raw.substr(paraStart, paraEnd - paraStart);
        if (!para.empty() && para.back() == '\r') para.pop_back();

        if (para.empty()) {
            lines.emplace_back();
            if (maxLines > 0 && static_cast<int>(lines.size()) > maxLines) {
                hitLimit = true;
                break;
            }
        } else {
            const auto bounds = utf8Boundaries(para);
            const size_t cpCount = bounds.size() - 1;
            for (size_t idx = 0; idx < cpCount;) {
                const std::string rest = para.substr(bounds[idx]);
                if (core::TextPrimitive::measureTextWidth(rest, "", fontSize, weight) <= limitW) {
                    lines.push_back(rest);
                    idx = cpCount;
                } else {
                    size_t lo = idx + 1, hi = cpCount;
                    while (lo < hi) {
                        const size_t mid = lo + (hi - lo + 1) / 2;
                        const std::string slice = para.substr(bounds[idx], bounds[mid] - bounds[idx]);
                        if (core::TextPrimitive::measureTextWidth(slice, "", fontSize, weight) <= limitW)
                            lo = mid;
                        else
                            hi = mid - 1;
                    }
                    lines.push_back(para.substr(bounds[idx], bounds[lo] - bounds[idx]));
                    idx = lo;
                }
                if (maxLines > 0 && static_cast<int>(lines.size()) > maxLines) {
                    hitLimit = true;
                    break;
                }
            }
        }
        if (nl == std::string::npos) break;
        paraStart = nl + 1;
    }

    if (hitLimit && maxLines > 0) {
        res.truncated = true;
        lines.resize(static_cast<size_t>(maxLines));
        std::string& last = lines.back();
        const auto bounds = utf8Boundaries(last);
        size_t cut = bounds.size() - 1;
        while (cut > 0) {
            std::string cand = last.substr(0, bounds[cut]) + "…";
            if (core::TextPrimitive::measureTextWidth(cand, "", fontSize, weight) <= limitW) {
                last = std::move(cand);
                break;
            }
            --cut;
        }
        if (cut == 0) last = "…";
    }

    res.lineCount = static_cast<int>(lines.size());
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i > 0) res.text += '\n';
        res.text += lines[i];
    }
    return res;
}

float measureStatusPillWidth(const std::string& label, const core::theme::Tokens& t) {
    return 16.0f + 6.0f + 5.0f + ui_kit::cachedTextWidth(label, t.sizes.fontSizeSmall, 600.0f);
}

void drawStatusPill(eui::Ui& ui, const std::string& pillId, const std::string& dotId,
                    const std::string& textId, const std::string& status,
                    const std::string& label, const core::theme::Tokens& t) {
    const float fsS = t.sizes.fontSizeSmall;
    const float pillH = statusPillHeight(t);
    const float pillW = measureStatusPillWidth(label, t);
    const eui::Color dotColor = status.empty() ? t.colors.textTertiary : statusDotColor(status, t);

    ui.stack(pillId).size(pillW, pillH).hitTestMode(core::dsl::HitTestMode::None).content([&] {
        ui.rect(pillId + ".bg").size(pillW, pillH).color(statusPillBg(status, t))
            .radius(t.sizes.radiusPill).hitTestMode(core::dsl::HitTestMode::None).build();
        ui.row(pillId + ".row").size(pillW, pillH).padding(8.0f, 0.0f).gap(5.0f)
            .alignItems(eui::Align::CENTER).hitTestMode(core::dsl::HitTestMode::None).content([&] {
                ui.rect(dotId).size(6.0f, 6.0f).color(dotColor).radius(3.0f)
                    .hitTestMode(core::dsl::HitTestMode::None).build();
                drawInlineText(ui, textId, label, fsS, 600, pillH,
                               statusTextColor(status, t), true);
            }).build();
    }).build();
}

// 紧凑次级/描边按钮：onClick 同挂 .bg 与文本，兼顾真指针与无头按文本 id 触发
void drawCompactButton(eui::Ui& ui, const std::string& id, const std::string& label,
                       float btnH, float padX, float minW, bool outlinedPrimary,
                       bool enabled, const core::theme::Tokens& t,
                       std::function<void()> onClick) {
    const float fsS = t.sizes.fontSizeSmall;
    const float btnW = std::max(minW, ui_kit::cachedTextWidth(label, fsS, 600.0f) + padX * 2.0f);
    const eui::Color baseBg = outlinedPrimary ? t.colors.surface : t.colors.surfaceElevated;
    const eui::Color hoverBg = outlinedPrimary ? t.colors.primarySoftBg : t.colors.hover;
    const eui::Color borderCol = outlinedPrimary ? t.colors.primary : t.colors.borderDefault;
    const eui::Color txtCol = !enabled
        ? t.colors.textDisabled
        : (outlinedPrimary ? t.colors.primaryText : t.colors.textPrimary);

    ui.stack(id + ".wrap").size(btnW, btnH).content([&] {
        auto bg = ui.rect(id + ".bg").size(btnW, btnH)
            .states(baseBg, enabled ? hoverBg : baseBg, enabled ? t.colors.active : baseBg)
            .radius(t.sizes.radiusSmall).border(1.0f, borderCol).pressedScale(0.96f);
        if (enabled && onClick) bg.onClick(onClick);
        bg.build();

        auto txt = ui.text(id).size(btnW, btnH).text(label).fontSize(fsS).fontWeight(600)
            .lineHeight(btnH).horizontalAlign(eui::HorizontalAlign::Center)
            .verticalAlign(eui::VerticalAlign::Center).color(txtCol)
            .hitTestMode(core::dsl::HitTestMode::None);
        if (enabled && onClick) txt.onClick(onClick);
        txt.build();
    }).build();
}

void drawTextButton(eui::Ui& ui, const std::string& id, const std::string& label,
                    float fontSize, eui::Color textColor, bool enabled,
                    const core::theme::Tokens& t, std::function<void()> onClick) {
    const float btnH = std::max(22.0f, std::ceil(fontSize * 1.75f));
    const float btnW = ui_kit::cachedTextWidth(label, fontSize, 600.0f) + 8.0f;
    ui.stack(id + ".wrap").size(btnW, btnH).content([&] {
        auto bg = ui.rect(id + ".bg").size(btnW, btnH)
            .states(kTransparent, enabled ? t.colors.hover : kTransparent,
                    enabled ? t.colors.active : kTransparent)
            .radius(t.sizes.radiusSmall).pressedScale(0.96f);
        if (enabled && onClick) bg.onClick(onClick);
        bg.build();

        auto txt = ui.text(id).size(btnW, btnH).text(label).fontSize(fontSize).fontWeight(600)
            .lineHeight(btnH).horizontalAlign(eui::HorizontalAlign::Center)
            .verticalAlign(eui::VerticalAlign::Center)
            .color(enabled ? textColor : t.colors.textDisabled)
            .hitTestMode(core::dsl::HitTestMode::None);
        if (enabled && onClick) txt.onClick(onClick);
        txt.build();
    }).build();
}

std::string detailScheduleText(const AgentTaskRow& task) {
    if (task.triggerType == "schedule") {
        const std::string cron = cronTextOf(task);
        return cron.empty() ? std::string("（未设置）") : cron;
    }
    if (task.triggerType == "once") {
        const std::string onceText = onceTextOf(task);
        return onceText.empty() ? std::string("（未设置）") : onceText;
    }
    if (task.triggerType == "event") {
        auto cfg = decodeTriggerConfig(task.triggerConfig);
        if (cfg.isOk() && !cfg.value().events.empty()) {
            std::string joined;
            for (const std::string& ev : cfg.value().events) {
                std::string label = ev;
                for (int i = 0; i < kEventCount; ++i) {
                    if (ev == kEventNames[i]) { label = kEventLabels[i]; break; }
                }
                if (!joined.empty()) joined += " / ";
                joined += label;
            }
            return joined;
        }
        return std::string("（未设置）");
    }
    return std::string("—");
}

std::string formatRunDurationLabel(const AgentRunRow& run, int64_t nowSec, bool withPrefix) {
    if (run.status == "running") {
        return "进行中 " + formatRunDurationText(std::max<int64_t>(0, nowSec - run.startedAt));
    }
    const int64_t secs = run.endedAt ? std::max<int64_t>(0, *run.endedAt - run.startedAt) : 0;
    const std::string dur = formatRunDurationText(secs);
    return withPrefix ? ("耗时 " + dur) : dur;
}

std::string formatRunSummarySlot(const AgentRunRow& run) {
    if (run.iterations <= 0 && (!run.outputTokens || *run.outputTokens <= 0)) return {};
    std::string out;
    if (run.iterations > 0) out = "迭代 " + std::to_string(run.iterations);
    if (run.outputTokens && *run.outputTokens > 0) {
        if (!out.empty()) out += "  ";
        out += "输出 " + formatTokenCount(*run.outputTokens);
    }
    return out;
}

std::string formatTokensPair(const AgentRunRow& run) {
    if (!run.inputTokens && !run.outputTokens) return "—";
    return (run.inputTokens ? formatTokenCount(*run.inputTokens) : std::string("—")) + " / " +
           (run.outputTokens ? formatTokenCount(*run.outputTokens) : std::string("—"));
}

struct RunCardMetrics {
    float mainRowH = 0.0f;
    float errLh = 0.0f;
    float errAvailW = 0.0f;
    float actionBtnH = 0.0f;
    bool hasErr = false;
    bool showHint = false;
    bool isExpanded = false;
    bool useInlineDivider = false;
    WrappedTextResult wrappedErr;
    float errBlockH = 0.0f;
    float cardH = 0.0f;
};

RunCardMetrics computeRunCardMetrics(const AgentRunRow& run, bool selected, bool expanded,
                                     float cardW, const core::theme::Tokens& t) {
    RunCardMetrics m;
    const float fsS = t.sizes.fontSizeSmall;
    m.mainRowH = std::max(statusPillHeight(t), std::ceil(core::theme::scaled(13.0f) * 1.45f));
    m.errLh = std::ceil(fsS * 1.5f);
    m.actionBtnH = detailActionBtnHeight(t);
    m.hasErr = run.error.has_value() && !run.error->empty();
    m.isExpanded = expanded;
    m.useInlineDivider = selected && run.status == "failed";

    const float innerW = std::max(40.0f, cardW - kCardPadX * 2.0f);
    if (m.hasErr) {
        m.showHint = needsClaudePageHint(*run.error);
        m.errAvailW = m.useInlineDivider ? innerW : std::max(40.0f, innerW - 20.0f);
        const WrappedTextResult collapsed = wrapTextToWidth(*run.error, m.errAvailW, fsS, 400, 2);
        if (expanded && collapsed.truncated) {
            m.wrappedErr = wrapTextToWidth(*run.error, m.errAvailW, fsS, 400, 0);
            m.wrappedErr.truncated = true;
        } else {
            m.wrappedErr = collapsed;
        }
        const float textH = std::max(m.errLh, static_cast<float>(m.wrappedErr.lineCount) * m.errLh);
        const float actionH = (m.showHint || m.wrappedErr.truncated) ? (6.0f + m.actionBtnH) : 0.0f;
        m.errBlockH = m.useInlineDivider ? (1.0f + 8.0f + textH + actionH)
                                         : (16.0f + textH + actionH);
    }
    m.cardH = kCardPadY * 2.0f + m.mainRowH + (m.hasErr ? (8.0f + m.errBlockH) : 0.0f);
    return m;
}

float estimateRunListNaturalHeight(const std::vector<AgentRunRow>* runs,
                                   const std::optional<int64_t>& selectedRunId,
                                   const std::set<int64_t>& expandedErrRunIds,
                                   int64_t nowSec, float contentW,
                                   const core::theme::Tokens& t) {
    const float fsS = t.sizes.fontSizeSmall;
    if (runs == nullptr || runs->empty()) {
        return std::ceil(core::theme::scaled(13.0f) * 1.5f) + std::ceil(fsS * 1.5f) +
               std::max(26.0f, std::ceil(fsS * 2.0f)) + 56.0f;
    }
    const float dayHeaderH = dayHeaderHeight(t);
    float total = 0.0f;
    std::string lastDay;
    const int64_t selId = selectedRunId.value_or(runs->front().id);
    for (const auto& run : *runs) {
        const std::string day = localDayLabel(run.startedAt, nowSec);
        if (day != lastDay) {
            if (!lastDay.empty()) total += kGroupGap;
            lastDay = day;
            total += dayHeaderH + kCardGap;
        } else {
            total += kCardGap;
        }
        total += computeRunCardMetrics(run, run.id == selId,
                                       expandedErrRunIds.count(run.id) > 0,
                                       contentW, t).cardH;
    }
    if (runs->size() >= static_cast<size_t>(kDetailRunListLimit)) {
        total += kCardGap + std::ceil(fsS * 1.5f) + 16.0f;
    }
    return total;
}

// 运行详情概览卡几何单一真源：估高（contentHeightProvider）与绘制共用，避免字段增减漂移
struct RunDetailOverviewMetrics {
    float innerW = 0.0f;
    bool use2x2 = false;
    float titleRowH = 0.0f;
    float cellLabelLh = 0.0f;
    float cellValLh = 0.0f;
    float cellH = 0.0f;
    float metricsH = 0.0f;
    float errLh = 0.0f;
    float errInnerW = 0.0f;
    float errHintBtnH = 0.0f;
    float errRawH = 0.0f;
    float errBodyH = 0.0f;
    float errCardH = 0.0f;
    bool hasErr = false;
    bool errScrollable = false;
    bool errShowHint = false;
    std::string srcLabel;
    bool hasSource = false;
    float sourceRowH = 0.0f;
    float sourceH = 0.0f;
    bool hasPlan = false;
    float planH = 0.0f;
    float overviewH = 0.0f;
};

RunDetailOverviewMetrics computeRunDetailOverviewMetrics(
    const AgentRunRow& selRun, const std::optional<RunPlanInfo>& plan,
    float contentW, const core::theme::Tokens& t) {
    RunDetailOverviewMetrics m;
    const float fs11 = core::theme::scaled(11.0f);
    const float fs13 = core::theme::scaled(13.0f);
    const float fs16 = core::theme::scaled(16.0f);
    m.innerW = std::max(80.0f, contentW - 28.0f);
    m.use2x2 = (m.innerW < 560.0f) || (core::theme::fontScale() >= 1.25f);
    m.titleRowH = std::max(statusPillHeight(t), std::ceil(fs16 * 1.4f));
    m.cellLabelLh = std::ceil(fs11 * 1.35f);
    m.cellValLh = std::ceil(fs13 * 1.4f);
    m.cellH = 16.0f + m.cellLabelLh + 4.0f + m.cellValLh;
    m.metricsH = m.use2x2 ? (m.cellH * 2.0f + 8.0f) : m.cellH;

    m.errLh = std::ceil(fs13 * 1.5f);
    const float errCapH = core::theme::scaled(140.0f);
    m.errInnerW = std::max(60.0f, m.innerW - 24.0f);
    m.errHintBtnH = detailActionBtnHeight(t);
    m.hasErr = selRun.error.has_value() && !selRun.error->empty();
    if (m.hasErr) {
        const auto wrapped = wrapTextToWidth(*selRun.error, m.errInnerW, fs13, 400, 0);
        m.errRawH = std::max(m.errLh, wrapped.lineCount * m.errLh);
        m.errScrollable = m.errRawH > errCapH;
        m.errBodyH = m.errScrollable ? errCapH : m.errRawH;
        m.errShowHint = needsClaudePageHint(*selRun.error);
        m.errCardH = 20.0f + 24.0f + 8.0f + m.errBodyH +
                     (m.errScrollable ? (4.0f + errScrollHintLh()) : 0.0f) +
                     (m.errShowHint ? (8.0f + m.errHintBtnH) : 0.0f);
    }

    m.srcLabel = triggerSourceLabel(selRun.triggerSource);
    m.hasSource = !m.srcLabel.empty();
    m.sourceRowH = statusPillHeight(t);
    m.sourceH = m.hasSource ? detailDividerSectionHeight(t) : 0.0f;
    m.hasPlan = plan.has_value() && plan->hasPlan;
    m.planH = m.hasPlan ? detailDividerSectionHeight(t) : 0.0f;
    m.overviewH = 28.0f + m.titleRowH + 12.0f + m.metricsH +
                  (m.hasSource ? (12.0f + m.sourceH) : 0.0f) +
                  (m.hasPlan ? (12.0f + m.planH) : 0.0f) +
                  (m.hasErr ? (12.0f + m.errCardH) : 0.0f);
    return m;
}

float estimateRunDetailNaturalHeight(const AgentRunRow* selRun,
                                     const std::optional<RunPlanInfo>& plan,
                                     bool messagesOpen,
                                     const std::vector<AgentMessageRow>& msgs,
                                     const std::set<int64_t>& expandedMsgSeqs,
                                     float contentW, const core::theme::Tokens& t) {
    if (selRun == nullptr) return 80.0f;
    const float fsS = t.sizes.fontSizeSmall;
    const RunDetailOverviewMetrics ov =
        computeRunDetailOverviewMetrics(*selRun, plan, contentW, t);
    float msgsCardH = msgsHeaderHeight(t);
    if (messagesOpen) {
        const float msgLh = messageLineHeight(t);
        const float msgW = std::max(80.0f, contentW - 28.0f);
        float bodyH = msgs.empty() ? std::ceil(fsS * 1.5f) : 0.0f;
        const float pad = core::theme::scaled(12.0f);
        for (size_t i = 0; i < msgs.size(); ++i) {
            if (i > 0) bodyH += 8.0f;
            bodyH += estimateMessageHeight(msgs[i], expandedMsgSeqs.count(msgs[i].seq) > 0,
                                           std::max(40.0f, msgW - 2.0f * pad), fsS, msgLh) + 2.0f * pad;
        }
        msgsCardH += 1.0f + 24.0f + bodyH;
    }
    return ov.overviewH + kSectionGap + msgsCardH;
}

float estimateTaskConfigNaturalHeight(const AgentTaskRow* taskRow, const std::string& problemV,
                                      bool showMcp, size_t mcpCount, bool expandedSysPrompt,
                                      float contentW, const core::theme::Tokens& t) {
    const float fsS = t.sizes.fontSizeSmall;
    const float fs13 = core::theme::scaled(13.0f);
    const float lhS = std::ceil(fsS * 1.5f);
    const float lh13 = std::ceil(fs13 * 1.5f);
    const float innerW = std::max(80.0f, contentW - 28.0f);

    float card1H = 28.0f + lh13 + 10.0f + 3.0f * lhS + 20.0f;
    if (!problemV.empty()) {
        const auto w = wrapTextToWidth("配置异常：" + problemV, innerW - 20.0f, fsS, 400, 0);
        card1H += 10.0f + 16.0f + std::max(lhS, w.lineCount * lhS);
    }
    const float blockInnerW = std::max(60.0f, innerW - 24.0f);
    const std::string goalStr = (taskRow && !taskRow->goal.empty()) ? taskRow->goal : std::string("—");
    const float goalH = 20.0f + lhS + 6.0f + std::max(lh13, wrapTextToWidth(goalStr, blockInnerW, fs13, 400, 0).lineCount * lh13);

    float sysH = 20.0f + lhS + 6.0f + lh13;
    if (taskRow && !taskRow->systemPrompt.empty()) {
        const auto collapsed = wrapTextToWidth(taskRow->systemPrompt, blockInnerW, fs13, 400, 5);
        const int lines = (expandedSysPrompt && collapsed.truncated)
            ? wrapTextToWidth(taskRow->systemPrompt, blockInnerW, fs13, 400, 0).lineCount
            : collapsed.lineCount;
        sysH = 20.0f + lhS + 6.0f + std::max(lh13, lines * lh13) + (collapsed.truncated ? 28.0f : 0.0f);
    }
    float mcpH = 0.0f;
    if (showMcp && mcpCount > 0) {
        const float rowsEst = std::max(1.0f, std::ceil(static_cast<float>(mcpCount) / 3.0f));
        mcpH = 10.0f + 20.0f + lhS + 6.0f + rowsEst * (statusPillHeight(t) + 6.0f);
    }
    return card1H + kSectionGap + (28.0f + lh13 + 10.0f + goalH + 10.0f + sysH + mcpH);
}

} // namespace

void AgentModule::closeTaskDetailLocal() {
    expandedErrRunIds_.clear();
    expandedSysPrompt_ = false;
    detailUiEpochTaskId_ = 0;
    closeTaskDetail();
}

void AgentModule::navigateToClaudeConfigSafe() {
    auto* router = ::core::appRouter();
    if (router != nullptr && router->isRegistered(::core::PageId::ClaudeProxy)) {
        closeTaskDetailLocal();
        router->navigateTo(::core::PageId::ClaudeProxy);
        return;
    }
    LOG_WARN("Agent: Claude 模块未注册，就地提示不跳转首页");
    toast_.show("无法跳转", "Claude 模块未启用，请在设置中开启");
}

// 1. 弹窗外壳接线：标准壳 + contentHeightProvider 内容驱动高度 + 6 子函数调度
void AgentModule::composeTaskDetailDialog(
    ::eui::Ui& ui, const ::eui::Screen& screen, const ::core::theme::Tokens& t,
    const components::theme::ThemeColorTokens& themeTokens) {
    if (!detailTaskId_) return;

    const int64_t taskId = *detailTaskId_;
    if (detailUiEpochTaskId_ != taskId) {
        expandedErrRunIds_.clear();
        expandedSysPrompt_ = false;
        detailUiEpochTaskId_ = taskId;
    }

    const AgentTaskRow* taskRow = detailTaskRow_ ? &(*detailTaskRow_) : nullptr;
    if (taskRow == nullptr) {
        for (const auto& r : tasks_) {
            if (r.id == taskId) { taskRow = &r; break; }
        }
    }

    const auto runsIt = taskRuns_.find(taskId);
    const std::vector<AgentRunRow>* runs = (runsIt != taskRuns_.end()) ? &runsIt->second : nullptr;
    const bool hasRuns = runs != nullptr && !runs->empty();
    const AgentRunRow* latestRun = hasRuns ? &runs->front() : nullptr;

    // 有界修剪：只保留当前可见 run 列表内的展开记录（上限 ≤20）
    for (auto it = expandedErrRunIds_.begin(); it != expandedErrRunIds_.end();) {
        bool keep = false;
        if (runs != nullptr) {
            for (const auto& r : *runs) {
                if (r.id == *it) { keep = true; break; }
            }
        }
        it = keep ? std::next(it) : expandedErrRunIds_.erase(it);
    }

    const AgentRunRow* selRun = nullptr;
    if (hasRuns) {
        if (selectedRunId_) {
            for (const auto& r : *runs) {
                if (r.id == *selectedRunId_) { selRun = &r; break; }
            }
        }
        if (selRun == nullptr) selRun = &runs->front();
    }

    const int64_t nowSec = deps_.schedulerNow ? deps_.schedulerNow() : core::time::nowUnix();
    if (taskRow != nullptr) {
        updateNextRunCache(*taskRow, latestRun, nowSec);
        if (selRun != nullptr) updateDetailPlanCache(*taskRow, *selRun);
    }

    const int activeTab = std::clamp(detailTab_, 0, 2);
    const bool runActive = isTaskRunActive(taskId);
    const bool stopping = runActive && isStopRequested(taskId);
    std::string configProblem;
    if (taskRow != nullptr) {
        const auto pit = taskTriggerProblems_.find(taskRow->id);
        if (pit != taskTriggerProblems_.end()) configProblem = pit->second;
    }
    const bool showMcp = taskRow != nullptr && taskShowsMcpTools(taskRow->id);
    if (activeTab == 2 && showMcp) ensureToolsCache(/*forceReload=*/false);

    ui_kit::DialogShellSpec spec;
    spec.id = "agent.dialog.detail";
    spec.width = ui_kit::DialogWidth::ExtraWide;
    spec.open = true;
    spec.title = (taskRow != nullptr && !taskRow->name.empty()) ? taskRow->name : std::string("任务详情");
    spec.cancel = {"关闭", [this] { closeTaskDetailLocal(); }, true};
    spec.confirm = {"编辑任务", [this, taskId] {
                        closeTaskDetailLocal();
                        openTaskEditor(taskId);
                    }, true};
    if (runActive) {
        spec.thirdAction = {stopping ? "正在停止…" : "停止运行",
                            [this, taskId] { requestStopRun(taskId); }, !stopping};
        spec.dangerThird = true;
    }
    spec.onOpenChange = [this](bool v) { if (!v) closeTaskDetailLocal(); };

    // 内容自然高驱动弹窗高，钳制在 [320, min(640, vh-96)]，消除单条记录下方死白
    spec.contentHeightProvider = [&](float contentW) -> float {
        const float bodyH = (activeTab == 0)
            ? estimateRunListNaturalHeight(runs, selectedRunId_, expandedErrRunIds_, nowSec, contentW, t)
            : (activeTab == 1)
                ? estimateRunDetailNaturalHeight(selRun, detailPlan_, messagesOpen_, detailMessages_,
                                                 expandedMsgSeqs_, contentW, t)
                : estimateTaskConfigNaturalHeight(taskRow, configProblem, showMcp, toolsCache_.size(),
                                                  expandedSysPrompt_, contentW, t);
        const float naturalContentH = factStripHeight(t) + kFactGapY + tabBarHeight(t) + kTabGapY + bodyH;
        const float chromeH = ui_kit::dialogHeaderH() + ui_kit::dialogFooterH() + ui_kit::dialogContentBottomGap();
        const float minTotalH = core::theme::scaled(320.0f);
        const float maxTotalH = std::min(core::theme::scaled(640.0f), std::max(0.0f, screen.height - 96.0f));
        const float targetTotalH = std::clamp(chromeH + naturalContentH, minTotalH, std::max(minTotalH, maxTotalH));
        return std::max(0.0f, targetTotalH - chromeH);
    };

    ui_kit::drawDialogShell(ui, screen, spec, t, themeTokens, [&](const ui_kit::DialogContentArea& area) {
        const float factH = factStripHeight(t);
        const float tabH = tabBarHeight(t);
        composeDetailFactStrip(ui, area.x, area.y, area.w, factH, taskRow, latestRun, t);
        const float tabY = area.y + factH + kFactGapY;
        composeDetailTabBar(ui, area.x, tabY, area.w, tabH, runs, selRun, t);
        const float bodyY = tabY + tabH + kTabGapY;
        const float bodyH = std::max(0.0f, area.y + area.h - bodyY);
        if (activeTab == 0) {
            composeRunListTab(ui, area.x, bodyY, area.w, bodyH, runs, taskRow, runActive, nowSec, t, themeTokens);
        } else if (activeTab == 1) {
            composeRunDetailTab(ui, area.x, bodyY, area.w, bodyH, taskRow, runs, selRun, nowSec, t, themeTokens);
        } else {
            composeTaskConfigTab(ui, area.x, bodyY, area.w, bodyH, taskRow, t, themeTokens);
        }
    });
}

// 2. 40px 事实带：状态胶囊（唯一）+ 触发与下次（手动隐藏下次）+ 近 7 天统计（受限=0 隐藏）
void AgentModule::composeDetailFactStrip(::eui::Ui& ui, float x, float y, float w, float h,
                                         const AgentTaskRow* taskRow, const AgentRunRow* latestRun,
                                         const ::core::theme::Tokens& t) {
    const float fsS = t.sizes.fontSizeSmall;
    const std::string statusKey = latestRun ? latestRun->status : std::string();
    const std::string statusLabel = latestRun ? runStatusText(latestRun->status) : std::string("未运行");

    std::string triggerText = "—", nextText;
    eui::Color triggerColor = t.colors.textSecondary;
    eui::Color nextColor = t.colors.textPrimary;
    if (taskRow != nullptr) {
        const auto pit = taskTriggerProblems_.find(taskRow->id);
        const bool hasProblem = pit != taskTriggerProblems_.end() && !pit->second.empty();
        if (taskRow->triggerType == "manual") {
            triggerText = "手动触发";
        } else if (taskRow->triggerType == "resident") {
            triggerText = "常驻监听";
        } else if (taskRow->triggerType == "once") {
            const std::string onceText = onceTextOf(*taskRow);
            if (latestRun != nullptr && latestRun->status != "running") {
                triggerText = "一次性任务";
            } else {
                triggerText = "一次性";
                if (hasProblem) {
                    nextText = "配置异常";
                    nextColor = t.colors.errorText;
                } else if (!onceText.empty()) {
                    nextText = "计划 " + onceText;
                } else if (nextRunText_ && !nextRunText_->value.empty()) {
                    nextText = "计划 " + nextRunText_->value;
                }
            }
        } else if (taskRow->triggerType == "schedule" || taskRow->triggerType == "daily") {
            const std::string rule = detailScheduleText(*taskRow);
            triggerText = (taskRow->triggerType == "schedule" && !rule.empty() && rule != "—")
                ? ("定时 " + rule)
                : triggerLabelOf(taskRow->triggerType);
            if (hasProblem) {
                triggerColor = t.colors.errorText;
                nextText = "配置异常";
                nextColor = t.colors.errorText;
            } else if (nextRunText_ && !nextRunText_->value.empty()) {
                nextText = "下次 " + nextRunText_->value;
                if (nextRunText_->tone == TextTone::Error) nextColor = t.colors.errorText;
                else if (nextRunText_->tone == TextTone::Warning) nextColor = t.colors.warningText;
                else if (nextRunText_->tone == TextTone::Muted) nextColor = t.colors.textTertiary;
            }
        } else {
            triggerText = triggerLabelOf(taskRow->triggerType);
            if (hasProblem) triggerColor = t.colors.errorText;
        }
    }

    const bool summaryFailed = !runSummariesError_.empty();
    int64_t ok7d = 0, fail7d = 0, lim7d = 0;
    if (!summaryFailed && taskRow != nullptr) {
        const auto sit = runSummaries_.find(taskRow->id);
        if (sit != runSummaries_.end()) {
            ok7d = sit->second.okRuns7d;
            fail7d = sit->second.failedRuns7d;
            lim7d = sit->second.limitedRuns7d;
        }
    }
    const std::string okStr = "成功 " + std::to_string(ok7d);
    const std::string failStr = "失败 " + std::to_string(fail7d);
    const std::string limStr = "受限 " + std::to_string(lim7d);
    const float statsW = summaryFailed
        ? ui_kit::cachedTextWidth("统计读取失败", fsS, 600.0f)
        : (ui_kit::cachedTextWidth("近 7 天", fsS, 400.0f) + 8.0f +
           ui_kit::cachedTextWidth(okStr, fsS, 600.0f) + 8.0f +
           ui_kit::cachedTextWidth(failStr, fsS, 600.0f) +
           (lim7d > 0 ? (8.0f + ui_kit::cachedTextWidth(limStr, fsS, 600.0f)) : 0.0f));
    const float midAvailW = std::max(0.0f, w - 24.0f - measureStatusPillWidth(statusLabel, t) - 31.0f - statsW);

    ui.stack("agent.dialog.detail.fact").position(x, y).size(w, h).content([&] {
        ui.rect("agent.dialog.detail.fact.bg").size(w, h).color(cardSurface(t))
            .radius(t.sizes.radius).border(1.0f, t.colors.borderDefault).build();
        ui.row("agent.dialog.detail.fact.row").size(w, h).padding(12.0f, 0.0f).gap(10.0f)
            .alignItems(eui::Align::CENTER).content([&] {
                drawStatusPill(ui, "agent.dialog.detail.fact.status",
                               "agent.dialog.detail.fact.status.dot",
                               "agent.dialog.detail.fact.status.text", statusKey, statusLabel, t);
                ui.rect("agent.dialog.detail.fact.div").size(1.0f, 14.0f).color(t.colors.borderDefault).build();

                const std::string srcShort =
                    latestRun != nullptr ? triggerSourceShortLabel(latestRun->triggerSource)
                                         : std::string();
                const std::string sourceText =
                    srcShort.empty() ? std::string() : ("来源：" + srcShort);
                const eui::Color sourceColor =
                    (latestRun != nullptr && latestRun->triggerSource == "mcp_call")
                        ? t.colors.primaryText
                        : t.colors.textTertiary;

                ui.row("agent.dialog.detail.fact.mid").size(midAvailW, h).flexGrow(1.0f).flexShrink(1.0f)
                    .gap(6.0f).alignItems(eui::Align::CENTER).clip(true).content([&] {
                        const float nextW = nextText.empty() ? 0.0f : ui_kit::cachedTextWidth(nextText, fsS, 600.0f);
                        const float trigMaxW = nextText.empty() ? midAvailW : std::max(40.0f, midAvailW - nextW - 6.0f);
                        const float trigW = std::min(trigMaxW, ui_kit::cachedTextWidth(triggerText, fsS, 400.0f) + 2.0f);
                        drawEllipsisText(ui, "agent.dialog.detail.fact.trigger", triggerText,
                                         trigW, h, fsS, 400, triggerColor);
                        float usedW = trigW;
                        if (!nextText.empty() && midAvailW > usedW + 12.0f) {
                            const float nMaxW = std::max(0.0f, midAvailW - usedW - 6.0f);
                            const float nDrawW = std::min(nextW + 2.0f, nMaxW);
                            drawEllipsisText(ui, "agent.dialog.detail.fact.next", nextText,
                                             nDrawW, h, fsS, 600, nextColor);
                            usedW += 6.0f + nDrawW;
                        }
                        if (!sourceText.empty() && midAvailW > usedW + 12.0f) {
                            const float sMaxW = std::max(0.0f, midAvailW - usedW - 6.0f);
                            const float sW = std::min(
                                ui_kit::cachedTextWidth(sourceText, fsS, 400.0f) + 2.0f, sMaxW);
                            drawEllipsisText(ui, "agent.dialog.detail.fact.source", sourceText,
                                             sW, h, fsS, 400, sourceColor);
                        }
                    }).build();

                ui.row("agent.dialog.detail.fact.stats").wrapContent().gap(8.0f)
                    .alignItems(eui::Align::CENTER).content([&] {
                        if (summaryFailed) {
                            drawInlineText(ui, "agent.dialog.detail.fact.stats.error", "统计读取失败",
                                           fsS, 600, h, t.colors.errorText);
                        } else {
                            drawInlineText(ui, "agent.dialog.detail.fact.stats.label", "近 7 天",
                                           fsS, 400, h, t.colors.textTertiary);
                            drawInlineText(ui, "agent.dialog.detail.fact.stats.ok", okStr,
                                           fsS, 600, h, ok7d > 0 ? t.colors.successText : t.colors.textSecondary);
                            drawInlineText(ui, "agent.dialog.detail.fact.stats.failed", failStr,
                                           fsS, 600, h, fail7d > 0 ? t.colors.errorText : t.colors.textSecondary);
                            if (lim7d > 0) {
                                drawInlineText(ui, "agent.dialog.detail.fact.stats.limited", limStr,
                                               fsS, 600, h, t.colors.warningText);
                            }
                        }
                    }).build();
            }).build();
    }).build();
}

// 3. 36px 下划线 Tab 栏：2px primary 指示条贴合文字宽
void AgentModule::composeDetailTabBar(::eui::Ui& ui, float x, float y, float w, float h,
                                      const std::vector<AgentRunRow>* runs,
                                      const AgentRunRow* selRun,
                                      const ::core::theme::Tokens& t) {
    const float fsB = t.sizes.fontSizeBody;
    const int activeTab = std::clamp(detailTab_, 0, 2);
    const size_t runCount = runs ? runs->size() : 0;
    const std::string labels[3] = {
        runCount > 0 ? ("执行记录 (" + std::to_string(runCount) + ")") : std::string("执行记录"),
        selRun ? ("运行详情 #" + std::to_string(selRun->id)) : std::string("运行详情"),
        std::string("任务配置"),
    };

    ui.stack("agent.dialog.detail.nav").position(x, y).size(w, h).content([&] {
        ui.rect("agent.dialog.detail.nav.line").position(0.0f, h - 1.0f).size(w, 1.0f)
            .color(t.colors.borderMuted).build();
        ui.row("agent.dialog.detail.nav.row").size(w, h).gap(24.0f)
            .alignItems(eui::Align::CENTER).content([&] {
                for (int i = 0; i < 3; ++i) {
                    const bool active = (activeTab == i);
                    const std::string itemId = "agent.dialog.detail.nav.item." + std::to_string(i);
                    const float tabW = ui_kit::cachedTextWidth(labels[i], fsB, 600.0f) + 4.0f;
                    ui.stack(itemId).size(tabW, h).content([&] {
                        ui.rect(itemId + ".bg").size(tabW, h)
                            .states(kTransparent, t.colors.hover, t.colors.active)
                            .radius(t.sizes.radiusSmall).pressedScale(0.97f)
                            .onClick([this, i] { detailTab_ = i; }).build();
                        ui.text(itemId + ".text").size(tabW, h).text(labels[i]).fontSize(fsB)
                            .fontWeight(active ? 600 : 400).lineHeight(h)
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .verticalAlign(eui::VerticalAlign::Center)
                            .color(active ? t.colors.textPrimary : t.colors.textSecondary)
                            .hitTestMode(core::dsl::HitTestMode::None)
                            .onClick([this, i] { detailTab_ = i; }).build();
                        if (active) {
                            ui.rect(itemId + ".indicator").position(0.0f, h - 2.0f)
                                .size(tabW, 2.0f).color(t.colors.primary).radius(1.0f)
                                .hitTestMode(core::dsl::HitTestMode::None).build();
                        }
                    }).build();
                }
            }).build();
    }).build();
}

// 4a. 执行记录列表 Tab：按日分组 + 流式行卡 + 满 20 条显尾注
void AgentModule::composeRunListTab(
    ::eui::Ui& ui, float x, float y, float w, float h,
    const std::vector<AgentRunRow>* runs, const AgentTaskRow* taskRow,
    bool runActive, int64_t nowSec, const ::core::theme::Tokens& t,
    const components::theme::ThemeColorTokens& themeTokens) {
    const float fsS = t.sizes.fontSizeSmall;
    const float fs13 = core::theme::scaled(13.0f);

    if (runs == nullptr || runs->empty()) {
        const int64_t taskId = taskRow ? taskRow->id : *detailTaskId_;
        ui.column("agent.dialog.detail.runlist").position(x, y).size(w, h)
            .justifyContent(eui::Align::CENTER).alignItems(eui::Align::CENTER).gap(6.0f).content([&] {
                drawInlineText(ui, "agent.dialog.detail.empty", "暂无执行记录",
                               fs13, 600, std::ceil(fs13 * 1.5f), t.colors.textSecondary);
                drawInlineText(ui, "agent.dialog.detail.empty.sub", "点击下方按钮可立即试跑一次",
                               fsS, 400, std::ceil(fsS * 1.5f), t.colors.textTertiary);
                drawTextButton(ui, "agent.dialog.detail.empty.run", "立即运行一次",
                               fs13, t.colors.primaryText, !runActive, t, [this, taskId] {
                                   if (!isTaskRunActive(taskId)) startTask(taskId);
                               });
            }).build();
        return;
    }

    const int64_t selId = selectedRunId_.value_or(runs->front().id);
    std::string key = "agent.dialog.detail.runlist.v" + std::to_string(msgScrollVersion_) +
                      ".n" + std::to_string(runs->size()) + ".s" + std::to_string(selId) +
                      ".e" + std::to_string(expandedErrRunIds_.size()) + ".w" +
                      std::to_string(static_cast<int>(w)) + ".sc" +
                      std::to_string(static_cast<int>(std::lround(core::theme::fontScale() * 100.0f)));
    for (int64_t id : expandedErrRunIds_) key += "." + std::to_string(id);

    components::scrollView(ui, "agent.dialog.detail.runlist")
        .position(x, y).size(w, h).gap(0.0f).step(24.0f).theme(themeTokens).contentKey(key)
        .content([&](eui::Ui& inner, float cw, float) {
            std::vector<std::string> dayLabels;
            dayLabels.reserve(runs->size());
            std::map<std::string, int> dayCounts;
            for (const auto& r : *runs) {
                std::string d = localDayLabel(r.startedAt, nowSec);
                ++dayCounts[d];
                dayLabels.push_back(std::move(d));
            }

            const float dayHeaderH = dayHeaderHeight(t);
            std::string lastDay;
            int groupIdx = 0;
            for (size_t i = 0; i < runs->size(); ++i) {
                const AgentRunRow& run = (*runs)[i];
                const std::string& dayText = dayLabels[i];
                if (dayText != lastDay) {
                    const float topMargin = lastDay.empty() ? 0.0f : kGroupGap;
                    lastDay = dayText;
                    const std::string gid = "agent.dialog.detail.runlist.day." + std::to_string(groupIdx++);
                    inner.row(gid).size(cw, dayHeaderH).margin(0.0f, topMargin, 0.0f, kCardGap)
                        .gap(8.0f).alignItems(eui::Align::CENTER).content([&] {
                            drawInlineText(inner, gid + ".label", dayText, fsS, 600, dayHeaderH, t.colors.textSecondary);
                            drawInlineText(inner, gid + ".count", std::to_string(dayCounts[dayText]) + " 次",
                                           fsS, 400, dayHeaderH, t.colors.textTertiary);
                            inner.rect(gid + ".line").height(1.0f).flexGrow(1.0f).color(t.colors.borderMuted).build();
                        }).build();
                } else {
                    inner.rect("agent.dialog.detail.runlist.gap." + std::to_string(i))
                        .size(cw, kCardGap).color(kTransparent).hitTestMode(core::dsl::HitTestMode::None).build();
                }
                composeRunCard(inner, cw, i, run, run.id == selId, nowSec, t);
            }

            if (runs->size() >= static_cast<size_t>(kDetailRunListLimit)) {
                const float noteH = std::ceil(fsS * 1.5f) + 16.0f;
                inner.text("agent.dialog.detail.runlist.note").size(cw, noteH)
                    .margin(0.0f, kCardGap, 0.0f, 0.0f)
                    .text("仅保留最近 " + std::to_string(kDetailRunListLimit) + " 次执行记录")
                    .fontSize(fsS).fontWeight(400).lineHeight(noteH)
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .verticalAlign(eui::VerticalAlign::Center).color(t.colors.textTertiary).build();
            }
        }).build();
}

// 4b. 执行记录卡：流式左锚链（零字面列宽）+ 按 status 着色选中态 + 2 行省略原地展开错误带
void AgentModule::composeRunCard(::eui::Ui& inner, float cardW, size_t index,
                                 const AgentRunRow& run, bool selected, int64_t nowSec,
                                 const ::core::theme::Tokens& t) {
    const float fsS = t.sizes.fontSizeSmall;
    const float fsTime = core::theme::scaled(13.0f);
    const RunCardMetrics m = computeRunCardMetrics(
        run, selected, expandedErrRunIds_.count(run.id) > 0, cardW, t);

    const std::string rowId = "agent.dialog.detail.runlist." + std::to_string(index);
    const std::string statusText = runStatusText(run.status);
    const std::string timeText = formatLocalShortDateTime(run.startedAt);
    const std::string durText = formatRunDurationLabel(run, nowSec, true);
    const std::string summaryText = formatRunSummarySlot(run);
    const std::string idText = "#" + std::to_string(run.id);

    const SelectedRunStyle selStyle = selectedRunStyle(run.status, t);
    const bool showAccentBar = selected || run.status == "running";
    const eui::Color bgColor = selected ? selStyle.bg : cardSurface(t);
    const eui::Color borderColor = selected ? selStyle.border : t.colors.borderDefault;

    const float innerW = std::max(40.0f, cardW - kCardPadX * 2.0f);
    const float fixedW = measureStatusPillWidth(statusText, t) + 10.0f +
                         ui_kit::cachedTextWidth(timeText, fsTime, 400.0f) + 2.0f + 12.0f +
                         ui_kit::cachedTextWidth(durText, fsS, 600.0f) + 2.0f + 16.0f + 12.0f +
                         ui_kit::cachedTextWidth(idText, fsS, 400.0f) + 2.0f;
    // 「删除」文字钮（need#546）：在跑 run 没有删除面，不占位
    const float kRunDeleteBtnW = core::theme::scaled(44.0f);
    const float deleteW = run.status == "running" ? 0.0f : kRunDeleteBtnW;
    const float summaryAvailW = std::max(0.0f, innerW - fixedW - deleteW);

    inner.stack(rowId).size(cardW, m.cardH).clip(true).content([&] {
        inner.rect(rowId + ".bg").size(cardW, m.cardH)
            .states(bgColor, selected ? selStyle.bg : t.colors.hover, t.colors.active)
            .radius(t.sizes.radius).border(1.0f, borderColor).pressedScale(0.985f)
            .onClick([this, runId = run.id] {
                selectedRunId_ = runId;
                expandedMsgSeqs_.clear();
                autoExpandedSeq_.reset();
                messagesOpen_ = false;
                detailTab_ = 1;
                tasksDirty_ = true;
                ++msgScrollVersion_;
            }).build();

        if (showAccentBar) {
            inner.rect(rowId + ".accent").position(0.0f, 0.0f).size(3.0f, m.cardH)
                .color(selected ? selStyle.accent : statusDotColor(run.status, t))
                .hitTestMode(core::dsl::HitTestMode::None).build();
        }

        inner.column(rowId + ".body").position(kCardPadX, kCardPadY)
            .size(innerW, m.cardH - kCardPadY * 2.0f).gap(8.0f).content([&] {
                inner.row(rowId + ".main").size(innerW, m.mainRowH).gap(0.0f)
                    .alignItems(eui::Align::CENTER).hitTestMode(core::dsl::HitTestMode::None).content([&] {
                        drawStatusPill(inner, rowId + ".status.pill", rowId + ".dot",
                                       rowId + ".status", run.status, statusText, t);
                        drawInlineText(inner, rowId + ".time", timeText, fsTime, 400,
                                       m.mainRowH, t.colors.textPrimary, true, 10.0f);
                        drawInlineText(inner, rowId + ".duration", durText, fsS, 600, m.mainRowH,
                                       run.status == "running" ? t.colors.info : t.colors.textSecondary,
                                       true, 12.0f);
                        inner.text(rowId + ".summary").margin(16.0f, 0.0f, 0.0f, 0.0f)
                            .size(summaryAvailW, m.mainRowH).maxWidth(summaryAvailW)
                            .flexGrow(1.0f).flexShrink(1.0f)
                            .text(summaryAvailW >= 24.0f ? summaryText : std::string())
                            .fontSize(fsS).fontWeight(400).lineHeight(m.mainRowH).wrap(false)
                            .overflow(core::TextOverflow::Ellipsis)
                            .verticalAlign(eui::VerticalAlign::Center)
                            .color(t.colors.textTertiary)
                            .hitTestMode(core::dsl::HitTestMode::None).build();
                        drawInlineText(inner, rowId + ".id", idText, fsS, 400,
                                       m.mainRowH, t.colors.textTertiary, true, 12.0f);
                        if (deleteW > 0.0f) {
                            inner.text(rowId + ".del")
                                .size(deleteW, m.mainRowH)
                                .text("删除")
                                .fontSize(fsS)
                                .lineHeight(m.mainRowH)
                                .verticalAlign(eui::VerticalAlign::Center)
                                .color(t.colors.textTertiary)
                                .onClick([this, taskId = run.taskId, runId = run.id] {
                                    deleteRunRecord(taskId, runId);
                                })
                                .build();
                        }
                    }).build();

                if (m.hasErr) {
                    const float errTextH = std::max(m.errLh, m.wrappedErr.lineCount * m.errLh);
                    const bool hasActions = m.showHint || m.wrappedErr.truncated;
                    auto composeErrBody = [&](float padX, float topOffset) {
                        inner.column(rowId + ".errbox.col").position(padX, topOffset)
                            .size(m.errAvailW, errTextH + (hasActions ? (6.0f + m.actionBtnH) : 0.0f))
                            .gap(6.0f).content([&] {
                                inner.text(rowId + ".err").size(m.errAvailW, errTextH)
                                    .maxWidth(m.errAvailW).text(m.wrappedErr.text)
                                    .fontSize(fsS).fontWeight(400).lineHeight(m.errLh).wrap(true)
                                    .color(t.colors.errorText)
                                    .hitTestMode(core::dsl::HitTestMode::None).build();
                                if (hasActions) {
                                    inner.row(rowId + ".err.actions").size(m.errAvailW, m.actionBtnH)
                                        .alignItems(eui::Align::CENTER).content([&] {
                                            if (m.showHint) {
                                                drawCompactButton(inner, rowId + ".err.hint",
                                                                  "前往 Claude 配置", m.actionBtnH,
                                                                  10.0f, 0.0f, true, true, t,
                                                                  [this] { navigateToClaudeConfigSafe(); });
                                            }
                                            drawFlexSpacer(inner, rowId + ".err.spacer");
                                            if (m.wrappedErr.truncated) {
                                                drawTextButton(inner, rowId + ".err.expand",
                                                               m.isExpanded ? "收起" : "展开全文",
                                                               fsS, t.colors.errorText, true, t,
                                                               [this, runId = run.id] {
                                                                   if (expandedErrRunIds_.count(runId) > 0)
                                                                       expandedErrRunIds_.erase(runId);
                                                                   else
                                                                       expandedErrRunIds_.insert(runId);
                                                                   ++msgScrollVersion_;
                                                               });
                                            }
                                        }).build();
                                }
                            }).build();
                    };

                    inner.stack(rowId + ".errbox").size(innerW, m.errBlockH).content([&] {
                        if (m.useInlineDivider) {
                            // 选中失败卡已有语义红底，改顶 1px 细分隔避免红框套红框
                            inner.rect(rowId + ".errbox.div").position(0.0f, 0.0f).size(innerW, 1.0f)
                                .color(components::theme::withOpacity(t.colors.error, 0.22f))
                                .hitTestMode(core::dsl::HitTestMode::None).build();
                            composeErrBody(0.0f, 9.0f);
                        } else {
                            inner.rect(rowId + ".errbox.bg").size(innerW, m.errBlockH)
                                .color(errorSoftBg(t)).radius(t.sizes.radiusSmall)
                                .border(1.0f, components::theme::withOpacity(t.colors.error, 0.20f))
                                .hitTestMode(core::dsl::HitTestMode::None).build();
                            composeErrBody(10.0f, 8.0f);
                        }
                    }).build();
                }
            }).build();
    }).build();
}

// 5. 运行详情 Tab：单一外层 scrollView（概览卡 + 紧接执行消息卡，去 100px 断层与双层抢滚轮）
void AgentModule::composeRunDetailTab(
    ::eui::Ui& ui, float x, float y, float w, float h,
    const AgentTaskRow* taskRow, const std::vector<AgentRunRow>* runs,
    const AgentRunRow* selRun, int64_t nowSec, const ::core::theme::Tokens& t,
    const components::theme::ThemeColorTokens& themeTokens) {
    (void)taskRow;
    const float fsS = t.sizes.fontSizeSmall;
    const float fsB = t.sizes.fontSizeBody;
    const float fs11 = core::theme::scaled(11.0f);
    const float fs13 = core::theme::scaled(13.0f);
    const float fs16 = core::theme::scaled(16.0f);

    if (selRun == nullptr) {
        ui.column("agent.dialog.detail.detail").position(x, y).size(w, h)
            .justifyContent(eui::Align::CENTER).alignItems(eui::Align::CENTER).content([&] {
                drawInlineText(ui, "agent.dialog.detail.detail.empty",
                               "选择一条执行记录以查看详情", fsS, 400, std::ceil(fsS * 1.5f),
                               t.colors.textTertiary);
            }).build();
        return;
    }

    const std::string finalText = finalAssistantText(detailMessages_);
    const bool hasCopyFinal = !finalText.empty();
    const bool hasErr = selRun->error.has_value() && !selRun->error->empty();
    const bool hasPlan = detailPlan_.has_value() && detailPlan_->hasPlan;
    const std::string scrollKey =
        "agent.dialog.detail.detail.scroll.r" + std::to_string(selRun->id) +
        ".v" + std::to_string(msgScrollVersion_) + ".m" + std::to_string(detailMessages_.size()) +
        ".o" + std::to_string(messagesOpen_ ? 1 : 0) + ".x" + std::to_string(expandedMsgSeqs_.size()) +
        ".e" + std::to_string(hasErr ? selRun->error->size() : 0) + ".w" + std::to_string(static_cast<int>(w));

    components::scrollView(ui, "agent.dialog.detail.detail.scroll")
        .position(x, y).size(w, h).gap(kSectionGap).step(24.0f).theme(themeTokens)
        .contentKey(scrollKey).content([&](eui::Ui& inner, float cw, float) {
            const RunDetailOverviewMetrics ov =
                computeRunDetailOverviewMetrics(*selRun, detailPlan_, cw, t);
            const float innerW = ov.innerW;
            const bool use2x2 = ov.use2x2;
            const float titleRowH = ov.titleRowH;
            const float cellLabelLh = ov.cellLabelLh;
            const float cellValLh = ov.cellValLh;
            const float cellH = ov.cellH;
            const float metricsH = ov.metricsH;
            const float errLh = ov.errLh;
            const float errInnerW = ov.errInnerW;
            const float errHintBtnH = ov.errHintBtnH;
            const float errRawH = ov.errRawH;
            const float errBodyH = ov.errBodyH;
            const float errCardH = ov.errCardH;
            const bool errScrollable = ov.errScrollable;
            const bool errShowHint = ov.errShowHint;
            const std::string& srcLabel = ov.srcLabel;
            const bool hasSource = ov.hasSource;
            const float sourceRowH = ov.sourceRowH;
            const float sourceH = ov.sourceH;
            const float planH = ov.planH;
            const float overviewH = ov.overviewH;

            inner.column("agent.dialog.detail.detail").width(cw)
                .height(eui::SizeValue::wrapContent()).gap(kSectionGap).content([&] {
                    // 卡 1：本次运行概览卡
                    drawCardBox(inner, "agent.dialog.detail.detail.overview", cw, overviewH,
                                cardSurface(t), t.colors.borderDefault, t.sizes.radius, [&] {
                        inner.column("agent.dialog.detail.detail.overview.col").position(14.0f, 14.0f)
                            .size(innerW, overviewH - 28.0f).gap(12.0f).content([&] {
                                inner.row("agent.dialog.detail.detail.head").size(innerW, titleRowH)
                                    .gap(10.0f).alignItems(eui::Align::CENTER).content([&] {
                                        drawStatusPill(inner, "agent.dialog.detail.detail.status",
                                                       "agent.dialog.detail.detail.status.dot",
                                                       "agent.dialog.detail.detail.status.text",
                                                       selRun->status, runStatusText(selRun->status), t);
                                        drawInlineText(inner, "agent.dialog.detail.detail.duration",
                                                       formatRunDurationLabel(*selRun, nowSec, false),
                                                       fs16, 600, titleRowH,
                                                       selRun->status == "running" ? t.colors.info : t.colors.textPrimary);
                                        drawFlexSpacer(inner, "agent.dialog.detail.detail.head.sp");
                                        drawInlineText(inner, "agent.dialog.detail.detail.id",
                                                       "#" + std::to_string(selRun->id),
                                                       fsS, 400, titleRowH, t.colors.textTertiary);
                                        if (runs && runs->size() > 1) {
                                            drawTextButton(inner, "agent.dialog.detail.detail.switch",
                                                           "切换记录", fsS, t.colors.primaryText, true, t,
                                                           [this] { detailTab_ = 0; });
                                        }
                                    }).build();

                                struct MetricCell { const char* key; const char* label; std::string value; };
                                const MetricCell cells[4] = {
                                    {"start", "开始时间", formatLocalShortDateTime(selRun->startedAt)},
                                    {"end", "结束时间", selRun->endedAt ? formatLocalShortDateTime(*selRun->endedAt) : std::string("—")},
                                    {"iterations", "迭代次数", std::to_string(selRun->iterations)},
                                    {"tokens", "Token（入/出）", formatTokensPair(*selRun)},
                                };
                                auto drawCell = [&](const MetricCell& c, float cellW) {
                                    const std::string cid = std::string("agent.dialog.detail.detail.meta.") + c.key;
                                    const float tw = std::max(0.0f, cellW - 20.0f);
                                    inner.stack(cid).size(cellW, cellH).content([&] {
                                        inner.rect(cid + ".bg").size(cellW, cellH).color(t.colors.surface)
                                            .radius(t.sizes.radiusSmall).build();
                                        inner.column(cid + ".col").position(10.0f, 8.0f).size(tw, cellH - 16.0f)
                                            .gap(4.0f).content([&] {
                                                drawEllipsisText(inner, cid + ".label", c.label, tw, cellLabelLh, fs11, 400, t.colors.textTertiary);
                                                drawEllipsisText(inner, cid + ".value", c.value, tw, cellValLh, fs13, 600, t.colors.textPrimary);
                                            }).build();
                                    }).build();
                                };
                                if (!use2x2) {
                                    const float cw4 = std::max(40.0f, (innerW - 24.0f) * 0.25f);
                                    inner.row("agent.dialog.detail.detail.metrics").size(innerW, cellH)
                                        .gap(8.0f).alignItems(eui::Align::START).content([&] {
                                            for (int i = 0; i < 4; ++i) drawCell(cells[i], cw4);
                                        }).build();
                                } else {
                                    const float cw2 = std::max(40.0f, (innerW - 8.0f) * 0.5f);
                                    inner.column("agent.dialog.detail.detail.metrics").size(innerW, metricsH)
                                        .gap(8.0f).content([&] {
                                            for (int r = 0; r < 2; ++r) {
                                                inner.row("agent.dialog.detail.detail.metrics.r" + std::to_string(r))
                                                    .size(innerW, cellH).gap(8.0f).alignItems(eui::Align::START).content([&] {
                                                        drawCell(cells[r * 2], cw2);
                                                        drawCell(cells[r * 2 + 1], cw2);
                                                    }).build();
                                            }
                                        }).build();
                                }

                                if (hasSource) {
                                    const bool isMcpCall = (selRun->triggerSource == "mcp_call");
                                    inner.column("agent.dialog.detail.detail.source").size(innerW, sourceH).gap(8.0f).content([&] {
                                        inner.rect("agent.dialog.detail.detail.source.div").size(innerW, 1.0f).color(t.colors.borderMuted).build();
                                        inner.row("agent.dialog.detail.detail.source.row").size(innerW, sourceRowH)
                                            .gap(8.0f).alignItems(eui::Align::CENTER).content([&] {
                                                drawInlineText(inner, "agent.dialog.detail.detail.source.label",
                                                               "触发来源", fsS, 400, sourceRowH, t.colors.textTertiary);
                                                if (isMcpCall) {
                                                    const float bw = ui_kit::cachedTextWidth(srcLabel, fsS, 600.0f) + 14.0f;
                                                    inner.stack("agent.dialog.detail.detail.source.badge").size(bw, sourceRowH).content([&] {
                                                        inner.rect("agent.dialog.detail.detail.source.badge.bg").size(bw, sourceRowH)
                                                            .color(t.colors.primarySoftBg).radius(t.sizes.radiusPill).build();
                                                        inner.text("agent.dialog.detail.detail.source.value").size(bw, sourceRowH)
                                                            .text(srcLabel).fontSize(fsS).fontWeight(600).lineHeight(sourceRowH)
                                                            .horizontalAlign(eui::HorizontalAlign::Center)
                                                            .verticalAlign(eui::VerticalAlign::Center).color(t.colors.primaryText).build();
                                                    }).build();
                                                } else {
                                                    drawInlineText(inner, "agent.dialog.detail.detail.source.value",
                                                                   srcLabel, fsS, 400, sourceRowH, t.colors.textSecondary);
                                                }
                                            }).build();
                                    }).build();
                                }

                                if (hasPlan) {
                                    const RunPlanInfo& plan = *detailPlan_;
                                    const float rowH = statusPillHeight(t);
                                    eui::Color vBg = t.colors.hover, vFg = t.colors.textSecondary;
                                    if (plan.tone == TextTone::Normal) {
                                        vBg = core::mixColor(t.colors.surface, t.colors.success, t.isDark ? 0.16f : 0.12f);
                                        vFg = t.colors.successText;
                                    } else if (plan.tone == TextTone::Warning) {
                                        vBg = core::mixColor(t.colors.surface, t.colors.warning, t.isDark ? 0.16f : 0.12f);
                                        vFg = t.colors.warningText;
                                    } else if (plan.tone == TextTone::Error) {
                                        vBg = errorSoftBg(t);
                                        vFg = t.colors.errorText;
                                    }
                                    inner.column("agent.dialog.detail.detail.schedule").size(innerW, planH).gap(8.0f).content([&] {
                                        inner.rect("agent.dialog.detail.detail.schedule.div").size(innerW, 1.0f).color(t.colors.borderMuted).build();
                                        inner.row("agent.dialog.detail.detail.schedule.row").size(innerW, rowH)
                                            .gap(14.0f).alignItems(eui::Align::CENTER).content([&] {
                                                drawInlineText(inner, "agent.dialog.detail.detail.schedule.plan",
                                                               "计划 " + plan.plan, fsS, 400, rowH, t.colors.textSecondary);
                                                drawInlineText(inner, "agent.dialog.detail.detail.schedule.actual",
                                                               "实际 " + plan.actual, fsS, 400, rowH, t.colors.textSecondary);
                                                drawFlexSpacer(inner, "agent.dialog.detail.detail.schedule.sp");
                                                const float vw = ui_kit::cachedTextWidth(plan.verdict, fsS, 600.0f) + 16.0f;
                                                inner.stack("agent.dialog.detail.detail.schedule.verdict.pill").size(vw, rowH).content([&] {
                                                    inner.rect("agent.dialog.detail.detail.schedule.verdict.bg").size(vw, rowH)
                                                        .color(vBg).radius(t.sizes.radiusPill).build();
                                                    inner.text("agent.dialog.detail.detail.schedule.verdict").size(vw, rowH)
                                                        .text(plan.verdict).fontSize(fsS).fontWeight(600).lineHeight(rowH)
                                                        .horizontalAlign(eui::HorizontalAlign::Center)
                                                        .verticalAlign(eui::VerticalAlign::Center).color(vFg).build();
                                                }).build();
                                            }).build();
                                    }).build();
                                }

                                if (hasErr) {
                                    const std::string errRaw = *selRun->error;
                                    drawCardBox(inner, "agent.dialog.detail.detail.error", innerW, errCardH,
                                                errorSoftBg(t), components::theme::withOpacity(t.colors.error, 0.20f), 8.0f, [&] {
                                        inner.column("agent.dialog.detail.detail.error.col").position(12.0f, 10.0f)
                                            .size(errInnerW, errCardH - 20.0f).gap(8.0f).content([&] {
                                                inner.row("agent.dialog.detail.detail.error.head").size(errInnerW, 24.0f)
                                                    .alignItems(eui::Align::CENTER).content([&] {
                                                        drawInlineText(inner, "agent.dialog.detail.detail.error.title",
                                                                       "错误详情", fsS, 600, 24.0f, t.colors.errorText);
                                                        drawFlexSpacer(inner, "agent.dialog.detail.detail.error.sp");
                                                        drawCompactButton(inner, "agent.dialog.detail.detail.error.copy",
                                                                          "复制错误", 24.0f, 8.0f, 0.0f, false, true, t,
                                                                          [this, errRaw] {
                                                                              core::window::setClipboardText(errRaw);
                                                                              toast_.show("已复制", "错误信息已复制到剪贴板");
                                                                          });
                                                    }).build();

                                                if (errScrollable) {
                                                    components::scrollView(inner, "agent.dialog.detail.detail.error.scroll")
                                                        .size(errInnerW, errBodyH).step(20.0f).theme(themeTokens)
                                                        .contentKey("agent.detail.err." + std::to_string(selRun->id) + "." +
                                                                    std::to_string(errRaw.size()) + ".w" +
                                                                    std::to_string(static_cast<int>(errInnerW)))
                                                        .content([&](eui::Ui& eUi, float ew, float) {
                                                            eUi.text("agent.dialog.detail.detail.error.text")
                                                                .size(ew, errRawH).maxWidth(ew).text(errRaw)
                                                                .fontSize(fs13).fontWeight(400).lineHeight(errLh)
                                                                .wrap(true).color(t.colors.errorText).build();
                                                        }).build();
                                                    const float hintLh = errScrollHintLh();
                                                    inner.text("agent.dialog.detail.detail.error.scrollhint")
                                                        .size(errInnerW, hintLh).text("上下滚动查看全文")
                                                        .fontSize(fs11).fontWeight(400).lineHeight(hintLh)
                                                        .horizontalAlign(eui::HorizontalAlign::Right)
                                                        .color(t.colors.textTertiary).build();
                                                } else {
                                                    inner.text("agent.dialog.detail.detail.error.text")
                                                        .size(errInnerW, errBodyH).maxWidth(errInnerW).text(errRaw)
                                                        .fontSize(fs13).fontWeight(400).lineHeight(errLh)
                                                        .wrap(true).color(t.colors.errorText).build();
                                                }
                                                if (errShowHint) {
                                                    drawCompactButton(inner, "agent.dialog.detail.detail.error.hint",
                                                                      "前往 Claude 配置", errHintBtnH, 10.0f, 0.0f,
                                                                      true, true, t, [this] { navigateToClaudeConfigSafe(); });
                                                }
                                            }).build();
                                    });
                                }
                            }).build();
                    });

                    // 卡 2：执行消息卡（与卡 1 同材质，gap 12px 紧凑衔接）
                    const float msgsHeaderH = msgsHeaderHeight(t);
                    const float msgInnerW = std::max(80.0f, cw - 28.0f);
                    const float msgLh = messageLineHeight(t);
                    float msgsBodyH = 0.0f;
                    if (messagesOpen_) {
                        if (!detailMessagesError_.empty()) {
                            const float lhS = std::ceil(fsS * 1.5f);
                            msgsBodyH = std::max(lhS, wrapTextToWidth("消息读取失败：" + detailMessagesError_, msgInnerW, fsS, 400, 0).lineCount * lhS);
                        } else if (detailMessages_.empty()) {
                            msgsBodyH = std::ceil(fsS * 1.5f);
                        } else {
                            const float pad = core::theme::scaled(12.0f);
                            for (size_t i = 0; i < detailMessages_.size(); ++i) {
                                if (i > 0) msgsBodyH += 8.0f;
                                msgsBodyH += estimateMessageHeight(detailMessages_[i],
                                                                   expandedMsgSeqs_.count(detailMessages_[i].seq) > 0,
                                                                   std::max(40.0f, msgInnerW - 2.0f * pad), fsS, msgLh) + 2.0f * pad;
                            }
                        }
                    }
                    const float msgsCardH = msgsHeaderH + (messagesOpen_ ? (1.0f + 24.0f + msgsBodyH) : 0.0f);

                    drawCardBox(inner, "agent.dialog.detail.msgs", cw, msgsCardH,
                                cardSurface(t), t.colors.borderDefault, t.sizes.radius, [&] {
                        inner.column("agent.dialog.detail.msgs.col").size(cw, msgsCardH).gap(0.0f).content([&] {
                            inner.row("agent.dialog.detail.msgs.head").size(cw, msgsHeaderH)
                                .padding(14.0f, 0.0f).gap(8.0f).alignItems(eui::Align::CENTER).content([&] {
                                    drawInlineText(inner, "agent.dialog.detail.msgs.title",
                                                   "执行消息（" + std::to_string(detailMessages_.size()) + "）",
                                                   fsB, 600, msgsHeaderH, t.colors.textPrimary);
                                    drawFlexSpacer(inner, "agent.dialog.detail.msgs.sp");
                                    if (hasCopyFinal) {
                                        // 次级按钮：保证全弹窗唯一绿色主按钮 = 底栏「编辑任务」
                                        drawCompactButton(inner, "agent.dialog.detail.msgs.copyfinal",
                                                          "复制最终回复", 28.0f, 10.0f, 0.0f, false, true, t,
                                                          [this, text = finalText] {
                                                              core::window::setClipboardText(text);
                                                              LOG_INFO("Agent: 已复制最终回复 " +
                                                                       std::to_string(text.size()) + " 字节到剪贴板");
                                                              toast_.show("已复制", "最终回复已复制到剪贴板");
                                                          });
                                    }
                                    drawCompactButton(inner, "agent.dialog.detail.msgs.toggle",
                                                      messagesOpen_ ? "收起" : "展开",
                                                      28.0f, 10.0f, 56.0f, false, true, t, [this] {
                                                          messagesOpen_ = !messagesOpen_;
                                                          if (messagesOpen_) applyDefaultMessageExpansion();
                                                          ++msgScrollVersion_;
                                                      });
                                }).build();

                            if (messagesOpen_) {
                                inner.rect("agent.dialog.detail.msgs.div").size(cw, 1.0f).color(t.colors.borderMuted).build();
                                inner.column("agent.dialog.detail.msgs.body").size(cw, msgsBodyH + 24.0f)
                                    .padding(14.0f, 12.0f).gap(8.0f).content([&] {
                                        if (!detailMessagesError_.empty()) {
                                            inner.text("agent.dialog.detail.msgs.error")
                                                .size(msgInnerW, msgsBodyH).maxWidth(msgInnerW)
                                                .text("消息读取失败：" + detailMessagesError_)
                                                .fontSize(fsS).fontWeight(400).lineHeight(std::ceil(fsS * 1.5f))
                                                .wrap(true).color(t.colors.errorText).build();
                                        } else if (detailMessages_.empty()) {
                                            inner.text("agent.dialog.detail.msgs.empty")
                                                .size(msgInnerW, msgsBodyH).text("本次运行未产生对话消息")
                                                .fontSize(fsS).fontWeight(400).lineHeight(msgsBodyH)
                                                .color(t.colors.textTertiary).build();
                                        } else {
                                            for (size_t i = 0; i < detailMessages_.size(); ++i) {
                                                renderMessageRow(inner, msgInnerW, "agent.dialog.detail",
                                                                 i, detailMessages_[i], selRun->startedAt,
                                                                 t, themeTokens);
                                            }
                                        }
                                    }).build();
                            }
                        }).build();
                    });
                }).build();
        }).build();
}

// 6. 任务配置 Tab：只读双卡（触发与执行 + 指令与能力），无重复名称/破坏性行与开发者底注
void AgentModule::composeTaskConfigTab(
    ::eui::Ui& ui, float x, float y, float w, float h,
    const AgentTaskRow* taskRow, const ::core::theme::Tokens& t,
    const components::theme::ThemeColorTokens& themeTokens) {
    const float fsS = t.sizes.fontSizeSmall;
    const float fs13 = core::theme::scaled(13.0f);
    const float lhS = std::ceil(fsS * 1.5f);
    const float lh13 = std::ceil(fs13 * 1.5f);

    std::string limitV = taskRow ? std::string("不限次数") : std::string("—");
    if (taskRow) {
        const auto lit = taskRunLimits_.find(taskRow->id);
        if (lit != taskRunLimits_.end()) limitV = runLimitText(lit->second) + "（跑完自动停用）";
    }
    std::string problemV;
    if (taskRow) {
        const auto pit = taskTriggerProblems_.find(taskRow->id);
        if (pit != taskTriggerProblems_.end()) problemV = pit->second;
    }

    const bool showMcp = taskRow && taskShowsMcpTools(taskRow->id);
    if (showMcp) ensureToolsCache(/*forceReload=*/false);
    const bool renderMcpBlock = showMcp && !toolsCache_.empty();

    const std::string cfgBase = "agent.dialog.detail.config";
    const std::string scrollKey =
        cfgBase + ".scroll.id" + std::to_string(taskRow ? taskRow->id : 0) +
        ".g" + std::to_string(taskRow ? taskRow->goal.size() : 0) +
        ".s" + std::to_string(taskRow ? taskRow->systemPrompt.size() : 0) +
        ".sp" + std::to_string(expandedSysPrompt_ ? 1 : 0) +
        ".p" + std::to_string(problemV.size()) +
        ".m" + std::to_string(renderMcpBlock ? toolsCache_.size() : 0) +
        ".w" + std::to_string(static_cast<int>(w));

    components::scrollView(ui, cfgBase + ".scroll")
        .position(x, y).size(w, h).gap(kSectionGap).step(24.0f).theme(themeTokens)
        .contentKey(scrollKey).content([&](eui::Ui& inner, float cw, float) {
            const float innerW = std::max(80.0f, cw - 28.0f);
            const float labelW = std::max(76.0f, std::ceil(fsS * 6.2f));
            const float colGap = 20.0f;
            const float colW = std::max(60.0f, (innerW - colGap) * 0.5f);

            // 卡 1：触发与执行
            float probBoxH = 0.0f;
            if (!problemV.empty()) {
                const auto pw = wrapTextToWidth("配置异常：" + problemV, std::max(60.0f, innerW - 20.0f), fsS, 400, 0);
                probBoxH = 16.0f + std::max(lhS, pw.lineCount * lhS);
            }
            const float card1H = 28.0f + lh13 + 10.0f + 3.0f * lhS + 20.0f +
                                 (problemV.empty() ? 0.0f : (10.0f + probBoxH));

            struct KvItem { const char* field; const char* label; std::string value; eui::Color col; int weight; };
            const bool allowDestr = taskRow && taskRow->allowDestructive;
            const KvItem kv[6] = {
                {"trigger", "触发方式", taskRow ? triggerLabelOf(taskRow->triggerType) : std::string("—"), t.colors.textPrimary, 400},
                {"schedule", "定时规则", taskRow ? detailScheduleText(*taskRow) : std::string("—"), t.colors.textPrimary, 400},
                {"model", "模型槽位", (taskRow && !taskRow->modelSlot.empty()) ? taskRow->modelSlot : std::string("—"), t.colors.textPrimary, 400},
                {"iterations", "迭代上限", taskRow ? std::to_string(taskRow->maxIterations) : std::string("—"), t.colors.textPrimary, 400},
                {"limit", "次数上限", limitV, t.colors.textPrimary, 400},
                // 破坏性操作全弹窗唯一落点：允许红 600 / 禁止绿 600
                {"destructive", "破坏性操作",
                 taskRow ? std::string(allowDestr ? "允许" : "禁止") : std::string("—"),
                 taskRow ? (allowDestr ? t.colors.errorText : t.colors.successText) : t.colors.textPrimary, 600},
            };

            drawCardBox(inner, cfgBase + ".card.exec", cw, card1H,
                        cardSurface(t), t.colors.borderDefault, t.sizes.radius, [&] {
                inner.column(cfgBase + ".card.exec.col").position(14.0f, 14.0f)
                    .size(innerW, card1H - 28.0f).gap(10.0f).content([&] {
                        drawInlineText(inner, cfgBase + ".card.exec.title", "触发与执行",
                                       fs13, 600, lh13, t.colors.textPrimary);
                        for (int r = 0; r < 3; ++r) {
                            inner.row(cfgBase + ".grid." + std::to_string(r)).size(innerW, lhS)
                                .gap(colGap).alignItems(eui::Align::START).content([&] {
                                    for (int c = 0; c < 2; ++c) {
                                        const KvItem& it = kv[r * 2 + c];
                                        const float valW = std::max(20.0f, colW - labelW - 6.0f);
                                        const std::string fid = cfgBase + ".body." + it.field;
                                        inner.row(fid).size(colW, lhS).gap(6.0f).alignItems(eui::Align::CENTER).content([&] {
                                            inner.text(fid + ".label").size(labelW, lhS).text(it.label)
                                                .fontSize(fsS).fontWeight(400).lineHeight(lhS)
                                                .color(t.colors.textTertiary).build();
                                            drawEllipsisText(inner, fid + ".value", it.value, valW, lhS,
                                                             fsS, it.weight, it.col);
                                        }).build();
                                    }
                                }).build();
                        }
                        if (!problemV.empty()) {
                            const float pW = std::max(60.0f, innerW - 20.0f);
                            drawCardBox(inner, cfgBase + ".body.problem", innerW, probBoxH,
                                        errorSoftBg(t), components::theme::withOpacity(t.colors.error, 0.20f),
                                        t.sizes.radiusSmall, [&] {
                                inner.text(cfgBase + ".body.problem.value").position(10.0f, 8.0f)
                                    .size(pW, probBoxH - 16.0f).maxWidth(pW).text("配置异常：" + problemV)
                                    .fontSize(fsS).fontWeight(600).lineHeight(lhS).wrap(true)
                                    .color(t.colors.errorText).build();
                            });
                        }
                    }).build();
            });

            // 卡 2：指令与能力
            const float blockInnerW = std::max(60.0f, innerW - 24.0f);
            const std::string goalStr = (taskRow && !taskRow->goal.empty()) ? taskRow->goal : std::string("—");
            const float goalTextH = std::max(lh13, wrapTextToWidth(goalStr, blockInnerW, fs13, 400, 0).lineCount * lh13);
            const float goalBlockH = 20.0f + lhS + 6.0f + goalTextH;

            const bool hasSysPrompt = taskRow && !taskRow->systemPrompt.empty();
            WrappedTextResult sysWrap;
            bool sysOverflows = false;
            if (hasSysPrompt) {
                const auto sysCollapsed = wrapTextToWidth(taskRow->systemPrompt, blockInnerW, fs13, 400, 5);
                sysOverflows = sysCollapsed.truncated;
                sysWrap = (expandedSysPrompt_ && sysOverflows)
                    ? wrapTextToWidth(taskRow->systemPrompt, blockInnerW, fs13, 400, 0)
                    : sysCollapsed;
            }
            const float sysTextH = hasSysPrompt ? std::max(lh13, sysWrap.lineCount * lh13) : lh13;
            const float sysBlockH = 20.0f + lhS + 6.0f + sysTextH + (sysOverflows ? 28.0f : 0.0f);

            const float tagH = statusPillHeight(t);
            std::vector<std::vector<std::pair<std::string, float>>> mcpRows;
            if (renderMcpBlock) {
                float curW = 0.0f;
                for (const auto& tool : toolsCache_) {
                    const std::string name = platform::tool_kit::mcpToolName(tool.name);
                    const float tw = std::min(blockInnerW, ui_kit::cachedTextWidth(name, fsS, 400.0f) + 16.0f);
                    if (mcpRows.empty() || (curW > 0.0f && curW + 6.0f + tw > blockInnerW)) {
                        mcpRows.emplace_back();
                        curW = 0.0f;
                    }
                    if (!mcpRows.back().empty()) curW += 6.0f;
                    mcpRows.back().push_back({name, tw});
                    curW += tw;
                }
            }
            const float mcpTagsH = mcpRows.empty() ? 0.0f
                : (static_cast<float>(mcpRows.size()) * tagH +
                   static_cast<float>(mcpRows.size() - 1) * 6.0f);
            const float mcpBlockH = renderMcpBlock ? (20.0f + lhS + 6.0f + mcpTagsH) : 0.0f;
            const float card2H = 28.0f + lh13 + 10.0f + goalBlockH + 10.0f + sysBlockH +
                                 (renderMcpBlock ? (10.0f + mcpBlockH) : 0.0f);

            drawCardBox(inner, cfgBase + ".card.cap", cw, card2H,
                        cardSurface(t), t.colors.borderDefault, t.sizes.radius, [&] {
                inner.column(cfgBase + ".card.cap.col").position(14.0f, 14.0f)
                    .size(innerW, card2H - 28.0f).gap(10.0f).content([&] {
                        drawInlineText(inner, cfgBase + ".card.cap.title", "指令与能力",
                                       fs13, 600, lh13, t.colors.textPrimary);

                        drawCardBox(inner, cfgBase + ".body.goal", innerW, goalBlockH,
                                    t.colors.surface, t.colors.borderMuted, t.sizes.radiusSmall, [&] {
                            inner.column(cfgBase + ".body.goal.col").position(12.0f, 10.0f)
                                .size(blockInnerW, goalBlockH - 20.0f).gap(6.0f).content([&] {
                                    drawInlineText(inner, cfgBase + ".body.goal.label", "任务指令", fsS, 600, lhS, t.colors.textTertiary);
                                    inner.text(cfgBase + ".body.goal.value").size(blockInnerW, goalTextH)
                                        .maxWidth(blockInnerW).text(goalStr).fontSize(fs13).fontWeight(400)
                                        .lineHeight(lh13).wrap(true).color(t.colors.textPrimary).build();
                                }).build();
                        });

                        drawCardBox(inner, cfgBase + ".body.sysprompt", innerW, sysBlockH,
                                    t.colors.surface, t.colors.borderMuted, t.sizes.radiusSmall, [&] {
                            inner.column(cfgBase + ".body.sysprompt.col").position(12.0f, 10.0f)
                                .size(blockInnerW, sysBlockH - 20.0f).gap(6.0f).content([&] {
                                    drawInlineText(inner, cfgBase + ".body.sysprompt.label", "系统提示词", fsS, 600, lhS, t.colors.textTertiary);
                                    inner.text(cfgBase + ".body.sysprompt.value").size(blockInnerW, sysTextH)
                                        .maxWidth(blockInnerW)
                                        .text(hasSysPrompt ? sysWrap.text : std::string("默认自动生成"))
                                        .fontSize(fs13).fontWeight(400).lineHeight(lh13).wrap(true)
                                        .color(hasSysPrompt ? t.colors.textPrimary : t.colors.textTertiary).build();
                                    if (sysOverflows) {
                                        drawTextButton(inner, cfgBase + ".body.sysprompt.toggle",
                                                       expandedSysPrompt_ ? "收起" : "展开全部",
                                                       fsS, t.colors.primaryText, true, t, [this] {
                                                           expandedSysPrompt_ = !expandedSysPrompt_;
                                                           ++msgScrollVersion_;
                                                       });
                                    }
                                }).build();
                        });

                        if (renderMcpBlock) {
                            drawCardBox(inner, cfgBase + ".body.mcp", innerW, mcpBlockH,
                                        t.colors.surface, t.colors.borderMuted, t.sizes.radiusSmall, [&] {
                                inner.column(cfgBase + ".body.mcp.col").position(12.0f, 10.0f)
                                    .size(blockInnerW, mcpBlockH - 20.0f).gap(6.0f).content([&] {
                                        drawInlineText(inner, cfgBase + ".body.mcp.label", "可用 MCP 工具", fsS, 600, lhS, t.colors.textTertiary);
                                        inner.column(cfgBase + ".body.mcp.tags").size(blockInnerW, mcpTagsH).gap(6.0f).content([&] {
                                            size_t tagIdx = 0;
                                            for (size_t r = 0; r < mcpRows.size(); ++r) {
                                                inner.row(cfgBase + ".body.mcp.row." + std::to_string(r))
                                                    .size(blockInnerW, tagH).gap(6.0f).alignItems(eui::Align::CENTER).content([&] {
                                                        for (const auto& [name, tw] : mcpRows[r]) {
                                                            const std::string tid = cfgBase + ".body.mcp.tag." + std::to_string(tagIdx++);
                                                            inner.stack(tid).size(tw, tagH).content([&] {
                                                                inner.rect(tid + ".bg").size(tw, tagH).color(t.colors.hover)
                                                                    .radius(t.sizes.radiusSmall).build();
                                                                inner.text(tid + ".text").size(tw, tagH).maxWidth(tw - 8.0f)
                                                                    .text(name).fontSize(fsS).fontWeight(400).lineHeight(tagH)
                                                                    .wrap(false).overflow(core::TextOverflow::Ellipsis)
                                                                    .horizontalAlign(eui::HorizontalAlign::Center)
                                                                    .verticalAlign(eui::VerticalAlign::Center)
                                                                    .color(t.colors.textSecondary).build();
                                                            }).build();
                                                        }
                                                    }).build();
                                            }
                                        }).build();
                                    }).build();
                            });
                        }
                    }).build();
            });
        }).build();
}

} // namespace module::agent
