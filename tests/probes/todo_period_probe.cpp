// todo_period_probe.cpp — need557 周期待办 UI 探针
//
// 场景：
//   S1 板卡徽标：种子每周/每月任务 → 周期 chip「每周」「每月」在场（几何 + 文案）
//   S2 截止 chip 带周几：due chip 文案含「周」（12-05 周六 口径）
//   S3 新建表单：周期三选在场 → 点「每周」→ 打开 datepicker 确认 → due segment
//     文案含「周」（选中即显示周几）→ 填标题创建 → 板上新卡带「每周」chip
//
// 运行：todo_period_probe.exe [--screenshot <路径>] [--size WxH]
// 无参 = 纯断言门禁（ctest -L probe 跑的就是这条）。
#include "probes/probe_harness.h"
#include <eui/detail/dsl_app_impl.h>
#include "test_support.h"
#include "core/event_bus.h"
#include "core/module_interface.h"
#include "module_todo/todo_service.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const DslAppConfig config =
        DslAppConfig{}.title("devdesk_todo_period_probe");
    return config;
}
void compose(eui::Ui&, const eui::Screen&) {}
}  // namespace app
extern "C" ::core::Module* create_todo_module();
int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    if (!probe::initializeWindowBackend()) return 1;
    auto window = probe::makeWindow("todo_period_probe", args.windowW, args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        return 2;
    }
    // ---- Seed DB（与 todo_drag_probe 同构）----
    test_support::TestDb tdb("todoperiod_", "probe");
    test_support::ScopedAppDatabase scopedDb(tdb.handle());
    module::todo::TodoService svc(tdb.handle());
    (void)tdb.handle().exec("DELETE FROM todo_tasks");
    int64_t col0Id = 0;
    {
        auto cols = svc.listColumns();
        if (cols.isFail()) {
            std::cerr << "todo_period_probe: 读取固定列失败\n";
            probe::terminateWindowBackend();
            return 3;
        }
        for (const auto& c : cols.value()) {
            if (c.kind == "todo") col0Id = c.id;
        }
        if (col0Id == 0) {
            std::cerr << "todo_period_probe: 缺 kind='todo' 列\n";
            probe::terminateWindowBackend();
            return 3;
        }
    }
    // 本地日历日 epoch（正午归一，与 ymdToEpoch 同口径）
    auto epochOf = [](int y, int m, int d) -> int64_t {
        std::tm tmv{};
        tmv.tm_year = y - 1900;
        tmv.tm_mon = m - 1;
        tmv.tm_mday = d;
        tmv.tm_hour = 12;
        tmv.tm_isdst = -1;
        return static_cast<int64_t>(std::mktime(&tmv)) - 12 * 3600;
    };
    module::todo::NewTaskAttributes a1;
    a1.dueAt = epochOf(2026, 12, 5);
    a1.period = module::todo::Period::Weekly;
    auto tA = svc.createTask(col0Id, "每周卡", a1);
    module::todo::NewTaskAttributes a2;
    a2.period = module::todo::Period::Monthly;
    auto tB = svc.createTask(col0Id, "每月卡", a2);
    if (tA.isFail() || tB.isFail()) {
        std::cerr << "todo_period_probe: seed tasks failed\n";
        probe::terminateWindowBackend();
        return 3;
    }
    // ---- Start module ----
    std::unique_ptr<::core::Module> mod(create_todo_module());
    mod->onStart();
    core::dsl::Runtime runtime;
    runtime.initialize(window);
    const float w = static_cast<float>(args.windowW);
    const float h = static_cast<float>(args.windowH);
    bool passed = true;
    core::dsl::Ui* ui = nullptr;
    auto composeFrame = [&]() {
        probe::composeModuleFrame(
            runtime, window, "todo", w, h,
            [&](eui::Ui& u, const eui::Screen& screen) {
                ui = &u;
                mod->compose(u, screen);
            });
    };
    auto findEl =
        [&](const std::string& id) -> const core::dsl::Element* {
        return ui != nullptr ? ui->find(id) : nullptr;
    };
    auto center = [](const core::dsl::Element& el) {
        return std::make_pair(el.frame.x + el.frame.width * 0.5f,
                              el.frame.y + el.frame.height * 0.5f);
    };
    // 点击元素中心（事件驱动落地）+ 泵帧
    auto clickEl = [&](const std::string& id) {
        const auto* el = findEl(id);
        if (el == nullptr) return false;
        auto [x, y] = center(*el);
        probe::click(window, runtime, static_cast<double>(x),
                     static_cast<double>(y));
        return true;
    };
    // 稳帧（弹层打开过渡 400ms 内逐帧插值）
    auto pump = [&](int ms) {
        for (int i = 0; i < ms / 8; ++i) {
            composeFrame();
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
    };
    composeFrame();
    composeFrame();  // scrollView 子元素次帧齐全

    // ---- S1/S2: 板卡周期徽标 + 截止 chip 周几 ----
    {
        const auto* p0t = findEl("todo.col.0.card.0.period.text");
        const auto* p1t = findEl("todo.col.0.card.1.period.text");
        const bool badgeOk =
            p0t != nullptr && p1t != nullptr && p0t->text == "每周" &&
            p1t->text == "每月";
        const auto* dueA = findEl("todo.col.0.card.0.due.text");
        const bool weekdayOk =
            dueA != nullptr && dueA->text.find("周") != std::string::npos;
        if (badgeOk && weekdayOk) {
            std::cout << "S1/S2 PASS: 周期徽标（每周/每月）与截止周几在场"
                      << "（due=\"" << dueA->text << "\"）\n";
        } else {
            std::cerr << "S1/S2 FAIL: badge=" << badgeOk
                      << " weekday=" << weekdayOk
                      << " p0=" << (p0t ? p0t->text : "<缺>")
                      << " p1=" << (p1t ? p1t->text : "<缺>")
                      << " due=" << (dueA ? dueA->text : "<缺>") << "\n";
            passed = false;
        }
    }
    // ---- S3: 新建表单 datepicker 星期 + 周期互斥 + 二级锚点 + 创建落库（need558）----
    {
        if (!clickEl("todo.btn.add")) {
            std::cerr << "S3 FAIL: 新建按钮缺失\n";
            passed = false;
        } else {
            pump(60);
            bool segOk = true;
            for (int i = 0; i < 3; ++i) {
                if (findEl("todo.dialog.newtask.period." + std::to_string(i) +
                           ".bg") == nullptr) {
                    segOk = false;
                }
            }
            if (!segOk) {
                std::cerr << "S3 FAIL: 周期三选缺失\n";
                passed = false;
            } else {
                // S3a: datepicker 标题带选中日期星期（未选周期时截止控件可用）
                if (!clickEl("todo.dialog.newtask.due.2.bg")) {
                    std::cerr << "S3 FAIL: 点不到「选择…」\n";
                    passed = false;
                } else {
                    pump(60);
                    bool wdOk = false;
                    const auto* title =
                        findEl("todo.datepicker.title");
                    if (title != nullptr &&
                        title->text.find("周") != std::string::npos) {
                        wdOk = true;
                    }
                    if (!wdOk) {
                        std::cerr << "S3 FAIL: datepicker 标题未显示星期\n";
                        passed = false;
                    } else {
                        std::cout << "S3a PASS: datepicker 标题带星期（"
                                  << title->text << "）\n";
                    }
                    // 关 datepicker（确定不动滚轮 = 兜底今天）
                    if (const auto* done =
                            findEl("todo.datepicker.done.bg")) {
                        auto [x, y] = center(*done);
                        probe::click(window, runtime,
                                     static_cast<double>(x),
                                     static_cast<double>(y));
                        pump(60);
                    }
                }
                // S3b: 选「每周」→ 二级锚点行（周一..周日）+ 截止互斥禁用
                if (!clickEl("todo.dialog.newtask.period.1.bg")) {
                    std::cerr << "S3 FAIL: 点不到周期「每周」\n";
                    passed = false;
                } else {
                    composeFrame();
                    bool anchorOk = true;
                    for (int i = 0; i < 7; ++i) {
                        const auto* op = findEl(
                            "todo.dialog.newtask.period.anchor." +
                            std::to_string(i) + ".bg");
                        if (op == nullptr) anchorOk = false;
                    }
                    // 互斥：选周期后截止段禁用（点「今天」不落 due——无 onClick）
                    const auto* due0 = findEl("todo.dialog.newtask.due.0.bg");
                    const bool dueDisabled =
                        due0 != nullptr && due0->onClick == nullptr;
                    if (!anchorOk || !dueDisabled) {
                        std::cerr << "S3 FAIL: 锚点行=" << anchorOk
                                  << " 截止禁用=" << dueDisabled << "\n";
                        passed = false;
                    } else {
                        std::cout << "S3b PASS: 选周期 → 周一..周日锚点行在场 + "
                                     "截止互斥禁用\n";
                    }
                    // 点「周三」（ISO 3 → 下标 2）
                    if (!clickEl(
                            "todo.dialog.newtask.period.anchor.2.bg")) {
                        std::cerr << "S3 FAIL: 点不到「周三」锚点\n";
                        passed = false;
                    } else {
                        composeFrame();
                        const auto* wd3 = findEl(
                            "todo.dialog.newtask.period.anchor.2.text.normal");
                        const bool wd3On =
                            wd3 != nullptr && wd3->text == "周三";
                        if (!wd3On) {
                            std::cerr << "S3 FAIL: 锚点「周三」文案缺失\n";
                            passed = false;
                        } else {
                            std::cout << "S3c PASS: 锚点槽「周三」选中（"
                                      << wd3->text << "）\n";
                        }
                    }
                    // 标题 + 创建（走真实表单提交链 → 周期 + anchor 落库）
                    if (const auto* input =
                            findEl("todo.dialog.newtask.input")) {
                        auto [x, y] = center(*input);
                        probe::click(window, runtime, static_cast<double>(x),
                                     static_cast<double>(y));
                        probe::queueText(window, runtime, "周期创建探针");
                        pump(40);
                    }
                    if (!clickEl("todo.dialog.newtask.confirm.bg")) {
                        std::cerr << "S3 FAIL: 点不到「创建」\n";
                        passed = false;
                    } else {
                        pump(120);  // 创建 → reloadAll → 弹窗关闭
                        bool createdOk = false;
                        for (int i = 0; i < 8; ++i) {
                            const auto* p = findEl(
                                "todo.col.0.card." + std::to_string(i) +
                                ".period.text");
                            if (p != nullptr && p->text == "每周") {
                                createdOk = true;
                                break;
                            }
                        }
                        if (createdOk) {
                            std::cout << "S3 PASS: 表单创建周期任务 → 板上出现「每周」徽标\n";
                        } else {
                            std::cerr << "S3 FAIL: 创建后板上无「每周」徽标\n";
                            passed = false;
                        }
                    }
                }
            }
        }
    }
    mod->onStop();
    probe::terminateWindowBackend();
    if (!passed) return 4;
    std::cout << "todo_period_probe: ALL PASSED\n";
    return 0;
}