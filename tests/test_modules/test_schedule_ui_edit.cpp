// 定时调度编辑弹窗（波 S7b）纯逻辑契约：表单 ↔ spec_json 六 kind 往返、锚定日期
// 周几校验、预览 5 次迭代、渠道多选落 channel_ids、非法 spec 红字不落库。
// 每条用例对应一个业务场景并注明防什么事故；规则解析/时刻计算一律走
// core::schedule（交接文档 §3 冻结契约），本文件不测时刻算法本身。
#include "doctest.h"

#include "core/schedule_rule.h"
#include "core/theme.h"
#include "core/time.h"
#include "module_schedule/schedule_ui_edit.h"
#include "ui_kit/dialog_shell.h"  // kDialogInsetX（头部 chip 右缘对齐定点断言）

#include <cmath>

namespace {

using core::schedule::RuleKind;
using module::schedule::ui::EditFormState;

// 本地墙钟 → Unix 秒（mktime(tm_isdst=-1)，测试只对墙钟时刻断言，跨时区/DST 稳定）
int64_t localUnix(int y, int m, int d, int h, int mi, int s = 0) {
    std::tm t{};
    t.tm_year = y - 1900;
    t.tm_mon = m - 1;
    t.tm_mday = d;
    t.tm_hour = h;
    t.tm_min = mi;
    t.tm_sec = s;
    t.tm_isdst = -1;
    return static_cast<int64_t>(std::mktime(&t));
}

core::schedule::FireContext makeCtx(int64_t nowUnix) {
    core::schedule::FireContext ctx;
    ctx.nowUnix = nowUnix;
    core::time::localTime(static_cast<std::time_t>(nowUnix), &ctx.localNow);
    ctx.lastEvalAt = nowUnix;
    return ctx;
}

// 工作日 09:00 的日历表单（unit=day + anchor_date；day/week 都要求 anchor_date）
EditFormState makeDailyForm() {
    EditFormState f;
    f.channelIds = {1};  // 默认动作 remind 须有渠道（零渠道保存被拦）
    f.kind = RuleKind::Calendar;
    f.calendarUnit = "day";
    f.calendarInterval = 1;
    f.calendarHour = 9;
    f.calendarMinute = 0;
    f.calendarAnchorDate = "2026-10-27";  // 周二
    return f;
}

// 浮点近似比较（test_ui_kit_selection.cpp 口径，epsilon=0.01）
bool floatEq(float a, float b) { return std::fabs(a - b) < 0.01f; }

}  // namespace

// 防：once 表单字段与 spec_json 字段脱节，闹钟存错时刻（at_local 形态）。
REGISTER_TEST(scheduleEditRoundTripOnceLocal, "schedule 编辑弹窗：once(at_local) 表单→spec_json 往返", {
    EditFormState f;
    f.channelIds = {1};  // 默认动作 remind 须有渠道（零渠道保存被拦）
    f.kind = RuleKind::Once;
    f.onceUseLocal = true;
    f.onceAtLocal = "2026-11-02 08:30";
    const auto spec = module::schedule::ui::validateAndParse(f);
    DOCTEST_REQUIRE(spec.isOk());
    DOCTEST_REQUIRE(spec.value().kind == RuleKind::Once);
    DOCTEST_REQUIRE(spec.value().hasAtLocal);
    DOCTEST_CHECK(spec.value().atLocal.tm_year + 1900 == 2026);
    DOCTEST_CHECK(spec.value().atLocal.tm_mon + 1 == 11);
    DOCTEST_CHECK(spec.value().atLocal.tm_mday == 2);
    DOCTEST_CHECK(spec.value().atLocal.tm_hour == 8);
    DOCTEST_CHECK(spec.value().atLocal.tm_min == 30);
    return true;
});

// 防：once 绝对时刻形态（at）与本地形态（at_local）互串。
REGISTER_TEST(scheduleEditRoundTripOnceAt, "schedule 编辑弹窗：once(at) 表单→spec_json 往返", {
    EditFormState f;
    f.channelIds = {1};  // 默认动作 remind 须有渠道（零渠道保存被拦）
    f.kind = RuleKind::Once;
    f.onceUseLocal = false;
    f.onceAtUnix = 1700000000;
    const auto spec = module::schedule::ui::validateAndParse(f);
    DOCTEST_REQUIRE(spec.isOk());
    DOCTEST_CHECK(spec.value().hasAt);
    DOCTEST_CHECK(spec.value().atUnix == 1700000000);
    DOCTEST_CHECK_FALSE(spec.value().hasAtLocal);
    return true;
});

// 防：interval 网格参数（every_sec/anchor/window）在表单↔JSON 间丢失导致相位漂移。
REGISTER_TEST(scheduleEditRoundTripInterval, "schedule 编辑弹窗：interval 表单→spec_json 往返", {
    EditFormState f;
    f.channelIds = {1};  // 默认动作 remind 须有渠道（零渠道保存被拦）
    f.kind = RuleKind::Interval;
    f.intervalEverySec = 1800;
    f.intervalAnchor = 1000;
    f.intervalWindow = 10;
    const auto spec = module::schedule::ui::validateAndParse(f);
    DOCTEST_REQUIRE(spec.isOk());
    DOCTEST_CHECK(spec.value().kind == RuleKind::Interval);
    DOCTEST_CHECK(spec.value().everySec == 1800);
    DOCTEST_CHECK(spec.value().anchor == 1000);
    DOCTEST_CHECK(spec.value().windowSec == 10);
    return true;
});

// 防：周规则的周几/相位锚点（anchor_date）在表单↔JSON 间漂移（每两周周二 09:00）。
REGISTER_TEST(scheduleEditRoundTripCalendarWeek, "schedule 编辑弹窗：calendar(week) 表单→spec_json 往返", {
    EditFormState f;
    f.channelIds = {1};  // 默认动作 remind 须有渠道（零渠道保存被拦）
    f.kind = RuleKind::Calendar;
    f.calendarUnit = "week";
    f.calendarInterval = 2;
    f.calendarWeekdays = {2};  // 周二
    f.calendarHour = 9;
    f.calendarMinute = 0;
    f.calendarAnchorDate = "2026-10-27";  // 周二
    const auto spec = module::schedule::ui::validateAndParse(f);
    DOCTEST_REQUIRE(spec.isOk());
    const auto& c = spec.value().calendar;
    DOCTEST_CHECK(c.unit == core::schedule::CalendarSpec::Unit::Week);
    DOCTEST_CHECK(c.interval == 2);
    DOCTEST_CHECK(c.weekdays[2]);
    DOCTEST_CHECK_FALSE(c.weekdays[1]);
    DOCTEST_CHECK(c.hour == 9);
    DOCTEST_CHECK(c.minute == 0);
    DOCTEST_CHECK(c.anchorDayNum == core::time::daysFromCivil(2026, 10, 27));
    return true;
});

// 防：每月三种选择器（第 N 天 / 第 N 个周几 / 最后工作日）互串。
REGISTER_TEST(scheduleEditRoundTripCalendarMonthSelectors, "schedule 编辑弹窗：calendar(month) 三选择器往返", {
    {
        EditFormState f;
        f.channelIds = {1};  // 默认动作 remind 须有渠道（零渠道保存被拦）
        f.kind = RuleKind::Calendar;
        f.calendarUnit = "month";
        f.calendarHasMonthDay = true;
        f.calendarMonthDay = 15;
        f.calendarHour = 10;
        f.calendarMinute = 0;
        const auto spec = module::schedule::ui::validateAndParse(f);
        DOCTEST_REQUIRE(spec.isOk());
        DOCTEST_CHECK(spec.value().calendar.hasMonthDay);
        DOCTEST_CHECK(spec.value().calendar.monthDay == 15);
    }
    {
        EditFormState f;
        f.channelIds = {1};  // 默认动作 remind 须有渠道（零渠道保存被拦）
        f.kind = RuleKind::Calendar;
        f.calendarUnit = "month";
        f.calendarHasMonthDay = false;
        f.calendarHasNthWeekday = true;
        f.calendarNth = 2;
        f.calendarNthWeekday = 1;  // 周一
        f.calendarHour = 9;
        const auto spec = module::schedule::ui::validateAndParse(f);
        DOCTEST_REQUIRE(spec.isOk());
        DOCTEST_CHECK(spec.value().calendar.hasNthWeekday);
        DOCTEST_CHECK(spec.value().calendar.nth == 2);
        DOCTEST_CHECK(spec.value().calendar.nthWeekday == 1);
    }
    {
        EditFormState f;
        f.channelIds = {1};  // 默认动作 remind 须有渠道（零渠道保存被拦）
        f.kind = RuleKind::Calendar;
        f.calendarUnit = "month";
        f.calendarHasMonthDay = false;
        f.calendarLastWorkday = true;
        f.calendarHour = 17;
        const auto spec = module::schedule::ui::validateAndParse(f);
        DOCTEST_REQUIRE(spec.isOk());
        DOCTEST_CHECK(spec.value().calendar.lastWorkday);
    }
    return true;
});

// 防：「工作日 09:00」控件形态的 workdays_only 标志丢失（周末误触发）。
REGISTER_TEST(scheduleEditRoundTripCalendarWorkdays, "schedule 编辑弹窗：calendar(day+工作日) 往返", {
    EditFormState f = makeDailyForm();
    f.calendarWorkdaysOnly = true;
    const auto spec = module::schedule::ui::validateAndParse(f);
    DOCTEST_REQUIRE(spec.isOk());
    DOCTEST_CHECK(spec.value().calendar.unit == core::schedule::CalendarSpec::Unit::Day);
    DOCTEST_CHECK(spec.value().calendar.workdaysOnly);
    DOCTEST_CHECK(spec.value().calendar.hour == 9);
    return true;
});

// 防：cron 表达式经 JSON 转义损坏（空格/星号/逗号）。
REGISTER_TEST(scheduleEditRoundTripCron, "schedule 编辑弹窗：cron 表单→spec_json 往返", {
    EditFormState f;
    f.channelIds = {1};  // 默认动作 remind 须有渠道（零渠道保存被拦）
    f.kind = RuleKind::Cron;
    f.cronExpr = "30 9 * * 1-5";
    const auto spec = module::schedule::ui::validateAndParse(f);
    DOCTEST_REQUIRE(spec.isOk());
    DOCTEST_CHECK(spec.value().kind == RuleKind::Cron);
    return true;
});

// 防：event 事件名列表与冷却在表单↔JSON 间丢失；resident 空 spec 被解析器拒收。
REGISTER_TEST(scheduleEditRoundTripEventAndResident, "schedule 编辑弹窗：event/resident 往返", {
    {
        EditFormState f;
        f.channelIds = {1};  // 默认动作 remind 须有渠道（零渠道保存被拦）
        f.kind = RuleKind::Event;
        f.eventNames = {"todo:saved", "note:edit"};
        f.eventCooldownSec = 60;
        const auto spec = module::schedule::ui::validateAndParse(f);
        DOCTEST_REQUIRE(spec.isOk());
        DOCTEST_REQUIRE(spec.value().events.size() == 2);
        DOCTEST_CHECK(spec.value().events[0] == "todo:saved");
        DOCTEST_CHECK(spec.value().events[1] == "note:edit");
        DOCTEST_CHECK(spec.value().cooldownSec == 60);
    }
    {
        EditFormState f;
        f.channelIds = {1};  // 默认动作 remind 须有渠道（零渠道保存被拦）
        f.kind = RuleKind::Resident;
        const auto spec = module::schedule::ui::validateAndParse(f);
        DOCTEST_REQUIRE(spec.isOk());
        DOCTEST_CHECK(spec.value().kind == RuleKind::Resident);
    }
    return true;
});

// 防：用户选了周一但锚定日期是周二时静默保存 → 相位错位（每两周规则整体错一周）。
REGISTER_TEST(scheduleEditAnchorWeekdayMismatchRejected, "schedule 编辑弹窗：anchor_date 周几与所选周几不匹配拒绝保存", {
    EditFormState f;
    f.channelIds = {1};  // 默认动作 remind 须有渠道（零渠道保存被拦）
    f.kind = RuleKind::Calendar;
    f.calendarUnit = "week";
    f.calendarWeekdays = {1};       // 只勾周一
    f.calendarAnchorDate = "2026-10-27";  // 周二
    const auto bad = module::schedule::ui::validateAndParse(f);
    DOCTEST_CHECK(bad.isFail());
    DOCTEST_CHECK(bad.errorMessage().find("锚定日期") != std::string::npos);  // 红字文案可展示

    f.calendarWeekdays = {2};  // 改勾周二 → 通过
    const auto good = module::schedule::ui::validateAndParse(f);
    DOCTEST_CHECK(good.isOk());
    return true;
});

// 防：月规则三选择器全不选时落库出「永不触发」的哑规则。
REGISTER_TEST(scheduleEditMonthSelectorRequired, "schedule 编辑弹窗：month 三选择器至少其一", {
    EditFormState f;
    f.channelIds = {1};  // 默认动作 remind 须有渠道（零渠道保存被拦）
    f.kind = RuleKind::Calendar;
    f.calendarUnit = "month";
    f.calendarHasMonthDay = false;
    f.calendarHasNthWeekday = false;
    f.calendarLastWorkday = false;
    DOCTEST_CHECK(module::schedule::ui::validateAndParse(f).isFail());
    return true;
});

// 防：预览自算而非 nextFire 迭代，与引擎实际触发时刻漂移（预览 09:00 实际 10:00）。
REGISTER_TEST(scheduleEditPreviewFiveIterations, "schedule 编辑弹窗：预览 5 次 = nextFire 迭代契约", {
    EditFormState f = makeDailyForm();  // 每天 09:00
    const int64_t after = localUnix(2026, 10, 27, 8, 0);
    const auto preview = module::schedule::ui::previewNextFires(f, after, makeCtx(after));
    DOCTEST_REQUIRE(preview.isOk());
    DOCTEST_REQUIRE(preview.value().size() == 5);
    for (int i = 0; i < 5; ++i) {
        const int64_t expect = localUnix(2026, 10, 27 + i, 9, 0);
        DOCTEST_CHECK(preview.value()[static_cast<size_t>(i)] == expect);
        if (i > 0) {
            DOCTEST_CHECK(preview.value()[static_cast<size_t>(i)] >
                  preview.value()[static_cast<size_t>(i - 1)]);  // 严格递增
        }
    }
    return true;
});

// 防：一次性规则预览越界（过去时刻 → 空预览而非 5 个历史时刻）。
REGISTER_TEST(scheduleEditPreviewOncePastIsEmpty, "schedule 编辑弹窗：一次性已过 → 预览为空", {
    EditFormState f;
    f.channelIds = {1};  // 默认动作 remind 须有渠道（零渠道保存被拦）
    f.kind = RuleKind::Once;
    f.onceUseLocal = true;
    f.onceAtLocal = "2020-01-01 09:00";
    const int64_t now = localUnix(2026, 10, 27, 8, 0);
    const auto preview = module::schedule::ui::previewNextFires(f, now, makeCtx(now));
    DOCTEST_REQUIRE(preview.isOk());
    DOCTEST_CHECK(preview.value().empty());
    return true;
});

// 防：过期一次性规则静默落库为「启用」哑火规则（bug620，走查 P1）——nextFire
// 返回空仍按成功落库，卡片绿开关 + 下次「—」，永不触发且无感知。保存期必须
// 红字拦截（buildRuleRecord fail），且预览不拦（预览只读反馈，先看时刻）。
REGISTER_TEST(scheduleEditExpiredOnceSaveRejected,
              "schedule 编辑弹窗：过期一次性规则保存红字拦截，预览不受影响", {
    EditFormState f;
    f.channelIds = {1};
    f.kind = RuleKind::Once;
    f.onceUseLocal = true;
    f.onceAtLocal = "2020-01-01 09:00";
    const int64_t now = localUnix(2026, 10, 27, 8, 0);
    // 预览照旧为空（不拦预览）
    const auto preview = module::schedule::ui::previewNextFires(f, now, makeCtx(now));
    DOCTEST_REQUIRE(preview.isOk());
    DOCTEST_CHECK(preview.value().empty());
    // 保存拦截 + 红字文案
    const auto rec = module::schedule::ui::buildRuleRecord(f, makeCtx(now));
    DOCTEST_CHECK(rec.isFail());
    DOCTEST_CHECK(rec.errorMessage().find("触发时刻已过") != std::string::npos);
    // 未来时刻不受影响（回退成恒拦即本用例必红）
    f.onceAtLocal = "2027-01-01 09:00";
    const auto ok = module::schedule::ui::buildRuleRecord(f, makeCtx(now));
    DOCTEST_REQUIRE(ok.isOk());
    DOCTEST_REQUIRE(ok.value().nextFireAt.has_value());
    return true;
});

// 防：渠道多选/动作/错过策略在保存载荷中丢失 → 投递错渠道、错过策略被重置为默认。
REGISTER_TEST(scheduleEditBuildRecordChannelsAndPolicy, "schedule 编辑弹窗：保存载荷含 channel_ids/动作/策略与重算的 next_fire_at", {
    EditFormState f = makeDailyForm();
    f.name = "工作日提醒";
    f.actionKind = "remind_open";
    f.channelIds = {1, 3};
    f.missedPolicy = "all";
    const int64_t now = localUnix(2026, 10, 27, 8, 0);
    const auto rec = module::schedule::ui::buildRuleRecord(f, makeCtx(now));
    DOCTEST_REQUIRE(rec.isOk());
    DOCTEST_CHECK(rec.value().kind == "calendar");
    DOCTEST_CHECK(rec.value().name == "工作日提醒");
    DOCTEST_CHECK(rec.value().actionKind == "remind_open");
    DOCTEST_REQUIRE(rec.value().channelIds.size() == 2);
    DOCTEST_CHECK(rec.value().channelIds[0] == 1);
    DOCTEST_CHECK(rec.value().channelIds[1] == 3);
    DOCTEST_CHECK(rec.value().missedPolicy == "all");
    DOCTEST_REQUIRE(rec.value().nextFireAt.has_value());  // §4.4：保存时重算 next_fire_at
    DOCTEST_CHECK(*rec.value().nextFireAt == localUnix(2026, 10, 27, 9, 0));
    return true;
});

// 防：非法 spec 静默落库（cron 表达式非法必须红字挡住，不产生记录）。
REGISTER_TEST(scheduleEditInvalidSpecRejectedWithText, "schedule 编辑弹窗：非法 spec 红字不落库", {
    EditFormState f;
    f.channelIds = {1};  // 默认动作 remind 须有渠道（零渠道保存被拦）
    f.kind = RuleKind::Cron;
    f.cronExpr = "not-a-cron";
    const auto spec = module::schedule::ui::validateAndParse(f);
    DOCTEST_CHECK(spec.isFail());
    DOCTEST_CHECK_FALSE(spec.errorMessage().empty());  // 红字文案
    const int64_t now = localUnix(2026, 10, 27, 8, 0);
    const auto rec = module::schedule::ui::buildRuleRecord(f, makeCtx(now));
    DOCTEST_CHECK(rec.isFail());  // 保存载荷不产出 = 不落库
    return true;
});

// 防：既有规则编辑回填时 kind/spec 字段映射错位（改保存后规则语义被静默改写）。
REGISTER_TEST(scheduleEditFormFromRecordRoundTrip, "schedule 编辑弹窗：RuleRecord → 表单回填 → 再保存不丢语义", {
    EditFormState f = makeDailyForm();
    f.name = "回填测试";
    f.channelIds = {2};
    f.missedPolicy = "skip";
    const int64_t now = localUnix(2026, 10, 27, 8, 0);
    const auto rec = module::schedule::ui::buildRuleRecord(f, makeCtx(now));
    DOCTEST_REQUIRE(rec.isOk());
    const auto back = module::schedule::ui::formFromRecord(rec.value());
    DOCTEST_REQUIRE(back.isOk());
    DOCTEST_CHECK(back.value().kind == RuleKind::Calendar);
    DOCTEST_CHECK(back.value().calendarUnit == "day");
    DOCTEST_CHECK(back.value().calendarHour == 9);
    DOCTEST_CHECK(back.value().channelIds.size() == 1);
    DOCTEST_CHECK(back.value().channelIds[0] == 2);
    DOCTEST_CHECK(back.value().missedPolicy == "skip");
    // 回填后的表单再保存 → spec 仍合法（往返闭环）
    const auto again = module::schedule::ui::buildRuleRecord(back.value(), makeCtx(now));
    DOCTEST_CHECK(again.isOk());
    return true;
});

// 防：编辑既有 cron 规则时表达式不回显（need290 cron-P0）——双击只想改名/启停，
// 直接保存会把表达式清空、规则失效。回填真源 = rec.specJson 的 expr 原串。
REGISTER_TEST(scheduleEditCronBackfill, "schedule 编辑弹窗：cron 规则回填表达式原串，不改直接保存语义不变", {
    EditFormState f;
    f.channelIds = {1};  // 默认动作 remind 须有渠道（零渠道保存被拦）
    f.kind = RuleKind::Cron;
    f.cronExpr = "30 9 * * 1-5";
    f.name = "cron 回填";
    const int64_t now = localUnix(2026, 10, 27, 8, 0);
    const auto rec = module::schedule::ui::buildRuleRecord(f, makeCtx(now));
    DOCTEST_REQUIRE(rec.isOk());
    const auto back = module::schedule::ui::formFromRecord(rec.value());
    DOCTEST_REQUIRE(back.isOk());
    DOCTEST_CHECK(back.value().kind == RuleKind::Cron);
    DOCTEST_CHECK(back.value().cronExpr == "30 9 * * 1-5");  // 修复前=空串（不回显）
    const auto again = module::schedule::ui::buildRuleRecord(back.value(), makeCtx(now));
    DOCTEST_REQUIRE(again.isOk());  // 不改表达式直接保存 → 载荷仍合法
    DOCTEST_CHECK(again.value().specJson == rec.value().specJson);  // 语义不变
    return true;
});

// 防：表达式为空仍静默保存（空 expr 必须红字拦截、不产出落库载荷）。
REGISTER_TEST(scheduleEditCronEmptyExprRejected, "schedule 编辑弹窗：cron 空表达式红字拦截不落库", {
    EditFormState f;
    f.channelIds = {1};  // 默认动作 remind 须有渠道（零渠道保存被拦）
    f.kind = RuleKind::Cron;
    f.cronExpr = "";
    const auto spec = module::schedule::ui::validateAndParse(f);
    DOCTEST_CHECK(spec.isFail());
    DOCTEST_CHECK_FALSE(spec.errorMessage().empty());  // 红字文案
    const int64_t now = localUnix(2026, 10, 27, 8, 0);
    const auto rec = module::schedule::ui::buildRuleRecord(f, makeCtx(now));
    DOCTEST_CHECK(rec.isFail());
    return true;
});

// 防：run_task（静默执行）下线后存量规则被静默改写——旧规则回填 actionKind 原值保留、
// 保存必须红字要求重选（不得落库成别的动作）；另钉动作下拉不含「静默执行」页签。
REGISTER_TEST(scheduleEditRunTaskRetiredRequiresReselect,
            "schedule 编辑弹窗：run_task 已下线，存量规则编辑要求重选动作", {
    EditFormState f = makeDailyForm();
    f.actionKind = "run_task";
    f.actionJson = R"({"key":"md.cleanup"})";
    const auto rejected = module::schedule::ui::validateAndParse(f);
    DOCTEST_CHECK(rejected.isFail());
    DOCTEST_CHECK_FALSE(rejected.errorMessage().empty());
    // 存量规则回填：formFromRecord 原样保留 run_task（不静默改写成别的动作）
    const int64_t now = localUnix(2026, 10, 27, 8, 0);
    auto rec = module::schedule::ui::buildRuleRecord(makeDailyForm(), makeCtx(now));
    DOCTEST_REQUIRE(rec.isOk());
    module::schedule::RuleRecord legacy = rec.value();
    legacy.name = "存量静默执行";
    legacy.actionKind = "run_task";
    legacy.actionJson = R"({"key":"md.cleanup"})";
    const auto back = module::schedule::ui::formFromRecord(legacy);
    DOCTEST_REQUIRE(back.isOk());
    DOCTEST_CHECK(back.value().actionKind == "run_task");
    DOCTEST_CHECK(back.value().actionJson.find("md.cleanup") != std::string::npos);
    // 重选为已下线之外的合法动作后即可保存
    f.actionKind = "alarm";
    f.actionJson = "{}";
    const auto ok = module::schedule::ui::validateAndParse(f);
    DOCTEST_CHECK(ok.isOk());
    return true;
});

// 防：动作下拉复活「静默执行」页签——run_task 无生产注册源，选它保存必然失败。
REGISTER_TEST(scheduleEditActionTabsExcludeRunTask, "schedule 编辑弹窗：动作下拉不含「静默执行」", {
    const auto& t = core::theme::current();
    eui::Ui ui;
    ui.begin("schedule_edit_action_tabs");
    module::schedule::ui::EditDialogState st;
    st.open = true;
    st.form.kind = core::schedule::RuleKind::Once;
    st.form.onceAtLocal = "2026-12-01 09:00";
    module::schedule::ui::EditDialogHost host;
    const eui::Screen screen{1280.0f, 800.0f};
    module::schedule::ui::drawEditDialog(ui, screen, t, st, host,
                                         makeCtx(localUnix(2026, 10, 27, 8, 0)));
    // 四个动作页签均在位，且任一页签文案都不含「静默执行」
    for (int i = 0; i < 4; ++i) {
        const auto* tab = ui.find("schedule.edit.action." + std::to_string(i) + ".text.normal");
        DOCTEST_REQUIRE(tab != nullptr);
        DOCTEST_CHECK(tab->text.find("静默执行") == std::string::npos);
    }
    DOCTEST_CHECK(ui.find("schedule.edit.action.4") == nullptr);  // 第五个页签已删
    ui.end();
    return true;
});

// 防：闹钟动作被白名单拒保存——alarm 载荷只有 body（title 运行时取规则名），且闹钟
// 自带呈现面，零渠道必须能落库并原样回填。
REGISTER_TEST(scheduleEditAlarmPayloadRoundTrip, "schedule 编辑弹窗：闹钟载荷 build/回填往返，不勾渠道可保存", {
    EditFormState f = makeDailyForm();
    f.name = "喝水闹钟";
    f.actionKind = "alarm";
    f.actionJson = R"({"body":"该喝水了"})";
    f.channelIds.clear();
    const auto spec = module::schedule::ui::validateAndParse(f);
    DOCTEST_REQUIRE(spec.isOk());  // alarm 在白名单内 + 不要求渠道
    const int64_t now = localUnix(2026, 10, 27, 8, 0);
    const auto rec = module::schedule::ui::buildRuleRecord(f, makeCtx(now));
    DOCTEST_REQUIRE(rec.isOk());
    DOCTEST_CHECK(rec.value().actionKind == "alarm");
    DOCTEST_CHECK(rec.value().actionJson == R"({"body":"该喝水了"})");
    DOCTEST_CHECK(rec.value().channelIds.empty());
    const auto back = module::schedule::ui::formFromRecord(rec.value());
    DOCTEST_REQUIRE(back.isOk());
    DOCTEST_CHECK(back.value().actionKind == "alarm");
    DOCTEST_CHECK(back.value().actionJson == rec.value().actionJson);  // 提示文本原串回填
    DOCTEST_CHECK(module::schedule::ui::buildRuleRecord(back.value(), makeCtx(now)).isOk());
    return true;
});

// 防：仅提醒零渠道被静默保存——老板实测「动作选仅提醒、未勾渠道 → 卡片显示成功
// 但什么都没发生」。remind/remind_open 空渠道必须红字拦（校验在保存路径
// buildRuleRecord，预览不拦）；勾了渠道后标题/正文原样落 action_json。
REGISTER_TEST(scheduleEditRemindEmptyChannelsRejected, "schedule 编辑弹窗：仅提醒/提醒并打开未勾渠道 → 红字拦保存", {
    EditFormState f = makeDailyForm();
    f.channelIds.clear();
    const int64_t now = localUnix(2026, 10, 27, 8, 0);
    const auto empty = module::schedule::ui::buildRuleRecord(f, makeCtx(now));
    DOCTEST_CHECK(empty.isFail());
    DOCTEST_CHECK(empty.errorMessage().find("仅提醒必须勾选至少一个通知渠道") != std::string::npos);

    f.actionKind = "remind_open";
    f.actionJson = R"({"deeplink":"home"})";
    DOCTEST_CHECK(module::schedule::ui::buildRuleRecord(f, makeCtx(now)).isFail());

    f.actionKind = "remind";
    f.channelIds = {1};
    f.actionJson = R"({"title":"站会","body":"10 点站会"})";
    const auto rec = module::schedule::ui::buildRuleRecord(f, makeCtx(now));
    DOCTEST_REQUIRE(rec.isOk());  // 勾了渠道即可保存
    DOCTEST_CHECK(rec.value().actionJson == R"({"title":"站会","body":"10 点站会"})");
    return true;
});

// 防：渠道校验移到保存路径后误伤预览——remind 空渠道时「接下来 5 次」预览区
// 仍显时刻（validateAndParse/previewNextFires 不拦渠道），保存才红字拦。
REGISTER_TEST(scheduleEditRemindEmptyChannelsPreviewStillWorks, "schedule 编辑弹窗：仅提醒未勾渠道预览仍出时刻、保存才拦", {
    EditFormState f = makeDailyForm();
    f.channelIds.clear();
    const int64_t now = localUnix(2026, 10, 27, 8, 0);
    const auto preview = module::schedule::ui::previewNextFires(f, now, makeCtx(now));
    DOCTEST_REQUIRE(preview.isOk());
    DOCTEST_CHECK(preview.value().size() > 0);
    DOCTEST_CHECK(module::schedule::ui::validateAndParse(f).isOk());
    const auto rec = module::schedule::ui::buildRuleRecord(f, makeCtx(now));
    DOCTEST_CHECK(rec.isFail());
    DOCTEST_CHECK(rec.errorMessage().find("仅提醒必须勾选") != std::string::npos);
    return true;
});

// 防：删除钮回退底区旧形态（need294 C1 手抄 danger 钮 y=h−56，老板验收不认
// ——危险操作须在可见头区，范式 = todo 详情头部 chips）。定点断言：chip 悬于
// 头区分隔线（y=52）上方、右缘贴 kDialogInsetX=24；点击走 host.requestDelete
// 既有延帧确认链入口（need#300 语义不变）；新建态（ruleId=0）不渲染。
REGISTER_TEST(scheduleEditDeleteChipInHeader, "schedule 编辑弹窗：删除=头部右缘 danger chip（定点+确认链）", {
    const auto& t = core::theme::current();
    {
        eui::Ui ui;
        ui.begin("schedule_edit_delete_chip");
        module::schedule::ui::EditDialogState st;
        st.open = true;
        st.ruleId = 42;
        st.form.kind = core::schedule::RuleKind::Once;
        st.form.name = "定点断言";
        st.form.onceAtLocal = "2026-12-01 09:00";
        module::schedule::ui::EditDialogHost host;
        int64_t deleted = 0;
        host.requestDelete = [&deleted](int64_t id) { deleted = id; };
        const eui::Screen screen{1280.0f, 800.0f};
        module::schedule::ui::drawEditDialog(ui, screen, t, st, host,
                                             makeCtx(localUnix(2026, 10, 27, 8, 0)));
        // 定点断言锚 stack 根节点（绝对坐标；.bg 等子节点坐标是 stack 相对 0,0）
        DOCTEST_REQUIRE_FIND(chip, ui.find("schedule.edit.delete"));
        DOCTEST_CHECK(chip->y < 52.0f);              // 头区（分隔线之上，非底区 h−56）
        DOCTEST_CHECK(floatEq(chip->y, 18.0f));      // 与标题同行（todo chip 范式 y）
        // 右缘贴 kDialogInsetX=24：Wide=640 → chip 宽 76 → x=540
        DOCTEST_CHECK(floatEq(chip->x, 540.0f));
        DOCTEST_REQUIRE_FIND(delBg, ui.find("schedule.edit.delete.bg"));
        DOCTEST_CHECK(floatEq(delBg->width.value, 76.0f));
        // 点击 → 宿主 requestDelete(ruleId)（延帧确认链入口，语义不变）
        DOCTEST_REQUIRE(delBg->onClick != nullptr);
        delBg->onClick();
        DOCTEST_CHECK_EQ(deleted, 42);
        ui.end();
    }
    {
        eui::Ui ui;
        ui.begin("schedule_edit_delete_chip_new");
        module::schedule::ui::EditDialogState st;
        st.open = true;
        st.ruleId = 0;  // 新建态
        st.form.kind = core::schedule::RuleKind::Once;
        st.form.onceAtLocal = "2026-12-01 09:00";
        module::schedule::ui::EditDialogHost host;
        host.requestDelete = [](int64_t) {};
        const eui::Screen screen{1280.0f, 800.0f};
        module::schedule::ui::drawEditDialog(ui, screen, t, st, host,
                                             makeCtx(localUnix(2026, 10, 27, 8, 0)));
        DOCTEST_CHECK(ui.find("schedule.edit.delete.bg") == nullptr);
        ui.end();
    }
    return true;
});

// 防：启用开关回退旧形态（need336 前=表单首行 components::toggleSwitch，老板
// 验收要求开关行并入可见表单区名称行之后、组件归一 ui_kit::wswitch 既有件）。
// 定点断言：wswitch track 位于名称输入行之下（x=x0+60 缩进列、y=96+72+2=170）。
REGISTER_TEST(scheduleEditEnableSwitchAfterName, "schedule 编辑弹窗：启用=wswitch 开关行在名称行后（定点）", {
    const auto& t = core::theme::current();
    eui::Ui ui;
    ui.begin("schedule_edit_enable_switch");
    module::schedule::ui::EditDialogState st;
    st.open = true;
    st.ruleId = 0;
    st.form.kind = core::schedule::RuleKind::Once;
    st.form.onceAtLocal = "2026-12-01 09:00";
    module::schedule::ui::EditDialogHost host;
    const eui::Screen screen{1280.0f, 800.0f};
    module::schedule::ui::drawEditDialog(ui, screen, t, st, host,
                                         makeCtx(localUnix(2026, 10, 27, 8, 0)));
    // 定点断言锚 stack 根节点（绝对坐标；.track/.thumb 子节点坐标 stack 相对）
    DOCTEST_REQUIRE_FIND(sw, ui.find("schedule.edit.enabled"));
    // 名称行（label 相对锚 y=40 + input 60..96）之后 → 开关行 label y=112、
    // switch y=114（need337 scrollView 架构：内容 y 相对滚动锚 56 记账，绝对
    // 摆位 170 = 56+114 不变；need348 合并把本机绝对记账换算为远端相对记账）
    DOCTEST_CHECK(floatEq(sw->x, 84.0f));       // x0(24)+60 缩进列（x 维维持绝对）
    DOCTEST_CHECK(floatEq(sw->y, 114.0f));
    DOCTEST_REQUIRE_FIND(track, ui.find("schedule.edit.enabled.track"));
    DOCTEST_REQUIRE_FIND(thumb, ui.find("schedule.edit.enabled.thumb"));
    DOCTEST_REQUIRE_FIND(nameStack, ui.find("schedule.edit.name"));
    DOCTEST_CHECK(sw->y > nameStack->y);        // 在名称行之后（非表单首行）
    DOCTEST_CHECK(sw->y > 86.0f);               // 在 kind 页签行（56..86）之下
    ui.end();
    return true;
});

// 防：保存/校验失败红字沉在滚动内容底部（bug619，1200x1000 下预览块 y=760
// 超出滚动视口底 751），点保存画面无变化。错误必须落在壳底固定槽（不随表单
// 滚动、frame 在视口内），且为唯一来源（预览块不再重复渲染红字）。
REGISTER_TEST(scheduleSaveErrorVisible,
             "schedule_save_error_visible：保存失败红字在壳底固定槽可见（不沉滚动底）", {
    module::schedule::ui::EditDialogState st;
    st.open = true;
    st.ruleId = 0;
    st.form.kind = core::schedule::RuleKind::Cron;
    st.form.name = "非法 cron";
    st.form.cronExpr = "99 99 * *";
    st.form.channelIds = {1};  // 默认动作 remind 须有渠道（排除渠道拦截干扰）
    module::schedule::ui::EditDialogHost host;
    const eui::Screen screen{1200.0f, 1000.0f};  // 复现档：滚动视口底 751
    const auto ctx = makeCtx(localUnix(2026, 10, 27, 8, 0));

    // 帧 1：点保存 → 校验失败写 st.saveError
    {
        eui::Ui ui;
        ui.begin("schedule_save_error_frame1");
        module::schedule::ui::drawEditDialog(ui, screen, core::theme::current(), st, host, ctx);
        const auto* confirm = ui.find("schedule.edit.dialog.confirm.bg");
        DOCTEST_REQUIRE(confirm != nullptr);
        DOCTEST_REQUIRE(confirm->onClick != nullptr);
        confirm->onClick();
        ui.end();
    }
    DOCTEST_CHECK_FALSE(st.saveError.empty());

    // 帧 2：重绘 + 布局，断言错误面在壳底固定槽且落在视口内
    eui::Ui ui;
    ui.begin("schedule_save_error_frame2");
    module::schedule::ui::drawEditDialog(ui, screen, core::theme::current(), st, host, ctx);
    ui.layout(screen.width, screen.height);
    const auto* err = ui.find("schedule.edit.saveError");
    DOCTEST_REQUIRE(err != nullptr);
    DOCTEST_CHECK(err->text == st.saveError);  // 固定槽显示保存失败文案
    // 固定槽几何（与字号档无关）：贴在滚动视口下沿之下（不随表单滚动）、
    // 落在面板内且不出屏幕——即错误面恒定在用户视野内。
    const auto* scroll = ui.find("schedule.edit.scroll");
    DOCTEST_REQUIRE(scroll != nullptr);
    const float scrollBottom = scroll->frame.y + scroll->frame.height;
    DOCTEST_CHECK(err->frame.y + 0.5f >= scrollBottom);
    const auto* panel = ui.find("schedule.edit.dialog.panel");
    DOCTEST_REQUIRE(panel != nullptr);
    DOCTEST_CHECK(err->frame.y + err->frame.height <=
                  panel->frame.y + panel->frame.height + 0.5f);
    DOCTEST_CHECK(err->frame.y + err->frame.height <= screen.height + 0.5f);
    // 单一来源：预览块不再渲染红字
    const auto* preview = ui.find("schedule.edit.preview");
    DOCTEST_REQUIRE(preview != nullptr);
    DOCTEST_CHECK(preview->text.find(st.saveError) == std::string::npos);
    ui.end();

    // 恢复合法输入 → 错误清除（固定槽空态）
    st.form.cronExpr = "0 9 * * *";
    st.saveError.clear();
    eui::Ui ui2;
    ui2.begin("schedule_save_error_frame3");
    module::schedule::ui::drawEditDialog(ui2, screen, core::theme::current(), st, host, ctx);
    ui2.layout(screen.width, screen.height);
    const auto* err2 = ui2.find("schedule.edit.saveError");
    DOCTEST_REQUIRE(err2 != nullptr);
    DOCTEST_CHECK(err2->text.empty());
    ui2.end();
    return true;
});

// 防：删除入口回退双份（bug621，走查 P2）——头区 danger chip 保留，壳底左槽
// thirdAction 撤除。两处同色同级 = 用户犹豫点哪个；点击链路 host.requestDelete 不变。
REGISTER_TEST(scheduleEditDeleteSingleEntry,
             "schedule 编辑弹窗：删除唯一入口=头部 chip，壳底无第三动作", {
    module::schedule::ui::EditDialogState st;
    st.open = true;
    st.ruleId = 42;
    st.form.kind = core::schedule::RuleKind::Once;
    st.form.onceAtLocal = "2026-12-01 09:00";
    int64_t deleted = 0;
    module::schedule::ui::EditDialogHost host;
    host.requestDelete = [&deleted](int64_t id) { deleted = id; };
    const eui::Screen screen{1280.0f, 800.0f};
    eui::Ui ui;
    ui.begin("schedule_delete_single");
    module::schedule::ui::drawEditDialog(ui, screen, core::theme::current(), st, host,
                                         makeCtx(localUnix(2026, 10, 27, 8, 0)));
    DOCTEST_REQUIRE_FIND(chip, ui.find("schedule.edit.delete"));
    DOCTEST_CHECK(chip->y < 52.0f);                 // 头区（非底区）
    DOCTEST_CHECK(ui.find("schedule.edit.dialog.third") == nullptr);
    DOCTEST_CHECK(ui.find("schedule.edit.dialog.third.bg") == nullptr);
    const auto* delBg = ui.find("schedule.edit.delete.bg");
    DOCTEST_REQUIRE(delBg != nullptr);
    DOCTEST_REQUIRE(delBg->onClick != nullptr);
    delBg->onClick();
    DOCTEST_CHECK_EQ(deleted, 42);
    ui.end();
    return true;
});

// 防：零渠道「通知渠道」块回退纯空白（bug621，走查 P2）——必须有提示句与
// 「去创建渠道」就近入口，且点击经 host.openChannels 接线。
REGISTER_TEST(scheduleEditEmptyChannelsGuide,
             "schedule 编辑弹窗：零渠道空态有提示句 + 「去创建渠道」入口", {
    module::schedule::ui::EditDialogState st;
    st.open = true;
    st.ruleId = 0;
    st.form.kind = core::schedule::RuleKind::Once;
    st.form.onceAtLocal = "2026-12-01 09:00";  // 默认动作 remind，零渠道
    bool opened = false;
    module::schedule::ui::EditDialogHost host;  // channels 为空
    host.openChannels = [&opened] { opened = true; };
    const eui::Screen screen{1280.0f, 800.0f};
    eui::Ui ui;
    ui.begin("schedule_channels_empty");
    module::schedule::ui::drawEditDialog(ui, screen, core::theme::current(), st, host,
                                         makeCtx(localUnix(2026, 10, 27, 8, 0)));
    DOCTEST_REQUIRE_FIND(emptyMsg, ui.find("schedule.edit.channels.empty"));
    DOCTEST_CHECK_FALSE(emptyMsg->text.empty());
    const auto* createBtn = ui.find("schedule.edit.channels.create.bg");
    DOCTEST_REQUIRE(createBtn != nullptr);
    DOCTEST_REQUIRE(createBtn->onClick != nullptr);
    createBtn->onClick();
    DOCTEST_CHECK(opened);
    // 既有渠道存在时不渲染空态（回退即本用例必红）
    host.channels.push_back({1, "os", "系统"});
    eui::Ui ui2;
    ui2.begin("schedule_channels_nonempty");
    module::schedule::ui::drawEditDialog(ui2, screen, core::theme::current(), st, host,
                                          makeCtx(localUnix(2026, 10, 27, 8, 0)));
    DOCTEST_CHECK(ui2.find("schedule.edit.channels.empty") == nullptr);
    DOCTEST_REQUIRE(ui2.find("schedule.edit.channel.0") != nullptr);
    ui2.end();
    ui.end();
    return true;
});

// 防：小窗（1000×640）编辑弹窗滚动区底缘硬切、label 半截无暗示（bug622②，
// 走查 P3）——底缘须有渐隐带（渐变 rect 贴滚动视口底、不占内容高）。
REGISTER_TEST(scheduleEditScrollBottomFade,
             "schedule 编辑弹窗：滚动区底缘渐隐带存在（小窗硬切暗示）", {
    module::schedule::ui::EditDialogState st;
    st.open = true;
    st.ruleId = 0;
    st.form.kind = core::schedule::RuleKind::Once;
    st.form.onceAtLocal = "2026-12-01 09:00";
    st.contentBottom = 676.0f;  // 复现档：内容 676 高 > 视口 359
    module::schedule::ui::EditDialogHost host;
    const eui::Screen screen{1000.0f, 640.0f};
    eui::Ui ui;
    ui.begin("schedule_edit_fade");
    module::schedule::ui::drawEditDialog(ui, screen, core::theme::current(), st, host,
                                         makeCtx(localUnix(2026, 10, 27, 8, 0)));
    // compose 只建树不排版；frame 断言前必须 layout，否则 frame 全 0。
    ui.layout(screen.width, screen.height);
    const auto* fade = ui.find("schedule.edit.scroll.fade");
    DOCTEST_REQUIRE(fade != nullptr);
    DOCTEST_CHECK(fade->gradient.enabled);
    // 渐隐带贴滚动视口底缘（底 = 视口底）、落在面板内，且不随内容滚动。
    const auto* scroll = ui.find("schedule.edit.scroll");
    DOCTEST_REQUIRE(scroll != nullptr);
    const float scrollBottom = scroll->frame.y + scroll->frame.height;
    DOCTEST_CHECK(fade->frame.y + fade->frame.height <= scrollBottom + 0.5f);
    DOCTEST_CHECK(fade->frame.y + 0.5f >= scroll->frame.y);
    const auto* panel = ui.find("schedule.edit.dialog.panel");
    DOCTEST_REQUIRE(panel != nullptr);
    DOCTEST_CHECK(fade->frame.y + fade->frame.height <=
                  panel->frame.y + panel->frame.height + 0.5f);
    ui.end();
    return true;
});

// 防：切换动作类型（闹钟 ↔ 仅提醒）表单高度跳变后滚动位置不复位（bug622⑤，
// 走查 P3）——切动作当帧置位、次帧内容消费 setScrollOffset 回顶。
REGISTER_TEST(scheduleEditActionSwitchScrollReset,
             "schedule 编辑弹窗：切换动作类型标记次帧滚动复位", {
    module::schedule::ui::EditDialogState st;
    st.open = true;
    st.ruleId = 0;
    st.form.kind = core::schedule::RuleKind::Once;
    st.form.onceAtLocal = "2026-12-01 09:00";
    module::schedule::ui::EditDialogHost host;
    const eui::Screen screen{1280.0f, 800.0f};
    const auto ctx = makeCtx(localUnix(2026, 10, 27, 8, 0));
    eui::Ui ui;
    ui.begin("schedule_edit_action_switch");
    module::schedule::ui::drawEditDialog(ui, screen, core::theme::current(), st, host, ctx);
    // 点「闹钟」页签（index 3）→ 标记置位
    const auto* tab = ui.find("schedule.edit.action.3.bg");
    DOCTEST_REQUIRE(tab != nullptr);
    DOCTEST_REQUIRE(tab->onClick != nullptr);
    tab->onClick();
    DOCTEST_CHECK(st.form.actionKind == "alarm");
    DOCTEST_CHECK(st.pendingActionScrollReset);
    // 次帧内容 lambda 消费标记（headless 帧末不真取件，断言标记已清即可）
    eui::Ui ui2;
    ui2.begin("schedule_edit_action_switch2");
    module::schedule::ui::drawEditDialog(ui2, screen, core::theme::current(), st, host, ctx);
    DOCTEST_CHECK_FALSE(st.pendingActionScrollReset);
    ui2.end();
    ui.end();
    return true;
});
