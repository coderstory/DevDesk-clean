// terminal_settings_panel_probe.cpp — bug278 终端设置弹窗四项缺陷判定探针
//
// 离屏 compose TerminalPage（真页面代码，不经模块注册表）+ 合成点击（probe::click
// 队列注入，不依赖 OS 指针——clue168/170 沙箱不可注入真指针）。覆盖：
//   ① PRD §4.1 面板几何守卫（卡居中/分组头/行/label 定宽/控件对齐/底部行，wide 档）
//   ③ 「对新会话生效」提示行删除后不存在（老板令：整行去掉）且行布局不塌
//   ④ 弹窗内改动（含恢复默认）不得触发 persist（落库回调）——落库只在「应用」
//   ② 说明：segmented（分段标签）label 为 EUI-NEO 组件内部绘制（Top 对齐紧盒，
//     components/segmented.h:69-122），盒级几何本探针断言，墨迹级居中归框架侧
//     （终报另述）。
//
// 红绿约定：③④断言改前跑=红（提示行存在 / reset·onChange 都触发 persist），
// 改后跑=绿（提示行不存在 / persist 恒 0、落库只在应用）。Q-06：提交钮文案断言=「应用」。
// #664：term.bg / term.gridbg alpha==1 + 跟随应用底色=主题 surface。
#include "probes/probe_harness.h"
#include <eui/detail/dsl_app_impl.h>  // app:: 层内联实现自给（链接需要）
#include "test_support.h"

#include "module_terminal/terminal_page.h"
#include "module_terminal/terminal_grid_widget.h"
#include "module_terminal/terminal_session_controller.h"
#include "module_terminal/terminal_settings.h"

#include <core/theme.h>

#include <cmath>
#include <iostream>
#include <string>
#include <vector>

// app:: 层实现随 dsl_app_impl.h 自给（glfw_app_main.cpp 只编进主程序）；
// 探针直绘页面不走 app::compose，空实现仅为满足链接。
namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const app::DslAppConfig config =
        DslAppConfig{}.title("devdesk_term_settings_probe");
    return config;
}
void compose(eui::Ui&, const eui::Screen&) {}
}  // namespace app

namespace {

int g_failures = 0;
void check(bool ok, const std::string& what) {
    std::cout << (ok ? "PASS " : "FAIL ") << what << "\n";
    if (!ok) g_failures++;
}

bool approxEq(float a, float b, float tol) { return std::fabs(a - b) <= tol; }

}  // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    if (!probe::initializeWindowBackend()) return 1;
    auto window = probe::makeWindow("term_settings_probe", args.windowW, args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        return 2;
    }
    // 临时库（注册为进程级 appDatabase——④的落库断言走生产 save/load 入口）
    test_support::TestEnv env("devdesk_term_settings_probe_", "cfg", true);
    core::data::SqliteDb& db = env.handle();

    core::dsl::Runtime runtime;
    runtime.initialize(window);

    // 页面直绘：probe 持有 settings（镜像 module 的单一数据源位）。改前页面在每次
    // 控件 onChange / 恢复默认里回调 persist（落库时机错误=bug278④，红证据）；改后
    // 页面无逐改动持久化通道（compose 不再收 persist 回调），落库只在完成结果通道。
    terminal::TerminalPage page;
    terminal::SessionController controller;  // 无会话（不 spawn；面板层独立于会话渲染）
    terminal::TerminalSettings settings;
    terminal::TerminalSettings snapshot = settings;  // 打开时刻基线（镜像 module 快照）
    int commitCalls = 0;
    int cancelCalls = 0;
    page.setPanelResultHandler([&](bool commit) {
        // 镜像 module_terminal.cpp 结果通道（bug278④）：完成=落库；×=回滚快照
        if (commit) {
            commitCalls++;
            auto r = terminal::saveTerminalSettings(&db, settings);
            if (r.isFail()) std::cerr << "probe: 落库失败 " << r.errorMessage() << "\n";
        } else {
            cancelCalls++;
            settings = snapshot;
        }
        page.closeSettings();
    });

    const float kW = static_cast<float>(args.windowW);
    const float kH = static_cast<float>(args.windowH);
    float screenW = kW;
    float screenH = kH;
    eui::Ui* uiPtr = nullptr;

    // ── A. 面板打开帧：几何守卫 + ③提示行 + 控件改动不落库 ──
    page.openSettings();
    probe::composeModuleFrame(runtime, window, "probe", kW, kH,
                              [&](eui::Ui& ui, const eui::Screen& screen) {
                                  uiPtr = &ui;
                                  // 断言基准 = compose 实际尺寸（bug183 口径：请求值≠实际值）
                                  screenW = screen.width;
                                  screenH = screen.height;
                                  page.compose(ui, screen, controller,
                                               [](const uint8_t*, int32_t) {},
                                               [](const std::string&, bool) {},
                                               [](const std::string&) {},
                                               settings);
                              });

    const core::dsl::Element* card = uiPtr->find("term.set.card");
    check(card != nullptr, "面板卡存在（term.set.card）");
    if (card != nullptr) {
        check(approxEq(card->frame.x + card->frame.width * 0.5f, screenW * 0.5f, 1.0f) &&
                  approxEq(card->frame.y + card->frame.height * 0.5f, screenH * 0.5f, 1.0f),
              "① 卡在页面区内居中（PRD §4.1 位置=水平垂直居中）");
    }

    // ③「对新会话生效」整行删除：行内微字元素不得存在（老板令 2026-11-16）
    check(uiPtr->find("term.set.row.shell.hint") == nullptr,
          "③ shell 行「对新会话生效」微字元素应不存在（整行删除）");
    // C-4（need380）：启动目录/回滚行数/光标行已整行砍除（连同 hint/label）
    check(uiPtr->find("term.set.row.wdir.label") == nullptr,
          "C-4 启动目录行应不存在");
    check(uiPtr->find("term.set.row.sb.label") == nullptr,
          "C-4 回滚行数行应不存在");
    // 2026-12 体验批：光标形态行恢复（块/竖线/下划线）
    check(uiPtr->find("term.set.row.cursor.label") != nullptr,
          "光标样式行存在（2026-12 体验批）");
    check(uiPtr->find("term.set.row.bell.label") != nullptr,
          "铃行存在（视觉/声音/静音）");
    check(uiPtr->find("term.set.row.notify.label") != nullptr,
          "后台完成通知行存在");

    // ① PRD 几何守卫：分组头 / 行 / label 定宽 / 控件对齐
    const core::dsl::Element* g1 = uiPtr->find("term.set.g1");
    check(g1 != nullptr && approxEq(g1->frame.height, 20.0f, 0.5f),
          "① 分组头「外观」存在且高 20（PRD 分组头行高 20）");
    const core::dsl::Element* fontLabel = uiPtr->find("term.set.row.font.label");
    const core::dsl::Element* fontSlot = uiPtr->find("term.set.row.font.slot");
    if (card != nullptr && fontLabel != nullptr && fontSlot != nullptr) {
        const float cardX = card->frame.x;
        check(approxEq(fontLabel->frame.x, cardX + 16.0f, 0.5f) &&
                  approxEq(fontLabel->frame.width, 128.0f, 0.5f),
              "① label 左缘=卡内边距 16、定宽 128（PRD §4.1 设置行）");
        // 文本行垂直居中：label 盒中心 == 控件盒中心，delta≤1px
        const float labelCy = fontLabel->frame.y + fontLabel->frame.height * 0.5f;
        const float slotCy = fontSlot->frame.y + fontSlot->frame.height * 0.5f;
        check(approxEq(labelCy, slotCy, 1.0f),
              "①② 行 label 与控件盒垂直中心对齐 delta≤1px（PRD 行高 44 居中）");
    }
    // ③ 删行后布局不塌：shell 行（会话组唯一行）仍在原槽位
    const core::dsl::Element* shellLabel = uiPtr->find("term.set.row.shell.label");
    check(shellLabel != nullptr, "③ shell 行不塌（label 仍在）");
    if (shellLabel != nullptr && fontLabel != nullptr) {
        check(approxEq(shellLabel->frame.width, 128.0f, 0.5f),
              "③ shell 行 label 仍定宽 128（布局口径不变）");
    }

    // 底部行（sticky）：分隔线 + 恢复默认 + 应用（Q-06：草稿+应用，与其他卡一致）
    const core::dsl::Element* sep = uiPtr->find("term.set.sep");
    const core::dsl::Element* reset = uiPtr->find("term.set.reset");
    const core::dsl::Element* done = uiPtr->find("term.set.done");
    check(sep != nullptr && reset != nullptr && done != nullptr,
          "① 底部行三件套存在（分隔线/恢复默认/应用）");
    const core::dsl::Element* doneLabel = uiPtr->find("term.set.done.label");
    check(doneLabel != nullptr && doneLabel->text == "应用",
          "Q-06 提交钮文案=应用（与设置页端口卡同名语义，非「完成」）");
    if (done != nullptr && card != nullptr) {
        check(approxEq(done->frame.height, 32.0f, 0.5f) &&
                  approxEq(done->frame.x + done->frame.width,
                       card->frame.x + card->frame.width - 16.0f, 0.5f),
              "① 应用钮高 32、右缘钉卡内边距（PRD §4.1 底部行）");
    }

    // ④ 控件改动（草稿态）不触发落库回调：点配色「跟随应用|独立」第二段
    //（C-4（need380）：原用光标行分段做草稿交互载体，该行已砍，换配色分段同流程）
    const core::dsl::Element* segHit = uiPtr->find("term.set.row.palette.mode.hit.1");
    if (segHit != nullptr) {
        probe::click(window, runtime,
                     static_cast<double>(segHit->frame.x + segHit->frame.width * 0.5f),
                     static_cast<double>(segHit->frame.y + segHit->frame.height * 0.5f));
    }
    check(terminal::loadTerminalSettings(&db).colorMode ==
                  terminal::TerminalColorMode::FollowApp,
          "④ 草稿态改动不落库（库仍为上次完成值）");
    check(settings.colorMode == terminal::TerminalColorMode::Independent,
          "④ 草稿态改动本身可见（live preview：Independent 已进草稿）");

    // ── B. 恢复默认（老板场景）：只改草稿，不得落库 ──
    // 先点击一个会改值的控件已有 Independent；再点恢复默认 → 草稿回默认
    const core::dsl::Element* resetNow = uiPtr->find("term.set.reset");
    if (resetNow != nullptr) {
        probe::click(window, runtime,
                     static_cast<double>(resetNow->frame.x + resetNow->frame.width * 0.5f),
                     static_cast<double>(resetNow->frame.y + resetNow->frame.height * 0.5f));
    }
    check(terminal::loadTerminalSettings(&db).colorMode ==
                  terminal::TerminalColorMode::FollowApp,
          "④ 恢复默认不落库（库仍为上次完成值；改前红=即落库）");
    check(settings.colorMode == terminal::TerminalColorMode::FollowApp,
          "④ 恢复默认把草稿回默认（跟随应用）");

    // ── C. 完成 = 唯一落库时机 ──
    const core::dsl::Element* doneNow = uiPtr->find("term.set.done");
    if (doneNow != nullptr) {
        probe::click(window, runtime,
                     static_cast<double>(doneNow->frame.x + doneNow->frame.width * 0.5f),
                     static_cast<double>(doneNow->frame.y + doneNow->frame.height * 0.5f));
    }
    check(commitCalls == 1 && page.settingsOpen() == false,
          "④ 完成触发恰好一次提交且面板关闭");
    const terminal::TerminalSettings savedAfterDone = terminal::loadTerminalSettings(&db);
    check(savedAfterDone.colorMode == terminal::TerminalColorMode::FollowApp,
          "④ 完成后落库值=草稿值（恢复默认经完成落库=跟随应用）");

    // ── D. 取消（×）= 丢弃草稿回滚快照，库不动 ──
    page.openSettings();
    snapshot = settings;  // 镜像 module 开帧快照
    probe::composeModuleFrame(runtime, window, "probe", kW, kH,
                              [&](eui::Ui& ui, const eui::Screen& screen) {
                                  uiPtr = &ui;
                                  page.compose(ui, screen, controller,
                                               [](const uint8_t*, int32_t) {},
                                               [](const std::string&, bool) {},
                                               [](const std::string&) {},
                                               settings);
                              });
    const core::dsl::Element* segHit2 = uiPtr->find("term.set.row.palette.mode.hit.1");
    if (segHit2 != nullptr) {
        probe::click(window, runtime,
                     static_cast<double>(segHit2->frame.x + segHit2->frame.width * 0.5f),
                     static_cast<double>(segHit2->frame.y + segHit2->frame.height * 0.5f));
    }
    check(settings.colorMode == terminal::TerminalColorMode::Independent,
          "④ 重新编辑草稿生效（Independent）");
    const core::dsl::Element* closeNow = uiPtr->find("term.set.close.bg");
    if (closeNow != nullptr) {
        probe::click(window, runtime,
                     static_cast<double>(closeNow->frame.x + closeNow->frame.width * 0.5f),
                     static_cast<double>(closeNow->frame.y + closeNow->frame.height * 0.5f));
    }
    check(cancelCalls == 1, "④ × 触发取消通道");
    check(settings.colorMode == terminal::TerminalColorMode::FollowApp,
          "④ 取消后草稿回滚快照（丢弃）");
    const terminal::TerminalSettings savedAfterCancel = terminal::loadTerminalSettings(&db);
    check(savedAfterCancel.colorMode == terminal::TerminalColorMode::FollowApp,
          "④ 取消不改库（库值保持上次完成值）");

    // ── E. 网格底颜色（UI 级断言）：独立色板=色板实底；跟随应用=卡面同色实底 ──
    const auto composeGridFrame = [&] {
        probe::composeModuleFrame(runtime, window, "probe", kW, kH,
                                  [&](eui::Ui& ui, const eui::Screen& screen) {
                                      uiPtr = &ui;
                                      screenW = screen.width;
                                      page.compose(ui, screen, controller,
                                                   [](const uint8_t*, int32_t) {},
                                                   [](const std::string&, bool) {},
                                                   [](const std::string&) {}, settings);
                                  });
        return uiPtr->find("term.gridbg");
    };
    settings.colorMode = terminal::TerminalColorMode::Independent;
    settings.colorPalette = terminal::TerminalColorPalette::Dark;
    const core::dsl::Element* gridbg = composeGridFrame();
    check(gridbg != nullptr, "gridbg: 独立色板帧存在 term.gridbg");
    if (gridbg != nullptr) {
        const core::Color wantBg = terminal::paletteDefaultBg(true);
        check(approxEq(gridbg->color.r, wantBg.r, 0.002f) &&
                  approxEq(gridbg->color.g, wantBg.g, 0.002f) &&
                  approxEq(gridbg->color.b, wantBg.b, 0.002f),
              "gridbg: 独立暗色 → 色板实底 #1A1816");
        check(approxEq(gridbg->color.a, 1.0f, 0.002f),
              "gridbg: 独立色板 alpha==1（实色底）");
        check(approxEq(gridbg->frame.x, 0.0f, 0.5f) &&
                  approxEq(gridbg->frame.width, screenW, 0.5f) &&
                  gridbg->frame.height > 0.0f,
              "gridbg: 铺满网格区（x=0 / 宽=屏宽 / 高>0）");
    }
    // ── E2. need#664：容器卡 + 网格底去半透（不透明实色、按主题忠实） ──
    settings.colorMode = terminal::TerminalColorMode::FollowApp;
    const core::dsl::Element* gridbgFollow = composeGridFrame();
    check(gridbgFollow != nullptr && approxEq(gridbgFollow->color.a, 1.0f, 0.002f),
          "#664 gridbg: 跟随应用 alpha==1（实色，不透底/不漏壁纸）");
    if (gridbgFollow != nullptr) {
        const core::theme::Tokens& tt = core::theme::current();
        check(approxEq(gridbgFollow->color.r, tt.colors.surface.r, 0.002f) &&
                  approxEq(gridbgFollow->color.g, tt.colors.surface.g, 0.002f) &&
                  approxEq(gridbgFollow->color.b, tt.colors.surface.b, 0.002f),
              "#664 gridbg: 跟随应用底色=主题 surface 原色（忠实）");
    }
    const core::dsl::Element* termBg = uiPtr->find("term.bg");
    check(termBg != nullptr && approxEq(termBg->color.a, 1.0f, 0.002f),
          "#664 term.bg: 容器卡 alpha==1（去 glassFill 半透）");

    // ── F. 字体表：内置 + 系统等宽；表外已存字体回退显示内置等宽 ──
    page.openSettings();
    terminal::TerminalSettings staleFont;
    staleFont.fontFamily = "Not A Real Monospace Family";
    probe::composeModuleFrame(runtime, window, "probe", kW, kH,
                              [&](eui::Ui& ui, const eui::Screen& screen) {
                                  uiPtr = &ui;
                                  page.compose(ui, screen, controller,
                                               [](const uint8_t*, int32_t) {},
                                               [](const std::string&, bool) {},
                                               [](const std::string&) {}, staleFont);
                              });
    int fontItemCount = 0;
    while (uiPtr->find("term.set.row.font.dd.item." + std::to_string(fontItemCount)) !=
           nullptr) {
        ++fontItemCount;
    }
    check(fontItemCount > 4, "⑤ 字体下拉项数 > 内置 4 项（系统等宽并入）");
    check(terminal::sanitizedTerminalSettings(staleFont).fontFamily.empty(),
          "⑤ 表外字体 sanitize 回空（内置等宽语义）");
    const core::dsl::Element* fontFieldLabel = uiPtr->find("term.set.row.font.dd.label");
    check(fontFieldLabel != nullptr && fontFieldLabel->text == "默认（内置等宽）",
          "⑤ 表外字体在下拉显示内置等宽（不空白/不越界）");

    probe::terminateWindowBackend();
    std::cout << (g_failures == 0 ? "terminal_settings_panel_probe: PASS\n"
                                  : "terminal_settings_panel_probe: FAIL\n");
    return g_failures == 0 ? 0 : 1;
}
