// dialog_migrate_a_probe.cpp — need156 批A（共享件旧壳批）弹窗迁移亮暗取证探针
//
// 覆盖弹窗（headless 可达面）：claude 新建表单（旧壳迁移取证）。
// 运行：dialog_migrate_a_probe [--out <目录>] [--size 1200x1000]
// 数据隔离：DEVDESK_DATA_ROOT 指临时目录 + 1 条种子提案，不碰真实数据根。

#include "probes/probe_harness.h"
#include <eui/detail/dsl_app_impl.h>  // app:: 层内联实现自给（同 md_scrim_probe）
#include <ctime>
#include <system_error>
#include "app_registry.h"
#include "core/module_interface.h"
#include "core/theme.h"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>

namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const DslAppConfig config =
        DslAppConfig{}.title("devdesk_dialog_migrate_a_probe");
    return config;
}
void compose(eui::Ui&, const eui::Screen&) {}
}  // namespace app

namespace {

void setEnvVar(const char* key, const std::string& value) {
#ifdef _WIN32
    _putenv_s(key, value.c_str());
#else
    setenv(key, value.c_str(), 1);
#endif
}

}  // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    std::string outDir = ".verify-screenshots";
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--out" && i + 1 < argc) outDir = argv[++i];
    }
    std::error_code outEc;
    std::filesystem::create_directories(outDir, outEc);

    // 独立数据根（claude 表单不依赖，沿用探针零波及惯例）
    const auto tmpRoot =
        std::filesystem::temp_directory_path() /
        ("dlg-mig-a-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(tmpRoot);
    setEnvVar("DEVDESK_DATA_ROOT", tmpRoot.string());

    if (!probe::initializeWindowBackend()) return 1;
    auto window = probe::makeWindow("dialog_migrate_a_probe", args.windowW, args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        return 2;
    }

    std::unique_ptr<::core::Module> claude(create_claude_module());
    claude->onStart();

    core::dsl::Runtime runtime;
    runtime.initialize(window);
    const auto [logicalW, logicalH] = probe::windowLogicalSize(window);
    const float w = logicalW > 1.0f ? logicalW : static_cast<float>(args.windowW);
    const float h = logicalH > 1.0f ? logicalH : static_cast<float>(args.windowH);

    eui::Ui* ui = nullptr;
    auto composeClaude = [&]() {
        probe::composeModuleFrame(
            runtime, window, "claude", w, h,
            [&](eui::Ui& u, const eui::Screen& screen) { ui = &u; claude->compose(u, screen); });
    };
    bool passed = true;
    auto clickId = [&](const std::string& id) {
        const auto* el = ui->find(id);
        if (el == nullptr || el->onClick == nullptr) {
            std::cerr << "probe: 不可点击或缺节点 '" << id << "'\n";
            passed = false;
            return false;
        }
        el->onClick();
        return true;
    };
    auto reportShell = [&](const std::string& id) {
        for (const char* suffix : {".panel", ".title.line", ".footer.line", ".confirm"}) {
            std::cout << "SELF-CHECK " << id << suffix << " "
                      << (ui->find(id + suffix) != nullptr ? "present" : "MISSING")
                      << "\n";
        }
    };
    auto settle = [&]() {
        for (int i = 0; i < 24; ++i) probe::pollOnce(window, runtime);
    };
    auto shoot = [&](const std::string& name) {
        probe::FrameCapture capture(window);
        if (!capture.capturePng(runtime, (std::filesystem::path(outDir) / name).string())) {
            std::cerr << "probe: 落图失败 " << name << "\n";
            passed = false;
        } else {
            std::cout << "probe: screenshot " << name << "\n";
        }
    };

    // 单趟四弹窗：触发 → 稳帧 → 结构自报 → 落图 → 副钮关闭
    auto onePass = [&](const std::string& tag) {
        // claude 新建表单        // 4) claude 新建表单（Ctrl+N；macOS=Cmd+N 同用户键通道）
        composeClaude();
        eui::KeyEvent cn;
        cn.key = eui::InputKey::N;
        cn.action = eui::KeyAction::Press;
#if defined(__APPLE__)
        cn.modifiers.super = true;
#else
        cn.modifiers.control = true;
#endif
        if (!claude->onKeyEvent(cn)) {
            std::cerr << "probe: Ctrl+N 未被 claude 模块消费\n";
            passed = false;
        }
        composeClaude();
        settle();
        reportShell("claude.dialog.form");
        shoot("claude-form-" + tag + ".png");
        clickId("claude.dialog.form.cancel.bg");
        composeClaude();
    };

    core::theme::setLight();
    onePass("light");
    core::theme::setDark();
    onePass("dark");

    core::window::destroyWindow(window);
    probe::terminateWindowBackend();
    std::cout << (passed ? "probe: PASS" : "probe: FAIL") << "\n";
    return passed ? 0 : 1;
}
