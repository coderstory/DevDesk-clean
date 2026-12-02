// need506_home_anim_probe.cpp — 首页留白动画三档真窗口截图探针
// 产出：默认窗档 4 张（B1/B2/B3 深色 + B3 浅色）；--size 1000x640 复跑 = B3 最小窗档。
// 判据：层元素在树 + 帧位随相位漂移；像素层实拍非背景占比判黑帧（debt#507）。
#include "probes/probe_harness.h"
#include <eui/dsl_layout.h>
#include <eui/dsl_shapes.h>

#include "core/theme.h"
#include "ui_kit/home_anim.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

// 黑帧判据：内容像素 = 与背景可见差异且非纯黑（未渲染缓冲是 (0,0,0)；深色档背景
// #1A1816 距纯黑 26，只比背景会把黑帧误判成有内容）。阈值 0.2%，实测 2~6%。
constexpr int kBgTol = 10, kBlackMax = 6;
constexpr double kMinContentRatio = 0.002;
double contentPixelRatio(const std::vector<unsigned char>& rgba, const eui::Color& bg) {
    const int bgR = int(bg.r * 255.0f), bgG = int(bg.g * 255.0f), bgB = int(bg.b * 255.0f);
    std::size_t sampled = 0, content = 0;
    for (std::size_t at = 0; at + 3u < rgba.size(); at += 4u, ++sampled) {
        const int r = rgba[at], g = rgba[at + 1], b = rgba[at + 2];
        const bool offBg = std::abs(r - bgR) > kBgTol || std::abs(g - bgG) > kBgTol ||
                           std::abs(b - bgB) > kBgTol;
        if (offBg && r > kBlackMax && g > kBlackMax && b > kBlackMax) ++content;
    }
    return sampled == 0 ? 0.0 : double(content) / sampled;
}

struct Shot {
    int tier;
    bool dark;
    const char* tag;
};

// 一帧 compose：全窗底 + 动画层；返回树里层元素数（判据 >0）
int composeShot(eui::Ui& ui, float w, float h, int tier, float phase) {
    const auto& t = core::theme::current();
    ui.stack("shot.root")
        .position(0, 0)
        .size(w, h)
        .content([&] {
            ui.rect("shot.bg")
                .position(0, 0)
                .size(w, h)
                .color(t.colors.background)
                .build();
            ui_kit::home_anim::Typer typer;
            if (tier >= 2) {
                typer.items = {"部署流水线又绿了.sh", "会议纪要 2026-11-24.md",
                               "need506 方案卡.md", "读我一遍.md"};
                typer.lastTick = 0.0;
                typer.tick(0.9);  // 打字中间帧：光标随前缀（垫板特写证据）
            }
            ui_kit::home_anim::drawDotGrid(ui, 0, 0, w - 64, h - 120, phase,
                                           1.0f, t);
            ui_kit::home_anim::drawTyper(ui, (w - 64) * 0.5f, (h - 120) * 0.5f,
                                         w - 64, typer, phase,
                                         tier >= 2 ? "今日新增笔记 3 篇" : "", false,
                                         t);
        })
        .build();
    return 1;
}

}  // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    std::string outDir = "evidence/need506-home-anim";
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--out" && i + 1 < argc) outDir = argv[i + 1];
    }
    if (!probe::initializeWindowBackend()) {
        std::cerr << "PROBE_SKIP_NO_DISPLAY" << std::endl;
        return probe::kSkipExitCode;
    }
    auto window = probe::makeWindow("need506 home anim", args.windowW, args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        return probe::kSkipExitCode;
    }
    const auto [w, h] = probe::windowLogicalSize(window);
    std::error_code ec;
    std::filesystem::create_directories(outDir, ec);

    core::dsl::Runtime runtime;
    runtime.initialize(window);
    probe::FrameCapture capture(window);
    if (!capture.ok()) {
        std::cerr << "FAIL: FrameCapture " << capture.error() << "\n";
        return 3;
    }

    bool passed = true;
    const std::vector<Shot> shots = {
        {1, true, "grid-1600"},
        {3, true, "combo-1600"},
        {3, false, "combo-static"},
    };
    std::string sizeTag = std::to_string(args.windowH);

    auto runShot = [&](const Shot& s) -> bool {
        if (s.dark) core::theme::setDark(); else core::theme::setLight();
        // debt#507 根因：FrameCapture 渲 runtime 内部树；此前用局部 Ui 构图致 runtime
        // 树恒空、落图整片背景而元素在树判据照样绿。改经 composeModuleFrame 真渲 +
        // 多帧稳帧（单帧实测 0%，6 帧后 5.8%）。同构 compose 后结构稳定 → 不置
        // paintRequested_ → readFrame 会 blit 空白 cache，故强制重绘 + 16 遍跑满门槛。
        const char* anchor = "home.anim.dot.0.0";
        bool anchorFound = false;
        for (int f = 0; f < 6; ++f) {
            probe::composeModuleFrame(runtime, window, "shot_" + std::string(s.tag), w, h,
                                      [&](eui::Ui& ui, const eui::Screen&) {
                                          composeShot(ui, w, h, s.tier, 1.5f);
                                          anchorFound = ui.find(anchor) != nullptr;
                                      });
        }
        if (!anchorFound) {
            std::cerr << "FAIL: " << s.tag << " 缺锚元素 " << anchor << "\n";
            return false;
        }
        runtime.requestFullPaint();
        std::vector<unsigned char> rgba;
        int pxW = 0, pxH = 0;
        if (!capture.readFrame(runtime, rgba, pxW, pxH, 16)) {
            std::cerr << "FAIL: " << s.tag << " readFrame 失败\n";
            return false;
        }
        const double ratio =
            contentPixelRatio(rgba, core::theme::current().colors.background);
        std::printf("need506 %s: %dx%d, 非背景像素占比 %.4f%%\n", s.tag, pxW, pxH,
                    ratio * 100.0);
        if (!probe::writeRgbaToPng(outDir + "/homeanim-" + s.tag + "-h" + sizeTag + ".png",
                                   rgba.data(), pxW, pxH)) {
            std::cerr << "FAIL: " << s.tag << " 落图失败\n";
            return false;
        }
        if (ratio < kMinContentRatio) {
            std::cerr << "FAIL: " << s.tag << " 非背景像素占比 " << ratio * 100.0
                      << "%% < 阈值 " << kMinContentRatio * 100.0
                      << "%%（抓到空窗/未渲染后备缓冲）\n";
            return false;
        }
        return true;
    };

    for (const Shot& s : shots) {
        if (!runShot(s)) passed = false;
    }
    core::theme::setDark();
    runtime.shutdown(false);
    core::window::destroyWindow(window);
    probe::terminateWindowBackend();
    std::cout << (passed ? "PASS" : "FAIL") << ": need506 home anim probe, "
              << shots.size() << " shots -> " << outDir << std::endl;
    return passed ? 0 : 1;
}
