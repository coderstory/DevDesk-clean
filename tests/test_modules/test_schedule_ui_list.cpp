// 定时页 + 模块装配。每条用例对应一个业务场景并注明防的具体事故。
// 覆盖：列表装配排序 / 启停落库 / TAB 与瀑布列数断点（池140）/ 归档折叠区挂
// 用户 TAB / 卡片命中面接线 / 空注册表不出错 / 编辑弹窗「启用」往返 /
// 模块注册表项完整（含 onStart/onStop 幂等与无头 compose 不崩）。
#include "doctest.h"
#include "test_support.h"

#include "app_registry.h"
#include "core/database.h"
#include "core/module_interface.h"
#include "core/time.h"
#include "module_schedule/channel_registry.h"
#include "module_schedule/schedule_engine.h"
#include "module_schedule/schedule_module.h"
#include "module_schedule/schedule_provider.h"
#include "module_schedule/schedule_store.h"
#include "module_schedule/schedule_ui_history.h"
#include "ui_kit/jelly.h"
#include "module_schedule/schedule_ui_list.h"
#include <ui_kit/light_toast.h>
#include "settings_config.h"


#include <thread>

namespace {

using module::schedule::ListAssembly;
using module::schedule::RuleRecord;
using module::schedule::ScheduleItemView;
using module::schedule::ScheduleListUi;
using module::schedule::ScheduleProviderRegistry;
using module::schedule::ScheduleStore;

constexpr const char* kDbPrefix = "devdesk_test_schedlist_";

eui::Screen makeScreen() {
    eui::Screen s;
    s.width = 1200.0f;
    s.height = 800.0f;
    return s;
}

// 一帧 compose + layout（frame 断言必须真 layout）
void composeFrame(ScheduleListUi& ui, eui::Ui& euiUi, const eui::Screen& screen,
                  const char* frame) {
    euiUi.begin(frame);
    ui.compose(euiUi, screen);
    euiUi.end();
    euiUi.layout(screen.width, screen.height);
}

// 已 migrate 的临时库并注册为进程级 appDatabase（模块 onStart 依赖）
core::Result<core::Database> openMigrated(const std::string& tag) {
    auto path = test_support::tempDbPath(kDbPrefix, tag);
    std::error_code ec;
    std::filesystem::remove(path, ec);
    auto opened = core::Database::open(path);
    if (opened.isFail())
        return core::Result<core::Database>::fail(opened.errorCode(), opened.errorMessage());
    auto migrated = opened.value().migrate();
    if (migrated.isFail())
        return core::Result<core::Database>::fail(migrated.errorCode(), migrated.errorMessage());
    return opened;
}

RuleRecord makeRule(const std::string& name, int64_t id,
                    std::optional<int64_t> nextFireAt) {
    RuleRecord r;
    r.id = id;  // createRule 忽略入参 id；此 id 仅用于预期排序推导
    r.name = name;
    r.kind = "calendar";
    r.specJson = R"({"unit":"week","interval":2,"weekdays":[2],"time":"09:00","anchor_date":"2026-10-27"})";
    r.actionKind = "remind";
    r.channelIds = {1};  // remind 须有渠道（零渠道保存被拦）
    r.actionJson = R"({"title":"站立会"})";
    r.nextFireAt = nextFireAt;
    return r;
}

ScheduleItemView makeSystemItem(const std::string& key, int64_t nextFireAt) {
    ScheduleItemView item;
    item.source = "release";
    item.key = key;
    item.title = "上线提醒";
    item.summary = "每工作日 09:30";
    item.nextFireAt = nextFireAt;
    item.sourceRoute = "Release";
    return item;
}

} // namespace

// 防：next_fire_at 混排时列表顺序错乱——到期早的排前面、无下次时刻的排后面；
// 同时锁「归档进折叠组、系统项进系统组」的归属，归属错 = 开关/编辑入口出现在
// 只读行上（§4.2/§4.4）。
REGISTER_TEST(schedule_list_assemble_sort_and_group,
              "schedule 列表装配：各段按 next_fire_at 升序、无值排后，归档/系统项分组正确", {
    std::vector<RuleRecord> rules;
    rules.push_back(makeRule("晚到", 1, 1762000000));
    rules.push_back(makeRule("无下次", 2, std::nullopt));
    rules.push_back(makeRule("早到", 3, 1761000000));
    rules.push_back(makeRule("归档项", 4, 1761500000));
    rules.back().archivedAt = 1760000000;

    std::vector<ScheduleItemView> items;
    items.push_back(makeSystemItem("release:task:1:precheck", 1763000000));
    items.push_back(makeSystemItem("release:task:2:precheck", 1762500000));

    const ListAssembly asm_ = module::schedule::assembleList(rules, items);

    DOCTEST_REQUIRE_EQ(asm_.userRows.size(), static_cast<size_t>(3));
    DOCTEST_CHECK_EQ(asm_.userRows[0].name, std::string("早到"));
    DOCTEST_CHECK_EQ(asm_.userRows[1].name, std::string("晚到"));
    DOCTEST_CHECK_EQ(asm_.userRows[2].name, std::string("无下次"));  // 无值排后
    DOCTEST_REQUIRE_EQ(asm_.archivedRows.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(asm_.archivedRows[0].name, std::string("归档项"));
    DOCTEST_CHECK(asm_.archivedRows[0].archived);
    DOCTEST_REQUIRE_EQ(asm_.systemRows.size(), static_cast<size_t>(2));
    DOCTEST_CHECK(asm_.systemRows[0].isSystem);
    DOCTEST_CHECK_EQ(asm_.systemRows[0].key,
                     std::string("release:task:2:precheck"));  // 更早的在前
    DOCTEST_CHECK_EQ(asm_.systemRows[1].key,
                     std::string("release:task:1:precheck"));
    return true;
})

// 防：开关切换只改内存不改库——重启后规则回到旧状态（用户以为关了其实没关）；
// 同时锁不存在 id 的失败路径必须显式 fail，不得静默吞掉。
REGISTER_TEST(schedule_list_toggle_persists_to_db,
              "schedule 列表开关：setRuleEnabled 落库往返 / 不存在 id 显式失败", {
    auto opened = openMigrated("toggle");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    ScheduleListUi ui(store, providers);

    const auto created = store.createRule(makeRule("开关", 0, 1761000000));
    DOCTEST_REQUIRE(created.isOk());
    const int64_t id = created.value().id;

    // 关 → 落库 enabled=0
    DOCTEST_CHECK(ui.setRuleEnabled(id, false).isOk());
    const auto off = store.getRule(id);
    DOCTEST_REQUIRE(off.isOk());
    DOCTEST_CHECK_FALSE(off.value().enabled);

    // 开 → 落库 enabled=1（回切路径同样走 updateRule）
    DOCTEST_CHECK(ui.setRuleEnabled(id, true).isOk());
    const auto on = store.getRule(id);
    DOCTEST_REQUIRE(on.isOk());
    DOCTEST_CHECK(on.value().enabled);

    // 不存在的 id → fail，不崩不吞
    DOCTEST_CHECK(ui.setRuleEnabled(999999, false).isFail());
    return true;
})

// 防：一次性规则执行后仍混在「用户定时」主列表——归档折叠段只挂用户 TAB
// 滚动区尾部（池140 §1.1）且默认折叠不渲染（§4.4）；展开后归档卡渲染且
// 整卡可点（命中面，卡面零操作钮）。
REGISTER_TEST(schedule_list_archive_collapsed_by_default,
              "schedule 归档折叠段：仅用户 TAB、默认不渲染，展开后整卡可点", {
    auto opened = openMigrated("archive");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    ScheduleListUi listUi(store, providers);

    RuleRecord once = makeRule("一次性", 0, 1761000000);
    once.kind = "once";
    once.specJson = R"({"at":1761000000})";
    once.archivedAt = 1761000060;
    DOCTEST_CHECK(store.createRule(once).isOk());

    listUi.reload(1760000000);
    DOCTEST_REQUIRE(listUi.assembly().userRows.empty());
    DOCTEST_REQUIRE_EQ(listUi.assembly().archivedRows.size(), static_cast<size_t>(1));

    // 系统 TAB 不渲染归档折叠段
    const eui::Screen screen = makeScreen();
    eui::Ui frame;
    listUi.setTab(0);
    composeFrame(listUi, frame, screen, "archive_sys_tab");
    DOCTEST_CHECK(frame.find("schedule.list.archive.header") == nullptr);

    // 用户 TAB 默认折叠：compose 后归档卡不渲染，折叠头渲染
    listUi.setTab(1);
    DOCTEST_CHECK_FALSE(listUi.archiveExpanded());
    composeFrame(listUi, frame, screen, "archive_collapsed");
    DOCTEST_CHECK(frame.find("schedule.list.archive.0") == nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.archive.header") != nullptr);

    // 展开：归档卡渲染且整卡可点（命中面；卡面零操作钮）
    listUi.setArchiveExpanded(true);
    composeFrame(listUi, frame, screen, "archive_expanded");
    DOCTEST_CHECK(frame.find("schedule.list.archive.0") != nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.archive.0.hit") != nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.archive.0.switch") == nullptr);
    return true;
})

// 防：卡片命中面接线回归（池140/bug 150）——卡面零控件后，命中面 = 整卡
// 唯一 hover 与点击源：.hit 必须带 onHover/onClick、几何覆盖整卡、且建在
// 卡 stack 兄弟**最后**（EUI 兄弟命中逆序遍历，后建者先命中；命中面被静态
// 内容截走 = 果冻与点卡全实机失效）。
REGISTER_TEST(schedule_list_card_hit_hover_wired,
              "schedule 卡片命中面：整卡 .hit 带 onHover/onClick、覆盖整卡、z 序最后", {
    auto opened = openMigrated("cardhit");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    ScheduleListUi listUi(store, providers);

    DOCTEST_CHECK(store.createRule(makeRule("命中面", 0, 1761000000)).isOk());
    listUi.reload(1760000000);
    DOCTEST_REQUIRE_EQ(listUi.assembly().userRows.size(), static_cast<size_t>(1));

    const eui::Screen screen = makeScreen();
    eui::Ui frame;
    listUi.setTab(1);
    composeFrame(listUi, frame, screen, "card_hit");
    DOCTEST_REQUIRE_FIND_MUT(card, frame.find("schedule.list.user.0"));
    DOCTEST_REQUIRE_FIND_MUT(hit, frame.find("schedule.list.user.0.hit"));
    DOCTEST_CHECK(hit->onHoverChanged != nullptr);
    DOCTEST_CHECK(hit->onClick != nullptr);
    // 命中面几何 = 整卡（卡面零控件 → 命中面即整卡）
    DOCTEST_CHECK(std::fabs(hit->frame.x - card->frame.x) < 0.01f);
    DOCTEST_CHECK(std::fabs(hit->frame.y - card->frame.y) < 0.01f);
    DOCTEST_CHECK(std::fabs(hit->frame.width - card->frame.width) < 0.01f);
    DOCTEST_CHECK(std::fabs(hit->frame.height - card->frame.height) < 0.01f);
    // z 序：静态内容在前，命中面其后；need552 起用户卡头启停开关又排在命中面
    // 之后（EUI 兄弟命中逆序，后建者先命中——开关在命中面前面会被整卡点击吞掉）。
    // children 持全路径 id（frame scope 前缀），比对尾段。
    DOCTEST_REQUIRE(card->children.size() >= 2);
    auto endsWith = [](const std::string& id, const std::string& suffix) {
        return id.size() >= suffix.size() &&
               id.compare(id.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    const std::string wantHit = "schedule.list.user.0.hit";
    const std::string wantSwitch = "schedule.list.user.0.enabled";
    const std::string& lastId = card->children.back()->id;
    DOCTEST_CHECK(endsWith(lastId, wantSwitch));
    const std::string& secondLastId = card->children[card->children.size() - 2]->id;
    DOCTEST_CHECK(endsWith(secondLastId, wantHit));
    // 进/出 hover 双向触发不崩（卡 hover 集合维护路径贯通）
    hit->onHoverChanged(true);
    hit->onHoverChanged(false);
    return true;
})

// 防：ScheduleProviderRegistry 空注册表（本波 S8 未接任何来源）时页面崩溃
// 或渲染异常——空段必须渲染「暂无系统定时/暂无用户定时」纯文字空态
//（池137：无卡无任何按钮，唯一新建入口在页头）。
REGISTER_TEST(schedule_list_empty_provider_registry_ok,
              "schedule 空注册表：不出错，空段渲染纯文字提示（无卡无按钮）", {
    auto opened = openMigrated("emptyprov");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;  // 本波空注册表（release 来源 S8 接）
    ScheduleListUi listUi(store, providers);

    DOCTEST_CHECK(providers.allItems().empty());
    listUi.reload(1760000000);
    DOCTEST_CHECK(listUi.assembly().systemRows.empty());
    DOCTEST_CHECK(listUi.assembly().userRows.empty());
    DOCTEST_CHECK(listUi.errorText().empty());

    const eui::Screen screen = makeScreen();
    eui::Ui frame;
    composeFrame(listUi, frame, screen, "empty_sys");
    DOCTEST_CHECK(frame.find("schedule.list.sys.empty.message") != nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.sys.empty.action") == nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.sys.0") == nullptr);
    // 用户 TAB：kit 标准档 + 「新建规则」就近行动钮（need297 E2-b）
    listUi.setTab(1);
    composeFrame(listUi, frame, screen, "empty_user");
    DOCTEST_CHECK(frame.find("schedule.list.user.empty.message") != nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.user.empty.action") != nullptr);
    return true;
})

// 防：TAB/瀑布重设计后结构回归（池140）——默认「系统定时」TAB、切换渲染
// 用户卡、列数随内容宽断点（520/1080/1660 → 1/2/3/4 列）、编辑/删除钮仍收进
// 弹窗（need552 卡头启停开关除外）、
// 列宽 = (内容宽 − 列距×(列数−1))/列数。
REGISTER_TEST(schedule_list_tabs_and_masonry_columns,
              "schedule TAB 与瀑布列数：默认系统 TAB、切换渲染、断点与列宽公式", {
    auto opened = openMigrated("tabscols");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    ScheduleListUi listUi(store, providers);

    DOCTEST_CHECK(store.createRule(makeRule("规则一", 0, 1761000000)).isOk());
    DOCTEST_CHECK(store.createRule(makeRule("规则二", 0, 1762000000)).isOk());
    listUi.reload(1760000000);

    // 列数断点（池140 §3.1，按内容列宽）
    DOCTEST_CHECK_EQ(module::schedule::columnCountForWidth(0.0f), 1);
    DOCTEST_CHECK_EQ(module::schedule::columnCountForWidth(519.0f), 1);
    DOCTEST_CHECK_EQ(module::schedule::columnCountForWidth(520.0f), 2);
    DOCTEST_CHECK_EQ(module::schedule::columnCountForWidth(1079.0f), 2);
    DOCTEST_CHECK_EQ(module::schedule::columnCountForWidth(1080.0f), 3);
    DOCTEST_CHECK_EQ(module::schedule::columnCountForWidth(1659.0f), 3);
    DOCTEST_CHECK_EQ(module::schedule::columnCountForWidth(1660.0f), 4);
    DOCTEST_CHECK_EQ(module::schedule::columnCountForWidth(2400.0f), 4);

    const eui::Screen screen = makeScreen();  // 1200×800：内容宽 1160 → 3 列
    eui::Ui frame;

    // 默认 TAB 0 = 系统定时：用户卡不渲染。need501 B 契约：bg 常驻透明
    // （hover 载体，未选 tab 也有 bg——旧"未选中无底"已随统一样式废除），
    // 指示条只在激活 tab。
    DOCTEST_CHECK_EQ(listUi.activeTab(), 0);
    composeFrame(listUi, frame, screen, "tabs_default");
    DOCTEST_CHECK(frame.find("schedule.list.user.0") == nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.tab.0.bg") != nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.tab.0.ind") != nullptr);
    DOCTEST_REQUIRE_FIND(scheduleInactiveBg, frame.find("schedule.list.tab.1.bg"));
    DOCTEST_CHECK(scheduleInactiveBg->color.a == 0.0f);  // 常驻透明，非块面
    DOCTEST_CHECK(frame.find("schedule.list.tab.1.ind") == nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.tab.1.text") != nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.tabcount") != nullptr);

    // 卡面：编辑/删除钮仍收进弹窗；need552 起卡头有启停开关（.enabled）
    listUi.setTab(1);
    composeFrame(listUi, frame, screen, "tabs_user");
    DOCTEST_REQUIRE_FIND_MUT(card, frame.find("schedule.list.user.0"));
    DOCTEST_CHECK(frame.find("schedule.list.user.0.bg") != nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.user.0.edit") == nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.user.0.delete") == nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.user.0.switch") == nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.user.0.enabled.track") != nullptr);
    // 列几何：内容宽 1160 → 3 列，列宽 = (1160 − 2×8)/3（卡距 8，need219 §4.3）
    const float expectColW = (1160.0f - 16.0f) / 3.0f;
    DOCTEST_CHECK(std::fabs(card->frame.width - expectColW) < 0.01f);
    DOCTEST_REQUIRE_FIND_MUT(card1, frame.find("schedule.list.user.1"));
    // 两卡等高 → 分列 0/1：x 不同、y 相同（最短列入列）
    DOCTEST_CHECK(std::fabs(card->frame.x - card1->frame.x) > 1.0f);
    DOCTEST_CHECK(std::fabs(card->frame.y - card1->frame.y) < 0.01f);

    // 切回系统 TAB：用户卡消失
    listUi.setTab(0);
    composeFrame(listUi, frame, screen, "tabs_back");
    DOCTEST_CHECK(frame.find("schedule.list.user.0") == nullptr);
    return true;
})

// 防：启停开关收进编辑弹窗（池140）后「启用」链路断——formFromRecord 必须
// 回填 enabled、buildRuleRecord 必须把 enabled 写进保存载荷（否则保存恒把
// 规则重置为启用）。
REGISTER_TEST(schedule_edit_enabled_roundtrip,
              "schedule 编辑弹窗「启用」：formFromRecord 回填 / buildRuleRecord 落载荷", {
    module::schedule::RuleRecord on;
    on.kind = "once";
    on.enabled = true;
    on.name = "启用往返";
    on.actionKind = "remind";   // RuleRecord 默认空串会被 validateAndParse 拒
    on.channelIds = {1};       // remind 须有渠道（零渠道保存被拦）
    on.missedPolicy = "once";
    on.specJson = R"({"at":1761000000})";
    const auto f1 = module::schedule::ui::formFromRecord(on);
    DOCTEST_REQUIRE(f1.isOk());
    DOCTEST_CHECK(f1.value().enabled);

    module::schedule::RuleRecord off = on;
    off.enabled = false;
    const auto f2 = module::schedule::ui::formFromRecord(off);
    DOCTEST_REQUIRE(f2.isOk());
    DOCTEST_CHECK_FALSE(f2.value().enabled);

    core::schedule::FireContext ctx;
    ctx.nowUnix = 1760000000;
    core::time::localTime(static_cast<std::time_t>(ctx.nowUnix), &ctx.localNow);
    const auto rec = module::schedule::ui::buildRuleRecord(f2.value(), ctx);
    DOCTEST_REQUIRE(rec.isOk());
    DOCTEST_CHECK_FALSE(rec.value().enabled);
    return true;
})

// 防：注册表加行漏改某处——PageId 枚举、kModuleRegistry 行、工厂、模块
// getter 四者漂移（侧边栏入口不出现 / 托盘短名与页面名不一致）。同时锁
// Schedule 位于 Todo 之后 = 侧边栏 work 组内的位置契约。
REGISTER_TEST(schedule_module_registry_entry_complete,
              "schedule 模块注册表项：PageId/kModuleRegistry/工厂/getter 四者一致且位置在 Todo 之后", {
    // PageId 序：Schedule 在 Todo 之后、ClaudeProxy 之前（侧边栏顺序契约）
    DOCTEST_CHECK(static_cast<int>(::core::PageId::Schedule) >
                  static_cast<int>(::core::PageId::Todo));
    DOCTEST_CHECK(static_cast<int>(::core::PageId::Schedule) <
                  static_cast<int>(::core::PageId::ClaudeProxy));

    // 真实注册表里恰有一行 Schedule 且元数据完整
    const ::app::registry::ModuleEntry* entry = nullptr;
    for (const auto& e : ::app::registry::kModuleRegistry) {
        if (e.page == ::core::PageId::Schedule) {
            entry = &e;
            break;
        }
    }
    DOCTEST_REQUIRE(entry != nullptr);
    // 开关卡已补齐：门控键 = kModuleIdSchedule（默认启用，走通用模块门控）
    DOCTEST_CHECK_EQ(std::string(entry->gatingKey),
                     std::string(module::settings::kModuleIdSchedule));
    DOCTEST_CHECK_EQ(std::string(entry->shortName), std::string("定时"));
    DOCTEST_CHECK_EQ(std::string(entry->iconGlyph), eui::utf8(0xF017));  // fa-clock

    // 工厂非空且 getter 与表双副本一致
    std::unique_ptr<::core::Module> mod(entry->factory());
    DOCTEST_REQUIRE(mod != nullptr);
    DOCTEST_CHECK(mod->pageId() == ::core::PageId::Schedule);
    DOCTEST_CHECK_EQ(mod->shortName(), std::string(entry->shortName));
    DOCTEST_CHECK_EQ(mod->iconGlyph(), std::string(entry->iconGlyph));
    return true;
})

// 防：模块 onStart/onStop 生命周期缺陷——双 onStart 重复装配（重复注册渠道/
// 重建 store）、onStop 后残留装配、未启动时 compose 崩溃。
// TestEnv RAII 注册/注销 appDatabase：用例中途 fail-fast 也不会把注册泄漏给
// 同进程后续用例。
REGISTER_TEST(schedule_module_start_stop_idempotent,
              "schedule 模块生命周期：onStart 幂等 / onStop 幂等 / 启停后无头 compose 不崩", {
    test_support::TestEnv env(kDbPrefix, "lifecycle", /*registerAppDb=*/true);
    (void)env;
    module::schedule::ScheduleModule mod;
    mod.onStart();
    mod.onStart();  // 双 onStart = no-op（不重复装配）
    mod.onStop();
    mod.onStop();   // 双 onStop = no-op

    const eui::Screen screen = makeScreen();
    eui::Ui frame;
    frame.begin("lifecycle");
    mod.compose(frame, screen);  // 停止后 compose 走兜底分支，不崩
    frame.end();
    frame.layout(screen.width, screen.height);
    return true;
})

// 防：规则摘要解析失败把整页带崩——spec_json 非法/未知 kind 必须回退
// kind 名展示（列表可用性优先于摘要精确性）。
REGISTER_TEST(schedule_list_summary_fallback_no_crash,
              "schedule 规则摘要：非法 spec_json / 未知 kind 回退 kind 名不崩", {
    RuleRecord broken;
    broken.kind = "calendar";
    broken.specJson = "{not-json";
    DOCTEST_CHECK_EQ(module::schedule::ruleSummary(broken),
                     std::string("calendar"));

    RuleRecord unknown;
    unknown.kind = "mystery";
    unknown.specJson = "{}";
    DOCTEST_CHECK_EQ(module::schedule::ruleSummary(unknown),
                     std::string("mystery"));

    RuleRecord week;
    week.kind = "calendar";
    week.specJson =
        R"({"unit":"week","interval":2,"weekdays":[2],"time":"09:00"})";
    DOCTEST_CHECK_EQ(module::schedule::ruleSummary(week),
                     std::string("每 2 周 周二 09:00"));
    return true;
})

// 防：入口按钮退化回 LOG 占位不接抽屉——点击「运行历史」必须打开抽屉并装载
// runs+投递数据，关闭钮必须收起。删掉 openHistory 接线（onClick 不再置 open/
// 不再装数据）后：抽屉 opacity 恒 0、historyItems 恒空、row.* 不出现，本用例必红。
REGISTER_TEST(schedule_list_history_drawer_open_close_wiring,
              "schedule 历史抽屉接线：点入口开抽屉装载两表数据，点关闭收起", {
    auto opened = openMigrated("histwiring");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    ScheduleListUi listUi(store, providers);

    const auto created = store.createRule(makeRule("历史规则", 0, 1761000000));
    DOCTEST_REQUIRE(created.isOk());
    const int64_t ruleId = created.value().id;
    auto makeRunRow = [&](int64_t plannedAt, const std::string& status) {
        module::schedule::RunRecord run;
        run.origin = "user";
        run.originKey = "rule:" + std::to_string(ruleId);
        run.ruleId = ruleId;
        run.plannedAt = plannedAt;
        run.startedAt = plannedAt;
        run.status = status;
        return run;
    };
    DOCTEST_REQUIRE(store.insertRun(makeRunRow(1760001000, "success")).isOk());
    const auto failedRun = store.insertRun(makeRunRow(1760002000, "failed"));
    DOCTEST_REQUIRE(failedRun.isOk());
    module::schedule::DeliveryRecord d;
    d.runId = failedRun.value().id;
    d.channelId = 1;
    d.attempt = 0;
    d.status = "failed";
    DOCTEST_REQUIRE(store.insertDelivery(d).isOk());

    listUi.reload(1760010000);
    const eui::Screen screen = makeScreen();
    eui::Ui frame;

    // 初始：抽屉关闭态也常驻构建（panel 节点在、opacity=0）
    composeFrame(listUi, frame, screen, "hist_wiring_closed");
    DOCTEST_REQUIRE_FIND(panel, frame.find("schedule.history.drawer.panel"));
    DOCTEST_CHECK_EQ(panel->opacity, 0.0f);

    // 点页头入口 → 置 open + 装载（planned_at 倒序：failed 在前且带渠道汇总）；
    // need294 页头入口升 ui_kit 按钮，onClick 挂在 .bg 节点
    DOCTEST_REQUIRE_FIND(entry, frame.find("schedule.list.history"));
    DOCTEST_REQUIRE_FIND(entryBg, frame.find("schedule.list.history.bg"));
    DOCTEST_REQUIRE(entryBg->onClick != nullptr);
    entryBg->onClick();
    DOCTEST_CHECK(listUi.historyOpen());
    DOCTEST_REQUIRE_EQ(listUi.historyItems().size(), static_cast<size_t>(2));
    DOCTEST_CHECK_EQ(listUi.historyItems()[0].run.plannedAt, 1760002000);
    DOCTEST_CHECK_EQ(listUi.historyItems()[0].run.status, std::string("failed"));
    DOCTEST_REQUIRE_EQ(listUi.historyItems()[0].channelSummaries.size(),
                       static_cast<size_t>(1));

    composeFrame(listUi, frame, screen, "hist_wiring_open");
    DOCTEST_CHECK_EQ(frame.find("schedule.history.drawer.panel")->opacity, 1.0f);
    DOCTEST_CHECK(frame.find("schedule.history.row.0") != nullptr);
    DOCTEST_CHECK(frame.find("schedule.history.row.1") != nullptr);

    // 点抽屉内关闭钮 → 收起（下一帧 opacity 回 0；need294 迁壳后关闭钮 =
    // 壳底区副钮 .cancel，onClick 挂在 .bg 节点）
    DOCTEST_REQUIRE_FIND(closeBtn, frame.find("schedule.history.drawer.cancel.bg"));
    DOCTEST_REQUIRE(closeBtn->onClick != nullptr);
    closeBtn->onClick();
    DOCTEST_CHECK_FALSE(listUi.historyOpen());
    composeFrame(listUi, frame, screen, "hist_wiring_closed_again");
    DOCTEST_CHECK_EQ(frame.find("schedule.history.drawer.panel")->opacity, 0.0f);
    return true;
})

// 防：运行历史抽屉的「重试」按钮链路断在 UI↔引擎之间——宿主没接 retryRun
// 回调时按钮永远不出现（上一版真实状态）；接了但不重跑 / 不把新记录装回抽屉，
// 用户点了没反应、历史里也看不到补跑结果。
REGISTER_TEST(schedule_list_history_retry_runs_again,
              "schedule 历史抽屉：重试即按该规则重跑一次，新记录回到抽屉", {
    auto opened = openMigrated("histretry");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    module::schedule::ChannelRegistry channels;
    module::schedule::ScheduleEngine engine(db, channels);
    ScheduleListUi listUi(store, providers, nullptr, &engine);

    const auto created = store.createRule(makeRule("重试规则", 0, 1761000000));
    DOCTEST_REQUIRE(created.isOk());
    const int64_t ruleId = created.value().id;

    module::schedule::RunRecord run;
    run.origin = "user";
    run.originKey = "rule:" + std::to_string(ruleId);
    run.ruleId = ruleId;
    run.plannedAt = 1760001000;
    run.status = "failed";
    run.error = "接口超时";
    DOCTEST_REQUIRE(store.insertRun(run).isOk());

    listUi.reload(1760010000);
    listUi.openHistory();
    DOCTEST_REQUIRE_EQ(listUi.historyItems().size(), static_cast<size_t>(1));
    const int64_t runId = listUi.historyItems()[0].run.id;

    listUi.retryHistoryRun(runId);
    DOCTEST_CHECK(listUi.errorText().empty());
    // 重跑落一条新 run 行，并被重新装回抽屉
    const auto runs = store.listRunsByRule(ruleId, 50);
    DOCTEST_REQUIRE(runs.isOk());
    DOCTEST_CHECK_EQ(runs.value().size(), static_cast<size_t>(2));
    DOCTEST_CHECK(listUi.historyItems().size() >= 2);
    return true;
})

// 防：零历史（新库/空 run 表）点入口崩溃或渲染残行——空态抽屉只出面板与关闭钮。
REGISTER_TEST(schedule_list_history_drawer_empty_ok,
              "schedule 历史抽屉接线：无运行记录时打开为空态不崩", {
    auto opened = openMigrated("histempty");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    ScheduleListUi listUi(store, providers);

    DOCTEST_CHECK(store.createRule(makeRule("空历史规则", 0, 1761000000)).isOk());
    listUi.reload(1760010000);

    const eui::Screen screen = makeScreen();
    eui::Ui frame;
    composeFrame(listUi, frame, screen, "hist_empty_closed");
    DOCTEST_REQUIRE_FIND(entry, frame.find("schedule.list.history"));
    // need294：页头入口升 ui_kit 按钮，onClick 挂在 .bg 节点
    DOCTEST_REQUIRE_FIND(entryBg, frame.find("schedule.list.history.bg"));
    DOCTEST_REQUIRE(entryBg->onClick != nullptr);
    entryBg->onClick();
    DOCTEST_CHECK(listUi.historyOpen());
    DOCTEST_CHECK(listUi.historyItems().empty());

    composeFrame(listUi, frame, screen, "hist_empty_open");
    DOCTEST_CHECK_EQ(frame.find("schedule.history.drawer.panel")->opacity, 1.0f);
    DOCTEST_CHECK(frame.find("schedule.history.row.0") == nullptr);
    return true;
})

// 防：摘要键名与 buildCalendarJson 落库键脱节（P2-6）——month 的「第 n 个周 x」
// 实际存对象 nth_weekday{n,weekday}、year 只有 month_day，读错键 = 摘要退化成
// 「每月」「每年」；last_workday 形态此前无文案。
REGISTER_TEST(schedule_list_summary_month_year_keys, "schedule 列表：month/year 摘要读 buildCalendarJson 实际落库键", {
    module::schedule::RuleRecord r;
    r.kind = "calendar";
    r.name = "月度";
    r.actionKind = "remind";
    r.specJson = R"({"unit":"month","interval":1,"nth_weekday":{"n":2,"weekday":2},"time":"09:00"})";
    const auto monthNth = module::schedule::ruleSummary(r);
    DOCTEST_CHECK(monthNth.find("第 2 个") != std::string::npos);
    DOCTEST_CHECK(monthNth.find("周二") != std::string::npos);

    r.specJson = R"({"unit":"month","interval":1,"last_workday":true,"time":"09:00"})";
    const auto monthLast = module::schedule::ruleSummary(r);
    DOCTEST_CHECK(monthLast.find("最后一个工作日") != std::string::npos);

    r.name = "年度";
    r.specJson = R"({"unit":"year","interval":1,"month_day":15,"time":"09:00"})";
    const auto yearDay = module::schedule::ruleSummary(r);
    DOCTEST_CHECK(yearDay.find("15 日") != std::string::npos);
    return true;
});

// 防：编辑/删除入口接错 store 调用（软删默认、勾选彻底删才物理删；失败不静默关弹窗）。
REGISTER_TEST(schedule_list_edit_delete_wiring, "schedule 列表：编辑回填 + 删除软删/物理删接线", {
    auto opened = openMigrated("edit_delete_wiring");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);

    module::schedule::RuleRecord r = makeRule("待编辑", 0, std::nullopt);
    const auto created = store.createRule(r);
    DOCTEST_REQUIRE(created.isOk());
    const int64_t id = created.value().id;

    ScheduleProviderRegistry providers;
    ScheduleListUi ui(store, providers, nullptr);
    ui.reload(1760000000);

    // 编辑入口：回填开弹窗；成功保存（updateRule 路径）改名后落库生效
    ui.openEditRule(id);
    DOCTEST_CHECK(ui.editOpen());
    DOCTEST_CHECK(ui.errorText().empty());
    module::schedule::RuleRecord edited;
    edited.id = id;
    edited.name = "改名后";
    edited.kind = created.value().kind;
    edited.specJson = created.value().specJson;
    edited.actionKind = created.value().actionKind;
    edited.actionJson = created.value().actionJson;
    edited.channelIds = created.value().channelIds;
    edited.missedPolicy = created.value().missedPolicy;
    edited.nextFireAt = created.value().nextFireAt;
    DOCTEST_CHECK(ui.saveRuleForTest(edited).empty());
    const auto renamed = store.getRule(id);
    DOCTEST_REQUIRE(renamed.isOk());
    DOCTEST_CHECK(renamed.value().name == "改名后");
    DOCTEST_CHECK_FALSE(ui.editOpen());

    // 删除入口：默认软删（getRule NotFound = 对外不可见），确认后弹窗收起
    ui.requestDeleteRule(id);
    DOCTEST_CHECK(ui.deleteConfirmOpen());
    ui.confirmPendingDelete();
    DOCTEST_CHECK_FALSE(ui.deleteConfirmOpen());
    DOCTEST_CHECK(ui.errorText().empty());
    DOCTEST_CHECK(store.getRule(id).isFail());  // 软删后 getRule=NotFound

    // 彻底删除路径：purge 后行消失（软删行还在库，仅过滤）
    const auto again = store.createRule(makeRule("待物理删", 0, std::nullopt));
    DOCTEST_REQUIRE(again.isOk());
    ui.requestDeleteRule(again.value().id);
    ui.setPendingDeletePurgeForTest(true);
    ui.confirmPendingDelete();
    DOCTEST_CHECK(ui.errorText().empty());
    DOCTEST_CHECK(store.getRule(again.value().id).isFail());

    return true;
});

REGISTER_TEST(schedule_module_provider_seam_pre_start,
              "schedule 模块：装配段注册缝（onStart 前可注册、onStop 不清空注册表）", {
    module::schedule::ScheduleModule mod;
    struct StaticSource : module::schedule::ScheduleProvider {
        std::vector<module::schedule::ScheduleItemView> items() const override {
            module::schedule::ScheduleItemView v;
            v.source = "release";
            v.key = "release:task:1:precheck";
            return {v};
        }
    };
    const auto reg = mod.providerRegistry().registerProvider(
        std::make_unique<StaticSource>());
    DOCTEST_CHECK(reg.isOk());
    // 重复注册同 source 判重拒绝
    const auto dup = mod.providerRegistry().registerProvider(
        std::make_unique<StaticSource>());
    DOCTEST_CHECK(dup.isFail());
    DOCTEST_CHECK(mod.providerRegistry().allItems().size() == 1);
    // 未启动时 onStop = no-op，注册表保留（装配期注册不因启停循环丢失）
    mod.onStop();
    DOCTEST_CHECK(mod.providerRegistry().allItems().size() == 1);
    return true;
})

// 防（need334 老板实测两错乱）：①hover 白罩——果冻 zIndex(20) 曾挂 .bg，dsl.h
// 兄弟排序按 subtreeMaxZIndex 把 0.94 白玻璃面排到内容之上（560ms 时间线内整卡
// 蒙白）；②缩放露灰底——transform/按下缩放曾只挂 .bg，卡内内容/tint/hit 固定
// 尺寸错位露出页面灰底。修复后 transform+zIndex 施加在整卡 stack、bg 只管 radius
// 与玻璃面；hover 染色 = 0.05 黑轻染（非白罩）。
REGISTER_TEST(schedule_list_card_jelly_layer_and_tint,
              "schedule 卡果冻：transform/zIndex 在整卡 stack、bg 只管 radius，hover=0.05 黑轻染", {
    auto opened = openMigrated("jellylayer");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    ScheduleListUi listUi(store, providers);

    DOCTEST_CHECK(store.createRule(makeRule("果冻层", 0, 1761000000)).isOk());
    listUi.reload(1760000000);
    DOCTEST_REQUIRE_EQ(listUi.assembly().userRows.size(), static_cast<size_t>(1));

    const eui::Screen screen = makeScreen();
    listUi.setTab(1);

    // 静息帧：z=0、bg 无缩放、tint=0.05 黑轻染且不可见
    {
        eui::Ui frame;
        composeFrame(listUi, frame, screen, "jelly_rest");
        auto* card = frame.find("schedule.list.user.0");
        auto* bg = frame.find("schedule.list.user.0.bg");
        auto* tint = frame.find("schedule.list.user.0.tint");
        DOCTEST_REQUIRE(card != nullptr);
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_REQUIRE(tint != nullptr);
        DOCTEST_CHECK(card->zIndex == 0);
        DOCTEST_CHECK(bg->zIndex == 0);
        DOCTEST_CHECK(std::fabs(bg->transform.scale.x - 1.0f) < 1e-5f);
        // 染色层=黑 0.05（白罩会是 r=g=b≈1）
        DOCTEST_CHECK(tint->color.r < 0.01f);
        DOCTEST_CHECK(tint->color.g < 0.01f);
        DOCTEST_CHECK(tint->color.b < 0.01f);
        DOCTEST_CHECK(std::fabs(tint->color.a - 0.05f) < 0.001f);
        // 玻璃卡面半透（alpha<1），非实心白
        DOCTEST_CHECK(bg->color.a < 0.999f);
    }

    // hover 进入帧：时间线 active → z 抬整卡（bg 不抬）；scale 施加在 stack 不在 bg
    {
        eui::Ui frame;
        composeFrame(listUi, frame, screen, "jelly_enter");
        DOCTEST_REQUIRE_FIND_MUT(hit, frame.find("schedule.list.user.0.hit"));
        DOCTEST_REQUIRE(hit->onHoverChanged != nullptr);
        hit->onHoverChanged(true);
    }
    // need348：时间线相位点走虚拟时钟（jelly.h 测试缝）确定性给定——真墙钟下
    // 慢机/CI 的 compose 开销曾把 elapsed 漂进 jellyPose 形变过零窗（base scale
    // 穿越 1.0、wobble 衰减后落回 ±0.005 内），本机绿 CI 红（CI#44411345024）。
    ui_kit::jellyVirtualNowMsForTests = 0;  // 进入沿：active 帧起表 t0=0
    {
        eui::Ui frame;
        composeFrame(listUi, frame, screen, "jelly_active");
        auto* card = frame.find("schedule.list.user.0");
        auto* bg = frame.find("schedule.list.user.0.bg");
        DOCTEST_REQUIRE(card != nullptr);
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_CHECK(card->zIndex == 20);  // 动画期整卡盖邻卡
        DOCTEST_CHECK(bg->zIndex == 0);     // 白玻璃面不再压内容
    }
    // 时间线行进中：stack 带形变、bg 恒不缩（卡内无固定尺寸错位层 → 无灰底；
    // 虚拟 elapsed=150 → P2 中段，真形变）
    ui_kit::jellyVirtualNowMsForTests = 150;
    {
        eui::Ui frame;
        composeFrame(listUi, frame, screen, "jelly_mid");
        auto* card = frame.find("schedule.list.user.0");
        auto* bg = frame.find("schedule.list.user.0.bg");
        DOCTEST_REQUIRE(card != nullptr);
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_CHECK(std::fabs(card->transform.scale.x - 1.0f) > 0.005f);
        DOCTEST_CHECK(std::fabs(bg->transform.scale.x - 1.0f) < 1e-5f);
        DOCTEST_CHECK(std::fabs(bg->transform.scale.y - 1.0f) < 1e-5f);
    }
    ui_kit::jellyVirtualNowMsForTests = -1;  // 退出相位窗外（hovered=false 本就回常态），还原真实时钟
    // hover 退出：目标回正常态，z 回落
    {
        eui::Ui frame;
        composeFrame(listUi, frame, screen, "jelly_exit_src");
        DOCTEST_REQUIRE_FIND_MUT(hit, frame.find("schedule.list.user.0.hit"));
        hit->onHoverChanged(false);
    }
    {
        eui::Ui frame;
        composeFrame(listUi, frame, screen, "jelly_exit");
        auto* card = frame.find("schedule.list.user.0");
        auto* bg = frame.find("schedule.list.user.0.bg");
        DOCTEST_REQUIRE(card != nullptr);
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_CHECK(card->zIndex == 0);
        DOCTEST_CHECK(std::fabs(card->transform.scale.x - 1.0f) < 1e-5f);
        DOCTEST_CHECK(std::fabs(bg->transform.scale.x - 1.0f) < 1e-5f);
        // radius 仍在 bg（卡面属性）且随 radiusLarge 平移（静息=12+(14−12)=14，
        // 不跳回时间线基线 12）
        DOCTEST_CHECK(bg->radius >= 13.5f);
    }
    return true;
})

// need552：用户规则卡头启停开关。删除 showEnableSwitch 分支或接线后本用例必红。
//   ① 用户卡有 .enabled 开关，归档卡与系统项没有；
//   ② 拨关 → 落库 enabled=0 + 卡面出现「已停用」tag；
//   ③ 拨开 → 落库 enabled=1 + tag 消失。
REGISTER_TEST(schedule_list_header_enable_switch,
              "schedule 卡头启停开关：用户卡有/归档与系统无、关启落库并翻卡面 tag", {
    auto opened = openMigrated("hdrenable");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    ScheduleListUi listUi(store, providers);

    // 用户规则（启用态默认开）
    const auto userRule = store.createRule(makeRule("可停用", 0, 1761000000));
    DOCTEST_REQUIRE(userRule.isOk());
    const int64_t userRuleId = userRule.value().id;
    // 归档规则：一次性已执行归档（enabled=0）
    RuleRecord once = makeRule("已归档", 0, 1761500000);
    once.kind = "once";
    once.specJson = R"({"at":1761500000})";
    once.archivedAt = 1761000060;
    DOCTEST_REQUIRE(store.createRule(once).isOk());

    listUi.reload(1760000000);
    const eui::Screen screen = makeScreen();
    eui::Ui frame;
    listUi.setTab(1);
    composeFrame(listUi, frame, screen, "hdrenable_user");

    // ① 用户卡有开关（track 节点），且开关打开态
    DOCTEST_CHECK(frame.find("schedule.list.user.0.enabled.track") != nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.user.0.tag") == nullptr);  // 启用态无「已停用」tag
    // 归档卡展开后仍无开关
    listUi.setArchiveExpanded(true);
    composeFrame(listUi, frame, screen, "hdrenable_archive");
    DOCTEST_CHECK(frame.find("schedule.list.archive.0") != nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.archive.0.enabled.track") == nullptr);

    // ② 拨关：点轨道 → toggleRuleEnabled(false) → 落库 + 重载
    const auto* track = frame.find("schedule.list.user.0.enabled.track");
    DOCTEST_REQUIRE(track != nullptr);
    DOCTEST_CHECK(track->id.rfind("schedule.list.user.0.enabled.track") != std::string::npos);
    // wswitch 轨道挂 onClick，next = !on = false
    DOCTEST_REQUIRE(track->onClick != nullptr);
    track->onClick();
    const auto off = store.getRule(userRuleId);
    DOCTEST_REQUIRE(off.isOk());
    DOCTEST_CHECK_FALSE(off.value().enabled);
    DOCTEST_CHECK(listUi.errorText().empty());
    composeFrame(listUi, frame, screen, "hdrenable_off");
    DOCTEST_CHECK(frame.find("schedule.list.user.0.tag") != nullptr);  // 卡面「已停用」
    const auto* offTag = frame.find("schedule.list.user.0.tag.label");
    DOCTEST_REQUIRE(offTag != nullptr);
    DOCTEST_CHECK_EQ(offTag->text, std::string("已停用"));

    // ③ 拨开：再点一次 → 落库 enabled=1 + tag 消失
    const auto* trackOn = frame.find("schedule.list.user.0.enabled.track");
    DOCTEST_REQUIRE(trackOn != nullptr);
    DOCTEST_REQUIRE(trackOn->onClick != nullptr);
    trackOn->onClick();
    const auto on = store.getRule(userRuleId);
    DOCTEST_REQUIRE(on.isOk());
    DOCTEST_CHECK(on.value().enabled);
    composeFrame(listUi, frame, screen, "hdrenable_on");
    DOCTEST_CHECK(frame.find("schedule.list.user.0.tag") == nullptr);
    return true;
})

// need552：系统项（只读）无启停开关——锁图标名行不得出现 .enabled。
REGISTER_TEST(schedule_list_system_row_has_no_enable_switch,
              "schedule 系统项卡：只读无启停开关", {
    auto opened = openMigrated("sysnsw");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    struct StaticSource : module::schedule::ScheduleProvider {
        std::vector<module::schedule::ScheduleItemView> items() const override {
            module::schedule::ScheduleItemView v;
            v.source = "release";
            v.key = "release:task:1:precheck";
            v.title = "上线提醒";
            v.summary = "每工作日 09:30";
            v.nextFireAt = 1763000000;
            return {v};
        }
    };
    DOCTEST_REQUIRE(providers.registerProvider(std::make_unique<StaticSource>()).isOk());
    ScheduleListUi listUi(store, providers);
    listUi.reload(1760000000);
    DOCTEST_REQUIRE_EQ(listUi.assembly().systemRows.size(), static_cast<size_t>(1));

    const eui::Screen screen = makeScreen();
    eui::Ui frame;
    listUi.setTab(0);
    composeFrame(listUi, frame, screen, "sysnsw");
    DOCTEST_CHECK(frame.find("schedule.list.sys.0") != nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.sys.0.enabled.track") == nullptr);
    DOCTEST_CHECK(frame.find("schedule.list.sys.0.lock") != nullptr);
    return true;
})

// need#553：通知中心弹窗底区「清空」——有通知才出现，点击后列表空、未读归零；
// 无通知时无清空按钮（空列表无从清）。删掉 shell.confirm 接线后本用例必红。
REGISTER_TEST(schedule_notices_dialog_clear_all,
              "schedule 通知弹窗：有通知有「清空」按钮、点击后列表空未读归零；空列表无按钮", {
    using namespace module::schedule;
    auto& inbox = appNoticeInbox();
    inbox.resetForTest();

    auto opened = openMigrated("noticesclear");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    ScheduleListUi listUi(store, providers);
    listUi.reload(1760000000);

    const eui::Screen screen = makeScreen();

    // 空列表：无 confirm（清空）按钮
    listUi.openNotices();
    {
        eui::Ui frame;
        composeFrame(listUi, frame, screen, "notices_empty");
        DOCTEST_CHECK(frame.find("schedule.notices.dialog.confirm.bg") == nullptr);
    }

    // 汇入两条未读通知 → confirm 出现且文案为「清空」
    NoticeItem a;
    a.sourceKey = "todo";
    a.title = "待办已到期";
    a.body = "「写周报」已到期";
    a.dueAt = 1000;
    a.dedupeKey = "todo:due:1:1000";
    DOCTEST_CHECK(inbox.push(a));
    NoticeItem b = a;
    b.dedupeKey = "todo:due:2:1200";
    b.dueAt = 1200;
    DOCTEST_CHECK(inbox.push(b));
    DOCTEST_CHECK_EQ(listUi.noticeUnreadCount(), 2);

    eui::Ui frame;
    composeFrame(listUi, frame, screen, "notices_full");
    const auto* confirm = frame.find("schedule.notices.dialog.confirm.bg");
    DOCTEST_REQUIRE(confirm != nullptr);
    const auto* confirmText = frame.find("schedule.notices.dialog.confirm.text.normal");
    DOCTEST_REQUIRE(confirmText != nullptr);
    DOCTEST_CHECK_EQ(confirmText->text, std::string("清空"));

    // 点击清空：列表空、未读归零（收件箱是内存态，不落库）
    DOCTEST_REQUIRE(confirm->onClick != nullptr);
    confirm->onClick();
    DOCTEST_CHECK(inbox.items().empty());
    DOCTEST_CHECK_EQ(listUi.noticeUnreadCount(), 0);

    // 下一帧：空态、无清空按钮
    composeFrame(listUi, frame, screen, "notices_cleared");
    DOCTEST_CHECK(frame.find("schedule.notices.dialog.confirm.bg") == nullptr);
    DOCTEST_CHECK(frame.find("schedule.notices.empty") != nullptr);

    inbox.resetForTest();
    return true;
})

// need#554：清空运行历史二次确认。删掉确认环节（点「清空历史」直接清）或
// 落库/重载接线后本用例必红：
//   ① 无历史时抽屉无「清空历史」按钮；
//   ② 点「清空历史」只置确认位、库未变，确认弹窗叠在抽屉之上出现；
//   ③ 取消 → 库仍未变、弹窗关；
//   ④ 确认 → schedule_run 与 schedule_delivery 清空、规则配置不变、抽屉回空态。
REGISTER_TEST(schedule_history_clear_requires_confirm,
              "schedule 清空运行历史：二次确认、取消不动库、确认后两表清空规则保留", {
    auto opened = openMigrated("histclear");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    ScheduleListUi listUi(store, providers);

    // 空历史：开抽屉 → 无「清空历史」按钮
    listUi.openHistory();
    const eui::Screen screen = makeScreen();
    {
        eui::Ui frame;
        composeFrame(listUi, frame, screen, "hclear_empty");
        DOCTEST_CHECK(frame.find("schedule.history.drawer.third.bg") == nullptr);
    }

    // 造数据：一条规则 + 两条 run（含投递）
    const auto created = store.createRule(makeRule("清空历史规则", 0, 1761000000));
    DOCTEST_REQUIRE(created.isOk());
    const int64_t ruleId = created.value().id;
    auto insertRunRow = [&](int64_t plannedAt) {
        module::schedule::RunRecord run;
        run.origin = "user";
        run.originKey = "rule:" + std::to_string(ruleId);
        run.ruleId = ruleId;
        run.plannedAt = plannedAt;
        run.startedAt = plannedAt;
        run.status = "success";
        return store.insertRun(run);
    };
    const auto runA = insertRunRow(1760001000);
    DOCTEST_REQUIRE(runA.isOk());
    const auto runB = insertRunRow(1760002000);
    DOCTEST_REQUIRE(runB.isOk());
    module::schedule::DeliveryRecord d;
    d.runId = runB.value().id;
    d.channelId = 1;
    d.attempt = 0;
    d.status = "success";
    DOCTEST_REQUIRE(store.insertDelivery(d).isOk());

    listUi.openHistory();
    DOCTEST_REQUIRE_EQ(listUi.historyItems().size(), static_cast<size_t>(2));

    eui::Ui frame;
    composeFrame(listUi, frame, screen, "hclear_full");
    const auto* third = frame.find("schedule.history.drawer.third.bg");
    DOCTEST_REQUIRE(third != nullptr);
    DOCTEST_REQUIRE(third->onClick != nullptr);

    // ② 点「清空历史」：只置确认位，库未变
    third->onClick();
    DOCTEST_CHECK(listUi.clearHistoryConfirmOpen());
    DOCTEST_CHECK_FALSE(store.listRunsByRule(ruleId, 10).value().empty());
    DOCTEST_CHECK(listUi.historyOpen());   // 抽屉仍开着

    // 确认弹窗叠在抽屉之上出现（下一帧）
    composeFrame(listUi, frame, screen, "hclear_confirm");
    const auto* confirmPanel = frame.find("schedule.history.clearConfirm.panel");
    DOCTEST_REQUIRE(confirmPanel != nullptr);
    DOCTEST_CHECK_EQ(confirmPanel->opacity, 1.0f);
    DOCTEST_CHECK(frame.find("schedule.history.clearConfirm.confirm.bg") != nullptr);

    // ③ 取消：库未变、弹窗关
    const auto* cancel = frame.find("schedule.history.clearConfirm.cancel.bg");
    DOCTEST_REQUIRE(cancel != nullptr);
    DOCTEST_REQUIRE(cancel->onClick != nullptr);
    cancel->onClick();
    DOCTEST_CHECK_FALSE(listUi.clearHistoryConfirmOpen());
    DOCTEST_CHECK_EQ(store.listRunsByRule(ruleId, 10).value().size(), static_cast<size_t>(2));

    // ④ 再点「清空历史」→ 确认：两表清空、规则保留、抽屉空态
    composeFrame(listUi, frame, screen, "hclear_reopen");
    const auto* third2 = frame.find("schedule.history.drawer.third.bg");
    DOCTEST_REQUIRE(third2 != nullptr);
    DOCTEST_REQUIRE(third2->onClick != nullptr);
    third2->onClick();
    composeFrame(listUi, frame, screen, "hclear_confirm2");
    const auto* ok = frame.find("schedule.history.clearConfirm.confirm.bg");
    DOCTEST_REQUIRE(ok != nullptr);
    DOCTEST_REQUIRE(ok->onClick != nullptr);
    ok->onClick();
    DOCTEST_CHECK_FALSE(listUi.clearHistoryConfirmOpen());
    DOCTEST_CHECK(listUi.errorText().empty());
    DOCTEST_CHECK_EQ(store.listRunsByRule(ruleId, 10).value().size(), static_cast<size_t>(0));
    DOCTEST_CHECK_EQ(store.listDeliveriesByRun(runB.value().id).value().size(),
                     static_cast<size_t>(0));
    // 规则配置不受影响（软删/归档也未被碰）
    const auto rule = store.getRule(ruleId);
    DOCTEST_REQUIRE(rule.isOk());
    DOCTEST_CHECK_EQ(rule.value().name, std::string("清空历史规则"));
    // 抽屉回空态且「清空历史」按钮消失
    DOCTEST_CHECK(listUi.historyOpen());
    DOCTEST_CHECK(listUi.historyItems().empty());
    composeFrame(listUi, frame, screen, "hclear_after");
    DOCTEST_CHECK(frame.find("schedule.history.drawer.third.bg") == nullptr);
    DOCTEST_CHECK(frame.find("schedule.history.empty") != nullptr);
    return true;
})

// 防：停用卡仍显示「下次 明天 09:00」与「已停用」chip 语义冲突（bug621，走查 P2）
// ——停用规则不触发，未来时刻须按无值处理为灰「—」；启用往返后时刻自然回来。
REGISTER_TEST(schedule_list_disabled_card_next_is_dash,
              "schedule 停用卡「下次」=「—」而非未来时刻；启用后恢复", {
    auto opened = openMigrated("disablednext");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    ScheduleListUi listUi(store, providers);

    const auto created = store.createRule(makeRule("停用它", 0, 1761000000));
    DOCTEST_REQUIRE(created.isOk());
    listUi.reload(1760000000);
    const eui::Screen screen = makeScreen();
    listUi.setTab(1);

    // 启用态：显示真实时刻（回退成恒「—」即本用例必红）
    eui::Ui frame;
    composeFrame(listUi, frame, screen, "disabled_on");
    DOCTEST_REQUIRE_FIND(onNext, frame.find("schedule.list.user.0.next"));
    DOCTEST_CHECK_NE(onNext->text, std::string("—"));

    // 停用：点轨道落库 + tag 出现；同帧数据区须翻成「—」
    const auto* track = frame.find("schedule.list.user.0.enabled.track");
    DOCTEST_REQUIRE(track != nullptr);
    DOCTEST_REQUIRE(track->onClick != nullptr);
    track->onClick();
    composeFrame(listUi, frame, screen, "disabled_off");
    DOCTEST_REQUIRE(frame.find("schedule.list.user.0.tag") != nullptr);
    DOCTEST_REQUIRE_FIND(offNext, frame.find("schedule.list.user.0.next"));
    DOCTEST_CHECK_EQ(offNext->text, std::string("—"));

    // 再启用：时刻恢复（只断言非「—」——compose 用真实墙钟 now，逐字比较会随
    // 「今天/明天」跨日漂移）
    const auto* trackOn = frame.find("schedule.list.user.0.enabled.track");
    DOCTEST_REQUIRE(trackOn != nullptr);
    trackOn->onClick();
    composeFrame(listUi, frame, screen, "disabled_reenable");
    DOCTEST_REQUIRE_FIND(backNext, frame.find("schedule.list.user.0.next"));
    DOCTEST_CHECK_NE(backNext->text, std::string("—"));
    return true;
})

// 防：过期一次性规则（next_fire_at 空 + 启用 + 未归档 + 无运行记录）静默显示
// 为普通卡（bug620，走查 P1）——卡面须出「已过期」tag、「下次」tooltip 说明
// 「触发时刻已过」；已执行过的归档一次性规则不误判。
REGISTER_TEST(schedule_list_expired_once_card_tag_and_hint,
              "schedule 过期 once 卡：「已过期」tag + 下次 tooltip 成因说明", {
    auto opened = openMigrated("expiredtag");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    ScheduleListUi listUi(store, providers);

    RuleRecord expired = makeRule("过期单次", 0, std::nullopt);
    expired.kind = "once";
    expired.specJson = R"({"at":1761500000})";
    DOCTEST_REQUIRE(store.createRule(expired).isOk());

    listUi.reload(1760000000);
    const eui::Screen screen = makeScreen();
    listUi.setTab(1);
    eui::Ui frame;
    composeFrame(listUi, frame, screen, "expired_card");
    DOCTEST_REQUIRE(frame.find("schedule.list.user.0") != nullptr);
    const auto* tag = frame.find("schedule.list.user.0.tag.label");
    DOCTEST_REQUIRE(tag != nullptr);
    DOCTEST_CHECK_EQ(tag->text, std::string("已过期"));
    const auto* tip = frame.find("schedule.list.user.0.next.tooltip.text");
    DOCTEST_REQUIRE(tip != nullptr);
    DOCTEST_CHECK(tip->text.find("触发时刻已过") != std::string::npos);
    return true;
})

// 防：无值「—」三态不可区分（bug622①，走查 P3）——停用 tooltip 说「已停用」，
// 过期说「触发时刻已过」，无下次说「无下次触发时刻」；有真实时刻不画 tooltip。
REGISTER_TEST(schedule_list_next_tooltip_three_states,
              "schedule 卡「下次」tooltip 三态可区分；有时刻不画", {
    auto opened = openMigrated("nexttip");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    ScheduleListUi listUi(store, providers);

    // 启用有时刻（不画 tooltip）
    DOCTEST_REQUIRE(store.createRule(makeRule("有下次", 0, 1761000000)).isOk());
    // 停用有时刻（tooltip=已停用）
    RuleRecord off = makeRule("停用它", 0, 1762000000);
    off.enabled = false;
    DOCTEST_REQUIRE(store.createRule(off).isOk());

    listUi.reload(1760000000);
    const eui::Screen screen = makeScreen();
    listUi.setTab(1);
    eui::Ui frame;
    composeFrame(listUi, frame, screen, "next_tip");
    DOCTEST_CHECK(frame.find("schedule.list.user.0.next.tooltip") == nullptr);
    const auto* tip = frame.find("schedule.list.user.1.next.tooltip.text");
    DOCTEST_REQUIRE(tip != nullptr);
    DOCTEST_CHECK(tip->text.find("已停用") != std::string::npos);
    return true;
})

// 防：卡面开关点即生效静默无回执（bug622④，走查 P3）——拨开关须出一次性轻提示
// （「已启用」/「已停用」），下帧消费清空。
REGISTER_TEST(schedule_list_toggle_switch_toast,
              "schedule 卡面开关：拨动即出一次性轻提示回执", {
    ui_kit::resetLightToastForTests();
    auto opened = openMigrated("toggleswitch");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    ScheduleListUi listUi(store, providers);
    DOCTEST_REQUIRE(store.createRule(makeRule("开关回执", 0, 1761000000)).isOk());
    listUi.reload(1760000000);
    const eui::Screen screen = makeScreen();
    listUi.setTab(1);
    eui::Ui frame;
    composeFrame(listUi, frame, screen, "toggle_off");
    const auto* track = frame.find("schedule.list.user.0.enabled.track");
    DOCTEST_REQUIRE(track != nullptr);
    DOCTEST_REQUIRE(track->onClick != nullptr);
    track->onClick();
    composeFrame(listUi, frame, screen, "toggle_off_toast");
    const auto* toast = frame.find("schedule.list.toggle.toast.text");
    DOCTEST_REQUIRE(toast != nullptr);
    DOCTEST_CHECK_EQ(toast->text, std::string("已停用"));
    return true;
})

// 防：无值「—」tooltip 三重死（bug622②，走查 P3）——① hover 源 hit rect 建在整卡
// 命中面之后（EUI 兄弟命中逆序，先建者被吞）；② hit rect 三态色非全透明
//（EUI stateColorsVisible 要求 hover 色 ≠ 正常色，全透明三态 → hoverBlend 恒 0
//→ tooltip 永不显形）。
REGISTER_TEST(schedule_list_next_tooltip_hover_wired,
              "schedule 卡「下次」tooltip：hover 源在命中面之后 + 三态色非全透明", {
    auto opened = openMigrated("nexttipwire");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    ScheduleListUi listUi(store, providers);
    // 无下次时刻 → 画 tooltip（hint = 「无下次触发时刻」）
    DOCTEST_REQUIRE(store.createRule(makeRule("无下次", 0, std::nullopt)).isOk());
    listUi.reload(1760000000);
    const eui::Screen screen = makeScreen();
    listUi.setTab(1);
    eui::Ui frame;
    composeFrame(listUi, frame, screen, "next_tip_wire");
    DOCTEST_REQUIRE(frame.find("schedule.list.user.0") != nullptr);
    const auto* hint = frame.find("schedule.list.user.0.next.hint.hit");
    DOCTEST_REQUIRE(hint != nullptr);
    // ② 三态色：hasStateColors 且 hover 色 alpha > 0（否则 stateColorsVisible=false）
    DOCTEST_CHECK(hint->hasStateColors);
    DOCTEST_CHECK(hint->hoverColor.a > 0.0f);
    // ① z 序：hit rect 与 tooltip 都排在整卡命中面之后
    const auto* card = frame.find("schedule.list.user.0");
    DOCTEST_REQUIRE(card != nullptr);
    auto endsWith = [](const std::string& id, const std::string& suffix) {
        return id.size() >= suffix.size() &&
               id.compare(id.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    DOCTEST_REQUIRE(card->children.size() >= 2);
    const std::string& lastId = card->children.back()->id;
    DOCTEST_CHECK(endsWith(lastId, "schedule.list.user.0.next.tooltip"));
    const std::string& hintId = card->children[card->children.size() - 2]->id;
    DOCTEST_CHECK(endsWith(hintId, "schedule.list.user.0.next.hint.hit"));
    return true;
})

// 防：卡面启停轻提示只活一帧（bug622③，走查 P3）——旧实现当帧消费即清，
// 按需重组下节点下一帧就没了（「1.5s 自动消失」实为一帧闪烁）。判据：触发后
// 连 compose 两帧，toast 节点必须仍在（第三帧起才允许消失）。
REGISTER_TEST(schedule_list_toggle_toast_survives_frames,
              "schedule 卡面开关轻提示：触发后跨帧仍存活（非一帧闪烁）", {
    ui_kit::resetLightToastForTests();
    auto opened = openMigrated("toggleswitch2");
    DOCTEST_REQUIRE(opened.isOk());
    auto& db = opened.value().db();
    ScheduleStore store(db);
    ScheduleProviderRegistry providers;
    ScheduleListUi listUi(store, providers);
    DOCTEST_REQUIRE(store.createRule(makeRule("开关回执2", 0, 1761000000)).isOk());
    listUi.reload(1760000000);
    const eui::Screen screen = makeScreen();
    listUi.setTab(1);
    eui::Ui frame;
    composeFrame(listUi, frame, screen, "t2_off");
    const auto* track = frame.find("schedule.list.user.0.enabled.track");
    DOCTEST_REQUIRE(track != nullptr);
    DOCTEST_REQUIRE(track->onClick != nullptr);
    track->onClick();
    // 触发帧 + 后续两帧（均在 1.5s 窗口内）：toast 必须连续存在
    for (int i = 0; i < 3; ++i) {
        composeFrame(listUi, frame, screen, ("t2_toast" + std::to_string(i)).c_str());
        const auto* toast = frame.find("schedule.list.toggle.toast.text");
        DOCTEST_REQUIRE_MESSAGE(toast != nullptr, "轻提示跨帧消失（只活一帧）");
        DOCTEST_CHECK_EQ(toast->text, std::string("已停用"));
    }
    return true;
})
