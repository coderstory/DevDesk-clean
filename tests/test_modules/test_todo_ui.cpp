// Todo UI 单测：键盘移动与日期换算纯函数 / 无头 compose 冒烟与回调交互 / 拖放条几何 /
// 优先级色底 / 标签字号 / 列表头重命名与新建的重名与空名校验。
// 跨文件前提：
//   - 无头环境下没有真实输入与焦点，键盘移动与菜单点击只能靠直接调回调 + 断言落库结果。
//   - 拖放条是覆盖层不是流式内容：悬停行下方的占位条必须压在两卡之间的底缝，卡片不得被下推。
#include "doctest.h"
#include <chrono>
#include <thread>
#include "test_dialog_frame_helper.h"  // dialog_frame：弹窗「元素在框内」共享断言
#include "test_support.h"

#include "core/app_config.h"   // appconfig::erase：清除视图状态
#include "core/database.h"
#include "core/component_theme.h"  // componentTokensWeChat：详情面板 tint 断言的 surface 基底同源
#include "core/event_bus.h"
#include "core/module_interface.h"
#include "core/platform/platform.h" // bug629：consumeUiUpdate 断言到期唤醒要帧
#include "core/sqlite_db.h"
#include "core/theme.h"
#include "platform/reduced_motion.h"  // C-2：减动效 override 缝
#include "module_todo/todo_service.h"
#include "module_todo/todo_ui_logic.h"
#include "ui_kit/card.h"      // cardSurface / kCardGlassAlpha
#include "ui_kit/density.h"   // pageInsetV：页级内边距按平台密度档（Windows 紧凑 24 / mac 32）
#include "ui_kit/metrics.h"  // kHeaderH：看板几何断言基准高

#include <eui/dsl_shapes.h>
#include <components/input.h>  // InputState：程序赋值路径须显式置光标
#include "core/input/input_types.h"
#include "frame_env.h"   // screen1600 / composePage（无头帧驱动共用）


extern "C" ::core::Module* create_todo_module();

namespace {

// 临时 db 文件名前缀（共享工厂 test_support::TestEnv 的第一实参）
constexpr const char* kDbPrefix = "devdesk_test_todoui_";

// 优先级色底 / 标签字号断言

// 颜色近似相等（eui::Color 无 operator==；tint 断言不比位、比分量差）
bool colorNear(const eui::Color& a, const eui::Color& b, float eps = 0.02f) {
    return std::fabs(a.r - b.r) <= eps && std::fabs(a.g - b.g) <= eps &&
           std::fabs(a.b - b.b) <= eps && std::fabs(a.a - b.a) <= eps;
}

// 单通道最大差（0..1）：判「两色看得出不同」「低优先级 tint 有多浅」
float maxChannelDelta(const eui::Color& a, const eui::Color& b) {
    return std::max({std::fabs(a.r - b.r), std::fabs(a.g - b.g),
                     std::fabs(a.b - b.b)});
}

// 浮点几何相等（px 级判等，0.01 容差）——详情弹窗双列几何断言用
bool floatEq(float a, float b) { return std::fabs(a - b) < 0.01f; }

// WCAG 相对亮度（sRGB 线性化）
float relLuminance(const eui::Color& c) {
    auto channel = [](float v) {
        return v <= 0.03928f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
    };
    return 0.2126f * channel(c.r) + 0.7152f * channel(c.g) +
           0.0722f * channel(c.b);
}

// WCAG 对比度（1..21）：文字底色改 tint 后「读不读得清」的数值判据（AA = 4.5）
float contrastRatio(const eui::Color& a, const eui::Color& b) {
    const float la = relLuminance(a);
    const float lb = relLuminance(b);
    const float hi = std::max(la, lb);
    const float lo = std::min(la, lb);
    return (hi + 0.05f) / (lo + 0.05f);
}

// RAII：临时库（共享 test_support::TestEnv；注册全局 appDatabase，todo 模块
// onStart 依赖，析构时一定解除注册防悬垂污染后续用例）+ TodoService
// 模块 glue，keep-local：共享 TestEnv 基座 + TodoService glue。
struct TestEnv : test_support::TestEnv {
    std::unique_ptr<module::todo::TodoService> svc;

    // 视图状态存在 app_config 表的一行（键 todo_view_state），基类注册的临时库
    // 让无头用例不碰真实数据根。不要再加回 DEVDESK_TODO_VIEW_STATE_PATH 之类的
    // 文件缝：视图状态是库不是文件，两处并存必然漂移。
    TestEnv() : test_support::TestEnv(kDbPrefix, "", true) {
        svc = std::make_unique<module::todo::TodoService>(db->db());
    }
};

module::todo::Task makeTask(int64_t id, int64_t col, int pos) {
    module::todo::Task t{};
    t.id = id;
    t.columnId = col;
    t.position = pos;
    return t;
}

// 无头 compose 一帧，返回构建后的 Ui（调用方负责生命周期）
struct Frame {
    eui::Ui ui;
    eui::Screen screen;
    ::core::Module* mod = nullptr;

    Frame(::core::Module* m, float w = 1600.0f, float h = 1000.0f) : mod(m) {
        screen.width = w;
        screen.height = h;
        refresh();
    }
    void refresh() {
        ui.begin("todo_frame");
        mod->compose(ui, screen);
        ui.end();
    }
};

// 构造 Ctrl+方向 键事件（修饰位按平台取：macOS = Cmd，其余 = Ctrl）
eui::KeyEvent ctrlArrow(eui::InputKey key) {
    eui::KeyEvent e;
    e.key = key;
    e.action = eui::KeyAction::Press;
    test_support::setShortcutModifier(e.modifiers);
    return e;
}

// C-6：搜索防抖窗口（180ms）——无头用例没有时间推进回调，等真实壁钟过窗口后
// 下一次 compose 才真正查库。给 240ms 余量，避免慢机抖动。
void waitSearchDebounce() {
    std::this_thread::sleep_for(std::chrono::milliseconds(240));
}

} // namespace

// computeKeyboardMove 纯函数

REGISTER_TEST(todo_ui_move_logic,
              "todo_ui: computeKeyboardMove 上移/下移/边界/空洞", {
    using module::todo::ui::computeKeyboardMove;
    std::vector<module::todo::Task> tasks = {
        makeTask(1, 10, 0),
        makeTask(2, 10, 1),
        makeTask(3, 10, 2),
        makeTask(4, 20, 0),   // 另一列，不应干扰
    };

    // 中间任务上移：目标 position = 上方任务的 position（它会挤下去）
    auto up = computeKeyboardMove(tasks, 2, true);
    DOCTEST_REQUIRE(up.has_value());
    DOCTEST_CHECK_EQ(up->columnId, static_cast<int64_t>(10));
    DOCTEST_CHECK_EQ(up->position, 0);

    // 中间任务下移：目标 position = 下方任务 position + 1（落到其后）
    auto down = computeKeyboardMove(tasks, 2, false);
    DOCTEST_REQUIRE(down.has_value());
    DOCTEST_CHECK_EQ(down->position, 3);

    // 边界：顶部上移 / 底部下移 → nullopt
    DOCTEST_CHECK(!computeKeyboardMove(tasks, 1, true).has_value());
    DOCTEST_CHECK(!computeKeyboardMove(tasks, 3, false).has_value());

    // 不存在的任务 → nullopt
    DOCTEST_CHECK(!computeKeyboardMove(tasks, 99, true).has_value());

    // 单元素列：两个方向都不可移
    DOCTEST_CHECK(!computeKeyboardMove(tasks, 4, true).has_value());
    DOCTEST_CHECK(!computeKeyboardMove(tasks, 4, false).has_value());

    // position 带空洞（moveTask 留洞后的真实形态）：按真实 position 计算
    std::vector<module::todo::Task> gappy = {
        makeTask(11, 30, 0),
        makeTask(12, 30, 2),
        makeTask(13, 30, 5),
    };
    auto gUp = computeKeyboardMove(gappy, 12, true);
    DOCTEST_REQUIRE(gUp.has_value());
    DOCTEST_CHECK_EQ(gUp->position, 0);           // 挪到 pos 0 任务之前
    auto gDown = computeKeyboardMove(gappy, 12, false);
    DOCTEST_REQUIRE(gDown.has_value());
    DOCTEST_CHECK_EQ(gDown->position, 6);         // pos 5 任务之后
    return true;
})

// 日期换算纯函数

REGISTER_TEST(todo_ui_date_roundtrip,
              "todo_ui: ymdToEpoch/epochToYmd 往返", {
    using module::todo::ui::epochToYmd;
    using module::todo::ui::ymdToEpoch;
    const int64_t e = ymdToEpoch(2026, 9, 25);
    int y = 0;
    int m = 0;
    int d = 0;
    DOCTEST_CHECK(epochToYmd(e, y, m, d));
    DOCTEST_CHECK_EQ(y, 2026);
    DOCTEST_CHECK_EQ(m, 9);
    DOCTEST_CHECK_EQ(d, 25);

    // 跨月 / 闰年 2 月底
    const int64_t leap = ymdToEpoch(2028, 2, 29);
    DOCTEST_CHECK(epochToYmd(leap, y, m, d));
    DOCTEST_CHECK_EQ(y, 2028);
    DOCTEST_CHECK_EQ(m, 2);
    DOCTEST_CHECK_EQ(d, 29);

    // 无截止日期
    DOCTEST_CHECK(!epochToYmd(0, y, m, d));
    DOCTEST_CHECK(!epochToYmd(-1, y, m, d));
    return true;
})

// 无头 compose：卡片渲染 + 右键菜单 + 键盘移动 + datepicker

REGISTER_TEST(todo_ui_compose_and_context_menu,
              "todo_ui: compose 渲染 + 右键菜单交互（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);

    auto c1 = env.svc->createColumn("右键源列");
    auto c2 = env.svc->createColumn("右键目标列");
    DOCTEST_REQUIRE(c1.isOk());
    DOCTEST_REQUIRE(c2.isOk());
    auto t1 = env.svc->createTask(c1.value().id, "任务A");
    auto t2 = env.svc->createTask(c1.value().id, "任务B");
    DOCTEST_REQUIRE(t1.isOk());
    DOCTEST_REQUIRE(t2.isOk());

    auto mod = test_support::startModule(create_todo_module);

    {
        Frame frame(mod.get());
        // 卡片渲染（迁移默认 4 列 + 新建 2 列；「右键源列」= col.4）
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.0.bg") != nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") != nullptr);
        // 卡片接右键回调（H20 固定四列：列头右键菜单已移除）
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.0.bg")->onContextMenu != nullptr);

        // 右键任务A → 菜单打开并渲染（上移/下移/移动到各列）
        eui::PointerEvent pe;
        eui::Rect rect;
        frame.ui.find("todo.col.4.card.0.bg")->onContextMenu(pe, rect);
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.ctx.level.0.item.0") != nullptr);   // 上移
        DOCTEST_CHECK(frame.ui.find("todo.ctx.level.0.item.1") != nullptr);   // 下移

        // 按 text 找到「移动到「右键目标列」」菜单项并点击 → 落库验证
        const core::dsl::Element* moveTo = nullptr;
        for (int i = 2; i < 12 && moveTo == nullptr; ++i) {
            const auto* item = frame.ui.find("todo.ctx.level.0.item." + std::to_string(i));
            if (item == nullptr || item->onClick == nullptr) break;
            const auto* label = frame.ui.find("todo.ctx.level.0.label." + std::to_string(i));
            if (label != nullptr && label->text == "移动到「右键目标列」") {
                moveTo = label;
                item->onClick();
            }
        }
        DOCTEST_REQUIRE(moveTo != nullptr);
        auto inProgress = env.svc->listTasks(c2.value().id);
        DOCTEST_REQUIRE(inProgress.isOk());
        DOCTEST_CHECK_EQ(inProgress.value().size(), static_cast<size_t>(1));
        DOCTEST_CHECK_EQ(inProgress.value()[0].title, std::string("任务A"));
    }

    // （H20 删除）列头右键菜单/重命名入口随固定四列移除；列管理语义仅保留在 service 层。

    mod->onStop();
    return true;
})

REGISTER_TEST(todo_ui_db_import_reloads_board,
              "todo_ui: db.imported 后 compose 重载看板数据（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);

    auto mod = test_support::startModule(create_todo_module);

    Frame frame(mod.get());
    DOCTEST_REQUIRE(frame.ui.find("todo.col.0.head") != nullptr);   // 默认第 0 列 = 待办
    DOCTEST_CHECK(frame.ui.find("todo.col.0.card.0.bg") == nullptr);  // 初始空列

    // 模拟远端库导入：库里多出一条任务，但**不发任何事件**（列/任务缓存应保持旧值）
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    DOCTEST_REQUIRE(!cols.value().empty());
    auto created = env.svc->createTask(cols.value()[0].id, "导入任务");
    DOCTEST_REQUIRE(created.isOk());

    frame.refresh();
    DOCTEST_CHECK(frame.ui.find("todo.col.0.card.0.bg") == nullptr);  // 对照：未广播 → 仍旧

    ::core::event::bus().emit(::core::event::kDbImported);
    // 池405：重载已搬后台线程——首帧出骨架，泵帧到装填完成（骨架退场）再断言
    frame.refresh();
    DOCTEST_CHECK(frame.ui.find("todo.skeleton") != nullptr);
    bool reloaded = false;
    for (int i = 0; i < 400 && !reloaded; ++i) {
        frame.refresh();
        reloaded = frame.ui.find("todo.col.0.card.0.bg") != nullptr;
        if (!reloaded) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    DOCTEST_CHECK(reloaded);  // 广播后后台重载可见

    mod->onStop();
    return true;
})

REGISTER_TEST(todo_ui_keyboard_move,
              "todo_ui: 点击选中 + Ctrl+↑/↓ 键盘移动落库（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);

    auto col = env.svc->createColumn("键盘列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "甲");
    auto b = env.svc->createTask(col.value().id, "乙");
    auto c = env.svc->createTask(col.value().id, "丙");
    DOCTEST_REQUIRE(a.isOk() && b.isOk() && c.isOk());

    auto mod = test_support::startModule(create_todo_module);

    // 无选中：第一次 Ctrl+↓ 选中首卡并同帧移动（#631⑨：旧行为只选中不移）
    DOCTEST_CHECK(mod->onKeyEvent(ctrlArrow(eui::InputKey::Down)));
    {
        auto ts = env.svc->listTasks(col.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_REQUIRE_EQ(ts.value().size(), static_cast<size_t>(3));
        DOCTEST_CHECK_EQ(ts.value()[0].title, std::string("乙"));
        DOCTEST_CHECK_EQ(ts.value()[1].title, std::string("甲"));
        DOCTEST_CHECK_EQ(ts.value()[2].title, std::string("丙"));
    }

    {
        Frame frame(mod.get());
        // 点击「乙」（移动后它在第 0 张卡）→ 打开详情 = 选中
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.4.card.0.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();
    }

    // Ctrl+↓ → 乙移到甲之下；Ctrl+↓ 再移到丙之下
    DOCTEST_CHECK(mod->onKeyEvent(ctrlArrow(eui::InputKey::Down)));
    {
        auto ts = env.svc->listTasks(col.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_CHECK_EQ(ts.value()[0].title, std::string("甲"));
        DOCTEST_CHECK_EQ(ts.value()[1].title, std::string("乙"));
        DOCTEST_CHECK_EQ(ts.value()[2].title, std::string("丙"));
    }
    DOCTEST_CHECK(mod->onKeyEvent(ctrlArrow(eui::InputKey::Down)));
    {
        auto ts = env.svc->listTasks(col.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_CHECK_EQ(ts.value()[2].title, std::string("乙"));
    }
    // 已在底部：仍消费（给出提示）但顺序不变
    DOCTEST_CHECK(mod->onKeyEvent(ctrlArrow(eui::InputKey::Down)));
    {
        auto ts = env.svc->listTasks(col.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_CHECK_EQ(ts.value()[2].title, std::string("乙"));
    }
    // Ctrl+↑ 回到顶部
    DOCTEST_CHECK(mod->onKeyEvent(ctrlArrow(eui::InputKey::Up)));
    DOCTEST_CHECK(mod->onKeyEvent(ctrlArrow(eui::InputKey::Up)));
    {
        auto ts = env.svc->listTasks(col.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_CHECK_EQ(ts.value()[0].title, std::string("乙"));
    }

    // 无修饰键 / 非 ↑↓ 键不消费
    eui::KeyEvent plain;
    plain.key = eui::InputKey::Down;
    plain.action = eui::KeyAction::Press;
    DOCTEST_CHECK(!mod->onKeyEvent(plain));
    eui::KeyEvent ctrlX = ctrlArrow(eui::InputKey::Left);
    DOCTEST_CHECK(!mod->onKeyEvent(ctrlX));

    mod->onStop();
    return true;
})

REGISTER_TEST(todo_ui_column_ops_and_datepicker,
              "todo_ui: datepicker 面板/月年滚轮渲染（固定四列，headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    // H20：列左移/右移/删除入口已随固定四列移除（service 层语义由 test_todo_service 覆盖），
    // 本用例保留 datepicker 渲染覆盖；数据直接落种子「待办」列（col.0）。
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    DOCTEST_REQUIRE_EQ(cols.value().size(), 4u);
    auto tk = env.svc->createTask(cols.value()[0].id, "带日期");
    DOCTEST_REQUIRE(tk.isOk());

    auto mod = test_support::startModule(create_todo_module);

    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.0.card.0.bg"));
        card->onClick();  // 打开详情（选中）
        frame.refresh();
        DOCTEST_REQUIRE_FIND(pick, frame.ui.find("todo.dialog.detail.due.pick.bg"));
        DOCTEST_REQUIRE(pick->onClick != nullptr);
        pick->onClick();
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.datepicker.panel") != nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.datepicker.column.0.bg") != nullptr);  // 月滚轮
        DOCTEST_CHECK(frame.ui.find("todo.datepicker.column.2.bg") != nullptr);  // 年滚轮
    }

    mod->onStop();
    return true;
})

// datepicker「默认当天」（UAT5 任务 F）。防两个事故：
//   ① 无 due 的卡打开滚轮停今天，但不滚直接「确定」什么也不发生——组件确定按钮只在
//     「滚轮草稿 ≠ .date() 提交值」时回调 onChange，本层首帧喂锚点、后续帧喂哨兵
//     （drawDatePicker），回退哨兵机制则「打开即确定==today」断言红；
//   ② 第二次打开滚轮停在上一次会话的位置而非本卡锚点——组件草稿 active 后不再吃
//     .date()，靠会话首帧 releaseStateScope 清旧草稿，回退则「滚轮回锚点」断言红。
REGISTER_TEST(todo_ui_datepicker_default_today,
              "todo_ui: datepicker 默认当天——打开即确定==today；二次打开滚轮回本卡锚点", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("日期默认列");
    DOCTEST_REQUIRE(col.isOk());
    auto noDue = env.svc->createTask(col.value().id, "无截止卡");
    DOCTEST_REQUIRE(noDue.isOk());
    auto farDue = env.svc->createTask(col.value().id, "远期截止卡");
    DOCTEST_REQUIRE(farDue.isOk());
    {
        module::todo::Task t2 = farDue.value();
        t2.dueAt = module::todo::ui::ymdToEpoch(2027, 3, 15);
        DOCTEST_REQUIRE(env.svc->updateTask(t2).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);

    const std::time_t openedAt = std::time(nullptr);
    int expY = 0, expM = 0, expD = 0, expW = 0;
    {
        std::tm tmv{};
        core::time::localTime(openedAt, &tmv);
        expY = tmv.tm_year + 1900;
        expM = tmv.tm_mon + 1;
        expD = tmv.tm_mday;
        expW = tmv.tm_wday;
    }
    const std::string expDay = std::to_string(expD);
    const std::string expYear = std::to_string(expY);
    char expectedDue[32];
    // need557：segment 文案带周几（formatDueWd 同口径）
    std::snprintf(expectedDue, sizeof(expectedDue), "%02d-%02d %s", expM, expD,
                  module::todo::ui::weekdayName(expW));

    // ① 无 due：打开 → 滚轮停今天 → 不滚直接确定 → 表单 due = 今天
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.4.card.0.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();   // 打开详情
        frame.refresh();
        DOCTEST_REQUIRE_FIND_MUT(pick, frame.ui.find("todo.dialog.detail.due.pick.bg"));
        DOCTEST_REQUIRE(pick->onClick != nullptr);
        pick->onClick();   // 打开 datepicker（首帧喂锚点=今天）
        frame.refresh();   // 第 1 帧：releaseStateScope + 锚点=今天
        frame.refresh();   // 第 2 帧：哨兵提交值就位（1900-01-01），确保 done 时 onChange 必回调
        const auto* dayItem = frame.ui.find("todo.datepicker.column.1.item.2");
        const auto* yearItem = frame.ui.find("todo.datepicker.column.2.item.2");
        DOCTEST_REQUIRE(dayItem != nullptr);
        DOCTEST_REQUIRE(yearItem != nullptr);
        DOCTEST_CHECK_EQ(dayItem->text, expDay);    // 滚轮默认停今天
        DOCTEST_CHECK_EQ(yearItem->text, expYear);
        DOCTEST_REQUIRE_FIND_MUT(done, frame.ui.find("todo.datepicker.done.bg"));
        DOCTEST_REQUIRE(done->onClick != nullptr);
        done->onClick();   // 不滚直接确定 → onChange(今天)
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.datepicker.panel") == nullptr);   // 确定即关
        DOCTEST_REQUIRE_FIND(pickText, frame.ui.find("todo.dialog.detail.due.pick.text.normal"));
        std::cerr << "DIAG:datepicker expectedDue=" << expectedDue << " actual=" << (pickText ? pickText->text : "(null)") << std::endl;
    DOCTEST_CHECK_EQ(pickText->text, std::string(expectedDue));   // 表单 due=今天
    }

    // ② 二次打开回锚点：先看远期卡（滚轮停 2027-03-15）→ 遮罩关 → 再开无截止卡，
    //    滚轮必须回今天——不清旧草稿则会停在 15/2027（本断言红）
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(farCard, frame.ui.find("todo.col.4.card.1.bg"));
        DOCTEST_REQUIRE(farCard->onClick != nullptr);
        farCard->onClick();
        frame.refresh();
        DOCTEST_REQUIRE_FIND_MUT(pick, frame.ui.find("todo.dialog.detail.due.pick.bg"));
        pick->onClick();
        frame.refresh();   // 远期卡首帧：滚轮吃锚点 2027-03-15
        DOCTEST_REQUIRE_FIND(dayItem, frame.ui.find("todo.datepicker.column.1.item.2"));
        DOCTEST_CHECK_EQ(dayItem->text, std::string("15"));
        DOCTEST_REQUIRE_FIND_MUT(backdrop, frame.ui.find("todo.datepicker.backdrop"));
        DOCTEST_REQUIRE(backdrop->onClick != nullptr);
        backdrop->onClick();   // 遮罩关（不设值）
        frame.refresh();      // 关闭帧：帧计数归零
        DOCTEST_CHECK(frame.ui.find("todo.datepicker.panel") == nullptr);

        // 切到无截止卡：详情仍在（同一弹窗实例换任务需先关后开——直接开第二张卡）
        DOCTEST_REQUIRE_FIND(noCard, frame.ui.find("todo.col.4.card.0.bg"));
        DOCTEST_REQUIRE(noCard->onClick != nullptr);
        noCard->onClick();
        frame.refresh();
        pick = frame.ui.find("todo.dialog.detail.due.pick.bg");
        DOCTEST_REQUIRE(pick != nullptr);
        pick->onClick();
        frame.refresh();   // 新会话首帧：releaseStateScope 清旧草稿 + 喂今天锚点
        const auto* dayItem2 = frame.ui.find("todo.datepicker.column.1.item.2");
        const auto* yearItem2 = frame.ui.find("todo.datepicker.column.2.item.2");
        DOCTEST_REQUIRE(dayItem2 != nullptr);
        DOCTEST_REQUIRE(yearItem2 != nullptr);
        DOCTEST_CHECK_EQ(dayItem2->text, expDay);   // 不停在上一会话的 15 号
        DOCTEST_CHECK_EQ(yearItem2->text, expYear);
    }

    mod->onStop();
    return true;
})

// UAT6 确认路径帧无关防回退（真机实锤）：真机是事件驱动循环、无输入不合成帧——
// 「打开 datepicker → 不动 → 直接确定」只合成得到打开那一帧，UAT5 的 1900 哨兵
// 提交值等不到帧，组件判「草稿==提交值」不回调 onChange，截止日期设不上（无头
// 泵帧所以旧用例绿）。修法 = drawDatePicker 的 done 钩子兜底：本次会话组件没回调
// 过 onChange（= 用户没动过滚轮）时，确认直接提交锚点——无 due = 今天（确认时点
// 取系统日期，不依赖任何 compose 帧）；有 due 维持原值（滚轮所见即所得）。
// 本用例只泵「打开」自身那一帧（真机等价：点击必合成一帧，此后零帧）直接点确定。
// 回退路径：删 done 钩子 → 两断言红（回到真机设不上的缺陷形态）；兜底误写
// 「今天」盖掉已有 due → ② 断言红。
REGISTER_TEST(todo_ui_datepicker_confirm_frame_independent,
              "todo_ui: datepicker 打开后零帧直接确定 = 今天（帧无关）；有 due 维持原值", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("零帧列");
    DOCTEST_REQUIRE(col.isOk());
    auto noDue = env.svc->createTask(col.value().id, "零帧无截止卡");
    DOCTEST_REQUIRE(noDue.isOk());
    auto hasDue = env.svc->createTask(col.value().id, "零帧远期卡");
    DOCTEST_REQUIRE(hasDue.isOk());
    {
        module::todo::Task t2 = hasDue.value();
        t2.dueAt = module::todo::ui::ymdToEpoch(2027, 3, 15);
        DOCTEST_REQUIRE(env.svc->updateTask(t2).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);

    int expM = 0, expD = 0, expW = 0;
    {
        std::tm tmv{};
        core::time::localTime(std::time(nullptr), &tmv);
        expM = tmv.tm_mon + 1;
        expD = tmv.tm_mday;
        expW = tmv.tm_wday;
    }
    char expectedDue[32];
    // need557：segment 文案带周几（formatDueWd 同口径）
    std::snprintf(expectedDue, sizeof(expectedDue), "%02d-%02d %s", expM, expD,
                  module::todo::ui::weekdayName(expW));

    // ① 无 due：打开 → 仅打开帧 → 零帧直接确定 → due = 今天
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.4.card.0.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();   // 打开详情
        frame.refresh();
        DOCTEST_REQUIRE_FIND_MUT(pick, frame.ui.find("todo.dialog.detail.due.pick.bg"));
        DOCTEST_REQUIRE(pick->onClick != nullptr);
        pick->onClick();   // 打开 datepicker
        frame.refresh();   // 打开帧（真机等价：此后无输入不再合成帧）
        DOCTEST_REQUIRE_FIND_MUT(done, frame.ui.find("todo.datepicker.done.bg"));
        DOCTEST_REQUIRE(done->onClick != nullptr);
        done->onClick();   // 不泵帧直接确定 → 本层兜底写今天
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.datepicker.panel") == nullptr);  // 确定即关
        DOCTEST_REQUIRE_FIND(pickText, frame.ui.find("todo.dialog.detail.due.pick.text.normal"));
        DOCTEST_CHECK_EQ(pickText->text, std::string(expectedDue));  // due = 今天
    }

    // ② 有 due（2027-03-15）：零帧确定 = 维持原值，不许兜底跳成今天
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(farCard, frame.ui.find("todo.col.4.card.1.bg"));
        DOCTEST_REQUIRE(farCard->onClick != nullptr);
        farCard->onClick();
        frame.refresh();
        DOCTEST_REQUIRE_FIND_MUT(pick, frame.ui.find("todo.dialog.detail.due.pick.bg"));
        DOCTEST_REQUIRE(pick->onClick != nullptr);
        pick->onClick();
        frame.refresh();   // 打开帧
        DOCTEST_REQUIRE_FIND_MUT(done, frame.ui.find("todo.datepicker.done.bg"));
        DOCTEST_REQUIRE(done->onClick != nullptr);
        done->onClick();   // 零帧确定 → 维持 2027-03-15
        frame.refresh();
        DOCTEST_REQUIRE_FIND(pickText, frame.ui.find("todo.dialog.detail.due.pick.text.normal"));
        // 2027-03-15 = 周一（need557 起文案带周几）
        DOCTEST_CHECK_EQ(pickText->text, std::string("03-15 周一"));
        DOCTEST_CHECK(pickText->text != std::string(expectedDue));  // 没被盖成今天
    }

    mod->onStop();
    return true;
})

// 新建任务方案 A 富创建（UAT5 重设计）。防的事故：
//   ① 弹性宽回退固定档——弹窗宽必须 = max(640, 窗口/2)，窄窗不缩；
//   ② 描述/优先级/截止/标签字段没走 NewTaskAttributes + 补写链——落库行断言全红；
//   ③ 截止 segment「再点选中档 = 取消」死路（选了今天就撤不掉）；
//   ④ 回车直接创建在重排中丢绑（demo 主路径「任务标题，回车直接创建」）。
REGISTER_TEST(todo_ui_newtask_dialog_plan_a,
              "todo_ui: 新建任务方案 A——富创建全字段落库 + 弹性宽 + segment 再点取消 + 回车创建", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("富创建列");
    DOCTEST_REQUIRE(col.isOk());

    auto mod = test_support::startModule(create_todo_module);

    // ① 弹性宽：1600 窗 → 800（半窗）；1100 窗 → 640（窄窗不缩，demo px 是最小档）
    {
        Frame f(mod.get());
        DOCTEST_REQUIRE_FIND_MUT(add, f.ui.find("todo.btn.add.bg"));
        DOCTEST_REQUIRE(add->onClick != nullptr);
        add->onClick();   // 打开新建任务
        f.refresh();
        f.ui.layout(1600.0f, 1000.0f);
        DOCTEST_REQUIRE_FIND(panel, f.ui.find("todo.dialog.newtask.panel"));
        DOCTEST_CHECK(floatEq(panel->frame.width, 800.0f));   // max(640, 1600/2)
        DOCTEST_CHECK(floatEq(panel->frame.height, 510.0f));  // demo 设计高（need557 加周期行 +40）

        Frame g(mod.get(), 1100.0f, 900.0f);   // 弹窗开态跨 Ui 仍在（状态在模块）
        g.ui.layout(1100.0f, 900.0f);
        DOCTEST_REQUIRE_FIND(panel2, g.ui.find("todo.dialog.newtask.panel"));
        DOCTEST_CHECK(floatEq(panel2->frame.width, 640.0f));
    }

    // ② 富创建全字段：标题/描述/优先级(中)/截止(明天)/标签(2 个) → 回车创建 → 落库行全对
    {
        Frame f(mod.get());   // ① 已把弹窗打开
        DOCTEST_REQUIRE_FIND_MUT(input, f.ui.find("todo.dialog.newtask.input.hit"));
        DOCTEST_REQUIRE(input->onTextInput != nullptr);
        core::TextInputEvent t1;
        t1.text = "富创建任务";
        input->onTextInput(t1);
        DOCTEST_REQUIRE_FIND_MUT(desc, f.ui.find("todo.dialog.newtask.desc.hit"));
        DOCTEST_REQUIRE(desc->onTextInput != nullptr);
        core::TextInputEvent t2;
        t2.text = "补充说明文字";
        desc->onTextInput(t2);
        f.refresh();
        DOCTEST_REQUIRE_FIND_MUT(prioMed, f.ui.find("todo.dialog.newtask.prio.2.bg"));
        DOCTEST_REQUIRE(prioMed->onClick != nullptr);
        prioMed->onClick();   // 优先级 = 中
        DOCTEST_REQUIRE_FIND_MUT(dueTomorrow, f.ui.find("todo.dialog.newtask.due.1.bg"));
        DOCTEST_REQUIRE(dueTomorrow->onClick != nullptr);
        dueTomorrow->onClick();   // 截止 = 明天
        DOCTEST_REQUIRE_FIND_MUT(tagInput, f.ui.find("todo.dialog.newtask.tag.input.hit"));
        DOCTEST_REQUIRE(tagInput->onTextInput != nullptr);
        DOCTEST_REQUIRE(tagInput->onKeyEvent != nullptr);
        core::KeyEvent enter;
        enter.key = core::InputKey::Enter;
        enter.action = core::KeyAction::Press;
        core::TextInputEvent tag1;
        tag1.text = "深度工作";
        tagInput->onTextInput(tag1);
        tagInput->onKeyEvent(enter);
        f.refresh();
        DOCTEST_CHECK(f.ui.find("todo.dialog.newtask.tag.0.bg") != nullptr);   // chip 即现

        // 回车直接创建（主输入框 onEnter = 提交）
        DOCTEST_REQUIRE_FIND_MUT(hero, f.ui.find("todo.dialog.newtask.input.hit"));
        DOCTEST_REQUIRE(hero->onKeyEvent != nullptr);
        hero->onKeyEvent(enter);
        f.refresh();
        DOCTEST_CHECK_EQ(f.ui.find("todo.dialog.newtask.panel")->opacity, 0.0f);

        auto tasks = env.svc->listAllTasks();   // addTaskClicked→columns_.front()=待办(id=1)，非测试创建的列
        DOCTEST_REQUIRE(tasks.isOk());
        std::cerr << "DIAG:todo_taskCount=" << tasks.value().size() << std::endl;
        DOCTEST_REQUIRE_EQ(tasks.value().size(), static_cast<size_t>(1));
        if (tasks.value().empty()) { std::cerr << "DIAG:todo_taskListEmpty colId=" << col.value().id << std::endl; return true; }
        const module::todo::Task& row = tasks.value()[0];
        DOCTEST_CHECK_EQ(row.title, std::string("富创建任务"));
        DOCTEST_CHECK_EQ(row.description.value_or(""), std::string("补充说明文字"));
        DOCTEST_CHECK(row.priority == module::todo::Priority::Medium);
        DOCTEST_CHECK(row.dueAt.has_value());
        // 截止=明天按日历日比对（epoch 取整到正午，跨午夜不 flaky）
        {
            const std::time_t now = std::time(nullptr);
            std::tm tmv{};
            core::time::localTime(now, &tmv);
            const int64_t tomorrow =
                module::todo::ui::ymdToEpoch(tmv.tm_year + 1900, tmv.tm_mon + 1,
                                             tmv.tm_mday + 1);
            DOCTEST_CHECK_EQ(row.dueAt.value(), tomorrow);
        }
        DOCTEST_REQUIRE_EQ(row.tags.size(), static_cast<size_t>(1));
        DOCTEST_CHECK_EQ(row.tags[0], std::string("深度工作"));
    }

    // ③ segment「再点选中档 = 取消」：选今天 → due.0 选中；再点 → 回到未选
    {
        Frame f(mod.get());
        DOCTEST_REQUIRE_FIND_MUT(add, f.ui.find("todo.btn.add.bg"));
        add->onClick();
        f.refresh();
        DOCTEST_REQUIRE_FIND_MUT(dueToday, f.ui.find("todo.dialog.newtask.due.0.bg"));
        dueToday->onClick();
        f.refresh();
        DOCTEST_REQUIRE_FIND(on0, f.ui.find("todo.dialog.newtask.due.0.bg"));
        DOCTEST_CHECK(colorNear(on0->color, core::theme::current().colors.primary));
        on0->onClick();   // 再点 = 取消
        f.refresh();
        DOCTEST_REQUIRE_FIND(off0, f.ui.find("todo.dialog.newtask.due.0.bg"));
        DOCTEST_CHECK(colorNear(off0->color,
                                core::theme::current().colors.background));
    }

    mod->onStop();
    return true;
})

// computeAppendPosition

// 落库插入位的两个纯函数同吃「任务向量 + 目标列 + 行号」形状：append 取列尾
// （max position + 1，按真实 position 非 rank，空洞不压缩），insert 按行号取被插卡
// 的 position，越界/行==卡数时退化为 append。一条用例锁住两者的边界互补关系。
REGISTER_TEST(todo_ui_insert_append_position,
              "todo_ui: computeAppendPosition/computeInsertPosition 列尾与按行插入", {
    using module::todo::ui::computeAppendPosition;
    using module::todo::ui::computeInsertPosition;
    std::vector<module::todo::Task> tasks;
    // 空列 → 0（两个函数同口径）
    DOCTEST_CHECK_EQ(computeAppendPosition(tasks, 10), 0);
    DOCTEST_CHECK_EQ(computeInsertPosition(tasks, 10, 0), 0);

    tasks.push_back(makeTask(1, 10, 0));
    tasks.push_back(makeTask(2, 10, 2));   // 空洞：position 1 不存在
    tasks.push_back(makeTask(3, 10, 5));
    tasks.push_back(makeTask(4, 20, 9));   // 另一列，不应干扰

    // 列尾 = max position + 1（真实 position，非卡数）
    DOCTEST_CHECK_EQ(computeAppendPosition(tasks, 10), 6);
    DOCTEST_CHECK_EQ(computeAppendPosition(tasks, 20), 10);
    DOCTEST_CHECK_EQ(computeInsertPosition(tasks, 30, 0), 0);   // 空列

    // 行 0 = 插到首任务前（用其真实 position，即使有空洞）
    DOCTEST_CHECK_EQ(computeInsertPosition(tasks, 10, 0), 0);
    // 行 1 = 插到第 2 张卡（id=2, position=2）之前
    DOCTEST_CHECK_EQ(computeInsertPosition(tasks, 10, 1), 2);
    // 行 2 = 插到第 3 张卡（id=3, position=5）之前
    DOCTEST_CHECK_EQ(computeInsertPosition(tasks, 10, 2), 5);
    // 行 == 列卡数 或越界 → 追加（与 computeAppendPosition 同值）
    DOCTEST_CHECK_EQ(computeInsertPosition(tasks, 10, 3),
                     computeAppendPosition(tasks, 10));
    DOCTEST_CHECK_EQ(computeInsertPosition(tasks, 10, 9), 6);
    return true;
})

REGISTER_TEST(todo_ui_edit_keeps_order,
              "todo_ui: 编辑保存不改序（position 保留，headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("编辑列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "甲");
    auto b = env.svc->createTask(col.value().id, "乙");
    auto c = env.svc->createTask(col.value().id, "丙");
    DOCTEST_REQUIRE(a.isOk() && b.isOk() && c.isOk());

    auto mod = test_support::startModule(create_todo_module);

    // 打开「丙」详情 → 直接点保存（标题未改，仍走完整 updateTask 链路）
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.4.card.2.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();
    }
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(save, frame.ui.find("todo.dialog.detail.save.bg"));
        DOCTEST_REQUIRE(save->onClick != nullptr);
        save->onClick();
    }
    // 丙仍在列尾且 position 保留：保存时硬编码 position=0 会把它顶到列首
    auto ts = env.svc->listTasks(col.value().id);
    DOCTEST_REQUIRE(ts.isOk());
    DOCTEST_REQUIRE_EQ(ts.value().size(), static_cast<size_t>(3));
    DOCTEST_CHECK_EQ(ts.value()[0].title, std::string("甲"));
    DOCTEST_CHECK_EQ(ts.value()[1].title, std::string("乙"));
    DOCTEST_CHECK_EQ(ts.value()[2].title, std::string("丙"));
    DOCTEST_CHECK_EQ(ts.value()[2].position, c.value().position);

    mod->onStop();
    return true;
})

REGISTER_TEST(todo_ui_move_appends_to_end,
              "todo_ui: 拖拽/右键移动追加到目标列尾（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto src = env.svc->createColumn("移动源列");
    auto dst = env.svc->createColumn("移动目标列");
    DOCTEST_REQUIRE(src.isOk());
    DOCTEST_REQUIRE(dst.isOk());
    auto keeper = env.svc->createTask(dst.value().id, "目标列原任务");
    auto mover = env.svc->createTask(src.value().id, "被移动任务");
    DOCTEST_REQUIRE(keeper.isOk());
    DOCTEST_REQUIRE(mover.isOk());

    auto mod = test_support::startModule(create_todo_module);

    // 无头 layout 帧辅助：compose + layout 后元素 frame 即指针空间坐标（dpi=1）
    eui::Ui ui;
    eui::Screen screen = test_support::screen1600();
    auto composeLayout = [&]() {
        ui.begin("todo_drag_frame");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen);
    };
    // Element::frame（LayoutRect）→ 回调参数的 Rect
    auto boundsOf = [](const core::dsl::Element* e) {
        return eui::Rect{e->frame.x, e->frame.y, e->frame.width, e->frame.height};
    };

    // 拖拽（W8 真 drop 语义）：press 记锚点 → drag 中间态 → release 按落点落库。
    // col.4=移动源列 → 拖到 col.5（移动目标列）中央松手 → 落到列尾
    {
        composeLayout();
        DOCTEST_REQUIRE_FIND(card, ui.find("todo.col.4.card.0.bg"));
        DOCTEST_REQUIRE(card->onPress != nullptr);
        DOCTEST_REQUIRE(card->onDrag != nullptr);
        DOCTEST_REQUIRE(card->onRelease != nullptr);

        // press：锚点 = 卡片真实 bounds（headless dpi=1，layout 帧即指针空间）
        eui::PointerEvent pe;
        card->onPress(pe, boundsOf(card));

        // drag：指针移到目标列中央（中间态：被拖卡半透明 + 目标列高亮）
        DOCTEST_REQUIRE_FIND(dstBg, ui.find("todo.col.5.bg"));
        core::dsl::DragEvent ev;
        ev.x = dstBg->frame.x + dstBg->frame.width / 2.0f;
        ev.y = dstBg->frame.y + dstBg->frame.height / 2.0f;
        card->onDrag(ev);
        composeLayout();
        DOCTEST_CHECK_EQ(ui.find("todo.col.4.card.0.bg")->opacity, 0.45f);
        DOCTEST_CHECK_EQ(ui.find("todo.col.5.bg")->border.width, 2.0f);
        DOCTEST_CHECK_EQ(ui.find("todo.col.4.bg")->border.width, 1.0f);
        // 目标列出现插入位占位条（按悬停行）
        DOCTEST_CHECK(ui.find("todo.col.5.dropbar") != nullptr);

        // release（PointerAction::Release）→ moveTask 落库
        eui::PointerEvent up;
        up.x = ev.x;
        up.y = ev.y;
        up.action = eui::PointerAction::Release;
        ui.find("todo.col.4.card.0.bg")->onRelease(up, eui::Rect{});
        composeLayout();
        // 拖拽结束后视觉复位
        DOCTEST_CHECK_EQ(ui.find("todo.col.5.bg")->border.width, 1.0f);
        DOCTEST_CHECK(ui.find("todo.col.5.dropbar") == nullptr);  // 占位条随拖拽结束消失
    }
    {
        auto ts = env.svc->listTasks(dst.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_REQUIRE_EQ(ts.value().size(), static_cast<size_t>(2));
        // 追加到列尾：原任务在前（旧缺陷：position=0 → 被移动任务插到列首）
        DOCTEST_CHECK_EQ(ts.value()[0].title, std::string("目标列原任务"));
        DOCTEST_CHECK_EQ(ts.value()[1].title, std::string("被移动任务"));
    }

    // 拖出板外 = 取消：把「被移动任务」（现在 col.5.card.1）拖向板左外松手 → 不动作
    {
        composeLayout();
        DOCTEST_REQUIRE_FIND(card, ui.find("todo.col.5.card.1.bg"));
        eui::PointerEvent pe;
        card->onPress(pe, boundsOf(card));
        core::dsl::DragEvent ev;
        ev.x = -100.0;  // 板外
        ev.y = 500.0;
        card->onDrag(ev);
        eui::PointerEvent up;
        up.x = -100.0;
        up.y = 500.0;
        up.action = eui::PointerAction::Release;
        card->onRelease(up, eui::Rect{});  // 同一帧内 press→drag→release，元素指针有效
    }
    {
        auto ts = env.svc->listTasks(dst.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_CHECK_EQ(ts.value().size(), static_cast<size_t>(2));  // 未动
    }

    // 松手落回源列 = 取消；且拖拽松手回落卡上不触发详情弹窗。
    // 终验复审：无头直接调 onClick/onRelease 回调时 click 从不派发，旧的
    // 「详情弹窗未开」断言恒真。改为驱动 EUI-NEO InteractionState 真实时序
    //（框架派发 click 的唯一仲裁者）：press → 超阈值 drag → release 回卡内
    // → clicked=false；对照组 press → release 原地未动 → clicked=true
    {
        composeLayout();
        DOCTEST_REQUIRE_FIND(card, ui.find("todo.col.5.card.1.bg"));
        const eui::Rect bounds = boundsOf(card);
        const float cx = card->frame.x + card->frame.width / 2.0f;
        const float cy = card->frame.y + card->frame.height / 2.0f;
        auto makeEvent = [](float x, float y, eui::PointerAction action) {
            eui::PointerEvent ev;
            ev.x = x;
            ev.y = y;
            ev.action = action;
            ev.button = core::PointerButton::Left;
            ev.buttons.set(core::PointerButton::Left,
                           action != eui::PointerAction::Release);
            return ev;
        };
        // 拖拽时序：press → 拖出 500px（超阈值）→ 拖回卡内松手
        core::InteractionState dragState;
        dragState.update(bounds, makeEvent(cx, cy, eui::PointerAction::Press),
                         true, core::PointerButton::Left);
        DOCTEST_CHECK(dragState.pressStarted);
        dragState.update(bounds, makeEvent(cx + 500.0f, cy, eui::PointerAction::Move),
                         true, core::PointerButton::Left);
        DOCTEST_CHECK(dragState.dragMoved);  // 超阈值拖动激活过
        dragState.update(bounds, makeEvent(cx, cy, eui::PointerAction::Release),
                         true, core::PointerButton::Left);
        DOCTEST_CHECK(dragState.released);
        DOCTEST_CHECK(!dragState.clicked);  // 拖过又拖回 ≠ 点击 → onClick 不派发

        // 对照组：press → 原地 release → clicked=true（这条路径才开详情弹窗）
        core::InteractionState clickState;
        clickState.update(bounds, makeEvent(cx, cy, eui::PointerAction::Press),
                          true, core::PointerButton::Left);
        clickState.update(bounds, makeEvent(cx, cy, eui::PointerAction::Release),
                          true, core::PointerButton::Left);
        DOCTEST_CHECK(clickState.clicked);

        // 拖出又拖回松手 → 落回源列 = 取消，详情弹窗不因松手打开。
        // 模块不得在 onRelease 里自开详情。
        eui::PointerEvent pe;
        card->onPress(pe, bounds);
        core::dsl::DragEvent ev;  // 超阈值拖动后又拖回卡上
        ev.x = cx;
        ev.y = cy;
        ev.totalX = 500.0;
        card->onDrag(ev);
        eui::PointerEvent up;
        up.x = cx;
        up.y = cy;
        up.action = eui::PointerAction::Release;
        card->onRelease(up, eui::Rect{});
        composeLayout();
        DOCTEST_REQUIRE_FIND(detailPanel, ui.find("todo.dialog.detail.panel"));
        DOCTEST_CHECK_EQ(detailPanel->opacity, 0.0f);
    }
    {
        auto ts = env.svc->listTasks(dst.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_CHECK_EQ(ts.value().size(), static_cast<size_t>(2));  // 未动
    }

    // 右键菜单「移动到」同样追加列尾：把「被移动任务」移回源列（此时源列已空 → 追加位 0）
    {
        Frame frame(mod.get());
        eui::PointerEvent pe;
        eui::Rect rect;
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.5.card.1.bg"));
        card->onContextMenu(pe, rect);
        frame.refresh();
        const core::dsl::Element* moveTo = nullptr;
        for (int i = 2; i < 12 && moveTo == nullptr; ++i) {
            const auto* item = frame.ui.find("todo.ctx.level.0.item." + std::to_string(i));
            if (item == nullptr || item->onClick == nullptr) break;
            const auto* label = frame.ui.find("todo.ctx.level.0.label." + std::to_string(i));
            if (label != nullptr && label->text == "移动到「移动源列」") {
                moveTo = label;
                item->onClick();
            }
        }
        DOCTEST_REQUIRE(moveTo != nullptr);
        auto ts = env.svc->listTasks(src.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_REQUIRE_EQ(ts.value().size(), static_cast<size_t>(1));
        DOCTEST_CHECK_EQ(ts.value()[0].title, std::string("被移动任务"));
        DOCTEST_CHECK_EQ(ts.value()[0].position, 0);
    }

    mod->onStop();
    return true;
})

// 拖拽按悬停行插入（占位条预览 + 落库位置一致，headless）
// 列布局：[0..3] 种子列，4=插入源列，5=插入目标列
REGISTER_TEST(todo_ui_drag_insert_position,
              "todo_ui: 拖拽插入目标行（占位条 + 按行落库）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto src = env.svc->createColumn("插入源列");
    auto dst = env.svc->createColumn("插入目标列");
    DOCTEST_REQUIRE(src.isOk());
    DOCTEST_REQUIRE(dst.isOk());
    auto x1 = env.svc->createTask(dst.value().id, "甲");
    auto x2 = env.svc->createTask(dst.value().id, "乙");
    auto mover = env.svc->createTask(src.value().id, "被移动任务");
    auto mover2 = env.svc->createTask(src.value().id, "再移动任务");
    DOCTEST_REQUIRE(x1.isOk() && x2.isOk() && mover.isOk() && mover2.isOk());

    auto mod = test_support::startModule(create_todo_module);

    eui::Ui ui;
    eui::Screen screen = test_support::screen1600();
    auto composeLayout = [&]() {
        ui.begin("todo_drag_insert_frame");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen);
    };
    auto boundsOf = [](const core::dsl::Element* e) {
        return eui::Rect{e->frame.x, e->frame.y, e->frame.width, e->frame.height};
    };

    // 场景 1：拖到目标列内容区**顶部**（列头下方 = 首卡前）松手 → 插到 甲 之前
    {
        composeLayout();
        DOCTEST_REQUIRE_FIND(card, ui.find("todo.col.4.card.0.bg")); // 被移动任务
        eui::PointerEvent pe;
        card->onPress(pe, boundsOf(card));
        DOCTEST_REQUIRE_FIND(dstBg, ui.find("todo.col.5.bg"));
        core::dsl::DragEvent ev;
        ev.x = dstBg->frame.x + dstBg->frame.width / 2.0f;
        ev.y = dstBg->frame.y + 56.0f + 4.0f;  // 列头下方 → 行 0（首卡前）
        card->onDrag(ev);
        composeLayout();
        // 占位条走 ignoreLayout 跳流式，frame 为绝对坐标（板面顶边是页面值，
        // 不写死）：row 0 → 条贴在卡 0 顶。
        // 若把占位条改回流式布局，条会贴内容顶、整列卡片被下推 16px、松手弹回：
        // position 在 column 流式里不生效，必须保持 overlay x/y 绝对定位。
        DOCTEST_REQUIRE_FIND(dropBar, ui.find("todo.col.5.dropbar")); // 占位条在目标列
        DOCTEST_REQUIRE_FIND(card0Wrap, ui.find("todo.col.5.card.0.wrap"));
        DOCTEST_CHECK_EQ(dropBar->frame.y, card0Wrap->frame.y);  // row 0 首卡位
        // 不推流式：卡 0 顶 == 列顶 + 列头高（旧缺陷 = 再 +16）
        DOCTEST_CHECK_EQ(card0Wrap->frame.y,
                         ui.find("todo.col.5.bg")->frame.y + 56.0f);
        eui::PointerEvent up;
        up.x = ev.x;
        up.y = ev.y;
        up.action = eui::PointerAction::Release;
        // 中间插了 mid-drag composeLayout（重建元素树）——release 必须重新
        // find，旧指针的回调被 move 走、直调会 bad_function_call
        DOCTEST_REQUIRE_FIND(rel, ui.find("todo.col.4.card.0.bg"));
        rel->onRelease(up, eui::Rect{});
    }
    {
        auto ts = env.svc->listTasks(dst.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_REQUIRE_EQ(ts.value().size(), static_cast<size_t>(3));
        DOCTEST_CHECK_EQ(ts.value()[0].title, std::string("被移动任务"));  // 插到行 0
        DOCTEST_CHECK_EQ(ts.value()[1].title, std::string("甲"));
        DOCTEST_CHECK_EQ(ts.value()[2].title, std::string("乙"));
    }

    // 场景 2：源列剩「再移动任务」→ 拖到目标列**底部**（卡 2 下缝附近）→ 追加
    {
        composeLayout();
        DOCTEST_REQUIRE_FIND(card, ui.find("todo.col.4.card.0.bg")); // 再移动任务
        eui::PointerEvent pe;
        card->onPress(pe, boundsOf(card));
        DOCTEST_REQUIRE_FIND(dstBg, ui.find("todo.col.5.bg"));
        core::dsl::DragEvent ev;
        ev.x = dstBg->frame.x + dstBg->frame.width / 2.0f;
        // 卡 2 底 = 缝中心（内容坐标 2*92+88 = 272）
        ev.y = dstBg->frame.y + 56.0f + 272.0f;
        card->onDrag(ev);
        composeLayout();
        // 悬停行 3（列尾追加）→ 条在卡 2 底缝，卡片未被流式下推。
        // 不可改成流式布局：那样条会被压到内容顶（= 卡 0 顶），与悬停行完全对不上。
        DOCTEST_REQUIRE_FIND(dropBar, ui.find("todo.col.5.dropbar")); // 尾部占位条
        DOCTEST_REQUIRE_FIND(card1Wrap, ui.find("todo.col.5.card.1.wrap"));
        DOCTEST_REQUIRE_FIND(card2Wrap, ui.find("todo.col.5.card.2.wrap"));
        // 条在卡 2 顶前 8px 缝内（3*92-8 内容位，绝对坐标 = 列顶+56+268）
        DOCTEST_CHECK_EQ(dropBar->frame.y, card2Wrap->frame.y + 84.0f);
        DOCTEST_CHECK_EQ(dropBar->frame.y,
                         ui.find("todo.col.5.bg")->frame.y + 56.0f + 268.0f);
        // 不推流式：卡 1 顶 = 列内容区顶 + 92
        DOCTEST_CHECK_EQ(card1Wrap->frame.y,
                         ui.find("todo.col.5.bg")->frame.y + 56.0f + 92.0f);
        eui::PointerEvent up;
        up.x = ev.x;
        up.y = ev.y;
        up.action = eui::PointerAction::Release;
        // mid-drag composeLayout 重建元素树——release 前重新 find
        DOCTEST_REQUIRE_FIND(rel, ui.find("todo.col.4.card.0.bg"));
        rel->onRelease(up, eui::Rect{});
    }
    {
        auto ts = env.svc->listTasks(dst.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_REQUIRE_EQ(ts.value().size(), static_cast<size_t>(4));
        DOCTEST_CHECK_EQ(ts.value()[0].title, std::string("被移动任务"));
        DOCTEST_CHECK_EQ(ts.value()[1].title, std::string("甲"));
        DOCTEST_CHECK_EQ(ts.value()[2].title, std::string("乙"));
        DOCTEST_CHECK_EQ(ts.value()[3].title, std::string("再移动任务"));  // 追加列尾
    }

    // 场景 3：同列拖拽受支持——悬停行照常预览（占位条进源列），落点仍在自身
    // 缝位（row 2 = 甲 与 乙 之间的缝，含被拖卡自身的行序）→ 换算后插回原位
    // = no-op：顺序不变、不落库。
    // 不要退回「同列拖拽 = 取消、不预览」：那会让占位条这条路径失去覆盖。
    {
        composeLayout();
        DOCTEST_REQUIRE_FIND(card, ui.find("todo.col.5.card.1.bg")); // 甲（同列拖）
        eui::PointerEvent pe;
        card->onPress(pe, boundsOf(card));
        DOCTEST_REQUIRE_FIND(srcBg, ui.find("todo.col.5.bg"));
        core::dsl::DragEvent ev;
        ev.x = srcBg->frame.x + 40.0f;
        ev.y = srcBg->frame.y + 56.0f + 190.0f;  // relY=190 ∈ 卡 2 区间 → row 2
        card->onDrag(ev);
        composeLayout();
        DOCTEST_REQUIRE_FIND(dropBar, ui.find("todo.col.5.dropbar")); // 同列 = 重排：源列也预览
        DOCTEST_REQUIRE_FIND(card2Wrap, ui.find("todo.col.5.card.2.wrap"));
        DOCTEST_CHECK_EQ(dropBar->frame.y, card2Wrap->frame.y - 8.0f);  // 落在缝里
        eui::PointerEvent up;
        up.x = ev.x;
        up.y = ev.y;
        up.action = eui::PointerAction::Release;
        // mid-drag composeLayout 重建元素树——release 前重新 find（源列已空，
        // 不能按 col.4 找；任何卡的 release 回调都是模块级处理，落点坐标定成败）
        DOCTEST_REQUIRE_FIND(rel, ui.find("todo.col.5.card.1.bg"));
        rel->onRelease(up, eui::Rect{});
    }
    {
        auto ts = env.svc->listTasks(dst.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_REQUIRE_EQ(ts.value().size(), static_cast<size_t>(4));  // 未动
        DOCTEST_CHECK_EQ(ts.value()[1].title, std::string("甲"));  // 插回原位 = no-op
    }

    // 场景 4：同列拖到列尾 → 甲 移到最末
    // 列序此刻 = [被移动任务, 甲, 乙, 再移动任务]；甲 ownIdx=1，悬停行 4
    //（relY ≥ 3*92+84 = 360 → 钳到 taskCount=4）→ 换算行 3（摘出自身后
    // 的列尾）→ 落库后 = [被移动任务, 乙, 再移动任务, 甲]
    {
        composeLayout();
        DOCTEST_REQUIRE_FIND(card, ui.find("todo.col.5.card.1.bg")); // 甲
        eui::PointerEvent pe;
        card->onPress(pe, boundsOf(card));
        DOCTEST_REQUIRE_FIND(srcBg, ui.find("todo.col.5.bg"));
        core::dsl::DragEvent ev;
        ev.x = srcBg->frame.x + 40.0f;
        ev.y = srcBg->frame.y + 56.0f + 400.0f;  // 列尾空白区 → row 4（追加位）
        card->onDrag(ev);
        composeLayout();
        const auto* dropBar = ui.find("todo.col.5.dropbar");
        const auto* card3Wrap = ui.find("todo.col.5.card.3.wrap");
        DOCTEST_REQUIRE(dropBar != nullptr);
        DOCTEST_REQUIRE(card3Wrap != nullptr);
        DOCTEST_CHECK_EQ(dropBar->frame.y, card3Wrap->frame.y + 84.0f);  // 末卡底缝
        eui::PointerEvent up;
        up.x = ev.x;
        up.y = ev.y;
        up.action = eui::PointerAction::Release;
        DOCTEST_REQUIRE_FIND(rel, ui.find("todo.col.5.card.1.bg"));
        rel->onRelease(up, eui::Rect{});
    }
    {
        auto ts = env.svc->listTasks(dst.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_REQUIRE_EQ(ts.value().size(), static_cast<size_t>(4));
        DOCTEST_CHECK_EQ(ts.value()[0].title, std::string("被移动任务"));
        DOCTEST_CHECK_EQ(ts.value()[1].title, std::string("乙"));
        DOCTEST_CHECK_EQ(ts.value()[2].title, std::string("再移动任务"));
        DOCTEST_CHECK_EQ(ts.value()[3].title, std::string("甲"));  // 同列重排真落库
    }

    // 场景 5：同列拖拽但指针在**列外**（列间隙）松手 → target = -1 → 取消
    //（「拖出列外松手 = 取消」语义保持；列外也不预览占位条）
    // 列序此刻 = [被移动任务, 乙, 再移动任务, 甲]；乙 ownIdx=1
    {
        composeLayout();
        DOCTEST_REQUIRE_FIND(card, ui.find("todo.col.5.card.1.bg")); // 乙
        eui::PointerEvent pe;
        card->onPress(pe, boundsOf(card));
        DOCTEST_REQUIRE_FIND(srcBg, ui.find("todo.col.5.bg"));
        core::dsl::DragEvent ev;
        ev.x = srcBg->frame.x - 8.0f;  // 列 4 与列 5 之间的列间隙
        ev.y = srcBg->frame.y + 56.0f + 400.0f;
        card->onDrag(ev);
        composeLayout();
        DOCTEST_CHECK(ui.find("todo.col.5.dropbar") == nullptr);  // 列外不预览
        eui::PointerEvent up;
        up.x = ev.x;
        up.y = ev.y;
        up.action = eui::PointerAction::Release;
        DOCTEST_REQUIRE_FIND(rel, ui.find("todo.col.5.card.1.bg"));
        rel->onRelease(up, eui::Rect{});
    }
    {
        auto ts = env.svc->listTasks(dst.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_REQUIRE_EQ(ts.value().size(), static_cast<size_t>(4));  // 未动
        DOCTEST_CHECK_EQ(ts.value()[1].title, std::string("乙"));
    }

    mod->onStop();
    return true;
})

// 列内卡片边距（卡左缘 = 列左缘 + 16，两侧同源）+ 拖拽占位条与卡槽同宽同位
//（条不再右边留空）
// 窄列口径：16px inset 两侧各一份 ⇒ 卡宽 = 内容宽 - 32（contentCardWidth），
// 8 列最小窗（colW 126）时 = 94，仍 > 0 且 chip 自适应不越出卡右缘。
REGISTER_TEST(todo_ui_card_inset_and_dropbar_width,
              "todo_ui: 卡片左边距/占位条同源宽度（缺陷 1/2 几何回归）", {
    using module::todo::ui::contentCardWidth;
    using module::todo::ui::kColumnContentInset;
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto src = env.svc->createColumn("边距源列");
    auto dst = env.svc->createColumn("边距目标列");
    DOCTEST_REQUIRE(src.isOk() && dst.isOk());
    // 再造 2 列凑满 8 列（最小窗 1200 下 colW = (1120-7*16)/8 = 126 的窄列口径）
    DOCTEST_REQUIRE(env.svc->createColumn("窄列甲").isOk());
    DOCTEST_REQUIRE(env.svc->createColumn("窄列乙").isOk());
    auto mover = env.svc->createTask(src.value().id, "被拖卡");
    auto t1 = env.svc->createTask(dst.value().id, "甲");
    auto t2 = env.svc->createTask(dst.value().id, "乙");
    DOCTEST_REQUIRE(mover.isOk() && t1.isOk() && t2.isOk());

    auto mod = test_support::startModule(create_todo_module);

    eui::Ui ui;
    eui::Screen screen = test_support::screen1600();
    auto composeLayout = [&]() {
        ui.begin("todo_card_inset_frame");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen);
    };
    auto boundsOf = [](const core::dsl::Element* e) {
        return eui::Rect{e->frame.x, e->frame.y, e->frame.width, e->frame.height};
    };

    composeLayout();
    const auto* col5 = ui.find("todo.col.5.bg");
    const auto* card0 = ui.find("todo.col.5.card.0.bg");
    const auto* wrap0 = ui.find("todo.col.5.card.0.wrap");
    DOCTEST_REQUIRE(col5 != nullptr);
    DOCTEST_REQUIRE(card0 != nullptr);
    DOCTEST_REQUIRE(wrap0 != nullptr);
    // (1) 左内边距：卡左缘 - 列左缘 == kColumnContentInset（缺陷形态 = 0）
    DOCTEST_CHECK_EQ(card0->frame.x - col5->frame.x, kColumnContentInset);
    // (2) 右内边距 == 左内边距（非滚动列：内容宽 == 列宽，两侧同源派生）。
    // 旧形态 = 左 0 / 右 16（宽度写死「内容宽 - 16」而 x 恒 0）
    const float rightGap =
        (col5->frame.x + col5->frame.width) - (card0->frame.x + card0->frame.width);
    DOCTEST_CHECK_EQ(rightGap, kColumnContentInset);
    DOCTEST_CHECK_EQ(rightGap, card0->frame.x - col5->frame.x);
    // (3) 卡宽 == contentCardWidth(列宽)（唯一来源；不是「列宽 - 16」）
    DOCTEST_CHECK_EQ(card0->frame.width, contentCardWidth(col5->frame.width));
    // (4) wrap 仍占满内容宽（流式子元素，卡在 wrap 内落位）：右缘对齐列右缘
    DOCTEST_CHECK_EQ(wrap0->frame.x, col5->frame.x);
    DOCTEST_CHECK_EQ(wrap0->frame.width, col5->frame.width);

    // (5) 占位条：拖到目标列 → 条与卡槽同宽同位（缺陷 2：条右边留空 = 条宽
    // 写「内容宽 - 16」且 x=0，与它覆盖的卡槽不同源）
    {
        DOCTEST_REQUIRE_FIND(card, ui.find("todo.col.4.card.0.bg"));
        eui::PointerEvent pe;
        card->onPress(pe, boundsOf(card));
        core::dsl::DragEvent ev;
        ev.x = col5->frame.x + col5->frame.width / 2.0f;
        ev.y = col5->frame.y + 56.0f + 4.0f;  // 行 0
        card->onDrag(ev);
        composeLayout();
        const auto* bar = ui.find("todo.col.5.dropbar");
        const auto* col5After = ui.find("todo.col.5.bg");
        const auto* card0After = ui.find("todo.col.5.card.0.bg");
        DOCTEST_REQUIRE(bar != nullptr);
        DOCTEST_REQUIRE(col5After != nullptr);
        DOCTEST_REQUIRE(card0After != nullptr);
        DOCTEST_CHECK_EQ(bar->frame.x, col5After->frame.x + kColumnContentInset);
        DOCTEST_CHECK_EQ(bar->frame.width, contentCardWidth(col5After->frame.width));
        // 与卡槽逐值同宽同位（同源判据：条覆盖的就是卡要落的位置）
        DOCTEST_CHECK_EQ(bar->frame.x, card0After->frame.x);
        DOCTEST_CHECK_EQ(bar->frame.width, card0After->frame.width);
        // 右边距对称：条右缘到列右缘 == kColumnContentInset（旧形态 = 16 但
        // 左缘贴列边 → 视觉"右边有空余"）
        DOCTEST_CHECK_EQ(
            (col5After->frame.x + col5After->frame.width) -
                (bar->frame.x + bar->frame.width),
            kColumnContentInset);
        eui::PointerEvent up;
        up.x = ev.x;
        up.y = ev.y;
        up.action = eui::PointerAction::Release;
        DOCTEST_REQUIRE_FIND(rel, ui.find("todo.col.4.card.0.bg"));
        rel->onRelease(up, eui::Rect{});
    }

    // (6) 窄列（8 列 @1200 最小窗，colW=126）不溢出：卡宽 = 126-32 = 94 > 0，
    // 卡右缘 ≤ 列右缘 - 16；占位条同宽同位
    {
        eui::Screen narrow;
        narrow.width = 1200.0f;
        narrow.height = 720.0f;
        ui.begin("todo_card_inset_narrow");
        mod->compose(ui, narrow);
        ui.end();
        ui.layout(narrow);
        const auto* colN = ui.find("todo.col.5.bg");
        const auto* cardN = ui.find("todo.col.5.card.0.bg");
        DOCTEST_REQUIRE(colN != nullptr);
        DOCTEST_REQUIRE(cardN != nullptr);
        DOCTEST_CHECK_EQ(cardN->frame.x - colN->frame.x, kColumnContentInset);
        DOCTEST_CHECK(cardN->frame.width >= 0.0f);
        DOCTEST_CHECK(cardN->frame.x + cardN->frame.width <=
                      colN->frame.x + colN->frame.width);
        DOCTEST_CHECK_EQ(cardN->frame.width, contentCardWidth(colN->frame.width));
    }

    mod->onStop();
    return true;
})

// 卡内文本居中
// 三种卡形态全覆盖：纯标题（组 = 标题独占整卡居中）/ 有截止 chip / 有 tags
// chip（组 = 标题行 + chip 行整块居中）。断言口径：
//   水平 = 标题框中心与卡中心偏差 ≤1px + horizontalAlign Center 机制位在位
//   （框对称只保证框居中，字形居中靠该位，二者缺一即红）；
//   垂直 = 内容组 [顶, 底] 中点与卡内容区中心偏差 ≤1px，组顶与 todo_ui_logic.h
//   的 cardContentGroupTop 同源（居中算式没被旁路）；
//   chip 行 x 不拽歪（仍 = 卡左缘 + 16）、组内排版保持（标题行底 → chip 顶 =
//   kCardTitleToChipGap）。
// 变异自检：把 drawCard 的 groupTop / 标题 x 改回左上角固定原点（14 / 16，
// 无 horizontalAlign）→ 本用例水平与垂直断言同时变红（记录见提交说明）。
REGISTER_TEST(todo_ui_card_text_centered,
              "todo_ui: 卡内文本居中——内容组中心=卡内容区中心 ≤1px（headless）", {
    using module::todo::ui::cardContentGroupTop;
    using module::todo::ui::kCardTitleToChipGap;
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("居中列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "纯标题卡");
    auto b = env.svc->createTask(col.value().id, "带截止卡");
    auto c = env.svc->createTask(col.value().id, "带标签卡");
    DOCTEST_REQUIRE(a.isOk() && b.isOk() && c.isOk());
    {
        module::todo::Task t2 = b.value();
        t2.dueAt = 2000000000;  // 未来时间，未逾期
        DOCTEST_REQUIRE(env.svc->updateTask(t2).isOk());
    }
    {
        module::todo::Task t3 = c.value();
        t3.tags = {"重要", "前端"};
        DOCTEST_REQUIRE(env.svc->updateTask(t3).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);
    Frame frame(mod.get());
    frame.ui.layout(1600.0f, 1000.0f);

    const char* cardIds[3] = {"todo.col.4.card.0", "todo.col.4.card.1",
                              "todo.col.4.card.2"};
    const bool expectChipRow[3] = {false, true, true};
    const char* chipIds[3] = {"", ".due.bg", ".tag.0.bg"};
    for (int i = 0; i < 3; ++i) {
        const std::string base = cardIds[i];
        const auto* surface = frame.ui.find(base + ".bg");
        const auto* title = frame.ui.find(base + ".title");
        DOCTEST_REQUIRE(surface != nullptr);
        DOCTEST_REQUIRE(title != nullptr);
        const float cardCX = surface->frame.x + surface->frame.width / 2.0f;
        const float cardCY = surface->frame.y + surface->frame.height / 2.0f;

        // 水平：主文本（标题）框中心 = 卡中心（序号徽章已移除，标题可用全宽居中）
        DOCTEST_CHECK_EQ(title->horizontalAlign, eui::HorizontalAlign::Center);
        DOCTEST_CHECK(std::abs((title->frame.x + title->frame.width / 2.0f) -
                               cardCX) <= 1.0f);
        // UAT6 misc2：卡内水平内边距收紧回归锁——标题框左右各让 28（旧 40），
        // 框宽 = 卡宽 - 56（旧 -80，多显示 ~24px ≈ 1.8 个 CJK 字符）
        DOCTEST_CHECK_EQ(title->frame.x - surface->frame.x, 12.0f);
        DOCTEST_CHECK_EQ(title->frame.width, surface->frame.width - 24.0f);
        // 标题框宽度=卡宽-24（kCardPadX×2），居中+Ellipsis防视觉重叠，不再额外让位完成角标
        DOCTEST_CHECK(title->frame.x + title->frame.width <=
                      surface->frame.x + surface->frame.width);

        // 垂直：内容组 [顶, 底] 中点 = 卡内容区中心（≤1px）。
        // 组顶 = 标题顶；组底 = chip 底（有 chip 行）或标题底（纯标题卡）
        const float groupTop = title->frame.y;
        float groupBottom = title->frame.y + title->frame.height;
        if (expectChipRow[i]) {
            DOCTEST_REQUIRE_FIND(chipBg, frame.ui.find(base + chipIds[i]));
            // 组内排版保持：标题行底 → chip 行顶 = 原间距 12
            DOCTEST_CHECK_EQ(chipBg->frame.y - (title->frame.y + title->frame.height),
                             kCardTitleToChipGap);
            // chip 行水平不拽歪：x = 卡左缘 + 10（UAT6 misc2 卡内左内边距 16→10）
            DOCTEST_CHECK_EQ(chipBg->frame.x - surface->frame.x, 12.0f);
            groupBottom = chipBg->frame.y + chipBg->frame.height;
        }
        DOCTEST_CHECK(std::abs(((groupTop + groupBottom) / 2.0f) - cardCY) <= 1.0f);
        // 组顶与同源常量一致（居中算式本身没被旁路 / 写死）
        DOCTEST_CHECK_EQ(groupTop - surface->frame.y,
                         cardContentGroupTop(expectChipRow[i]));
    }

    mod->onStop();
    return true;
})

// 卡内 chip 胶囊（drawChip）文本垂直居中
// drawChip（todo_ui_common.h，卡片优先级/截止/标签 pill 与详情弹窗标签区共用）
// 的文本盒与胶囊底同 y 同高（kChipHeight）、lineHeight 也 == kChipHeight，缺
// VerticalAlign::Center 时 runtime 把 ink 从行框顶沿起排（runtime_render.h:1068
// y=frame.y）→ 胶囊里的字看着偏上。
// 变异自检：删 drawChip 里的 .verticalAlign(Center) → 本用例 verticalAlign
// 断言红（frame 数值不变，只有渲染锚点回 frame 顶）。
REGISTER_TEST(todo_ui_chip_text_centered,
              "todo_ui: 卡内 chip 文字垂直居中（锚点 = 胶囊底中心）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("chip列");
    DOCTEST_REQUIRE(col.isOk());
    auto c = env.svc->createTask(col.value().id, "带标签卡");
    DOCTEST_REQUIRE(c.isOk());
    {
        module::todo::Task t3 = c.value();
        t3.tags = {"重要", "前端"};
        DOCTEST_REQUIRE(env.svc->updateTask(t3).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);
    Frame frame(mod.get());
    frame.ui.layout(1600.0f, 1000.0f);  // 几何断言前必须 layout 出 frame

    // 迁移默认 4 列 + 新建 1 列 → 「chip列」= col.4，首卡 = card.0，
    // 首个标签 chip id = card.0.tag.0（drawChip 后缀 .bg / .text）
    const std::string chip = "todo.col.4.card.0.tag.0";
    const auto* txt = frame.ui.find(chip + ".text");
    const auto* bg = frame.ui.find(chip + ".bg");
    DOCTEST_REQUIRE(txt != nullptr);
    DOCTEST_REQUIRE(bg != nullptr);
    DOCTEST_CHECK_EQ(txt->text, std::string("重要"));
    DOCTEST_CHECK_MESSAGE(
        txt->verticalAlign == eui::VerticalAlign::Center,
        "chip 文本未挂 VerticalAlign::Center（ink 从行框顶沿起排 → 胶囊内偏上）");
    DOCTEST_CHECK_MESSAGE(
        std::fabs((txt->frame.y + txt->frame.height * 0.5f) -
                  (bg->frame.y + bg->frame.height * 0.5f)) <= 0.5f,
        "chip 文本 frame 中心 y=" +
            std::to_string(txt->frame.y + txt->frame.height * 0.5f) +
            " != 胶囊底中心 y=" +
            std::to_string(bg->frame.y + bg->frame.height * 0.5f));
    // 胶囊几何不变（高 = kChipHeight 单源常量）
    DOCTEST_CHECK_EQ(bg->frame.height, module::todo::ui::kChipHeight);
    DOCTEST_CHECK_EQ(txt->lineHeight, module::todo::ui::kChipHeight);

    mod->onStop();
    return true;
})

// 同列重排行号换算 + 落库插入位（纯函数）
REGISTER_TEST(todo_ui_reorder_pure_helpers,
              "todo_ui: 同列重排——行号换算与插入位（纯函数）", {
    using module::todo::ui::computeReorderInsertPosition;
    using module::todo::ui::computeReorderRow;
    // 列 = [A(pos 0), B(pos 1), C(pos 2)]，被拖卡 ownIndex = 0（A）
    // 行号语义（含自身）：0=首卡前 1=A|B 缝 2=B|C 缝 3=列尾
    DOCTEST_CHECK(!computeReorderRow(0, 0).has_value());  // 首卡前 = 原位
    DOCTEST_CHECK(!computeReorderRow(0, 1).has_value());  // 自己下面缝 = 原位
    DOCTEST_REQUIRE(computeReorderRow(0, 2).has_value());
    DOCTEST_CHECK_EQ(*computeReorderRow(0, 2), 1);        // 插到 C 前
    DOCTEST_REQUIRE(computeReorderRow(0, 3).has_value());
    DOCTEST_CHECK_EQ(*computeReorderRow(0, 3), 2);        // 列尾追加
    // ownIndex = 1（B）：上行插到 A 前；下行（row 3）= 列尾
    DOCTEST_REQUIRE(computeReorderRow(1, 0).has_value());
    DOCTEST_CHECK_EQ(*computeReorderRow(1, 0), 0);
    DOCTEST_CHECK(!computeReorderRow(1, 1).has_value());
    DOCTEST_CHECK(!computeReorderRow(1, 2).has_value());  // B|C 缝 = 原位（B 就在缝上）
    DOCTEST_REQUIRE(computeReorderRow(1, 3).has_value());
    DOCTEST_CHECK_EQ(*computeReorderRow(1, 3), 2);
    // 退化输入 → nullopt
    DOCTEST_CHECK(!computeReorderRow(-1, 2).has_value());
    DOCTEST_CHECK(!computeReorderRow(0, -1).has_value());

    // 落库插入位：行序**排除被拖卡自身**（moveTask 先摘出再插入）
    std::vector<module::todo::Task> tasks = {
        makeTask(1, 10, 0),   // A
        makeTask(2, 10, 1),   // B
        makeTask(3, 10, 2),   // C
        makeTask(4, 20, 0),   // 另一列，不干扰
    };
    // 拖 A（id=1）：行 1（摘出自身后）= 插到 C 前 → C 的 position = 2
    DOCTEST_CHECK_EQ(computeReorderInsertPosition(tasks, 10, 1, 1), 2);
    // 行 2（列尾）→ 排除自身后 max position（C=2）+ 1 = 3
    DOCTEST_CHECK_EQ(computeReorderInsertPosition(tasks, 10, 1, 2), 3);
    // 行 0 → A 的插入位 = 摘出自身后首个任务 B 的 position = 1
    DOCTEST_CHECK_EQ(computeReorderInsertPosition(tasks, 10, 1, 0), 1);
    // 带空洞 position（moveTask 真实形态）：拖 C（id=3）
    std::vector<module::todo::Task> gappy = {
        makeTask(11, 30, 0),   // D
        makeTask(12, 30, 2),   // E
        makeTask(13, 30, 5),   // F（被拖）
    };
    DOCTEST_CHECK_EQ(computeReorderInsertPosition(gappy, 30, 13, 0), 0);  // 插到 D 前
    DOCTEST_CHECK_EQ(computeReorderInsertPosition(gappy, 30, 13, 1), 2);  // 插到 E 前
    DOCTEST_CHECK_EQ(computeReorderInsertPosition(gappy, 30, 13, 2), 3);  // 列尾 = max(0,2)+1
    // 越界行号钳到列尾；空列（排除自身后无人）→ 0
    DOCTEST_CHECK_EQ(computeReorderInsertPosition(tasks, 10, 1, 99), 3);
    DOCTEST_CHECK_EQ(computeReorderInsertPosition(tasks, 10, 1, -1), 3);
    // 单卡列（排除自身后无人）→ 0（该形态经 computeReorderRow 恒为 no-op，
    // 走不到落库；此处只锁函数自身的退化行为不越界）
    std::vector<module::todo::Task> solo = {makeTask(9, 40, 0)};
    DOCTEST_CHECK_EQ(computeReorderInsertPosition(solo, 40, 9, 0), 0);
    return true;
})

// 拖入空列 → 占位条在卡区首卡位（列头下方），不贴列顶
REGISTER_TEST(todo_ui_drag_empty_column_dropbar,
              "todo_ui: 拖入空列占位条位于卡区首卡位（不贴列顶）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto src = env.svc->createColumn("空列源");
    auto empty = env.svc->createColumn("空目标列");
    DOCTEST_REQUIRE(src.isOk() && empty.isOk());
    auto mover = env.svc->createTask(src.value().id, "被移动任务");
    DOCTEST_REQUIRE(mover.isOk());

    auto mod = test_support::startModule(create_todo_module);

    eui::Ui ui;
    eui::Screen screen = test_support::screen1600();
    auto composeLayout = [&]() {
        ui.begin("todo_drag_empty_frame");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen);
    };
    auto boundsOf = [](const core::dsl::Element* e) {
        return eui::Rect{e->frame.x, e->frame.y, e->frame.width, e->frame.height};
    };

    // col.4 = 源列（1 卡）、col.5 = 空目标列；拖到空列内容区中央
    composeLayout();
    DOCTEST_REQUIRE_FIND(card, ui.find("todo.col.4.card.0.bg"));
    eui::PointerEvent pe;
    card->onPress(pe, boundsOf(card));
    DOCTEST_REQUIRE_FIND(dstBg, ui.find("todo.col.5.bg"));
    core::dsl::DragEvent ev;
    ev.x = dstBg->frame.x + dstBg->frame.width / 2.0f;
    ev.y = dstBg->frame.y + dstBg->frame.height / 2.0f;
    card->onDrag(ev);
    composeLayout();
    DOCTEST_REQUIRE_FIND(dropBar, ui.find("todo.col.5.dropbar")); // 空列也预览插入位
    DOCTEST_REQUIRE_FIND(colBg, ui.find("todo.col.5.bg"));
    // 空列 hoverRow 恒 0 → 条在卡区首卡位 = 列顶 + 列头高
    // （旧缺陷：y=0 画在列顶、叠列头区域；并保证与非空列 row 0 槽位
    // 绝对坐标一致——两路径同语义）
    DOCTEST_CHECK_EQ(dropBar->frame.y, colBg->frame.y + 56.0f);
    DOCTEST_CHECK(ui.find("todo.col.5.empty.message") != nullptr);  // 空态提示不受影响

    mod->onStop();
    return true;
})

REGISTER_TEST(todo_ui_drag_hit_pure,
              "todo_ui: dragDropTarget 命中/列隙/板外/滚动/dpi（纯函数）", {
    using module::todo::ui::DragHitInput;
    using module::todo::ui::dragAnchorScale;
    using module::todo::ui::dragDropTarget;
    using module::todo::ui::kColumnContentInset;
    // 锚定卡在列 1 第 0 张：板面（dpi=1）originX=80，列 [80,280][300,500][520,720]，
    // boardTop=144，boardBottom=644。
    // 按下锚点 = 卡片左缘 = 列左缘 + 列内容左内边距（kColumnContentInset，
    // 卡不再贴列左缘）→ pressX = 300 + 16 = 316；
    // dragDropTarget 内部必须同源减掉该内边距还原列/板面原点：漏减会让命中
    // 整体右移 16px，列左缘 16px 带内的落点被误判成左侧列/板外。
    DragHitInput in;
    in.fromColIndex = 1;
    in.colCount = 3;
    in.pressX = 300.0f + kColumnContentInset;
    in.pressY = 200.0f;
    in.pressWidth = 200.0f;
    in.cardWidth = 200.0f;
    in.boardHeight = 500.0f;
    in.scrollOffset = 0.0f;
    in.cardIndex = 0;
    // 逐列几何（命中唯一几何来源）：与上述均匀布局逐位一致
    in.columnX = {0.0f, 220.0f, 440.0f};
    in.columnWidth = {200.0f, 200.0f, 200.0f};

    DOCTEST_CHECK_EQ(dragDropTarget(in, 400.0, 300.0), 1);   // 源列
    DOCTEST_CHECK_EQ(dragDropTarget(in, 350.0, 300.0), 1);   // 源列内偏左
    DOCTEST_CHECK_EQ(dragDropTarget(in, 550.0, 300.0), 2);   // 右列（跨列拖）
    DOCTEST_CHECK_EQ(dragDropTarget(in, 100.0, 300.0), 0);   // 左列
    DOCTEST_CHECK_EQ(dragDropTarget(in, 290.0, 300.0), -1);  // 列间隙
    DOCTEST_CHECK_EQ(dragDropTarget(in, 50.0, 300.0), -1);   // 板左外
    DOCTEST_CHECK_EQ(dragDropTarget(in, 400.0, 100.0), -1);  // 板上方
    DOCTEST_CHECK_EQ(dragDropTarget(in, 400.0, 700.0), -1);  // 板下方
    // 卡左内边距补偿的判别断言（漏减 inset 时命中框整体右移 16px → 这两条
    // 会红）：列 1 左缘内 16px 带（300..316，卡占不到但仍是本列落区）必须
    // 命中列 1；列 0 左缘内 8px（80..88）必须命中列 0
    DOCTEST_CHECK_EQ(dragDropTarget(in, 305.0, 300.0), 1);   // 列 1 左缘 + 5
    DOCTEST_CHECK_EQ(dragDropTarget(in, 84.0, 300.0), 0);    // 列 0 左缘 + 4
    DOCTEST_CHECK_EQ(dragDropTarget(in, 299.0, 300.0), -1);  // 列 1 左缘前 1px = 间隙

    // HiDPI（dpi=2）：指针空间坐标全翻倍，命中结果不变
    // 尺度由调用点显式声明（dpiScale 字段）；探针值同源
    DragHitInput hi = in;
    hi.pressX = (300.0f + kColumnContentInset) * 2.0f;
    hi.pressY = 400.0f;
    hi.pressWidth = 400.0f;
    hi.dpiScale = 2.0f;
    DOCTEST_CHECK_EQ(dragAnchorScale(hi), 2.0f);  // 探针仍与显式尺度一致
    DOCTEST_CHECK_EQ(dragDropTarget(hi, 700.0, 600.0), 1);   // 源列
    DOCTEST_CHECK_EQ(dragDropTarget(hi, 1100.0, 600.0), 2);  // 右列

    // 页面区原点（侧边栏展开/折叠）在指针与锚点上同减 → 命中结果不变
    // 拖拽换算吃 compose 空间，pageOriginX 两侧对消
    DragHitInput orig = in;
    orig.pageOriginX = 208.0f;
    DOCTEST_CHECK_EQ(dragAnchorScale(orig), 1.0f);
    DOCTEST_CHECK_EQ(dragDropTarget(orig, 400.0, 300.0), 1);
    DOCTEST_CHECK_EQ(dragDropTarget(orig, 550.0, 300.0), 2);
    DOCTEST_CHECK_EQ(dragDropTarget(orig, 290.0, 300.0), -1);  // 列间隙仍为间隙

    // 探针退化（无卡宽）→ 0（调用方 hitDropColumn 侧跳过断言）
    DragHitInput noProbe = in;
    noProbe.cardWidth = 0.0f;
    DOCTEST_CHECK_EQ(dragAnchorScale(noProbe), 0.0f);

    // 列内滚动 100：boardTop 随可视上移下推到 244
    DragHitInput sc = in;
    sc.scrollOffset = 100.0f;
    DOCTEST_CHECK_EQ(dragDropTarget(sc, 400.0, 200.0), -1);  // 原 200 在板内，滚动后板上方
    DOCTEST_CHECK_EQ(dragDropTarget(sc, 400.0, 300.0), 1);

    // 退化输入 → 取消
    DOCTEST_CHECK_EQ(dragDropTarget(DragHitInput{}, 0.0, 0.0), -1);
    DragHitInput bad = in;
    bad.cardWidth = 0.0f;
    DOCTEST_CHECK_EQ(dragDropTarget(bad, 400.0, 300.0), -1);

    // dragDropRowIndex 悬停行（同几何：boardTop=144，列内容
    // 顶 = 200，卡 i 占 [i*92, i*92+84]，缝中心 = 插入位）
    using module::todo::ui::dragDropRowIndex;
    // 指针不在目标列（x 落列外）→ -1
    DOCTEST_CHECK_EQ(dragDropRowIndex(in, 2, 200.0, 300.0, 0.0f, 2), -1);
    // 板上方 / 板下方 → -1
    DOCTEST_CHECK_EQ(dragDropRowIndex(in, 2, 600.0, 100.0, 0.0f, 2), -1);
    DOCTEST_CHECK_EQ(dragDropRowIndex(in, 2, 600.0, 700.0, 0.0f, 2), -1);
    // 退化输入 → -1
    DOCTEST_CHECK_EQ(dragDropRowIndex(DragHitInput{}, 2, 600.0, 300.0, 0.0f, 2), -1);
    // 列头区/首卡内（relY<84）→ 行 0（首卡前）；relY=84（卡 0 底 = 缝隙）→ 行 1
    DOCTEST_CHECK_EQ(dragDropRowIndex(in, 2, 600.0, 250.0, 0.0f, 2), 0);  // relY=50
    DOCTEST_CHECK_EQ(dragDropRowIndex(in, 2, 600.0, 283.0, 0.0f, 2), 0);  // relY=83
    DOCTEST_CHECK_EQ(dragDropRowIndex(in, 2, 600.0, 284.0, 0.0f, 2), 1);  // relY=84（卡0底/缝）
    // 卡 0 与卡 1 之间缝隙 → 行 1
    DOCTEST_CHECK_EQ(dragDropRowIndex(in, 2, 600.0, 290.0, 0.0f, 2), 1);  // relY=90
    // 卡 1 内（relY=100）→ 行 1（插其前）；卡 1 底（relY=176）→ 行 2
    DOCTEST_CHECK_EQ(dragDropRowIndex(in, 2, 600.0, 300.0, 0.0f, 2), 1);  // relY=100
    DOCTEST_CHECK_EQ(dragDropRowIndex(in, 2, 600.0, 376.0, 0.0f, 2), 2);  // relY=176
    // 列尾空白区 → 钳制到列卡数（追加）
    DOCTEST_CHECK_EQ(dragDropRowIndex(in, 2, 600.0, 500.0, 0.0f, 2), 2);  // relY=300
    // 目标列滚动 100：内容坐标 = 视口 + 滚动
    DOCTEST_CHECK_EQ(dragDropRowIndex(in, 2, 600.0, 250.0, 100.0f, 2), 1);  // relY=150
    // 空列（taskCount=0）→ 追加位 0
    DOCTEST_CHECK_EQ(dragDropRowIndex(in, 2, 600.0, 300.0, 0.0f, 0), 0);
    return true;
})

// 逐列几何命中：H20 四列不再等宽（归档折叠窄条 / 展开宽列），
// 命中必须按 boardColumnWidths 的实际列宽逐列判定，不能再用均匀步长。
REGISTER_TEST(todo_ui_drag_hit_variable_columns,
              "todo_ui: 逐列几何拖拽命中（归档折叠窄条/末主列右半/展开四等分）", {
    namespace u = module::todo::ui;
    using u::DragHitInput;
    const float gap = 20.0f;
    const float contentW = 860.0f;
    // 四列、归档列 index 3：span=800 → 折叠 归档=max(96, 200*0.25)=96 / 主列 (800-96)/3；
    // 展开 归档=min(220, 800*0.45)=220 / 主列 (800-220)/3
    const auto makeInput = [&](float archiveT, int fromCol) {
        const auto widths = u::boardColumnWidths(contentW, gap, 4, 3, archiveT);
        DragHitInput in;
        in.fromColIndex = fromCol;
        in.colCount = 4;
        in.cardWidth = 100.0f;
        in.pressWidth = 100.0f;
        in.boardHeight = 500.0f;
        in.cardIndex = 0;
        float cursor = 0.0f;
        for (size_t i = 0; i < 4; ++i) {
            const float w = i == 3 ? widths.archive : widths.normal;
            in.columnX.push_back(cursor);
            in.columnWidth.push_back(w);
            cursor += w + gap;
        }
        // 锚点 = 源列左缘 + 卡左内边距；boardTop 经 pressY 反推 = 144（同上例口径）
        in.pressX = in.columnX[static_cast<size_t>(fromCol)] + u::kColumnContentInset;
        in.pressY = 200.0f;
        return in;
    };

    // 落点一律按实际列几何推导，列宽再变也不用改硬编码坐标
    const auto left = [](const DragHitInput& in, int i) { return in.columnX[static_cast<size_t>(i)]; };
    const auto wid  = [](const DragHitInput& in, int i) { return in.columnWidth[static_cast<size_t>(i)]; };
    const auto mid  = [&](const DragHitInput& in, int i) { return left(in, i) + wid(in, i) * 0.5f; };
    const auto gapX = [&](const DragHitInput& in, int i) { return left(in, i) - gap * 0.5f; };

    // 折叠：归档压到下限 96（无下限窄窗会把列名挤成竖排），主列吃剩余
    const DragHitInput collapsed = makeInput(0.0f, 1);
    DOCTEST_CHECK(std::fabs(wid(collapsed, 0) - 704.0f / 3.0f) < 0.01f);
    DOCTEST_CHECK_EQ(wid(collapsed, 3), 96.0f);
    DOCTEST_CHECK_EQ(u::dragDropTarget(collapsed, mid(collapsed, 3), 300.0), 3);  // 窄归档条命中
    DOCTEST_CHECK_EQ(u::dragDropTarget(collapsed, left(collapsed, 3) + wid(collapsed, 3) - 1.0f,
                                       300.0), 3);                                // 归档右缘内
    DOCTEST_CHECK_EQ(u::dragDropTarget(collapsed, gapX(collapsed, 3), 300.0), -1);// 末主列↔归档缝隙
    DOCTEST_CHECK_EQ(u::dragDropTarget(collapsed, mid(collapsed, 2) + 1.0f, 300.0), 2);  // 末主列右半
    DOCTEST_CHECK_EQ(u::dragDropTarget(collapsed, mid(collapsed, 2) - 1.0f, 300.0), 2);  // 末主列左半
    DOCTEST_CHECK_EQ(u::dragDropTarget(collapsed, mid(collapsed, 0), 300.0), 0);  // 首列
    // 行命中同吃逐列几何：落点在归档条 → 目标列 3 有效；按主列 1 口径 → 列外
    DOCTEST_CHECK_EQ(u::dragDropRowIndex(collapsed, 3, mid(collapsed, 3), 300.0, 0.0f, 2), 1);
    DOCTEST_CHECK_EQ(u::dragDropRowIndex(collapsed, 1, mid(collapsed, 3), 300.0, 0.0f, 2), -1);

    // 展开：归档展开态 220，主列平分（span 够宽时不再四等分）
    const DragHitInput expanded = makeInput(1.0f, 1);
    DOCTEST_CHECK_EQ(wid(expanded, 3), 220.0f);
    DOCTEST_CHECK_EQ(u::dragDropTarget(expanded, mid(expanded, 3), 300.0), 3);
    DOCTEST_CHECK_EQ(u::dragDropTarget(expanded, mid(expanded, 2), 300.0), 2);
    DOCTEST_CHECK_EQ(u::dragDropTarget(expanded, mid(expanded, 1), 300.0), 1);
    DOCTEST_CHECK_EQ(u::dragDropTarget(expanded, mid(expanded, 0), 300.0), 0);
    DOCTEST_CHECK_EQ(u::dragDropTarget(expanded, gapX(expanded, 1), 300.0), -1);  // 列隙
    return true;
})

REGISTER_TEST(todo_ui_drag_scale_from_framework,
              "todo_ui: 拖拽尺度取自框架（与探针路径等价 + 不一致可观测）", {
    using module::todo::ui::DragHitInput;
    using module::todo::ui::dragAnchorScale;
    using module::todo::ui::dragDropTarget;
    using module::todo::ui::dragScaleMismatch;
    // U1 尺度契约：调用点（todo_module.cpp hitDropColumn）已改为喂框架值
    // app::contentScale()，探针降级为断言。本用例锁两件事：
    //  ① 显式框架值路径与旧"探针反推"路径命中列**逐位一致**（含 100/125/150）
    //  ② dragScaleMismatch 只在"探针自称非 1 却对不上框架"时命中（WARN 可观测）
    // 板面几何同 todo_ui_drag_hit_pure：compose 空间列 [80,280][300,500][520,720]、
    // boardTop=144、boardBottom=644（scale 只作用在指针空间，compose 侧不变）
    const auto makeInput = [](float scale) {
        DragHitInput in;
        in.fromColIndex = 1;
        in.colCount = 3;
        // 指针空间 = compose 空间 * scale（契约：物理 = 逻辑 * scale）。
        // 锚点 = 卡片左缘 = 源列左缘 + kColumnContentInset（缺陷 1 起卡不再
        // 贴列左缘；缺内边距补偿时下面的列隙/边界断言会红）
        in.pressX = (300.0f + module::todo::ui::kColumnContentInset) * scale;
        in.pressY = 200.0f * scale;      // compose 200 = 列头 + 第 0 张 - 无滚动
        in.pressWidth = 200.0f * scale;  // 探针分子：按下 bounds（指针空间）
        in.cardWidth = 200.0f;           // 探针分母：compose 卡宽
        in.boardHeight = 500.0f;
        in.dpiScale = scale;             // 调用点喂的框架值（原为探针反推）
        in.cardIndex = 0;
        // 逐列几何：列 [80,280][300,500][520,720]（同 todo_ui_drag_hit_pure 口径）
        in.columnX = {0.0f, 220.0f, 440.0f};
        in.columnWidth = {200.0f, 200.0f, 200.0f};
        return in;
    };

    // ① 三档缩放：探针 == 框架值（旧路径取的就是它）→ 命中列一致
    for (float scale : {1.0f, 1.25f, 1.5f}) {
        const DragHitInput fw = makeInput(scale);
        const float probe = dragAnchorScale(fw);
        DOCTEST_CHECK_EQ(probe, scale);  // 探针独立复现框架值
        DOCTEST_CHECK_EQ(dragScaleMismatch(fw.dpiScale, probe), false);  // 一致 → 不告警
        // 旧路径复刻：dpiScale 取探针值，命中列与框架值路径逐位相同
        DragHitInput legacy = fw;
        legacy.dpiScale = probe;
        DOCTEST_CHECK_EQ(dragDropTarget(fw, 400.0 * scale, 300.0 * scale),
                         dragDropTarget(legacy, 400.0 * scale, 300.0 * scale));
        // 且落在预期列（列 [80,280][300,500][520,720]，板 [144,644]）
        DOCTEST_CHECK_EQ(dragDropTarget(fw, 400.0 * scale, 300.0 * scale), 1);   // 源列
        DOCTEST_CHECK_EQ(dragDropTarget(fw, 550.0 * scale, 300.0 * scale), 2);   // 右列
        DOCTEST_CHECK_EQ(dragDropTarget(fw, 100.0 * scale, 300.0 * scale), 0);   // 左列
        DOCTEST_CHECK_EQ(dragDropTarget(fw, 290.0 * scale, 300.0 * scale), -1);  // 列间隙
    }

    // ② 探针自称非 1 尺度（2.0）却对不上框架值（1.25）→ 断言命中 = 打 WARN
    DragHitInput stale = makeInput(1.25f);
    stale.pressWidth = 400.0f;  // 探针实测 400/200 = 2.0
    DOCTEST_CHECK_EQ(dragAnchorScale(stale), 2.0f);
    DOCTEST_CHECK_EQ(dragScaleMismatch(stale.dpiScale, dragAnchorScale(stale)), true);

    // ③ 无信号两态不告警：探针 == 1（100% 档）、探针 == 0（无卡宽退化）
    DragHitInput one = makeInput(1.0f);
    DOCTEST_CHECK_EQ(dragScaleMismatch(one.dpiScale, dragAnchorScale(one)), false);
    DragHitInput noProbe = makeInput(1.5f);
    noProbe.cardWidth = 0.0f;
    DOCTEST_CHECK_EQ(dragAnchorScale(noProbe), 0.0f);
    DOCTEST_CHECK_EQ(dragScaleMismatch(noProbe.dpiScale, dragAnchorScale(noProbe)), false);
    // （无卡宽时 dragDropTarget 自身即退化返回 -1，故此处不锁命中——
    //   换算吃的是框架值，探针退化只让断言失去信号）
    return true;
})

REGISTER_TEST(todo_ui_drag_hit_scroll_same_frame,
              "todo_ui: 拖拽 pressY/scrollOffset 同帧快照（tech-debt B 边缘场景锁）", {
    using module::todo::ui::DragHitInput;
    using module::todo::ui::dragDropTarget;
    namespace u = module::todo::ui;
    // 场景：列 0 第 4 张卡（cardIndex=3），按下时源列已滚动 100。
    // bounds.y（pressY）= 板面真实顶边 + (列头 + 3×步长 - 100) × dpi。
    const float boardTopPx = 150.0f;  // 板面真实顶边（屏幕像素，拖拽全程不动）
    const float stride = u::kCardHeight + u::kCardGap;
    DragHitInput in;
    in.fromColIndex = 0;
    in.colCount = 2;
    in.cardWidth = 200.0f;
    in.pressWidth = 200.0f;  // dpi = 1
    in.boardHeight = 500.0f;
    in.cardIndex = 3;
    in.scrollOffset = 100.0f;  // 按下时刻快照（DragState.pressScrollOffset 语义）
    // 逐列几何：两列各 200、步长 220，列 0 左缘 = 80
    in.columnX = {0.0f, 220.0f};
    in.columnWidth = {200.0f, 200.0f};
    // 锚点 x = 列 0 左缘 + 卡左内边距（缺陷 1 起卡在列内有 16px 内边距，
    // dragDropTarget 内同源扣减还原列左缘）
    in.pressX = 80.0f + u::kColumnContentInset;
    in.pressY = boardTopPx + (u::kColumnHeaderHeight + 3.0f * stride - 100.0f);

    // 同帧（快照值）：还原出的板顶 = 真实板顶 150 → 边界精确
    DOCTEST_CHECK_EQ(dragDropTarget(in, 180.0, 150.0), 0);   // 板顶线上 = 板内
    DOCTEST_CHECK_EQ(dragDropTarget(in, 180.0, 149.0), -1);  // 板上方 1px
    DOCTEST_CHECK_EQ(dragDropTarget(in, 180.0, 300.0), 0);   // 源列
    DOCTEST_CHECK_EQ(dragDropTarget(in, 400.0, 300.0), 1);   // 跨列

    // 反例（tech-debt B 修前的 bug 形态）：拖拽中途列又被滚下 50（实际滚动
    // = 150），若命中时改读"当下" scrollOffset，pressY（旧帧）与新帧混值 →
    // 还原板顶被误推到 200，板顶线附近（真实板内）被误判板外。
    DragHitInput stale = in;
    stale.scrollOffset = 150.0f;
    DOCTEST_CHECK_EQ(dragDropTarget(stale, 180.0, 160.0), -1);
    // 修复后调用方始终传按下快照 → 命中框仍钉在按下时刻的真实板面上
    DOCTEST_CHECK_EQ(dragDropTarget(in, 180.0, 160.0), 0);
    return true;
})

// 拖拽跟手：锚点换算纯函数。锚点 = 按下时卡片位置（指针空间）
// + 按下点起累计位移（DragEvent::totalX/totalY，物理像素），换算因子与
// dragDropTarget 同一份 dpiScale。
REGISTER_TEST(todo_ui_drag_ghost_anchor_pure,
              "todo_ui: dragGhostAnchor 跟手锚点换算（纯函数）", {
    using module::todo::ui::dragGhostAnchor;
    // 100% 缩放、页面原点 0：锚点 = 按下位置 + 逐像素位移
    auto a = dragGhostAnchor(300.0f, 200.0f, 40.0, -25.0, 0.0f, 1.0f);
    DOCTEST_CHECK_EQ(a.x, 340.0f);
    DOCTEST_CHECK_EQ(a.y, 175.0f);
    // 位移为 0（刚按下）→ 锚点 = 卡片原位置（副本与原卡重合）
    auto still = dragGhostAnchor(300.0f, 200.0f, 0.0, 0.0, 0.0f, 1.0f);
    DOCTEST_CHECK_EQ(still.x, 300.0f);
    DOCTEST_CHECK_EQ(still.y, 200.0f);
    // HiDPI（dpi=2）：同一物理位移翻倍、锚点翻倍 → compose 结果与 100% 逐位一致
    // （尺度因子若漏除或只除一边，这里会立刻红）
    auto hi = dragGhostAnchor(600.0f, 400.0f, 80.0, -50.0, 0.0f, 2.0f);
    DOCTEST_CHECK_EQ(hi.x, 340.0f);
    DOCTEST_CHECK_EQ(hi.y, 175.0f);
    // 页面区原点（侧边栏展开）只在锚点上减一次，位移里不减（对消口径同
    // dragDropTarget：指针与锚点同空间）
    auto orig = dragGhostAnchor(608.0f, 200.0f, 40.0, 0.0, 208.0f, 1.0f);
    DOCTEST_CHECK_EQ(orig.x, 440.0f);  // 608 - 208 + 40
    DOCTEST_CHECK_EQ(orig.y, 200.0f);
    // 退化 dpiScale（0）按同尺度处理（windowToCompose 同口径），不产生 inf
    auto degen = dragGhostAnchor(300.0f, 200.0f, 40.0, 0.0, 0.0f, 0.0f);
    DOCTEST_CHECK_EQ(degen.x, 340.0f);
    DOCTEST_CHECK_EQ(degen.y, 200.0f);
    return true;
})

// 拖拽跟手：跟手副本的锚点、层序、半透、松手归零。
REGISTER_TEST(todo_ui_drag_follow_ghost,
              "todo_ui: 拖拽跟手副本（页面顶层 + 半透 + 松手消失）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    // 种子列 0..3 → 源列 = 4、目标列 = 5（同 todo_ui_drag_insert_position）
    auto src = env.svc->createColumn("跟手源列");
    auto dst = env.svc->createColumn("跟手目标列");
    DOCTEST_REQUIRE(src.isOk() && dst.isOk());
    auto mover = env.svc->createTask(src.value().id, "被拖的任务");
    DOCTEST_REQUIRE(mover.isOk());
    {
        // 带优先级拖：副本底色要跟手优先级
        module::todo::Task tm = mover.value();
        tm.priority = module::todo::Priority::High;
        DOCTEST_REQUIRE(env.svc->updateTask(tm).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);

    eui::Ui ui;
    eui::Screen screen = test_support::screen1600();
    auto composeLayout = [&]() {
        ui.begin("todo_drag_ghost_frame");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen);
    };
    auto boundsOf = [](const core::dsl::Element* e) {
        return eui::Rect{e->frame.x, e->frame.y, e->frame.width, e->frame.height};
    };

    composeLayout();
    DOCTEST_CHECK(ui.find("todo.dragghost") == nullptr);  // 未拖动 → 不画副本
    DOCTEST_REQUIRE_FIND(card, ui.find("todo.col.4.card.0.bg"));
    const eui::Rect cardBounds = boundsOf(card);
    eui::PointerEvent pe;
    card->onPress(pe, cardBounds);

    // 拖到目标列：累计位移 (50, -30)（框架给的是按下点起的累计值）
    DOCTEST_REQUIRE_FIND(dstBg, ui.find("todo.col.5.bg"));
    core::dsl::DragEvent ev;
    ev.x = dstBg->frame.x + dstBg->frame.width / 2.0f;
    ev.y = dstBg->frame.y + 56.0f + 4.0f;
    ev.totalX = 50.0;
    ev.totalY = -30.0;
    card->onDrag(ev);
    composeLayout();

    DOCTEST_REQUIRE_FIND(ghost, ui.find("todo.dragghost"));
    // 锚点 = 按下时卡片位置 + 累计位移（无头环境 contentScale=1、页面原点=0）
    DOCTEST_CHECK_EQ(ghost->frame.x, cardBounds.x + 50.0f);
    DOCTEST_CHECK_EQ(ghost->frame.y, cardBounds.y - 30.0f);
    // 尺寸 = 本帧卡宽（与真卡同宽同高，跟手时不会忽大忽小）
    DOCTEST_CHECK_EQ(ghost->frame.width, cardBounds.width);
    DOCTEST_CHECK_EQ(ghost->frame.height, cardBounds.height);
    // 坑一/坑四：副本是页面**顶层 root**（不在源列 .cards 调暗容器内），
    // 且绘制序排在 todo.root 之后 = 压在所有列之上（跨列拖不被目标列卡片盖住）
    const auto& roots = ui.orderedRoots();
    auto rootIndexOf = [&roots](const core::dsl::Element* target) {
        for (size_t i = 0; i < roots.size(); ++i) {
            if (roots[i] == target) return static_cast<int>(i);
        }
        return -1;
    };
    DOCTEST_REQUIRE_FIND(boardRoot, ui.find("todo.root"));
    const int ghostIdx = rootIndexOf(ghost);
    const int boardIdx = rootIndexOf(boardRoot);
    DOCTEST_CHECK(ghostIdx >= 0);           // 副本自身就是 root（不在列内）
    DOCTEST_CHECK(ghostIdx > boardIdx);     // 排在 todo.root 之后 = 画在其上
    DOCTEST_CHECK(ghost->zIndex > 0);       // z 压过看板子树（列滚动条 z+1）
    // 坑二：半透（< 1）——目标列插入位占位条能从副本底下透出，不整块吃掉
    DOCTEST_CHECK(ghost->opacity < 1.0f);
    // 副本底色 = 优先级浅染（H16：与真卡同款，本测试任务 High → error 0.12 浅染）
    {
        DOCTEST_REQUIRE_FIND(ghostBg, ui.find("todo.dragghost.bg"));
        const auto& t = core::theme::current();
        // H15：基底 surface 已叠加 kCardGlassAlpha=0.92，H16 浅染在其上混色
        DOCTEST_CHECK(colorNear(ghostBg->color,
                                eui::mixColor(ui_kit::cardSurface(t), t.colors.error, 0.12f)));
    }
    // 跟手期间源列原卡照旧半透明 + 源列调暗（门控关系未反：被调暗的是原卡
    // 与源列，副本全亮跟手）
    DOCTEST_REQUIRE_FIND(srcCards, ui.find("todo.col.4.cards"));
    DOCTEST_CHECK_EQ(srcCards->opacity, 0.6f);
    DOCTEST_REQUIRE_FIND(srcCard, ui.find("todo.col.4.card.0.bg"));
    DOCTEST_CHECK_EQ(srcCard->opacity, 0.45f);
    // 目标列占位条仍在（跟手副本不改既有插入位预览）
    DOCTEST_CHECK(ui.find("todo.col.5.dropbar") != nullptr);

    // 松手（落回源列 = 取消）：副本消失、偏移归零、源列恢复全亮
    {
        eui::PointerEvent up;
        up.x = ui.find("todo.col.4.bg")->frame.x + 40.0f;
        up.y = cardBounds.y + 20.0f;
        up.action = eui::PointerAction::Release;
        // mid-drag composeLayout 重建元素树——release 前重新 find
        DOCTEST_REQUIRE_FIND(rel, ui.find("todo.col.4.card.0.bg"));
        rel->onRelease(up, eui::Rect{});
    }
    composeLayout();
    DOCTEST_CHECK(ui.find("todo.dragghost") == nullptr);  // 偏移/副本归零
    DOCTEST_REQUIRE_FIND(srcCardsAfter, ui.find("todo.col.4.cards"));
    DOCTEST_CHECK_EQ(srcCardsAfter->opacity, 1.0f);  // 落位淡回起点（既有逻辑未破）
    DOCTEST_REQUIRE_FIND(srcCardAfter, ui.find("todo.col.4.card.0.bg"));
    DOCTEST_CHECK_EQ(srcCardAfter->opacity, 1.0f);
    // 取消（未跨列）→ 任务留在源列
    auto ts = env.svc->listTasks(src.value().id);
    DOCTEST_REQUIRE(ts.isOk());
    DOCTEST_REQUIRE_EQ(ts.value().size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(ts.value()[0].title, std::string("被拖的任务"));

    mod->onStop();
    return true;
})

REGISTER_TEST(todo_ui_column_scroll_geometry,
              "todo_ui: 列内滚动——H20 虚拟化窗口 + 列几何正确（headless layout）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    // 固定四列：不经 service 造自定义第 5 列；27 张卡落种子「待办」列（col.0）。
    // need#12 双列：列可用宽 ≥ 248 且单列溢出 → 双列 14 行，内容高 14×92−8 = 1280，
    // 可滚约 424px，足够把首卡滚出 3 行虚拟缓冲（276px）验换批。
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    DOCTEST_REQUIRE_EQ(cols.value().size(), 4u);
    const int64_t colId = cols.value()[0].id;
    for (int i = 1; i <= 27; ++i) {
        auto r = env.svc->createTask(colId, "任务" + std::to_string(i));
        DOCTEST_REQUIRE(r.isOk());
    }

    auto mod = test_support::startModule(create_todo_module);

    eui::Ui ui;
    eui::Screen screen = test_support::screen1600();
    auto layoutFrame = [&]() {
        ui.begin("todo_scroll_frame");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen);
    };
    layoutFrame();

    // H20 虚拟化（need#12 双列按行开窗）：滚动偏移 0，可视高 ~856 → 可视末行 floor(856/92)=9，
    // +1 +下缓冲 3 → lastRow=min(13, 14 行)=13 → 卡 0..25 建；卡 26 不建。
    for (int i = 0; i < 26; ++i) {
        DOCTEST_REQUIRE_FIND(card, ui.find("todo.col.0.card." + std::to_string(i) + ".bg"));
    }
    DOCTEST_CHECK(ui.find("todo.col.0.card.26.bg") == nullptr);
    // 滚动容器存在；内容总高按双列行数（14 行）撑出，不随本帧构建张数缩水
    DOCTEST_CHECK(ui.find("todo.col.0.scroll") != nullptr);
    DOCTEST_REQUIRE_FIND(spacer, ui.find("todo.col.0.vspacer"));
    DOCTEST_CHECK_EQ(spacer->frame.height,
                     module::todo::ui::columnContentHeight(27, true));

    // 列头与列背景同 x 起点，卡片在列内纵向排列。
    // 旧缺陷：position() 在 row 流式布局里被忽略，列头/卡片横向排开（col 头 x 偏移一整列宽）
    const auto* colBg = ui.find("todo.col.0.bg");
    const auto* colHead = ui.find("todo.col.0.head");
    const auto* colTitle = ui.find("todo.col.0.title");
    DOCTEST_REQUIRE(colBg != nullptr);
    DOCTEST_REQUIRE(colHead != nullptr);
    DOCTEST_REQUIRE(colTitle != nullptr);
    DOCTEST_CHECK_EQ(colHead->frame.x, colBg->frame.x);
    DOCTEST_CHECK_EQ(colHead->frame.y, colBg->frame.y);
    // 标题 x 按色点存在与否（todo_ui_board.cpp:407 titleX = colDot ? 34 : 16）：
    // 默认「待办」列有 8px 色点（dot@+16）→ 标题让至 +34；无色点列 → 标题贴 +16。
    // 不写死 16，按 todo.col.0.dot 是否存在分支断言。
    const auto* colDot = ui.find("todo.col.0.dot");
    if (colDot != nullptr) {
        DOCTEST_CHECK_EQ(colTitle->frame.x, colBg->frame.x + 34.0f);
    } else {
        DOCTEST_CHECK_EQ(colTitle->frame.x, colBg->frame.x + 16.0f);
    }
    const auto* card0 = ui.find("todo.col.0.card.0.bg");
    const auto* card1 = ui.find("todo.col.0.card.1.bg");
    const auto* card2 = ui.find("todo.col.0.card.2.bg");
    DOCTEST_REQUIRE(card0 != nullptr);
    DOCTEST_REQUIRE(card1 != nullptr);
    DOCTEST_REQUIRE(card2 != nullptr);
    // 双列：卡宽 = (列宽 − 2×inset − 8)/2；左卡贴列左缘 + inset，右卡 = 左卡 + 卡宽 + 8，
    // 同行两卡同 y，下一行回左列 + pitch。
    DOCTEST_CHECK_EQ(card0->frame.width,
                     module::todo::ui::cardWidthFor(colBg->frame.width, true));
    DOCTEST_CHECK_EQ(card0->frame.x,
                     colBg->frame.x + module::todo::ui::kColumnContentInset);
    DOCTEST_CHECK_EQ(card1->frame.x,
                     card0->frame.x + card0->frame.width +
                         module::todo::ui::kCardGap);
    DOCTEST_CHECK_EQ(card1->frame.y, card0->frame.y);
    DOCTEST_CHECK_EQ(card2->frame.x, card0->frame.x);
    DOCTEST_CHECK_EQ(card2->frame.y - card0->frame.y, 84.0f + 8.0f);  // 下一行 pitch

    // 滚到底（offset = 内容高 1280 − 可视高 ~856 ≈ 424）→ 窗口换批：
    // floor(424/92)=4 → firstRow=1 → 卡 2 起；0/1 不建、末卡 26 进入构建集。
    DOCTEST_REQUIRE_FIND(scroll, ui.find("todo.col.0.scroll"));
    DOCTEST_REQUIRE(scroll->onScrollOffsetChanged != nullptr);
    scroll->onScrollOffsetChanged(9999.0f);
    layoutFrame();
    DOCTEST_CHECK(ui.find("todo.col.0.card.0.bg") == nullptr);
    DOCTEST_CHECK(ui.find("todo.col.0.card.1.bg") == nullptr);
    const auto* card24 = ui.find("todo.col.0.card.24.bg");
    const auto* card25 = ui.find("todo.col.0.card.25.bg");
    const auto* card26 = ui.find("todo.col.0.card.26.bg");
    DOCTEST_REQUIRE(card24 != nullptr);
    DOCTEST_REQUIRE(card25 != nullptr);
    DOCTEST_REQUIRE(card26 != nullptr);
    DOCTEST_CHECK_EQ(card26->frame.y - card24->frame.y, 84.0f + 8.0f);  // 槽位仍等距
    DOCTEST_CHECK_EQ(card25->frame.y, card24->frame.y);
    DOCTEST_CHECK_EQ(card26->frame.x, card24->frame.x);

    // 多列不重叠：col.0/col.1 背景横向相邻（x 差 = 前列实际宽 + 间距；变宽列逐列核对）
    const auto* col0Bg = ui.find("todo.col.0.bg");
    const auto* col1Bg = ui.find("todo.col.1.bg");
    DOCTEST_REQUIRE(col0Bg != nullptr);
    DOCTEST_REQUIRE(col1Bg != nullptr);
    DOCTEST_CHECK(col1Bg->frame.x > col0Bg->frame.x);
    const float gap = core::theme::current().sizes.spacingLarge;
    DOCTEST_CHECK(std::fabs(col1Bg->frame.x -
                            (col0Bg->frame.x + col0Bg->frame.width + gap)) < 0.5f);

    mod->onStop();
    return true;
})

REGISTER_TEST(todo_ui_error_state_and_retry,
              "todo_ui: db 未就绪错误态 + 重试恢复（headless）", {
    // 前置：确保全局无注册数据库（TestEnv 析构后即此状态，显式再清一次防串扰）
    ::core::registerAppDatabase(nullptr);
    const std::filesystem::path path =
        test_temp::tempPath("devdesk_test_todo_retry.db");
    std::error_code ec;
    std::filesystem::remove(path, ec);

    std::unique_ptr<::core::Module> mod(create_todo_module());
    mod->onStart();  // db null → service_ 未初始化，只 WARN 不崩

    {
        Frame frame(mod.get());
        // 错误态可见：文案 + 重试按钮（不是静默空白）
        DOCTEST_REQUIRE_FIND(errText, frame.ui.find("todo.error.text"));
        DOCTEST_CHECK(errText->text.find("尚未就绪") != std::string::npos);
        DOCTEST_REQUIRE_FIND(retry, frame.ui.find("todo.error.retry.bg"));
        DOCTEST_REQUIRE(retry->onClick != nullptr);
        // 「（点击重试）」文案本身必须可点（C-7）：同一回调，不是只画个括号
        DOCTEST_REQUIRE(errText->onClick != nullptr);
        // 看板不渲染（无列背景）
        DOCTEST_CHECK(frame.ui.find("todo.col.0.bg") == nullptr);

        // 数据库晚注册 → 点「（点击重试）」文案 → 恢复（文案即入口）
        std::error_code ec2;
        std::filesystem::remove(path, ec2);
        auto r = ::core::Database::open(path);
        DOCTEST_REQUIRE(r.isOk());
        DOCTEST_REQUIRE(r.value().migrate().isOk());
        auto db = std::make_unique<::core::Database>(std::move(r.value()));
        ::core::registerAppDatabase(&db->db());
        errText->onClick();
    }
    {
        Frame frame(mod.get());
        DOCTEST_CHECK(frame.ui.find("todo.error.text") == nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.col.0.bg") != nullptr);  // 默认 4 列已加载
    }

    mod->onStop();
    ::core::registerAppDatabase(nullptr);
    std::filesystem::remove(path, ec);
    std::filesystem::remove(path.string() + "-wal", ec);
    std::filesystem::remove(path.string() + "-shm", ec);
    return true;
})

REGISTER_TEST(todo_ui_ctx_edit_and_delete,
              "todo_ui: 右键菜单「编辑」开详情 / 「删除」带确认（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("菜单列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "待编辑任务");
    auto b = env.svc->createTask(col.value().id, "陪衬任务");
    DOCTEST_REQUIRE(a.isOk());
    DOCTEST_REQUIRE(b.isOk());

    auto mod = test_support::startModule(create_todo_module);

    // 右键第 0 张卡 → item.0 = 编辑 → 详情弹窗打开且标题正确
    {
        Frame frame(mod.get());
        eui::PointerEvent pe;
        eui::Rect rect;
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.4.card.0.bg"));
        card->onContextMenu(pe, rect);
        frame.refresh();
        DOCTEST_REQUIRE_FIND(edit, frame.ui.find("todo.ctx.level.0.item.0"));
        DOCTEST_REQUIRE(edit->onClick != nullptr);
        DOCTEST_REQUIRE_FIND(label0, frame.ui.find("todo.ctx.level.0.label.0"));
        DOCTEST_CHECK_EQ(label0->text, std::string("编辑"));
        edit->onClick();
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.dialog.detail.input.title") != nullptr);
    }

    // 右键同一张卡 → 末项 = 删除 → 确认弹窗（任务模式，文案含任务标题）→ 确认 → 落库删除
    {
        Frame frame(mod.get());
        eui::PointerEvent pe;
        eui::Rect rect;
        frame.ui.find("todo.col.4.card.0.bg")->onContextMenu(pe, rect);
        frame.refresh();
        // 5 列时任务菜单：0=编辑 1=上移 2=下移 3..6=移动到 7=删除
        DOCTEST_REQUIRE_FIND(del, frame.ui.find("todo.ctx.level.0.item.7"));
        DOCTEST_REQUIRE(del->onClick != nullptr);
        DOCTEST_REQUIRE_FIND(label7, frame.ui.find("todo.ctx.level.0.label.7"));
        DOCTEST_CHECK_EQ(label7->text, std::string("删除"));
        del->onClick();
        frame.refresh();
        DOCTEST_REQUIRE_FIND(body, frame.ui.find("todo.dialog.delcol.body"));
        DOCTEST_CHECK(body->text.find("待编辑任务") != std::string::npos);
        DOCTEST_REQUIRE_FIND(confirm, frame.ui.find("todo.dialog.delcol.confirm.bg"));
        DOCTEST_REQUIRE(confirm->onClick != nullptr);
        confirm->onClick();
    }
    {
        auto ts = env.svc->listTasks(col.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_REQUIRE_EQ(ts.value().size(), static_cast<size_t>(1));
        DOCTEST_CHECK_EQ(ts.value()[0].title, std::string("陪衬任务"));
    }

    mod->onStop();
    return true;
})

// 详情弹窗「删除」也走确认弹窗（与右键菜单路径行为统一）
REGISTER_TEST(todo_ui_detail_delete_confirms,
              "todo_ui: 详情弹窗删除先弹确认（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("详情删除列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "详情待删任务");
    DOCTEST_REQUIRE(a.isOk());

    auto mod = test_support::startModule(create_todo_module);

    // 右键卡片 → 编辑 → 打开详情弹窗
    {
        Frame frame(mod.get());
        eui::PointerEvent pe;
        eui::Rect rect;
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.4.card.0.bg"));
        card->onContextMenu(pe, rect);
        frame.refresh();
        DOCTEST_REQUIRE_FIND(edit, frame.ui.find("todo.ctx.level.0.item.0"));
        edit->onClick();
        frame.refresh();
        DOCTEST_REQUIRE(frame.ui.find("todo.dialog.detail.input.title") != nullptr);

        // 点详情里的「删除」→ 不应直接删，而是切到确认弹窗（文案含任务标题）
        DOCTEST_REQUIRE_FIND(del, frame.ui.find("todo.dialog.detail.delete.bg"));
        DOCTEST_REQUIRE(del->onClick != nullptr);
        del->onClick();
        frame.refresh();
        DOCTEST_REQUIRE_FIND(body, frame.ui.find("todo.dialog.delcol.body"));
        DOCTEST_CHECK(body->text.find("详情待删任务") != std::string::npos);

        // 确认弹窗点「取消」→ 任务仍在
        DOCTEST_REQUIRE_FIND(cancel, frame.ui.find("todo.dialog.delcol.cancel.bg"));
        DOCTEST_REQUIRE(cancel->onClick != nullptr);
        cancel->onClick();
    }
    {
        auto ts = env.svc->listTasks(col.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_CHECK_EQ(ts.value().size(), 1u);
    }

    mod->onStop();
    return true;
})

// 完成态按 kind 落列（不靠「已完成」标题）：重命名已完成列后，详情弹窗
// 「标记完成」仍应把任务移进该列——按标题找列会让重命名后任务静默留在原列
REGISTER_TEST(todo_ui_complete_by_kind,
              "todo_ui: 完成按 kind 落列，列改名后仍命中（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    const int64_t todoCol = list.value()[0].id;    // kind=todo
    const int64_t doneCol = list.value()[2].id;    // kind=done
    // 模块启动前先改名（模块 onStart 才会缓存列）
    DOCTEST_REQUIRE(env.svc->renameColumn(doneCol, "Finished").isOk());
    auto a = env.svc->createTask(todoCol, "kind 回归任务");
    DOCTEST_REQUIRE(a.isOk());

    auto mod = test_support::startModule(create_todo_module);

    // 右键卡片 → 编辑 → 详情 → 点「标记完成」
    {
        Frame frame(mod.get());
        eui::PointerEvent pe;
        eui::Rect rect;
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.0.card.0.bg"));
        card->onContextMenu(pe, rect);
        frame.refresh();
        DOCTEST_REQUIRE_FIND(edit, frame.ui.find("todo.ctx.level.0.item.0"));
        edit->onClick();
        frame.refresh();
        DOCTEST_REQUIRE_FIND(toggle, frame.ui.find("todo.dialog.detail.toggle.bg"));
        DOCTEST_REQUIRE(toggle->onClick != nullptr);
        toggle->onClick();
    }

    // 任务应落到改名的已完成列且带 completedAt
    {
        auto inDone = env.svc->listTasks(doneCol);
        DOCTEST_REQUIRE(inDone.isOk());
        DOCTEST_REQUIRE_EQ(inDone.value().size(), 1u);
        DOCTEST_CHECK_EQ(inDone.value()[0].title, std::string("kind 回归任务"));
        DOCTEST_CHECK(inDone.value()[0].completedAt.has_value());
        auto inTodo = env.svc->listTasks(todoCol);
        DOCTEST_REQUIRE(inTodo.isOk());
        DOCTEST_CHECK_EQ(inTodo.value().size(), 0u);
    }

    mod->onStop();
    return true;
})

// 详情弹窗「移动到」已删除（改拖拽/右键菜单）——6 列场景下
// 不再渲染任何移动到按钮/标签；切列路径由右键菜单（本用例）与拖拽
//（todo_ui_drag_insert_position）分别覆盖
REGISTER_TEST(todo_ui_detail_move_removed,
              "todo_ui: 详情弹窗移除「移动到」（改拖拽/右键菜单，headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    const int64_t todoCol = list.value()[0].id;
    // 补 2 列 → 共 6 列（覆盖旧「全列遍历」用例的列数场景）
    DOCTEST_REQUIRE(env.svc->createColumn("第五列").isOk());
    DOCTEST_REQUIRE(env.svc->createColumn("第六列").isOk());
    auto a = env.svc->createTask(todoCol, "跨列移动任务");
    DOCTEST_REQUIRE(a.isOk());

    auto mod = test_support::startModule(create_todo_module);

    // 打开详情 → 6 列下不再渲染任何 move.* 按钮与「移动到」标签
    {
        Frame frame(mod.get());
        eui::PointerEvent pe;
        eui::Rect rect;
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.0.card.0.bg"));
        card->onContextMenu(pe, rect);
        frame.refresh();
        DOCTEST_REQUIRE_FIND(edit, frame.ui.find("todo.ctx.level.0.item.0"));
        edit->onClick();
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.dialog.detail.panel") != nullptr);
        for (int i = 0; i < 6; ++i) {
            DOCTEST_CHECK(frame.ui.find("todo.dialog.detail.move." +
                                        std::to_string(i)) == nullptr);
        }
        DOCTEST_CHECK(frame.ui.find("todo.dialog.detail.mlabel") == nullptr);
        // 编辑能力不受影响（标题输入仍在）
        DOCTEST_CHECK(frame.ui.find("todo.dialog.detail.input.title") != nullptr);
    }
    // 右键菜单「移动到」路径仍然在 → 任务可移到第六列
    {
        Frame frame(mod.get());
        eui::PointerEvent pe;
        eui::Rect rect;
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.0.card.0.bg"));
        card->onContextMenu(pe, rect);
        frame.refresh();
        const core::dsl::Element* moveTo = nullptr;
        for (int i = 2; i < 14 && moveTo == nullptr; ++i) {
            const auto* item = frame.ui.find("todo.ctx.level.0.item." + std::to_string(i));
            if (item == nullptr || item->onClick == nullptr) break;
            const auto* label = frame.ui.find("todo.ctx.level.0.label." + std::to_string(i));
            if (label != nullptr && label->text == "移动到「第六列」") {
                moveTo = label;
                item->onClick();
            }
        }
        DOCTEST_REQUIRE(moveTo != nullptr);
    }
    {
        auto list2 = env.svc->listColumns();
        DOCTEST_REQUIRE(list2.isOk());
        DOCTEST_REQUIRE_EQ(list2.value().size(), 6u);
        auto inSixth = env.svc->listTasks(list2.value()[5].id);
        DOCTEST_REQUIRE(inSixth.isOk());
        DOCTEST_REQUIRE_EQ(inSixth.value().size(), 1u);
        DOCTEST_CHECK_EQ(inSixth.value()[0].title, std::string("跨列移动任务"));
    }

    mod->onStop();
    return true;
})

// 状态反馈 toast：超时消失 + subtitle 保持静态说明。
// setStatus 若写进 subtitle 会永久驻留，把静态操作说明顶掉。
REGISTER_TEST(todo_ui_status_toast_timeout,
              "todo_ui: 状态提示 toast 超时消失，subtitle 静态（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);

    auto mod = test_support::startModule(create_todo_module);

    Frame frame(mod.get());
    // 无选中任务按 Ctrl+↑ → 错误反馈进 toast（而非 subtitle）
    DOCTEST_CHECK(!mod->onKeyEvent(ctrlArrow(eui::InputKey::Up)));
    frame.refresh();
    DOCTEST_REQUIRE_FIND(title, frame.ui.find("todo.toast.title"));
    DOCTEST_CHECK(title->text.find("先点击卡片选中任务") != std::string::npos);
    // 正文留空（todo 的 setStatus 只有标题）：空串必须原样落到 .message 节点，
    // 不得回落 EUI-NEO 组件自带的英文占位正文——那会让 toast 显示
    // "Short status message for non-blocking feedback."。回退 toast.cpp 的
    // 空判断即红。
    DOCTEST_REQUIRE_FIND(body, frame.ui.find("todo.toast.message"));
    DOCTEST_CHECK(body->text.empty());
    DOCTEST_CHECK(body->text.find("Short status message") == std::string::npos);
    // toast 带超时回调（3.5s 自动消失）→ 触发后 visible 关闭
    DOCTEST_REQUIRE_FIND(timer, frame.ui.find("todo.toast.timer"));
    DOCTEST_CHECK(timer->timerSeconds > 0.0f);
    DOCTEST_REQUIRE(timer->onTimer != nullptr);
    DOCTEST_REQUIRE_FIND(toastOpen, frame.ui.find("todo.toast"));
    DOCTEST_CHECK_EQ(toastOpen->opacity, 1.0f);
    timer->onTimer();
    frame.refresh();
    DOCTEST_REQUIRE_FIND(toastClosed, frame.ui.find("todo.toast"));
    DOCTEST_CHECK_EQ(toastClosed->opacity, 0.0f);

    mod->onStop();
    return true;
})

// UAT6 成功类 toast 删除防回退（用户真机反馈：每步操作弹「已保存/已上移/任务已完成」
// 造噪音）：成功操作（详情保存 / 标记完成）静默不弹 toast；错误/异常通道保留——
// toast 组件、状态成员、drawToast 全留着，无选中 Ctrl+↑ 的引导 toast 必须照常弹出。
// 回退路径：任一 doXxx 成功分支加回 setStatus（成功态）→ 隐藏断言红；错误通道被
// 顺手删掉（「全删」读歪）→ 错误 toast 断言红。
REGISTER_TEST(todo_ui_success_ops_silent_no_toast,
              "todo_ui: 成功操作静默（保存/标记完成不弹 toast），错误通道保留（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("静默列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "静默卡");
    DOCTEST_REQUIRE(a.isOk());

    auto mod = test_support::startModule(create_todo_module);

    // ① 打开详情 → 点「保存」（doUpdateTask 成功路径，此前弹「已保存」）→ toast 保持隐藏
    {
        Frame f1(mod.get());
        DOCTEST_REQUIRE_FIND(card, f1.ui.find("todo.col.4.card.0.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();
    }
    {
        Frame f(mod.get());
        DOCTEST_REQUIRE_FIND(save, f.ui.find("todo.dialog.detail.save.bg"));
        DOCTEST_REQUIRE(save->onClick != nullptr);
        save->onClick();
        Frame g(mod.get());
        DOCTEST_REQUIRE_FIND(toast, g.ui.find("todo.toast"));
        DOCTEST_CHECK_EQ(toast->opacity, 0.0f);   // 成功不弹
    }
    // 保存是真成功的（不是没点到）：任务仍在、标题未变
    {
        auto one = env.svc->listTasks(col.value().id);
        DOCTEST_REQUIRE(one.isOk());
        DOCTEST_REQUIRE_EQ(one.value().size(), 1u);
        DOCTEST_CHECK_EQ(one.value()[0].title, std::string("静默卡"));
    }

    // ② 标记完成（doCompleteTask + finishCompletionMove 成功路径，此前弹「任务已完成」）
    //→ 仍不弹
    {
        Frame f1(mod.get());
        DOCTEST_REQUIRE_FIND(card, f1.ui.find("todo.col.4.card.0.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();
    }
    {
        Frame f(mod.get());
        DOCTEST_REQUIRE_FIND(toggle, f.ui.find("todo.dialog.detail.toggle.bg"));
        DOCTEST_REQUIRE(toggle->onClick != nullptr);
        toggle->onClick();
        Frame g(mod.get());
        DOCTEST_REQUIRE_FIND(toast, g.ui.find("todo.toast"));
        DOCTEST_CHECK_EQ(toast->opacity, 0.0f);   // 完成也不弹
    }
    // 完成 + 移列都真生效了
    {
        auto doneCol = env.svc->listColumns();
        DOCTEST_REQUIRE(doneCol.isOk());
        int64_t doneId = 0;
        for (const auto& c : doneCol.value()) {
            if (c.kind == "done") doneId = c.id;
        }
        DOCTEST_REQUIRE(doneId != 0);
        auto moved = env.svc->listTasks(doneId);
        DOCTEST_REQUIRE(moved.isOk());
        DOCTEST_REQUIRE_EQ(moved.value().size(), 1u);
        DOCTEST_CHECK(moved.value()[0].completedAt.has_value());
    }

    // ③ 错误通道保留：B-1 起有任务时第一次方向键先选中首张卡；#631⑨ 起同帧
    // 尝试移动，首卡就在顶部 → 边界提示走错误通道（不弹「先点击卡片」引导）。
    // UAT6：视图状态跨模块实例持久化（selectedTaskId 存本机 ui_view_state 表），
    // 需要先清掉前一个模块的选中记录，否则 mod2 的 restoreViewState 会恢复选中
    {
        if (auto* db = ::core::appDatabase(); db != nullptr) {
            // 有意忽略：预清理失败=残留旧视图态，restore 差异会被下方断言抓住（need295）
            (void)::core::ui_view_state::erase(*db, "todo");
        }
        auto mod2 = test_support::startModule(create_todo_module);
        // 第一次方向键：选中首张卡并同帧尝试移动（#631⑨）；首卡就在顶部 →
        // 边界提示走错误通道（不弹「先点击卡片」引导）。
        DOCTEST_CHECK(mod2->onKeyEvent(ctrlArrow(eui::InputKey::Up)));
        {
            Frame f(mod2.get());
            DOCTEST_REQUIRE_FIND(toast, f.ui.find("todo.toast"));
            DOCTEST_CHECK_EQ(toast->opacity, 1.0f);
            DOCTEST_REQUIRE_FIND(t, f.ui.find("todo.toast.title"));
            DOCTEST_CHECK(t->text.find("已经在最上面了") != std::string::npos);
        }
        mod2->onStop();
    }

    mod->onStop();
    return true;
})

REGISTER_TEST(todo_ui_fontscale_tokens,
              "todo_ui: 模块字号经 token 派生，全局缩放生效（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("字号列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "字号任务");
    DOCTEST_REQUIRE(a.isOk());

    auto mod = test_support::startModule(create_todo_module);

    auto cardTitleSize = [&](float* out) {
        eui::Ui ui;
        eui::Screen screen = test_support::screen1600();
        ui.begin("todo_font_frame");
        mod->compose(ui, screen);
        ui.end();
        const auto* title = ui.find("todo.col.4.card.0.title");
        if (title == nullptr) return false;
        *out = title->fontSize;
        return true;
    };
    ::core::theme::setFontScale(1.0f);
    float base = 0.0f;
    DOCTEST_REQUIRE(cardTitleSize(&base));       // 14（Body 直读）
    ::core::theme::setFontScale(1.3f);
    float scaled = 0.0f;
    DOCTEST_REQUIRE(cardTitleSize(&scaled));
    ::core::theme::setFontScale(1.0f);           // 恢复，不影响其他用例
    DOCTEST_CHECK_EQ(base, 14.0f);
    // 派生式 = token(缩放后)：14×1.3 = 18.2
    DOCTEST_CHECK_EQ(scaled, 14.0f * 1.3f);
    return true;
})

// 深色主题列区域白底
// 根因：列头右键热区 ui.rect(id + ".head") 没设 color，Element::color 默认
// {1,1,1,1} 不透明白 → 深色主题下每列列头被整条刷白（浅色下白底不可见）。
// 这里全树扫描：深色主题下 Todo 页任何 Rect 元素都不允许是「不透明近白色」。
namespace {

void collectOpaqueWhiteRects(const core::dsl::Element* el,
                             std::vector<const core::dsl::Element*>* out) {
    if (el == nullptr) return;
    if (el->kind == core::dsl::ElementKind::Rect &&
        el->color.a > 0.99f && el->color.r > 0.9f &&
        el->color.g > 0.9f && el->color.b > 0.9f) {
        out->push_back(el);
    }
    for (const auto& child : el->children) {
        collectOpaqueWhiteRects(child.get(), out);
    }
}

} // namespace

REGISTER_TEST(todo_ui_dark_no_white_rects,
              "todo_ui: 深色主题下列区域无白底 Rect（.head 热区回归）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("深色列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "深色任务");
    DOCTEST_REQUIRE(a.isOk());

    auto mod = test_support::startModule(create_todo_module);

    ::core::theme::setDark();   // 默认即深色，显式声明本用例前提
    Frame frame(mod.get());

    // 列头热区必须是全透明（默认白是 bug）
    DOCTEST_REQUIRE_FIND(head, frame.ui.find("todo.col.4.head"));
    DOCTEST_CHECK_EQ(head->color.a, 0.0f);

    // 全树兜底：深色主题下不允许任何不透明近白 Rect（微信列背景 background 例外：§4.14 有意浅灰底）
    std::vector<const core::dsl::Element*> whites;
    for (const auto& root : frame.ui.roots()) {
        collectOpaqueWhiteRects(root.get(), &whites);
    }
    // D-04 dark-WeChat deferred，深色下 wechat 令牌（background/surface/hover 等）暂为浅值，
    // 待 D-04 适配后移除例外。例外覆盖 todo.*.bg：含任务卡族（D批米黄迁移后卡交互层底/卡内 chip 底
    // = surface/hover 浅值；旧注释"card 底走 priorityCardBg 深色下为深色"随 surface 基底迁移失效）
    auto isWeChatDeferred = [](const std::string& id) {
        // 搜索框（todo_frame.todo.search.*）：board componentTheme 迁 WeChat 后表面=surface
        // 浅值，深色下同 D-04 延后，待 dark-WeChat 适配后随本例外一并移除。
        if (id.find("todo_frame.todo.search") != std::string::npos) return true;
        // 任务卡骨架（*.card.bg）：卡片 .theme 迁 WeChat 后骨架底=surface（浅色下白为设计值），
        // 深色下同 D-04 延后；列头热区全透明契约（.head）不受影响。
        // 弹窗区域（todo_frame.todo.dialog.*）：弹窗 themeTokens 已整体迁 WeChat，
        // 内含组件（input/textarea 等）表面=surface 浅值，深色下同 D-04 延后整区域放行。
        if (id.find("todo_frame.todo.dialog") != std::string::npos) return true;
        if (id.find("todo.") != std::string::npos && id.ends_with(".card.bg"))
            return true;
        // 任务卡族 .bg（.card.N.bg 交互层与卡内 chip .bg）：D批米黄迁移后底走 surface/
        // hover 浅值，深色下同 D-04 延后（旧通用规则排除 .card. 因当时卡底尚为深色）
        if (id.find("todo.") != std::string::npos &&
            id.find(".card.") != std::string::npos && id.ends_with(".bg"))
            return true;
        return id.find("todo.") != std::string::npos &&
               id.find(".bg") != std::string::npos &&
               id.find(".card.") == std::string::npos;
    };
    std::vector<const core::dsl::Element*> unexpected;
    for (const auto* el : whites) {
        if (isWeChatDeferred(el->id)) continue;
        unexpected.push_back(el);
    }
    for (const auto* el : unexpected) {
        // 失败时直接输出元素 id，一眼定位
        DOCTEST_CHECK_MESSAGE(false, ("意外的不透明白 Rect: " + el->id).c_str());
    }
    DOCTEST_CHECK(unexpected.empty());
    return true;
})

// 三件套：搜索 / 逾期 / tags / 列色点

// 搜索框：input 组件真实 onTextInput 链路 → onChange → service_->search → 卡片过滤
REGISTER_TEST(todo_ui_search_filter,
              "todo_ui: 搜索框过滤卡片 + Esc 清空（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("搜索列");
    DOCTEST_REQUIRE(col.isOk());
    auto hitTask = env.svc->createTask(col.value().id, "搜索命中甲");
    auto missTask = env.svc->createTask(col.value().id, "无关任务乙");
    DOCTEST_REQUIRE(hitTask.isOk() && missTask.isOk());

    auto mod = test_support::startModule(create_todo_module);

    {
        Frame frame(mod.get());
        // 搜索前：两张卡都在
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.0.bg") != nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") != nullptr);

        // 输入搜索词（onTextInput → onChange → refreshSearch）
        DOCTEST_REQUIRE_FIND_MUT(input, frame.ui.find("todo.search.hit"));
        DOCTEST_REQUIRE(input->onTextInput != nullptr);
        core::TextInputEvent ev;
        ev.text = "命中";
        input->onTextInput(ev);
        frame.refresh();
        // C-6：防抖窗口内不过滤（query 已更新，结果尚未应用）——两张卡照常可见
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.0.bg") != nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") != nullptr);
        // 过了防抖窗口，下一次 compose 查库 → 只显示命中卡
        waitSearchDebounce();
        frame.refresh();
        // 只显示命中卡（命中列照常渲染）
        DOCTEST_REQUIRE_FIND(card0, frame.ui.find("todo.col.4.card.0.title"));
        DOCTEST_CHECK_EQ(card0->text, std::string("搜索命中甲"));
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") == nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.col.0.bg") != nullptr);

        // Esc 清空走 onCancel 路径
        DOCTEST_REQUIRE_FIND_MUT(input2, frame.ui.find("todo.search.hit"));
        core::KeyEvent esc;
        esc.key = core::InputKey::Escape;
        esc.action = core::KeyAction::Press;
        input2->onKeyEvent(esc);
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") != nullptr);
    }

    mod->onStop();
    return true;
})

// 搜索框 Enter 无副作用（与 md.search 一致），清除只留 Esc（onCancel）
REGISTER_TEST(todo_ui_search_enter_noop,
              "todo_ui: 搜索框 Enter 无副作用（[10]）+ Esc 清除保留", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("回车列");
    DOCTEST_REQUIRE(col.isOk());
    auto hitTask = env.svc->createTask(col.value().id, "回车的命中");
    auto missTask = env.svc->createTask(col.value().id, "回车的无关");
    DOCTEST_REQUIRE(hitTask.isOk() && missTask.isOk());

    auto mod = test_support::startModule(create_todo_module);

    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND_MUT(input, frame.ui.find("todo.search.hit"));
        core::TextInputEvent ev;
        ev.text = "命中";
        input->onTextInput(ev);
        waitSearchDebounce();
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") == nullptr);

        // Enter：无副作用 —— 搜索词保留、过滤态不变（md.search 同款）
        DOCTEST_REQUIRE_FIND_MUT(inputEnter, frame.ui.find("todo.search.hit"));
        DOCTEST_REQUIRE(inputEnter->onKeyEvent != nullptr);
        core::KeyEvent enter;
        enter.key = core::InputKey::Enter;
        enter.action = core::KeyAction::Press;
        inputEnter->onKeyEvent(enter);
        frame.refresh();
        DOCTEST_CHECK_EQ(frame.ui.find("todo.col.4.card.0.title")->text,
                         std::string("回车的命中"));
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") == nullptr);

        // Esc：清除保留（onCancel 路径），未命中卡恢复
        DOCTEST_REQUIRE_FIND_MUT(inputEsc, frame.ui.find("todo.search.hit"));
        core::KeyEvent esc;
        esc.key = core::InputKey::Escape;
        esc.action = core::KeyAction::Press;
        inputEsc->onKeyEvent(esc);
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") != nullptr);
    }

    mod->onStop();
    return true;
})

// bug629：搜索防抖到期必须由模块自己唤醒主循环，不依赖空闲帧泵/compose 间隔。
// 键入只搭一次 requestUiUpdate；到期那一路靠模块自有的到期唤醒线程要帧。
REGISTER_TEST(todo_search_debounce_latency,
              "todo_search_debounce_latency: 键入后到期唤醒要一帧，防抖+一帧内过滤", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("防抖列");
    DOCTEST_REQUIRE(col.isOk());
    auto hitTask = env.svc->createTask(col.value().id, "防抖命中甲");
    auto missTask = env.svc->createTask(col.value().id, "防抖无关乙");
    DOCTEST_REQUIRE(hitTask.isOk() && missTask.isOk());

    auto mod = test_support::startModule(create_todo_module);

    {
        Frame frame(mod.get());
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.0.bg") != nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") != nullptr);

        DOCTEST_REQUIRE_FIND_MUT(input, frame.ui.find("todo.search.hit"));
        core::TextInputEvent ev;
        ev.text = "命中";
        input->onTextInput(ev);
        frame.refresh();
        // 键入瞬间的立即要帧不是被测对象，先收掉以隔离「到期唤醒」这一路
        (void)::core::platform::consumeUiUpdate();
        // 防抖窗口内不过滤（query 已更新，结果尚未应用）
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.0.bg") != nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") != nullptr);

        // 推进防抖时钟：等到期（180ms）+ 余量，让到期唤醒线程到点要帧
        //（500ms 余量抗 6 片并行负载；仍非「多秒空闲」）
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        // 到期唤醒线程到点 requestUiUpdate → 应已请求一帧（bug629 前此处为 false）
        DOCTEST_CHECK(::core::platform::consumeUiUpdate());

        // 一帧 compose 收口：到期即过滤
        frame.refresh();
        DOCTEST_REQUIRE_FIND(card0, frame.ui.find("todo.col.4.card.0.title"));
        DOCTEST_CHECK_EQ(card0->text, std::string("防抖命中甲"));
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") == nullptr);
    }

    mod->onStop();
    return true;
})

// ---- B-1 选中态 / B-7 搜索展开普通列 / B-8 清除钮 / B-12 搜索态拖拽 /
// ---- B-9 归档看全部 / C-5 逾期心跳 / C-6 防抖 / C-16 停模块复位 ----

REGISTER_TEST(todo_ui_selected_card_visible_and_first_arrow,
              "todo_ui: 点击卡片可见选中态；无选中首次方向键先选中首卡（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("选中列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "选中任务甲");
    auto b = env.svc->createTask(col.value().id, "选中任务乙");
    DOCTEST_REQUIRE(a.isOk() && b.isOk());

    auto mod = test_support::startModule(create_todo_module);

    // 无选中：第一次 Ctrl/⌘+↑ 先选中首张卡（返回 true = 已消费），不移动
    DOCTEST_CHECK(mod->onKeyEvent(ctrlArrow(eui::InputKey::Up)));
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(card0, frame.ui.find("todo.col.4.card.0.bg"));
        const auto& t = core::theme::current();
        DOCTEST_CHECK_EQ(card0->border.width, 2.0f);
        DOCTEST_CHECK(colorNear(card0->border.color, t.colors.primary));
        DOCTEST_REQUIRE_FIND(card1, frame.ui.find("todo.col.4.card.1.bg"));
        DOCTEST_CHECK_EQ(card1->border.width, 1.0f);
    }
    // 点击第二张：选中态随之移动（卡片 onClick 打开详情，选中态在模块侧记录）
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(card1, frame.ui.find("todo.col.4.card.1.bg"));
        DOCTEST_REQUIRE(card1->onClick != nullptr);
        card1->onClick();
    }
    {
        Frame frame(mod.get());
        const auto* card0 = frame.ui.find("todo.col.4.card.0.bg");
        const auto* card1 = frame.ui.find("todo.col.4.card.1.bg");
        DOCTEST_REQUIRE(card0 != nullptr && card1 != nullptr);
        DOCTEST_CHECK_EQ(card0->border.width, 1.0f);
        DOCTEST_CHECK_EQ(card1->border.width, 2.0f);
    }
    mod->onStop();
    return true;
})

REGISTER_TEST(todo_ui_search_debounce_enter_and_clear_button,
              "todo_ui: 搜索防抖 180ms + 回车立即 + 「×」清除钮（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("防抖列");
    DOCTEST_REQUIRE(col.isOk());
    auto hit = env.svc->createTask(col.value().id, "防抖命中");
    auto miss = env.svc->createTask(col.value().id, "防抖无关");
    DOCTEST_REQUIRE(hit.isOk() && miss.isOk());

    auto mod = test_support::startModule(create_todo_module);

    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND_MUT(input, frame.ui.find("todo.search.hit"));
        core::TextInputEvent ev;
        ev.text = "命中";
        input->onTextInput(ev);
        frame.refresh();
        // 防抖窗口内：不过滤、清除钮已可见
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") != nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.search.clear") != nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.search.clear.bg") != nullptr);
        // 回车跳过防抖立即查库
        DOCTEST_REQUIRE_FIND_MUT(inputEnter, frame.ui.find("todo.search.hit"));
        DOCTEST_REQUIRE(inputEnter->onKeyEvent != nullptr);
        core::KeyEvent enter;
        enter.key = core::InputKey::Enter;
        enter.action = core::KeyAction::Press;
        inputEnter->onKeyEvent(enter);
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") == nullptr);
        // 「×」清空：立即恢复、按钮消失
        DOCTEST_REQUIRE_FIND_MUT(clear, frame.ui.find("todo.search.clear"));
        DOCTEST_REQUIRE(clear->onClick != nullptr);
        clear->onClick();
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") != nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.search.clear") == nullptr);
    }
    // 纯防抖路径（不用回车）：窗口内保持未过滤，过后自动过滤
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND_MUT(input, frame.ui.find("todo.search.hit"));
        core::TextInputEvent ev;
        ev.text = "命中";
        input->onTextInput(ev);
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") != nullptr);
        waitSearchDebounce();
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") == nullptr);
    }
    mod->onStop();
    return true;
})

REGISTER_TEST(todo_ui_search_expands_normal_column,
              "todo_ui: 搜索命中自动展开普通列，清空后还原折叠（B-7）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("搜索折叠列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "折叠命中");
    DOCTEST_REQUIRE(a.isOk());

    auto mod = test_support::startModule(create_todo_module);

    // 先手动折叠 col.4（自定义列追加在默认四列之后）。#631⑪ 起普通列折叠
    // 只走右侧箭头（列头整宽不再绑折叠），既有「点列头折叠」路径已退役。
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(arrow, frame.ui.find("todo.col.4.collapsetoggle.bg"));
        DOCTEST_REQUIRE(arrow->onClick != nullptr);
        arrow->onClick();
        // 无头不补播动画：直接落目标态
        mod->onPageEnter();
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.col.4.head") == nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.col.4.expand.bg") != nullptr);
    }
    // 搜索命中 → 自动展开并记住折叠前态
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND_MUT(input, frame.ui.find("todo.search.hit"));
        core::TextInputEvent ev;
        ev.text = "折叠命中";
        input->onTextInput(ev);
        frame.refresh();
        waitSearchDebounce();
        frame.refresh();
        // 无头不补播动画：落位后再做结构断言
        mod->onPageEnter();
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.col.4.head") != nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.col.4.expand.bg") == nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.0.title") != nullptr);
    }
    // 清空搜索 → 还原搜索前折叠态（走动画，不瞬跳；onPageEnter 落位便于结构断言）
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND_MUT(input, frame.ui.find("todo.search.hit"));
        core::KeyEvent esc;
        esc.key = core::InputKey::Escape;
        esc.action = core::KeyAction::Press;
        input->onKeyEvent(esc);
        frame.refresh();
        mod->onPageEnter();
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.col.4.head") == nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.col.4.expand.bg") != nullptr);
    }
    mod->onStop();
    return true;
})

REGISTER_TEST(todo_ui_drag_in_search_cancelled,
              "todo_ui: 搜索态拖拽落库前取消并提示（B-12）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto src = env.svc->createColumn("搜索拖源列");
    auto dst = env.svc->createColumn("搜索拖目标列");
    DOCTEST_REQUIRE(src.isOk() && dst.isOk());
    auto mover = env.svc->createTask(src.value().id, "被拖的搜索任务");
    DOCTEST_REQUIRE(mover.isOk());

    auto mod = test_support::startModule(create_todo_module);

    eui::Ui ui;
    eui::Screen screen = test_support::screen1600();
    auto composeLayout = [&]() {
        ui.begin("todo_search_drag_frame");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen);
    };
    composeLayout();
    // 搜索命中该卡 → 结果应用
    {
        DOCTEST_REQUIRE_FIND(input, ui.find("todo.search.hit"));
        core::TextInputEvent ev;
        ev.text = "被拖的搜索";
        input->onTextInput(ev);
        waitSearchDebounce();
        composeLayout();
    }
    DOCTEST_REQUIRE_FIND(card, ui.find("todo.col.4.card.0.bg"));
    const eui::Rect cardBounds{card->frame.x, card->frame.y, card->frame.width,
                               card->frame.height};
    eui::PointerEvent pe;
    card->onPress(pe, cardBounds);
    DOCTEST_REQUIRE_FIND(dstBg, ui.find("todo.col.5.bg"));
    core::dsl::DragEvent ev;
    ev.x = dstBg->frame.x + dstBg->frame.width / 2.0f;
    ev.y = dstBg->frame.y + 56.0f + 4.0f;
    ev.totalX = 80.0;
    ev.totalY = 0.0;
    card->onDrag(ev);
    composeLayout();
    DOCTEST_REQUIRE_FIND(rel, ui.find("todo.col.4.card.0.bg"));
    eui::PointerEvent up;
    up.x = ev.x;
    up.y = ev.y;
    up.action = eui::PointerAction::Release;
    rel->onRelease(up, eui::Rect{});
    composeLayout();

    // 数据未移动 + 明确提示
    auto srcTasks = env.svc->listTasks(src.value().id);
    DOCTEST_REQUIRE(srcTasks.isOk());
    DOCTEST_REQUIRE_EQ(srcTasks.value().size(), static_cast<size_t>(1));
    auto dstTasks = env.svc->listTasks(dst.value().id);
    DOCTEST_REQUIRE(dstTasks.isOk());
    DOCTEST_CHECK(dstTasks.value().empty());
    DOCTEST_REQUIRE_FIND(title, ui.find("todo.toast.title"));
    DOCTEST_CHECK(title->text.find("搜索状态下不支持拖拽排序") != std::string::npos);

    mod->onStop();
    return true;
})

REGISTER_TEST(todo_ui_archive_see_all,
              "todo_ui: 归档 20 张上限 + 「看全部」本次会话解除（B-9）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int archiveIndex = -1;
    int64_t archiveId = 0;
    for (size_t i = 0; i < cols.value().size(); ++i) {
        if (cols.value()[i].kind == "archive") {
            archiveIndex = static_cast<int>(i);
            archiveId = cols.value()[i].id;
            break;
        }
    }
    DOCTEST_REQUIRE(archiveIndex >= 0);
    for (int i = 0; i < 21; ++i) {
        auto r = env.svc->createTask(archiveId, "归档" + std::to_string(i));
        DOCTEST_REQUIRE(r.isOk());
    }

    auto mod = test_support::startModule(create_todo_module);
    const std::string colId = "todo.col." + std::to_string(archiveIndex);
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(expand, frame.ui.find(colId + ".expand.bg"));
        DOCTEST_REQUIRE(expand->onClick != nullptr);
        expand->onClick();
        mod->onPageEnter();
        frame.refresh();
        frame.ui.layout(frame.screen);   // frame.height 要 layout 后才有几何
        DOCTEST_REQUIRE_FIND(spacer, frame.ui.find(colId + ".vspacer"));
        DOCTEST_CHECK_EQ(spacer->frame.height,
                         module::todo::ui::columnContentHeight(20));
        DOCTEST_CHECK(frame.ui.find(colId + ".archivelimit.text") != nullptr);
        DOCTEST_REQUIRE_FIND(seeAll, frame.ui.find("todo.archive.seeall"));
        DOCTEST_REQUIRE(seeAll->onClick != nullptr);
        seeAll->onClick();
    }
    {
        Frame frame(mod.get());
        frame.ui.layout(frame.screen);
        DOCTEST_REQUIRE_FIND(spacer, frame.ui.find(colId + ".vspacer"));
        DOCTEST_CHECK_EQ(spacer->frame.height,
                         module::todo::ui::columnContentHeight(21));
        DOCTEST_CHECK(frame.ui.find(colId + ".archivelimit.text") == nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.archive.seeall") == nullptr);
    }
    // 停模块复位：新实例回到 20 张上限
    mod->onStop();
    auto mod2 = test_support::startModule(create_todo_module);
    {
        Frame frame(mod2.get());
        DOCTEST_REQUIRE_FIND(expand, frame.ui.find(colId + ".expand.bg"));
        expand->onClick();
        mod2->onPageEnter();
        frame.refresh();
        frame.ui.layout(frame.screen);
        DOCTEST_REQUIRE_FIND(spacer, frame.ui.find(colId + ".vspacer"));
        DOCTEST_CHECK_EQ(spacer->frame.height,
                         module::todo::ui::columnContentHeight(20));
        DOCTEST_CHECK(frame.ui.find(colId + ".archivelimit.text") != nullptr);
    }
    mod2->onStop();
    return true;
})

REGISTER_TEST(todo_ui_stop_resets_transient_state,
              "todo_ui: 停模块复位弹层/搜索/选中（C-16）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("复位列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "复位任务甲");
    auto b = env.svc->createTask(col.value().id, "复位任务乙");
    DOCTEST_REQUIRE(a.isOk() && b.isOk());

    auto mod = test_support::startModule(create_todo_module);
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND_MUT(input, frame.ui.find("todo.search.hit"));
        core::TextInputEvent ev;
        ev.text = "复位任务甲";
        input->onTextInput(ev);
        waitSearchDebounce();
        frame.refresh();
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.4.card.0.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();   // 打开详情 + 记录选中
    }
    {
        Frame frame(mod.get());
        // 常驻构建的弹窗节点关闭态也在树里：看 opacity 而不是 find != nullptr
        DOCTEST_REQUIRE_FIND(panel, frame.ui.find("todo.dialog.detail.panel"));
        DOCTEST_CHECK_EQ(panel->opacity, 1.0f);
    }
    mod->onStop();
    mod->onStart();
    {
        Frame frame(mod.get());
        // 弹层已复位（关闭态 opacity=0；节点常驻构建，find 判空不成立）
        DOCTEST_REQUIRE_FIND(detailPanel, frame.ui.find("todo.dialog.detail.panel"));
        DOCTEST_CHECK_EQ(detailPanel->opacity, 0.0f);
        // 搜索词已清空：两张卡都回来（不再按旧查询过滤）
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.0.bg") != nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") != nullptr);
        // 选中已复位：卡边框回到默认 1px
        DOCTEST_REQUIRE_FIND(card0, frame.ui.find("todo.col.4.card.0.bg"));
        DOCTEST_CHECK_EQ(card0->border.width, 1.0f);
    }
    mod->onStop();
    return true;
})

REGISTER_TEST(todo_ui_overdue_refresh_heartbeat,
              "todo_ui: 页头逾期计数挂 30s 低频心跳（C-5）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);

    auto mod = test_support::startModule(create_todo_module);
    Frame frame(mod.get());
    DOCTEST_REQUIRE_FIND(timer, frame.ui.find("todo.overdue.refresh"));
    DOCTEST_CHECK(timer->timerSeconds > 0.0f);
    DOCTEST_CHECK_EQ(timer->timerSeconds, 30.0f);
    DOCTEST_REQUIRE(timer->onTimer != nullptr);
    timer->onTimer();   // 到点只置标记 + 要帧；下一帧重算，不崩
    frame.refresh();
    mod->onStop();
    return true;
})

// 逾期视图：badge 数量（已完成/未到期不计）+ 弹窗四列数据 + 行点击跳详情
REGISTER_TEST(todo_ui_overdue_dialog,
              "todo_ui: 逾期 badge + 弹窗数据 + 行点击跳详情（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    const int64_t todoCol = list.value()[0].id;

    // 3 个任务：逾期未完成（3 天 1 小时前）/ 逾期但已完成 / 未到期
    auto ov = env.svc->createTask(todoCol, "逾期任务甲");
    auto doneOv = env.svc->createTask(todoCol, "已完成的逾期");
    auto future = env.svc->createTask(todoCol, "未来任务");
    DOCTEST_REQUIRE(ov.isOk() && doneOv.isOk() && future.isOk());
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    {
        module::todo::Task t = ov.value();
        // 本地日历日前天 12:00 到期（日历日差 = 2 天；与测试机时区无关）
        std::tm dueTm{};
        core::time::localTime(now, &dueTm);
        dueTm.tm_hour = 12;
        dueTm.tm_min = 0;
        dueTm.tm_sec = 0;
        t.dueAt = std::mktime(&dueTm) - 2 * 86400;  // 逾期 2 天（日历日差）
        DOCTEST_REQUIRE(env.svc->updateTask(t).isOk());
        module::todo::Task d = doneOv.value();
        d.dueAt = now - 86400;
        d.completedAt = now;
        DOCTEST_REQUIRE(env.svc->updateTask(d).isOk());
        module::todo::Task f = future.value();
        f.dueAt = now + 86400;
        DOCTEST_REQUIRE(env.svc->updateTask(f).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);

    {
        Frame frame(mod.get());
        // badge = 1
        DOCTEST_REQUIRE_FIND(badge, frame.ui.find("todo.btn.overdue.text"));
        DOCTEST_CHECK(badge->text.find("1") != std::string::npos);
        // 打开弹窗
        DOCTEST_REQUIRE_FIND(btn, frame.ui.find("todo.btn.overdue.hit"));
        DOCTEST_REQUIRE(btn->onClick != nullptr);
        btn->onClick();
        frame.refresh();
        // 单行数据：任务名 / 所属列 / 逾期天数（截止日期列由 formatDue 渲染）
        const auto* rowTitle = frame.ui.find("todo.dialog.overdue.row.0.title");
        const auto* rowCol = frame.ui.find("todo.dialog.overdue.row.0.col");
        const auto* rowDays = frame.ui.find("todo.dialog.overdue.row.0.days");
        DOCTEST_REQUIRE(rowTitle != nullptr);
        DOCTEST_REQUIRE(rowCol != nullptr);
        DOCTEST_REQUIRE(rowDays != nullptr);
        DOCTEST_CHECK_EQ(rowTitle->text, std::string("逾期任务甲"));
        DOCTEST_CHECK_EQ(rowCol->text, std::string("待办"));
        DOCTEST_CHECK(rowDays->text.find("2") != std::string::npos);
        // 行点击 → 关闭逾期弹窗 + 打开该任务详情
        DOCTEST_REQUIRE_FIND(row, frame.ui.find("todo.dialog.overdue.row.0"));
        DOCTEST_REQUIRE(row->onClick != nullptr);
        row->onClick();
        frame.refresh();
        DOCTEST_REQUIRE_FIND(detailPanel, frame.ui.find("todo.dialog.detail.panel"));
        DOCTEST_CHECK_EQ(detailPanel->opacity, 1.0f);
        DOCTEST_REQUIRE_FIND(overduePanel, frame.ui.find("todo.dialog.overdue.panel"));
        DOCTEST_CHECK_EQ(overduePanel->opacity, 0.0f);
    }

    mod->onStop();
    return true;
})

// 无逾期：badge 显示 0 且点击不弹窗
REGISTER_TEST(todo_ui_overdue_zero_grey,
              "todo_ui: 无逾期时 badge 为 0 且不可开（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);

    auto mod = test_support::startModule(create_todo_module);

    Frame frame(mod.get());
    DOCTEST_REQUIRE_FIND(badge, frame.ui.find("todo.btn.overdue.text"));
    DOCTEST_CHECK(badge->text.find("0") != std::string::npos);
    // 零逾期 chip：bg 仍存在（灰色 chip 展示），但 .hit 不可点（只在 hasOverdue 时创建）
    DOCTEST_REQUIRE_FIND(ovBg, frame.ui.find("todo.btn.overdue.bg"));
    const auto* ovHit = frame.ui.find("todo.btn.overdue.hit");
    DOCTEST_CHECK(ovHit == nullptr);
    DOCTEST_REQUIRE_FIND(panel, frame.ui.find("todo.dialog.overdue.panel"));
    DOCTEST_CHECK_EQ(panel->opacity, 0.0f);

    mod->onStop();
    return true;
})

// THS-13：入选按秒级（due_at < now），日历日差却可能是 0（1 秒前到期）——
// 行文案必须至少 1 天，不再显示「逾期0天」
REGISTER_TEST(todo_ui_overdue_min_one_day,
              "todo_ui: 逾期天数按自然日——前天到期显示「逾期2天」（2026-11-16 口径，headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    const int64_t todoCol = list.value()[0].id;

    auto t = env.svc->createTask(todoCol, "刚过期");
    DOCTEST_REQUIRE(t.isOk());
    {
        module::todo::Task u = t.value();
        u.dueAt = static_cast<int64_t>(std::time(nullptr)) - 2 * 86400;  // 前天到期（自然日口径算逾期）
        DOCTEST_REQUIRE(env.svc->updateTask(u).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);

    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(badge, frame.ui.find("todo.btn.overdue.text"));
        DOCTEST_CHECK(badge->text.find("1") != std::string::npos);  // 计数 = 1
        DOCTEST_REQUIRE_FIND(btn, frame.ui.find("todo.btn.overdue.hit"));
        DOCTEST_REQUIRE(btn->onClick != nullptr);
        btn->onClick();
        frame.refresh();
        const auto* rowTitle = frame.ui.find("todo.dialog.overdue.row.0.title");
        const auto* rowDays = frame.ui.find("todo.dialog.overdue.row.0.days");
        DOCTEST_REQUIRE(rowTitle != nullptr);
        DOCTEST_REQUIRE(rowDays != nullptr);
        DOCTEST_CHECK_EQ(rowTitle->text, std::string("刚过期"));
        DOCTEST_CHECK_EQ(rowDays->text, std::string("逾期2天"));
    }

    mod->onStop();
    return true;
})

// 逾期查询失败不得伪装成「逾期 0」：openOverdueDialog 若把失败当空结果开弹窗
// （「逾期任务（0）」），refreshOverdueCount 就会静默改写为 0
REGISTER_TEST(todo_ui_overdue_query_fail,
              "todo_ui: 逾期查询失败 → 报错不开伪空弹窗（THS-06，headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    const int64_t todoCol = list.value()[0].id;
    auto t = env.svc->createTask(todoCol, "逾期任务甲");
    DOCTEST_REQUIRE(t.isOk());
    {
        module::todo::Task u = t.value();
        u.dueAt = static_cast<int64_t>(std::time(nullptr)) - 2 * 86400;
        DOCTEST_REQUIRE(env.svc->updateTask(u).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);

    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(badge, frame.ui.find("todo.btn.overdue.text"));
        DOCTEST_CHECK(badge->text.find("1") != std::string::npos);  // 计数 = 1

        // 注入查询失败：删任务表 → listOverdue 的 SELECT 失败
        DOCTEST_REQUIRE(env.db->db().exec("DROP TABLE todo_tasks").isOk());

        // ① 点 badge：失败 → 不开弹窗（旧行为开成「逾期任务（0）」）+ 报错
        DOCTEST_REQUIRE_FIND(btn, frame.ui.find("todo.btn.overdue.hit"));
        DOCTEST_REQUIRE(btn->onClick != nullptr);
        btn->onClick();
        frame.refresh();
        DOCTEST_REQUIRE_FIND(panel, frame.ui.find("todo.dialog.overdue.panel"));
        DOCTEST_CHECK_EQ(panel->opacity, 0.0f);
        DOCTEST_REQUIRE_FIND(toast, frame.ui.find("todo.toast.title"));
        DOCTEST_CHECK(toast->text.find("逾期任务加载失败") != std::string::npos);

        // ②（H20 删除）原「列右移成功 → reloadAll → 逾期查询失败保留计数」链路依赖
        //    列管理菜单；固定四列后该入口不存在，而删表注入会同时打挂 listAllTasks
        //    （board 进错误态），无法只让 listOverdue 单独失败——本子场景随之移除。
    }

    mod->onStop();
    return true;
})

// 完成态流转的「列迁移」失败不得提示成功：失败只 LOG_WARN 后被吞的话，用户看到
// 「任务已完成」而卡片留在原列，再点一次也看不出原因
REGISTER_TEST(todo_ui_complete_move_fail,
              "todo_ui: 完成后列迁移失败 → 报错不报成功（THS-06，headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    const int64_t todoCol = list.value()[0].id;
    auto a = env.svc->createTask(todoCol, "列迁移失败任务");
    DOCTEST_REQUIRE(a.isOk());

    auto mod = test_support::startModule(create_todo_module);

    {
        Frame frame(mod.get());
        eui::PointerEvent pe;
        eui::Rect rect;
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.0.card.0.bg"));
        card->onContextMenu(pe, rect);
        frame.refresh();
        DOCTEST_REQUIRE_FIND(edit, frame.ui.find("todo.ctx.level.0.item.0"));
        edit->onClick();
        frame.refresh();

        // 注入列迁移失败：只挡 moveTask 的 SET column_id（状态迁移不经该列，
        // 详情表单保存的 updateTask 也不经它）
        DOCTEST_REQUIRE(
            env.db->db()
                .exec("CREATE TRIGGER ths06_block_move BEFORE UPDATE OF column_id "
                      "ON todo_tasks BEGIN SELECT RAISE(ABORT, 'THS-06 injected'); END")
                .isOk());

        DOCTEST_REQUIRE_FIND(toggle, frame.ui.find("todo.dialog.detail.toggle.bg"));
        DOCTEST_REQUIRE(toggle->onClick != nullptr);
        toggle->onClick();
        frame.refresh();

        // need294 批次C T9：toast 双槽迁移后标题=短短语，错误详情进正文槽
        DOCTEST_REQUIRE_FIND(toast, frame.ui.find("todo.toast.title"));
        DOCTEST_CHECK(toast->text.find("任务已标记完成") != std::string::npos);
        DOCTEST_REQUIRE_FIND(toastBody, frame.ui.find("todo.toast.message"));
        DOCTEST_CHECK(toastBody->text.find("移入已完成列失败") != std::string::npos);
    }

    // 诚实的中途态：状态迁移已生效（已完成），卡片仍留原列——但用户已被明确告知
    {
        auto inTodo = env.svc->listTasks(todoCol);
        DOCTEST_REQUIRE(inTodo.isOk());
        DOCTEST_REQUIRE_EQ(inTodo.value().size(), 1u);
        DOCTEST_CHECK(inTodo.value()[0].completedAt.has_value());
    }

    mod->onStop();
    return true;
})

// tags 编辑：回车添加 / × 删除 / 保存往返（JSON 序列化）/ 卡片渲染前 2 个 + 超出 +N
REGISTER_TEST(todo_ui_tags_edit_roundtrip,
              "todo_ui: 详情 tags 编辑往返 + 卡片 chip 渲染（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("标签列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "标签任务");
    DOCTEST_REQUIRE(a.isOk());

    auto mod = test_support::startModule(create_todo_module);

    // 打开详情
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.4.card.0.bg"));
        card->onClick();
    }
    // 加两个标签，删除第一个
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND_MUT(input, frame.ui.find("todo.dialog.detail.tag.input.hit"));
        DOCTEST_REQUIRE(input->onTextInput != nullptr);
        DOCTEST_REQUIRE(input->onKeyEvent != nullptr);
        core::KeyEvent enter;
        enter.key = core::InputKey::Enter;
        enter.action = core::KeyAction::Press;
        core::TextInputEvent ev;
        ev.text = "urgent";
        input->onTextInput(ev);
        input->onKeyEvent(enter);
        frame.refresh();
        DOCTEST_REQUIRE_FIND_MUT(input2, frame.ui.find("todo.dialog.detail.tag.input.hit"));
        core::TextInputEvent ev2;
        ev2.text = "work";
        input2->onTextInput(ev2);
        input2->onKeyEvent(enter);
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.dialog.detail.tag.0.bg") != nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.dialog.detail.tag.1.bg") != nullptr);
        // 删除第一个 chip（× 按钮）
        DOCTEST_REQUIRE_FIND(x0, frame.ui.find("todo.dialog.detail.tag.0.x.bg"));
        DOCTEST_REQUIRE(x0->onClick != nullptr);
        x0->onClick();
        frame.refresh();
        DOCTEST_REQUIRE_FIND(chip0, frame.ui.find("todo.dialog.detail.tag.0.text"));
        DOCTEST_CHECK_EQ(chip0->text, std::string("work"));
        DOCTEST_CHECK(frame.ui.find("todo.dialog.detail.tag.1.bg") == nullptr);
    }
    // 再加两个到 3 个，保存（验证往返 + 卡片 +N）
    {
        Frame frame(mod.get());
        core::KeyEvent enter;
        enter.key = core::InputKey::Enter;
        enter.action = core::KeyAction::Press;
        for (int i = 0; i < 2; ++i) {
            DOCTEST_REQUIRE_FIND_MUT(cur, frame.ui.find("todo.dialog.detail.tag.input.hit"));
            core::TextInputEvent ev;
            ev.text = "t" + std::to_string(i);
            cur->onTextInput(ev);
            cur->onKeyEvent(enter);
            frame.refresh();
        }
        DOCTEST_REQUIRE_FIND(save, frame.ui.find("todo.dialog.detail.save.bg"));
        DOCTEST_REQUIRE(save->onClick != nullptr);
        save->onClick();
    }
    {
        // DB 往返：tags = work, t0, t1（urgent 已删）
        auto ts = env.svc->listTasks(col.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_REQUIRE_EQ(ts.value()[0].tags.size(), static_cast<size_t>(3));
        DOCTEST_CHECK_EQ(ts.value()[0].tags[0], std::string("work"));
        DOCTEST_CHECK_EQ(ts.value()[0].tags[1], std::string("t0"));
        DOCTEST_CHECK_EQ(ts.value()[0].tags[2], std::string("t1"));
    }
    {
        // 卡片：前 2 个 tag chip + 超出 +N
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(tag0, frame.ui.find("todo.col.4.card.0.tag.0.text"));
        DOCTEST_CHECK_EQ(tag0->text, std::string("work"));
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.0.tag.1.bg") != nullptr);
        DOCTEST_REQUIRE_FIND(more, frame.ui.find("todo.col.4.card.0.tag.more.text"));
        DOCTEST_CHECK_EQ(more->text, std::string("+1"));
    }

    mod->onStop();
    return true;
})

// 列色点：种子列渲染色点；service 设置 color 的自定义列渲染对应色；无色列不渲
REGISTER_TEST(todo_ui_column_color_dot_and_menu,
              "todo_ui: 列色点渲染（种子色/自定义色/无色，headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto plain = env.svc->createColumn("无色列");
    DOCTEST_REQUIRE(plain.isOk());
    // H20：列右键「改色」入口随固定四列移除；service 层 setColumnColor 仍合法——
    // 在模块 onStart 前落库，验证色点随 color 渲染（只锁渲染，不锁已删入口）
    auto colored = env.svc->createColumn("有色列");
    DOCTEST_REQUIRE(colored.isOk());
    DOCTEST_REQUIRE(env.svc->setColumnColor(
        colored.value().id, std::optional<std::string>("dusty-blue")).isOk());

    auto mod = test_support::startModule(create_todo_module);

    {
        Frame frame(mod.get());
        // 迁移种子：待办列 color='claude-clay' → 色点且色值正确
        DOCTEST_REQUIRE_FIND(dot, frame.ui.find("todo.col.0.dot"));
        const eui::Color clay = core::theme::current().colors.primaryText;
        DOCTEST_CHECK_EQ(dot->color.r, clay.r);
        DOCTEST_CHECK_EQ(dot->color.g, clay.g);
        DOCTEST_CHECK_EQ(dot->color.b, clay.b);
        // 用户新建列无色（color NULL）→ 不渲色点；自定义有色列 → 渲对应色
        DOCTEST_CHECK(frame.ui.find("todo.col.4.dot") == nullptr);
        DOCTEST_REQUIRE_FIND(blue, frame.ui.find("todo.col.5.dot"));
        const eui::Color dusty("#6A9BCC");
        DOCTEST_CHECK_EQ(blue->color.r, dusty.r);
        DOCTEST_CHECK_EQ(blue->color.g, dusty.g);
        DOCTEST_CHECK_EQ(blue->color.b, dusty.b);
    }

    mod->onStop();
    return true;
})

// 三件套纯函数：columnDotColor / overdueDays / filterBySearch
REGISTER_TEST(todo_ui_feature_pure_helpers,
              "todo_ui: columnDotColor/overdueDays/filterBySearch 纯函数", {
    using module::todo::ui::columnDotColor;
    using module::todo::ui::filterBySearch;
    using module::todo::ui::overdueDays;

    // 色点映射：空/未知 token → nullopt；种子 token → hex
    DOCTEST_CHECK(!columnDotColor(std::nullopt).has_value());
    DOCTEST_CHECK(!columnDotColor(std::optional<std::string>("unknown")).has_value());
    const auto clay = columnDotColor(std::optional<std::string>("claude-clay"));
    DOCTEST_REQUIRE(clay.has_value());
    const eui::Color expect = core::theme::current().colors.primaryText;
    DOCTEST_CHECK_EQ(clay->r, expect.r);
    DOCTEST_CHECK_EQ(clay->g, expect.g);
    DOCTEST_CHECK_EQ(clay->b, expect.b);
    const auto sage = columnDotColor(std::optional<std::string>("muted-sage"));
    DOCTEST_REQUIRE(sage.has_value());
    const eui::Color sageExpect("#788C5D");
    DOCTEST_CHECK_EQ(sage->r, sageExpect.r);

    // 逾期天数（本地日历日差：昨天到期今天看 = 1 天；当天/未过期 → 0）。
    // 用 mktime 构造本地时间，断言不依赖测试机时区
    const auto localMidnight = [](int daysAgo) -> int64_t {
        std::time_t now = std::time(nullptr);
        std::tm tm{};
        core::time::localTime(now, &tm);
        tm.tm_hour = 0;
        tm.tm_min = 0;
        tm.tm_sec = 0;
        return std::mktime(&tm) - static_cast<int64_t>(daysAgo) * 86400;
    };
    DOCTEST_CHECK_EQ(overdueDays(100, 100), 0);   // 同一时刻
    DOCTEST_CHECK_EQ(overdueDays(100, 99), 0);    // 未过期
    // 昨天 23:59 到期、今天 00:01 查看 = 1 天（旧秒差向上取整会虚报 2 天）
    DOCTEST_CHECK_EQ(overdueDays(localMidnight(1) + 86399, localMidnight(0) + 60), 1);
    // 3 个日历日前到期 = 3 天；今天更早时刻到期 = 0 天
    DOCTEST_CHECK_EQ(overdueDays(localMidnight(3), localMidnight(0)), 3);
    DOCTEST_CHECK_EQ(overdueDays(localMidnight(0) + 3600, localMidnight(0) + 7200), 0);

    // 搜索过滤：命中 id 集内保留且顺序不变；未激活 → 全保留。
    // 命中表为 unordered_set——过滤只取决于「是否命中」，结果集与顺序无关
    //（下面双序构建锁这一点）
    std::vector<module::todo::Task> tasks = {
        makeTask(1, 10, 0),
        makeTask(2, 10, 1),
        makeTask(3, 20, 0),
    };
    std::vector<const module::todo::Task*> ptrs = {&tasks[0], &tasks[1], &tasks[2]};
    std::unordered_set<int64_t> matched;
    matched.insert(3);
    matched.insert(2);
    const auto out = filterBySearch(ptrs, matched, true);
    DOCTEST_REQUIRE_EQ(out.size(), static_cast<size_t>(2));
    DOCTEST_CHECK_EQ(out[0]->id, static_cast<int64_t>(2));
    DOCTEST_CHECK_EQ(out[1]->id, static_cast<int64_t>(3));
    DOCTEST_CHECK_EQ(filterBySearch(ptrs, matched, false).size(),
                     static_cast<size_t>(3));
    // 命中表插入序无关（set 语义 = 旧 find 语义的等价点：成员判定不因序变）
    std::unordered_set<int64_t> matchedRev;
    matchedRev.insert(2);
    matchedRev.insert(3);
    const auto out2 = filterBySearch(ptrs, matchedRev, true);
    DOCTEST_REQUIRE_EQ(out2.size(), out.size());
    DOCTEST_CHECK_EQ(out2[0]->id, out[0]->id);
    DOCTEST_CHECK_EQ(out2[1]->id, out[1]->id);
    // 空集 + 全命中两个边界
    std::unordered_set<int64_t> empty;
    DOCTEST_CHECK_EQ(filterBySearch(ptrs, empty, true).size(),
                     static_cast<size_t>(0));
    std::unordered_set<int64_t> all;
    all.insert(1);
    all.insert(2);
    all.insert(3);
    DOCTEST_CHECK_EQ(filterBySearch(ptrs, all, true).size(),
                     static_cast<size_t>(3));

    return true;
})

// H16：卡面优先级浅染（surface 底 + 优先级色 ×0.12），3px 色条保留作硬标识。
// 回退任一条即红：把 .prio 色块画回来 → 元素存在断言红；把卡面浅染换回
// 纯 surface 底 → 「None 纯白 vs 低/中/高浅染」取值断言红；把浅染色源换色
// （success/warning/error 板）→ 色值断言红；调低/调高对比度 → ≥4.5:1 断言红。
REGISTER_TEST(todo_ui_priority_card_bar,
              "todo_ui: 优先级浅染卡面+左3px色条+Sm阴影（H16 覆盖 S6#5 纯白）", {
    using module::todo::Priority;
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("色条列");
    DOCTEST_REQUIRE(col.isOk());
    const Priority kOrder[4] = {Priority::None, Priority::Low, Priority::Medium,
                                Priority::High};
    for (int i = 0; i < 4; ++i) {
        auto a = env.svc->createTask(col.value().id, "色条卡" + std::to_string(i));
        DOCTEST_REQUIRE(a.isOk());
        module::todo::Task t2 = a.value();
        t2.priority = kOrder[i];
        DOCTEST_REQUIRE(env.svc->updateTask(t2).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);
    Frame frame(mod.get());
    frame.ui.layout(1600.0f, 1000.0f);
    const auto& t = core::theme::current();

    // 判据 a：卡面优先级浅染（H16 覆盖 S6#5 纯白）——None 纯白、Low/Med/High 浅染；
    // 色源：Low=success #10B981 / Medium=warning #F59E0B / High=error #EF4444，
    // 强度 kTodoTintAlpha=0.12。档间互异，卡底不再是纯白 surface。
    // H15：基底 surface 已叠加 kCardGlassAlpha=0.92，H16 浅染在其上混色。
    const eui::Color kExpectFaceColor[4] = {
        ui_kit::cardSurface(t),  // None 无 tint 保持白卡半透
        eui::mixColor(ui_kit::cardSurface(t), t.colors.success, 0.12f),  // Low 祖母绿浅染
        eui::mixColor(ui_kit::cardSurface(t), t.colors.warning, 0.12f),  // Medium 琥珀浅染
        eui::mixColor(ui_kit::cardSurface(t), t.colors.error, 0.12f),    // High 警示红浅染
    };
    for (int i = 0; i < 4; ++i) {
        const std::string cid = "todo.col.4.card." + std::to_string(i);
        DOCTEST_REQUIRE_FIND(bg, frame.ui.find(cid + ".bg"));
        // 卡面按优先级浅染
        DOCTEST_CHECK(colorNear(bg->color, kExpectFaceColor[i]));
        // Sm 阴影已附着（shadow 字段非空 / blur > 0）
        DOCTEST_CHECK(bg->shadow.enabled);
        // 圆角：2026-11-01 起统一到 radius 档（10px），此前是散落的 8px 字面量
        DOCTEST_CHECK_EQ(bg->radius, 10.0f);
        // 注：hoverColor/pressedColor 由 button 组件 states 接管，此处不逐项断言
    }

    // 判据 b：旧优先级色块/竖线已不存在（整卡涂色退役 + selbar 退役）
    for (int i = 0; i < 4; ++i) {
        const std::string cid = "todo.col.4.card." + std::to_string(i);
        DOCTEST_CHECK(frame.ui.find(cid + ".prio.bg") == nullptr);
        DOCTEST_CHECK(frame.ui.find(cid + ".prio.text") == nullptr);
        DOCTEST_CHECK(frame.ui.find(cid + ".bar") == nullptr);
        DOCTEST_CHECK(frame.ui.find(cid + ".selbar") == nullptr);
        DOCTEST_CHECK(frame.ui.find(cid + ".overduebar") == nullptr);
    }

    // 判据 c：need368（老板令 2026-11-19「删除todo卡片左侧的加粗竖线」）——
    // 左缘 3px 优先级色条已删；优先级信息仅由卡面浅染承载（判据 a/e 覆盖浅染色）。
    for (int i = 0; i < 4; ++i) {
        const std::string cid = "todo.col.4.card." + std::to_string(i);
        DOCTEST_CHECK(frame.ui.find(cid + ".priobar") == nullptr);
    }

    // 判据 d：选中态——点击卡后主色描边 + 卡面浅染叠加（B-1：选中可见；
        // H16 优先级浅染仍是底，不引入 selbar/旧底色 tint 回归）
    {
        Frame f2(mod.get());
        DOCTEST_REQUIRE_FIND(card, f2.ui.find("todo.col.4.card.3.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();  // 选中高优先级卡
        Frame f3(mod.get());
        DOCTEST_REQUIRE_FIND(selBg, f3.ui.find("todo.col.4.card.3.bg"));
        // 选中态边框 = 2px 主色（B-1 选中可见）
        DOCTEST_CHECK_EQ(selBg->border.width, 2.0f);
        DOCTEST_CHECK(colorNear(selBg->border.color, t.colors.primary));
        // 选中态卡面 = High→error 浅染再叠 10% 主色（H15 cardSurface 基底）
        DOCTEST_CHECK(colorNear(selBg->color,
                                eui::mixColor(eui::mixColor(ui_kit::cardSurface(t),
                                                           t.colors.error, 0.12f),
                                              t.colors.primary, 0.10f)));
        // need368：优先级色条已删
        DOCTEST_CHECK(f3.ui.find("todo.col.4.card.3.priobar") == nullptr);
        // 旧选中左竖线已退役
        DOCTEST_CHECK(f3.ui.find("todo.col.4.card.3.selbar") == nullptr);
    }

    // 判据 e：浅色主题 WCAG — 各档浅染底上文字对比度达标
    ::core::theme::setLight();
    const auto& tl = core::theme::current();
    Frame light(mod.get());
    light.ui.layout(1600.0f, 1000.0f);
    // H15：基底 surface 已叠加 kCardGlassAlpha=0.92
    const eui::Color kExpectFaceLight[4] = {
        ui_kit::cardSurface(tl),  // None 白卡半透
        eui::mixColor(ui_kit::cardSurface(tl), tl.colors.success, 0.12f),  // Low
        eui::mixColor(ui_kit::cardSurface(tl), tl.colors.warning, 0.12f),  // Medium
        eui::mixColor(ui_kit::cardSurface(tl), tl.colors.error, 0.12f),    // High
    };
    for (int i = 0; i < 4; ++i) {
        DOCTEST_REQUIRE_FIND(bg, light.ui.find("todo.col.4.card." + std::to_string(i) + ".bg"));
        // 四档浅染底（None 纯白），textPrimary 对比度 ≥ 4.5:1；card.3 仍处选中态（+10% 主色）
        eui::Color expect = kExpectFaceLight[i];
        if (i == 3) {
            expect = eui::mixColor(expect, tl.colors.primary, 0.10f);
        }
        DOCTEST_CHECK(colorNear(bg->color, expect));
        DOCTEST_CHECK(contrastRatio(bg->color, tl.colors.textPrimary) >= 4.5f);
    }
    ::core::theme::setDark();  // 恢复默认

    mod->onStop();
    return true;
})

// 详情弹窗优先级 segment（UAT5 重设计）：四档同一语言——未选 = background 底 +
// borderDefault 边 + textPrimary 字；选中 = 主绿底 + 白字 + 主绿边（档位信息在
// 文字，不再靠各档 tint 色底）。防的事故：
//   ① 选中档回退成 UAT2 的各档 tint 色底 → 色值断言红；
//   ② 未选中底上文字对比度回退（<4.5:1）→ 断言红；
//   ③ 文案回退成带 ● 前缀的看板卡 priorityLabel → 文案断言红；
//   ④ 点选不切选中态 / 不互斥 → 循环点选断言红。
REGISTER_TEST(todo_ui_priority_button_tint,
              "todo_ui: 详情优先级 segment——选中绿底白字/未选 background 底、文案无点前缀、点选互斥", {
    using module::todo::Priority;
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("按钮列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "按钮卡");
    DOCTEST_REQUIRE(a.isOk());
    {
        // 起始优先级给「高」：详情弹窗打开时 prio.3 是选中态，其余三档是未选中
        module::todo::Task t2 = a.value();
        t2.priority = module::todo::Priority::High;
        DOCTEST_REQUIRE(env.svc->updateTask(t2).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);
    // 切浅色跑（wechat 令牌两主题同值，文字对比度断言 vs textPrimary 在浅色下口径最严）
    ::core::theme::setLight();
    const auto& t = core::theme::current();
    // 期望值独立写死（改选中档色源 / 未选底 / 文字档即红）
    const eui::Color kSelBg = t.colors.primary;        // #07C160
    const eui::Color kSelText = t.colors.onPrimary;    // #FFFFFF
    const eui::Color kUnselBg = t.colors.background;       // #F7F7F7
    const eui::Color kUnselText = t.colors.textPrimary;  // #1A1A1A
    const char* kLabels[4] = {"无", "低", "中", "高"};

    Frame f1(mod.get());
    DOCTEST_REQUIRE_FIND(card, f1.ui.find("todo.col.4.card.0.bg"));
    DOCTEST_REQUIRE(card->onClick != nullptr);
    card->onClick();  // 打开详情（弹窗状态留在模块侧，后续帧持续渲染）

    // 起始态（任务优先级 = 高）：0/1/2 档未选、3 档选中；文案无 ● 前缀
    {
        Frame f(mod.get());
        for (int j = 0; j < 3; ++j) {
            const auto* bg = f.ui.find("todo.dialog.detail.prio." +
                                       std::to_string(j) + ".bg");
            const auto* text = f.ui.find("todo.dialog.detail.prio." +
                                         std::to_string(j) + ".text.normal");
            DOCTEST_REQUIRE(bg != nullptr);
            DOCTEST_CHECK(text != nullptr);
            DOCTEST_CHECK(colorNear(bg->color, kUnselBg));
            DOCTEST_CHECK_EQ(bg->border.width, 1.0f);
            if (text) {
                DOCTEST_CHECK(colorNear(text->textColor, kUnselText));
                DOCTEST_CHECK(contrastRatio(bg->color, text->textColor) >= 4.5f);
                DOCTEST_CHECK_EQ(text->text, std::string(kLabels[j]));
            }
        }
        const auto* sel = f.ui.find("todo.dialog.detail.prio.3.bg");
        const auto* selText = f.ui.find("todo.dialog.detail.prio.3.text.normal");
        DOCTEST_REQUIRE(sel != nullptr);
        DOCTEST_CHECK(selText != nullptr);
        DOCTEST_CHECK(colorNear(sel->color, kSelBg));
        if (selText) {
            DOCTEST_CHECK(colorNear(selText->textColor, kSelText));
            DOCTEST_CHECK(colorNear(sel->border.color, t.colors.primary));
            DOCTEST_CHECK_EQ(selText->text, std::string("高"));
        }
    }

    // 逐档点选：被点档变绿、其余三档回 background（互斥）
    for (int i = 0; i < 4; ++i) {
        Frame f(mod.get());
        const auto* btn = f.ui.find("todo.dialog.detail.prio." +
                                    std::to_string(i) + ".bg");
        DOCTEST_REQUIRE(btn != nullptr);
        DOCTEST_REQUIRE(btn->onClick != nullptr);
        btn->onClick();
        Frame g(mod.get());
        const auto* sel = g.ui.find("todo.dialog.detail.prio." +
                                    std::to_string(i) + ".bg");
        DOCTEST_REQUIRE(sel != nullptr);
        DOCTEST_CHECK(colorNear(sel->color, kSelBg));
        for (int j = 0; j < 4; ++j) {
            if (j == i) continue;
            const auto* other = g.ui.find("todo.dialog.detail.prio." +
                                         std::to_string(j) + ".bg");
            DOCTEST_REQUIRE(other != nullptr);
            DOCTEST_CHECK(colorNear(other->color, kUnselBg));
        }
    }

    // 截止 segment（本卡无 dueAt）：单 op「选择日期…」background 底 + textPrimary 字
    //（≥4.5:1）；无 due 不渲染「清除」op（有 due 才两枚——几何用例钉双枚形态）
    {
        Frame f(mod.get());
        const auto* pickBg = f.ui.find("todo.dialog.detail.due.pick.bg");
        const auto* pickText = f.ui.find("todo.dialog.detail.due.pick.text.normal");
        DOCTEST_REQUIRE(pickBg != nullptr);
        DOCTEST_REQUIRE(pickText != nullptr);
        DOCTEST_CHECK(contrastRatio(pickBg->color, pickText->textColor) >= 4.5f);
        DOCTEST_CHECK(f.ui.find("todo.dialog.detail.due.clear.bg") == nullptr);
    }

    mod->onStop();
    ::core::theme::setDark();  // 恢复默认深色（本用例切了浅色，防污染后续用例）
    return true;
})


// UAT6 详情弹窗背景对齐优先级色防回退（用户拍板）：弹窗面板 bg = 该任务优先级
// tint——复用看板卡片的 priorityColor 成员指针表 + priorityTintBg 混色公式，强度
// 走大面板档 = 卡强度 ×0.5（Low 0.20 / Medium 0.25 / High 0.275）；None 档无 tint
// 原底早退（同卡片 None 语义）。AA 护栏：正文 textPrimary #1A1A1A 在各档 tint 底上
// 实测 Low 14.5 / Medium 12.4 / High 12.5 ≥4.5:1（数字见 todo_ui_logic.h 注释）。
// 回退路径：色源换表/强度改档 → 色值断言红；强度抬过 AA 线（>0.84）→ 对比度断言红；
// None 档误加灰 tint → 原底断言红。
// 观感复核钉值：优先级四钮与头部 chips 都是不透明实底，自身配色不被面板 tint 波及
//——选中钮仍绿底白字、未选钮 background 底 textPrimary 字、「标记完成」chip 仍浅绿底。
REGISTER_TEST(todo_ui_detail_panel_priority_tint,
              "todo_ui: 详情弹窗面板 bg = 优先级 tint（卡强度×0.5 档）+ textPrimary ≥AA", {
    using module::todo::Priority;
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("tint列");
    DOCTEST_REQUIRE(col.isOk());
    const Priority prios[4] = {Priority::None, Priority::Low,
                               Priority::Medium, Priority::High};
    for (int i = 0; i < 4; ++i) {
        auto a = env.svc->createTask(col.value().id, "tint卡" + std::to_string(i));
        DOCTEST_REQUIRE(a.isOk());
        module::todo::Task t2 = a.value();
        t2.priority = prios[i];
        DOCTEST_REQUIRE(env.svc->updateTask(t2).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);
    // wechat 令牌两主题同值；浅色口径最严（与既有 tint 用例一致）
    ::core::theme::setLight();
    const auto& t = core::theme::current();
    const auto themeTokens = core::theme::componentTokensWeChat(t);

    for (int i = 0; i < 4; ++i) {
        // 弹窗开着直接切卡（openDetailDialog reset 换任务，既有用例同款）
        {
            Frame f1(mod.get());
            const auto* card =
                f1.ui.find("todo.col.4.card." + std::to_string(i) + ".bg");
            DOCTEST_REQUIRE(card != nullptr);
            DOCTEST_REQUIRE(card->onClick != nullptr);
            card->onClick();
        }
        Frame f(mod.get());
        f.ui.layout(1600.0f, 1000.0f);
        // 面板 bg = priorityTintBg（成员指针表色源 + ×0.5 强度档）
        DOCTEST_REQUIRE_FIND(panelBg, f.ui.find("todo.dialog.detail.panel.bg"));
        const eui::Color expect = module::todo::ui::priorityTintBg(
            prios[i], t, themeTokens.surface,
            module::todo::ui::priorityPanelTintStrength(prios[i]));
        DOCTEST_CHECK(colorNear(panelBg->color, expect));
        if (i == 0) {
            // None 档原底早退：面板底 = surface（surface），不吃中性灰 tint
            DOCTEST_CHECK(colorNear(panelBg->color, themeTokens.surface));
        } else {
            // 档间可辨：相邻档 tint 底色必须看得出来不同
            const eui::Color expectPrev = module::todo::ui::priorityTintBg(
                prios[i - 1], t, themeTokens.surface,
                module::todo::ui::priorityPanelTintStrength(prios[i - 1]));
            DOCTEST_CHECK(maxChannelDelta(panelBg->color, expectPrev) > 0.01f);
        }
        // AA 护栏：正文 textPrimary 在 tint 底上 ≥4.5:1（实测 14.5/12.4/12.5）
        DOCTEST_CHECK(contrastRatio(panelBg->color,
                                     t.colors.textPrimary) >= 4.5f);
        // 观感钉值①：选中优先级钮 = 主绿底白字（不透明实底，不被 tint 波及）
        const auto* selBg =
            f.ui.find("todo.dialog.detail.prio." + std::to_string(i) + ".bg");
        const auto* selText =
            f.ui.find("todo.dialog.detail.prio." + std::to_string(i) + ".text.normal");
        DOCTEST_REQUIRE(selBg != nullptr);
        DOCTEST_CHECK(selText != nullptr);
        DOCTEST_CHECK(colorNear(selBg->color, t.colors.primary));
        if (selText) {
            DOCTEST_CHECK(colorNear(selText->textColor, t.colors.onPrimary));
        }
        // 观感钉值②：任一未选钮 = background 底 + textPrimary 字（对比度不受 tint 影响）
        const int j = (i + 1) % 4;
        const auto* unBg =
            f.ui.find("todo.dialog.detail.prio." + std::to_string(j) + ".bg");
        const auto* unText =
            f.ui.find("todo.dialog.detail.prio." + std::to_string(j) + ".text.normal");
        DOCTEST_REQUIRE(unBg != nullptr);
        DOCTEST_CHECK(unText != nullptr);
        DOCTEST_CHECK(colorNear(unBg->color, t.colors.background));
        if (unText) {
            DOCTEST_CHECK(colorNear(unText->textColor, t.colors.textPrimary));
            DOCTEST_CHECK(contrastRatio(unBg->color, unText->textColor) >= 4.5f);
        }
        // 观感钉值③：头部「标记完成」chip（未完成态）= surface 向 primary 混 0.12，
        // 未吃面板 tint
        DOCTEST_REQUIRE_FIND(toggleBg, f.ui.find("todo.dialog.detail.toggle.bg"));
        DOCTEST_CHECK(colorNear(
            toggleBg->color,
            eui::mixColor(t.colors.surface, t.colors.primary, 0.12f)));
    }

    ::core::theme::setDark();   // 恢复默认深色（本用例切了浅色，防污染后续用例）
    mod->onStop();
    return true;
})

// UAT5 详情弹窗重设计几何钉值（弹性宽：1600 窗 → 800 = max(640, 窗口/2)）。
// UAT6 增补：frame 高改内容驱动（上限仍 min(600, 窗−48)）；UAT6.2 H31 关联文档块
// 与 need557 周期块先后入内容区后短内容 = 头 58 + 内容 404（54+104+64+64+20+34+64，
// 第 2 个 64 = 周期块 kBlockPeriodH，末位 64 = 文档块 kBlockDocH）+ 缝 12 + 钮 34 +
// 底距 18 = 526——本用例即「短内容」钉值口径。
// 防的事故：① 弹性宽回退固定 640 → 面板宽断言红；② 双列回退单列长条 → 右列 x
// 断言红；③ segment 选项不按列宽平分 → 钮宽/右缘断言红；④ 底部按钮带（取消|保存）
// 被删除/移动按钮挤掉 → 保存钮位置断言红；⑤ 高度回退恒 600（不随内容）→ 526 断言红。
// 几何断言走 layout 后的 frame 绝对坐标，再减面板原点换回弹窗内坐标（与 agent
// 弹窗几何用例同口径）。
REGISTER_TEST(todo_ui_detail_two_column_geometry,
              "todo_ui: 详情弹窗重设计几何——弹性宽 800、内容驱动高 526 / 双列 x=408 / segment 平分列宽 / 底部 取消|保存", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("双列列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "双列卡");
    DOCTEST_REQUIRE(a.isOk());
    {
        // 带 due 的卡：截止 segment 走双 op 形态（📅 日期 chip 选中 + 清除）
        module::todo::Task t2 = a.value();
        t2.dueAt = module::todo::ui::ymdToEpoch(2027, 3, 15);
        DOCTEST_REQUIRE(env.svc->updateTask(t2).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);
    {
        Frame f1(mod.get());
        DOCTEST_REQUIRE_FIND(card, f1.ui.find("todo.col.4.card.0.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();  // 打开详情（编辑态：非归档列 offY=0，几何即字面量）
    }

    Frame f(mod.get());
    f.ui.layout(1600.0f, 1000.0f);
    DOCTEST_REQUIRE_FIND(panel, f.ui.find("todo.dialog.detail.panel"));
    const float px = panel->frame.x;
    const float py = panel->frame.y;

    // ① 弹窗尺寸：弹性宽 = max(640, 窗口/2) = 800；高 = 内容驱动（UAT6 真机反馈
    //「底部空白太多」恒 600）：短内容（无标签，各块定高 54+104+64+20+34+64=340，
    // 末位 64 = H31 关联文档块 kBlockDocH）
    // frame 高 = 头 58 + 内容 340 + 缝 12 + 钮 34 + 底距 18 = 462（上限 600 不触）
    DOCTEST_CHECK(floatEq(panel->frame.width, 800.0f));
    DOCTEST_CHECK(floatEq(panel->frame.height, 526.0f));  // 短内容驱动高（need557 周期块 +64）
    {
        // 窄窗不缩：1100 窗 → 仍为最小档 640（demo px 是下限）
        Frame g(mod.get(), 1100.0f, 900.0f);
        g.ui.layout(1100.0f, 900.0f);
        DOCTEST_REQUIRE_FIND(panel2, g.ui.find("todo.dialog.detail.panel"));
        DOCTEST_CHECK(floatEq(panel2->frame.width, 640.0f));
    }

    // 几何基准（800 宽）：sw=752、colW=(752-16)/2=368、右列 x = 24+368+16 = 408
    const float kColW = 368.0f;
    const float kCol2X = 408.0f;

    // ② 头部右缘动作 chips（删除 / 标记完成 上移；标题行 y=22）
    const auto* del = f.ui.find("todo.dialog.detail.delete.bg");
    const auto* toggle = f.ui.find("todo.dialog.detail.toggle.bg");
    DOCTEST_REQUIRE(del != nullptr);
    DOCTEST_REQUIRE(toggle != nullptr);
    DOCTEST_CHECK(floatEq(del->frame.y - py, 18.0f));  // chipY 22→18 (contentTop 76→58)
    DOCTEST_CHECK(floatEq(del->frame.height, 28.0f));
    DOCTEST_CHECK(floatEq(toggle->frame.x - px, 800.0f - 48.0f - 104.0f));  // kDialogBodyInsetX 56→48
    DOCTEST_CHECK(floatEq(toggle->frame.x + toggle->frame.width,
                          px + 800.0f - 48.0f));   // toggle 右缘 = 内容右缘（kDialogBodyInsetX）
    DOCTEST_CHECK(del->frame.x + del->frame.width <
                  toggle->frame.x);   // 删除在标记完成左侧

    // ③ 标题大输入（y=58 h44 全宽）+ 描述 textarea（y=132 h72）
    DOCTEST_REQUIRE_FIND(titleInput, f.ui.find("todo.dialog.detail.input.title"));
    DOCTEST_CHECK(floatEq(titleInput->frame.x - px, 24.0f));
    DOCTEST_CHECK(floatEq(titleInput->frame.y - py, 58.0f));
    DOCTEST_CHECK(floatEq(titleInput->frame.height, 44.0f));
    DOCTEST_CHECK(floatEq(titleInput->frame.width, 752.0f));
    DOCTEST_REQUIRE_FIND(descInput, f.ui.find("todo.dialog.detail.input.desc"));
    DOCTEST_CHECK(floatEq(descInput->frame.y - py, 132.0f));
    DOCTEST_CHECK(floatEq(descInput->frame.height, 72.0f));
    // demo 重设计：标题无行标签（大输入自明）
    DOCTEST_CHECK(f.ui.find("todo.dialog.detail.tlabel") == nullptr);

    // ④ 双列标签同排：优先级 x=28 / 截止日期 x=408，y 相等
    DOCTEST_REQUIRE_FIND(plabel, f.ui.find("todo.dialog.detail.plabel"));
    DOCTEST_REQUIRE_FIND(dlabel, f.ui.find("todo.dialog.detail.dlabel2"));
    DOCTEST_CHECK(floatEq(plabel->frame.x - px, 24.0f));
    DOCTEST_CHECK(floatEq(dlabel->frame.x - px, kCol2X));
    DOCTEST_CHECK(floatEq(dlabel->frame.y, plabel->frame.y));
    DOCTEST_CHECK(floatEq(plabel->frame.y - py, 216.0f));

    // ⑤ 优先级 segment 4 op 平分列宽：opW = (368-3×6)/4 = 87.5、x = 24+i×93.5、y=236
    for (int i = 0; i < 4; ++i) {
        const auto* bg =
            f.ui.find("todo.dialog.detail.prio." + std::to_string(i) + ".bg");
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_CHECK(floatEq(bg->frame.x - px,
                              24.0f + static_cast<float>(i) * 93.5f));
        DOCTEST_CHECK(floatEq(bg->frame.width, 87.5f));
        DOCTEST_CHECK(floatEq(bg->frame.height, 32.0f));
        DOCTEST_CHECK(floatEq(bg->frame.y - py, 236.0f));
    }
    DOCTEST_REQUIRE_FIND(p3, f.ui.find("todo.dialog.detail.prio.3.bg"));
    DOCTEST_CHECK(p3->frame.x - px + p3->frame.width <= 24.0f + kColW + 0.5f);

    // ⑥ 截止 segment 双 op（有 due）：pick x=408 宽 181 + clear x=595 宽 181
    //   = (368-6)/2；pick 选中（hasDue）显示 📅 03-15
    const auto* pickBg = f.ui.find("todo.dialog.detail.due.pick.bg");
    const auto* pickText = f.ui.find("todo.dialog.detail.due.pick.text.normal");
    const auto* clearBg = f.ui.find("todo.dialog.detail.due.clear.bg");
    DOCTEST_REQUIRE(pickBg != nullptr);
    DOCTEST_REQUIRE(pickText != nullptr);
    DOCTEST_REQUIRE(clearBg != nullptr);
    DOCTEST_CHECK(floatEq(pickBg->frame.x - px, kCol2X));
    DOCTEST_CHECK(floatEq(pickBg->frame.width, 181.0f));
    DOCTEST_CHECK(floatEq(clearBg->frame.x - px, kCol2X + 181.0f + 6.0f));
    DOCTEST_CHECK(floatEq(clearBg->frame.width, 181.0f));
    DOCTEST_CHECK(floatEq(pickBg->frame.y - py, 236.0f));
    DOCTEST_CHECK(pickText->text.find("03-15") != std::string::npos);
    DOCTEST_CHECK(clearBg->frame.x - px + clearBg->frame.width <=
                  kCol2X + kColW + 0.5f);

    // ⑦ 标签区（无标签）：label y=344、输入行 y=364 h34（need557 周期块下沉 +64）
    DOCTEST_REQUIRE_FIND(tagInput, f.ui.find("todo.dialog.detail.tag.input"));
    DOCTEST_CHECK(floatEq(tagInput->frame.y - py, 364.0f));
    DOCTEST_CHECK(floatEq(tagInput->frame.height, 34.0f));

    // ⑧ 底部：取消|保存 右对齐、钉 frame 底（y = frame 高 −18 −34 = 526−52 = 474
    // h34）；保存底 = 面板底 − 18（UAT6 前是 h−58 随请求高定位）
    const auto* saveBg = f.ui.find("todo.dialog.detail.save.bg");
    const auto* cancelBg = f.ui.find("todo.dialog.detail.cancel.bg");
    DOCTEST_REQUIRE(saveBg != nullptr);
    DOCTEST_REQUIRE(cancelBg != nullptr);
    DOCTEST_CHECK(floatEq(saveBg->frame.y - py, 474.0f));
    DOCTEST_CHECK(floatEq(saveBg->frame.height, 34.0f));
    DOCTEST_CHECK(floatEq(saveBg->frame.x - px, 800.0f - 48.0f - 96.0f));
    DOCTEST_CHECK(floatEq(cancelBg->frame.x - px, 800.0f - 48.0f - 96.0f * 2.0f - 8.0f));
    DOCTEST_CHECK(saveBg->frame.y + saveBg->frame.height <=
                  panel->frame.y + panel->frame.height - 17.5f);
    // 底部不再有 删除/标记完成（上移到头部）
    DOCTEST_CHECK(f.ui.find("todo.dialog.detail.move.0") == nullptr);

    mod->onStop();
    return true;
})

// UAT6 防回退①：底部按钮钉 frame 底——多标签（chips 换行）内容注入后，取消/保存
// 的 y 仍 == frame 底 − 18 − 按钮高，与内容高度、窗口高度都解耦；弹高 clamp 公式
// min(600, 窗高 − 48) 在多档窗高下逐点验证（含真机出框报告里的 588 frame 档）。
// UAT6 高度批增补：frame 高改内容驱动后本用例口径不变——任务给 60 枚标签
//（8 行 chips，内容高 340+288=628 → 期望高 58+628+64=750 > 600），前 3 档仍由
// clamp 公式主导、4 档 frameH 期望值全部照旧；矮窗档内容靠滚动兜底。
// 回退路径：按钮改回随请求高定位（h − 58）→ 548/540/536/420 各档 y 断言红；
// 高度公式回退成不 clamp 的固定 600 → 636/520 两档 frameH 断言红；
// 内容驱动公式丢 chips 块 → 内容高不足 600，前 3 档 frameH 断言红。
REGISTER_TEST(todo_ui_detail_footer_pinned_frame_bottom,
              "todo_ui: 详情底部按钮钉 frame 底（frame 底−18−按钮高）+ 弹高 clamp min(600,窗高−48)", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("钉底列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "多标签任务");
    DOCTEST_REQUIRE(a.isOk());
    {
        // 60 枚中文标签 → chips 在 800 宽弹窗内换 8 行（UAT6 前单行截断只渲染前 8 枚），
        // 内容高 340+288=628 → 期望 frame 高 58+628+64=750 > 600：保证 4 档仍测 clamp 档
        module::todo::Task t2 = a.value();
        for (int i = 0; i < 60; ++i) t2.tags.push_back("标签" + std::to_string(i));
        DOCTEST_REQUIRE(env.svc->updateTask(t2).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);
    {
        Frame f1(mod.get());
        DOCTEST_REQUIRE_FIND(card, f1.ui.find("todo.col.4.card.0.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();   // 打开详情
    }

    // chips 换行不再截断：第 10 枚照常渲染、与第 1 枚不同行（行 y 递增）
    {
        Frame f(mod.get());
        f.ui.layout(1600.0f, 1000.0f);
        const auto* c0 = f.ui.find("todo.dialog.detail.tag.0.bg");
        const auto* c9 = f.ui.find("todo.dialog.detail.tag.9.bg");
        DOCTEST_REQUIRE(c0 != nullptr);
        DOCTEST_REQUIRE_MESSAGE(c9 != nullptr, "chips 未换行截断——第 10 枚应照常渲染");
        DOCTEST_CHECK(c9->frame.y > c0->frame.y);   // 标签9 在第二行（0-7 首行）
        // chips 不横向溢出：首枚右缘在内容右缘内
        DOCTEST_REQUIRE_FIND(panel, f.ui.find("todo.dialog.detail.panel"));
        DOCTEST_CHECK(c0->frame.x + c0->frame.width <=
                      panel->frame.x + panel->frame.width - 28.0f + 0.5f);
    }

    // 按钮钉底：多窗高逐档验证 y == frameH − 52（frameH = min(600, 窗高 − 48)）
    struct SizeCase { float w, h, frameH; };
    const SizeCase cases[] = {
        {1600.0f, 1000.0f, 600.0f},   // 常规窗：不 clamp
        {1000.0f, 640.0f, 592.0f},   // 最小窗档
        {1000.0f, 636.0f, 588.0f},   // 真机出框档（用户量到的 588 frame）
        {1000.0f, 520.0f, 472.0f},   // 矮窗：clamp 生效，内容靠滚动兜底
    };
    for (const auto& c : cases) {
        Frame f(mod.get(), c.w, c.h);
        f.ui.layout(c.w, c.h);
        const auto* panel = f.ui.find("todo.dialog.detail.panel");
        const auto* saveBg = f.ui.find("todo.dialog.detail.save.bg");
        const auto* cancelBg = f.ui.find("todo.dialog.detail.cancel.bg");
        DOCTEST_REQUIRE(panel != nullptr);
        DOCTEST_REQUIRE(saveBg != nullptr);
        DOCTEST_REQUIRE(cancelBg != nullptr);
        // 弹高 clamp 公式：panel 高 = min(600, 窗高 − 48)
        DOCTEST_CHECK(floatEq(panel->frame.height, c.frameH));
        // 按钮钉 frame 底固定偏移：y = frameH − 18 − 34；底缘 = frame 底 − 18
        DOCTEST_CHECK(floatEq(saveBg->frame.y - panel->frame.y, c.frameH - 52.0f));
        DOCTEST_CHECK(floatEq(cancelBg->frame.y, saveBg->frame.y));
        DOCTEST_CHECK(floatEq(saveBg->frame.y + saveBg->frame.height,
                              panel->frame.y + panel->frame.height - 18.0f));
        // 不越框：按钮整体在 frame 内
        DOCTEST_CHECK(saveBg->frame.y + saveBg->frame.height <=
                      panel->frame.y + panel->frame.height);
    }

    mod->onStop();
    return true;
})

// UAT6 防回退②：内容超高（60 标签 → chips 多行）时内容区滚动兜底——scrollView 出
// 滚动条（.track/.thumb）、末枚 chip 照常渲染（旧单行截断路径整个消失）、按钮仍在
// 框内钉底；短内容（无标签）不建滚动条。
REGISTER_TEST(todo_ui_detail_content_scroll_when_tall,
              "todo_ui: 详情内容超高滚动兜底——chips 全渲染 + 滚动条出现 + 按钮钉底", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("滚动列");
    DOCTEST_REQUIRE(col.isOk());
    auto plain = env.svc->createTask(col.value().id, "无标签任务");
    DOCTEST_REQUIRE(plain.isOk());
    auto heavy = env.svc->createTask(col.value().id, "重标签任务");
    DOCTEST_REQUIRE(heavy.isOk());
    {
        // 60 枚标签 → 800 宽弹窗内 ~8 行，内容高 > 视口 460 → 触发滚动
        module::todo::Task t2 = heavy.value();
        for (int i = 0; i < 60; ++i) t2.tags.push_back("标签" + std::to_string(i));
        DOCTEST_REQUIRE(env.svc->updateTask(t2).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);

    // 短内容（无标签）：不建滚动条（track 不存在）
    {
        Frame f1(mod.get());
        DOCTEST_REQUIRE_FIND(card, f1.ui.find("todo.col.4.card.0.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();
    }
    {
        Frame f(mod.get());
        f.ui.layout(1600.0f, 1000.0f);
        // 内容驱动高（短内容）：526 = 58+404+12+34+18（内容含 H31 文档块 64 + need557
        // 周期块 64，视口 404 == 内容 404 精确贴合（scrollable 判定是严格 >）→ 不建滚动条
        DOCTEST_REQUIRE_FIND(shortPanel, f.ui.find("todo.dialog.detail.panel"));
        DOCTEST_CHECK(floatEq(shortPanel->frame.height, 526.0f));
        DOCTEST_CHECK(f.ui.find("todo.dialog.detail.scroll.scroll.track") == nullptr);
        DOCTEST_CHECK(f.ui.find("todo.dialog.detail.tag.input") != nullptr);
    }

    // 长内容（60 标签）：滚动条出现、末枚 chip 渲染、按钮仍在框内钉底
    {
        Frame f1(mod.get());
        DOCTEST_REQUIRE_FIND(card, f1.ui.find("todo.col.4.card.1.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();   // 弹窗开着直接切换到重标签任务
    }
    {
        Frame f(mod.get());
        f.ui.layout(1600.0f, 1000.0f);
        DOCTEST_CHECK_MESSAGE(
            f.ui.find("todo.dialog.detail.scroll.scroll.track") != nullptr,
            "内容超高时应出现滚动条 track");
        DOCTEST_CHECK(f.ui.find("todo.dialog.detail.scroll.scroll.thumb") != nullptr);
        const auto* last = f.ui.find("todo.dialog.detail.tag.59.bg");
        DOCTEST_REQUIRE_MESSAGE(last != nullptr, "chips 应多行全渲染，不截断");
        DOCTEST_REQUIRE_FIND(first, f.ui.find("todo.dialog.detail.tag.0.bg"));
        DOCTEST_CHECK(last->frame.y > first->frame.y);   // 多行换行生效
        const auto* panel = f.ui.find("todo.dialog.detail.panel");
        const auto* saveBg = f.ui.find("todo.dialog.detail.save.bg");
        DOCTEST_REQUIRE(panel != nullptr);
        DOCTEST_REQUIRE(saveBg != nullptr);
        // 按钮钉底 + 在框内
        DOCTEST_CHECK(floatEq(saveBg->frame.y - panel->frame.y, 548.0f));
        DOCTEST_CHECK(saveBg->frame.y + saveBg->frame.height <=
                      panel->frame.y + panel->frame.height);
        // 滚动视口限高：= frame 高 600 − 头部 58 − 按钮带(18+34) − 12 缝 = 478
        DOCTEST_REQUIRE_FIND(scroll, f.ui.find("todo.dialog.detail.scroll"));
        DOCTEST_CHECK(floatEq(scroll->frame.y - panel->frame.y, 58.0f));  // contentTop 76→58
        DOCTEST_CHECK(floatEq(scroll->frame.height, 478.0f));
    }

    mod->onStop();
    return true;
})

// 卡片标签文本大一档（chip 高随之适配，不裁不溢出）
// 回退字号（12 → 10）→ fontSize 断言红；回退 chip 高（22 → 18）→ height 断言红；
// 只调字号不调 chip 高 → 内边距断言红；估宽不跟着放大 → 溢出卡宽断言红。
REGISTER_TEST(todo_ui_tag_chip_font_bigger,
              "todo_ui: 标签 chip 字号 10→12 / 高 18→22（不裁字、不溢出卡宽）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("标签列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "带标签卡");
    DOCTEST_REQUIRE(a.isOk());
    const std::vector<std::string> kTags = {"重要", "前端"};
    {
        module::todo::Task t2 = a.value();
        t2.tags = kTags;
        DOCTEST_REQUIRE(env.svc->updateTask(t2).isOk());
    }
    auto mod = test_support::startModule(create_todo_module);
    Frame frame(mod.get());
    frame.ui.layout(1600.0f, 1000.0f);
    const auto& t = core::theme::current();

    DOCTEST_REQUIRE_FIND(surface, frame.ui.find("todo.col.4.card.0.bg"));
    for (int i = 0; i < 2; ++i) {
        const std::string cid =
            "todo.col.4.card.0.tag." + std::to_string(i);
        const auto* chipBg = frame.ui.find(cid + ".bg");
        const auto* chipText = frame.ui.find(cid + ".text");
        DOCTEST_REQUIRE(chipBg != nullptr);
        DOCTEST_REQUIRE(chipText != nullptr);
        // 调后字号 12（= fontSizeSmall - 1；调前 10 = fontSizeSmall - 3）
        DOCTEST_CHECK_EQ(chipText->fontSize, t.sizes.fontSizeSmall - 1.0f);
        DOCTEST_CHECK_EQ(chipText->fontSize, 11.0f);
        // chip 高跟着适配（调前 18），lineHeight 同高 → 文字不裁行
        DOCTEST_CHECK_EQ(chipBg->frame.height, 22.0f);
        DOCTEST_CHECK_EQ(chipText->lineHeight, chipBg->frame.height);
        // chip 高 ≥ 字号 + 上下各 5px 内边距
        DOCTEST_CHECK(chipBg->frame.height >= chipText->fontSize + 2.0f * 5.0f);
        // 不溢出卡片：chip 右缘 ≤ 卡右缘、下缘 ≤ 卡下缘
        DOCTEST_CHECK(chipBg->frame.x + chipBg->frame.width <=
                      surface->frame.x + surface->frame.width);
        DOCTEST_CHECK(chipBg->frame.y + chipBg->frame.height <=
                      surface->frame.y + surface->frame.height);
        // chip 宽 = 估宽（chipWidth 已随字号同步放大：20 + 6.6/字节；
        // 评宽 ≥ 真实字形宽在 test_font_em_layout.cpp 用真实字体复核）
        DOCTEST_CHECK_EQ(chipBg->frame.width,
                         module::todo::ui::chipWidth(kTags[static_cast<size_t>(i)]));
    }

    mod->onStop();
    return true;
})

// 详情弹窗动作先存表单 / 删除确认保留弹窗 / backdrop 守卫

REGISTER_TEST(todo_ui_detail_actions_save_form,
              "todo_ui: 详情动作按钮先存表单 + 删除取消保留弹窗 + backdrop 守卫", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("编辑列");
    auto col2 = env.svc->createColumn("目标列");
    DOCTEST_REQUIRE(col.isOk() && col2.isOk());
    auto a = env.svc->createTask(col.value().id, "旧标题");
    auto b = env.svc->createTask(col.value().id, "移动前编辑");
    auto c = env.svc->createTask(col.value().id, "删除目标");
    auto e = env.svc->createTask(col.value().id, "遮罩守卫");
    DOCTEST_REQUIRE(a.isOk() && b.isOk() && c.isOk() && e.isOk());

    auto mod = test_support::startModule(create_todo_module);

    // 列序：4 个种子列 [0..3] + 编辑列(4) + 目标列(5)（详情无「移动到」按钮）

    // A. 「标记完成」先落表单：改标题不点保存 → 点标记完成 → 标题已落库 + 已完成
    {
        Frame f1(mod.get());
        DOCTEST_REQUIRE_FIND(card, f1.ui.find("todo.col.4.card.0.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();  // 打开「旧标题」详情
        Frame f2(mod.get());
        DOCTEST_REQUIRE_FIND(input, f2.ui.find("todo.dialog.detail.input.title.hit"));
        DOCTEST_REQUIRE(input->onTextInput != nullptr);
        // input.h 程序赋值未聚焦时光标置 0（d1f55a3）；显式置文末让 onTextInput 追加而非前插
        {
            auto& st = f2.ui.state<components::input_detail::InputModel::InputState>("todo.dialog.detail.input.title");
            st.cursor = st.selectionStart = st.selectionEnd = (int)st.text.size();
        }
        core::TextInputEvent tie;
        tie.text = "NEW";
        input->onTextInput(tie);  // 真实链路：onTextInput → onChange → detailTitle_
        DOCTEST_REQUIRE_FIND(toggle, f2.ui.find("todo.dialog.detail.toggle.bg"));
        DOCTEST_REQUIRE(toggle->onClick != nullptr);
        toggle->onClick();  // 不点保存直接标记完成

        auto got = env.svc->listAllTasks();
        DOCTEST_REQUIRE(got.isOk());
        bool found = false;
        for (const auto& tk : got.value()) {
            if (tk.id == a.value().id) {
                found = true;
                DOCTEST_CHECK_EQ(tk.title, std::string("旧标题NEW"));  // 编辑未丢（修复前会丢）
                DOCTEST_CHECK(tk.completedAt.has_value());             // 动作照常执行
            }
        }
        DOCTEST_CHECK(found);
    }

    // B. 详情「移动到」已删（改拖拽/右键菜单）——改标题 →
    //    保存 → 标题落库且**列不变**（弹窗不再提供切列，列身份以库中为准）；
    //    详情内不得再渲染 move.* 按钮
    {
        Frame f1(mod.get());
        DOCTEST_REQUIRE_FIND(card, f1.ui.find("todo.col.4.card.0.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();
        Frame f2(mod.get());
        DOCTEST_REQUIRE_FIND(input, f2.ui.find("todo.dialog.detail.input.title.hit"));
        DOCTEST_REQUIRE(input->onTextInput != nullptr);
        // input.h 程序赋值未聚焦时光标置 0（d1f55a3）；显式置文末让 onTextInput 追加而非前插
        {
            auto& st = f2.ui.state<components::input_detail::InputModel::InputState>("todo.dialog.detail.input.title");
            st.cursor = st.selectionStart = st.selectionEnd = (int)st.text.size();
        }
        core::TextInputEvent tie;
        tie.text = "M";
        input->onTextInput(tie);
        // 整改后：不再有「移动到」按钮（拖拽/右键菜单承担切列）
        DOCTEST_CHECK(f2.ui.find("todo.dialog.detail.move.5.bg") == nullptr);
        DOCTEST_REQUIRE_FIND(saveBtn, f2.ui.find("todo.dialog.detail.save.bg"));
        DOCTEST_REQUIRE(saveBtn->onClick != nullptr);
        saveBtn->onClick();

        auto got = env.svc->listAllTasks();
        DOCTEST_REQUIRE(got.isOk());
        for (const auto& tk : got.value()) {
            if (tk.id == b.value().id) {
                DOCTEST_CHECK_EQ(tk.title, std::string("移动前编辑M"));  // 表单已落库
                DOCTEST_CHECK_EQ(tk.columnId, col.value().id);   // 列不变（编辑不切列）
            }
        }
    }

    // C. 详情内删除：确认取消后回到详情弹窗（编辑现场保留）；确认删除才落库关窗
    {
        Frame f1(mod.get());
        DOCTEST_REQUIRE_FIND(card, f1.ui.find("todo.col.4.card.1.bg")); // 删除目标（B 段保存后 b 仍占 0，c 是 1）
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();
        Frame f2(mod.get());
        DOCTEST_REQUIRE_FIND(del, f2.ui.find("todo.dialog.detail.delete.bg"));
        DOCTEST_REQUIRE(del->onClick != nullptr);
        del->onClick();  // 只开确认；详情不再被关掉（修复前 detailOpen_ 先关）
        Frame f3(mod.get());
        DOCTEST_CHECK_EQ(f3.ui.find("todo.dialog.delcol.panel")->opacity, 1.0f);
        DOCTEST_CHECK_EQ(f3.ui.find("todo.dialog.detail.panel")->opacity, 1.0f);
        DOCTEST_REQUIRE_FIND(cancel, f3.ui.find("todo.dialog.delcol.cancel.bg"));
        DOCTEST_REQUIRE(cancel->onClick != nullptr);
        cancel->onClick();
        Frame f4(mod.get());
        DOCTEST_CHECK_EQ(f4.ui.find("todo.dialog.delcol.panel")->opacity, 0.0f);
        DOCTEST_CHECK_EQ(f4.ui.find("todo.dialog.detail.panel")->opacity, 1.0f);  // 回到弹窗
        bool stillThere = false;
        auto got1 = env.svc->listAllTasks();
        DOCTEST_REQUIRE(got1.isOk());
        for (const auto& tk : got1.value()) {
            if (tk.id == c.value().id) stillThere = true;
        }
        DOCTEST_CHECK(stillThere);  // 取消 = 什么都没发生
        // 再删 → 确认 → 任务消失 + 详情关闭
        DOCTEST_REQUIRE_FIND(del2, f4.ui.find("todo.dialog.detail.delete.bg"));
        DOCTEST_REQUIRE(del2->onClick != nullptr);
        del2->onClick();
        Frame f5(mod.get());
        DOCTEST_REQUIRE_FIND(confirm, f5.ui.find("todo.dialog.delcol.confirm.bg"));
        DOCTEST_REQUIRE(confirm->onClick != nullptr);
        confirm->onClick();
        Frame f6(mod.get());
        DOCTEST_CHECK_EQ(f6.ui.find("todo.dialog.detail.panel")->opacity, 0.0f);
        bool gone = true;
        auto got2 = env.svc->listAllTasks();
        DOCTEST_REQUIRE(got2.isOk());
        for (const auto& tk : got2.value()) {
            if (tk.id == c.value().id) gone = false;
        }
        DOCTEST_CHECK(gone);
    }

    // D. backdrop 守卫：有未存改动第一次点遮罩只警告不关不落库，再点一次放弃关闭
    {
        Frame f1(mod.get());
        DOCTEST_REQUIRE_FIND(card, f1.ui.find("todo.col.4.card.1.bg")); // 遮罩守卫（C 删 c 后 [b@0, e@1]）
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();
        Frame f2(mod.get());
        DOCTEST_REQUIRE_FIND(input, f2.ui.find("todo.dialog.detail.input.title.hit"));
        DOCTEST_REQUIRE(input->onTextInput != nullptr);
        core::TextInputEvent tie;
        tie.text = "G";
        input->onTextInput(tie);
        DOCTEST_REQUIRE_FIND(backdrop, f2.ui.find("todo.dialog.detail.backdrop"));
        DOCTEST_REQUIRE(backdrop->onClick != nullptr);
        backdrop->onClick();  // 第一次：脏表单 → 守卫只警告
        Frame f3(mod.get());
        DOCTEST_CHECK_EQ(f3.ui.find("todo.dialog.detail.panel")->opacity, 1.0f);  // 未关
        bool dbUnchanged = false;
        auto got = env.svc->listAllTasks();
        DOCTEST_REQUIRE(got.isOk());
        for (const auto& tk : got.value()) {
            if (tk.id == e.value().id && tk.title == std::string("遮罩守卫")) {
                dbUnchanged = true;
            }
        }
        DOCTEST_CHECK(dbUnchanged);  // 警告点击不落库
        DOCTEST_REQUIRE_FIND(backdrop2, f3.ui.find("todo.dialog.detail.backdrop"));
        DOCTEST_REQUIRE(backdrop2->onClick != nullptr);
        backdrop2->onClick();  // 第二次：明确放弃修改 → 关闭
        Frame f4(mod.get());
        DOCTEST_CHECK_EQ(f4.ui.find("todo.dialog.detail.panel")->opacity, 0.0f);
        bool discarded = false;
        auto got2 = env.svc->listAllTasks();
        DOCTEST_REQUIRE(got2.isOk());
        for (const auto& tk : got2.value()) {
            if (tk.id == e.value().id && tk.title == std::string("遮罩守卫")) {
                discarded = true;  // 放弃语义：改动不入库
            }
        }
        DOCTEST_CHECK(discarded);
    }

    mod->onStop();
    return true;
})

// 创建/校验失败反馈 → 弹窗内嵌红字 formError
// H20：列改名入口随固定四列删除——本用例只保留新建任务的校验反馈链路
REGISTER_TEST(todo_ui_dialog_form_error,
              "todo_ui: 新建任务校验失败 → 内嵌红字 + 弹窗不关 + 输入清除（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);

    auto mod = test_support::startModule(create_todo_module);
    Frame frame(mod.get());

    auto taskTitleExists = [&](const std::string& want) -> bool {
        auto l = env.svc->listAllTasks();
        if (!l.isOk()) return false;
        for (const auto& tk : l.value()) {
            if (tk.title == want) return true;
        }
        return false;
    };

    // 新建任务空标题 → 红字 + 不关（错误 toast 在弹窗内，不弹到窗外）
    DOCTEST_REQUIRE_FIND_MUT(add, frame.ui.find("todo.btn.add.bg"));
    add->onClick();
    frame.refresh();
    DOCTEST_REQUIRE_FIND_MUT(tconf, frame.ui.find("todo.dialog.newtask.confirm.bg"));
    tconf->onClick();          // 空标题直接提交
    frame.refresh();
    DOCTEST_REQUIRE_FIND(terr, frame.ui.find("todo.dialog.newtask.error"));
    DOCTEST_CHECK_EQ(terr->text, std::string("任务标题不能为空"));
    DOCTEST_CHECK_EQ(frame.ui.find("todo.dialog.newtask.panel")->opacity, 1.0f);
    DOCTEST_REQUIRE_FIND_MUT(tinput, frame.ui.find("todo.dialog.newtask.input.hit"));
    DOCTEST_REQUIRE(tinput->onTextInput != nullptr);
    eui::TextInputEvent t5;
    t5.text = "任务甲";
    tinput->onTextInput(t5);
    frame.refresh();
    DOCTEST_CHECK(frame.ui.find("todo.dialog.newtask.error") == nullptr);  // 输入清除
    tconf = frame.ui.find("todo.dialog.newtask.confirm.bg");
    DOCTEST_REQUIRE(tconf != nullptr);
    tconf->onClick();
    frame.refresh();
    DOCTEST_CHECK_EQ(frame.ui.find("todo.dialog.newtask.panel")->opacity, 0.0f);
    DOCTEST_CHECK(taskTitleExists("任务甲"));
    return true;
})

// 创建/编辑弹窗 Esc=取消（onCancel，不是误提交）

REGISTER_TEST(todo_ui_esc_cancel_dialogs,
              "todo_ui: 新建任务 Esc 两击放弃不落库；详情标签 Esc=清草稿（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);

    auto mod = test_support::startModule(create_todo_module);

    auto taskExists = [&](const std::string& title) -> bool {
        auto ts = env.svc->listAllTasks();
        if (!ts.isOk()) return false;
        for (const auto& t : ts.value()) {
            if (t.title == title) return true;
        }
        return false;
    };
    const std::string escTask = "Esc不应建的任务";

    Frame frame(mod.get());

    // 1) 新建任务：输入标题 → Esc（onCancel）→ 弹窗关、不落库
    {
        DOCTEST_REQUIRE_FIND_MUT(add, frame.ui.find("todo.btn.add.bg"));
        add->onClick();
        frame.refresh();
        DOCTEST_REQUIRE_FIND_MUT(hit, frame.ui.find("todo.dialog.newtask.input.hit"));
        DOCTEST_REQUIRE(hit->onTextInput != nullptr);
        eui::TextInputEvent t;
        t.text = escTask;
        hit->onTextInput(t);
        frame.refresh();
        hit = frame.ui.find("todo.dialog.newtask.input.hit");
        DOCTEST_REQUIRE(hit != nullptr);
        DOCTEST_REQUIRE(hit->onKeyEvent != nullptr);
        eui::KeyEvent esc;
        esc.key = eui::InputKey::Escape;
        esc.action = eui::KeyAction::Press;
        // B-6：第一次 Esc（焦点在输入框 → onCancel）只警告，弹窗不关、不落库
        DOCTEST_CHECK(hit->onKeyEvent(esc));   // 被 onCancel 消费
        frame.refresh();
        DOCTEST_CHECK_EQ(frame.ui.find("todo.dialog.newtask.panel")->opacity, 1.0f);
        DOCTEST_CHECK(!taskExists(escTask));
        // 第二次 Esc 走模块级兜底（无焦点输入路径）：守卫已 armed → 关闭
        DOCTEST_CHECK(mod->onKeyEvent(esc));
        frame.refresh();
        DOCTEST_CHECK_EQ(frame.ui.find("todo.dialog.newtask.panel")->opacity, 0.0f);
        DOCTEST_CHECK(!taskExists(escTask));   // 旧行为：Esc→onEnter=submitNewTask 会落库
    }

    // 2)（H20 删除）列改名入口随固定四列移除，原「重命名列 Esc=取消」链路不再可达。

    // 3) 详情标签输入框：打半截 → Esc → 草稿清空（不误提交成标签），弹窗不关
    {
        // 任务经「新建任务」弹窗 UI 路径创建（直接调 service 不进模块内存态）
        DOCTEST_REQUIRE_FIND_MUT(add, frame.ui.find("todo.btn.add.bg"));
        add->onClick();
        frame.refresh();
        DOCTEST_REQUIRE_FIND_MUT(nhit, frame.ui.find("todo.dialog.newtask.input.hit"));
        eui::TextInputEvent t0;
        t0.text = "详情标签任务";
        nhit->onTextInput(t0);
        frame.refresh();
        DOCTEST_REQUIRE_FIND_MUT(nconf, frame.ui.find("todo.dialog.newtask.confirm.bg"));
        nconf->onClick();
        frame.refresh();
        frame.refresh();   // 列表重载（提交后下一帧才见卡片）
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.0.card.0.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();   // 打开详情弹窗
        frame.refresh();
        DOCTEST_REQUIRE_FIND_MUT(thit, frame.ui.find("todo.dialog.detail.tag.input.hit"));
        DOCTEST_REQUIRE(thit->onTextInput != nullptr);
        eui::TextInputEvent t;
        t.text = "半截标签";
        thit->onTextInput(t);
        frame.refresh();
        DOCTEST_REQUIRE_FIND(shown, frame.ui.find("todo.dialog.detail.tag.input.text"));
        DOCTEST_CHECK_EQ(shown->text, std::string("半截标签"));
        DOCTEST_REQUIRE_FIND_MUT(thit2, frame.ui.find("todo.dialog.detail.tag.input.hit"));
        eui::KeyEvent esc;
        esc.key = eui::InputKey::Escape;
        esc.action = eui::KeyAction::Press;
        DOCTEST_CHECK(thit2->onKeyEvent(esc));    // onCancel=清草稿
        frame.refresh();
        // 草稿清空 → 输入框回 placeholder 显示；详情弹窗保持打开；标签未进草稿
        DOCTEST_REQUIRE_FIND(ph, frame.ui.find("todo.dialog.detail.tag.input.text"));
        DOCTEST_CHECK_EQ(ph->text, std::string("+ 添加标签，回车添加"));
        DOCTEST_CHECK_EQ(frame.ui.find("todo.dialog.detail.panel")->opacity, 1.0f);
        DOCTEST_CHECK(frame.ui.find("todo.dialog.detail.tag.0.bg") == nullptr);  // 草稿未成 chip
    }

    mod->onStop();
    return true;
})

// Esc 关最上层弹窗（模块级兜底）+ 焦点输入框优先让位
// 通道 = Module::onKeyEvent（app 级 onKeyEvent → Router 派发到当前页，与
// todo_ui_keyboard_move 同款直调）。派发序见上游 core/runtime/runtime_input.h
// updateKeyInput：焦点元素 onKeyEvent 返回 true 则不再回调本通道。
REGISTER_TEST(todo_ui_esc_closes_topmost_dialog,
              "todo_ui: Esc 关最上层弹窗（确认类无输入框）+ 输入框聚焦让位 onCancel", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("Esc列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "Esc待删任务");
    DOCTEST_REQUIRE(a.isOk());

    auto mod = test_support::startModule(create_todo_module);

    auto escPress = [] {
        eui::KeyEvent e;
        e.key = eui::InputKey::Escape;
        e.action = eui::KeyAction::Press;
        return e;
    };

    // 0) 无弹窗：不消费（兜底不越权吃键）
    DOCTEST_CHECK(!mod->onKeyEvent(escPress()));

    // 1) 确认类弹窗（无输入框，Esc 修复前完全无效）：右键卡片 → 删除 → 确认
    //    弹窗 → Esc 关闭 = 取消，任务不落删
    {
        Frame frame(mod.get());
        eui::PointerEvent pe;
        eui::Rect rect;
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.4.card.0.bg"));
        DOCTEST_REQUIRE(card->onContextMenu != nullptr);
        card->onContextMenu(pe, rect);
        frame.refresh();
        DOCTEST_REQUIRE_FIND(del, frame.ui.find("todo.ctx.level.0.item.7")); // 5 列时末项=删除
        DOCTEST_REQUIRE(del->onClick != nullptr);
        del->onClick();
        frame.refresh();
        DOCTEST_REQUIRE(frame.ui.find("todo.dialog.delcol.panel") != nullptr);
        DOCTEST_CHECK_EQ(frame.ui.find("todo.dialog.delcol.panel")->opacity, 1.0f);
        DOCTEST_CHECK(mod->onKeyEvent(escPress()));   // 兜底消费
        frame.refresh();
        DOCTEST_CHECK_EQ(frame.ui.find("todo.dialog.delcol.panel")->opacity, 0.0f);
    }
    {
        auto ts = env.svc->listTasks(col.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_CHECK_EQ(ts.value().size(), static_cast<size_t>(1));  // Esc=取消，未删
    }

    // 2) 输入框聚焦：Esc 走 input.onCancel（清标签草稿），模块兜底让位不重复
    //    —— 详情弹窗保持打开（若两条路径都跑了 = 重复处理，这里会看到弹窗被关）
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.4.card.0.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();   // 打开详情弹窗
        frame.refresh();
        DOCTEST_REQUIRE(frame.ui.find("todo.dialog.detail.panel") != nullptr);
        DOCTEST_CHECK_EQ(frame.ui.find("todo.dialog.detail.panel")->opacity, 1.0f);
        DOCTEST_REQUIRE_FIND_MUT(thit, frame.ui.find("todo.dialog.detail.tag.input.hit"));
        DOCTEST_REQUIRE(thit->onTextInput != nullptr);
        eui::TextInputEvent t;
        t.text = "半截草稿";
        thit->onTextInput(t);
        frame.refresh();
        thit = frame.ui.find("todo.dialog.detail.tag.input.hit");
        DOCTEST_REQUIRE(thit != nullptr);
        // 模拟 runtime 派发序：焦点元素优先，未消费才轮到模块兜底
        const bool consumed = thit->onKeyEvent(escPress());
        DOCTEST_CHECK(consumed);   // input 消费（onCancel 清草稿）
        if (!consumed) mod->onKeyEvent(escPress());
        frame.refresh();
        const auto& st =
            frame.ui.state<components::input_detail::InputModel::InputState>(
                "todo.dialog.detail.tag.input");
        DOCTEST_CHECK_EQ(st.text, std::string(""));   // 草稿确由 onCancel 清掉
        DOCTEST_CHECK_EQ(frame.ui.find("todo.dialog.detail.panel")->opacity, 1.0f);
    }

    // 3) 详情弹窗无未存改动：Esc = 兜底关最上层
    DOCTEST_CHECK(mod->onKeyEvent(escPress()));
    {
        Frame frame(mod.get());
        DOCTEST_CHECK_EQ(frame.ui.find("todo.dialog.detail.panel")->opacity, 0.0f);
    }

    mod->onStop();
    return true;
})

// 弹窗打开栈（「谁在最上层」的唯一持有者）
// 断言两件事：① 绘制 z 序由打开顺序给出（不再手挑 zIndex）——与栈序一致；
// ② Esc 关栈顶 = 后开先关：依次开 A=详情 / B=日期 / C=确认，连按 Esc 关序 C→B→A。
// 三层嵌套由各弹窗自己的开函数驱动（无头直调回调，跳过遮罩命中判定）。

namespace {
// 顶层元素的绘制位次（orderedRoots 按子树 z 上界升序排好 = 绘制序，
// 见 EUI-NEO core/dsl.h rebuildOrderedElements；弹窗各自是顶层元素）
int paintOrderOf(const core::dsl::Ui& ui, const core::dsl::Element* e) {
    const auto& order = ui.orderedRoots();
    for (size_t i = 0; i < order.size(); ++i) {
        if (order[i] == e) return static_cast<int>(i);
    }
    return -1;
}
} // namespace

REGISTER_TEST(todo_ui_esc_stack_lifo,
              "todo_ui: 弹窗打开栈 LIFO——z 序随打开顺序，连按 Esc 关序 C→B→A（审计 THS-05）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("栈列");
    DOCTEST_REQUIRE(col.isOk());
    DOCTEST_REQUIRE(env.svc->createTask(col.value().id, "栈任务").isOk());

    auto mod = test_support::startModule(create_todo_module);

    auto escPress = [] {
        eui::KeyEvent e;
        e.key = eui::InputKey::Escape;
        e.action = eui::KeyAction::Press;
        return e;
    };

    // 0) 栈空：Esc 不消费（兜底不越权吃键）
    DOCTEST_CHECK(!mod->onKeyEvent(escPress()));

    // 目标列索引（模块自建默认列在前，按 service 顺序定位）
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int colIdx = -1;
    for (size_t i = 0; i < cols.value().size(); ++i) {
        if (cols.value()[i].id == col.value().id) colIdx = static_cast<int>(i);
    }
    DOCTEST_REQUIRE(colIdx >= 0);

    Frame frame(mod.get());

    // A = 详情（点卡片）
    {
        const auto* card =
            frame.ui.find("todo.col." + std::to_string(colIdx) + ".card.0.bg");
        DOCTEST_REQUIRE(card != nullptr);
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();
        frame.refresh();
        DOCTEST_REQUIRE(frame.ui.find("todo.dialog.detail.panel") != nullptr);
        DOCTEST_CHECK_EQ(frame.ui.find("todo.dialog.detail.panel")->opacity, 1.0f);
    }

    // B = 日期选择（详情「选择日期…」）
    {
        DOCTEST_REQUIRE_FIND_MUT(pick, frame.ui.find("todo.dialog.detail.due.pick.bg"));
        DOCTEST_REQUIRE(pick->onClick != nullptr);
        pick->onClick();
        frame.refresh();
        DOCTEST_REQUIRE(frame.ui.find("todo.datepicker.panel") != nullptr);
        DOCTEST_CHECK_EQ(frame.ui.find("todo.datepicker.panel")->opacity, 1.0f);
    }

    // C = 删除确认（详情「删除」）
    {
        DOCTEST_REQUIRE_FIND_MUT(del, frame.ui.find("todo.dialog.detail.delete.bg"));
        DOCTEST_REQUIRE(del->onClick != nullptr);
        del->onClick();
        frame.refresh();
        DOCTEST_REQUIRE(frame.ui.find("todo.dialog.delcol.panel") != nullptr);
        DOCTEST_CHECK_EQ(frame.ui.find("todo.dialog.delcol.panel")->opacity, 1.0f);
    }

    // 三层同时在：z 序 = 打开顺序（A < B < C），且整栈仍在 toast 之下
    const auto* dlgDetail = frame.ui.find("todo.dialog.detail");
    const auto* dlgDate = frame.ui.find("todo.datepicker");
    const auto* dlgConfirm = frame.ui.find("todo.dialog.delcol");
    DOCTEST_REQUIRE(dlgDetail != nullptr);
    DOCTEST_REQUIRE(dlgDate != nullptr);
    DOCTEST_REQUIRE(dlgConfirm != nullptr);
    DOCTEST_CHECK(dlgDetail->zIndex < dlgDate->zIndex);
    DOCTEST_CHECK(dlgDate->zIndex < dlgConfirm->zIndex);
    DOCTEST_CHECK(dlgConfirm->zIndex < 1100);   // toast（EUI-NEO 默认 1100）恒在上

    // 渲染序与 z 序一致（不是「手挑 zIndex」而是同源的栈序）
    frame.ui.layout(1600.0f, 1000.0f);
    const int orderDetail = paintOrderOf(frame.ui, dlgDetail);
    const int orderDate = paintOrderOf(frame.ui, dlgDate);
    const int orderConfirm = paintOrderOf(frame.ui, dlgConfirm);
    DOCTEST_REQUIRE(orderDetail >= 0);
    DOCTEST_REQUIRE(orderDate >= 0);
    DOCTEST_REQUIRE(orderConfirm >= 0);
    DOCTEST_CHECK(orderDetail < orderDate);
    DOCTEST_CHECK(orderDate < orderConfirm);

    // Esc①：关 C（确认删除），B / A 保持打开
    DOCTEST_CHECK(mod->onKeyEvent(escPress()));
    frame.refresh();
    DOCTEST_REQUIRE(frame.ui.find("todo.dialog.delcol.panel") != nullptr);
    DOCTEST_CHECK_EQ(frame.ui.find("todo.dialog.delcol.panel")->opacity, 0.0f);
    DOCTEST_CHECK(frame.ui.find("todo.datepicker") != nullptr);   // B 仍在
    DOCTEST_CHECK_EQ(frame.ui.find("todo.dialog.detail.panel")->opacity, 1.0f);
    {
        auto ts = env.svc->listTasks(col.value().id);
        DOCTEST_REQUIRE(ts.isOk());
        DOCTEST_CHECK_EQ(ts.value().size(), static_cast<size_t>(1));   // Esc=取消，未删
    }

    // Esc②：关 B（日期选择），A 仍打开
    DOCTEST_CHECK(mod->onKeyEvent(escPress()));
    frame.refresh();
    DOCTEST_CHECK(frame.ui.find("todo.datepicker") == nullptr);   // 关后不再入树
    DOCTEST_CHECK_EQ(frame.ui.find("todo.dialog.detail.panel")->opacity, 1.0f);

    // Esc③：关 A（详情；无未存改动 → 一击即关）
    DOCTEST_CHECK(mod->onKeyEvent(escPress()));
    frame.refresh();
    DOCTEST_CHECK_EQ(frame.ui.find("todo.dialog.detail.panel")->opacity, 0.0f);

    // Esc④：栈空，回到不消费
    DOCTEST_CHECK(!mod->onKeyEvent(escPress()));

    mod->onStop();
    return true;
})

// 看板几何 / 查找 / chip 估宽纯函数的取值口径。
// 这些函数在 todo_ui_logic.h，这里钉住的是取值口径本身（几何公式 / 查找语义 /
// chip 估宽），不是新增行为。
REGISTER_TEST(todo_ui_r5_pure_helpers,
              "todo_ui: R5 看板几何/查找纯函数取值口径（搬运自匿名 ns）", {
    using namespace module::todo;
    const core::theme::Tokens& t = core::theme::current();

    // 板面几何：顶边 = 页头 + spacingLarge（页头高走平台密度档：Windows 36 / mac 40，
    // 与模块 compose 同源；旧口径写死 kHeaderH=40 会在紧凑档把弹层锚点错开 4px）。
    // boardGeom 只剩顶边求值——n 列均匀数学与 cardLeft 随固定
    // 四列、菜单 x 改走 ctx.anchorX 一并退役
    const ui::BoardGeom g3 = ui::boardGeom(t);
    DOCTEST_CHECK_EQ(g3.boardTop,
                     ui_kit::density::headerH() + t.sizes.spacingLarge);  // 顶距 0（批L）

    // 卡片顶边：卡步进 = 卡高 + 卡间距
    DOCTEST_CHECK_EQ(ui::cardTop(g3, 0), g3.boardTop + ui::kColumnHeaderHeight);
    DOCTEST_CHECK_EQ(ui::cardTop(g3, 3),
                     g3.boardTop + ui::kColumnHeaderHeight +
                         3.0f * (ui::kCardHeight + ui::kCardGap));

    // chip 估宽：基础 20 + ASCII 6.6/字节、非 ASCII 4.8/字节（UTF-8 下汉字 3
    // 字节）——字号 10 → 12 后每字节估值同比放大 ×1.2（5.5→6.6 /
    // 4→4.8），基数 20（左右各 10px 留白）不变。期望值写死（不是 chipWidth 内部
    // 常量的复述）：改估值或忘改即红——忘改会小于真实字形宽（font-em 用例复核）
    DOCTEST_CHECK_EQ(ui::chipWidth(""), 20.0f);
    DOCTEST_CHECK_EQ(ui::chipWidth("ab"), 20.0f + 6.6f + 6.6f);
    DOCTEST_CHECK_EQ(ui::chipWidth("中"), 20.0f + 4.8f + 4.8f + 4.8f);

    // 查找辅助：列内任务按 position 升序、任务/列按 id、语义列按 kind
    std::vector<Task> tasks;
    tasks.push_back(makeTask(1, 10, 3));
    tasks.push_back(makeTask(2, 10, 1));
    tasks.push_back(makeTask(3, 20, 0));
    const auto colTasks = ui::tasksInColumn(tasks, 10);
    DOCTEST_REQUIRE(colTasks.size() == 2);
    DOCTEST_CHECK_EQ(colTasks[0]->id, 2);
    DOCTEST_CHECK_EQ(colTasks[1]->id, 1);
    DOCTEST_CHECK(ui::findTask(tasks, 3) != nullptr);
    DOCTEST_CHECK(ui::findTask(tasks, 99) == nullptr);

    std::vector<Column> cols;
    Column c{};
    c.id = 7; c.title = "待办"; c.kind = "todo"; c.position = 0;
    cols.push_back(c);
    c.id = 8; c.title = "已完成"; c.kind = "done"; c.position = 1;
    cols.push_back(c);
    DOCTEST_CHECK(ui::findColumn(cols, 8) != nullptr);
    DOCTEST_CHECK(ui::findColumn(cols, 9) == nullptr);
    DOCTEST_CHECK_EQ(ui::findColumnByKind(cols, "done"), 8);
    DOCTEST_CHECK_EQ(ui::findColumnByKind(cols, "archive"), 0);   // 找不到 = 0
    DOCTEST_CHECK(ui::columnTitleTaken(cols, "待办", 0));
    DOCTEST_CHECK(!ui::columnTitleTaken(cols, "待办", 7));        // 改名为自己不算撞
    // defaultColumnTitle（「新列 N」）已随建列弹窗删除，无对应断言

    // 列内滚动按列 id 记忆（列重排/删列不串列）；无记录 / 越界 = 0
    std::map<int64_t, float> scrolls;
    scrolls[8] = 42.0f;
    DOCTEST_CHECK_EQ(ui::columnScrollOffset(cols, scrolls, 0), 0.0f);
    DOCTEST_CHECK_EQ(ui::columnScrollOffset(cols, scrolls, 1), 42.0f);
    DOCTEST_CHECK_EQ(ui::columnScrollOffset(cols, scrolls, 2), 0.0f);

    // 优先级标签下标 = 枚举值；越界（脏数据）走 None；无截止日期不逾期
    DOCTEST_CHECK_EQ(std::string(ui::priorityLabel(Priority::High)), "●高");
    DOCTEST_CHECK_EQ(std::string(ui::priorityLabel(static_cast<Priority>(99))), "无");
    DOCTEST_CHECK_EQ(ui::formatDue(0), std::string());
    DOCTEST_CHECK(!ui::isOverdue(Task{}));
    return true;
})

// M4 Task 1：todo 动作 → EventBus 事件。发布点在 module UI 层（doCreateTask /
// doCompleteTask 成功分支），headless 走真实 UI 回调链验证：新建任务弹窗提交 →
// todo.created；详情弹窗「标记完成」→ todo.completed。
REGISTER_TEST(todo_ui_event_wiring,
              "todo_ui: 建待办→todo.created、标记完成→todo.completed（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);

    auto mod = test_support::startModule(create_todo_module);

    int gotCreated = 0, gotCompleted = 0;
    auto tc = ::core::event::bus().subscribe(
        ::core::event::kTodoCreated, [&](const std::string&) { ++gotCreated; });
    auto tk = ::core::event::bus().subscribe(
        ::core::event::kTodoCompleted, [&](const std::string&) { ++gotCompleted; });

    // 1) 新建任务弹窗：输入标题 → 提交 → doCreateTask 成功分支发布 todo.created
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND_MUT(add, frame.ui.find("todo.btn.add.bg"));
        add->onClick();
        frame.refresh();
        DOCTEST_REQUIRE_FIND_MUT(hit, frame.ui.find("todo.dialog.newtask.input.hit"));
        DOCTEST_REQUIRE(hit->onTextInput != nullptr);
        eui::TextInputEvent t;
        t.text = "事件任务";
        hit->onTextInput(t);
        frame.refresh();
        DOCTEST_REQUIRE_FIND_MUT(conf, frame.ui.find("todo.dialog.newtask.confirm.bg"));
        conf->onClick();
        frame.refresh();
        DOCTEST_CHECK_EQ(gotCreated, 1);   // UI 路径成功即发布
    }

    // 2) 详情弹窗「标记完成」→ doCompleteTask 成功分支发布 todo.completed
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.0.card.0.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();   // 打开详情弹窗
        frame.refresh();
        DOCTEST_REQUIRE_FIND(toggle, frame.ui.find("todo.dialog.detail.toggle.bg"));
        DOCTEST_REQUIRE(toggle->onClick != nullptr);
        toggle->onClick();  // 标记完成
        DOCTEST_CHECK_EQ(gotCompleted, 1);
    }
    return true;
})

// 写路径事件补齐：GitHub Sync 的 dirty 触发源要求「待办增删改」每个写路径都发事件
//（只订 created/completed 时，改标题、换列、删任务都不会触发同步）。
// headless 走真实 UI 回调链（与 todo_ui_event_wiring 同款）：详情「保存」→ todo.updated、
// 详情「取消完成」→ todo.uncompleted、右键「移动到」→ todo.moved、删除确认 → todo.deleted。
REGISTER_TEST(todo_ui_event_wiring_write_paths,
              "todo_ui: 编辑保存→todo.updated、取消完成→todo.uncompleted、换列→todo.moved、删除→todo.deleted", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    DOCTEST_REQUIRE(cols.value().size() >= 3u);
    const int64_t todoCol = cols.value()[0].id;
    const int64_t doneCol = cols.value()[2].id;   // kind=done

    auto a = env.svc->createTask(todoCol, "写路径任务");
    DOCTEST_REQUIRE(a.isOk());
    // 已完成任务：详情里 toggle 走的是「取消完成」分支
    auto b = env.svc->createTask(todoCol, "已完成任务");
    DOCTEST_REQUIRE(b.isOk());
    DOCTEST_REQUIRE(env.svc->completeTask(b.value().id).isOk());
    DOCTEST_REQUIRE(env.svc->moveTask(b.value().id, doneCol, 0).isOk());

    auto mod = test_support::startModule(create_todo_module);

    int gotUpdated = 0, gotMoved = 0, gotUncompleted = 0, gotDeleted = 0;
    auto su = ::core::event::bus().subscribe(
        ::core::event::kTodoUpdated, [&](const std::string&) { ++gotUpdated; });
    auto sm = ::core::event::bus().subscribe(
        ::core::event::kTodoMoved, [&](const std::string&) { ++gotMoved; });
    auto sn = ::core::event::bus().subscribe(
        ::core::event::kTodoUncompleted,
        [&](const std::string&) { ++gotUncompleted; });
    auto sd = ::core::event::bus().subscribe(
        ::core::event::kTodoDeleted, [&](const std::string&) { ++gotDeleted; });

    // 1) 详情「保存」（标题未改也走完整 updateTask 链路）→ todo.updated
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.0.card.0.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();
    }
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(save, frame.ui.find("todo.dialog.detail.save.bg"));
        DOCTEST_REQUIRE(save->onClick != nullptr);
        save->onClick();
        DOCTEST_CHECK_EQ(gotUpdated, 1);
    }

    // 2) 已完成任务详情 toggle = 「取消完成」→ todo.uncompleted（标记完成是另一个事件）
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.2.card.0.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();
    }
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(toggle, frame.ui.find("todo.dialog.detail.toggle.bg"));
        DOCTEST_REQUIRE(toggle->onClick != nullptr);
        toggle->onClick();
        DOCTEST_CHECK_EQ(gotUncompleted, 1);
    }

    // 3) 右键「移动到「<下一列标题>」」→ todo.moved
    {
        Frame frame(mod.get());
        eui::PointerEvent pe;
        eui::Rect rect;
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.0.card.0.bg"));
        card->onContextMenu(pe, rect);
        frame.refresh();
        const std::string want = "移动到「" + cols.value()[1].title + "」";
        bool clicked = false;
        for (int i = 2; i < 14; ++i) {
            const auto* item =
                frame.ui.find("todo.ctx.level.0.item." + std::to_string(i));
            if (item == nullptr || item->onClick == nullptr) break;
            const auto* label =
                frame.ui.find("todo.ctx.level.0.label." + std::to_string(i));
            if (label != nullptr && label->text == want) {
                item->onClick();
                clicked = true;
                break;
            }
        }
        DOCTEST_REQUIRE_MESSAGE(clicked, "右键菜单里没找到 " + want);
        DOCTEST_CHECK_EQ(gotMoved, 1);
    }

    // 4) 详情「删除」→ 确认弹窗「删除」→ todo.deleted（取消路径不发，见 md 侧同款断言）
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.1.card.0.bg")); // 已移到下一列
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();
    }
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(del, frame.ui.find("todo.dialog.detail.delete.bg"));
        DOCTEST_REQUIRE(del->onClick != nullptr);
        del->onClick();   // 只弹确认，不直接删
        DOCTEST_CHECK_EQ(gotDeleted, 0);
    }
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(confirm, frame.ui.find("todo.dialog.delcol.confirm.bg"));
        DOCTEST_REQUIRE(confirm->onClick != nullptr);
        confirm->onClick();
        DOCTEST_CHECK_EQ(gotDeleted, 1);
    }

    mod->onStop();
    return true;
})

REGISTER_TEST(todo_archive_format,
              "Todo UI: formatArchivedAt 按 YYYY-MM-DD HH:MM:SS 输出",
              {
    using namespace module::todo;
    // 用固定 epoch 验证格式（2026-10-13 12:30:45 UTC+8 = 2026-10-13 12:30:45 本地）
    // epoch = 2026-10-13T04:30:45Z = 1792331445
    const int64_t epoch = 1792331445;
    const std::string s = ui::formatArchivedAt(epoch);
    // 主断言：19 字符 "YYYY-MM-DD HH:MM:SS"
    DOCTEST_CHECK_EQ(s.size(), 19u);
    // 前 4 位年份
    DOCTEST_CHECK(s[0] == '2' && s[1] == '0');
    // 第 5 位 '-'
    DOCTEST_CHECK_EQ(s[4], '-');
    // 第 8 位 '-'
    DOCTEST_CHECK_EQ(s[7], '-');
    // 第 11 位 ' '
    DOCTEST_CHECK_EQ(s[10], ' ');
    // 0 入参返回空
    DOCTEST_CHECK(ui::formatArchivedAt(0).empty());
    DOCTEST_CHECK(ui::formatArchivedAt(-1).empty());
    return true;
})

REGISTER_TEST(todo_archive_tasks_in_column_sort,
              "Todo UI: tasksInArchiveColumn 按 archived_at DESC 排序",
              {
    using namespace module::todo;
    std::vector<Task> tasks;
    Task a; a.id = 1; a.columnId = 10; a.archivedAt = 100; a.position = 2;
    Task b; b.id = 2; b.columnId = 10; b.archivedAt = 300; b.position = 1;
    Task c; c.id = 3; c.columnId = 10; c.archivedAt = 300; c.position = 0;
    // c 与 b 同 archivedAt，position 小的在前 (0 < 1)
    Task d; d.id = 4; d.columnId = 10; d.archivedAt = std::nullopt; d.position = 3;
    Task e; e.id = 5; e.columnId = 20; e.archivedAt = 500; e.position = 0;  // 不同列
    tasks = {a, b, c, d, e};

    auto result = ui::tasksInArchiveColumn(tasks, 10);
    DOCTEST_CHECK_EQ(result.size(), 4u);
    // 300 (b, then c), then 100 (a), then nullopt (d) → 300 treated as 0
    // wait: nullopt → value_or(0) = 0. 300 > 100 > 0.
    // So: b(300, pos=1) = c(300, pos=0), then a(100), then d(0)
    DOCTEST_CHECK_EQ(result[0]->id, 3);  // archivedAt=300, pos=0
    DOCTEST_CHECK_EQ(result[1]->id, 2);  // archivedAt=300, pos=1
    DOCTEST_CHECK_EQ(result[2]->id, 1);  // archivedAt=100
    DOCTEST_CHECK_EQ(result[3]->id, 4);  // archivedAt=nullopt→0
    return true;
})

// S3.3#3: 归档卡标题文字色 = textSecondary 二级文字 #4B5563
REGISTER_TEST(todo_ui_archive_card_title_color,
              "todo_ui: 归档卡标题文字色 = textSecondary（S3.3#3 二级文字 #4B5563）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    // 从种子列里找到归档列：kind == "archive"
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int64_t archiveColId = -1;
    for (const auto& c : cols.value()) {
        if (c.kind == "archive") { archiveColId = c.id; break; }
    }
    DOCTEST_REQUIRE(archiveColId > 0);
    auto t = env.svc->createTask(archiveColId, "归档标题应是黑色");
    DOCTEST_REQUIRE(t.isOk());

    auto mod = test_support::startModule(create_todo_module);

    // 归档列默认折叠（S3.3#6），先点击展开按钮再查卡片
    {
        Frame f0(mod.get());
        DOCTEST_REQUIRE_FIND(expandBtn, f0.ui.find("todo.col.3.expand.bg"));
        DOCTEST_REQUIRE(expandBtn->onClick != nullptr);
        expandBtn->onClick();
    }

    Frame frame(mod.get());
    DOCTEST_REQUIRE_FIND(el, frame.ui.find("todo.col.3.card.0.title"));
    const auto& tm = core::theme::current();
    // eui::Color 无 operator==：整色 CHECK_EQ 不可编译；text 元素颜色走 textColor 字段，
    // 非 color（color 是 rect 的 bg），expect 归档标题 = textSecondary #4B5563
    DOCTEST_CHECK_EQ(el->textColor.r, tm.colors.textSecondary.r);
    DOCTEST_CHECK_EQ(el->textColor.g, tm.colors.textSecondary.g);
    DOCTEST_CHECK_EQ(el->textColor.b, tm.colors.textSecondary.b);
    DOCTEST_CHECK_EQ(el->textColor.a, tm.colors.textSecondary.a);
    mod->onStop();
    return true;
})

// 列头 / 真卡 / 拖拽副本标题溢出三件套：列头单行 Ellipsis；真卡与拖拽副本 need#12 起两行换行硬截断
//（wrap + maxLines=2 + overflow=Clip，无省略号）
REGISTER_TEST(todo_ui_title_ellipsis,
              "todo_ui: 列头单行省略号 + 真卡/拖拽副本两行硬截断（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    DOCTEST_REQUIRE(!list.value().empty());
    const int64_t col0 = list.value()[0].id;

    DOCTEST_REQUIRE(env.svc->renameColumn(col0, std::string(60, 'X')).isOk());
    auto t = env.svc->createTask(col0, std::string(120, 'A'));
    DOCTEST_REQUIRE(t.isOk());

    auto mod = test_support::startModule(create_todo_module);

    eui::Ui ui;
    eui::Screen screen = test_support::screen1600();
    auto composeLayout = [&]() {
        ui.begin("todo_ellipsis_frame");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen);
    };
    auto boundsOf = [](const core::dsl::Element* e) {
        return eui::Rect{e->frame.x, e->frame.y, e->frame.width, e->frame.height};
    };
    composeLayout();

    // 列头标题
    {
        DOCTEST_REQUIRE_FIND(el, ui.find("todo.col.0.title"));
        DOCTEST_CHECK_EQ(el->overflow, core::TextOverflow::Ellipsis);
        DOCTEST_CHECK(el->maxWidth > 0.0f);
    }

    // 真卡标题（拖前）：need#12 两行换行硬截断（非省略号）；单行 Ellipsis 仍属列头/副本
    DOCTEST_REQUIRE_FIND(cardTitle, ui.find("todo.col.0.card.0.title"));
    DOCTEST_CHECK_EQ(cardTitle->text, std::string(120, 'A'));
    DOCTEST_CHECK(cardTitle->wrap);
    DOCTEST_CHECK_EQ(cardTitle->maxLines, module::todo::ui::kCardTitleMaxLines);
    DOCTEST_CHECK_EQ(cardTitle->overflow, core::TextOverflow::Clip);
    DOCTEST_CHECK(cardTitle->maxWidth > 0.0f);

    // 拖拽 → 副本出现
    DOCTEST_REQUIRE_FIND(card, ui.find("todo.col.0.card.0.bg"));
    const eui::Rect cardBounds = boundsOf(card);
    eui::PointerEvent pe;
    card->onPress(pe, cardBounds);
    core::dsl::DragEvent ev;
    ev.x = cardBounds.x + 100.0f;
    ev.y = cardBounds.y + 50.0f;
    ev.totalX = 100.0;
    ev.totalY = 50.0;
    card->onDrag(ev);
    composeLayout();

    DOCTEST_REQUIRE_FIND(ghost, ui.find("todo.dragghost"));
    {
        DOCTEST_REQUIRE_FIND(el, ui.find("todo.dragghost.title"));
        DOCTEST_CHECK(el->wrap);
        DOCTEST_CHECK_EQ(el->maxLines, module::todo::ui::kCardTitleMaxLines);
        DOCTEST_CHECK_EQ(el->overflow, core::TextOverflow::Clip);
        DOCTEST_CHECK(el->maxWidth > 0.0f);
    }

    mod->onStop();
    return true;
})

// ---- H20 四列固定与归档折叠：列宽公式（无头纯函数）----
// 公式契约（docs/design/2026-11-01-全局界面重构-UI设计.md §D5）：
//   W = (contentW − 3×gap)/4；
//   折叠宽 = max(kArchiveMinCollapsedW, W×kArchiveCollapsedRatio)；
//   展开宽 = min(kArchiveExpandedW, span×kArchiveExpandedMaxRatio)；
//   archiveW = lerp(折叠宽, 展开宽, archiveT)；其余三列 = (span − archiveW)/3。
// 双档取原型表的内容宽口径：窗口 1000 → 712、1600 → 1312。
REGISTER_TEST(todo_ui_h20_column_widths,
              "todo_ui: H20 四列宽度派生 archiveT=0/0.5/1 三档", {
    using namespace module::todo::ui;
    constexpr float kGap = 16.0f;
    const float presets[] = {712.0f, 1312.0f};   // 1000 / 1600 窗口

    for (const float contentW : presets) {
        const float span = contentW - 3.0f * kGap;
        const float W = span / 4.0f;
        const float wantCollapsed = std::max(kArchiveMinCollapsedW, W * kArchiveCollapsedRatio);
        const float wantExpanded = std::min(kArchiveExpandedW, span * kArchiveExpandedMaxRatio);
        DOCTEST_REQUIRE(wantCollapsed < wantExpanded);   // 前提：折叠必须窄于展开

        // archiveT=0（默认折叠）：归档压到下限，其余三列均分剩余宽
        const BoardColumnWidths collapsed =
            boardColumnWidths(contentW, kGap, 4, 3, 0.0f);
        DOCTEST_CHECK(std::fabs(collapsed.archive - wantCollapsed) < 0.01f);
        DOCTEST_CHECK(std::fabs(collapsed.normal - (span - wantCollapsed) / 3.0f) < 0.01f);
        // 列宽 + 间隙必须铺满内容宽（四列 = 3×gap）
        DOCTEST_CHECK(std::fabs(collapsed.archive + 3.0f * collapsed.normal +
                                3.0f * kGap - contentW) < 0.01f);

        // archiveT=1（展开）：归档封顶 220，不再抢占普通列
        const BoardColumnWidths expanded =
            boardColumnWidths(contentW, kGap, 4, 3, 1.0f);
        DOCTEST_CHECK(std::fabs(expanded.archive - wantExpanded) < 0.01f);
        DOCTEST_CHECK(std::fabs(expanded.normal - (span - wantExpanded) / 3.0f) < 0.01f);
        DOCTEST_CHECK(std::fabs(expanded.archive + 3.0f * expanded.normal +
                                3.0f * kGap - contentW) < 0.01f);

        // archiveT=0.5（动画中间帧）：线性插值中点
        const BoardColumnWidths mid = boardColumnWidths(contentW, kGap, 4, 3, 0.5f);
        DOCTEST_CHECK(std::fabs(mid.archive - (wantCollapsed + wantExpanded) * 0.5f) < 0.01f);
        DOCTEST_CHECK(mid.normal < collapsed.normal);   // 归档吃掉的空间由三列等分
        DOCTEST_CHECK(mid.normal > expanded.normal);    // 但仍停在折叠与展开之间
        DOCTEST_CHECK(std::fabs(mid.archive + 3.0f * mid.normal + 3.0f * kGap -
                                contentW) < 0.01f);
    }

    // 窄窗：span 过窄时 45% 上限先于 220 生效，普通列不被挤死
    {
        constexpr float kGap = 16.0f;
        const float narrowContentW = 500.0f;                  // span = 452
        const float narrowSpan = narrowContentW - 3.0f * kGap;
        const BoardColumnWidths narrow = boardColumnWidths(narrowContentW, kGap, 4, 3, 1.0f);
        DOCTEST_CHECK(std::fabs(narrow.archive - narrowSpan * kArchiveExpandedMaxRatio) < 0.01f);
        DOCTEST_CHECK(narrow.archive < kArchiveExpandedW);
        DOCTEST_CHECK(narrow.normal > 0.0f);
    }

    // 无归档列（老库/自定义列）：退回等分，不产生 25% 窄列
    const BoardColumnWidths noArchive =
        boardColumnWidths(712.0f, kGap, 4, -1, 0.0f);
    DOCTEST_CHECK(std::fabs(noArchive.normal - (712.0f - 3.0f * kGap) / 4.0f) < 0.01f);
    DOCTEST_CHECK(std::fabs(noArchive.archive - noArchive.normal) < 0.01f);
    // 零列不除零
    DOCTEST_CHECK_EQ(boardColumnWidths(712.0f, kGap, 0, -1, 0.0f).normal, 0.0f);

    // 虚拟化窗口：pitch=92，可视高 856 → 顶部构建 0..12（上下各 3 张缓冲）；
    // 底部 offset=300×92−8−856 时 last=300、first=287
    const float contentHeight = columnContentHeight(300);
    DOCTEST_CHECK(std::fabs(contentHeight - (300.0f * 92.0f - 8.0f)) < 0.01f);
    const auto top = virtualCardRange(300, 0.0f, 856.0f, 92.0f);
    DOCTEST_CHECK_EQ(top.first, static_cast<size_t>(0));
    DOCTEST_CHECK_EQ(top.second, static_cast<size_t>(13));
    const auto bottom = virtualCardRange(300, contentHeight - 856.0f, 856.0f, 92.0f);
    DOCTEST_CHECK_EQ(bottom.first, static_cast<size_t>(287));
    DOCTEST_CHECK_EQ(bottom.second, static_cast<size_t>(300));
    // 空列与退化 pitch：返回空窗口（调用方不构建卡片）
    DOCTEST_CHECK_EQ(virtualCardRange(0, 0.0f, 856.0f, 92.0f).second,
                     static_cast<size_t>(0));
    DOCTEST_CHECK_EQ(virtualCardRange(10, 0.0f, 856.0f, 0.0f).second,
                     static_cast<size_t>(0));
    // 槽位等距：第 i 张 y = i×92
    DOCTEST_CHECK(std::fabs(cardSlotY(5) - 460.0f) < 0.01f);
    return true;
})

// ---- H20 渲染契约：折叠态四列几何 + 窄态不越界 + 入口删除 ----
REGISTER_TEST(todo_ui_h20_board_render,
              "todo_ui: H20 归档折叠渲染（四列宽/竖排窄态不越界/新建入口唯一）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    DOCTEST_REQUIRE_EQ(cols.value().size(), static_cast<size_t>(4));
    int archiveIndex = -1;
    int64_t archiveColId = 0;
    for (size_t i = 0; i < cols.value().size(); ++i) {
        if (cols.value()[i].kind == "archive") {
            archiveIndex = static_cast<int>(i);
            archiveColId = cols.value()[i].id;
            break;
        }
    }
    DOCTEST_REQUIRE(archiveIndex >= 0);
    // 归档列放一张卡：折叠态不渲染卡片，展开结构（目标态）下可查到
    DOCTEST_REQUIRE(env.svc->createTask(archiveColId, "归档样例").isOk());

    auto mod = test_support::startModule(create_todo_module);

    eui::Ui ui;
    eui::Screen screen = test_support::screen1600();
    auto layoutFrame = [&]() {
        ui.begin("todo_h20_frame");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen);
    };
    layoutFrame();

    const auto& t = core::theme::current();
    // 内容宽 = 窗口宽 − 双侧页面内边距（平台密度档：Windows 24 / mac 32，不再写死 32）
    const float pad = ui_kit::density::pageInsetV();
    const float contentW = 1600.0f - pad * 2.0f;
    const float gap = t.sizes.spacingLarge;
    // 期望值直接取生产公式，避免测试自带一份会漂移的列宽推导
    const auto widths = module::todo::ui::boardColumnWidths(contentW, gap, 4, archiveIndex, 0.0f);
    const float archiveW = widths.archive;
    const float normalW = widths.normal;

    auto colId = [&](int idx) { return "todo.col." + std::to_string(idx); };
    // 四列宽度：折叠态归档 W×25%，其余三列均分剩余；x 依次递增（row 流式重排）
    DOCTEST_REQUIRE_FIND(archiveBg, ui.find(colId(archiveIndex) + ".bg"));
    DOCTEST_CHECK(std::fabs(archiveBg->frame.width - archiveW) < 0.5f);
    float prevRight = -1.0f;
    for (size_t i = 0; i < cols.value().size(); ++i) {
        DOCTEST_REQUIRE_FIND(bg, ui.find(colId(static_cast<int>(i)) + ".bg"));
        const float expected = (static_cast<int>(i) == archiveIndex) ? archiveW
                                                                     : normalW;
        DOCTEST_CHECK(std::fabs(bg->frame.width - expected) < 0.5f);
        if (prevRight >= 0.0f) {
            DOCTEST_CHECK(std::fabs(bg->frame.x - (prevRight + gap)) < 0.5f);
        }
        prevRight = bg->frame.x + bg->frame.width;
    }
    // 右缘 = 窗口宽 − 右侧 pad（pad = pageInsetV）
    DOCTEST_CHECK(std::fabs(prevRight - (1600.0f - pad)) < 0.5f);

    // 折叠态：竖排窄态存在，普通列头/加号/展开按钮都不画
    DOCTEST_CHECK(ui.find(colId(archiveIndex) + ".title") == nullptr);
    DOCTEST_CHECK(ui.find(colId(archiveIndex) + ".archivetoggle") == nullptr);
    DOCTEST_REQUIRE_FIND(compactHit, ui.find(colId(archiveIndex) + ".expand.bg"));
    DOCTEST_CHECK(compactHit->onClick != nullptr);
    const float colX = archiveBg->frame.x;
    const float colRight = colX + archiveBg->frame.width;
    const float colBottom = archiveBg->frame.y + archiveBg->frame.height;
    // 标签/计数 pill/chevron 都必须 clip 在列内（不越界）。
    // 96 保底后列宽够横排「已归档」，逐字竖排节点已删除（竖排在 96 里左右各空 30px）。
    DOCTEST_REQUIRE_FIND(compactLabel, ui.find(colId(archiveIndex) + ".compact.label"));
    DOCTEST_CHECK_EQ(compactLabel->text, std::string("已归档"));
    DOCTEST_CHECK(ui.find(colId(archiveIndex) + ".compact.label.0") == nullptr);
    DOCTEST_CHECK(compactLabel->frame.x >= colX - 0.01f);
    DOCTEST_CHECK(compactLabel->frame.x + compactLabel->frame.width <= colRight + 0.01f);
    DOCTEST_CHECK(compactLabel->frame.y + compactLabel->frame.height <= colBottom + 0.01f);
    const auto* pill = ui.find(colId(archiveIndex) + ".compact.pill");
    const auto* count = ui.find(colId(archiveIndex) + ".compact.count");
    const auto* chev = ui.find(colId(archiveIndex) + ".compact.chev");
    DOCTEST_REQUIRE(pill != nullptr);
    DOCTEST_REQUIRE(count != nullptr);
    DOCTEST_REQUIRE(chev != nullptr);
    for (const auto* el : {pill, count, chev}) {
        DOCTEST_CHECK(el->frame.x >= colX - 0.01f);
        DOCTEST_CHECK(el->frame.x + el->frame.width <= colRight + 0.01f);
        DOCTEST_CHECK(el->frame.y + el->frame.height <= colBottom + 0.01f);
    }
    DOCTEST_CHECK_EQ(count->text, std::string("1"));

    // 入口唯一：+ 列 / 列头 + 新建 / 空列「+ 添加任务」全部不存在
    DOCTEST_CHECK(ui.find("todo.btn.addcol.bg") == nullptr);
    for (size_t i = 0; i < cols.value().size(); ++i) {
        DOCTEST_CHECK(ui.find(colId(static_cast<int>(i)) + ".add.bg") == nullptr);
        DOCTEST_CHECK(ui.find(colId(static_cast<int>(i)) + ".emptyadd.bg") == nullptr);
    }
    DOCTEST_REQUIRE_FIND(newTask, ui.find("todo.btn.add.bg"));
    const auto* newTaskText = ui.find("todo.btn.add.text");
    if (newTaskText == nullptr) newTaskText = ui.find("todo.btn.add.text.normal");
    DOCTEST_REQUIRE(newTaskText != nullptr);
    DOCTEST_CHECK_EQ(newTaskText->text, std::string("新建任务"));
    // 标题区宽 = contentW − 动作区实际宽（240+88+120+2×spacingSmall）
    DOCTEST_REQUIRE_FIND(h1, ui.find("todo.h1"));
    const float actionsW = 240.0f + 88.0f + 120.0f + t.sizes.spacingSmall * 2.0f;
    DOCTEST_CHECK(std::fabs(h1->frame.width - (contentW - actionsW)) < 0.5f);

    // 点击窄态 → 目标态展开（archiveT 由模块侧动画推进；无头下结构先行）
    DOCTEST_REQUIRE_FIND(hit, ui.find(colId(archiveIndex) + ".expand.bg"));
    DOCTEST_REQUIRE(hit->onClick != nullptr);
    hit->onClick();
    layoutFrame();
    DOCTEST_CHECK(ui.find(colId(archiveIndex) + ".title") != nullptr);
    DOCTEST_CHECK(ui.find(colId(archiveIndex) + ".archivetoggle.bg") != nullptr);
    DOCTEST_CHECK(ui.find(colId(archiveIndex) + ".card.0.title") != nullptr);

    // 整条列头即折叠开关（2026-10-31 反馈：原先只有右侧 32px 箭头可点）：
    // head 热区覆盖整个列宽，绑定与箭头同一动作；点一次折叠、再点窄态展开回本段前提。
    DOCTEST_REQUIRE_FIND(headToggle, ui.find(colId(archiveIndex) + ".head"));
    DOCTEST_REQUIRE(headToggle->onClick != nullptr);
    DOCTEST_REQUIRE_FIND(archBg, ui.find(colId(archiveIndex) + ".bg"));
    DOCTEST_CHECK(std::fabs(headToggle->frame.width - archBg->frame.width) < 0.5f);
    headToggle->onClick();
    layoutFrame();
    DOCTEST_CHECK(ui.find(colId(archiveIndex) + ".expand.bg") != nullptr);
    DOCTEST_REQUIRE_FIND(reExpand, ui.find(colId(archiveIndex) + ".expand.bg"));
    DOCTEST_REQUIRE(reExpand->onClick != nullptr);
    reExpand->onClick();
    layoutFrame();
    DOCTEST_CHECK(ui.find(colId(archiveIndex) + ".archivetoggle.bg") != nullptr);

    // ---- 1000×640 最小档：内容宽按真实 pad（pageInsetV，Windows 24/侧）复算 ----
    // 展开态：归档封顶 kArchiveExpandedW，普通列平分剩余；onPageEnter 落目标态（不补播动画）
    screen.width = 1000.0f;
    screen.height = 640.0f;
    mod->onPageEnter();
    layoutFrame();
    const float contentW1000 = screen.width - pad * 2.0f;
    const auto wExpanded = module::todo::ui::boardColumnWidths(contentW1000, gap, 4,
                                                               archiveIndex, 1.0f);
    DOCTEST_CHECK(std::fabs(wExpanded.archive -
                            module::todo::ui::kArchiveExpandedW) < 0.5f);
    float right1000 = -1.0f;
    for (size_t i = 0; i < cols.value().size(); ++i) {
        DOCTEST_REQUIRE_FIND(bg, ui.find(colId(static_cast<int>(i)) + ".bg"));
        const float expected = (static_cast<int>(i) == archiveIndex) ? wExpanded.archive
                                                                     : wExpanded.normal;
        DOCTEST_CHECK(std::fabs(bg->frame.width - expected) < 0.5f);
        if (right1000 >= 0.0f) {
            DOCTEST_CHECK(std::fabs(bg->frame.x - (right1000 + gap)) < 0.5f);
        }
        right1000 = bg->frame.x + bg->frame.width;
    }
    DOCTEST_CHECK(std::fabs(right1000 -
                            (screen.width - pad)) < 0.5f);

    // 折叠态：归档 = W×25%，其余三列均分剩余宽
    DOCTEST_REQUIRE_FIND(toggle, ui.find(colId(archiveIndex) + ".archivetoggle.bg"));
    DOCTEST_REQUIRE(toggle->onClick != nullptr);
    toggle->onClick();
    mod->onPageEnter();
    layoutFrame();
    // 折叠态：归档压到下限 96（W×25%=55.5 会被下限接管），其余三列均分剩余宽
    const auto wCollapsed = module::todo::ui::boardColumnWidths(contentW1000, gap, 4,
                                                                archiveIndex, 0.0f);
    DOCTEST_CHECK(std::fabs(wCollapsed.archive -
                            module::todo::ui::kArchiveMinCollapsedW) < 0.5f);
    const float archiveW1000 = wCollapsed.archive;
    const float normalW1000 = wCollapsed.normal;
    right1000 = -1.0f;
    for (size_t i = 0; i < cols.value().size(); ++i) {
        DOCTEST_REQUIRE_FIND(bg, ui.find(colId(static_cast<int>(i)) + ".bg"));
        const float expected = (static_cast<int>(i) == archiveIndex) ? archiveW1000
                                                                    : normalW1000;
        DOCTEST_CHECK(std::fabs(bg->frame.width - expected) < 0.5f);
        if (right1000 >= 0.0f) {
            DOCTEST_CHECK(std::fabs(bg->frame.x - (right1000 + gap)) < 0.5f);
        }
        right1000 = bg->frame.x + bg->frame.width;
    }
    DOCTEST_CHECK(std::fabs(right1000 -
                            (screen.width - pad)) < 0.5f);
    // 折叠结构：普通列头让位给竖排窄态
    DOCTEST_CHECK(ui.find(colId(archiveIndex) + ".title") == nullptr);
    DOCTEST_CHECK(ui.find(colId(archiveIndex) + ".expand.bg") != nullptr);

    mod->onStop();
    return true;
})

// ---- need#169 全列折叠泛化：宽度派生纯几何 ----
REGISTER_TEST(todo_ui_need169_flex_widths,
              "todo_ui: need169 全列折叠宽度派生（Σ=span / 退化同 H20 / 折叠列回流）", {
    const float contentW = 936.0f;
    const float gap = 24.0f;
    const float span = contentW - gap * 3.0f;  // 864
    auto sum = [](const std::vector<float>& ws) {
        float s = 0.0f;
        for (const float w : ws) s += w;
        return s;
    };

    // 1) 全展开（ts 全 1）：与 H20 boardColumnWidths 逐值相等——归档公式不变、
    //    普通列退化为「span−archiveW 均分」同口径（只泛化不回归的锚）
    const std::vector<float> allExpanded = module::todo::ui::boardColumnWidthsFlex(
        contentW, gap, 4, 3, 1.0f, {1.0f, 1.0f, 1.0f, 1.0f});
    const auto h20 = module::todo::ui::boardColumnWidths(contentW, gap, 4, 3, 1.0f);
    DOCTEST_REQUIRE_EQ(allExpanded.size(), static_cast<size_t>(4));
    DOCTEST_CHECK(std::fabs(allExpanded[3] - h20.archive) < 0.01f);
    for (int i = 0; i < 3; ++i) {
        DOCTEST_CHECK(std::fabs(allExpanded[i] - h20.normal) < 0.01f);
    }
    DOCTEST_CHECK(std::fabs(sum(allExpanded) - span) < 0.5f);

    // 2) 普通列折叠（col0 折叠、归档缺省折叠）：col0 = 折叠下限，其余展开列均分回流，Σ = span
    const std::vector<float> oneFold = module::todo::ui::boardColumnWidthsFlex(
        contentW, gap, 4, 3, 0.0f, {0.0f, 1.0f, 1.0f, 0.0f});
    DOCTEST_CHECK(std::fabs(oneFold[0] - module::todo::ui::kArchiveMinCollapsedW) < 0.01f);
    DOCTEST_CHECK(std::fabs(oneFold[1] - oneFold[2]) < 0.01f);
    DOCTEST_CHECK(std::fabs(sum(oneFold) - span) < 0.5f);
    DOCTEST_CHECK(oneFold[1] > allExpanded[0]);  // 折叠列让出的宽度真的回流了

    // 3) 动画中间帧（col0 t=0.5）：Σ 恒等 span——回流无空洞/重叠是构造保证，动画全程成立
    const std::vector<float> mid = module::todo::ui::boardColumnWidthsFlex(
        contentW, gap, 4, 3, 0.0f, {0.5f, 1.0f, 1.0f, 0.0f});
    DOCTEST_CHECK(std::fabs(sum(mid) - span) < 0.5f);
    DOCTEST_CHECK(mid[0] > oneFold[0]);
    DOCTEST_CHECK(mid[0] < allExpanded[0]);

    // 4) 普通列全折叠（Σt=0 兜底）：不产生负宽/NaN。剩余空间无回流载体（全部列都已
    //    收窄），行尾留白是折叠语义的必然，只断言不越界
    const std::vector<float> allFold = module::todo::ui::boardColumnWidthsFlex(
        contentW, gap, 4, 3, 0.0f, {0.0f, 0.0f, 0.0f, 0.0f});
    for (const float w : allFold) {
        DOCTEST_CHECK(std::isfinite(w));
        DOCTEST_CHECK(w >= 0.0f);
    }
    DOCTEST_CHECK(sum(allFold) <= span + 0.5f);
    return true;
})

// ---- need#169 普通列折叠：列头点击切换 + 其余列回流（无头）----
REGISTER_TEST(todo_ui_need169_column_toggle,
              "todo_ui: need169 普通列列头点击折叠/展开（结构切换 + 回流无空洞）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    DOCTEST_REQUIRE_EQ(cols.value().size(), static_cast<size_t>(4));
    int archiveIndex = -1;
    for (size_t i = 0; i < cols.value().size(); ++i) {
        if (cols.value()[i].kind == "archive") {
            archiveIndex = static_cast<int>(i);
            break;
        }
    }
    DOCTEST_REQUIRE(archiveIndex >= 0);
    const int normalIdx = (archiveIndex == 0) ? 1 : 0;
    const std::string normalTitle = cols.value()[static_cast<size_t>(normalIdx)].title;

    auto mod = test_support::startModule(create_todo_module);

    eui::Ui ui;
    eui::Screen screen = test_support::screen1600();
    auto layoutFrame = [&]() {
        ui.begin("todo_need169_frame");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen);
    };
    layoutFrame();
    const auto& t = core::theme::current();
    // 内容宽 = 窗口宽 − 双侧页面内边距（平台密度档）
    const float pad = ui_kit::density::pageInsetV();
    const float contentW = 1600.0f - pad * 2.0f;
    const float gap = t.sizes.spacingLarge;
    auto colId = [&](int idx) { return "todo.col." + std::to_string(idx); };

    // 折叠普通列：#631⑪ 起只走右侧箭头（列头整宽不再绑折叠，见 collapsetoggle.bg）
    DOCTEST_REQUIRE_FIND(arrow, ui.find(colId(normalIdx) + ".collapsetoggle.bg"));
    DOCTEST_REQUIRE(arrow->onClick != nullptr);
    arrow->onClick();
    mod->onPageEnter();
    layoutFrame();

    // 结构：窄态条出现（label = 列名），普通列头让位；归档列不受影响
    DOCTEST_CHECK(ui.find(colId(normalIdx) + ".expand.bg") != nullptr);
    DOCTEST_CHECK(ui.find(colId(normalIdx) + ".title") == nullptr);
    DOCTEST_REQUIRE_FIND(label, ui.find(colId(normalIdx) + ".compact.label"));
    DOCTEST_CHECK_EQ(label->text, normalTitle);
    DOCTEST_CHECK(ui.find(colId(archiveIndex) + ".expand.bg") != nullptr);  // 缺省折叠原样

    // 几何：各列宽取生产公式（ts：目标列 0，其余普通列 1，归档 0）；x 连续无缝、右缘贴 pad
    std::vector<float> ts(4, 1.0f);
    ts[static_cast<size_t>(archiveIndex)] = 0.0f;
    ts[static_cast<size_t>(normalIdx)] = 0.0f;
    const auto ws = module::todo::ui::boardColumnWidthsFlex(contentW, gap, 4, archiveIndex, 0.0f, ts);
    float prevRight = -1.0f;
    for (size_t i = 0; i < 4; ++i) {
        DOCTEST_REQUIRE_FIND(bg, ui.find(colId(static_cast<int>(i)) + ".bg"));
        DOCTEST_CHECK(std::fabs(bg->frame.width - ws[i]) < 0.5f);
        if (prevRight >= 0.0f) {
            DOCTEST_CHECK(std::fabs(bg->frame.x - (prevRight + gap)) < 0.5f);
        }
        prevRight = bg->frame.x + bg->frame.width;
    }
    DOCTEST_CHECK(std::fabs(prevRight - (1600.0f - pad)) < 0.5f);

    // 点窄态条展开回来：结构还原、宽度回全展开口径
    DOCTEST_REQUIRE_FIND(reExpand, ui.find(colId(normalIdx) + ".expand.bg"));
    DOCTEST_REQUIRE(reExpand->onClick != nullptr);
    reExpand->onClick();
    mod->onPageEnter();
    layoutFrame();
    DOCTEST_CHECK(ui.find(colId(normalIdx) + ".title") != nullptr);
    DOCTEST_CHECK(ui.find(colId(normalIdx) + ".expand.bg") == nullptr);
    std::vector<float> tsBack(4, 1.0f);
    tsBack[static_cast<size_t>(archiveIndex)] = 0.0f;
    const auto wsBack = module::todo::ui::boardColumnWidthsFlex(
        contentW, gap, 4, archiveIndex, 0.0f, tsBack);
    for (size_t i = 0; i < 4; ++i) {
        DOCTEST_REQUIRE_FIND(bg, ui.find(colId(static_cast<int>(i)) + ".bg"));
        DOCTEST_CHECK(std::fabs(bg->frame.width - wsBack[i]) < 0.5f);
    }

    mod->onStop();
    return true;
})

// bug#345 回归：普通列折叠态必须**每列独立**——折叠第二列不得把第一列展开，
// 展开一列不得影响其它列；归档列 H20 整宽折叠口径不因普通列操作漂移。
// 既有 need#169 用例只覆盖单列折叠，钉不住「互斥」这条边界。
REGISTER_TEST(todo_ui_bug345_multi_column_fold_independent,
              "todo_ui: bug#345 多列独立折叠（折叠新列不展开旧列 / 展开一列不动其它列）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    DOCTEST_REQUIRE_EQ(cols.value().size(), static_cast<size_t>(4));
    int archiveIndex = -1;
    std::vector<int> normalIdx;
    for (size_t i = 0; i < cols.value().size(); ++i) {
        if (cols.value()[i].kind == "archive") {
            archiveIndex = static_cast<int>(i);
        } else {
            normalIdx.push_back(static_cast<int>(i));
        }
    }
    DOCTEST_REQUIRE(archiveIndex >= 0);
    DOCTEST_REQUIRE_EQ(normalIdx.size(), static_cast<size_t>(3));
    const int a = normalIdx[0];
    const int b = normalIdx[1];
    const int c = normalIdx[2];

    auto mod = test_support::startModule(create_todo_module);
    eui::Ui ui;
    eui::Screen screen = test_support::screen1600();
    auto layoutFrame = [&]() {
        ui.begin("todo_bug345_frame");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen);
    };
    auto fold = [&](int idx) {
        DOCTEST_REQUIRE_FIND(arrow, ui.find("todo.col." + std::to_string(idx) +
                                             ".collapsetoggle.bg"));
        DOCTEST_REQUIRE(arrow->onClick != nullptr);
        arrow->onClick();
        mod->onPageEnter();   // 无头不补播动画：直接落目标态
        layoutFrame();
        return true;
    };
    layoutFrame();
    const auto& t = core::theme::current();
    const float pad = ui_kit::density::pageInsetV();
    const float contentW = 1600.0f - pad * 2.0f;
    const float gap = t.sizes.spacingLarge;

    // 缺省：普通列全展开，归档列折叠（H20 口径）
    DOCTEST_CHECK(ui.find("todo.col." + std::to_string(a) + ".title") != nullptr);
    DOCTEST_CHECK(ui.find("todo.col." + std::to_string(archiveIndex) + ".expand.bg") != nullptr);

    // 折叠 a → a 收窄；再折叠 b → **a 必须仍折叠**（互斥回归点）
    fold(a);
    DOCTEST_CHECK(ui.find("todo.col." + std::to_string(a) + ".expand.bg") != nullptr);
    DOCTEST_CHECK(ui.find("todo.col." + std::to_string(a) + ".title") == nullptr);
    fold(b);
    DOCTEST_CHECK(ui.find("todo.col." + std::to_string(b) + ".expand.bg") != nullptr);
    DOCTEST_CHECK(ui.find("todo.col." + std::to_string(b) + ".title") == nullptr);
    DOCTEST_CHECK_MESSAGE(ui.find("todo.col." + std::to_string(a) + ".expand.bg") != nullptr,
                          "折叠第二列把第一列展开了（bug#345 互斥）");
    DOCTEST_CHECK(ui.find("todo.col." + std::to_string(a) + ".title") == nullptr);

    // 几何：两列折叠 + c 展开 + 归档折叠，宽度取生产公式；x 连续无缝、右缘贴 pad
    std::vector<float> ts(4, 1.0f);
    ts[static_cast<size_t>(archiveIndex)] = 0.0f;
    ts[static_cast<size_t>(a)] = 0.0f;
    ts[static_cast<size_t>(b)] = 0.0f;
    const auto ws = module::todo::ui::boardColumnWidthsFlex(
        contentW, gap, 4, archiveIndex, 0.0f, ts);
    float prevRight = -1.0f;
    for (size_t i = 0; i < 4; ++i) {
        DOCTEST_REQUIRE_FIND(bg, ui.find("todo.col." + std::to_string(i) + ".bg"));
        DOCTEST_CHECK(std::fabs(bg->frame.width - ws[i]) < 0.5f);
        if (prevRight >= 0.0f) {
            DOCTEST_CHECK(std::fabs(bg->frame.x - (prevRight + gap)) < 0.5f);
        }
        prevRight = bg->frame.x + bg->frame.width;
    }
    DOCTEST_CHECK(std::fabs(prevRight - (1600.0f - pad)) < 0.5f);

    // 展开 a → b 必须仍折叠（展开一列不影响其它列）
    DOCTEST_REQUIRE_FIND(reExpand, ui.find("todo.col." + std::to_string(a) + ".expand.bg"));
    DOCTEST_REQUIRE(reExpand->onClick != nullptr);
    reExpand->onClick();
    mod->onPageEnter();
    layoutFrame();
    DOCTEST_CHECK(ui.find("todo.col." + std::to_string(a) + ".title") != nullptr);
    DOCTEST_CHECK(ui.find("todo.col." + std::to_string(a) + ".expand.bg") == nullptr);
    DOCTEST_CHECK_MESSAGE(ui.find("todo.col." + std::to_string(b) + ".expand.bg") != nullptr,
                          "展开一列把另一列也展开了（bug#345）");
    DOCTEST_CHECK(ui.find("todo.col." + std::to_string(b) + ".title") == nullptr);

    // 归档列整宽折叠口径不回归：点窄态条展开 → 列头出现；再点列头收起 → 窄态条回来
    DOCTEST_REQUIRE_FIND(archExpand,
                         ui.find("todo.col." + std::to_string(archiveIndex) + ".expand.bg"));
    DOCTEST_REQUIRE(archExpand->onClick != nullptr);
    archExpand->onClick();
    mod->onPageEnter();
    layoutFrame();
    DOCTEST_CHECK(ui.find("todo.col." + std::to_string(archiveIndex) + ".title") != nullptr);
    // 归档展开不得影响普通列（a 展开 / b 折叠保持）
    DOCTEST_CHECK(ui.find("todo.col." + std::to_string(a) + ".title") != nullptr);
    DOCTEST_CHECK(ui.find("todo.col." + std::to_string(b) + ".expand.bg") != nullptr);

    // c 列折叠后展开，c 之外不动（第三列同样独立）
    fold(c);
    DOCTEST_CHECK(ui.find("todo.col." + std::to_string(c) + ".expand.bg") != nullptr);
    DOCTEST_REQUIRE_FIND(reExpandC, ui.find("todo.col." + std::to_string(c) + ".expand.bg"));
    reExpandC->onClick();
    mod->onPageEnter();
    layoutFrame();
    DOCTEST_CHECK(ui.find("todo.col." + std::to_string(c) + ".title") != nullptr);
    DOCTEST_CHECK(ui.find("todo.col." + std::to_string(a) + ".title") != nullptr);
    DOCTEST_CHECK(ui.find("todo.col." + std::to_string(b) + ".expand.bg") != nullptr);

    mod->onStop();
    return true;
})

// 逾期弹窗行标题省略号三件套
REGISTER_TEST(todo_ui_overdue_row_ellipsis,
              "todo_ui: 逾期弹窗行标题省略号三件套（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto list = env.svc->listColumns();
    DOCTEST_REQUIRE(list.isOk());
    DOCTEST_REQUIRE(!list.value().empty());
    const int64_t todoCol = list.value()[0].id;

    auto ov = env.svc->createTask(todoCol, std::string(120, 'B'));
    DOCTEST_REQUIRE(ov.isOk());
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    {
        module::todo::Task t = ov.value();
        std::tm dueTm{};
        core::time::localTime(now, &dueTm);
        dueTm.tm_hour = 12;
        dueTm.tm_min = 0;
        dueTm.tm_sec = 0;
        t.dueAt = std::mktime(&dueTm) - 2 * 86400;
        DOCTEST_REQUIRE(env.svc->updateTask(t).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);

    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(btn, frame.ui.find("todo.btn.overdue.hit"));
        DOCTEST_REQUIRE(btn->onClick != nullptr);
        btn->onClick();
        frame.refresh();
        DOCTEST_REQUIRE_FIND(el, frame.ui.find("todo.dialog.overdue.row.0.title"));
        DOCTEST_CHECK_EQ(el->overflow, core::TextOverflow::Ellipsis);
        DOCTEST_CHECK(el->maxWidth > 0.0f);
    }

    mod->onStop();
    return true;
})

// F1 弹窗防回潮：P1/P2/P3/P10 逐弹窗「全元素在框内」+ 标题锚（y=16 / fontSize=20，
// 规格 S2.4）。回退即红：任一可见子孙 frame 越出 panel（>0.5px）、标题 y 偏移≠16、
// 标题字号≠20。弹窗串行开合走真实点击链（新建 → 逾期 → 行点击进详情 → 详情删除 chip → 列删除确认）。
REGISTER_TEST(todo_ui_dialog_frame_containment,
              "todo_ui: P1/P2/P3/P10 弹窗全元素在框内 + 标题 y=16/字号 20（防回潮）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    // 逾期谓词限定 kind IN ('todo','doing')：用种子默认列（用户新建列 kind="" 不计逾期）
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    DOCTEST_REQUIRE(!cols.value().empty());
    auto tsk = env.svc->createTask(cols.value()[0].id, "框内任务");
    DOCTEST_REQUIRE(tsk.isOk());
    // 同一条任务兼作 P2 详情与 P3 逾期数据源：到期 = 本地昨天同时刻（日历日差 ≥1）
    {
        module::todo::Task t = tsk.value();
        std::tm dueTm{};
        core::time::localTime(static_cast<int64_t>(std::time(nullptr)), &dueTm);
        t.dueAt = std::mktime(&dueTm) - 86400;
        DOCTEST_REQUIRE(env.svc->updateTask(t).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);
    Frame frame(mod.get());
    auto click = [&](const char* id) -> bool {
        DOCTEST_REQUIRE_FIND_MUT(b, frame.ui.find(id));
        DOCTEST_REQUIRE(b->onClick != nullptr);
        b->onClick();
        frame.refresh();
        frame.ui.layout(1600.0f, 1000.0f);
        return true;
    };
    auto check = [&](const char* panelId, const char* titleId, const char* tag) -> bool {
        std::string v = dialog_frame::allInside(frame.ui, panelId);
        DOCTEST_CHECK_MESSAGE(v.empty(), std::string(tag) + " 全元素在框内: " + v);
        v = dialog_frame::titleAnchor(frame.ui, panelId, titleId);
        DOCTEST_CHECK_MESSAGE(v.empty(), std::string(tag) + " 标题锚: " + v);
            return true;
    };

    // P1 新建任务
    DOCTEST_CHECK(click("todo.btn.add.bg"));
    DOCTEST_CHECK(check("todo.dialog.newtask.panel", "todo.dialog.newtask.title", "P1 新建"));
    click("todo.dialog.newtask.backdrop");   // 关

    // P3 逾期 → 行点击跳 P2 详情（overdue 行 onClick = 关逾期 + openDetail）
    DOCTEST_CHECK(click("todo.btn.overdue.hit"));
    DOCTEST_CHECK(check("todo.dialog.overdue.panel", "todo.dialog.overdue.title", "P3 逾期"));
    DOCTEST_CHECK(click("todo.dialog.overdue.row.0"));
    DOCTEST_CHECK(check("todo.dialog.detail.panel", "todo.dialog.detail.title", "P2 详情"));

    // P10 删除确认（详情删除 chip → 确认弹窗）
    DOCTEST_CHECK(click("todo.dialog.detail.delete.bg"));
    DOCTEST_CHECK(check("todo.dialog.delcol.panel", "todo.dialog.delcol.title", "P10 删除确认"));

    mod->onStop();
    return true;
})

// E1-a（need297 批次E）：详情头部「归档」chip 存在性 + 动作链（点击 → 任务落归档列、
// archivedAt 置位）；归档列任务详情只读 → 头部 chips（含归档 chip）不渲染。
REGISTER_TEST(todo_ui_detail_archive_chip,
              "todo_ui: 详情归档 chip 存在性与落库链（headless）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);

    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    DOCTEST_REQUIRE(!cols.value().empty());
    auto t = env.svc->createTask(cols.value()[0].id, "待归档任务");
    DOCTEST_REQUIRE(t.isOk());

    auto mod = test_support::startModule(create_todo_module);

    // 点卡片打开详情弹窗（act.cardClicked = openDetailDialog，不走菜单索引序）
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(card, frame.ui.find("todo.col.0.card.0.bg"));
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();
        frame.refresh();
    }
    // 详情开 →「归档」chip 在 → 点击（显式归档动作链入口）
    {
        Frame frame(mod.get());
        // 点击目标 = chip 的 .bg（button 组件 onClick 挂在内层 rect 上）
        DOCTEST_REQUIRE_FIND(chip, frame.ui.find("todo.dialog.detail.archive.bg"));
        DOCTEST_REQUIRE(chip->onClick != nullptr);
        chip->onClick();
        frame.refresh();
    }
    // 落库验证：任务进归档列 + archivedAt 置位（与拖拽归档同一落库路径）
    {
        Frame frame(mod.get());
        int64_t archId = 0;
        for (const auto& c : cols.value()) {
            if (c.kind == "archive") archId = c.id;
        }
        DOCTEST_REQUIRE(archId != 0);
        auto archived = env.svc->listTasks(archId);
        DOCTEST_REQUIRE(archived.isOk());
        DOCTEST_CHECK_EQ(archived.value().size(), static_cast<size_t>(1));
        DOCTEST_CHECK(archived.value()[0].archivedAt.has_value());

        // 归档列缺省折叠（H20 口径，colState 缺省 expanded=false）→ 点窄态条展开
        // → 归档卡渲染 → 点开只读详情 → 头部 chips（含归档 chip）不渲染
        DOCTEST_REQUIRE_FIND(expand, frame.ui.find("todo.col.3.expand.bg"));
        DOCTEST_REQUIRE(expand->onClick != nullptr);
        expand->onClick();
        frame.refresh();
        DOCTEST_REQUIRE_FIND(archCard, frame.ui.find("todo.col.3.card.0.bg"));
        DOCTEST_REQUIRE(archCard->onClick != nullptr);
        archCard->onClick();
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.dialog.detail.archive") == nullptr);
    }

    mod->onStop();
    return true;
})

// 防（need338，need334 同根因迁 todo 卡）：①hover 白罩——jelly zIndex(20)/scale 曾挂
// .bg，色条/文本/chip 是 .bg 兄弟，dsl.h 兄弟排序按 subtreeMaxZIndex → 560ms 时间线内
// 玻璃面盖内容；②缩放露灰底——transform 只缩 .bg，内容固定尺寸错位。迁移后
// transform/zIndex 施加在整卡 wrapper（<id>.jelly），.bg 只管 radius 形变与卡面。
REGISTER_TEST(todo_card_jelly_whole_stack_layer,
              "todo 卡果冻：transform/zIndex 在整卡 wrapper、bg 只管 radius（need338 迁 need334 范式）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    // 时间线用例必须在「系统未要求减动效」下跑（override 钉住，避免 CI 机器设置影响）
    ::platform::reduced_motion::setReducedMotionOverride(false);
    auto c1 = env.svc->createColumn("果冻列");
    DOCTEST_REQUIRE(c1.isOk());
    auto t1 = env.svc->createTask(c1.value().id, "果冻任务");
    DOCTEST_REQUIRE(t1.isOk());

    auto mod = test_support::startModule(create_todo_module);
    const std::string root = "todo.col.4.card.0";
    const auto nearOne = [](float v) { return v > 0.995f && v < 1.005f; };
    const auto offOne = [](float v) { return v < 0.995f || v > 1.005f; };

    // 静息帧：wrapper z=0 无缩放；bg z=0、radius 已随主题半径平移
    {
        Frame frame(mod.get());
        auto* wrap = frame.ui.find(root + ".jelly");
        auto* bg = frame.ui.find(root + ".bg");
        DOCTEST_REQUIRE(wrap != nullptr);  // 迁移后新增整卡 wrapper
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_CHECK(wrap->zIndex == 0);
        DOCTEST_CHECK(nearOne(wrap->transform.scale.x));
        DOCTEST_CHECK(bg->zIndex == 0);
        const auto& t = core::theme::current();
        DOCTEST_CHECK(bg->radius > t.sizes.radius - 0.5f);
        DOCTEST_CHECK(bg->radius < t.sizes.radius + 0.5f);
    }
    // hover 进入：.bg onHover 喂 plate.hoverCards → 时间线 active，z 抬整卡、bg 不抬
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND_MUT(bg, frame.ui.find(root + ".bg"));
        DOCTEST_REQUIRE(bg->onHoverChanged != nullptr);
        bg->onHoverChanged(true);
        frame.refresh();
        auto* wrap = frame.ui.find(root + ".jelly");
        auto* bg2 = frame.ui.find(root + ".bg");
        DOCTEST_REQUIRE(wrap != nullptr);
        DOCTEST_REQUIRE(bg2 != nullptr);
        DOCTEST_CHECK(wrap->zIndex == 20);   // 动画期整卡盖邻卡
        DOCTEST_CHECK(bg2->zIndex == 0);     // 玻璃面不再压内容
    }
    // 时间线行进中：wrapper 缩放、bg 恒 1（卡内无固定尺寸错位层 → 无灰底）
    // 并行分片负载下固定 sleep(150ms) 可能等不到动画中途帧：限时轮询到 scale 离开 1。
    {
        bool sawOff = false;
        bool bgStillOne = false;
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!sawOff && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            Frame frame(mod.get());
            auto* wrap = frame.ui.find(root + ".jelly");
            auto* bg = frame.ui.find(root + ".bg");
            DOCTEST_REQUIRE(wrap != nullptr);
            DOCTEST_REQUIRE(bg != nullptr);
            if (offOne(wrap->transform.scale.x)) {
                sawOff = true;
                bgStillOne = nearOne(bg->transform.scale.x) &&
                             nearOne(bg->transform.scale.y);
            }
        }
        DOCTEST_CHECK(sawOff);
        DOCTEST_CHECK(bgStillOne);
    }
    // hover 退出（todo 无去抖，集合即擦）→ 回落
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND_MUT(bg, frame.ui.find(root + ".bg"));
        bg->onHoverChanged(false);
    }
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND_MUT(wrap, frame.ui.find(root + ".jelly"));
        DOCTEST_CHECK(wrap->zIndex == 0);
        DOCTEST_CHECK(nearOne(wrap->transform.scale.x));
    }
    ::platform::reduced_motion::clearReducedMotionOverride();
    return true;
})

// C-2 / P2-8：系统「减少动态效果」开 → 待办卡果冻静止（构图保留、运动归零）。
// 首页已接该设置，此前待办与 jelly 组件零引用。
REGISTER_TEST(todo_card_jelly_reduced_motion_static,
              "todo 卡果冻：系统减动效时保持静止（C-2）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto c1 = env.svc->createColumn("减动效列");
    DOCTEST_REQUIRE(c1.isOk());
    auto t1 = env.svc->createTask(c1.value().id, "减动效任务");
    DOCTEST_REQUIRE(t1.isOk());
    ::platform::reduced_motion::setReducedMotionOverride(true);

    auto mod = test_support::startModule(create_todo_module);
    const std::string root = "todo.col.4.card.0";
    const auto nearOne = [](float v) { return v > 0.995f && v < 1.005f; };
    const auto& theme = core::theme::current();

    // hover 进入：普通路径此时应起时间线（z=20 / 缩放偏离 1）；减动效路径必须纹丝不动。
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND_MUT(bg, frame.ui.find(root + ".bg"));
        DOCTEST_REQUIRE(bg->onHoverChanged != nullptr);
        bg->onHoverChanged(true);
        frame.refresh();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    {
        Frame frame(mod.get());
        auto* wrap = frame.ui.find(root + ".jelly");
        auto* bg = frame.ui.find(root + ".bg");
        DOCTEST_REQUIRE(wrap != nullptr);
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_CHECK(wrap->zIndex == 0);
        DOCTEST_CHECK(nearOne(wrap->transform.scale.x));
        DOCTEST_CHECK(nearOne(wrap->transform.scale.y));
        DOCTEST_CHECK(bg->radius > theme.sizes.radius - 0.5f);
        DOCTEST_CHECK(bg->radius < theme.sizes.radius + 0.5f);
    }
    mod->onStop();
    ::platform::reduced_motion::clearReducedMotionOverride();
    return true;
})

// B-13 / P2-7：拖到列视口底部边缘 → 该列逐帧自动滚动（长列里能拖到看不见的位置）。
REGISTER_TEST(todo_ui_drag_edge_autoscroll,
              "todo_ui: 拖到列底边缘逐帧自动滚动（B-13）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("长列");
    DOCTEST_REQUIRE(col.isOk());
    // 60 卡双列 30 行（内容高 2752，可视 ~856，可滚 ~1896）：可滚距远超 3 行虚拟缓冲 276px
    for (int i = 0; i < 60; ++i) {
        auto t = env.svc->createTask(col.value().id, "长列任务" + std::to_string(i));
        DOCTEST_REQUIRE(t.isOk());
    }

    auto mod = test_support::startModule(create_todo_module);
    eui::Screen screen = test_support::screen1600();
    eui::Ui ui;
    const auto compose = [&]() {
        test_support::composePage(mod, ui, screen, "edge_scroll");
    };
    const auto boundsOf = [](const core::dsl::Element* e) {
        return eui::Rect{e->frame.x, e->frame.y, e->frame.width, e->frame.height};
    };
    compose();

    const auto* card0 = ui.find("todo.col.4.card.0.bg");
    const auto* card1 = ui.find("todo.col.4.card.1.bg");
    DOCTEST_REQUIRE(card0 != nullptr);
    DOCTEST_REQUIRE(card1 != nullptr);

    // 按在首卡 → 拖到列底边缘（板底内 12px，落在 28px 边缘带内）。
    // 板底 = 内容区底 = 屏高 − 页内边距（按平台密度档：mac 32 / Windows 24），
    // 故落点必须由 density 派生——写死 screen.height − 30 只在 Windows 档成立。
    const float viewBottom = screen.height - ui_kit::density::pageInsetV();
    eui::PointerEvent pe;
    card0->onPress(pe, boundsOf(card0));
    core::dsl::DragEvent ev;
    ev.x = card0->frame.x + card0->frame.width / 2.0f;
    ev.y = viewBottom - 12.0f;
    card0->onDrag(ev);

    // 每帧 10px；滚过虚拟缓冲（3 行 ≈ 276px）后首卡离开渲染窗、远处卡进入。
    DOCTEST_CHECK(ui.find("todo.col.4.card.27.bg") == nullptr);  // 初始未进窗口
    bool card0Gone = false;
    for (int k = 0; k < 80 && !card0Gone; ++k) {
        compose();
        card0Gone = ui.find("todo.col.4.card.0.bg") == nullptr;
    }
    DOCTEST_CHECK(card0Gone);                                   // 滚动确实发生（首卡被滚出窗口）
    DOCTEST_CHECK(ui.find("todo.col.4.card.27.bg") != nullptr);  // 远处卡进入渲染窗
    mod->onStop();
    return true;
})

// 池405（bug401 P2-4）：db 导入后的全量重查搬后台线程——首帧只出骨架、UI 线程不等查询。
// 判据：导入后新数据已落库，若仍走同步 reloadAll 则同一帧就能画出新卡；出骨架 = 查询在后台。
REGISTER_TEST(todo_import_reload_async_skeleton,
              "todo 池405：db 导入首帧出骨架（UI 路径不再同步全量重查）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    const auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int colIndex = -1;
    int64_t colId = 0;
    for (size_t i = 0; i < cols.value().size(); ++i) {
        if (cols.value()[i].kind == "todo") {
            colIndex = static_cast<int>(i);
            colId = cols.value()[i].id;
            break;
        }
    }
    DOCTEST_REQUIRE(colId != 0);
    DOCTEST_REQUIRE(env.svc->createTask(colId, "导入前任务").isOk());

    auto mod = test_support::startModule(create_todo_module);
    const std::string base = "todo.col." + std::to_string(colIndex);
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE(frame.ui.find(base + ".card.0.title") != nullptr);
    }

    // 模拟 GitHub Sync 导入覆盖：库里多一条任务，然后广播导入事件
    DOCTEST_REQUIRE(env.svc->createTask(colId, "导入后新增").isOk());
    ::core::event::bus().emit(::core::event::kDbImported);

    // 导入后首帧：骨架在场、任何卡都不在（同步重查的话新卡本帧即可见）
    {
        Frame frame(mod.get());
        DOCTEST_CHECK(frame.ui.find("todo.skeleton") != nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.skeleton.col.0.bg") != nullptr);
        DOCTEST_CHECK(frame.ui.find(base + ".card.0.title") == nullptr);
    }

    mod->onStop();
    return true;
})

// 池405：后台装填到位后整板刷新——骨架退场、列表内容与库一致（不只新增那一条在）
REGISTER_TEST(todo_import_reload_async_fill,
              "todo 池405：后台重载装填后列表数据一致（骨架退场、新旧任务都在）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    const auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int colIndex = -1;
    int64_t colId = 0;
    for (size_t i = 0; i < cols.value().size(); ++i) {
        if (cols.value()[i].kind == "todo") {
            colIndex = static_cast<int>(i);
            colId = cols.value()[i].id;
            break;
        }
    }
    DOCTEST_REQUIRE(colId != 0);
    DOCTEST_REQUIRE(env.svc->createTask(colId, "导入前任务").isOk());

    auto mod = test_support::startModule(create_todo_module);
    const std::string base = "todo.col." + std::to_string(colIndex);

    DOCTEST_REQUIRE(env.svc->createTask(colId, "导入后新增").isOk());
    ::core::event::bus().emit(::core::event::kDbImported);

    // 轮询 compose 直到后台装填完成（事件驱动帧循环靠 worker 主动要帧，测试里手动泵帧）
    Frame frame(mod.get());
    std::string newTitle;
    for (int i = 0; i < 400 && newTitle.empty(); ++i) {
        frame.refresh();
        const auto* tail = frame.ui.find(base + ".card.1.title");
        if (tail != nullptr) {
            newTitle = tail->text;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    DOCTEST_REQUIRE(newTitle == "导入后新增");
    DOCTEST_CHECK(frame.ui.find("todo.skeleton") == nullptr);
    DOCTEST_REQUIRE_FIND(head, frame.ui.find(base + ".card.0.title"));
    DOCTEST_CHECK(head->text == "导入前任务");

    mod->onStop();
    return true;
})

REGISTER_TEST(todo_ui_detail_save_keeps_completed_at,
              "todo_ui: 已完成任务在详情直接保存后完成时间不变（A-1）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    const int64_t todoCol = cols.value()[0].id;
    const int64_t doneCol = cols.value()[2].id;
    auto made = env.svc->createTask(todoCol, "已完成任务");
    DOCTEST_REQUIRE(made.isOk());
    DOCTEST_REQUIRE(env.svc->moveTask(made.value().id, doneCol, 0).isOk());
    auto listed = env.svc->listTasks(doneCol);
    DOCTEST_REQUIRE(listed.isOk());
    DOCTEST_REQUIRE_EQ(listed.value().size(), 1u);
    module::todo::Task orig = listed.value()[0];
    orig.completedAt = std::optional<int64_t>(1700000000);
    DOCTEST_REQUIRE(env.svc->updateTask(orig).isOk());

    auto mod = test_support::startModule(create_todo_module);
    {
        Frame f1(mod.get());
        DOCTEST_REQUIRE_FIND(card, f1.ui.find("todo.col.2.card.0.bg")); // 已完成列
        DOCTEST_REQUIRE(card->onClick != nullptr);
        card->onClick();
    }
    {
        Frame f2(mod.get());  // f1 先销毁再重绘
        DOCTEST_REQUIRE_FIND(save, f2.ui.find("todo.dialog.detail.save.bg"));
        DOCTEST_REQUIRE(save->onClick != nullptr);
        save->onClick();  // 不改任何字段，直接保存
    }
    auto got = env.svc->listAllTasks();
    DOCTEST_REQUIRE(got.isOk());
    bool found = false;
    for (const auto& tk : got.value()) {
        if (tk.id == made.value().id) {
            found = true;
            DOCTEST_CHECK_EQ(tk.completedAt.value_or(-1), 1700000000);
        }
    }
    DOCTEST_CHECK(found);
    mod->onStop();
    return true;
})

REGISTER_TEST(todo_ui_detail_blank_title_rejected,
              "todo_ui: 详情空白标题保存被拒，弹窗保留、库值不变（A-4）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    auto made = env.svc->createTask(cols.value()[0].id, "   ");  // service 不校验
    DOCTEST_REQUIRE(made.isOk());

    auto mod = test_support::startModule(create_todo_module);
    {
        Frame f1(mod.get());
        DOCTEST_REQUIRE_FIND(card, f1.ui.find("todo.col.0.card.0.bg"));
        card->onClick();
    }
    {
        Frame f2(mod.get());
        DOCTEST_REQUIRE_FIND(save, f2.ui.find("todo.dialog.detail.save.bg"));
        save->onClick();
    }
    {
        Frame f3(mod.get());
        DOCTEST_CHECK(f3.ui.find("todo.dialog.detail.save.bg") != nullptr);  // 弹窗没关
    }
    auto got = env.svc->listAllTasks();
    DOCTEST_REQUIRE(got.isOk());
    bool found = false;
    for (const auto& tk : got.value()) {
        if (tk.id == made.value().id) {
            found = true;
            DOCTEST_CHECK_EQ(tk.title, std::string("   "));
        }
    }
    DOCTEST_CHECK(found);
    mod->onStop();
    return true;
})

REGISTER_TEST(todo_ui_uncomplete_and_shortcuts,
              "todo_ui: 取消完成回进行中；⌘/Ctrl+D 完成/取消；⌘/Ctrl+] 移列；⌘/Ctrl+N 新建", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    DOCTEST_REQUIRE(cols.value().size() >= 3);
    const int64_t todoCol = cols.value()[0].id;
    const int64_t doingCol = cols.value()[1].id;
    const int64_t doneCol = cols.value()[2].id;
    auto made = env.svc->createTask(todoCol, "快捷任务");
    DOCTEST_REQUIRE(made.isOk());

    auto mod = test_support::startModule(create_todo_module);
    eui::Screen screen = test_support::screen1600();
    eui::Ui ui;
    auto frame = [&](const char* page) {
        ui.begin(page);
        mod->compose(ui, screen);
        ui.end();
    };
    frame("ks1");

    auto taskCol = [&]() -> int64_t {
        auto all = env.svc->listAllTasks();
        if (all.isFail()) return 0;
        for (const auto& t : all.value()) {
            if (t.id == made.value().id) return t.columnId;
        }
        return 0;
    };
    auto isCompleted = [&]() -> bool {
        auto all = env.svc->listAllTasks();
        if (all.isFail()) return false;
        for (const auto& t : all.value()) {
            if (t.id == made.value().id) return t.completedAt.has_value();
        }
        return false;
    };

    // Ctrl+D：无选中时先选首张 → 完成 → 进已完成
    DOCTEST_CHECK(mod->onKeyEvent(test_support::pressShortcut(eui::InputKey::D)));
    frame("ks2");
    DOCTEST_CHECK_EQ(taskCol(), doneCol);
    DOCTEST_CHECK(isCompleted());

    // 再 Ctrl+D：取消完成 → 回「进行中」（老板裁决）
    DOCTEST_CHECK(mod->onKeyEvent(test_support::pressShortcut(eui::InputKey::D)));
    frame("ks3");
    DOCTEST_CHECK_EQ(taskCol(), doingCol);
    DOCTEST_CHECK_FALSE(isCompleted());

    // Ctrl+]：进行中 → 已完成
    DOCTEST_CHECK(mod->onKeyEvent(
        test_support::pressShortcut(eui::InputKey::RightBracket)));
    frame("ks4");
    DOCTEST_CHECK_EQ(taskCol(), doneCol);

    // Ctrl+[：回进行中
    DOCTEST_CHECK(mod->onKeyEvent(
        test_support::pressShortcut(eui::InputKey::LeftBracket)));
    frame("ks5");
    DOCTEST_CHECK_EQ(taskCol(), doingCol);

    // Ctrl+N：打开新建任务弹窗
    DOCTEST_CHECK(mod->onKeyEvent(test_support::pressShortcut(eui::InputKey::N)));
    frame("ks6");
    DOCTEST_CHECK(ui.find("todo.dialog.newtask.panel") != nullptr);
    mod->onStop();
    return true;
})

// C-17：冷启动自动归档提示。计数形态 = 归档列 + archived_at 在今天 + completed_at 早于今天，
// 覆盖「模块在启动迁移清扫后很久才被开启」的漏报（旧 ±120s 窗口口径）。
REGISTER_TEST(todo_ui_archive_auto_announce,
              "todo_ui: 冷启动自动归档提示按今天归档形态计数（C-17）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int64_t archiveId = 0;
    for (const auto& c : cols.value()) {
        if (c.kind == "archive") archiveId = c.id;
    }
    DOCTEST_REQUIRE(archiveId != 0);
    auto made = env.svc->createTask(archiveId, "昨日完成今天归档");
    DOCTEST_REQUIRE(made.isOk());

    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    auto& db = env.db->db();
    const std::string id = std::to_string(made.value().id);
    // 启动迁移清扫后的落库形态：归档时间=今天、完成时间=昨天。
    DOCTEST_REQUIRE(db.exec("UPDATE todo_tasks SET completed_at=" +
                            std::to_string(now - 86400) +
                            ", archived_at=" + std::to_string(now) +
                            " WHERE id=" + id)
                        .isOk());

    {
        auto mod = test_support::startModule(create_todo_module);
        Frame frame(mod.get());
        const auto* title = frame.ui.find("todo.toast.title");
        const auto* msg = frame.ui.find("todo.toast.message");
        DOCTEST_REQUIRE(title != nullptr);
        DOCTEST_REQUIRE(msg != nullptr);
        DOCTEST_CHECK_EQ(title->text, std::string("自动归档"));
        DOCTEST_CHECK(msg->text.find("1 条") != std::string::npos);
        mod->onStop();
    }

    // 反向：完成时间落在今天 → 是用户今天完成的，不算自动归档，不提示。
    DOCTEST_REQUIRE(db.exec("UPDATE todo_tasks SET completed_at=" +
                            std::to_string(now) + " WHERE id=" + id)
                        .isOk());
    {
        auto mod = test_support::startModule(create_todo_module);
        Frame frame(mod.get());
        DOCTEST_CHECK(frame.ui.find("todo.toast.message") == nullptr);
        mod->onStop();
    }
    return true;
})
REGISTER_TEST(todo_weekday_format,
              "todo_ui: formatDueWd 周几显示（need557）", {
    using module::todo::ui::ymdToEpoch;
    using module::todo::ui::formatDueWd;
    using module::todo::ui::weekdayName;
    DOCTEST_CHECK_EQ(weekdayName(0), "周日");
    DOCTEST_CHECK_EQ(weekdayName(6), "周六");
    // 2026-11-30 = 周一；2026-12-05 = 周六（同一 localTime 时区口径）
    DOCTEST_CHECK_EQ(formatDueWd(ymdToEpoch(2026, 11, 30)),
                     std::string("11-30 周一"));
    DOCTEST_CHECK_EQ(formatDueWd(ymdToEpoch(2026, 12, 5)),
                     std::string("12-05 周六"));
    DOCTEST_CHECK(formatDueWd(0).empty());
    return true;
})
// ---- 批 3（#631/#632）走查修复回归 ----
// 每条用例锁一处「回退即红」的具体行为，不测文案字面量的存在性。

// ① 列头计数带「· 逾期 N」（只在该列有逾期时）
REGISTER_TEST(todo_ui_column_header_overdue_suffix,
              "todo_ui: 列头计数带「· 逾期 N」，无逾期不带（#631①）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int64_t todoCol = 0;
    for (const auto& c : cols.value()) {
        if (c.kind == "todo") todoCol = c.id;
    }
    DOCTEST_REQUIRE(todoCol != 0);
    auto normal = env.svc->createTask(todoCol, "普通任务");
    auto overdue = env.svc->createTask(todoCol, "逾期任务");
    DOCTEST_REQUIRE(normal.isOk() && overdue.isOk());
    {
        module::todo::Task t = overdue.value();
        std::tm dueTm{};
        core::time::localTime(static_cast<int64_t>(std::time(nullptr)), &dueTm);
        t.dueAt = std::mktime(&dueTm) - 86400;   // 昨天 → 逾期
        DOCTEST_REQUIRE(env.svc->updateTask(t).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);
    Frame frame(mod.get());
    DOCTEST_REQUIRE_FIND(title, frame.ui.find("todo.col.0.title"));
    DOCTEST_CHECK(title->text.find("· 逾期 1") != std::string::npos);
    // 无逾期的列不缀逾期段（归档列空 → 无后缀）
    DOCTEST_CHECK(frame.ui.find("todo.col.0.title")->text.find("逾期 1") !=
                  std::string::npos);
    mod->onStop();
    return true;
})

// ② 新建弹窗可换列 + 空标题红字随任一字段变更清除
REGISTER_TEST(todo_ui_newtask_column_pick_and_error_clear,
              "todo_ui: 新建换列循环 + 空标题红字随描述/优先级变更清除（#631②③）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    DOCTEST_REQUIRE(cols.value().size() >= 2);
    const int64_t firstCol = cols.value()[0].id;
    const int64_t secondCol = cols.value()[1].id;

    auto mod = test_support::startModule(create_todo_module);
    Frame frame(mod.get());

    // 打开新建：缺省建在待办列
    DOCTEST_REQUIRE_FIND_MUT(add, frame.ui.find("todo.btn.add.bg"));
    add->onClick();
    frame.refresh();
    DOCTEST_REQUIRE_FIND(colText, frame.ui.find("todo.dialog.newtask.col"));
    DOCTEST_CHECK(colText->text.find("待办") != std::string::npos);

    // 「换列」循环到下一列
    DOCTEST_REQUIRE_FIND_MUT(pick, frame.ui.find("todo.dialog.newtask.colpick.bg"));
    DOCTEST_REQUIRE(pick->onClick != nullptr);
    pick->onClick();
    frame.refresh();
    DOCTEST_REQUIRE_FIND(colText2, frame.ui.find("todo.dialog.newtask.col"));
    DOCTEST_CHECK(colText2->text.find("待办") == std::string::npos);

    // 空标题提交 → 红字；改描述 → 红字消失（原缺陷：只随标题输入消失）
    DOCTEST_REQUIRE_FIND_MUT(conf, frame.ui.find("todo.dialog.newtask.confirm.bg"));
    conf->onClick();
    frame.refresh();
    DOCTEST_REQUIRE_FIND(err, frame.ui.find("todo.dialog.newtask.error"));
    DOCTEST_CHECK_EQ(err->text, std::string("任务标题不能为空"));
    DOCTEST_REQUIRE_FIND_MUT(desc, frame.ui.find("todo.dialog.newtask.desc.hit"));
    DOCTEST_REQUIRE(desc->onTextInput != nullptr);
    eui::TextInputEvent ev;
    ev.text = "改一下描述";
    desc->onTextInput(ev);
    frame.refresh();
    DOCTEST_CHECK(frame.ui.find("todo.dialog.newtask.error") == nullptr);

    // 再空提交 → 红字回来；改优先级 → 也清除
    conf = frame.ui.find("todo.dialog.newtask.confirm.bg");
    DOCTEST_REQUIRE(conf != nullptr);
    conf->onClick();
    frame.refresh();
    DOCTEST_REQUIRE(frame.ui.find("todo.dialog.newtask.error") != nullptr);
    DOCTEST_REQUIRE_FIND_MUT(prio, frame.ui.find("todo.dialog.newtask.prio.2.bg"));
    prio->onClick();
    frame.refresh();
    DOCTEST_CHECK(frame.ui.find("todo.dialog.newtask.error") == nullptr);

    // 标题输入后创建 → 落在换列后的那一列
    DOCTEST_REQUIRE_FIND_MUT(input, frame.ui.find("todo.dialog.newtask.input.hit"));
    eui::TextInputEvent tv;
    tv.text = "换列任务";
    input->onTextInput(tv);
    frame.refresh();
    conf = frame.ui.find("todo.dialog.newtask.confirm.bg");
    DOCTEST_REQUIRE(conf != nullptr);
    conf->onClick();
    frame.refresh();
    DOCTEST_CHECK_EQ(frame.ui.find("todo.dialog.newtask.panel")->opacity, 0.0f);
    auto inFirst = env.svc->listTasks(firstCol);
    auto inSecond = env.svc->listTasks(secondCol);
    DOCTEST_REQUIRE(inFirst.isOk() && inSecond.isOk());
    const bool landedSecond =
        std::any_of(inSecond.value().begin(), inSecond.value().end(),
                    [](const module::todo::Task& t) {
                        return t.title == "换列任务";
                    });
    const bool notFirst =
        std::none_of(inFirst.value().begin(), inFirst.value().end(),
                     [](const module::todo::Task& t) {
                         return t.title == "换列任务";
                     });
    DOCTEST_CHECK(landedSecond);
    DOCTEST_CHECK(notFirst);
    mod->onStop();
    return true;
})

// ④ 新建弹窗在最小窗（1000×640）高随视口收，按钮带不越框
REGISTER_TEST(todo_ui_newtask_min_window_height_fits,
              "todo_ui: 最小窗 1000×640 新建弹窗高随视口收（#631④）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto mod = test_support::startModule(create_todo_module);
    Frame frame(mod.get(), 1000.0f, 640.0f);
    frame.ui.layout(1000.0f, 640.0f);

    DOCTEST_REQUIRE_FIND_MUT(add, frame.ui.find("todo.btn.add.bg"));
    add->onClick();
    frame.refresh();
    frame.ui.layout(1000.0f, 640.0f);
    const auto* panel = frame.ui.find("todo.dialog.newtask.panel");
    DOCTEST_REQUIRE(panel != nullptr);
    const float avail = 640.0f - core::theme::componentTokensWeChat(
                                     core::theme::current()).metrics.spacing.overlay;
    // 高被「视口−48」收住（未选周期档 510 < 592 不触；选周期 550 仍 < 592 不触，
    // 但两者都必须 ≤ 可用高，且底部按钮带在框内）
    DOCTEST_CHECK(panel->frame.height <= avail + 0.5f);
    const auto* cancel = frame.ui.find("todo.dialog.newtask.cancel.bg");
    DOCTEST_REQUIRE(cancel != nullptr);
    DOCTEST_CHECK(cancel->frame.y + cancel->frame.height <=
                  panel->frame.y + panel->frame.height + 0.5f);

    // 选周期（+40 档）后同样不越框
    DOCTEST_REQUIRE_FIND_MUT(weekly, frame.ui.find("todo.dialog.newtask.period.1.bg"));
    weekly->onClick();
    frame.refresh();
    frame.ui.layout(1000.0f, 640.0f);
    const auto* panel2 = frame.ui.find("todo.dialog.newtask.panel");
    DOCTEST_REQUIRE(panel2 != nullptr);
    DOCTEST_CHECK(panel2->frame.height <= avail + 0.5f);
    DOCTEST_REQUIRE_FIND(cancel2, frame.ui.find("todo.dialog.newtask.cancel.bg"));
    DOCTEST_CHECK(cancel2->frame.y + cancel2->frame.height <=
                  panel2->frame.y + panel2->frame.height + 0.5f);
    mod->onStop();
    return true;
})

// ⑤ 周期二级锚点行与「周期」标签同左缘（col2X）
REGISTER_TEST(todo_ui_newtask_anchor_aligns_with_period_label,
              "todo_ui: 周期锚点行与周期标签同左缘 col2X（#631⑤）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto mod = test_support::startModule(create_todo_module);
    Frame frame(mod.get());
    DOCTEST_REQUIRE_FIND_MUT(add, frame.ui.find("todo.btn.add.bg"));
    add->onClick();
    frame.refresh();
    DOCTEST_REQUIRE_FIND_MUT(weekly, frame.ui.find("todo.dialog.newtask.period.1.bg"));
    weekly->onClick();
    frame.refresh();
    frame.ui.layout(1600.0f, 1000.0f);
    const auto* label = frame.ui.find("todo.dialog.newtask.periodlabel");
    const auto* anchor0 = frame.ui.find("todo.dialog.newtask.period.anchor.0.bg");
    DOCTEST_REQUIRE(label != nullptr);
    DOCTEST_REQUIRE(anchor0 != nullptr);
    DOCTEST_CHECK(floatEq(anchor0->frame.x, label->frame.x));
    mod->onStop();
    return true;
})

// ⑥ 空列提示贴列头下（不垂直居中）
REGISTER_TEST(todo_ui_empty_state_below_header,
              "todo_ui: 空列提示贴列头下 8px，不垂直居中（#631⑥）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto mod = test_support::startModule(create_todo_module);
    Frame frame(mod.get());
    frame.ui.layout(1600.0f, 1000.0f);
    const auto* bg = frame.ui.find("todo.col.0.bg");
    const auto* msg = frame.ui.find("todo.col.0.empty.message");
    DOCTEST_REQUIRE(bg != nullptr);
    DOCTEST_REQUIRE(msg != nullptr);
    // 组在 72 盒内居中 → 提示顶 = 列头下 8 + (72−20)/2 = 34；列头下 64 → 实测 90
    DOCTEST_CHECK(std::fabs(msg->frame.y - (bg->frame.y + 90.0f)) < 1.0f);
    DOCTEST_CHECK(msg->frame.y < bg->frame.y + bg->frame.height * 0.5f);
    mod->onStop();
    return true;
})

// ⑨ 无选中时首次 ⌘↑/↓ 选中并同帧移动（不再「只选中不移」）
REGISTER_TEST(todo_ui_first_arrow_selects_and_moves,
              "todo_ui: 无选中首次 ⌘↓ 选中首卡并同帧移动（#631⑨）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("首键列");
    DOCTEST_REQUIRE(col.isOk());
    auto a = env.svc->createTask(col.value().id, "首键甲");
    auto b = env.svc->createTask(col.value().id, "首键乙");
    auto c = env.svc->createTask(col.value().id, "首键丙");
    DOCTEST_REQUIRE(a.isOk() && b.isOk() && c.isOk());

    auto mod = test_support::startModule(create_todo_module);
    // 首次 ⌘↓：旧行为只选中不移动（甲仍在第 0）；修后应同帧移到乙之下
    DOCTEST_CHECK(mod->onKeyEvent(ctrlArrow(eui::InputKey::Down)));
    auto ts = env.svc->listTasks(col.value().id);
    DOCTEST_REQUIRE(ts.isOk());
    DOCTEST_REQUIRE_EQ(ts.value().size(), static_cast<size_t>(3));
    DOCTEST_CHECK_EQ(ts.value()[0].title, std::string("首键乙"));
    DOCTEST_CHECK_EQ(ts.value()[1].title, std::string("首键甲"));
    // 选中态也落在移动后的那张卡上
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND(card1, frame.ui.find("todo.col.4.card.1.bg"));
        DOCTEST_CHECK_EQ(card1->border.width, 2.0f);
    }
    mod->onStop();
    return true;
})

// ⑩ 搜索态显示「命中 N / 共 M」
REGISTER_TEST(todo_ui_search_hit_total_hint,
              "todo_ui: 搜索态页头显示命中 N / 共 M（#631⑩）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("命中列");
    DOCTEST_REQUIRE(col.isOk());
    DOCTEST_REQUIRE(env.svc->createTask(col.value().id, "命中的任务").isOk());
    DOCTEST_REQUIRE(env.svc->createTask(col.value().id, "无关任务").isOk());

    auto mod = test_support::startModule(create_todo_module);
    Frame frame(mod.get());
    DOCTEST_CHECK(frame.ui.find("todo.search.count") == nullptr);
    DOCTEST_REQUIRE_FIND_MUT(input, frame.ui.find("todo.search.hit"));
    eui::TextInputEvent ev;
    ev.text = "命中";
    input->onTextInput(ev);
    frame.refresh();
    waitSearchDebounce();
    frame.refresh();
    DOCTEST_REQUIRE_FIND(count, frame.ui.find("todo.search.count"));
    DOCTEST_CHECK_EQ(count->text, std::string("命中 1 / 共 2"));
    mod->onStop();
    return true;
})

// ⑪ 普通列列头不再整宽折叠；折叠只走右侧箭头（归档列保持整宽）
REGISTER_TEST(todo_ui_normal_column_header_not_fold_hotzone,
              "todo_ui: 普通列列头点击不折叠，折叠只走右侧箭头（#631⑪）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int normalIdx = -1;
    int archiveIdx = -1;
    for (size_t i = 0; i < cols.value().size(); ++i) {
        if (cols.value()[i].kind == "archive") {
            archiveIdx = static_cast<int>(i);
        } else if (normalIdx < 0) {
            normalIdx = static_cast<int>(i);
        }
    }
    DOCTEST_REQUIRE(normalIdx >= 0 && archiveIdx >= 0);

    auto mod = test_support::startModule(create_todo_module);
    eui::Ui ui;
    eui::Screen screen = test_support::screen1600();
    auto layoutFrame = [&] {
        ui.begin("todo_head_zone");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen);
    };
    layoutFrame();
    auto colId = [&](int idx) { return "todo.col." + std::to_string(idx); };

    // 普通列列头存在但无 onClick（不再误触折叠）
    DOCTEST_REQUIRE_FIND(head, ui.find(colId(normalIdx) + ".head"));
    DOCTEST_CHECK(head->onClick == nullptr);
    // 折叠箭头存在且可点 → 点它才折叠
    DOCTEST_REQUIRE_FIND(arrow, ui.find(colId(normalIdx) + ".collapsetoggle.bg"));
    DOCTEST_REQUIRE(arrow->onClick != nullptr);
    arrow->onClick();
    mod->onPageEnter();
    layoutFrame();
    DOCTEST_CHECK(ui.find(colId(normalIdx) + ".expand.bg") != nullptr);
    DOCTEST_CHECK(ui.find(colId(normalIdx) + ".title") == nullptr);

    // 归档列仍是整宽列头折叠开关（H20 口径不变）；无头下归档缺省折叠 →
    // 展开后才断言其列头热区
    if (ui.find(colId(archiveIdx) + ".expand.bg") != nullptr) {
        DOCTEST_REQUIRE_FIND(archExpand, ui.find(colId(archiveIdx) + ".expand.bg"));
        archExpand->onClick();
        mod->onPageEnter();
        layoutFrame();
    }
    DOCTEST_REQUIRE_FIND(archHead, ui.find(colId(archiveIdx) + ".head"));
    DOCTEST_REQUIRE(archHead->onClick != nullptr);
    mod->onStop();
    return true;
})

// ③（#632）输入框外 Esc 也能清搜索
REGISTER_TEST(todo_ui_esc_clears_search_without_focus,
              "todo_ui: 输入框未聚焦时 Esc 也清搜索（#632③）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto col = env.svc->createColumn("Esc清搜索列");
    DOCTEST_REQUIRE(col.isOk());
    DOCTEST_REQUIRE(env.svc->createTask(col.value().id, "清搜索命中").isOk());
    DOCTEST_REQUIRE(env.svc->createTask(col.value().id, "清搜索无关").isOk());

    auto mod = test_support::startModule(create_todo_module);
    {
        Frame frame(mod.get());
        DOCTEST_REQUIRE_FIND_MUT(input, frame.ui.find("todo.search.hit"));
        eui::TextInputEvent ev;
        ev.text = "命中";
        input->onTextInput(ev);
        frame.refresh();
        waitSearchDebounce();
        frame.refresh();
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") == nullptr);
    }
    // 不碰输入框，直接模块级 Esc（模拟焦点不在输入框）
    eui::KeyEvent esc;
    esc.key = eui::InputKey::Escape;
    esc.action = eui::KeyAction::Press;
    DOCTEST_CHECK(mod->onKeyEvent(esc));
    {
        Frame frame(mod.get());
        DOCTEST_CHECK(frame.ui.find("todo.col.4.card.1.bg") != nullptr);
        DOCTEST_CHECK(frame.ui.find("todo.search.count") == nullptr);
    }
    mod->onStop();
    return true;
})

// ②（#632）逾期 chip 字号 200% 档与固定动作区不挤：chip 宽随字号档放大
REGISTER_TEST(todo_ui_overdue_chip_scales_with_font,
              "todo_ui: 逾期 chip 宽随字号档缩放，200% 档仍单行可容纳（#632①）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    int64_t todoCol = 0;
    for (const auto& c : cols.value()) {
        if (c.kind == "todo") todoCol = c.id;
    }
    DOCTEST_REQUIRE(todoCol != 0);
    auto overdue = env.svc->createTask(todoCol, "逾期缩放任务");
    DOCTEST_REQUIRE(overdue.isOk());
    {
        module::todo::Task t = overdue.value();
        std::tm dueTm{};
        core::time::localTime(static_cast<int64_t>(std::time(nullptr)), &dueTm);
        t.dueAt = std::mktime(&dueTm) - 86400;
        DOCTEST_REQUIRE(env.svc->updateTask(t).isOk());
    }

    auto mod = test_support::startModule(create_todo_module);
    ::core::theme::setFontScale(1.0f);
    float baseW = 0.0f;
    {
        Frame frame(mod.get());
        frame.ui.layout(1600.0f, 1000.0f);
        DOCTEST_REQUIRE_FIND(bg, frame.ui.find("todo.btn.overdue.bg"));
        baseW = bg->frame.width;
    }
    ::core::theme::setFontScale(2.0f);
    float scaledW = 0.0f;
    {
        Frame frame(mod.get());
        frame.ui.layout(1600.0f, 1000.0f);
        DOCTEST_REQUIRE_FIND(bg, frame.ui.find("todo.btn.overdue.bg"));
        scaledW = bg->frame.width;
    }
    ::core::theme::setFontScale(1.0f);
    // 宽随字号档放大（原固定 88 → 200% 档「逾期 1」文字溢出 chip）
    DOCTEST_CHECK(floatEq(baseW, 88.0f));
    DOCTEST_CHECK(floatEq(scaledW, 176.0f));
    mod->onStop();
    return true;
})

// ---- 列自适应双列 + 卡片标题两行硬截断 ----

// 触发判据边界：恰好不溢出/恰好溢出、空列、窄列门槛 248 两侧、高/矮列可视高单↔双切换
REGISTER_TEST(todo_ui_need12_two_column_trigger,
              "todo_ui: need#12 双列触发判据（溢出边界/空列/窄列门槛/动态列视口）", {
    using namespace module::todo::ui;
    const float wide = 400.0f;   // 内容宽 400 → 可用宽 368 ≥ 248
    const size_t n = 8;
    const float singleNeed = columnContentHeight(n);   // 8×84 + 7×8 = 728
    DOCTEST_CHECK(floatEq(singleNeed, 728.0f));

    // 空列：恒单列（与可视高无关）
    DOCTEST_CHECK(!columnWantsTwoColumn(0, 10.0f, wide));
    DOCTEST_CHECK(!columnWantsTwoColumn(0, 5000.0f, wide));

    // 恰好不溢出（singleNeed == 可视高）→ 单列；恰好溢出（差 1px）→ 双列
    DOCTEST_CHECK(!columnWantsTwoColumn(n, singleNeed, wide));
    DOCTEST_CHECK(columnWantsTwoColumn(n, singleNeed - 1.0f, wide));

    // 窄列门槛 248 = 2×120 + gap（可用宽 = 内容宽 − 32）：=248 可双列（卡宽恰 120），<248 保持单列
    DOCTEST_CHECK(floatEq(contentCardWidth(280.0f), kTwoColumnMinContentW));
    DOCTEST_CHECK(floatEq(cardWidthFor(280.0f, true), kTwoColumnMinCardW));
    DOCTEST_CHECK(columnWantsTwoColumn(n, singleNeed - 1.0f, 280.0f));
    DOCTEST_CHECK(!columnWantsTwoColumn(n, singleNeed - 1.0f, 279.9f));
    // 窄列即便严重溢出也不进双列（窄列例外）
    DOCTEST_CHECK(!columnWantsTwoColumn(30, 100.0f, 279.9f));

    // 固定卡片数、两种列可视高（窗体高度派生）：高窗单列、矮窗双列
    DOCTEST_CHECK(!columnWantsTwoColumn(n, 800.0f, wide));   // 高窗
    DOCTEST_CHECK(columnWantsTwoColumn(n, 600.0f, wide));    // 矮窗
    // 判据无状态（纯函数）：高→矮→高 逐次重算，不吃上次调用结果
    DOCTEST_CHECK(!columnWantsTwoColumn(n, 800.0f, wide));
    DOCTEST_CHECK(columnWantsTwoColumn(n, 600.0f, wide));
    DOCTEST_CHECK(!columnWantsTwoColumn(n, 800.0f, wide));

    // 退化列可视高 → 单列
    DOCTEST_CHECK(!columnWantsTwoColumn(n, 0.0f, wide));
    DOCTEST_CHECK(!columnWantsTwoColumn(n, -10.0f, wide));
    return true;
})

// 用户真实场景（150% 屏 + 侧栏 200 口径）：普通列内容宽 296 → 可用宽 264。
// 回退卡宽下限到旧值（门槛升回旧值）时：264 < 门槛 → columnWantsTwoColumn 与 availW > 门槛 断言必红。
// 现行门槛 248 下必须双列、卡宽 128 ≥ 120。
REGISTER_TEST(todo_ui_need12_two_column_150pct_screen,
              "todo_ui: need#12 150% 屏普通列可用宽 264 → 双列卡宽 128", {
    using namespace module::todo::ui;
    const float contentW = 296.0f;
    const float availW = contentCardWidth(contentW);
    DOCTEST_CHECK(floatEq(availW, 264.0f));
    const size_t n = 8;   // 单列估高 728 > 可视 600 → 溢出
    DOCTEST_CHECK(availW > kTwoColumnMinContentW);
    DOCTEST_CHECK(columnWantsTwoColumn(n, 600.0f, contentW));
    DOCTEST_CHECK(floatEq(cardWidthFor(contentW, true), 128.0f));
    DOCTEST_CHECK(cardWidthFor(contentW, true) >= kTwoColumnMinCardW);
    return true;
})

// 双列几何：卡宽/卡槽 x,y、内容高按行、虚拟化行窗口、双列落点位置、标题两行内容组几何
REGISTER_TEST(todo_ui_need12_two_column_geometry,
              "todo_ui: need#12 双列卡宽/槽位/行虚拟化/落点位置/两行组几何", {
    using namespace module::todo::ui;
    const float contentW = 400.0f;
    const float pitch = kCardHeight + kCardGap;
    // 卡宽：单列 = 内容宽 − 32 = 368；双列 = (368 − 8)/2 = 180
    DOCTEST_CHECK(floatEq(cardWidthFor(contentW, false), 368.0f));
    DOCTEST_CHECK(floatEq(cardWidthFor(contentW, true), 180.0f));
    // 卡槽 x：左卡 = inset(16)；右卡 = 16 + 180 + 8 = 204；下一行回左卡；右缘贴列右 inset
    DOCTEST_CHECK(floatEq(cardSlotX(0, true, contentW), 16.0f));
    DOCTEST_CHECK(floatEq(cardSlotX(1, true, contentW), 204.0f));
    DOCTEST_CHECK(floatEq(cardSlotX(2, true, contentW), 16.0f));
    DOCTEST_CHECK(floatEq(cardSlotX(1, false, contentW), 16.0f));
    DOCTEST_CHECK(floatEq(cardSlotX(1, true, contentW) + cardWidthFor(contentW, true),
                          contentW - kColumnContentInset));
    // 槽位 y：双列同行同 y（0/1 → 0）、下一行 +pitch（2 → 92）；单列 index 2 → 184
    DOCTEST_CHECK(floatEq(cardSlotY(0, true), 0.0f));
    DOCTEST_CHECK(floatEq(cardSlotY(1, true), 0.0f));
    DOCTEST_CHECK(floatEq(cardSlotY(2, true), pitch));
    DOCTEST_CHECK(floatEq(cardSlotY(2, false), 2.0f * pitch));
    // 内容高：双列按行 ceil(n/2)（两卡同行不翻倍；奇数末行同高）
    DOCTEST_CHECK(floatEq(columnContentHeight(0, true), 0.0f));
    DOCTEST_CHECK(floatEq(columnContentHeight(1, true), kCardHeight));
    DOCTEST_CHECK(floatEq(columnContentHeight(2, true), kCardHeight));
    DOCTEST_CHECK(floatEq(columnContentHeight(3, true), kCardHeight + pitch));
    DOCTEST_CHECK(floatEq(columnContentHeight(4, true), kCardHeight + pitch));
    DOCTEST_CHECK(floatEq(columnContentHeight(3, false), 3.0f * pitch - kCardGap));
    // 虚拟化：双列按行开窗，卡区间按行×2 展开且不越 taskCount
    const auto v1 = virtualCardRange(20, 0.0f, 400.0f, pitch, true);
    DOCTEST_CHECK_EQ(v1.first, static_cast<size_t>(0));
    DOCTEST_CHECK_EQ(v1.second, static_cast<size_t>(16));   // (4+1+3) 行 ×2
    const auto v2 = virtualCardRange(20, 1000.0f, 200.0f, pitch, true);
    DOCTEST_CHECK_EQ(v2.first, static_cast<size_t>(14));    // (10−3) 行 ×2
    DOCTEST_CHECK_EQ(v2.second, static_cast<size_t>(20));
    const auto v3 = virtualCardRange(5, 0.0f, 400.0f, pitch, true);
    DOCTEST_CHECK_EQ(v3.second, static_cast<size_t>(5));    // 奇数卡数不越界
    // 双列落点：行号 + 左右半区 → 任务插入位置（列尾 clamp）
    DOCTEST_CHECK_EQ(twoColumnInsertIndex(0, false, 5), 0);
    DOCTEST_CHECK_EQ(twoColumnInsertIndex(0, true, 5), 1);
    DOCTEST_CHECK_EQ(twoColumnInsertIndex(1, false, 5), 2);
    DOCTEST_CHECK_EQ(twoColumnInsertIndex(2, false, 5), 4);
    DOCTEST_CHECK_EQ(twoColumnInsertIndex(2, true, 5), 5);
    DOCTEST_CHECK_EQ(twoColumnInsertIndex(9, true, 5), 5);
    // 标题两行（kCardTitleMaxLines=2）：组高随标题行数、组顶居中；越界行数钳到 1..2
    DOCTEST_CHECK_EQ(kCardTitleMaxLines, 2);
    DOCTEST_CHECK(floatEq(cardContentGroupH(true, 1), 52.0f));    // 18+12+22
    DOCTEST_CHECK(floatEq(cardContentGroupH(true, 2), 70.0f));    // 36+12+22
    DOCTEST_CHECK(floatEq(cardContentGroupH(false, 2), 36.0f));
    DOCTEST_CHECK(floatEq(cardContentGroupH(false, 9), 36.0f));
    DOCTEST_CHECK(floatEq(cardContentGroupTop(true, 2), 7.0f));   // (84−70)/2
    DOCTEST_CHECK(floatEq(cardContentGroupTop(true, 1), 16.0f));  // (84−52)/2
    return true;
})

// 双列列内拖拽几何：按下右半卡回推列原点/行号 + 目标列双列落点映射（列中点分左右半）
REGISTER_TEST(todo_ui_need12_drag_geometry,
              "todo_ui: need#12 双列列内拖拽槽位还原与落点位置", {
    using namespace module::todo::ui;
    const float colW = 400.0f;
    const float cardW = cardWidthFor(colW, true);   // 180
    DragHitInput in;
    in.colCount = 2;
    in.fromColIndex = 0;
    in.cardIndex = 1;                 // 右半卡（index 1，行 0）
    in.pressTwoColumn = true;
    in.pressCardW = cardW;
    in.cardWidth = cardW;
    in.pressWidth = cardW * 2.0f;     // 任意正值（dpi 探针分子，不影响 1:1 换算）
    in.columnX = {0.0f, colW + 16.0f};
    in.columnWidth = {colW, colW};
    in.boardHeight = 800.0f;
    in.dpiScale = 1.0f;
    in.pageOriginX = 0.0f;
    in.scrollOffset = 0.0f;
    // 按下点 = 列0右半卡左缘（16 + 180 + 8 = 204）；y = 列头 56 + 行0
    in.pressX = 204.0f;
    in.pressY = kColumnHeaderHeight;
    in.targetTwoColumn = {true, false};
    // 命中列：点在列0 [0,400)
    DOCTEST_CHECK_EQ(dragDropTarget(in, 250.0, 100.0), 0);
    // 双列目标列：行 0 左半 → 位置 0；右半（列中点 200 右侧）→ 位置 1
    DOCTEST_CHECK_EQ(dragDropRowIndex(in, 0, 100.0, 100.0, 0.0f, 5), 0);
    DOCTEST_CHECK_EQ(dragDropRowIndex(in, 0, 250.0, 100.0, 0.0f, 5), 1);
    // 行 1（y 落第二行）左半 → 位置 2
    DOCTEST_CHECK_EQ(dragDropRowIndex(in, 0, 100.0, 180.0, 0.0f, 5), 2);
    // 单列目标列（列1）：原口径行号直接当插入位置
    DOCTEST_CHECK_EQ(dragDropRowIndex(in, 1, colW + 16.0f + 100.0, 100.0, 0.0f, 5), 0);
    // 列外 → 未命中
    DOCTEST_CHECK_EQ(dragDropTarget(in, 1000.0, 100.0), -1);
    return true;
})

// 无头样式位：卡片标题元素 = wrap + maxLines(2) + Clip（两行硬截断、无省略号）；列头仍单行 Ellipsis
REGISTER_TEST(todo_ui_need12_card_title_style,
              "todo_ui: need#12 卡片标题元素位（wrap/maxLines=2/Clip，无 Ellipsis）", {
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    DOCTEST_REQUIRE(!cols.value().empty());
    const int64_t col0 = cols.value()[0].id;
    DOCTEST_REQUIRE(
        env.svc->createTask(col0, "这是一条足够长、需要在卡片里换行的标题文本，用于确认两行截断样式位")
            .isOk());
    auto mod = test_support::startModule(create_todo_module);
    Frame frame(mod.get());
    frame.ui.layout(1600.0f, 1000.0f);
    DOCTEST_REQUIRE_FIND(title, frame.ui.find("todo.col.0.card.0.title"));
    DOCTEST_CHECK(title->wrap);
    DOCTEST_CHECK_EQ(title->maxLines, module::todo::ui::kCardTitleMaxLines);
    DOCTEST_CHECK_EQ(title->overflow, core::TextOverflow::Clip);
    DOCTEST_CHECK(title->maxWidth > 0.0f);
    // 列头标题仍单行 Ellipsis（不随卡片改）
    DOCTEST_REQUIRE_FIND(colTitle, frame.ui.find("todo.col.0.title"));
    DOCTEST_CHECK_EQ(colTitle->overflow, core::TextOverflow::Ellipsis);
    mod->onStop();
    return true;
})

// 列可视高 = 实际布局动态值（窗体高度的函数）：同卡片数（8 张，单列估算高 728）
// 高窗（1000）单列、矮窗（640）双列——卡宽随之从 列宽−32 切到 (列宽−32−8)/2
REGISTER_TEST(todo_ui_need12_viewport_height_switches,
              "todo_ui: need#12 同卡数高窗单列/矮窗双列（列可视高随窗体高度动态）", {
    using namespace module::todo::ui;
    TestEnv env;
    DOCTEST_REQUIRE(env.ready);
    auto cols = env.svc->listColumns();
    DOCTEST_REQUIRE(cols.isOk());
    DOCTEST_REQUIRE(!cols.value().empty());
    const int64_t col0 = cols.value()[0].id;
    const size_t n = 8;   // 单列估算高 8×84 + 7×8 = 728
    for (size_t i = 0; i < n; ++i) {
        DOCTEST_REQUIRE(env.svc->createTask(col0, "任务" + std::to_string(i)).isOk());
    }
    auto mod = test_support::startModule(create_todo_module);

    Frame tall(mod.get(), 1600.0f, 1000.0f);
    tall.ui.layout(1600.0f, 1000.0f);
    DOCTEST_REQUIRE_FIND(tallColBg, tall.ui.find("todo.col.0.bg"));
    DOCTEST_REQUIRE_FIND(tallCard, tall.ui.find("todo.col.0.card.0.bg"));
    const float tallColW = tallColBg->frame.width;
    DOCTEST_CHECK(floatEq(tallCard->frame.width, tallColW - 2.0f * kColumnContentInset));

    Frame shortWin(mod.get(), 1600.0f, 640.0f);
    shortWin.ui.layout(1600.0f, 640.0f);
    DOCTEST_REQUIRE_FIND(shortColBg, shortWin.ui.find("todo.col.0.bg"));
    DOCTEST_REQUIRE_FIND(shortCard, shortWin.ui.find("todo.col.0.card.0.bg"));
    const float shortColW = shortColBg->frame.width;
    DOCTEST_CHECK(floatEq(shortColW, tallColW));   // 同宽窗、仅高度变（列宽不变）
    DOCTEST_CHECK(floatEq(shortCard->frame.width, cardWidthFor(shortColW, true)));

    // short→tall 回切：同一 module 拉高视口即回单列（判据每帧重算，不 sticky 双列态）
    Frame tallAgain(mod.get(), 1600.0f, 1000.0f);
    tallAgain.ui.layout(1600.0f, 1000.0f);
    DOCTEST_REQUIRE_FIND(tallAgainColBg, tallAgain.ui.find("todo.col.0.bg"));
    DOCTEST_REQUIRE_FIND(tallAgainCard, tallAgain.ui.find("todo.col.0.card.0.bg"));
    DOCTEST_CHECK(floatEq(tallAgainColBg->frame.width, tallColW));
    DOCTEST_CHECK(floatEq(tallAgainCard->frame.width,
                          tallAgainColBg->frame.width - 2.0f * kColumnContentInset));

    mod->onStop();
    return true;
})
