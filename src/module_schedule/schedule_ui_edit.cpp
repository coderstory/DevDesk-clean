// 定时调度编辑弹窗（波 S7b）：纯逻辑实现 + 渲染。
// 纯逻辑部分（spec_json 编解码/校验/预览/记录装配）不依赖 EUI 运行时，
// 由 tests/test_modules/test_schedule_ui_edit.cpp 无头直测；渲染部分
// （drawEditDialog）只做控件绘制与事件转发，落库走 EditDialogHost。
#include "schedule_ui_edit.h"

#include "core/component_theme.h"
#include "core/time.h"
#include "module_schedule/channels/wecom.h"
#include "platform/json.h"

#include <ui_kit/dialog_form.h>
#include <ui_kit/dialog_shell.h>
#include <ui_kit/wswitch.h>

#include <components/button.h>
#include <components/dialog.h>
#include <components/input.h>
#include <components/scrollview.h>
#include <components/tooltip.h>

#include <eui/dsl_shapes.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <utility>

namespace module::schedule::ui {

namespace {


// JSON 字符串转义（值域 = spec_json/action_json 的全部字符串字段）
std::string escapeJsonString(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (unsigned char c : in) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    return out;
}

// "YYYY-MM-DD" → y/m/d；格式非法或日期不存在 → false
bool parseDateText(const std::string& text, int& y, int& m, int& d) {
    int yy = 0, mm = 0, dd = 0;
    char s1 = 0, s2 = 0;
    if (std::sscanf(text.c_str(), "%d%c%d%c%d", &yy, &s1, &mm, &s2, &dd) != 5) return false;
    if (s1 != '-' || s2 != '-') return false;
    if (mm < 1 || mm > 12 || dd < 1) return false;
    const int dim = (mm == 2)
                        ? ((yy % 4 == 0 && yy % 100 != 0) || yy % 400 == 0 ? 29 : 28)
                        : (mm == 4 || mm == 6 || mm == 9 || mm == 11 ? 30 : 31);
    if (dd > dim) return false;
    y = yy; m = mm; d = dd;
    return true;
}

// 日期 → 周几（0=周日..6=周六）。1970-01-01 为周四（daysFromCivil=0）。
// 反例锚定：2026-10-27（周二）必须得 2——本函数是「anchor_date 匹配周几」
// 校验的唯一真源，改公式必须先过该断言。
int weekdayOfDate(int y, int m, int d) {
    const int64_t days = core::time::daysFromCivil(y, static_cast<unsigned>(m),
                                                   static_cast<unsigned>(d));
    return static_cast<int>(((days % 7) + 7 + 4) % 7);
}

// "HH:MM" → hour/minute；非法 → false
bool parseTimeText(const std::string& text, int& hour, int& minute) {
    int h = 0, mi = 0;
    char sep = 0;
    if (std::sscanf(text.c_str(), "%d%c%d", &h, &sep, &mi) != 3) return false;
    if (sep != ':') return false;
    if (h < 0 || h > 23 || mi < 0 || mi > 59) return false;
    hour = h; minute = mi;
    return true;
}

std::string formatTime(int hour, int minute) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", hour, minute);
    return buf;
}

std::string formatDate(int y, int m, int d) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", y, m, d);
    return buf;
}

core::Result<core::schedule::RuleSpec> failValidation(const std::string& msg) {
    return core::Result<core::schedule::RuleSpec>::fail(core::ErrorCode::ValidationError, msg);
}

// action_json 安全取字符串字段（remind_open deeplink / remind 标题正文的回填真源）；
// 缺失/非对象/非串 → 空串，不抛。
std::string actionJsonField(const std::string& json, const char* key) {
    const auto parsed = platform::json::parse(json);
    if (parsed.isFail() || !parsed.value().isObject()) return "";
    const auto& obj = parsed.value().asObject();
    if (!obj.has(key)) return "";
    const auto v = obj.get(key);
    return v.isString() ? v.asString() : std::string();
}

// calendar 各形态的 spec_json：week（weekdays+anchor_date）、day（anchor_date/
// workdays_only）、month/year（三选一选择器）。
core::Result<std::string> buildCalendarJson(const EditFormState& f) {
    const auto failMsg = [](const std::string& m) {
        return core::Result<std::string>::fail(core::ErrorCode::ValidationError, m);
    };
    std::string time;
    {
        int h = 0, mi = 0;
        if (!parseTimeText(formatTime(f.calendarHour, f.calendarMinute), h, mi)) {
            return failMsg("calendar.time 必须为 HH:MM 且小时 0-23、分钟 0-59");
        }
        time = formatTime(h, mi);
    }
    std::string out = "{\"unit\":\"" + f.calendarUnit + "\",\"interval\":" +
                      std::to_string(f.calendarInterval) + ",";
    if (f.calendarUnit == "week") {
        out += "\"weekdays\":[";
        for (size_t i = 0; i < f.calendarWeekdays.size(); ++i) {
            if (i) out += ",";
            out += std::to_string(f.calendarWeekdays[i]);
        }
        out += "],";
    }
    if (f.calendarWorkdaysOnly) out += "\"workdays_only\":true,";
    if (f.calendarUnit == "month" || f.calendarUnit == "year") {
        if (f.calendarHasMonthDay) {
            out += "\"month_day\":" + std::to_string(f.calendarMonthDay) + ",";
        } else if (f.calendarHasNthWeekday) {
            out += "\"nth_weekday\":{\"n\":" + std::to_string(f.calendarNth) +
                   ",\"weekday\":" + std::to_string(f.calendarNthWeekday) + "},";
        } else {
            out += "\"last_workday\":true,";
        }
    }
    out += "\"time\":\"" + time + "\"";
    // anchor_date 仅 unit=day/week 合法（解析器对 month/year 显式拒绝——校验互斥）
    if (f.calendarUnit == "day" || f.calendarUnit == "week") {
        out += ",\"anchor_date\":\"" + escapeJsonString(f.calendarAnchorDate) + "\"";
    }
    out += "}";
    return core::Result<std::string>::ok(out);
}

}  // namespace

std::string kindToText(core::schedule::RuleKind kind) {
    switch (kind) {
        case core::schedule::RuleKind::Once: return "once";
        case core::schedule::RuleKind::Interval: return "interval";
        case core::schedule::RuleKind::Calendar: return "calendar";
        case core::schedule::RuleKind::Cron: return "cron";
        case core::schedule::RuleKind::Event: return "event";
        case core::schedule::RuleKind::Resident: return "resident";
    }
    return "resident";
}

core::Result<core::schedule::RuleKind> kindFromText(const std::string& text) {
    if (text == "once") return core::Result<core::schedule::RuleKind>::ok(core::schedule::RuleKind::Once);
    if (text == "interval") return core::Result<core::schedule::RuleKind>::ok(core::schedule::RuleKind::Interval);
    if (text == "calendar") return core::Result<core::schedule::RuleKind>::ok(core::schedule::RuleKind::Calendar);
    if (text == "cron") return core::Result<core::schedule::RuleKind>::ok(core::schedule::RuleKind::Cron);
    if (text == "event") return core::Result<core::schedule::RuleKind>::ok(core::schedule::RuleKind::Event);
    if (text == "resident") return core::Result<core::schedule::RuleKind>::ok(core::schedule::RuleKind::Resident);
    return core::Result<core::schedule::RuleKind>::fail(core::ErrorCode::ValidationError,
                                                        "未知规则类型: " + text);
}

core::Result<std::string> buildSpecJson(const EditFormState& f) {
    const auto failMsg = [](const std::string& m) {
        return core::Result<std::string>::fail(core::ErrorCode::ValidationError, m);
    };
    switch (f.kind) {
        case core::schedule::RuleKind::Once: {
            if (f.onceUseLocal) {
                return core::Result<std::string>::ok(
                    "{\"at_local\":\"" + escapeJsonString(f.onceAtLocal) + "\"}");
            }
            return core::Result<std::string>::ok("{\"at\":" + std::to_string(f.onceAtUnix) + "}");
        }
        case core::schedule::RuleKind::Interval: {
            std::string out = "{\"every_sec\":" + std::to_string(f.intervalEverySec);
            out += ",\"anchor\":" + std::to_string(f.intervalAnchor);
            out += ",\"window\":" + std::to_string(f.intervalWindow) + "}";
            return core::Result<std::string>::ok(out);
        }
        case core::schedule::RuleKind::Calendar:
            return buildCalendarJson(f);
        case core::schedule::RuleKind::Cron:
            return core::Result<std::string>::ok(
                "{\"expr\":\"" + escapeJsonString(f.cronExpr) + "\"}");
        case core::schedule::RuleKind::Event: {
            std::string out = "{\"events\":[";
            for (size_t i = 0; i < f.eventNames.size(); ++i) {
                if (i) out += ",";
                out += "\"" + escapeJsonString(f.eventNames[i]) + "\"";
            }
            out += "],\"cooldown_sec\":" + std::to_string(f.eventCooldownSec) + "}";
            return core::Result<std::string>::ok(out);
        }
        case core::schedule::RuleKind::Resident:
            return core::Result<std::string>::ok("{}");
    }
    return failMsg("未知规则类型");
}

core::Result<core::schedule::RuleSpec> validateAndParse(const EditFormState& f) {
    // 本层控件约束（红字文案针对控件形态，先于核心解析器）
    if (f.kind == core::schedule::RuleKind::Calendar) {
        if (f.calendarUnit == "week") {
            int y = 0, m = 0, d = 0;
            if (!parseDateText(f.calendarAnchorDate, y, m, d)) {
                return failValidation("锚定日期必须为真实存在的「YYYY-MM-DD」: " +
                                      f.calendarAnchorDate);
            }
            const int wday = weekdayOfDate(y, m, d);
            const bool matched =
                std::find(f.calendarWeekdays.begin(), f.calendarWeekdays.end(), wday) !=
                f.calendarWeekdays.end();
            if (!matched) {
                const char* kNames[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
                return failValidation("锚定日期 " + f.calendarAnchorDate + "（" +
                                      kNames[wday] + "）不在所选周几中，请调整锚定日期或勾选" +
                                      kNames[wday]);
            }
        }
        if ((f.calendarUnit == "month" || f.calendarUnit == "year") &&
            !f.calendarHasMonthDay && !f.calendarHasNthWeekday && !f.calendarLastWorkday) {
            return failValidation("每月规则必须选择「第 N 天」「第 N 个周几」「最后一个工作日」之一");
        }
    }
    if (f.actionKind != "remind" && f.actionKind != "remind_open" &&
        f.actionKind != "webhook_only" && f.actionKind != "alarm") {
        // run_task（静默执行）已下线：v1 无生产任务注册源，选它保存必然失败。
        // 存量规则回填后 actionKind 原值不动，保存时要求重选，禁静默改写成别的动作。
        if (f.actionKind == "run_task") {
            return failValidation("「静默执行」动作已下线，请重新选择动作后保存");
        }
        return failValidation("未知动作类型: " + f.actionKind);
    }
    if (f.missedPolicy != "once" && f.missedPolicy != "skip" && f.missedPolicy != "all") {
        return failValidation("未知错过策略: " + f.missedPolicy);
    }
    const auto specJson = buildSpecJson(f);
    if (specJson.isFail()) return failValidation(specJson.errorMessage());
    // 核心解析器全量校验（字段缺失/越界/互斥/未知字段，交接文档 §3 冻结契约）
    return core::schedule::parseRuleSpec(f.kind, specJson.value());
}

core::Result<std::vector<int64_t>> previewNextFires(const EditFormState& form,
                                                    int64_t afterUnix,
                                                    const core::schedule::FireContext& ctx) {
    const auto spec = validateAndParse(form);
    if (spec.isFail()) {
        return core::propagate<std::vector<int64_t>>(spec);
    }
    std::vector<int64_t> out;
    int64_t cursor = afterUnix;
    for (int i = 0; i < 5; ++i) {
        const auto next = core::schedule::nextFire(spec.value(), cursor, ctx);
        if (next.isFail()) {
            return core::propagate<std::vector<int64_t>>(next);
        }
        if (!next.value().has_value()) break;  // 无下次时刻（一次性已过/event/resident）
        out.push_back(*next.value());
        cursor = *next.value();
    }
    return core::Result<std::vector<int64_t>>::ok(out);
}

core::Result<RuleRecord> buildRuleRecord(const EditFormState& form,
                                         const core::schedule::FireContext& ctx) {
    // 提醒类动作全靠渠道呈现：零渠道 = 无处可弹却记成功。闹钟自带呈现面，不要求渠道。
    // 校验放保存路径（同 doSave webhook_only 先例）：预览是只读反馈，先看时刻、保存才拦。
    if ((form.actionKind == "remind" || form.actionKind == "remind_open") &&
        form.channelIds.empty()) {
        return core::propagate<RuleRecord>(failValidation("仅提醒必须勾选至少一个通知渠道"));
    }
    const auto spec = validateAndParse(form);
    if (spec.isFail()) {
        return core::propagate<RuleRecord>(spec);
    }
    const auto specJson = buildSpecJson(form);
    if (specJson.isFail()) {
        return core::propagate<RuleRecord>(specJson);
    }
    RuleRecord rec;
    rec.name = form.name;
    rec.enabled = form.enabled;
    rec.kind = kindToText(form.kind);
    rec.specJson = specJson.value();
    rec.actionKind = form.actionKind;
    rec.actionJson = form.actionJson;
    rec.channelIds = form.channelIds;
    rec.missedPolicy = form.missedPolicy;
    // §4.4 编辑语义：保存载荷构建期重算 next_fire_at（事务落库由宿主模块包）
    const auto next = core::schedule::nextFire(spec.value(), ctx.nowUnix, ctx);
    if (next.isFail()) {
        return core::propagate<RuleRecord>(next);
    }
    // bug620：一次性规则触发时刻已过期时 nextFire 返回空——原实现照常落库为
    // 「启用」哑火规则（卡片绿开关 + 下次「—」，永不触发且无感知）。保存期拦截，
    // 红字要求改到未来时间；预览仍照旧显示（不拦预览）。
    if (!next.value().has_value() &&
        spec.value().kind == core::schedule::RuleKind::Once) {
        return core::propagate<RuleRecord>(
            failValidation("触发时刻已过，请改到未来时间后保存"));
    }
    rec.nextFireAt = next.value();
    return core::Result<RuleRecord>::ok(rec);
}

core::Result<EditFormState> formFromRecord(const RuleRecord& rec) {
    const auto kind = kindFromText(rec.kind);
    if (kind.isFail()) {
        return core::propagate<EditFormState>(kind);
    }
    const auto spec = core::schedule::parseRuleSpec(kind.value(), rec.specJson);
    if (spec.isFail()) {
        return core::propagate<EditFormState>(spec);
    }
    EditFormState f;
    f.kind = kind.value();
    f.name = rec.name;
    f.enabled = rec.enabled;
    f.actionKind = rec.actionKind;
    f.actionJson = rec.actionJson;
    f.channelIds = rec.channelIds;
    f.missedPolicy = rec.missedPolicy;
    const auto& s = spec.value();
    switch (s.kind) {
        case core::schedule::RuleKind::Once:
            f.onceUseLocal = s.hasAtLocal;
            f.onceAtUnix = s.atUnix;
            if (s.hasAtLocal) {
                f.onceAtLocal = formatDate(s.atLocal.tm_year + 1900, s.atLocal.tm_mon + 1,
                                           s.atLocal.tm_mday) +
                                " " + formatTime(s.atLocal.tm_hour, s.atLocal.tm_min);
            }
            break;
        case core::schedule::RuleKind::Interval:
            f.intervalEverySec = s.everySec;
            f.intervalAnchor = s.anchor;
            f.intervalWindow = s.windowSec;
            break;
        case core::schedule::RuleKind::Calendar: {
            const auto& c = s.calendar;
            f.calendarUnit = (c.unit == core::schedule::CalendarSpec::Unit::Day)
                                 ? "day"
                                 : (c.unit == core::schedule::CalendarSpec::Unit::Week)
                                       ? "week"
                                       : (c.unit == core::schedule::CalendarSpec::Unit::Month)
                                             ? "month"
                                             : "year";
            f.calendarInterval = c.interval;
            f.calendarWeekdays.clear();
            for (int i = 0; i < 7; ++i) {
                if (c.weekdays[static_cast<size_t>(i)]) f.calendarWeekdays.push_back(i);
            }
            f.calendarWorkdaysOnly = c.workdaysOnly;
            f.calendarHasMonthDay = c.hasMonthDay;
            f.calendarMonthDay = c.monthDay;
            f.calendarHasNthWeekday = c.hasNthWeekday;
            f.calendarNth = c.nth;
            f.calendarNthWeekday = c.nthWeekday;
            f.calendarLastWorkday = c.lastWorkday;
            f.calendarHour = c.hour;
            f.calendarMinute = c.minute;
            // anchorDayNum → YYYY-MM-DD：civil_from_days 反推（daysFromCivil 的标准逆运算；
            // 必须用 z = days + 719468 平移原点，直接用 days 会得错年——2026-10-27 往返为证）
            {
                const int64_t z = c.anchorDayNum + 719468;
                const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
                const int64_t doe = z - era * 146097;
                const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
                const int64_t yy = yoe + era * 400;
                const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
                const int64_t mp = (5 * doy + 2) / 153;
                const int64_t dd = doy - (153 * mp + 2) / 5 + 1;
                const int64_t mm = mp + (mp < 10 ? 3 : -9);
                f.calendarAnchorDate =
                    formatDate(static_cast<int>(yy + (mm <= 2 ? 1 : 0)),
                               static_cast<int>(mm), static_cast<int>(dd));
            }
            break;
        }
        case core::schedule::RuleKind::Cron:
            // need290 cron-P0：编辑回填必须透传表达式原串（真源 = rec.specJson 的
            // "expr" 字段；RuleSpec.cron 是解析后结构，无原文）。前置 parseRuleSpec
            // 已成功 → expr 必在且合法；actionJsonField 缺失时兜底空串，由保存侧
            // 空表达式红字拦截兜住，不会再静默清空。
            f.cronExpr = actionJsonField(rec.specJson, "expr");
            break;
        case core::schedule::RuleKind::Event:
            f.eventNames = s.events;
            f.eventCooldownSec = s.cooldownSec;
            break;
        case core::schedule::RuleKind::Resident:
            break;
    }
    return core::Result<EditFormState>::ok(f);
}


namespace {

void drawKindTab(eui::Ui& ui, const std::string& id, float x, float y, float w, float h,
                 const std::string& label, bool on, const core::theme::Tokens& t,
                 std::function<void()> onClick) {
    components::button(ui, id)
        .position(x, y)
        .size(w, h)
        .text(label)
        .fontSize(t.sizes.fontSizeSmall - 1.0f)
        .colors(on ? t.colors.primary : t.colors.background,
                on ? t.colors.primaryHover : t.colors.hover,
                on ? t.colors.primaryPressed : t.colors.primarySoftBg)
        .textColor(on ? t.colors.onPrimary : t.colors.textPrimary)
        .radius(t.sizes.radius)
        .border(1.0f, on ? t.colors.primary : t.colors.borderDefault)
        .onClick(std::move(onClick))
        .build();
}

void drawLabel(eui::Ui& ui, const std::string& id, float x, float y, const std::string& text,
               const core::theme::Tokens& t) {
    ui.text(id)
        .position(x, y)
        .size(200.0f, 16.0f)
        .text(text)
        .fontSize(t.sizes.fontSizeSmall - 1.0f)
        .lineHeight(16.0f)
        .color(t.colors.textTertiary)
        .build();
}

// 渠道多选按钮（选中 = 主色底白字；toggle 语义在 onClick 里做）
void drawChannelChip(eui::Ui& ui, const std::string& id, float x, float y, float w, float h,
                     const std::string& label, bool on, const core::theme::Tokens& t,
                     std::function<void()> onClick) {
    components::button(ui, id)
        .position(x, y)
        .size(w, h)
        .text(label)
        .fontSize(t.sizes.fontSizeSmall - 1.0f)
        .colors(on ? t.colors.primary : t.colors.background,
                on ? t.colors.primaryHover : t.colors.hover,
                on ? t.colors.primaryPressed : t.colors.primarySoftBg)
        .textColor(on ? t.colors.onPrimary : t.colors.textPrimary)
        .radius(t.sizes.radius)
        .border(1.0f, on ? t.colors.primary : t.colors.borderDefault)
        .onClick(std::move(onClick))
        .build();
}

}  // namespace

void drawEditDialog(eui::Ui& ui, const eui::Screen& screen, const core::theme::Tokens& t,
                    EditDialogState& st, const EditDialogHost& host,
                    const core::schedule::FireContext& ctx) {
    const auto themeTokens = core::theme::componentTokensWeChat(t);
    const float h = 640.0f;

    // need294：迁标准弹窗壳（need156 规范）——头区标题/分隔线、底区细线+右锚按钮
    // 对（40 高 / min96 自适应）归壳；内容区 = (24,69,w-48,h-158)。宽由
    // max(560, screen*0.5) 归一为标准宽档 Wide=640。
    ui_kit::DialogShellSpec shell;
    shell.id = "schedule.edit.dialog";
    shell.width = ui_kit::DialogWidth::Wide;
    shell.height = h;
    shell.open = st.open;
    shell.title = "定时规则";
    // 取消/保存动作抽局部 std::function：底部按钮对与名称框键盘路径（need297
    // E2-a：Enter=保存同链 / Esc=取消，#156 §9）共用同一份逻辑，两入口不漂移。
    const std::function<void()> doCancel = [&host] {
        if (host.close) host.close();
    };
    // 保存 / 取消：保存前 validateAndParse + 事务内重算 next_fire_at（§4.4）
    const std::function<void()> doSave =
        // EUI-NEO 铁律：onClick 回调在点击帧由 updateInteraction 才调用
        //（compose 栈已展开），禁止引用捕获 compose 帧栈局部。ctx 是宿主
        // 每帧栈新对象（schedule_ui_list drawEditDialog 调用点），引用捕获
        // 即悬垂——保存时读出垃圾 tzId（乱码红字 + 拼串 bad_alloc 同根）。
        // 值捕获 = 构造期拷贝，回调帧内读自有副本。st/host 为宿主成员，
        // 生命周期覆盖回调，可引用捕获。（need290 修复，need294 迁壳原样搬入）
        [&st, &host, ctx] {
            if (st.form.actionKind == "webhook_only") {
                // 仅投递动作唯一外发渠道是企微：未勾选直接拦（防静默丢通知）
                bool wecom = false;
                for (const auto& ch : host.channels) {
                    if (ch.key == module::schedule::kChannelWecom &&
                        std::find(st.form.channelIds.begin(),
                                  st.form.channelIds.end(),
                                  ch.id) != st.form.channelIds.end()) {
                        wecom = true;
                        break;
                    }
                }
                if (!wecom) {
                    st.saveError = "仅投递动作必须勾选「企业微信」渠道";
                    return;
                }
            }
            const auto rec = buildRuleRecord(st.form, ctx);
            if (rec.isFail()) {
                st.saveError = rec.errorMessage();
                return;
            }
            RuleRecord out = rec.value();
            out.id = st.ruleId;  // 非 0 = 编辑既有规则（宿主走 updateRule）
            const std::string err = host.saveRule(out);
            if (err.empty()) {
                if (host.close) host.close();
            } else {
                st.saveError = err;
            }
        };
    shell.cancel = {"取消", doCancel};
    shell.confirm = {"保存", doSave};
    // bug621：删除只留头区 danger chip（need336）；壳底 thirdAction 左槽撤除，
    // 消除同色同级双入口。点击链路不变（host.requestDelete）。
    // need337：壳高随内容自适应（AW 方案）：provider 供自然内容高（上帧
    // contentBottom 实测、帧间自收敛），请求高 = 69 + 高 + 89；上限仍 640 档
    //（h−158 = 头 69 + 底 73 + 隙 16 投影为内容高上限），小视口由壳视口
    // clamp，内容被压缩时 content 内自包滚动（见下方 scrollView）。首帧未实测
    //（contentBottom=0）回退 640 档；spec.height 此时仅作无 provider 语义的
    // 兜底字段。
    shell.contentHeightProvider = [&st, h](float) {
        const float cap = h - (ui_kit::dialogHeaderH() + ui_kit::dialogFooterH() +
                               ui_kit::dialogContentBottomGap());
        return st.contentBottom > 0.0f
            ? std::min(st.contentBottom - ui_kit::dialogHeaderH(), cap)
            : cap;
    };
    shell.onOpenChange = [&st](bool v) { st.open = v; };
    // need297 E2-a：打开沿自动聚焦名称框（requestFocus 帧末按元素 id 消费，
    // 本帧树中无该元素则丢弃）。只发一次——每帧重发会抢走用户移到其它输入框
    // 的焦点；关窗复位沿状态。
    if (st.open && !st.focusSeeded) {
        st.focusSeeded = true;
        ui.requestFocus("schedule.edit.name.hit");
    }
    if (!st.open) {
        st.focusSeeded = false;
    }
    ui_kit::drawDialogShell(ui, screen, shell, t, themeTokens,
                            [&](const ui_kit::DialogContentArea& area) {
        const float x0 = area.x;
        const float innerW = area.w;
            // 头部右缘 danger chip（need336：删除归位可见头区，范式 = todo 详情
            // 头部动作 chips todo_ui_dialogs.cpp:868-924）——红字 trash chip 悬于
            // 分隔线上方；替代 need294 C1 的底区行左端手抄 danger 钮（#294 审计
            // bug#35 手抄副本就此清零，真迁移非复制）。仅编辑既有规则时出现；
            // 点击 → 宿主 requestDelete 入口不变（收本弹窗 + 开既有删除确认链）。
            if (st.ruleId != 0 && host.requestDelete) {
                const float chipY = 18.0f;
                const float deleteW = 76.0f;
                components::button(ui, "schedule.edit.delete")
                    .position(area.x + area.w - deleteW, chipY)
                    .size(deleteW, 28.0f)
                    .icon(0xF2ED)   // fa-trash（同 todo 详情删除 chip）
                    .text("删除")
                    .fontSize(t.sizes.fontSizeSmall - 1.0f)
                    .colors(t.colors.background, t.colors.hover,
                            eui::mixColor(t.colors.surface, t.colors.error, 0.18f))
                    .textColor(t.colors.errorText)
                    .iconColor(t.colors.errorText)
                    .radius(t.sizes.radiusSmall)   // 胶囊（同 todo 删除 chip）
                    .border(1.0f, t.colors.borderDefault)
                    .onClick([&st, &host] { host.requestDelete(st.ruleId); })
                    .build();
            }

        // need337：内容层包滚动区（同模块先例 schedule.list.scroll）：锚
        //（0, 56）页签行起（头线下 4px），底 = area.y + area.h = panelH−89
        //（panelH = 壳 clamp 后真实高，非本函数 640 常量）。滚动区占全宽，内容
        // x 维持面板绝对坐标；y 维改为相对锚（页签 0、fy 40 = 旧 56/96 − 56）。
        // 量高走上帧 contentBottom 实测（contentHeightProvider），不做 scratch
        // 重放——content 体沿用外层 ui 引用（实构图与滚动区为同一 Ui 实例，元素
        // 挂当前 open 容器 = 本滚动列，与既有壳 content 契约同构）。滚动条覆盖
        // 式不占内容宽（字段宽不随滚动条出现回缩）。
        const float viewTop = 56.0f;
        // bug619：壳底保存/校验红字固定槽高——滚动视口让出该槽，错误条恒定
        // 落在内容区底（视口内），不再沉到滚动内容底部（1200x1000 下预览块
        // y=760 超出滚动视口底 751，点保存画面无变化）。
        constexpr float kSaveErrorBarH = 26.0f;
        components::scrollView(ui, "schedule.edit.scroll")
            .position(0.0f, viewTop)
            .size(area.w + ui_kit::kDialogBodyInsetX,
                  area.y + area.h - viewTop - kSaveErrorBarH)
            .theme(themeTokens)
            .scrollbarOverlay(true)
            .contentHeightProvider(
                [&st](float, float) { return std::max(0.0f, st.contentBottom - 56.0f); })
            .content([&](eui::Ui&, float, float) {
            // #367 修正：scrollView 的内容容器是流式 Column——显式 .position 的
            // 子项在列布局中坐标被无视（layoutColumn 只认 ignoreLayout 覆盖子
            // 项），整表单被按流式左堆、六个类型页签竖叠＝「布局 100% 错乱」。
            // 修正＝包一层 Stack（layoutStack 认 x/y）承载全部定位子项；层高用
            // 上帧 contentBottom 自收敛（与两处量高 provider 同源），原 spacer
            // 定高锚由本层显式高取代。
            ui.stack("schedule.edit.scroll.fields")
                .size(area.w + ui_kit::kDialogBodyInsetX,
                      std::max(0.0f, st.contentBottom - viewTop))
                .content([&] {
            // bug622⑤：消费动作切换的滚动复位标记（setScrollOffset 帧末取件，
            // 与列表页 TAB 回顶同机制）。
            if (st.pendingActionScrollReset) {
                st.pendingActionScrollReset = false;
                ui.setScrollOffset("schedule.edit.scroll", 0.0f);
            }
            // 每帧按当前表单重算：校验红字 + 预览缓存同一真源（nextFire 迭代）
            st.form.errorText.clear();
            {
                const auto preview = previewNextFires(st.form, ctx.nowUnix, ctx);
                if (preview.isFail()) {
                    st.form.errorText = preview.errorMessage();
                } else {
                    st.previewCache = preview.value();
                }
            }
            const auto touch = [&st] { st.saveError.clear(); };

            // 类型页签；y=0 相对滚动锚 56 = 面板绝对 56（压壳头区分隔线 52 下
            // 4px，原语义不变）。need:380 wave5-d B-1 入口收敛：新建只放三类
            //（一次性/间隔/表达式）——「周期」语义被 cron 覆盖、「事件/常驻」
            // 无承接场景，不再出现在新建入口。引擎六分支与存量规则不动：编辑
            // 存量 calendar/event/resident 规则时追加当前 kind 页签（改参照
            // 常；切走后页签消失、不可切回被收敛 kind）。
            static constexpr core::schedule::RuleKind kKinds[6] = {
                core::schedule::RuleKind::Once,     core::schedule::RuleKind::Interval,
                core::schedule::RuleKind::Calendar, core::schedule::RuleKind::Cron,
                core::schedule::RuleKind::Event,    core::schedule::RuleKind::Resident,
            };
            static constexpr const char* kKindLabels[6] = {
                "一次性", "间隔", "周期", "表达式", "事件", "常驻",
            };
            auto kindLabel = [](core::schedule::RuleKind k) -> const char* {
                for (int i = 0; i < 6; ++i) {
                    if (kKinds[i] == k) return kKindLabels[i];
                }
                return "";
            };
            std::vector<core::schedule::RuleKind> tabs;
            for (const int allowed : {0, 1, 3}) tabs.push_back(kKinds[allowed]);
            const bool legacyKind = std::none_of(tabs.begin(), tabs.end(),
                                                 [&st](core::schedule::RuleKind k) {
                                                     return st.form.kind == k;
                                                 });
            if (legacyKind) tabs.push_back(st.form.kind);  // 存量规则编辑保底展示
            const size_t tabCount = tabs.size();
            const float tabGap = 6.0f;
            const float tabW =
                (innerW - tabGap * static_cast<float>(tabCount - 1)) /
                static_cast<float>(tabCount);
            for (size_t i = 0; i < tabCount; ++i) {
                drawKindTab(ui, "schedule.edit.kind." + std::to_string(i),
                            x0 + static_cast<float>(i) * (tabW + tabGap), 0.0f, tabW, 30.0f,
                            kindLabel(tabs[i]), st.form.kind == tabs[i], t,
                            [&st, touch, k = tabs[i]] {
                                st.form.kind = k;
                                touch();
                            });
            }

            float fy = 40.0f;  // = 96−56：相对滚动锚（need337）
            drawLabel(ui, "schedule.edit.name.label", x0, fy, "名称", t);
            components::input(ui, "schedule.edit.name")
                .position(x0, fy + 20.0f)
                .size(innerW, 36.0f)
                .value(st.form.name)
                .placeholder("规则名称")
                .fontSize(t.sizes.fontSizeBody)
                .theme(themeTokens)
                .onChange([&st, touch](const std::string& v) {
                    st.form.name = v;
                    touch();
                })
                // need297 E2-a（#156 §9）：名称框 Enter=保存同链、Esc=取消——
                // 与底部按钮对共用 doSave/doCancel，校验红字/落库失败行为一致
                .onEnter(doSave)
                .onCancel(doCancel)
                .build();
            fy += 72.0f;

            // 启用开关行（池140：启停收进编辑弹窗一步直达；need336 归位可见表单
            // 区——名称行之后，组件归一 ui_kit::wswitch 既有件。原表单首行
            // toggleSwitch 形态老板验收不认，禁再回迁首行）
            drawLabel(ui, "schedule.edit.enabled.label", x0, fy, "启用", t);
            ui_kit::wswitch(ui, "schedule.edit.enabled", st.form.enabled,
                            x0 + 60.0f, fy + 2.0f, 44.0f, 24.0f, t,
                            [&st](bool v) { st.form.enabled = v; });
            fy += 44.0f;

            // 各 kind 的参数行（占位布局：字段输入 + 语义标签）
            if (st.form.kind == core::schedule::RuleKind::Once) {
                drawLabel(ui, "schedule.edit.once.label", x0, fy, "触发时刻（YYYY-MM-DD HH:MM）", t);
                components::input(ui, "schedule.edit.once.at_local")
                    .position(x0, fy + 20.0f)
                    .size(innerW, 36.0f)
                    .value(st.form.onceAtLocal)
                    .fontSize(t.sizes.fontSizeBody)
                    .theme(themeTokens)
                    .onChange([&st](const std::string& v) { st.form.onceAtLocal = v; })
                    .build();
                fy += 72.0f;
            } else if (st.form.kind == core::schedule::RuleKind::Interval) {
                drawLabel(ui, "schedule.edit.interval.label", x0, fy, "间隔秒数（≥1）", t);
                components::input(ui, "schedule.edit.interval.every_sec")
                    .position(x0, fy + 20.0f)
                    .size(innerW, 36.0f)
                    .value(std::to_string(st.form.intervalEverySec))
                    .fontSize(t.sizes.fontSizeBody)
                    .theme(themeTokens)
                    .onChange([&st](const std::string& v) {
                        st.form.intervalEverySec = std::atoll(v.c_str());
                    })
                    .build();
                fy += 72.0f;
            } else if (st.form.kind == core::schedule::RuleKind::Calendar) {
                drawLabel(ui, "schedule.edit.calendar.unit.label", x0, fy, "周期单位", t);
                const struct { const char* key; const char* label; } kUnits[4] = {
                    {"day", "每天"}, {"week", "每周"}, {"month", "每月"}, {"year", "每年"},
                };
                for (int i = 0; i < 4; ++i) {
                    drawKindTab(ui, "schedule.edit.calendar.unit." + std::to_string(i),
                                x0 + static_cast<float>(i) * ((innerW / 4.0f)), fy + 20.0f, innerW / 4.0f,
                                30.0f, kUnits[i].label, st.form.calendarUnit == kUnits[i].key, t,
                                [&st, k = std::string(kUnits[i].key)] {
                                    st.form.calendarUnit = k;
                                });
                }
                fy += 56.0f;
                // 每 N 周 [周几] HH:MM 控件形态
                if (st.form.calendarUnit == "week") {
                    drawLabel(ui, "schedule.edit.calendar.n.label", x0, fy, "每 N 周（N≥1）", t);
                    components::input(ui, "schedule.edit.calendar.interval")
                        .position(x0, fy + 20.0f)
                        .size(120.0f, 36.0f)
                        .value(std::to_string(st.form.calendarInterval))
                        .fontSize(t.sizes.fontSizeBody)
                        .theme(themeTokens)
                        .onChange([&st](const std::string& v) {
                            st.form.calendarInterval = std::max(1, std::atoi(v.c_str()));
                        })
                        .build();
                    const char* kDayNames[7] = {"日", "一", "二", "三", "四", "五", "六"};
                    for (int i = 0; i < 7; ++i) {
                        const bool on = std::find(st.form.calendarWeekdays.begin(),
                                                  st.form.calendarWeekdays.end(),
                                                  i) != st.form.calendarWeekdays.end();
                        drawChannelChip(ui, "schedule.edit.calendar.weekday." + std::to_string(i),
                                        x0 + 140.0f + static_cast<float>(i) * 46.0f, fy + 20.0f,
                                        40.0f, 36.0f, std::string("周") + kDayNames[i], on, t,
                                        [&st, i] {
                                            auto& v = st.form.calendarWeekdays;
                                            const auto it = std::find(v.begin(), v.end(), i);
                                            if (it == v.end()) v.push_back(i);
                                            else v.erase(it);
                                        });
                    }
                    fy += 72.0f;
                    drawLabel(ui, "schedule.edit.calendar.anchor.label", x0, fy,
                              "锚定日期（其周几须在所选周几中）", t);
                    components::input(ui, "schedule.edit.calendar.anchor_date")
                        .position(x0, fy + 20.0f)
                        .size(innerW, 36.0f)
                        .value(st.form.calendarAnchorDate)
                        .fontSize(t.sizes.fontSizeBody)
                        .theme(themeTokens)
                        .onChange([&st](const std::string& v) {
                            st.form.calendarAnchorDate = v;
                        })
                        .build();
                    fy += 72.0f;
                }
                if (st.form.calendarUnit == "month" || st.form.calendarUnit == "year") {
                    drawLabel(ui, "schedule.edit.calendar.monthday.label", x0, fy,
                              "第 N 天（1..31）", t);
                    components::input(ui, "schedule.edit.calendar.month_day")
                        .position(x0, fy + 20.0f)
                        .size(120.0f, 36.0f)
                        .value(std::to_string(st.form.calendarMonthDay))
                        .fontSize(t.sizes.fontSizeBody)
                        .theme(themeTokens)
                        .onChange([&st](const std::string& v) {
                            st.form.calendarMonthDay = std::max(1, std::atoi(v.c_str()));
                            st.form.calendarHasMonthDay = true;
                            st.form.calendarHasNthWeekday = false;
                            st.form.calendarLastWorkday = false;
                        })
                        .build();
                    drawLabel(ui, "schedule.edit.calendar.nth.label", x0 + 140.0f, fy,
                              "第 N 个周几", t);
                    components::input(ui, "schedule.edit.calendar.nth")
                        .position(x0 + 140.0f, fy + 20.0f)
                        .size(60.0f, 36.0f)
                        .value(std::to_string(st.form.calendarNth))
                        .fontSize(t.sizes.fontSizeBody)
                        .theme(themeTokens)
                        .onChange([&st](const std::string& v) {
                            st.form.calendarNth = std::max(1, std::atoi(v.c_str()));
                            st.form.calendarHasMonthDay = false;
                            st.form.calendarHasNthWeekday = true;
                            st.form.calendarLastWorkday = false;
                        })
                        .build();
                    fy += 72.0f;
                }
                if (st.form.calendarUnit == "day") {
                    drawLabel(ui, "schedule.edit.calendar.workdays.label", x0, fy,
                              "工作日（勾选 = 过滤周六日）", t);
                    const bool on = st.form.calendarWorkdaysOnly;
                    drawChannelChip(ui, "schedule.edit.calendar.workdays", x0, fy + 20.0f,
                                    120.0f, 36.0f, "仅工作日", on, t, [&st] {
                                        st.form.calendarWorkdaysOnly = !st.form.calendarWorkdaysOnly;
                                    });
                    fy += 72.0f;
                }
                drawLabel(ui, "schedule.edit.calendar.time.label", x0, fy, "时刻 HH:MM", t);
                components::input(ui, "schedule.edit.calendar.time")
                    .position(x0, fy + 20.0f)
                    .size(120.0f, 36.0f)
                    .value(formatTime(st.form.calendarHour, st.form.calendarMinute))
                    .fontSize(t.sizes.fontSizeBody)
                    .theme(themeTokens)
                    .onChange([&st](const std::string& v) {
                        int h = 0, mi = 0;
                        if (parseTimeText(v, h, mi)) {
                            st.form.calendarHour = h;
                            st.form.calendarMinute = mi;
                        }
                    })
                    .build();
                fy += 72.0f;
            } else if (st.form.kind == core::schedule::RuleKind::Cron) {
                drawLabel(ui, "schedule.edit.cron.label", x0, fy, "cron 表达式（分 时 日 月 周）", t);
                components::input(ui, "schedule.edit.cron.expr")
                    .position(x0, fy + 20.0f)
                    .size(innerW, 36.0f)
                    .value(st.form.cronExpr)
                    .fontSize(t.sizes.fontSizeBody)
                    .theme(themeTokens)
                    .onChange([&st](const std::string& v) { st.form.cronExpr = v; })
                    .build();
                fy += 72.0f;
            } else if (st.form.kind == core::schedule::RuleKind::Event) {
                std::string names;
                for (size_t i = 0; i < st.form.eventNames.size(); ++i) {
                    if (i) names += ",";
                    names += st.form.eventNames[i];
                }
                drawLabel(ui, "schedule.edit.event.label", x0, fy, "事件名（逗号分隔）", t);
                components::input(ui, "schedule.edit.event.names")
                    .position(x0, fy + 20.0f)
                    .size(innerW, 36.0f)
                    .value(names)
                    .fontSize(t.sizes.fontSizeBody)
                    .theme(themeTokens)
                    .onChange([&st](const std::string& v) {
                        st.form.eventNames.clear();
                        std::string cur;
                        for (char c : v) {
                            if (c == ',') {
                                if (!cur.empty()) st.form.eventNames.push_back(cur);
                                cur.clear();
                            } else {
                                cur += c;
                            }
                        }
                        if (!cur.empty()) st.form.eventNames.push_back(cur);
                    })
                    .build();
                fy += 72.0f;
            }

            // 动作五选（§4.3）+ 错过策略三选（§4.6）
            drawLabel(ui, "schedule.edit.action.label", x0, fy, "动作", t);
            // remind/remind_open/alarm 的 actionJson 三字段重组：输入框只回调自己那一个字段，
            // 其余字段保留现值（切换动作后已填内容不丢）。
            const auto setActionField = [&st](const char* key, const std::string& value) {
                std::string title = actionJsonField(st.form.actionJson, "title");
                std::string body = actionJsonField(st.form.actionJson, "body");
                std::string deeplink = actionJsonField(st.form.actionJson, "deeplink");
                if (std::string(key) == "title") title = value;
                else if (std::string(key) == "body") body = value;
                else deeplink = value;
                std::string json = "{";
                const char* sep = "";
                const auto append = [&](const char* k, const std::string& v) {
                    if (v.empty()) return;
                    json += std::string(sep) + "\"" + k + "\":\"" + escapeJsonString(v) + "\"";
                    sep = ",";
                };
                append("title", title);
                append("body", body);
                append("deeplink", deeplink);
                st.form.actionJson = json + "}";
            };
            // 「静默执行」（run_task）已下线：v1 无生产任务注册源，选中即保存失败。
            // 存量 run_task 规则回填后四个页签全不选中（= 回到待选态），预览区红字
            // 提示重选，保存被拦——不静默改写动作。
            const struct { const char* key; const char* label; } kActions[4] = {
                {"remind", "仅提醒"}, {"remind_open", "提醒并打开"},
                {"webhook_only", "仅投递"}, {"alarm", "闹钟"},
            };
            for (int i = 0; i < 4; ++i) {
                drawKindTab(ui, "schedule.edit.action." + std::to_string(i),
                            x0 + static_cast<float>(i) * (innerW / 4.0f), fy + 20.0f, innerW / 4.0f, 30.0f,
                            kActions[i].label, st.form.actionKind == kActions[i].key, t,
                            [&st, k = std::string(kActions[i].key)] {
                                st.form.actionKind = k;
                                // bug622⑤：切换动作类型表单高度突变（闹钟多行框 ↔
                                // 提醒单行框），标记次帧复位滚动位置。
                                st.pendingActionScrollReset = true;
                            });
            }
            fy += 56.0f;

            // 动作载荷动态区（§4.3）：remind/remind_open = 标题 + 正文；remind_open 另有 deeplink 输入 +
            // 常用页面点选（页面标识[:参数]，点选即整串填入）。
            if (st.form.actionKind == "remind_open") {
                drawLabel(ui, "schedule.edit.action.deeplink.label", x0, fy,
                          "打开页面（页面标识[:参数]）", t);
                components::input(ui, "schedule.edit.action.deeplink")
                    .position(x0, fy + 20.0f)
                    .size(innerW, 36.0f)
                    .value(actionJsonField(st.form.actionJson, "deeplink"))
                    .fontSize(t.sizes.fontSizeBody)
                    .theme(themeTokens)
                    .onChange([setActionField](const std::string& v) {
                        setActionField("deeplink", v);
                    })
                    .build();
                fy += 72.0f;
                const char* kPages[] = {"home", "markdown", "todo",
                                        "claude", "agent", "settings"};
                float px = x0;
                for (const char* p : kPages) {
                    drawChannelChip(ui, std::string("schedule.edit.action.page.") + p,
                                    px, fy, 96.0f, 30.0f, p, false, t, [setActionField, p] {
                                        setActionField("deeplink", p);
                                    });
                    px += 104.0f;
                }
                fy += 56.0f;
            }
            if (st.form.actionKind == "remind" || st.form.actionKind == "remind_open") {
                drawLabel(ui, "schedule.edit.action.title.label", x0, fy,
                          "提醒标题（留空取规则名称）", t);
                components::input(ui, "schedule.edit.action.title")
                    .position(x0, fy + 20.0f)
                    .size(innerW, 36.0f)
                    .value(actionJsonField(st.form.actionJson, "title"))
                    .placeholder("留空则用规则名")
                    .fontSize(t.sizes.fontSizeBody)
                    .theme(themeTokens)
                    .onChange([setActionField](const std::string& v) {
                        setActionField("title", v);
                    })
                    .build();
                fy += 72.0f;
                drawLabel(ui, "schedule.edit.action.body.label", x0, fy, "提醒内容", t);
                components::input(ui, "schedule.edit.action.body")
                    .position(x0, fy + 20.0f)
                    .size(innerW, 36.0f)
                    .value(actionJsonField(st.form.actionJson, "body"))
                    .placeholder("如 该开周会了")
                    .fontSize(t.sizes.fontSizeBody)
                    .theme(themeTokens)
                    .onChange([setActionField](const std::string& v) {
                        setActionField("body", v);
                    })
                    .build();
                fy += 72.0f;
            } else if (st.form.actionKind == "alarm") {
                drawLabel(ui, "schedule.edit.action.alarm.body.label", x0, fy,
                          "提示文本（留空显示「到点提醒：规则名」）", t);
                components::input(ui, "schedule.edit.action.alarm.body")
                    .position(x0, fy + 20.0f)
                    .size(innerW, 88.0f)
                    .value(actionJsonField(st.form.actionJson, "body"))
                    .placeholder("留空则显示「到点提醒：规则名」")
                    .fontSize(t.sizes.fontSizeBody)
                    .theme(themeTokens)
                    .multiline(true)
                    .onChange([setActionField](const std::string& v) {
                        setActionField("body", v);
                    })
                    .build();
                fy += 116.0f;
                ui.text("schedule.edit.action.alarm.hint")
                    .position(x0, fy)
                    .size(innerW, 16.0f)
                    .text("不发声，全屏晃动提醒，需手动关闭")
                    .fontSize(t.sizes.fontSizeSmall - 1.0f)
                    .color(t.colors.textTertiary)
                    .build();
                fy += 28.0f;
            }
            drawLabel(ui, "schedule.edit.policy.label", x0, fy, "错过策略", t);
            const struct { const char* key; const char* label; } kPolicies[3] = {
                {"once", "补一次"}, {"skip", "跳过"}, {"all", "全部补"},
            };
            for (int i = 0; i < 3; ++i) {
                drawKindTab(ui, "schedule.edit.policy." + std::to_string(i),
                            x0 + static_cast<float>(i) * (innerW / 3.0f), fy + 20.0f, innerW / 3.0f, 30.0f,
                            kPolicies[i].label, st.form.missedPolicy == kPolicies[i].key, t,
                            [&st, k = std::string(kPolicies[i].key)] {
                                st.form.missedPolicy = k;
                            });
            }
            fy += 56.0f;

            // 渠道多选（列表项来自 host.channels = ChannelRegistry + schedule_channel）；
            // 闹钟自带全屏呈现、action_runner alarm 分支不读渠道：alarm 下整块不绘制、fy 不推进（无空洞）
            if (st.form.actionKind != "alarm") {
                drawLabel(ui, "schedule.edit.channels.label", x0, fy, "通知渠道", t);
                if (host.channels.empty()) {
                    // bug621：零渠道纯空白无引导（走查 P2）——空态句 + 「去创建渠道」
                    // 就近入口；无 openChannels 回调（宿主未接）时只留提示句。
                    ui.text("schedule.edit.channels.empty")
                        .position(x0, fy + 20.0f)
                        .size(innerW, 16.0f)
                        .text("还没有通知渠道，提醒将无法投递")
                        .fontSize(t.sizes.fontSizeSmall - 1.0f)
                        .lineHeight(16.0f)
                        .color(t.colors.textTertiary)
                        .build();
                    if (host.openChannels) {
                        components::button(ui, "schedule.edit.channels.create")
                            .position(x0, fy + 42.0f)
                            .size(104.0f, 32.0f)
                            .text("去创建渠道")
                            .fontSize(t.sizes.fontSizeSmall - 1.0f)
                            .colors(t.colors.background, t.colors.hover,
                                    eui::mixColor(t.colors.surface, t.colors.primary, 0.15f))
                            .textColor(t.colors.primary)
                            .radius(t.sizes.radius)
                            .border(1.0f, t.colors.borderDefault)
                            .onClick([&host] { host.openChannels(); })
                            .build();
                    }
                    fy += 84.0f;
                } else {
                    float cx = x0;
                    for (size_t i = 0; i < host.channels.size(); ++i) {
                        const auto& ch = host.channels[i];
                        const bool on = std::find(st.form.channelIds.begin(),
                                                  st.form.channelIds.end(),
                                                  ch.id) != st.form.channelIds.end();
                        const float cw = 96.0f;
                        drawChannelChip(ui, "schedule.edit.channel." + std::to_string(i), cx,
                                        fy + 20.0f, cw, 36.0f, ch.label, on, t, [&st, ch] {
                                            auto& v = st.form.channelIds;
                                            const auto it = std::find(v.begin(), v.end(), ch.id);
                                            if (it == v.end()) v.push_back(ch.id);
                                            else v.erase(it);
                                        });
                        cx += cw + 8.0f;
                    }
                    fy += 72.0f;
                }
            }

            // 实时预览接下来 5 次（经 nextFire 迭代）。红字不在此渲染——bug619：
            // 校验/保存失败统一走壳底固定槽（单一来源，见内容 lambda 尾），避免
            // 错误沉在滚动内容底部不可见。
            drawLabel(ui, "schedule.edit.preview.label", x0, fy, "接下来 5 次", t);
            {
                std::string lines;
                for (size_t i = 0; i < st.previewCache.size(); ++i) {
                    std::tm local{};
                    core::time::localTime(static_cast<std::time_t>(st.previewCache[i]), &local);
                    if (i) lines += "\n";
                    lines += formatDate(local.tm_year + 1900, local.tm_mon + 1,
                                        local.tm_mday) +
                             " " + formatTime(local.tm_hour, local.tm_min);
                }
                if (st.previewCache.empty() && st.form.kind != core::schedule::RuleKind::Event &&
                    st.form.kind != core::schedule::RuleKind::Resident) {
                    lines = "无下次触发时刻";
                }
                ui.text("schedule.edit.preview")
                    .position(x0, fy + 20.0f)
                    .size(innerW, 88.0f)
                    .text(lines)
                    .fontSize(t.sizes.fontSizeSmall)
                    .lineHeight(18.0f)
                    .color(t.colors.textSecondary)
                    .build();
            }
            fy += 120.0f;

            // need337：内容底回写（面板绝对底）——壳高 provider 按 −69、滚动
            // 量高与 fields 层高按 −56 消费，三处同源自收敛。删除唯一入口在头区
            // chip（need336；bug621 撤壳底 thirdAction）。
            st.contentBottom = viewTop + fy;
            })
                .build();
            })
            .build();

        // bug619：保存/校验失败红字固定槽（壳底、不随表单滚动）——saveError
        // 优先于表单校验红字，失败当帧即显；空态保留槽位避免布局跳变。
        const std::string saveError =
            !st.saveError.empty() ? st.saveError : st.form.errorText;
        ui.text("schedule.edit.saveError")
            .position(x0, area.y + area.h - kSaveErrorBarH)
            .size(innerW, kSaveErrorBarH)
            .text(saveError)
            .fontSize(t.sizes.fontSizeSmall)
            .lineHeight(16.0f)
            .verticalAlign(eui::VerticalAlign::Center)
            .color(t.colors.errorText)
            .build();
        // bug622②：滚动区底缘渐隐带（渐变 rect，表面色透明→不透明）——小窗
        // （1000×640）内容 676 高 vs 视口 359 时，底缘硬切 + label 半截；渐隐给出
        // 「下方还有内容」的连续暗示。贴滚动视口底、不占内容高；用 ignoreLayout
        // 脱离壳内容流（绝对定位），不拦命中（无 onTap/onHover）。
        {
            constexpr float kFadeH = 24.0f;
            const eui::Color surf = t.colors.surface;
            ui.rect("schedule.edit.scroll.fade")
                .position(x0, area.y + area.h - kSaveErrorBarH - kFadeH)
                .size(innerW, kFadeH)
                .ignoreLayout()
                .gradient(eui::Color{surf.r, surf.g, surf.b, 0.0f}, surf,
                          eui::GradientDirection::Vertical)
                .build();
        }
        });
}

}  // namespace module::schedule::ui
