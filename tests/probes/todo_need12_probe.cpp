// todo_need12_probe.cpp — Todo 卡片自适应双列 + 标题两行硬截断几何探针
//
// 真窗口 + 真数据裁剪下断言（设计权威 docs/mockups/todo-double-column-demo.html）：
//   N1: 双列列卡宽 = (列宽 − 2×16 − 8)/2；同排两卡同 y、x 差 = 卡宽 + 8；贴列双侧 inset
//   N2: 混合态逐列独立：20 卡列双列，2 卡/1 卡列仍单列（同帧、互不影响）
//   N3: 标题最多 2 行：长标题元素高 = 2×lineH（36）、wrap + maxLines=2 + Clip（无省略号）；
//       对照不限行的同一文本测量高 ≥3 行（证明截断真的生效）
//
// 运行：todo_need12_probe [--size WxH]（列可用宽不足 248 时自动抬宽到 1400 保底）
#include "probes/probe_harness.h"
#include <eui/detail/dsl_app_impl.h>
#include "test_support.h"

#include "core/module_interface.h"
#include "core/render/text.h"
#include "core/theme.h"
#include "module_todo/todo_service.h"
#include "module_todo/todo_ui_logic.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const DslAppConfig config =
        DslAppConfig{}.title("devdesk_todo_need12_probe");
    return config;
}
void compose(eui::Ui&, const eui::Screen&) {}
}  // namespace app

extern "C" ::core::Module* create_todo_module();

namespace {

bool nearlyEq(float a, float b, float eps = 0.75f) {
    return std::fabs(a - b) <= eps;
}

const char* kLongTitle =
    "卡片标题过长时要换行显示最多两行超出直接截取不显示省略号";

}  // namespace

int main(int argc, char* argv[]) {
    const auto args = probe::parseProbeArgs(argc, argv);
    // 列可用宽 ≥ 248（2×120+gap）是双列前提：按 1400 逻辑宽保底（更小窗口普通列会落进窄列例外）
    const int winW = std::max(args.windowW, 1400);
    const int winH = args.windowH;

    if (!probe::initializeWindowBackend()) return 1;
    auto window = probe::makeWindow("todo_need12_probe", winW, winH);
    if (!window) {
        probe::terminateWindowBackend();
        return 2;
    }

    // ---- Seed：固定四列；col0=20 张（溢→双列），col1=2 张、col2=1 张（未溢→单列）----
    test_support::TestDb tdb("todo12_", "probe");
    test_support::ScopedAppDatabase scopedDb(tdb.handle());
    module::todo::TodoService svc(tdb.handle());
    (void)tdb.handle().exec("DELETE FROM todo_tasks");
    std::vector<int64_t> cols;
    {
        auto list = svc.listColumns();
        if (list.isFail()) {
            std::cerr << "todo_need12_probe: listColumns 失败\n";
            probe::terminateWindowBackend();
            return 3;
        }
        for (const auto& c : list.value()) cols.push_back(c.id);
    }
    if (cols.size() < 3) {
        std::cerr << "todo_need12_probe: 固定列不足\n";
        probe::terminateWindowBackend();
        return 3;
    }
    for (int i = 0; i < 20; ++i) {
        if (svc.createTask(cols[0], kLongTitle).isFail()) {
            std::cerr << "todo_need12_probe: 种子 c0 失败\n";
            probe::terminateWindowBackend();
            return 3;
        }
    }
    for (int i = 0; i < 2; ++i) {
        if (svc.createTask(cols[1], "短标题").isFail()) {
            std::cerr << "todo_need12_probe: 种子 c1 失败\n";
            probe::terminateWindowBackend();
            return 3;
        }
    }
    if (svc.createTask(cols[2], "短标题").isFail()) {
        std::cerr << "todo_need12_probe: 种子 c2 失败\n";
        probe::terminateWindowBackend();
        return 3;
    }

    // ---- Start module + 无头帧泵 ----
    std::unique_ptr<::core::Module> mod(create_todo_module());
    mod->onStart();

    core::dsl::Runtime runtime;
    runtime.initialize(window);

    const float w = static_cast<float>(winW);
    const float h = static_cast<float>(winH);
    bool passed = true;
    core::dsl::Ui* ui = nullptr;
    // composeModuleFrame 的回调签名给 Ui + Screen
    auto frame = [&]() {
        probe::composeModuleFrame(
            runtime, window, "todo", w, h,
            [&](eui::Ui& u, const eui::Screen& screen) {
                ui = &u;
                mod->compose(u, screen);
            });
    };
    auto findEl = [&](const std::string& id) -> const core::dsl::Element* {
        return ui != nullptr ? ui->find(id) : nullptr;
    };
    auto fail = [&](const std::string& msg) {
        std::cerr << "FAIL: " << msg << "\n";
        passed = false;
    };

    frame();
    frame();
    for (int i = 0; i < 24; ++i) probe::pollOnce(window, runtime);
    frame();

    using namespace module::todo::ui;

    // ---- N1: 列0（20 卡）双列几何 ----
    const auto* col0Bg = findEl("todo.col.0.bg");
    const auto* card0 = findEl("todo.col.0.card.0.bg");
    const auto* card1 = findEl("todo.col.0.card.1.bg");
    if (col0Bg == nullptr || card0 == nullptr || card1 == nullptr) {
        fail("列0 双列元素缺失（col.bg / card.0.bg / card.1.bg）");
    } else {
        const float colW = col0Bg->frame.width;
        const float expW = cardWidthFor(colW, true);
        if (colW - 2.0f * kColumnContentInset < kTwoColumnMinContentW) {
            fail("窗口宽不足：列0 可用宽 < 248（探针前提不满足）");
        } else if (!nearlyEq(card0->frame.width, expW) || !nearlyEq(card1->frame.width, expW)) {
            fail("双列卡宽 != (列宽−32−8)/2：card0=" +
                 std::to_string(card0->frame.width) + " card1=" +
                 std::to_string(card1->frame.width) + " exp=" + std::to_string(expW));
        } else if (!nearlyEq(card0->frame.y, card1->frame.y, 0.5f)) {
            fail("双列同排两卡 y 不齐：c0=" + std::to_string(card0->frame.y) +
                 " c1=" + std::to_string(card1->frame.y));
        } else if (!nearlyEq(card1->frame.x - card0->frame.x, expW + kCardGap)) {
            fail("双列卡间距 != 8：dx=" +
                 std::to_string(card1->frame.x - card0->frame.x));
        } else if (!nearlyEq(card0->frame.x - col0Bg->frame.x, kColumnContentInset) ||
                   !nearlyEq(card1->frame.x + expW, col0Bg->frame.x + colW - kColumnContentInset)) {
            fail("双列卡左右缘未贴列 inset：left=" +
                 std::to_string(card0->frame.x - col0Bg->frame.x) +
                 " rightGap=" +
                 std::to_string(col0Bg->frame.x + colW - (card1->frame.x + expW)));
        } else {
            std::cout << "N1 PASS: 双列卡宽=" << expW << " 间距=" << kCardGap
                      << " 列宽=" << colW << "\n";
        }
    }

    // ---- N2: 混合态逐列独立（col1/col2 单列，同帧与 col0 双列并存）----
    {
        const auto* col1Bg = findEl("todo.col.1.bg");
        const auto* col1Card = findEl("todo.col.1.card.0.bg");
        const auto* col2Bg = findEl("todo.col.2.bg");
        const auto* col2Card = findEl("todo.col.2.card.0.bg");
        if (col1Bg == nullptr || col1Card == nullptr || col2Bg == nullptr ||
            col2Card == nullptr) {
            fail("混合态元素缺失（col1/col2 背景或卡）");
        } else {
            const float exp1 = cardWidthFor(col1Bg->frame.width, false);
            const float exp2 = cardWidthFor(col2Bg->frame.width, false);
            const bool col0Two =
                col0Bg != nullptr && card0 != nullptr &&
                nearlyEq(card0->frame.width, cardWidthFor(col0Bg->frame.width, true));
            if (!nearlyEq(col1Card->frame.width, exp1) || !nearlyEq(col2Card->frame.width, exp2)) {
                fail("未溢出列被误切双列：col1 卡宽=" +
                     std::to_string(col1Card->frame.width) + " exp=" +
                     std::to_string(exp1) + " col2 卡宽=" +
                     std::to_string(col2Card->frame.width) + " exp=" +
                     std::to_string(exp2));
            } else if (!col0Two) {
                fail("混合态前提失效：col0 同帧不是双列");
            } else {
                std::cout << "N2 PASS: 逐列独立（col0 双列 / col1、col2 单列卡宽="
                          << col1Card->frame.width << "）\n";
            }
        }
    }

    // ---- N3: 标题两行硬截断（元素高 = 2 行 + wrap/maxLines/Clip；对照不限行 ≥3 行）----
    {
        const auto* title = findEl("todo.col.0.card.0.title");
        const float lineH = kCardTitleLineH;
        if (title == nullptr) {
            fail("标题元素缺失：todo.col.0.card.0.title");
        } else {
            // 同文本同宽测量对照：不限行 ≥3 行、maxLines=2 封顶 2 行
            core::TextStyle style;
            style.text = title->text;
            style.fontSize = core::theme::current().sizes.fontSizeBody;
            style.fontWeight = 600;
            style.lineHeight = lineH;
            style.wrap = true;
            style.maxWidth = title->maxWidth;
            style.overflow = core::TextOverflow::Clip;
            style.maxLines = 0;
            const float fullH = core::TextPrimitive::measureTextSize(style).y;
            style.maxLines = kCardTitleMaxLines;
            const float twoH = core::TextPrimitive::measureTextSize(style).y;
            if (!title->wrap ||
                title->maxLines != kCardTitleMaxLines ||
                title->overflow != core::TextOverflow::Clip) {
                fail("标题样式位不是 wrap+maxLines(2)+Clip");
            } else if (!nearlyEq(title->frame.height, 2.0f * lineH, 0.5f)) {
                fail("标题框高 != 2 行：h=" + std::to_string(title->frame.height) +
                     " exp=" + std::to_string(2.0f * lineH));
            } else if (!(fullH >= 3.0f * lineH - 0.01f)) {
                fail("对照文本不足 3 行（夹具失效）：fullH=" + std::to_string(fullH));
            } else if (!nearlyEq(twoH, 2.0f * lineH, 0.01f)) {
                fail("measureTextSize 未按 maxLines=2 封顶：twoH=" +
                     std::to_string(twoH));
            } else {
                std::cout << "N3 PASS: 标题两行截断（h=" << title->frame.height
                          << " 不限行高=" << fullH << " 无省略号 Clip）\n";
            }
        }
    }

    // ---- 收尾 ----
    mod->onStop();
    runtime.shutdown(false);
    core::releaseInputQueue(window);
    core::window::destroyWindow(window);
    probe::terminateWindowBackend();

    if (!passed) {
        std::cerr << "FAIL\n";
        return 1;
    }
    std::cout << "todo_need12_probe: PASS（" << winW << "x" << winH << "）\n";
    return 0;
}