// EUI-NEO 组件层缺陷回归（vendor 目录，改一处全站受益）：
//   bug#606：右键菜单 autoWidth 面板宽按「文本实宽 + 尾部预留」反算，最宽一级项
//            不再被省略号截断（原口径少算预留 → 级联项截断）。
//   bug#618：input缺省 placeholder 改为空串（根因），schedule×3 + notepad×1
//            补业务占位文案；无头 compose 断言无框架演示文案泄漏。
//   bug#630：页面级弹窗遮罩只盖内容区（不盖侧栏）——dialog 提升到窗口级，
//            遮罩覆盖全窗；裸 Ui 未注入窗口尺幅时保持旧页面级几何。
#include "doctest.h"
#include "frame_env.h"
#include "core/dsl_runtime.h"
#include "core/input/input_state.h"
#include "core/render/text.h"
#include "core/schedule_rule.h"
#include "core/theme.h"
#include "core/time.h"
#include "module_notepad/notepad_module.h"
#include "module_notepad/notepad_session.h"
#include "module_schedule/schedule_ui_edit.h"

#include <components/contextmenu.h>
#include <components/dialog.h>
#include <components/input.h>
#include <components/toast.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <functional>
#include <vector>

namespace {

bool floatNear(float a, float b) { return std::fabs(a - b) < 0.01f; }

// 递归收集整棵 Ui 树文本（断言无框架演示文案泄漏）。
void collectTexts(const core::dsl::Element* el, std::vector<std::string>& out) {
    if (el == nullptr) return;
    if (!el->text.empty()) out.push_back(el->text);
    for (const auto& child : el->children) collectTexts(child.get(), out);
}

bool treeHasText(const eui::Ui& ui, const std::string& needle) {
    std::vector<std::string> texts;
    for (const auto& root : ui.roots()) collectTexts(root.get(), texts);
    for (const std::string& t : texts) {
        if (t.find(needle) != std::string::npos) return true;
    }
    return false;
}

core::schedule::FireContext makeCtx() {
    core::schedule::FireContext ctx;
    ctx.nowUnix = 1790000000;  // 2026-09 量级，仅驱动预览迭代，不参与断言
    core::time::localTime(static_cast<std::time_t>(ctx.nowUnix), &ctx.localNow);
    ctx.lastEvalAt = ctx.nowUnix;
    return ctx;
}

}  // namespace

// bug#606：autoWidth 面板宽 = 双侧 inset + 最宽项（文本实宽 + 该项尾部预留）。
// 断言面板宽与 label 盒宽同时成立——label 盒宽 ≥ 文本实宽即视觉不截断。
REGISTER_TEST(eui_contextmenu_no_truncate,
              "eui: 右键菜单 autoWidth 最宽一级项不截断（bug#606）", {
    const auto tokens = components::theme::dark();
    const float option = tokens.metrics.typography.option;
    const float inset = tokens.metrics.spacing.small;
    const float reserveCascade = tokens.metrics.control.control;
    const float reserveLeaf = tokens.metrics.spacing.panel;

    std::vector<components::ContextMenuItem> children;
    children.emplace_back("1 行");
    children.emplace_back("2 行");
    std::vector<components::ContextMenuItem> items;
    items.emplace_back("插入表格", std::move(children));  // 级联项 = 最宽
    items.emplace_back("删除笔记");                        // 叶子同宽

    test_support::HeadlessFrame hf("eui_ctx_no_trunc");
    hf.frame([&](eui::Ui& ui) {
        components::contextMenu(ui, "eui.ctx")
            .open(true)
            .screen(1600.0f, 1000.0f)
            .position(100.0f, 100.0f)
            .autoWidth()
            .items(std::move(items))
            .theme(tokens)
            .build();
    });

    const float cascadeTextW = core::TextPrimitive::measureTextWidth("插入表格", {}, option);
    const float leafTextW = core::TextPrimitive::measureTextWidth("删除笔记", {}, option);
    const float expectPanel = inset * 2.0f +
        std::max(cascadeTextW + reserveCascade, leafTextW + reserveLeaf);

    DOCTEST_REQUIRE_FIND(panel, hf.ui->find("eui.ctx.level.0"));
    DOCTEST_CHECK_MESSAGE(floatNear(panel->frame.width, expectPanel),
                          "面板宽应按最宽项文本实宽+尾部预留反算");
    DOCTEST_REQUIRE_FIND(cascadeLabel, hf.ui->find("eui.ctx.level.0.label.0"));
    DOCTEST_REQUIRE_FIND(leafLabel, hf.ui->find("eui.ctx.level.0.label.1"));
    DOCTEST_CHECK_MESSAGE(cascadeLabel->frame.width >= cascadeTextW - 0.01f,
                          "级联项 label 盒宽不得小于文本实宽");
    DOCTEST_CHECK_MESSAGE(leafLabel->frame.width >= leafTextW - 0.01f,
                          "叶子项 label 盒宽不得小于文本实宽");
    DOCTEST_CHECK_EQ(cascadeLabel->text, std::string("插入表格"));
    DOCTEST_CHECK_EQ(leafLabel->text, std::string("删除笔记"));
    return true;
})

// bug#618：缺省 placeholder 为空（根因）+ 4 处业务占位文案在场、全站树无泄漏。
REGISTER_TEST(eui_input_placeholder_default,
              "eui: input 缺省 placeholder 为空且 schedule/notepad 四处占位文案在场（bug#618）", {
    // ① 未显式设 placeholder 的 input：空态渲染空串，不再泄漏框架演示文案
    {
        eui::Ui ui;
        ui.begin("eui_ph_default");
        components::input(ui, "probe.input").value("").build();
        ui.end();
        DOCTEST_REQUIRE_FIND(txt, ui.find("probe.input.text"));
        DOCTEST_CHECK_EQ(txt->text, std::string());
        DOCTEST_CHECK_FALSE(treeHasText(ui, "Hello EUI-NEO"));
    }

    const auto& t = core::theme::current();
    const eui::Screen screen{1280.0f, 800.0f};
    const auto ctx = makeCtx();

    // ② schedule 仅提醒：提醒标题 + 提醒内容
    {
        eui::Ui ui;
        ui.begin("eui_ph_sched_remind");
        module::schedule::ui::EditDialogState st;
        st.open = true;
        st.form.actionKind = "remind";
        module::schedule::ui::EditDialogHost host;
        module::schedule::ui::drawEditDialog(ui, screen, t, st, host, ctx);
        ui.end();
        DOCTEST_REQUIRE_FIND(title, ui.find("schedule.edit.action.title.text"));
        DOCTEST_REQUIRE_FIND(body, ui.find("schedule.edit.action.body.text"));
        DOCTEST_CHECK_EQ(title->text, std::string("留空则用规则名"));
        DOCTEST_CHECK_EQ(body->text, std::string("如 该开周会了"));
        DOCTEST_CHECK_FALSE(treeHasText(ui, "Hello EUI-NEO"));
    }

    // ③ schedule 闹钟：提示文本
    {
        eui::Ui ui;
        ui.begin("eui_ph_sched_alarm");
        module::schedule::ui::EditDialogState st;
        st.open = true;
        st.form.actionKind = "alarm";
        module::schedule::ui::EditDialogHost host;
        module::schedule::ui::drawEditDialog(ui, screen, t, st, host, ctx);
        ui.end();
        DOCTEST_REQUIRE_FIND(txt, ui.find("schedule.edit.action.alarm.body.text"));
        DOCTEST_CHECK_EQ(txt->text, std::string("留空则显示「到点提醒：规则名」"));
        DOCTEST_CHECK_FALSE(treeHasText(ui, "Hello EUI-NEO"));
    }

    // ④ notepad 编辑器
    {
        module::notepad::NotepadSession s;
        s.path = "/tmp/eui_placeholder_probe.txt";
        s.normKey = s.path;
        s.title = "eui_placeholder_probe.txt";
        s.pageId = "notepad.1";
        s.editText.clear();
        s.loadText.clear();
        eui::Ui ui;
        ui.begin("eui_ph_notepad");
        module::notepad::notepadComposeSession(s, ui, screen);
        ui.end();
        DOCTEST_REQUIRE_FIND(txt, ui.find(std::string(module::notepad::kNotepadEditorInputId) + ".text"));
        DOCTEST_CHECK_EQ(txt->text, std::string("开始记录…"));
        DOCTEST_CHECK_FALSE(treeHasText(ui, "Hello EUI-NEO"));
    }
    return true;
})

// bug#630：页面级弹窗遮罩只盖内容区、不盖侧栏。根因 = dialog 在 app.page
//（页面 stack，clip）内 compose，backdrop 尺寸 = pageScreen；页面区之外的
//侧栏/标题条永远压不暗。修法 = dialog 用 Ui 携带的窗口尺幅把遮罩与外框提升到
//窗口根（逃逸 app.page clip），遮罩覆盖全窗 [0,0,windowW,windowH]，面板仍在
//页面区居中（外框锚窗口原点 + 面板坐标补 origin）。
//
// 断言用真实链路：Runtime::compose 以窗口尺幅 1200x800 组合 → app 层页面区
// 1000x760 起于 (侧栏 200, 标题条 40) → 页面内 dialog 的 backdrop 必须覆盖
// 全窗。这同时钉住「窗口尺幅由 Runtime 注入」这条契约：若注入退化成页面
// 尺幅，originX 归零、backdrop 只剩 [200,1200]，本用例红。
REGISTER_TEST(eui_dialog_backdrop_window_level,
              "eui: 弹窗遮罩覆盖全窗含侧栏（窗口级 backdrop，bug#630）", {
    core::dsl::Runtime rt;
    eui::Ui* composed = nullptr;
    float seenScreenW = -1.0f;
    float seenWindowW = -1.0f;
    float seenWindowH = -1.0f;
    rt.compose("bug630win", 1200.0f, 800.0f, 1.0f,
               [&](eui::Ui& ui, const eui::Screen& screen) {
                   composed = &ui;
                   seenScreenW = screen.width;
                   seenWindowW = ui.windowScreen().width;
                   seenWindowH = ui.windowScreen().height;
                   ui.row("app.root")
                       .position(0.0f, 40.0f)
                       .size(1200.0f, 760.0f)
                       .content([&] {
                           ui.rect("app.sidebar").size(200.0f, 760.0f).build();
                           ui.stack("app.page")
                               .size(1000.0f, 760.0f)
                               .clip()
                               .content([&] {
                                   components::dialog(ui, "dlg")
                                       .open(true)
                                       .screen(1000.0f, 760.0f)
                                       .size(400.0f, 220.0f)
                                       .build();
                               })
                               .build();
                       })
                       .build();
               });
    DOCTEST_REQUIRE(composed != nullptr);
    DOCTEST_CHECK(floatNear(seenScreenW, 1200.0f));
    DOCTEST_CHECK(floatNear(seenWindowW, 1200.0f));
    DOCTEST_CHECK(floatNear(seenWindowH, 800.0f));

    // 页面态：app.root + 逃逸到窗口根的弹窗外框（不再挂在 app.page 下）
    DOCTEST_CHECK_EQ(composed->roots().size(), std::size_t{2});
    DOCTEST_REQUIRE_FIND(page, composed->find("app.page"));
    DOCTEST_CHECK(page->children.empty());

    DOCTEST_REQUIRE_FIND(backdrop, composed->find("dlg.backdrop"));
    DOCTEST_CHECK_MESSAGE(floatNear(backdrop->frame.x, 0.0f),
                          "遮罩左缘必须到窗口 x=0（盖住侧栏）");
    DOCTEST_CHECK_MESSAGE(floatNear(backdrop->frame.width, 1200.0f),
                          "遮罩宽必须等于窗口宽");
    DOCTEST_CHECK_MESSAGE(floatNear(backdrop->frame.y, 0.0f),
                          "遮罩上缘到窗口 y=0（标题条一并压暗）");
    DOCTEST_CHECK(floatNear(backdrop->frame.height, 800.0f));

    // 面板位置不变（页面区居中）：坐标已补 origin（outerX=0 → x=200+300）
    DOCTEST_REQUIRE_FIND(panel, composed->find("dlg.panel"));
    DOCTEST_CHECK(floatNear(panel->frame.x, 500.0f));
    DOCTEST_CHECK(floatNear(panel->frame.y, 310.0f));

    // 焦点/层级语义随外框一起搬到窗口根：modal 仍是顶层焦点域
    const auto& roots = composed->roots();
    DOCTEST_CHECK_EQ(roots.back()->id, std::string("bug630win.dlg"));
    DOCTEST_CHECK(roots.back()->focusScope);
    DOCTEST_CHECK_EQ(roots.back()->zIndex, 1000);

    // 点侧栏区域（x=100 < 侧栏 200）先命中遮罩 → 点外部关闭模态
    DOCTEST_CHECK_EQ(rt.hitTestInteractiveAt(100.0, 400.0, 1.0f),
                     std::string("bug630win.dlg.backdrop"));
    DOCTEST_CHECK_EQ(rt.hitTestInteractiveAt(700.0, 700.0, 1.0f),
                     std::string("bug630win.dlg.backdrop"));
    return true;
})

// bug#646④：点击聚焦不清选区。事件序 = 本帧 setFocusedId（先跑 onFocus 写全选）
// → updateElementTree 分发 onPress（旧实现无条件 clearSelection 冲掉全选）。
// 断言真实 Runtime 链路：点击未聚焦输入框后 InputState 选区仍是全选。
REGISTER_TEST(eui_input_click_focus_keeps_selection,
              "eui: 点击聚焦输入框不清选区（点击已聚焦框内才清，bug#646④）", {
    core::dsl::Runtime rt;
    rt.compose("clickfocus", 800.0f, 400.0f, 1.0f, [&](eui::Ui& ui, const eui::Screen&) {
        components::input(ui, "probe.input")
            .position(100.0f, 100.0f)
            .size(200.0f, 40.0f)
            .value("8931")
            .onFocus([&ui](bool focused) {
                if (focused) {
                    auto& st = ui.state<components::input_detail::InputModel::InputState>(
                        "clickfocus.probe.input");
                    st.selectionStart = 0;
                    st.selectionEnd = static_cast<int>(st.text.size());
                    st.cursor = st.selectionEnd;
                }
            })
            .build();
    });
    // 真实点击（press + release 同一帧）：setFocusedId 先于 onPress
    core::queuePointerButton(nullptr, 200.0, 120.0, core::PointerButton::Left,
                             core::PointerAction::Press, {});
    core::queuePointerButton(nullptr, 200.0, 120.0, core::PointerButton::Left,
                             core::PointerAction::Release, {});
    rt.update(nullptr, 1.0f / 60.0f, 1.0f, 1.0f);
    rt.compose("clickfocus_after", 800.0f, 400.0f, 1.0f,
               [&](eui::Ui& ui, const eui::Screen&) {
                   components::input(ui, "probe.input")
                       .position(100.0f, 100.0f)
                       .size(200.0f, 40.0f)
                       .value("8931")
                       .build();
                   auto& st = ui.state<components::input_detail::InputModel::InputState>(
                       "clickfocus_after.probe.input");
                   const bool selected =
                       st.selectionStart == 0 &&
                       st.selectionEnd == static_cast<int>(st.text.size());
                   DOCTEST_CHECK_MESSAGE(selected,
                                         "点击聚焦后选区被清（selection=" +
                                             std::to_string(st.selectionStart) +
                                             "," +
                                             std::to_string(st.selectionEnd) +
                                             "）");
                   return true;
               });
    return true;
})

// 兼容旧路径：宿主（裸 Ui）没给窗口尺幅 = dialog 保持页面级几何，外框仍挂在
// 页面 stack 里（被页面 clip），backdrop = pageScreen。子窗/自绘页沿用此路径。
REGISTER_TEST(eui_dialog_backdrop_page_level_legacy,
              "eui: 未注入窗口尺幅时弹窗保持页面级几何（旧路径不回归）", {
    eui::Ui ui;
    ui.begin("bug630legacy");
    DOCTEST_CHECK(floatNear(ui.windowScreen().width, 0.0f));
    ui.stack("page")
        .position(200.0f, 40.0f)
        .size(1000.0f, 760.0f)
        .clip()
        .content([&] {
            components::dialog(ui, "dlg")
                .open(true)
                .screen(1000.0f, 760.0f)
                .size(400.0f, 220.0f)
                .build();
        })
        .build();
    ui.end();
    ui.layout(1200.0f, 800.0f);

    DOCTEST_CHECK_EQ(ui.roots().size(), std::size_t{1});
    DOCTEST_REQUIRE_FIND(page, ui.find("page"));
    DOCTEST_CHECK_EQ(page->children.size(), std::size_t{1});

    DOCTEST_REQUIRE_FIND(backdrop, ui.find("dlg.backdrop"));
    DOCTEST_CHECK(floatNear(backdrop->frame.x, 200.0f));
    DOCTEST_CHECK(floatNear(backdrop->frame.width, 1000.0f));
    DOCTEST_CHECK(floatNear(backdrop->frame.y, 40.0f));
    DOCTEST_CHECK(floatNear(backdrop->frame.height, 760.0f));

    DOCTEST_REQUIRE_FIND(panel, ui.find("dlg.panel"));
    DOCTEST_CHECK(floatNear(panel->frame.x, 500.0f));
    DOCTEST_CHECK(floatNear(panel->frame.y, 310.0f));
    return true;
})

// bug#630 P0 共存：页面内含 z1100 页级 toast 时，弹窗根不得被页面根顶下去。
// 根层是堆叠上下文（addElement），页面内高 z 浮层不再外泄成页面根的子树 z
// 上界；toast 自身升根（overlayStack）后与弹窗同层排序：页面根(0) < 弹窗(1000)
// < toast(1100)。命中降序遍历 → 遮罩拦住 toast 下方的页面按钮（不穿透），
// 焦点解析仍落在模态内。若根序翻转（页面根吸收 1100），绘制序会让整棵页面
// 盖在弹窗上、命中先落页面元素，本用例红。
REGISTER_TEST(eui_dialog_overlay_root_order_coexists,
              "eui: 弹窗与页级高 z 浮层共存的根序/命中/焦点（bug#630 P0）", {
    core::dsl::Runtime rt;
    eui::Ui* composed = nullptr;
    rt.compose("bug630co", 1200.0f, 800.0f, 1.0f,
               [&](eui::Ui& ui, const eui::Screen&) {
                   composed = &ui;
                   ui.row("app.root")
                       .position(0.0f, 40.0f)
                       .size(1200.0f, 760.0f)
                       .content([&] {
                           ui.rect("app.sidebar").size(200.0f, 760.0f).build();
                           ui.stack("app.page")
                               .size(1000.0f, 760.0f)
                               .clip()
                               .content([&] {
                                   // 页面按钮：位于 toast 下方，用于穿透断言
                                   ui.rect("app.page.btn")
                                       .position(300.0f, 200.0f)
                                       .size(120.0f, 40.0f)
                                       .onClick([] {})
                                       .build();
                                   components::dialog(ui, "dlg")
                                       .open(true)
                                       .screen(1000.0f, 760.0f)
                                       .size(400.0f, 220.0f)
                                       .build();
                                   components::toast(ui, "page.toast")
                                       .screen(1000.0f, 760.0f)
                                       .visible(true)
                                       .title("提示")
                                       .message("共存用例")
                                       .build();
                               })
                               .build();
                       })
                       .build();
               });
    DOCTEST_REQUIRE(composed != nullptr);

    // 根层堆叠上下文：页面根不外泄子树 z 上界（app.root 上界 = 0）
    DOCTEST_REQUIRE_FIND(appRoot, composed->find("app.root"));
    DOCTEST_CHECK_EQ(appRoot->subtreeMaxZIndex, 0);

    // 根序 = 页面根(0) < 弹窗(1000) < toast(1100)
    const auto& roots = composed->orderedRoots();
    DOCTEST_CHECK_EQ(roots.size(), std::size_t{3});
    DOCTEST_CHECK_EQ(roots[0]->id, std::string("bug630co.app.root"));
    DOCTEST_CHECK_EQ(roots[1]->id, std::string("bug630co.dlg"));
    DOCTEST_CHECK_EQ(roots[2]->id, std::string("bug630co.page.toast"));
    DOCTEST_CHECK(roots[1]->zIndex < roots[2]->zIndex);

    // toast 升根后原点已并入：根 x/y = 页面原点(200,40) + 自身页面内位置（>0）
    DOCTEST_REQUIRE_FIND(toast, composed->find("page.toast"));
    DOCTEST_CHECK(toast->frame.x >= 200.0f);
    DOCTEST_CHECK(toast->frame.y >= 40.0f);

    // 遮罩拦住 toast 下方页面按钮的点击（不穿透到 app.page.btn）
    DOCTEST_CHECK_EQ(rt.hitTestInteractiveAt(700.0, 700.0, 1.0f),
                     std::string("bug630co.dlg.backdrop"));
    // 点页面按钮（页面坐标 300,200 → 窗口 500,240）同样被遮罩拦
    DOCTEST_CHECK_EQ(rt.hitTestInteractiveAt(500.0, 240.0, 1.0f),
                     std::string("bug630co.dlg.backdrop"));

    // 焦点域仍属模态：按框架 synchronizeFocusScope 同口径（orderedRoots 顺序
    // 走查，取最后一个 focusScope）——顶层焦点域必须是弹窗，不是页面内容
    std::vector<std::string> scopes;
    std::function<void(const core::dsl::Element&)> collectScope =
        [&](const core::dsl::Element& e) {
            if (e.focusScope && e.opacity > 0.0f && !e.accessibleHidden) {
                scopes.push_back(e.id);
            }
            for (const core::dsl::Element* child : e.orderedChildren) {
                collectScope(*child);
            }
        };
    for (const core::dsl::Element* root : composed->orderedRoots()) collectScope(*root);
    DOCTEST_CHECK_FALSE(scopes.empty());
    DOCTEST_CHECK_EQ(scopes.back(), std::string("bug630co.dlg"));
    return true;
})

// bug#659：帧泵（onFrame/onTimer）的派发帧此前只由指针/手势事件驱动——纯键盘交互
//（打字/快捷键）不产生指针事件，依赖帧推进的计时逻辑（防抖/倒计时/自动保存/
//toast 计时）在键盘输入后停摆到下一次指针事件。修法是「有输入事件的帧」都派发。
// 本用例钉住真实 Runtime 链路：只注入按键、不注入指针，onFrame 仍被回调且累计到
// 本帧 dt；onTimer 同样在按键帧推进并到点触发。删掉 runtime_lifecycle.h 的按键帧
// 派发分支即红（先红后绿）。
REGISTER_TEST(eui_keyboard_frame_advances_frame_pump,
              "eui: 纯键盘事件帧也派发 onFrame/onTimer 帧泵（bug#659）", {
    core::dsl::Runtime rt;
    int frameCalls = 0;
    float frameDtSum = 0.0f;
    int timerCalls = 0;
    rt.compose("keyframe", 800.0f, 400.0f, 1.0f, [&](eui::Ui& ui, const eui::Screen&) {
        ui.stack("kf.pump")
            .size(1.0f, 1.0f)
            .onFrame([&](float dt) {
                ++frameCalls;
                frameDtSum += dt;
            })
            .onTimer(0.25f, [&] { ++timerCalls; })
            .build();
    });

    // 只注入按键（无指针事件）：Press 帧必须派发 onFrame（本帧 dt 到账）。
    core::KeyEvent key;
    key.key = eui::InputKey::A;
    key.action = eui::KeyAction::Press;
    core::queueKeyInput(nullptr, key);
    rt.update(nullptr, 1.0f / 60.0f, 1.0f, 1.0f);
    DOCTEST_CHECK_MESSAGE(frameCalls >= 1, "按键帧未派发 onFrame");
    DOCTEST_CHECK_MESSAGE(frameDtSum > 0.0f, "按键帧 onFrame 未收到本帧 dt");

    // Release 帧再派发一次：onTimer 累计本帧 dt（0.05s 一帧 × 6 帧 = 0.3s > 0.25s 到点）。
    // 主循环侧有 pending timer 时 animating_ 持续要帧（EUI 既有语义），本用例按真实
    // 节奏逐帧驱动 update——不依赖无输入帧也派发树（那正是旧实现缺失的）。
    key.action = eui::KeyAction::Release;
    core::queueKeyInput(nullptr, key);
    for (int i = 0; i < 6; ++i) {
        core::KeyEvent held;
        held.key = eui::InputKey::B;
        held.action = eui::KeyAction::Repeat;
        core::queueKeyInput(nullptr, held);
        rt.update(nullptr, 0.05f, 1.0f, 1.0f);
    }
    DOCTEST_CHECK_MESSAGE(timerCalls >= 1, "onTimer 在按键帧未推进到点");
    return true;
})


// bug#663：真机反馈「纯键盘交互期真实悬停被清零」。无头实证结论 = 现码不成立：
// consumePointerEvents（input_state.h:421-429）空队列恒补一枚 Move（位置=末知指针点），
// 故每帧都有指针事件、runtime_lifecycle.h 的合成帧分支不可达；只要 PointerState 保持
// inside，纯键盘/文本帧不会清 hover。本用例钉住该不变量：悬停中只注入按键/文本
// （不发新指针事件），hover 必须保持；反证段移出指针后必须变 false。
REGISTER_TEST(eui_hover_survives_keyboard_frames,
              "eui: 纯键盘/文本帧保留真实悬停（bug#663 无头定案）", {
    core::dsl::Runtime rt;
    int hoverOn = 0;
    int hoverOff = 0;
    rt.compose("hoverkbd", 800.0f, 400.0f, 1.0f, [&](eui::Ui& ui, const eui::Screen&) {
        ui.rect("hk.card")
            .position(100.0f, 100.0f)
            .size(200.0f, 60.0f)
            .states(core::Color{0.10f, 0.10f, 0.10f, 1.0f},
                    core::Color{0.20f, 0.20f, 0.20f, 1.0f},
                    core::Color{0.30f, 0.30f, 0.30f, 1.0f})
            .onHover([&](bool hovered) { hovered ? ++hoverOn : ++hoverOff; })
            .build();
    });

    // ① 悬停进入：真实指针事件帧
    core::queuePointerMotion(nullptr, 200.0f, 130.0f, {}, {});
    rt.update(nullptr, 1.0f / 60.0f, 1.0f, 1.0f);
    DOCTEST_REQUIRE_MESSAGE(hoverOn == 1, "悬停进入未触发 onHoverChanged(true)");

    // ② 纯键盘帧 × 6：悬停必须保持
    for (int i = 0; i < 6; ++i) {
        core::KeyEvent key;
        key.key = eui::InputKey::A;
        key.action = (i % 2 == 0) ? eui::KeyAction::Press : eui::KeyAction::Repeat;
        core::queueKeyInput(nullptr, key);
        rt.update(nullptr, 1.0f / 60.0f, 1.0f, 1.0f);
    }
    DOCTEST_CHECK_MESSAGE(hoverOff == 0, "纯键盘帧清掉了悬停");

    // ③ 文本/IME 帧 × 3：悬停同样必须保持
    for (int i = 0; i < 3; ++i) {
        core::queueTextInput(nullptr, "字");
        rt.update(nullptr, 1.0f / 60.0f, 1.0f, 1.0f);
    }

    // ④ 反证：指针移出元素 → hover 变 false（夹具有效性）
    core::queuePointerMotion(nullptr, 700.0f, 350.0f, {}, {});
    rt.update(nullptr, 1.0f / 60.0f, 1.0f, 1.0f);
    DOCTEST_CHECK_MESSAGE(hoverOff == 1, "指针移出未清除悬停（夹具失效）");
    return true;
})

// ---- EUI-NEO maxLines 契约：wrap 多行后行数上限，超出整行丢弃、无省略号 ----
// maxLines 仅 wrap==true 生效（非 wrap 单行 Ellipsis 路径原样）。会红性：
//   ① 删 text_layout.cpp 限行 → 实例 measuredSize 高从 2 行回到 N 行
//   ② 删 text_measure.cpp 限行 → measureTextSize 高从 2 行回到 N 行
REGISTER_TEST(eui_text_max_lines_truncates,
              "EUI-NEO: maxLines 多行硬截断（3 行量只画 2 行、无省略号）", {
    // 窄宽 20px + 14px 字号：每个汉字独占一行 → 8+ 行；maxLines(2) 只应留 2 行
    const std::string text = "这是一段会换成很多行的中文标题文本";
    const float fontSize = 14.0f;
    const float lineH = 18.0f;
    const float maxW = 20.0f;

    core::TextStyle style;
    style.text = text;
    style.fontSize = fontSize;
    style.lineHeight = lineH;
    style.wrap = true;
    style.maxWidth = maxW;
    style.overflow = core::TextOverflow::Clip;

    // 基准（maxLines=0 不限行）：真排版成 ≥3 行（构造不足 3 行则截断断言无意义）
    core::TextPrimitive prim;
    DOCTEST_REQUIRE(prim.initialize());
    prim.setText(text);
    prim.setFontSize(fontSize);
    prim.setLineHeight(lineH);
    prim.setWrap(true);
    prim.setMaxWidth(maxW);
    prim.setOverflow(core::TextOverflow::Clip);
    prim.setMaxLines(0);
    const float fullH = prim.measuredSize().y;
    DOCTEST_REQUIRE(fullH >= 3.0f * lineH - 0.01f);

    // ① 布局限行（rebuildLayout）：多行 → 2 行；Clip+wrap 不进 U+2026 省略号分支
    prim.setMaxLines(2);
    DOCTEST_CHECK(std::fabs(prim.measuredSize().y - 2.0f * lineH) < 0.01f);
    DOCTEST_CHECK_EQ(prim.style().maxLines, 2);
    DOCTEST_CHECK(prim.style().wrap);
    DOCTEST_CHECK_EQ(prim.style().overflow, core::TextOverflow::Clip);

    // maxLines(1) → 1 行（限行不只对 2 生效）
    prim.setMaxLines(1);
    DOCTEST_CHECK(std::fabs(prim.measuredSize().y - lineH) < 0.01f);
    // maxLines=0 → 恢复全行（不限行不被误截）
    prim.setMaxLines(0);
    DOCTEST_CHECK(std::fabs(prim.measuredSize().y - fullH) < 0.01f);

    // ② 测量限行（measureTextSize，含缓存键）：同文本不同 maxLines 不得串命中
    style.maxLines = 0;
    const float mFull = core::TextPrimitive::measureTextSize(style).y;
    style.maxLines = 2;
    const float mTwo = core::TextPrimitive::measureTextSize(style).y;
    DOCTEST_CHECK(std::fabs(mFull - fullH) < 0.01f);
    DOCTEST_CHECK(std::fabs(mTwo - 2.0f * lineH) < 0.01f);
    DOCTEST_CHECK(mFull > mTwo);
    style.maxLines = 0;
    DOCTEST_CHECK(std::fabs(core::TextPrimitive::measureTextSize(style).y - fullH) < 0.01f);

    prim.destroy();
    return true;
})

// bug#8：方向键移动光标后光标渲染停旧位。机制级用例：按真 app::update 同序驱动
//（update → composeRequested 补 compose + requestFullPaint + update(0)），再用记录型
// RenderBackend 真渲染取光标竖条 x，断言逻辑光标与渲染光标同帧一致。
namespace {
class CursorProbeBackend final : public core::render::RenderBackend {
public:
    bool initialize() override { return true; }
    bool valid() const override { return true; }
    void makeCurrent() override {}
    void beginFrame(const core::render::RenderSurface&) override {}
    void present() override {}
    bool ensureRenderCache(int, int) override { return true; }
    bool renderCacheWasRecreated() const override { return false; }
    void releaseRenderCache() override {}
    void beginRenderCacheFrame(int, int, const std::vector<core::Rect>&) override {}
    void endRenderCacheFrame() override {}
    void blitRenderCache(int, int, core::render::RenderCacheBlitMode,
                         const std::vector<core::Rect>&) override {}
    LayerHandle createLayer(int, int) override { return reinterpret_cast<LayerHandle>(1); }
    bool resizeLayer(LayerHandle, int, int) override { return true; }
    void destroyLayer(LayerHandle) override {}
    bool beginLayerFrame(LayerHandle, int, int) override { return true; }
    void endLayerFrame() override {}
    TextureHandle layerTexture(LayerHandle) override { return reinterpret_cast<TextureHandle>(1); }
    void clear(const core::Color&) override { cursorX.clear(); }
    void setScissor(bool, const core::Rect&, int) override {}
    void prepareBackdropBlur(const core::Rect&, float, int, int) override {}
    void drawRoundedRect(const core::render::RoundedRectDrawCommand& command, int, int) override {
        if (command.rect.width > 0.0f && command.rect.width <= 2.0f && command.rect.height >= 8.0f) {
            cursorX.push_back(command.rect.x);
        }
    }
    void drawPolygon(const core::render::PolygonDrawCommand&, int, int) override {}
    void drawText(const core::render::TextDrawCommand&, int, int) override {}
    std::vector<float> cursorX;
};
}  // namespace

REGISTER_TEST(eui_arrow_key_moves_rendered_cursor_same_frame,
              "eui: 方向键移动光标后渲染光标同帧跟随（bug#8）", {
    core::dsl::Runtime rt;
    eui::Ui* lastUi = nullptr;
    const auto composeInput = [&](eui::Ui& ui, const eui::Screen&) {
        lastUi = &ui;
        components::input(ui, "probe.input")
            .position(100.0f, 100.0f)
            .size(200.0f, 40.0f)
            .value("abcdef")
            .build();
    };
    rt.compose("cursorbug", 800.0f, 400.0f, 1.0f, composeInput);

    const auto renderCursorX = [&]() -> float {
        CursorProbeBackend backend;
        {
            core::render::ScopedRenderBackend scoped(backend);
            rt.render(800, 400, 1.0f, core::Color{0.0f, 0.0f, 0.0f, 1.0f});
        }
        DOCTEST_REQUIRE(!backend.cursorX.empty());
        return backend.cursorX.back();
    };

    // 真 app::update 同序：update → composeRequested 时 requestFullPaint+compose+update(0)
    const auto runFrame = [&]() {
        float dt = 1.0f / 60.0f;
        rt.update(nullptr, dt, 1.0f, 1.0f);
        if (rt.composeRequested()) {
            rt.requestFullPaint();
            rt.compose("cursorbug", 800.0f, 400.0f, 1.0f, composeInput);
            rt.update(nullptr, 0.0f, 1.0f, 1.0f);
        }
    };

    // 点击聚焦 + End 把逻辑光标放到文本末尾
    core::queuePointerButton(nullptr, 200.0, 120.0, core::PointerButton::Left,
                             core::PointerAction::Press, {});
    core::queuePointerButton(nullptr, 200.0, 120.0, core::PointerButton::Left,
                             core::PointerAction::Release, {});
    runFrame();

    core::KeyEvent endKey;
    endKey.key = core::InputKey::End;
    endKey.action = core::KeyAction::Press;
    core::queueKeyInput(nullptr, endKey);
    runFrame();
    DOCTEST_REQUIRE(lastUi != nullptr);
    auto& st = lastUi->state<components::input_detail::InputModel::InputState>("cursorbug.probe.input");
    DOCTEST_REQUIRE_EQ(st.cursor, static_cast<int>(st.text.size()));
    const float cursorAtEnd = renderCursorX();

    // 裸方向键 Left：逻辑光标左移 1，渲染光标必须同帧左移
    core::KeyEvent leftKey;
    leftKey.key = core::InputKey::Left;
    leftKey.action = core::KeyAction::Press;
    core::queueKeyInput(nullptr, leftKey);
    runFrame();
    DOCTEST_CHECK_EQ(st.cursor, static_cast<int>(st.text.size()) - 1);
    const float cursorAfterLeft = renderCursorX();
    DOCTEST_CHECK_MESSAGE(cursorAfterLeft < cursorAtEnd - 0.5f,
                          "方向键后渲染光标停旧位（end=" + std::to_string(cursorAtEnd) +
                              " left=" + std::to_string(cursorAfterLeft) + "）");
    return true;
})

// bug#8 扩展场景：快击批处理（Press+Release 同帧）、UTF-8 中文文本。
REGISTER_TEST(eui_arrow_key_cursor_scenarios,
              "eui: 方向键光标渲染场景（快击批处理/中文，bug#8）", {
    auto runScenario = [](const std::string& text, int stepsBack) -> bool {
        core::dsl::Runtime rt;
        eui::Ui* lastUi = nullptr;
        const char* pageId = "cursorbug2";
        const auto composeInput = [&](eui::Ui& ui, const eui::Screen&) {
            lastUi = &ui;
            components::input(ui, "probe.input")
                .position(100.0f, 100.0f)
                .size(400.0f, 40.0f)
                .value(text)
                .build();
        };
        rt.compose(pageId, 800.0f, 400.0f, 1.0f, composeInput);
        const auto renderCursorX = [&]() -> float {
            CursorProbeBackend backend;
            {
                core::render::ScopedRenderBackend scoped(backend);
                rt.render(800, 400, 1.0f, core::Color{0.0f, 0.0f, 0.0f, 1.0f});
            }
            DOCTEST_REQUIRE(!backend.cursorX.empty());
            return backend.cursorX.back();
        };
        const auto runFrame = [&]() {
            rt.update(nullptr, 1.0f / 60.0f, 1.0f, 1.0f);
            if (rt.composeRequested()) {
                rt.requestFullPaint();
                rt.compose(pageId, 800.0f, 400.0f, 1.0f, composeInput);
                rt.update(nullptr, 0.0f, 1.0f, 1.0f);
            }
        };
        core::queuePointerButton(nullptr, 200.0, 120.0, core::PointerButton::Left,
                                 core::PointerAction::Press, {});
        core::queuePointerButton(nullptr, 200.0, 120.0, core::PointerButton::Left,
                                 core::PointerAction::Release, {});
        runFrame();
        core::KeyEvent endKey;
        endKey.key = core::InputKey::End;
        endKey.action = core::KeyAction::Press;
        core::queueKeyInput(nullptr, endKey);
        runFrame();
        const float cursorAtEnd = renderCursorX();
        // 快击：Press+Release 同一 update（快速点按/高负载事件合批）
        for (int i = 0; i < stepsBack; ++i) {
            core::KeyEvent press;
            press.key = core::InputKey::Left;
            press.action = core::KeyAction::Press;
            core::queueKeyInput(nullptr, press);
            core::KeyEvent release = press;
            release.action = core::KeyAction::Release;
            core::queueKeyInput(nullptr, release);
            runFrame();
        }
        auto& st = lastUi->state<components::input_detail::InputModel::InputState>(
            std::string(pageId) + ".probe.input");
        DOCTEST_CHECK(st.cursor > 0 && st.cursor < static_cast<int>(st.text.size()));
        const float after = renderCursorX();
        DOCTEST_CHECK_MESSAGE(after < cursorAtEnd - 0.5f,
                              "快击方向键后渲染光标停旧位（end=" + std::to_string(cursorAtEnd) +
                                  " left=" + std::to_string(after) + "）");
        return true;
    };
    DOCTEST_CHECK(runScenario("abcdefghij", 1));
    DOCTEST_CHECK(runScenario("你好世界", 1));
    return true;
})


// bug#8 回归：IME 组合态下按键入队仍被 isComposing 丢弃（文档光标不动），
// 但组合串内光标位（compositionCursor）驱动渲染竖条，不再恒钉组合串尾。
REGISTER_TEST(eui_ime_composition_arrow_probe_bug8,
              "eui: IME 组合态方向键丢弃/光标随组合内位（bug#8）", {
    core::dsl::Runtime rt;
    eui::Ui* lastUi = nullptr;
    const char* pageId = "imearrowprobe";
    const auto composeInput = [&](eui::Ui& ui, const eui::Screen&) {
        lastUi = &ui;
        components::input(ui, "probe.input")
            .position(100.0f, 100.0f)
            .size(300.0f, 40.0f)
            .value("abcdef")
            .build();
    };
    rt.compose(pageId, 800.0f, 400.0f, 1.0f, composeInput);
    const auto renderCursorX = [&]() -> float {
        CursorProbeBackend backend;
        {
            core::render::ScopedRenderBackend scoped(backend);
            rt.render(800, 400, 1.0f, core::Color{0.0f, 0.0f, 0.0f, 1.0f});
        }
        DOCTEST_REQUIRE(!backend.cursorX.empty());
        return backend.cursorX.back();
    };
    const auto runFrame = [&]() {
        rt.update(nullptr, 1.0f / 60.0f, 1.0f, 1.0f);
        if (rt.composeRequested()) {
            rt.requestFullPaint();
            rt.compose(pageId, 800.0f, 400.0f, 1.0f, composeInput);
            rt.update(nullptr, 0.0f, 1.0f, 1.0f);
        }
    };
    // state 层直注组合态后手动补一帧 compose（与 app 处理 composeRequested 同序）
    const auto forceComposeFrame = [&]() {
        rt.requestFullPaint();
        rt.compose(pageId, 800.0f, 400.0f, 1.0f, composeInput);
        rt.update(nullptr, 0.0f, 1.0f, 1.0f);
    };
    core::queuePointerButton(nullptr, 200.0, 120.0, core::PointerButton::Left,
                             core::PointerAction::Press, {});
    core::queuePointerButton(nullptr, 200.0, 120.0, core::PointerButton::Left,
                             core::PointerAction::Release, {});
    runFrame();
    core::KeyEvent endKey;
    endKey.key = core::InputKey::End;
    endKey.action = core::KeyAction::Press;
    core::queueKeyInput(nullptr, endKey);
    runFrame();
    const float xAtEnd = renderCursorX();
    auto& st = lastUi->state<components::input_detail::InputModel::InputState>("imearrowprobe.probe.input");
    // 组合串尾：竖条在全文尾；组合内第 2 字节：竖条明显左移但仍超出文档尾。
    st.compositionText = "nihao";
    st.compositionCursor = 5;
    ++st.compositionRevision;
    forceComposeFrame();
    const float xTail = renderCursorX();
    DOCTEST_CHECK(xTail > xAtEnd + 0.5f);

    st.compositionCursor = 2;
    ++st.compositionRevision;
    forceComposeFrame();
    const float xMid = renderCursorX();
    DOCTEST_CHECK(xMid < xTail - 0.5f);
    DOCTEST_CHECK(xMid > xAtEnd + 0.5f);

    // 组合态 + 帧负载：每帧 Left 方向键 Press+Release、20 条指针移动。
    // composing 只瞬时置真模拟 glfwSetKeyCallback 的入队前设位（空窗口下
    // queryImeComposition 恒报非合成，持续置真会让下一帧 query 把状态清掉）。
    for (int frame = 0; frame < 10; ++frame) {
        core::detail::setComposing(nullptr, true);
        core::KeyEvent left;
        left.key = core::InputKey::Left;
        left.action = core::KeyAction::Press;
        core::queueKeyInput(nullptr, left);  // 合成中 → 入队即丢
        core::KeyEvent release = left;
        release.action = core::KeyAction::Release;
        core::queueKeyInput(nullptr, release);
        core::detail::setComposing(nullptr, false);
        for (int i = 0; i < 20; ++i) {
            core::queuePointerMotion(nullptr, 100.0 + static_cast<double>(i), 120.0,
                                     core::PointerButtons{}, core::KeyModifiers{});
        }
        runFrame();
        DOCTEST_CHECK(!core::hasPendingKeyInput(nullptr));
    }
    core::detail::setComposing(nullptr, false);
    core::detail::inputQueue(nullptr).compositionText.clear();
    core::detail::inputQueue(nullptr).compositionCursor = 0;
    core::detail::inputQueue(nullptr).compositionChanged = false;
    DOCTEST_CHECK_EQ(st.compositionText, std::string("nihao"));
    DOCTEST_CHECK_EQ(st.cursor, 6);
    DOCTEST_CHECK_EQ(st.compositionCursor, 2);
    DOCTEST_CHECK(std::fabs(renderCursorX() - xMid) < 0.5f);

    // 组合串变短且光标在串尾：串尾竖条左移；与 nihao 第 2 字节同位。
    st.compositionText = "ni";
    st.compositionCursor = 2;
    ++st.compositionRevision;
    forceComposeFrame();
    DOCTEST_CHECK_EQ(st.compositionText, std::string("ni"));
    const float xShort = renderCursorX();
    DOCTEST_CHECK(xShort < xTail - 0.5f);
    DOCTEST_CHECK(std::fabs(xShort - xMid) < 0.5f);
    return true;
})

// bug#8 业务层：组合光标位进入 displayState/脏键，UTF-8 边界不切半码点。
REGISTER_TEST(eui_ime_composition_cursor_display_bug8,
              "eui: IME 组合光标位 displayState/脏键/UTF-8 边界（bug#8）", {
    using InputModel = components::input_detail::InputModel;
    // 多字节码点内部一律回退到首字节，越界钳制。
    const std::string zh = "你好";
    DOCTEST_CHECK_EQ(InputModel::clampUtf8Boundary(zh, -1), 0);
    DOCTEST_CHECK_EQ(InputModel::clampUtf8Boundary(zh, 1), 0);
    DOCTEST_CHECK_EQ(InputModel::clampUtf8Boundary(zh, 2), 0);
    DOCTEST_CHECK_EQ(InputModel::clampUtf8Boundary(zh, 3), 3);
    DOCTEST_CHECK_EQ(InputModel::clampUtf8Boundary(zh, 4), 3);
    DOCTEST_CHECK_EQ(InputModel::clampUtf8Boundary(zh, 6), 6);
    DOCTEST_CHECK_EQ(InputModel::clampUtf8Boundary(zh, 99), 6);

    InputModel::InputState state;
    state.text = "abcdef";
    state.cursor = 6;
    state.selectionStart = 6;
    state.selectionEnd = 6;
    state.compositionText = zh;
    state.compositionCursor = 3;
    InputModel::InputState& displayed = InputModel::displayState(state, true);
    DOCTEST_CHECK_EQ(displayed.cursor, 9);          // range.first + 3
    DOCTEST_CHECK_EQ(displayed.selectionStart, 6);
    DOCTEST_CHECK_EQ(displayed.selectionEnd, 12);   // 整串高亮/下划线钉串尾
    state.compositionCursor = 4;                    // 落在“好”内部 → 回退到 3
    DOCTEST_CHECK_EQ(InputModel::displayState(state, true).cursor, 9);
    state.compositionCursor = 999;
    DOCTEST_CHECK_EQ(InputModel::displayState(state, true).cursor, 12);
    state.compositionCursor = -1;
    DOCTEST_CHECK_EQ(InputModel::displayState(state, true).cursor, 6);

    // 非组合态路径不受 compositionCursor 影响。
    InputModel::InputState plain;
    plain.text = "abcdef";
    plain.cursor = 4;
    plain.selectionStart = 4;
    plain.selectionEnd = 4;
    plain.compositionCursor = 3;
    DOCTEST_CHECK_EQ(InputModel::displayState(plain, false).cursor, 4);

    // 脏键：其余字段相同仅 compositionCursor 变 → 键不同（不依赖调用方 bump revision）。
    const auto makeState = [&](int cursor) {
        InputModel::InputState s;
        s.text = "abcdef";
        s.cursor = 6;
        s.selectionStart = 6;
        s.selectionEnd = 6;
        s.compositionText = zh;
        s.compositionCursor = cursor;
        s.compositionRevision = 7;
        return s;
    };
    InputModel::InputLayout layout;
    const std::string keyA = InputModel::makeDirtyKey(makeState(2), true, layout);
    const std::string keyB = InputModel::makeDirtyKey(makeState(4), true, layout);
    DOCTEST_CHECK(keyA != keyB);
    DOCTEST_CHECK_EQ(keyA, InputModel::makeDirtyKey(makeState(2), true, layout));
    return true;
})

// bug#8 业务层：M2 清场点与 S1 保留分支。
REGISTER_TEST(eui_ime_composition_cursor_state_bug8,
              "eui: IME 组合光标状态清场与保留分支（bug#8）", {
    // S1：query 不支持/无组合结果时保留上一帧组合文本与光标。
    core::TextInputEvent retained;
    retained.compositionText = "queued";
    retained.compositionCursor = 9;
    core::detail::applyRetainedComposition(retained, false, true, "nihao", 4);
    DOCTEST_CHECK_EQ(retained.compositionText, std::string("nihao"));
    DOCTEST_CHECK_EQ(retained.compositionCursor, 4);
    // 队列有新组合变更时不沿用上一帧。
    core::TextInputEvent queued;
    queued.compositionText = "abc";
    queued.compositionCursor = 1;
    core::detail::applyRetainedComposition(queued, true, true, "nihao", 4);
    DOCTEST_CHECK_EQ(queued.compositionText, std::string("abc"));
    DOCTEST_CHECK_EQ(queued.compositionCursor, 1);
    // 非组合态不保留。
    core::TextInputEvent idle;
    idle.compositionText = "x";
    idle.compositionCursor = 1;
    core::detail::applyRetainedComposition(idle, false, false, "nihao", 4);
    DOCTEST_CHECK_EQ(idle.compositionText, std::string("x"));
    DOCTEST_CHECK_EQ(idle.compositionCursor, 1);

    // M2：提交文本清窗口组合文本态时同步清光标。
    core::detail::setCompositionText(nullptr, "nihao");
    core::detail::setCompositionCursor(nullptr, 4);
    core::queueTextInput(nullptr, "字");
    DOCTEST_CHECK_EQ(core::detail::compositionText(nullptr), std::string{});
    DOCTEST_CHECK_EQ(core::detail::compositionCursor(nullptr), 0);

    // M2：窗口销毁释放队列时同步 erase 光标态。
    core::detail::setCompositionCursor(nullptr, 3);
    core::releaseInputQueue(nullptr);
    DOCTEST_CHECK_EQ(core::detail::compositionCursorStates().count(nullptr), static_cast<std::size_t>(0));
    return true;
})
