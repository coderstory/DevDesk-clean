// UI 现代化无头断言：Home 统计卡 / sparkline 接线、速率采样环护栏、统一锚点换算、
// 右键菜单、virtualList / card 布局不变式、barChart 数据接线、md 树与编辑器右键、about 页。
// 跨文件前提：
//   - 无头 compose：没有 Router，页面原点 0；没有 GLFW，剪贴板/输入法等系统调用是
//     安全 no-op，这些只能钉到「派发/可见面」为止。
//   - 元素 frame 需显式 ui.layout(...) 后才有值，compose 不给几何。
//   - sparkline 数据源细节用例见 tests/test_core/test_proxy_stats.cpp
//     （proxy_stats_rate_series_*）；本文件管「空 → {0.0f}」护栏与 Home compose 接线。
#include "doctest.h"
#include "test_support.h"

#include "core/input/input_types.h"
#include "core/module_interface.h"
#include "core/proxy_stats.h"
#include "core/theme.h"
#include "test_support.h"
#include "core/call_rate.h"
#include "core/database.h"
#include "core/sqlite_db.h"
#include "core/ui_geometry.h"
#include "core/window_layout.h"  // 最小窗尺寸经同一函数推导（about 页最小窗复核）
#include "core/window_effect_state.h"  // about 页底 alpha 按窗口效果档位（UAT2 B 批）
// W10: about_anim.h 已清空为空壳，不再 include（光晕移除）
#include "module_claude_proxy/claude_service.h"
#include "module_home/home_service.h"
#include "module_markdown/md_ids.h"
#include "module_todo/todo_service.h"
#include "module_todo/todo_ui_logic.h"
#include "ui_kit/metrics.h"  // kHeaderH（板几何断言）
#include <chrono>
#include <fstream>
#include <thread>
#include "frame_env.h"   // screen1600 / composePage（无头帧驱动共用）

extern "C" ::core::Module* create_home_module();
extern "C" ::core::Module* create_markdown_module();
extern "C" ::core::Module* create_todo_module();
extern "C" ::core::Module* create_claude_module();
extern "C" ::core::Module* create_settings_module();
extern "C" ::core::Module* create_about_module();

using module::markdown::kEditorInputHitId;

namespace {

// 假时钟 RAII：析构自动 reset（防污染后续用例）。确定性速率采样需要假时钟。
struct FakeClock {
    int64_t now = 1000000;
    FakeClock() { core::proxy_stats::setTestClock([this] { return now; }); }
    ~FakeClock() { core::proxy_stats::resetForTest(); }
};

// todo 无头环境
constexpr const char* kTodoDbPrefix = "devdesk_test_uimodern_todo_";

struct TodoEnv : test_support::TestEnv {
    std::unique_ptr<module::todo::TodoService> svc;

    // 视图状态由基类注册的临时库承担：状态是 app_config 表的一行（键
    // todo_view_state，见 todo_view_state.h），没有独立的状态文件
    TodoEnv() : test_support::TestEnv(kTodoDbPrefix, "", true) {
        svc = std::make_unique<module::todo::TodoService>(db->db());
    }
};

// 无头 compose 一帧（todo），返回构建后的 Ui
struct TodoFrame {
    eui::Ui ui;
    eui::Screen screen;
    ::core::Module* mod = nullptr;

    TodoFrame(::core::Module* m, float w = 1600.0f, float h = 1000.0f)
        : mod(m) {
        screen.width = w;
        screen.height = h;
        refresh();
    }
    void refresh() {
        ui.begin("todo_uimodern_frame");
        mod->compose(ui, screen);
        ui.end();
    }
};

// claude 无头环境
constexpr const char* kClaudeDbPrefix = "devdesk_test_uimodern_claude_";

struct ClaudeEnv : test_support::TestDb {
    std::unique_ptr<module::claude::ClaudeService> svc;

    ClaudeEnv() : test_support::TestDb(kClaudeDbPrefix, "") {
        svc = std::make_unique<module::claude::ClaudeService>(
            db->db());
        module::claude::ClaudeService::setGlobal(svc.get());
    }

    ~ClaudeEnv() { module::claude::ClaudeService::setGlobal(nullptr); }
};

} // namespace

// Home 统计卡 / sparkline 护栏
REGISTER_TEST(uiModernSparkSeriesGuard,
              "uiModern: rateSeries 空 → {0.0f}（lineChart demo 数据护栏）", {
    core::proxy_stats::resetForTest();
    FakeClock clock;

    // 无任何 usage 事件：sparkline 数据源必须兜底 {0.0f}，绝不填 lineChart
    // 内置演示序列
    const auto series = core::proxy_stats::rateSeries(24);
    DOCTEST_CHECK_EQ(series.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(series[0], 0.0f);

    core::proxy_stats::resetForTest();
    return true;
})

REGISTER_TEST(uiModernProxyRateRing,
              "uiModern: 速率采样环写入后序列非空、末点 == 最近采样", {
    core::proxy_stats::resetForTest();
    FakeClock clock;
    const uint64_t id = core::proxy_stats::beginStream();

    // 3 个事件（每 500ms，累计值口径）：最近采样速率 = (150-50)/1s = 100
    core::proxy_stats::updateStream(id, 50);
    clock.now += 500;
    core::proxy_stats::updateStream(id, 100);
    clock.now += 500;
    core::proxy_stats::updateStream(id, 150);

    const auto series = core::proxy_stats::rateSeries(24);
    DOCTEST_CHECK_EQ(series.size(), static_cast<size_t>(3));
    // 首点 = 首个事件处速率（窗口 <100ms → 0）
    DOCTEST_CHECK_EQ(series[0], 0.0f);
    // 末点 == 最近采样（t=1000 处：(150-50)/1s = 100）
    DOCTEST_CHECK(series.back() > 99.9f && series.back() < 100.1f);

    core::proxy_stats::endStream(id);
    core::proxy_stats::resetForTest();
    return true;
})

REGISTER_TEST(uiModernHomeCardSpark,
              "uiModern: Home 统计卡换 card + Token sparkline 接线", {
    // 场景 A：空会话（无采样）→ sparkline 拿兜底 {0.0f} 绘制，不崩
    {
        core::proxy_stats::resetForTest();
        std::unique_ptr<::core::Module> mod(create_home_module());
        eui::Screen screen;
        screen.width = 1200.0f; // 最小窗口宽度（卡片 208px 仍可容纳）
        screen.height = 720.0f;
        eui::Ui ui;
        ui.begin("home_m3_empty");
        mod->compose(ui, screen);
        ui.end();

        DOCTEST_CHECK(ui.find("home.stat.tokens") != nullptr);
        DOCTEST_CHECK(ui.find("home.stat.tokens.spark") != nullptr);
        // 空闲态不挂 onTimer：常驻会 2Hz 整页重绘并反复打断 hover 过渡；
        // 仅流式活动期挂 1s
        DOCTEST_CHECK(ui.find("home.stat.tokens.timer") == nullptr);
        mod->onStop();
        core::proxy_stats::resetForTest();
    }

    // 场景 B：有采样 → sparkline 以真实点绘制；card 内部结构断言
    {
        FakeClock clock;
        const uint64_t id = core::proxy_stats::beginStream();
        core::proxy_stats::updateStream(id, 50);
        clock.now += 500;
        core::proxy_stats::updateStream(id, 100);

        std::unique_ptr<::core::Module> mod(create_home_module());
        eui::Screen screen;
        screen.width = 1200.0f;
        screen.height = 720.0f;
        eui::Ui ui;
        ui.begin("home_m3_streaming");
        mod->compose(ui, screen);
        ui.end();

        // 统计卡根节点（card 组件）：根 id 不变
        DOCTEST_CHECK(ui.find("home.stat.notes") != nullptr);
        // card 组件内部结构：.bg 携带 shadow（panelShadow 随 CardStyle 注入）；
        // .content 为内容容器
        DOCTEST_CHECK(ui.find("home.stat.tokens.bg") != nullptr);
        DOCTEST_CHECK(ui.find("home.stat.tokens.content") != nullptr);
        // UAT6 阴影统一反向锁：根修只关按钮（ButtonStyle 默认 flat），卡片
        // 容器的 panelShadow 必须保留——按钮去阴影不得殃及卡片立体感。
        DOCTEST_CHECK(ui.find("home.stat.tokens.bg")->shadow.enabled);
        // sparkline 接线：lineChart 根节点在卡内
        DOCTEST_CHECK(ui.find("home.stat.tokens.spark") != nullptr);
        // sparkline 数据源 = 2 个真实采样点
        const auto series = core::proxy_stats::rateSeries(24);
        DOCTEST_CHECK_EQ(series.size(), static_cast<size_t>(2));

        mod->onStop();
        core::proxy_stats::endStream(id);
        core::proxy_stats::resetForTest();
    }
    return true;
})

// 统一锚点换算纯测
REGISTER_TEST(uiModernAnchorPure,
              "uiModern: 统一锚点换算（含 Y、含滚动偏移、dpi 退化）", {
    // 基准：窗口 (100, 200)，页面原点 x=20，dpi=1.0（onContextMenu 通道口径）
    const ::core::MenuAnchor a0 =
        ::core::menuAnchorForPointer(100.0f, 200.0f, 20.0f, 0.0f, 1.0f);
    DOCTEST_CHECK_EQ(a0.x, 80.0f);
    DOCTEST_CHECK_EQ(a0.y, 200.0f);
    // 滚动偏移（锚点基于非滚动几何）：
    const ::core::MenuAnchor a1 =
        ::core::menuAnchorForPointer(100.0f, 200.0f, 20.0f, 36.0f, 1.0f);
    DOCTEST_CHECK_EQ(a1.y, 164.0f);
    // dpi=2.0（onPress/onDrag 通道口径：原始值 / 框架值）：
    const ::core::MenuAnchor a2 =
        ::core::menuAnchorForPointer(100.0f, 200.0f, 20.0f, 0.0f, 2.0f);
    DOCTEST_CHECK_EQ(a2.x, 30.0f);   // 100/2 - 20
    DOCTEST_CHECK_EQ(a2.y, 100.0f);
    // 退化 dpi（0/负/NaN）→ 按 1.0 口径（windowToCompose 同款）：
    DOCTEST_CHECK_EQ(
        ::core::menuAnchorForPointer(100.0f, 200.0f, 20.0f, 0.0f, 0.0f).x,
        80.0f);
    return true;
})

// todo 看板右键锚点 = 被右键卡片自身 frame（不依赖 boardGeom 均匀列宽）
REGISTER_TEST(uiModernTodoMenuAnchor,
              "uiModern todo: 卡片右键菜单锚点 = 卡片中芯/卡底（headless）", {
    TodoEnv env;
    DOCTEST_REQUIRE(env.ready);
    // 固定四列：用默认「待办」列（col.0）造一张任务，不新建第 5 列（与固定四列冲突）
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    DOCTEST_REQUIRE(!cols.value().empty());
    const int64_t col0Id = cols.value()[0].id;
    auto t = env.svc->createTask(col0Id, "任务A");
    DOCTEST_REQUIRE(t.isOk());

    auto mod = test_support::startModule(create_todo_module);

    {
        TodoFrame frame(mod.get());
        frame.ui.layout(frame.screen);  // 卡片/列 frame 需 layout 后才有几何
        DOCTEST_REQUIRE_FIND(col0, frame.ui.find("todo.col.0.bg"));
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.0.card.0.bg"));
        // 锚点取真实列几何（归档折叠时列宽随动画变化）：x = 列中芯、y = 卡片视觉底。
        // 菜单在卡底下方留 4px 视觉间隙（drawContextMenu 的 +4.0f）。
        const float expectX = col0->frame.x + col0->frame.width * 0.5f;
        const float expectY = card->frame.y + card->frame.height + 4.0f;
        const float cardX = card->frame.x;
        const float cardW = card->frame.width;
        const float col0X = col0->frame.x;
        const float col0W = col0->frame.width;
        eui::PointerEvent pe;
        eui::Rect rect;
        card->onContextMenu(pe, rect);
        frame.refresh();  // 重 compose：菜单已开，menu->x/y 在 compose 期落位
        DOCTEST_REQUIRE_FIND(menu, frame.ui.find("todo.ctx.level.0"));
        DOCTEST_CHECK_MESSAGE(menu->x == expectX,
            ("menu.x=" + std::to_string(menu->x) +
             " menu.y=" + std::to_string(menu->y) +
             " expectX=" + std::to_string(expectX) +
             " expectY=" + std::to_string(expectY) +
             " card.x=" + std::to_string(cardX) +
             " card.w=" + std::to_string(cardW) +
             " col0.x=" + std::to_string(col0X) +
             " col0.w=" + std::to_string(col0W)).c_str());
        DOCTEST_CHECK_MESSAGE(menu->y == expectY,
            ("menu.x=" + std::to_string(menu->x) +
             " menu.y=" + std::to_string(menu->y) +
             " expectX=" + std::to_string(expectX) +
             " expectY=" + std::to_string(expectY) +
             " card.x=" + std::to_string(cardX) +
             " card.w=" + std::to_string(cardW) +
             " col0.x=" + std::to_string(col0X) +
             " col0.w=" + std::to_string(col0W)).c_str());
    }
    // 列头 onContextMenu 已随固定四列删除（H20），不再测列头右键。

    mod->onStop();
    return true;
})

// claude profile 列表右键菜单
REGISTER_TEST(uiModernClaudeProfileCtxMenu,
              "uiModern claude_module: 列表右键菜单四项（编辑/复制配置/删除/设为当前）", {
    ClaudeEnv env;
    auto a = env.svc->createProfile("官方", "https://api.anthropic.com",
                                    "sk-ant-aaaa-1111", "claude-sonnet-4-5");
    DOCTEST_REQUIRE(a.isOk());
    auto b = env.svc->createProfile("中转", "https://relay.example.com",
                                    "sk-ant-bbbb-2222", "claude-opus-4-5");
    DOCTEST_REQUIRE(b.isOk());
    DOCTEST_REQUIRE(env.svc->setActiveProfile(a.value().id).isOk());

    std::unique_ptr<::core::Module> mod(create_claude_module());
    // bug404 后 compose 不再兜底同步装填（首帧骨架态），行数据靠 onStart 首装
    mod->onStart();
    eui::Screen screen = test_support::screen1600();
    eui::Ui ui;
    auto compose = [&]() {
        ui.begin("claude_ctx_frame");
        mod->compose(ui, screen);
        ui.end();
    };

    // 卡片行容器挂了右键回调
    {
        compose();
        DOCTEST_REQUIRE_FIND(wrap, ui.find("claude.profile.1.wrap"));
        DOCTEST_REQUIRE(wrap->onContextMenu != nullptr);
    }

    // 右键 profile.1（中转）→ 菜单打开，四项 + 锚点 = 指针坐标（无 Router →
    // 页面原点 0，dpi=1 → (400, 300) 原样）
    {
        compose();
        eui::PointerEvent pe;
        eui::Rect rect;
        pe.x = 400;
        pe.y = 300;
        ui.find("claude.profile.1.wrap")->onContextMenu(pe, rect);
        compose();
        DOCTEST_REQUIRE_FIND(menu, ui.find("claude.list.ctx.level.0"));
        DOCTEST_CHECK_EQ(menu->x, 400.0f);
        DOCTEST_CHECK_EQ(menu->y, 300.0f);
        for (int i = 0; i < 4; ++i) {
            DOCTEST_CHECK(ui.find("claude.list.ctx.level.0.item." +
                                  std::to_string(i)) != nullptr);
        }
        const auto* l0 = ui.find("claude.list.ctx.level.0.label.0");
        const auto* l1 = ui.find("claude.list.ctx.level.0.label.1");
        const auto* l2 = ui.find("claude.list.ctx.level.0.label.2");
        const auto* l3 = ui.find("claude.list.ctx.level.0.label.3");
        DOCTEST_REQUIRE(l0 != nullptr);
        DOCTEST_REQUIRE(l1 != nullptr);
        DOCTEST_REQUIRE(l2 != nullptr);
        DOCTEST_REQUIRE(l3 != nullptr);
        DOCTEST_CHECK_EQ(l0->text, std::string("编辑"));
        DOCTEST_CHECK_EQ(l1->text, std::string("复制配置"));
        DOCTEST_CHECK_EQ(l2->text, std::string("删除"));
        DOCTEST_CHECK_EQ(l3->text, std::string("设为当前"));
    }

    // 点「复制配置」→ 派发 requestCopyConfig → doCopyConfig
    //（headless：GLFW 未 init，setClipboardText 经 _GLFW_REQUIRE_INIT 早退 =
    // 安全 no-op；故只钉派发的可见面 = toast，剪贴板真写以真机验收为准，
    // 不写假绿断言）
    {
        DOCTEST_REQUIRE_FIND_MUT(item, ui.find("claude.list.ctx.level.0.item.1"));
        item->onClick();
        compose();
        DOCTEST_REQUIRE_FIND(msg, ui.find("claude.toast.message"));
        DOCTEST_CHECK(msg->text.find("剪贴板") != std::string::npos);
        // 菜单已关（onSelect 置关；常驻构建但 opacity 收起）
        DOCTEST_REQUIRE_FIND(menu, ui.find("claude.list.ctx.level.0"));
        DOCTEST_CHECK_EQ(menu->opacity, 0.0f);
    }

    // 右键重开 → 点「设为当前」→ 激活位变化（与既有按钮同源：requestSetActive）
    {
        eui::PointerEvent pe;
        eui::Rect rect;
        pe.x = 400;
        pe.y = 300;
        compose();
        ui.find("claude.profile.1.wrap")->onContextMenu(pe, rect);
        compose();
        DOCTEST_REQUIRE_FIND_MUT(item, ui.find("claude.list.ctx.level.0.item.3"));
        item->onClick();
        // 菜单已关（onSelect 置关；常驻构建但 opacity 收起）
        compose();
        DOCTEST_REQUIRE_FIND(menu, ui.find("claude.list.ctx.level.0"));
        DOCTEST_CHECK_EQ(menu->opacity, 0.0f);
        // 激活位：官方 → 中转（service 层真变更 = 动作与按钮同源）
        auto list = env.svc->listProfiles();
        DOCTEST_REQUIRE(list.isOk());
        DOCTEST_REQUIRE_EQ(list.value().size(), static_cast<size_t>(2));
        bool aActive = false;
        bool bActive = false;
        for (const auto& p : list.value()) {
            if (p.id == a.value().id) aActive = p.isActive;
            if (p.id == b.value().id) bActive = p.isActive;
        }
        DOCTEST_CHECK_EQ(aActive, false);
        DOCTEST_CHECK_EQ(bActive, true);  // 「中转」已设为当前
    }

    // 再右键 → 点「删除」→ 弹出删除确认（与既有按钮同源：requestDelete 委托）
    {
        eui::PointerEvent pe;
        eui::Rect rect;
        pe.x = 400;
        pe.y = 300;
        compose();  // 上一步 compose 对齐后重取元素再触发
        DOCTEST_REQUIRE_FIND(wrap, ui.find("claude.profile.1.wrap"));
        wrap->onContextMenu(pe, rect);
        compose();
        DOCTEST_REQUIRE_FIND_MUT(item, ui.find("claude.list.ctx.level.0.item.2"));
        item->onClick();
        compose();
        DOCTEST_CHECK(ui.find("claude.dialog.delete") != nullptr);
    }

    mod->onStop();
    return true;
})REGISTER_TEST(uiModernMdModeSwitchNoFade,
              "uiModern: md 四态切换硬切（1cdd36f 已删整页 fade，root 常驻 opacity 1）", {
    test_support::MdHeadlessEnv env("devdesk_test_ui_m2_", "mdtrans", "m2.db");
    auto mod = test_support::startModule(create_markdown_module);

    {
        eui::Ui ui;
        eui::Screen screen = test_support::screen1600();
        ui.begin("md_m2_a");
        mod->compose(ui, screen);
        ui.end();

        // 稳态：root opacity = 1（默认值）。md.root 不带整页 fade 过渡——
        // 整页溶解 0.15s 造成诡异闪烁，transition 必须保持关闭
        DOCTEST_REQUIRE_FIND(root, ui.find("md.root"));
        DOCTEST_CHECK_EQ(root->opacity, 1.0f);
        DOCTEST_CHECK(!root->transition.enabled);
    }

    // Ctrl+Shift+P 切态 → setMode（与顶栏 segmented onChange 同一收口）；
    // 无过渡，切换即硬切
    eui::KeyEvent key = test_support::pressShortcut(eui::InputKey::P, /*shift=*/true);
    DOCTEST_CHECK(mod->onKeyEvent(key));

    {
        eui::Ui ui;
        eui::Screen screen = test_support::screen1600();
        ui.begin("md_m2_b");
        mod->compose(ui, screen);
        ui.end();

        // 切换后首帧：root opacity 保持 1.0（无淡出）
        DOCTEST_REQUIRE_FIND(root, ui.find("md.root"));
        DOCTEST_CHECK_EQ(root->opacity, 1.0f);
    }

    mod->onStop();
    return true;
})

REGISTER_TEST(uiModernDialogClosedKept,
              "uiModern: dialog/toast 关闭态常驻构建 + opacity 0（EUI 内建过渡护栏）", {
    TodoEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto mod = test_support::startModule(create_todo_module);
    TodoFrame frame(mod.get());

    // 全部弹窗走 ui_kit::drawDialogFrame → components::dialog（EUI 已内建
    // 「常驻构建 + opacity 收起」0.16s OutCubic 过渡），toast 同型，DevDesk 侧
    // 不重复加。关闭态元素仍构建、opacity 0 且 disabled（防误触）。
    // 反重构：不要加回「if (!open) return」懒守卫——元素被移除时收起动画会随之消失。
    DOCTEST_REQUIRE_FIND(dlg, frame.ui.find("todo.dialog.newtask"));
    DOCTEST_REQUIRE_FIND(panel, frame.ui.find("todo.dialog.newtask.panel"));
    DOCTEST_CHECK_EQ(panel->opacity, 0.0f);
    DOCTEST_CHECK(panel->disabled);
    // 其余弹窗同款容器（抽查一个：详情弹窗也常驻构建）
    DOCTEST_CHECK(frame.ui.find("todo.dialog.detail") != nullptr);
    // toast 根节点关闭态 opacity 0（EUI toast 内建过渡）
    DOCTEST_REQUIRE_FIND(toast, frame.ui.find("todo.toast"));
    DOCTEST_CHECK_EQ(toast->opacity, 0.0f);

    mod->onStop();
    return true;
})

REGISTER_TEST(uiModernTodoDropFadeGuard,
              "uiModern: todo 卡片落位淡入（拖拽跟手期间不动画）", {
    TodoEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("落位列");
    DOCTEST_REQUIRE(col.isOk());
    auto t = env.svc->createTask(col.value().id, "落位卡");
    DOCTEST_REQUIRE(t.isOk());

    auto mod = test_support::startModule(create_todo_module);
    TodoFrame frame(mod.get());

    // 迁移默认 4 列 + 新建 1 列 = col.4；卡片区容器常驻（落位淡入载体）
    DOCTEST_REQUIRE_FIND(cards, frame.ui.find("todo.col.4.cards"));
    DOCTEST_CHECK_EQ(cards->opacity, 1.0f);

    // 跟手期间（press → drag）：容器 opacity 由 dragActive 门控 → 0.6 调暗。
    // 不可改回「恒 1 的标志位」：松手时 1.0→0.6→1.0 会闪暗。
    {
        DOCTEST_REQUIRE_FIND_MUT(card, frame.ui.find("todo.col.4.card.0.bg"));
        eui::PointerEvent pe;
        eui::Rect rect;
        rect.x = 100.0f;
        rect.y = 200.0f;
        rect.width = 200.0f;
        rect.height = 96.0f;
        card->onPress(pe, rect);
        core::dsl::DragEvent dragEv;
        dragEv.x = 400.0;
        dragEv.y = 300.0;
        card->onDrag(dragEv);
        frame.refresh();
        cards = frame.ui.find("todo.col.4.cards");
        DOCTEST_REQUIRE(cards != nullptr);
        DOCTEST_CHECK(cards->opacity < 1.0f);  // 跟手中整列 0.6 调暗
    }

    // 拖拽结束（cancel 路径同样走 cardReleased 跟手收口）→ dragActive 归 false，
    // 容器目标回 1.0：0.6→1.0 平滑淡回
    {
        DOCTEST_REQUIRE_FIND_MUT(card, frame.ui.find("todo.col.4.card.0.bg"));
        eui::PointerEvent pe;
        pe.action = eui::PointerAction::Cancel;
        eui::Rect rect;
        card->onRelease(pe, rect);
        frame.refresh();
        cards = frame.ui.find("todo.col.4.cards");
        DOCTEST_REQUIRE(cards != nullptr);
        DOCTEST_CHECK_EQ(cards->opacity, 1.0f);
    }

    mod->onStop();
    return true;
})

// md 子项：树/编辑器右键统一换算 + 编辑器直挂
// openFileContextMenu 走 menuAnchorForPointerInPage；x 扣页面区原点的既有回归
// 在 test_markdown.cpp（md_ctx_menu_page_origin），本文件锁「无 Router → 原点 0」
// 形态 + 隐形菜单回归。编辑器 input 链直挂 onContextMenu（不做逐帧 find hack），
// 由 .hit 回调非空 + 锚点断言锁。

REGISTER_TEST(uiModernMdTreeNoGhost,
              "uiModern md: 空路径右键早退不留隐形菜单态（4523e09 回归锁）", {
    // 空笔记目录：树无文件行 → ctxMenuPath_ 恒空；drawNoteContextMenu
    // 每帧强制置关（open 标志与「存在右键目标」同生共灭，直接赋值、不回
    // onOpenChange 回调）。连续两帧断言菜单节点绝不构建（无幽灵菜单）
    test_support::MdHeadlessEnv env("devdesk_test_ui_m1_", "mdghost", "m1.db");
    auto mod = test_support::startModule(create_markdown_module);
    for (int f = 0; f < 2; ++f) {
        eui::Ui ui;
        eui::Screen screen{1600.0f, 1000.0f};
        ui.begin("md_m1_ghost_" + std::to_string(f));
        mod->compose(ui, screen);
        ui.end();
        DOCTEST_CHECK(ui.find("md.ctx") == nullptr);
    }
    mod->onStop();
    return true;
})

REGISTER_TEST(uiModernMdCtxAnchor,
              "uiModern md: 树行/编辑器右键锚点 = 指针坐标统一换算", {
    test_support::MdHeadlessEnv env("devdesk_test_ui_m1_", "mdanchor", "m1.db");
    {
        std::ofstream ofs(env.dir / "锚.md", std::ios::binary);
        ofs << "# 标题\n正文\n";
    }
    auto mod = test_support::startModule(create_markdown_module);
    eui::Screen screen{1600.0f, 1000.0f};
    eui::Ui ui;
    auto compose = [&]() {
        ui.begin("md_m1_anchor");
        mod->compose(ui, screen);
        ui.end();
    };

    // 树行右键 → 菜单锚点 = 指针原值（无 Router → 页面原点 0、dpi=1；
    // x/y 同一条换算通道——y 不再裸用）
    {
        compose();
        DOCTEST_REQUIRE_FIND(fileRow, ui.find("md.tree.node.1.row"));
        DOCTEST_REQUIRE(fileRow->onContextMenu != nullptr);
        eui::PointerEvent pe;
        pe.x = 300;
        pe.y = 200;
        fileRow->onContextMenu(pe, eui::Rect{});
        compose();
        DOCTEST_REQUIRE_FIND(menu, ui.find("md.ctx.level.0"));
        DOCTEST_CHECK(std::fabs(menu->x - 300.0f) < 0.01f);
        DOCTEST_CHECK(std::fabs(menu->y - 200.0f) < 0.01f);
    }
    // 编辑器右键：打开笔记进入编辑态 → .hit 节点直挂 onContextMenu，锚点同口径
    {
        compose();
        DOCTEST_REQUIRE_FIND(fileRow, ui.find("md.tree.node.1.row"));
        DOCTEST_REQUIRE(fileRow->onClick != nullptr);
        fileRow->onClick();
        compose();
        DOCTEST_REQUIRE_FIND(hit, ui.find(kEditorInputHitId));
        DOCTEST_REQUIRE(hit->onContextMenu != nullptr);
        eui::PointerEvent pe;
        pe.x = 400;
        pe.y = 300;
        hit->onContextMenu(pe, eui::Rect{});
        compose();
        DOCTEST_REQUIRE_FIND(edMenu, ui.find("md.editor.ctx.level.0"));
        DOCTEST_CHECK(std::fabs(edMenu->x - 400.0f) < 0.01f);
        DOCTEST_CHECK(std::fabs(edMenu->y - 300.0f) < 0.01f);
    }

    mod->onStop();
    return true;
})

// virtualList / todo card / barChart / 渐变 / recent card
REGISTER_TEST(uiModernVirtualProfileRows,
              "uiModern claude: profile 虚拟列表 slot 窗口 + 滚动回退语义", {
    ClaudeEnv env;
    for (int i = 0; i < 40; ++i) {
        auto p = env.svc->createProfile(
            "V" + std::to_string(i),
            "https://v" + std::to_string(i) + ".example.com",
            "sk-ant-v" + std::to_string(i), "m");
        DOCTEST_REQUIRE(p.isOk());
    }
    std::unique_ptr<::core::Module> mod(create_claude_module());
    // bug404 后 compose 不再兜底同步装填（首帧骨架态），行数据靠 onStart 首装
    mod->onStart();
    eui::Screen screen{1600.0f, 1000.0f};
    eui::Ui ui;
    auto compose = [&]() {
        ui.begin("claude_vlist_frame");
        mod->compose(ui, screen);
        ui.end();
    };

    // 列表根 = virtualList 节点（.slot. 行重建语义）；行内容 id 用绝对下标
    compose();
    DOCTEST_CHECK(ui.find("claude.profiles.scroll.slot.0") != nullptr);
    DOCTEST_CHECK(ui.find("claude.profile.0.name") != nullptr);
    // slot 窗口生效：行不整段渲染，视口外行不存在（virtualList 裁剪）。
    // 1600×1000 下列表视口 ≈ 842px（底部新建钮已上移入列表头，空间回收给列表）、
    // 行距 68px、overscan 一屏 → 渲染窗约 26 行：行 23 在窗内，行 39 被裁掉。
    DOCTEST_CHECK(ui.find("claude.profile.23.name") != nullptr);
    DOCTEST_CHECK(ui.find("claude.profiles.scroll.slot.23") != nullptr);
    DOCTEST_CHECK(ui.find("claude.profile.39.name") == nullptr);
    DOCTEST_CHECK(ui.find("claude.profiles.scroll.slot.39") == nullptr);

    // 滚动回退语义：onScrollOffsetChanged 写 profilesScrollOffset_ →
    // 重 compose 视口随偏移前移。偏移取 600 让行 19 落入渲染窗（56px×19≈1064）
    DOCTEST_REQUIRE_FIND(root, ui.find("claude.profiles.scroll"));
    DOCTEST_REQUIRE(root->onScrollOffsetChanged != nullptr);
    root->onScrollOffsetChanged(600.0f);
    compose();
    DOCTEST_CHECK(ui.find("claude.profiles.scroll.slot.0") != nullptr);
    DOCTEST_CHECK(ui.find("claude.profile.19.name") != nullptr);
    // 行命中节点 .bg 保留（选中/右键挂点行内）。offset 600 下第 0 行已被 slot
    // 窗口裁掉，故在已渲染的行 19 上验 .bg
    DOCTEST_CHECK(ui.find("claude.profile.19.bg") != nullptr);

    mod->onStop();
    return true;
})

REGISTER_TEST(uiModernTodoCardContainer,
              "uiModern todo: 卡片容器换 card（骨架节点 + 事件挂点保留）", {
    TodoEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("容器列");
    DOCTEST_REQUIRE(col.isOk());
    auto t = env.svc->createTask(col.value().id, "容器卡");
    DOCTEST_REQUIRE(t.isOk());

    auto mod = test_support::startModule(create_todo_module);
    TodoFrame frame(mod.get());

    // card 骨架节点（panelShadow 阴影载体 = card 内部 .bg）
    DOCTEST_CHECK(frame.ui.find("todo.col.4.card.0.card") != nullptr);
    DOCTEST_CHECK(frame.ui.find("todo.col.4.card.0.card.bg") != nullptr);
    // 命中层是 .bg（不是 .card 骨架）：事件挂点全在它身上，别挪到骨架上
    DOCTEST_REQUIRE_FIND(bg, frame.ui.find("todo.col.4.card.0.bg"));
    DOCTEST_CHECK(bg->onClick != nullptr);
    DOCTEST_CHECK(bg->onContextMenu != nullptr);
    DOCTEST_CHECK(bg->onPress != nullptr);
    DOCTEST_CHECK(bg->onDrag != nullptr);
    DOCTEST_CHECK(bg->onRelease != nullptr);

    mod->onStop();
    return true;
})

// 设置页主体底板：不存在。
// 设置页按 frost 口径「各模块页面要么靠 clearColor 当底、要么自铺不透明 surface 色」
// 渲染。断言方向**取反**（存在即红）。另有一条反证断言（默认 tab 的卡仍在 →
// 页面确实 compose 过），防整页 compose 早退时 find 恒 nullptr 造成的假绿。
REGISTER_TEST(uiModernSettingsBodyGradientRemoved,
              "uiModern: 设置页无主体底板（settings.body.bg 必须不存在）", {
    const std::filesystem::path dbPath = test_temp::tempPath(
        "devdesk_test_uimodern_settings_grad.db");
    std::error_code ec;
    std::filesystem::remove(dbPath, ec);
    auto r = ::core::Database::open(dbPath);
    DOCTEST_REQUIRE(r.isOk());
    auto db = std::make_unique<::core::Database>(std::move(r.value()));
    DOCTEST_REQUIRE(db->migrate().isOk());
    ::core::registerAppDatabase(&db->db());
    {
        auto mod = test_support::startModule(create_settings_module);
        eui::Ui ui;
        eui::Screen screen{1600.0f, 1000.0f};
        ui.begin("grad_settings");
        mod->compose(ui, screen);
        ui.end();
        DOCTEST_CHECK(ui.find("settings.body.bg") == nullptr);
        DOCTEST_CHECK(ui.find("settings.body.gradient") == nullptr);
        // 反证（防假绿）：默认 tab 的卡仍在 → 页面确实 compose 过
        DOCTEST_CHECK(ui.find("settings.card.appearance") != nullptr);
        mod->onStop();
    }
    ::core::registerAppDatabase(nullptr);
    std::filesystem::remove(dbPath, ec);
    return true;
})

REGISTER_TEST(uiModernMdPreviewGradient,
              "uiModern: md 预览区垫底渐变（Ctrl+Shift+P 双栏）", {
    // md 预览区垫底（Ctrl+Shift+P ×2 → 双栏，同 theme_hierarchy）
    {
        test_support::MdHeadlessEnv env("devdesk_test_ui_m3_", "mdgrad", "m3.db");
        {
            std::ofstream ofs(env.dir / "g.md", std::ios::binary);
            ofs << "# 渐变\n";
        }
        auto mod = test_support::startModule(create_markdown_module);
        eui::KeyEvent p = test_support::pressShortcut(eui::InputKey::P, /*shift=*/true);
        DOCTEST_CHECK(mod->onKeyEvent(p));  // → 实时
        DOCTEST_CHECK(mod->onKeyEvent(p));  // → 双栏
        eui::Ui ui;
        eui::Screen screen{1600.0f, 1000.0f};
        ui.begin("grad_md");
        mod->compose(ui, screen);
        ui.end();
        DOCTEST_REQUIRE_FIND(bg, ui.find("md.preview.shell"));
        // W8：渐变已移除（§8 #4 禁大面积渐变）；池128 单层壳为 flat glassFill。
        DOCTEST_CHECK(!bg->gradient.enabled);
        mod->onStop();
    }
    return true;
})

// about 页布局：内容区加宽 / 顶部留白 / 删 hero 重复三行 / 卡片上下堆叠 /
// footer 贴页面底部。只钉可客观断言的部分；观感留人工确认。页面宽 = 窗口宽 −
// 侧边栏（app_sidebar.cpp pageContentWidth，展开 208）。最小窗尺寸不手写：由
// core::window_layout::minWindowSizeForWorkArea 推导（设计值换档后手写屏高
// 不再代表任何真实档，恒经同一函数取值）。
namespace {
// 与 main.cpp 同一条决策链的最小窗尺寸（macOS 档：工作区 1470×833 点、
// windowScaleForPoint 恒 1.0、外框 {0,28}）→ {1000, 640}（设计 640 ≤ 工作区可用
// 805，不钳；UAT3 D-R3-2 起两平台有效下限 = 设计下限）。显式传参
// 而非取本机实时工作区：测试要确定性，且这一档正是「用户机器上最小窗能缩到多大」的真实值。
core::window_layout::WindowSize minWindowForMacWorkArea() {
    return core::window_layout::minWindowSizeForWorkArea(
        core::window_layout::InitialWindowRequest{1600, 1000, 1000, 640},
        core::window_layout::WorkArea{0, 0, 1470, 833}, 1.0f,
        core::window_layout::FrameInsets{0, 28});
}

// 布局帧比较容差：逻辑像素差 ≤0.5 视为相等（布局引擎可能带亚像素误差）
bool nearPx(float a, float b) { return std::abs(a - b) <= 0.5f; }
}  // namespace

REGISTER_TEST(uiAboutLayout,
              "about: 批J 平铺版——页标题+分组直铺页面底（无卡片）/ 分组行几何 / footer / 平铺内容不越界", {
    std::unique_ptr<::core::Module> mod(create_about_module());
    DOCTEST_REQUIRE(mod != nullptr);
    mod->onStart();
    // 与 about_module.cpp 同值镜像（§14 卡片化：页边距 32 / 卡 y 24 / 卡内边距 16 /
    // 标题 32 / 组头 24 / 行 32 / 组间 24；卡宽 min(760, availW)）
    constexpr float kPagePad = 32.0f;   // 水平边距
    constexpr float kCardY = 48.0f;     // 卡顶距（bug147 4d0d6edd：24→48 下移）
    constexpr float kCardPad = 16.0f;   // 卡内边距
    constexpr float kCardMaxW = 880.0f; // 卡宽上限（bug147 4d0d6edd：760→880；min(880, screenW−64)）
    constexpr float kTitleH = 32.0f;
    constexpr float kGroupHdrH = 24.0f;
    constexpr float kGroupGap = 24.0f;
    constexpr float kRowH = 32.0f;
    constexpr int kGroupCount = 3;
    constexpr float kFooterH = 20.0f;
    constexpr float kLabelW = 100.0f;

    eui::Ui ui;
    eui::Screen screen{1600.0f, 1000.0f};
    const float availW = screen.width - 2.0f * kPagePad;
    const float cardW = std::min(kCardMaxW, availW);
    const float cardX = kPagePad + (availW - cardW) * 0.5f;
    // need357：滚动区原点 x = 卡X+16+8（kContentLeftInset），行内 label 绝对定位随滚动区原点
    const float labelX = cardX + kCardPad + 8.0f;
    const float valueX = labelX + kLabelW + 16.0f;
    constexpr float kActionW = 44.0f;   // 行内「打开」文字按钮（池 #646①）
    // need357：模块内容左内缩 kContentLeftInset=8 → innerW = 卡宽−32−8（标题与分隔线同宽）
    const float innerW = cardW - 2.0f * kCardPad - 8.0f;
    test_support::composePage(mod, ui, screen, "about_layout");
    // 内核行仅 Darwin 构建（Windows 有意不建）。compose 用原始 vector 下标编 sid、
    // 空值行 continue 不建元素 → Windows 组1 sid 集 = {1.0,1.1,1.2,1.4}（1.3 空洞，
    // C++ 行保持 1.4）；1.3 只有内核行会用，是平台探测键。
    const bool hasKernelRow = ui.find("about.info.label.1.3") != nullptr;
    const int gRowCount[kGroupCount] = {3, hasKernelRow ? 5 : 4, 2};
    const int kRowCount = gRowCount[0] + gRowCount[1] + gRowCount[2];

    // 卡内内容高（标题+组间距+三组，组间 24）：Darwin 10 行=528 → 卡高 560；
    // Windows 9 行少一行 kRowH，卡高语义带断言仍须容纳。
    const float contentH = kTitleH + kGroupGap + (kGroupCount - 1) * kGroupGap +
                           kGroupCount * kGroupHdrH + kRowCount * kRowH;
    const float kCardH = contentH + 2.0f * kCardPad;

    // 卡内滚动区原点 = 卡Y+16+标题32+组间距24；组 gi 的组头绝对 y
    const float contentTop = kCardY + kCardPad + kTitleH + kGroupGap;
    auto groupHdrY = [&](int gi) {
        float y = contentTop;
        for (int g = 0; g < gi; ++g)
            y += kGroupGap + kGroupHdrH + gRowCount[g] * kRowH;
        return y;
    };
    const float lastRowBottom = contentTop + kGroupCount * kGroupHdrH +
                                kRowCount * kRowH +
                                (kGroupCount - 1) * kGroupGap;  // 末组后无组间距
    auto px = [](const char* what, const core::dsl::Element* e) {
        return std::string(what) + " 实测 (" +
               std::to_string(e->frame.x) + ", " +
               std::to_string(e->frame.y) + ", " +
               std::to_string(e->frame.width) + "x" +
               std::to_string(e->frame.height) + ")";
    };
    {
        // 卡底板（§14：cardSurface + radiusLarge + borderDefault + 轻阴影；
        // 2026-11-03 拍板更替——批J「去卡片化」翻回容器卡）
        DOCTEST_REQUIRE_FIND(card, ui.find("about.card"));
        DOCTEST_CHECK_MESSAGE(nearPx(card->frame.x, cardX), px("about.card.x", card));
        DOCTEST_CHECK_MESSAGE(nearPx(card->frame.y, kCardY), px("about.card.y", card));
        DOCTEST_CHECK_MESSAGE(nearPx(card->frame.width, cardW),
                              px("about.card.w", card));
        // 卡高随内容行数自适应，行高依赖字体度量（mac=560、win FreeType=496 实测）——
        // 精确钉 mac 值必在 Windows 红。改语义带：够放内容（≥400）且不超
        // 探测行数推得的卡高上限（Darwin 560 / Windows 528）。
        DOCTEST_CHECK_MESSAGE(card->frame.height >= 400.0f && card->frame.height <= kCardH + 0.5f,
                              px("about.card.h(语义带 400..kCardH)", card));
    }
    {
        // 页标题（卡内 y = 卡Y+16 → 标题整体由 0 下移至 40）
        DOCTEST_REQUIRE_FIND(title, ui.find("about.title"));
        // need357：模块 kContentLeftInset=8（左边距档）→ 标题 x = 卡X+卡内距+8
        DOCTEST_CHECK_MESSAGE(nearPx(title->frame.x, cardX + kCardPad + 8.0f),
                              px("about.title.x", title));
        DOCTEST_CHECK_MESSAGE(nearPx(title->frame.y, kCardY + kCardPad),
                              px("about.title.y", title));
        DOCTEST_CHECK_MESSAGE(nearPx(title->frame.width, innerW),
                              px("about.title.w", title));
        DOCTEST_CHECK(title->text == "关于");
    }
    {
        // Logo 时代残留仍不存在（about.card 现为卡底板本体，子件不复活）
        DOCTEST_CHECK(ui.find("about.card.icon") == nullptr);
        DOCTEST_CHECK(ui.find("about.card.title") == nullptr);
    }
    {
        // 组1 的 sid 按原始下标枚举（Windows 跳过 1.3 空洞），slot 是实际渲染槽位：
        // Windows 的 1.4（C++ 标准）坐 slot 3，rowY 必须用 slot 而非原始下标。
        for (int gi = 0; gi < kGroupCount; ++gi) {
            const int rawCount = gi == 1 ? 5 : gRowCount[gi];
            int slot = 0;
            for (int i = 0; i < rawCount; ++i) {
                if (gi == 1 && i == 3 && !hasKernelRow) continue;
                const std::string sid = std::to_string(gi) + "." + std::to_string(i);
                const auto* label = ui.find("about.info.label." + sid);
                const auto* value = ui.find("about.info.value." + sid);
                DOCTEST_REQUIRE(label != nullptr);
                DOCTEST_REQUIRE(value != nullptr);
                const float rowY = groupHdrY(gi) + kGroupHdrH + slot * kRowH;
                ++slot;
                DOCTEST_CHECK_MESSAGE(nearPx(label->frame.x, labelX),
                                      px(("about.info.label." + sid).c_str(), label));
                DOCTEST_CHECK_MESSAGE(nearPx(label->frame.y, rowY),
                                      px(("about.info.label." + sid).c_str(), label));
                DOCTEST_CHECK_MESSAGE(nearPx(value->frame.x, valueX),
                                      px(("about.info.value." + sid).c_str(), value));
                DOCTEST_CHECK_MESSAGE(nearPx(value->frame.y, rowY),
                                      px(("about.info.value." + sid).c_str(), value));
            }
            if (gi > 0) {
                DOCTEST_REQUIRE_FIND(div, ui.find("about.info.divider." + std::to_string(gi)));
                DOCTEST_CHECK_MESSAGE(nearPx(div->frame.y, groupHdrY(gi) - kGroupGap * 0.5f - 0.5f),
                                      px(("about.info.divider." + std::to_string(gi)).c_str(), div));
                DOCTEST_CHECK_MESSAGE(nearPx(div->frame.width, innerW),
                                      px(("about.info.divider." + std::to_string(gi)).c_str(), div));
            }
        }
        // 会红性：内核行只许 Darwin 建。Windows 误建（value 非空）→ 1.3 出现且
        // 文本为「内核」→ 本断言红；Darwin 漏建 → 循环里 1.3 的 REQUIRE 红。
        if (const auto* kernelLabel = ui.find("about.info.label.1.3")) {
            DOCTEST_CHECK_MESSAGE(kernelLabel->text == "内核" && hasKernelRow,
                                  "1.3 槽位只许是 Darwin 内核行");
        }
        // 扁平旧 id 不得回潮（批B 前的跨组覆盖载体）
        DOCTEST_CHECK(ui.find("about.info.label.0") == nullptr);
        DOCTEST_CHECK(ui.find("about.info.value.0") == nullptr);
        // 复制体系与外链已彻底删除：图标 / 命中区 / 链接热区一律不得出现
        DOCTEST_CHECK(ui.find("about.info.copy.0.0") == nullptr);
        DOCTEST_CHECK(ui.find("about.info.hit.0.0") == nullptr);
        DOCTEST_CHECK(ui.find("about.info.link.2.0") == nullptr);
        DOCTEST_CHECK(ui.find("about.toast") == nullptr);
    }
    {
        DOCTEST_REQUIRE_FIND(footer, ui.find("about.footer"));
        DOCTEST_CHECK_MESSAGE(nearPx(footer->frame.y, screen.height - kPagePad - kFooterH),
                              px("about.footer", footer));
        DOCTEST_CHECK_MESSAGE(
            nearPx(footer->frame.y + footer->frame.height, screen.height - kPagePad),
            px("about.footer", footer));
        DOCTEST_CHECK(lastRowBottom <= footer->frame.y);  // 顶格后内容仍不叠 footer
    }
    {
        // 最小窗：卡高 528 仍不撞页脚（footerY=588、卡底 48+528=576，余 12）
        // 内容不出卡不出屏
        const core::window_layout::WindowSize minWin = minWindowForMacWorkArea();
        eui::Ui mini;
        eui::Screen minScreen{minWin.width - 208.0f,
                              static_cast<float>(minWin.height)};
        test_support::composePage(mod, mini, minScreen, "about_layout_min");
        const auto* title = mini.find("about.title");
        const auto* footer = mini.find("about.footer");
        const auto* lastValue = mini.find("about.info.value.2.1");
        DOCTEST_REQUIRE(title != nullptr);
        DOCTEST_REQUIRE(footer != nullptr);
        DOCTEST_REQUIRE(lastValue != nullptr);
        DOCTEST_CHECK(title->frame.x >= kPagePad + kCardPad - 0.5f);
        DOCTEST_CHECK_MESSAGE(nearPx(lastValue->frame.y + lastValue->frame.height, lastRowBottom),
                              px("about.min.lastRow", lastValue));
        DOCTEST_CHECK(lastRowBottom <= footer->frame.y);  // 内容不叠 footer
        DOCTEST_CHECK(nearPx(footer->frame.y + footer->frame.height,
                             minScreen.height - kPagePad));
    }
    {
        // 窄窗 712 < 卡宽上限 880+64 → 卡退化满宽 min(880, 648)=648，列随卡内缩
        eui::Ui narrow;
        eui::Screen narrowScreen{712.0f, 800.0f};
        test_support::composePage(mod, narrow, narrowScreen, "about_layout_narrow");
        const auto* v = narrow.find("about.info.value.2.1");
        const auto* link = narrow.find("about.info.link.2.0");  // 已删除：必须为空
        DOCTEST_REQUIRE(v != nullptr);
        DOCTEST_CHECK(link == nullptr);
        const float narrowAvail = narrowScreen.width - 2.0f * kPagePad;
        const float narrowCardW = std::min(kCardMaxW, narrowAvail);
        DOCTEST_CHECK_MESSAGE(
            nearPx(v->frame.width,
                   narrowCardW - 2.0f * kCardPad - 8.0f - kLabelW - 16.0f -
                       kActionW),  // need357：内容左内缩 8；池 #646①：值列扣掉「打开」
            px("about.narrow.value", v));
        DOCTEST_CHECK(v->frame.x + v->frame.width <= narrowScreen.width);
    }
    mod->onStop();
    return true;
})

// W10：渐变光晕已移除——反证断言（光斑/扫带/ring 全部 nullptr + bg 无 onTimer）
REGISTER_TEST(uiAboutGlow,
              "about: W10 光晕移除反证—glow/sweep/ring 元素不存在 + bg 无 onTimer/onMove", {
    std::unique_ptr<::core::Module> mod(create_about_module());
    DOCTEST_REQUIRE(mod != nullptr);
    mod->onStart();
    eui::Ui ui;
    eui::Screen screen{1392.0f, 1000.0f};
    test_support::composePage(mod, ui, screen, "about_glow_removed");

    // 反证①：光斑元素全部不存在（6 光斑 × 3 层 = 18 个）
    for (int i = 0; i < 6; ++i) {
        for (int k = 0; k < 3; ++k) {
            DOCTEST_CHECK(ui.find("about.glow." + std::to_string(i) + "." +
                                  std::to_string(k)) == nullptr);
        }
    }
    // 反证②：扫带元素不存在（2 半）
    for (int half = 0; half < 2; ++half) {
        DOCTEST_CHECK(ui.find("about.sweep." + std::to_string(half)) == nullptr);
    }
    // 反证③：浮环不存在
    DOCTEST_CHECK(ui.find("about.ring.0") == nullptr);

    // 反证④（批K）：about.bg 自铺底已拆（统一不自铺底），onTimer/onMove 断言随之作废
    DOCTEST_CHECK(ui.find("about.bg") == nullptr);

    // 反证⑤：about.anim state 不存在（about_anim.h 已清空为空壳）

    // 反证⑥⑦（批K）：about 页不再自铺底色（UAT2 磨砂时代遗留已拆）——与其他页
    // 统一走主窗 clearColor，about.bg 元素不得存在，渐变载体随之消失

    mod->onStop();
    return true;
})

// 批K（2026-10-25 用户拍板「背景色的动态不协调」）：about 页与其他页统一——
// 不自铺底色（home/markdown 同规注释：页面底色 = 主窗口 clearColor，半透/磨砂档
// 由窗口合成透出）。UAT2 的页底 alpha 随档位动态行为随自铺底一并拆除，本用例
// 反向锁「不得回潮」。
REGISTER_TEST(uiAboutPageBgEffectAlpha,
              "about: 页面不自铺底色（与其他页统一走主窗 clearColor，UAT2 自铺 alpha 已拆）", {
    std::unique_ptr<::core::Module> mod(create_about_module());
    DOCTEST_REQUIRE(mod != nullptr);
    mod->onStart();
    // 两个效果档位下都不许出现自铺底
    for (const char* tier : {"frosted", "off"}) {
        core::window_effect_state::setCurrent(tier);
        eui::Ui ui;
        eui::Screen screen{1392.0f, 1000.0f};
        ui.begin(std::string("about_no_bg_") + tier);
        mod->compose(ui, screen);
        ui.end();
        DOCTEST_CHECK_MESSAGE(ui.find("about.bg") == nullptr,
                              std::string("about.bg 自铺底在档位 ") + tier +
                                  " 下不得存在（统一不自铺底）");
    }
    core::window_effect_state::setCurrent("off");  // 尾档复位不污染后续用例
    mod->onStop();
    return true;
})

// ---- UAT6：关于页构建时间行标准格式（`年-月-日 时:分:秒@设备名@系统`）----
// 纯函数单测（extern 声明，定义在 about_module.cpp，外部链接无头文件）：
// 防「__DATE__ 原样上屏」（"Oct 21 2026 09:32:11" 不是用户可读格式）与
// 「日域双空格/系统归并错档」两类解析事故。
namespace module::about {
std::string formatBuildStamp(const std::string& date, const std::string& time);
std::string normalizeBuildSystemLabel(const std::string& raw);
int darwinMajorToMacOs(const std::string& kernel);
std::string darwinKernelVersion(const std::string& raw);
}  // namespace module::about

REGISTER_TEST(uiAboutBuildStampFormat,
              "about: UAT6 构建行标准格式——__DATE__/__TIME__ 解析重组 + 系统归并", {
    using module::about::formatBuildStamp;
    using module::about::normalizeBuildSystemLabel;
    using module::about::darwinMajorToMacOs;
    using module::about::darwinKernelVersion;
    // 常规日（日 ≥10）：Oct 21 2026 → 2026-10-21
    DOCTEST_CHECK_EQ(formatBuildStamp("Oct 21 2026", "09:32:11"),
                     std::string("2026-10-21 09:32:11"));
    // 单数字日（__DATE__ 日域双空格填充）："Oct  3 2026" → 2026-10-03
    DOCTEST_CHECK_EQ(formatBuildStamp("Oct  3 2026", "00:01:09"),
                     std::string("2026-10-03 00:01:09"));
    // 12 个月抽 3 验月名映射边界（1 月/12 月/跨年位不动）
    DOCTEST_CHECK_EQ(formatBuildStamp("Jan  1 2031", "23:59:59"),
                     std::string("2031-01-01 23:59:59"));
    DOCTEST_CHECK_EQ(formatBuildStamp("Dec 31 2026", "13:45:00"),
                     std::string("2026-12-31 13:45:00"));
    // 解析失败不造数据：坏月名/坏时间原样回传
    DOCTEST_CHECK_EQ(formatBuildStamp("Foo 21 2026", "09:32:11"),
                     std::string("Foo 21 2026 09:32:11"));
    DOCTEST_CHECK_EQ(formatBuildStamp("Oct 21 2026", "9:32"),
                     std::string("Oct 21 2026 9:32"));
    // 系统归并：Windows build ≥22000 → 11（本机 26200 实况），<22000 → 10
    DOCTEST_CHECK_EQ(normalizeBuildSystemLabel("Windows 10.0.26200"),
                     std::string("Windows 11"));
    DOCTEST_CHECK_EQ(normalizeBuildSystemLabel("Windows 10.0.19045"),
                     std::string("Windows 10"));
    DOCTEST_CHECK_EQ(normalizeBuildSystemLabel("Windows"),
                     std::string("Windows"));
    // Darwin → macOS 市场版本：20-24 走「+1」年代档，25 起 Apple 同值命名
    //（Darwin 27 = macOS 27）；内核号另起 darwinKernelVersion 单行展示（池 #646③）。
    DOCTEST_CHECK_EQ(normalizeBuildSystemLabel("Darwin 24.5.0"),
                     std::string("macOS 15"));
    DOCTEST_CHECK_EQ(normalizeBuildSystemLabel("Darwin 27.2.0"),
                     std::string("macOS 27"));
    DOCTEST_CHECK_EQ(normalizeBuildSystemLabel("Darwin 25.0.0"),
                     std::string("macOS 26"));
    DOCTEST_CHECK_EQ(normalizeBuildSystemLabel("Darwin 26.1.0"),
                     std::string("macOS 26"));
    DOCTEST_CHECK_EQ(normalizeBuildSystemLabel("Linux 6.8.0"),
                     std::string("Linux 6.8.0"));
    DOCTEST_CHECK_EQ(darwinMajorToMacOs("24.5.0"), 15);
    DOCTEST_CHECK_EQ(darwinMajorToMacOs("20.6.0"), 11);
    DOCTEST_CHECK_EQ(darwinMajorToMacOs("25.0.0"), 26);
    DOCTEST_CHECK_EQ(darwinMajorToMacOs("27.2.0"), 27);
    DOCTEST_CHECK_EQ(darwinMajorToMacOs("10.15.7"), 0);  // 10.x 无市场版本
    DOCTEST_CHECK_EQ(darwinKernelVersion("Darwin 27.2.0"),
                     std::string("Darwin 27.2.0"));
    DOCTEST_CHECK(darwinKernelVersion("Windows 10.0.26200").empty());
    return true;
})

REGISTER_TEST(uiAboutBuildLineUiFormat,
              "about: S3.8 分组批B修复后 value.1.3 = C++ 标准行 + 构建时间行存活（ID 组维度验证）", {
    // S3.8 三组：版本信息 3 行 / 构建信息 4 行（构建时间/编译器/平台/C++ 标准）/
    // 许可与致谢 2 行；Darwin 构建多一行「内核」（池 #646③），行号按平台移位。
    // 批B 修复前：构建时间行因跨组 id 重复被许可组覆盖（该 bug 已修，本用例锁定修复行为）。
    std::unique_ptr<::core::Module> mod(create_about_module());
    DOCTEST_REQUIRE(mod != nullptr);
    mod->onStart();
    eui::Ui ui;
    eui::Screen screen{1392.0f, 1000.0f};
    ui.begin("about_cpp_line_fmt");
    mod->compose(ui, screen);
    ui.end();
    DOCTEST_REQUIRE_FIND(buildTime, ui.find("about.info.value.1.0")); // 构建信息组行0 = 构建时间 // 批B 前此行被覆盖不可查
    const bool darwin = ui.find("about.info.value.1.4") != nullptr;
    DOCTEST_REQUIRE_FIND(cppValue, ui.find(darwin ? "about.info.value.1.4"
                                                  : "about.info.value.1.3"));
    const std::string& s = cppValue->text;
    DOCTEST_CHECK_MESSAGE(s.rfind("C++", 0) == 0,
                          "C++ 标准行应以 C++ 开头，实测: " + s);
    DOCTEST_CHECK_MESSAGE(s.size() >= 5 && s.size() <= 6,
                          "C++ 标准应为 C++NN 格式（5-6 字符），实测: " + s);
    mod->onStop();
    return true;
})
