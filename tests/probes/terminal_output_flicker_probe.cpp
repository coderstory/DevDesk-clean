// terminal_output_flicker_probe.cpp — 池 bug#668：终端快速整屏滚动输出「整块文本闪一下」复现探针
//
// 假会话每帧推进整屏滚动（scrollback 增长 + 屏内行整体换位），按真 app 同序
// （compose → update → render）逐帧真渲染并统计：
//   - 网格区像素墨量（相对本帧主色背景）与逐可视行墨量 → 抓「某帧整块缺字」
//   - RenderFrameStats：fullPaint / dirtyRectCount / retainedLayer* / textDraws
// 连续滚动 / 间歇（AI 流式）滚动 / 结构换键（缩进+彩色段+空行）三档场景各跑一遍。
#include "probes/probe_harness.h"
#include <eui/detail/dsl_app_impl.h>

#include "module_terminal/terminal_page.h"
#include "module_terminal/terminal_session_controller.h"
#include "module_terminal/terminal_settings.h"
#include "platform/terminal/terminal_backend.h"

#include <chrono>
#include <thread>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const app::DslAppConfig config =
        DslAppConfig{}.title("devdesk_term_output_flicker_probe");
    return config;
}
void compose(eui::Ui&, const eui::Screen&) {}
}  // namespace app

namespace {

struct Scenario {
    std::string name;
    int advanceLines = 7;
    int stableFrames = 0;
    bool variableStructure = false;
};

std::string lineText(int n) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "line-%05d-payload-abcdefghij", n);
    return buf;
}

class FlickerFakeHandle : public platform::TerminalSessionHandle {
public:
    core::Result<void> write(const uint8_t*, int32_t, bool) override {
        return core::Result<void>::ok();
    }
    core::Result<void> resize(const platform::TerminalSize&) override {
        return core::Result<void>::ok();
    }
    void terminate() override {}
    bool exited(int32_t*) override { return false; }

    void advance(int lines) {
        sb_ += lines;
        pushed_ += static_cast<uint64_t>(lines);
        generation_++;
        rebuildFrame();
    }

    platform::TerminalFrame poll() override {
        rebuildFrame();
        return frame;
    }
    bool readSnapshot(platform::TerminalReadSnapshot& out) override {
        rebuildFrame();
        out.frame = frame;
        out.scrollbackCount = sb_;
        out.totalPushed = pushed_;
        return true;
    }
    int pendingGeneration() override { return generation_; }
    int scrollbackCount() override { return sb_; }
    std::uint64_t scrollbackTotalPushed() const override { return pushed_; }
    bool scrollbackLine(int index, std::string& out) override {
        if (index < 0 || index >= sb_) return false;
        out = lineText(index);
        return true;
    }
    bool selectionText(int, int, int, int, std::string&) override { return false; }

    platform::TerminalFrame frame;
    int sb_ = 500;
    std::uint64_t pushed_ = 500;
    int generation_ = 1;
    bool variableStructure = false;

private:
    void rebuildFrame() {
        constexpr int kRows = 48;
        constexpr int kCols = 80;
        frame.rows = kRows;
        frame.cols = kCols;
        frame.cursorRow = kRows - 1;
        frame.cursorCol = 0;
        frame.cells.assign(static_cast<size_t>(kRows * kCols), platform::TerminalCell{});
        for (int r = 0; r < kRows; r++) {
            const int n = sb_ + r - (kRows - 1);
            for (int c = 0; c < kCols; c++) {
                frame.cells[static_cast<size_t>(r * kCols) + c].width = 1;
            }
            if (n < 0) continue;
            // 变结构档：空行 / 变缩进 / 彩色段切换 colBegin → 每帧子元素整批换键。
            if (variableStructure && (n % 7) == 3) continue;  // 全空行
            int col = 0;
            if (variableStructure) col = n % 4;  // 缩进 0..3
            const std::string text = lineText(n);
            uint32_t fg = 0;
            for (size_t i = 0; i < text.size() && col < kCols; i++, col++) {
                uint32_t color = 0;
                if (variableStructure && i >= 11 && i < 26) {
                    color = (1u << 24) | static_cast<uint32_t>((n + static_cast<int>(i)) % 6);
                }
                auto& cell = frame.cells[static_cast<size_t>(r * kCols) + col];
                cell.cp = static_cast<uint32_t>(static_cast<unsigned char>(text[i]));
                cell.fg = color;
                cell.bg = 0;
                (void)fg;
            }
        }
    }
};

class FlickerFakeBackend : public platform::TerminalBackend {
public:
    core::Result<std::unique_ptr<platform::TerminalSessionHandle>> spawn(
        const std::string&, const platform::TerminalSize&, const std::string&) override {
        auto handle = std::make_unique<FlickerFakeHandle>();
        handle->variableStructure = variableStructure;
        ptr = handle.get();
        return core::Result<std::unique_ptr<platform::TerminalSessionHandle>>::ok(
            std::move(handle));
    }
    bool available() const override { return true; }
    const char* unavailableReason() const override { return nullptr; }
    FlickerFakeHandle* ptr = nullptr;
    bool variableStructure = false;
};

int g_failures = 0;
void check(bool ok, const std::string& what) {
    std::cout << (ok ? "PASS " : "FAIL ") << what << "\n";
    if (!ok) g_failures++;
}

} // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    if (!probe::initializeWindowBackend()) return 1;
    auto window = probe::makeWindow("term_output_flicker_probe", args.windowW, args.windowH);
    if (window == nullptr) {
        probe::terminateWindowBackend();
        return 2;
    }

    core::dsl::Runtime runtime;
    runtime.initialize(window);
    probe::FrameCapture capture(window);
    if (!capture.ok()) {
        std::cerr << "capture failed: " << capture.error() << "\n";
        probe::terminateWindowBackend();
        return 1;
    }
    std::printf("capture: %dx%d scale=%.2f\n", capture.pixelWidth(), capture.pixelHeight(),
                capture.scale());

    const float kW = static_cast<float>(args.windowW);
    const float kH = static_cast<float>(args.windowH);

    const std::vector<Scenario> scenarios = {
        {"continuous", 7, 0, false},
        {"bursty", 5, 3, false},
        {"restructure", 6, 1, true},
        {"paging", 37, 2, true},
    };

    for (const Scenario& sc : scenarios) {
        // 每场景独立会话语义（同一 runtime 上重建页面与控制器）。
        terminal::TerminalPage page;
        terminal::SessionController controller;
        FlickerFakeBackend backend;
        backend.variableStructure = sc.variableStructure;
        controller.setBackend(&backend);
        controller.startSession();
        terminal::TerminalSettings settings;
        FlickerFakeHandle* fake = backend.ptr;
        eui::Ui* uiPtr = nullptr;
        terminal::GridLayout layout{};

        struct FrameSnap {
            int index = 0;
            bool fullPaint = false;
            int dirtyRectCount = 0;
            int retainedHits = 0;
            int retainedMisses = 0;
            int retainedRebuilds = 0;
            int textDraws = 0;
            int ink = 0;
            int minRowInk = 0;
            int zeroRows = 0;
        };

        auto renderOnce = [&](int index) -> FrameSnap {
            std::vector<unsigned char> rgba;
            int w = 0, h = 0;
            if (!capture.readFrame(runtime, rgba, w, h, 1)) {
                std::cerr << "readFrame failed\n";
                return FrameSnap{};
            }
            const auto& st = core::render::lastRenderFrameStats();
            FrameSnap snap;
            snap.index = index;
            snap.fullPaint = st.fullPaint;
            snap.dirtyRectCount = st.dirtyRectCount;
            snap.retainedHits = st.retainedLayerHits;
            snap.retainedMisses = st.retainedLayerMisses;
            snap.retainedRebuilds = st.retainedLayerRebuilds;
            snap.textDraws = st.textDraws;

            const core::dsl::Element* body =
                uiPtr != nullptr ? uiPtr->find("term.body") : nullptr;
            float gx = 0.0f, gy = 0.0f, gw = 0.0f, gh = 0.0f;
            if (body != nullptr) {
                gx = body->frame.x;
                gy = body->frame.y;
                gw = body->frame.width;
                gh = body->frame.height;
            }
            const float scale = capture.scale();
            const int px0 = std::max(0, static_cast<int>(std::floor(gx * scale)));
            const int py0 = std::max(0, static_cast<int>(std::floor(gy * scale)));
            const int px1 = std::min(w, static_cast<int>(std::ceil((gx + gw) * scale)));
            const int py1 = std::min(h, static_cast<int>(std::ceil((gy + gh) * scale)));
            // 本帧主色 = 网格区最常见 RGB（= 底色，不依赖主题/清屏色）。
            std::unordered_map<uint32_t, int> hist;
            hist.reserve(256);
            for (int y = py0; y < py1; y += 2) {
                for (int x = px0; x < px1; x += 2) {
                    const unsigned char* p = &rgba[static_cast<size_t>(y * w + x) * 4u];
                    const uint32_t key =
                        (static_cast<uint32_t>(p[0]) << 16) |
                        (static_cast<uint32_t>(p[1]) << 8) | p[2];
                    ++hist[key];
                }
            }
            uint32_t modal = 0;
            int modalN = -1;
            for (const auto& kv : hist) {
                if (kv.second > modalN) {
                    modalN = kv.second;
                    modal = kv.first;
                }
            }
            const int bgR = static_cast<int>((modal >> 16) & 0xff);
            const int bgG = static_cast<int>((modal >> 8) & 0xff);
            const int bgB = static_cast<int>(modal & 0xff);
            auto isInk = [&](int x, int y) {
                const unsigned char* p = &rgba[static_cast<size_t>(y * w + x) * 4u];
                return std::abs(static_cast<int>(p[0]) - bgR) +
                           std::abs(static_cast<int>(p[1]) - bgG) +
                           std::abs(static_cast<int>(p[2]) - bgB) >
                       40;
            };
            const int rows = std::max(1, layout.rows);
            const float rowPx = std::max(1.0f, layout.cellH * scale);
            std::vector<int> rowInk(static_cast<size_t>(rows), 0);
            for (int y = py0; y < py1; y++) {
                const int vr = static_cast<int>((y - py0) / rowPx);
                if (vr < 0 || vr >= rows) continue;
                for (int x = px0; x < px1; x++) {
                    if (isInk(x, y)) {
                        snap.ink++;
                        rowInk[static_cast<size_t>(vr)]++;
                    }
                }
            }
            snap.minRowInk = rowInk.empty() ? 0 : rowInk[0];
            for (int v : rowInk) {
                snap.minRowInk = std::min(snap.minRowInk, v);
                if (v == 0) snap.zeroRows++;
            }
            return snap;
        };

        auto composeAndUpdate = [&] {
            const auto [actualW, actualH] = probe::windowLogicalSize(window);
            const float cw = actualW > 1.0f ? actualW : kW;
            const float ch = actualH > 1.0f ? actualH : kH;
            const double cs = static_cast<double>(capture.scale());
            runtime.compose("probe", cw, ch, static_cast<float>(cs),
                            [&](eui::Ui& ui, const eui::Screen& screen) {
                                uiPtr = &ui;
                                layout = page.compose(
                                    ui, screen, controller,
                                    [](const uint8_t*, int32_t) {},
                                    [](const std::string&, bool) {},
                                    [](const std::string&) {},
                                    settings);
                            });
            runtime.update(window, 1.0f / 60.0f, static_cast<float>(cs),
                           static_cast<float>(cs));
        };

        // 预热两帧（稳定态，让 retained layer 建好）。
        composeAndUpdate();
        renderOnce(-2);
        composeAndUpdate();
        renderOnce(-1);

        const int kSteps = 16;
        int frameIndex = 0;
        int baseInk = 0;
        std::vector<FrameSnap> frames;
        auto runFrame = [&](bool advance) {
            if (advance) fake->advance(sc.advanceLines);
            composeAndUpdate();
            FrameSnap s = renderOnce(frameIndex++);
            if (baseInk == 0) baseInk = std::max(s.ink, 1);
            frames.push_back(s);
            // 与真 app 同序的 follow-up：runtime 请求下一帧且无新 compose 时只 update+render。
            int guard = 0;
            while (runtime.paintRequested() && guard++ < 2) {
                runtime.update(window, 1.0f / 60.0f, static_cast<float>(capture.scale()),
                               static_cast<float>(capture.scale()));
                FrameSnap follow = renderOnce(frameIndex++);
                frames.push_back(follow);
            }
        };
        for (int i = 0; i < kSteps; i++) {
            runFrame(true);
            for (int s = 0; s < sc.stableFrames; s++) runFrame(false);
        }

        std::printf("=== scenario %s (advance=%d stable=%d variable=%d) ===\n",
                    sc.name.c_str(), sc.advanceLines, sc.stableFrames,
                    sc.variableStructure ? 1 : 0);
        int scenarioBase = 0;
        for (const FrameSnap& f : frames) scenarioBase = std::max(scenarioBase, f.ink);
        bool anyDrop = false;
        for (const FrameSnap& f : frames) {
            std::printf(
                "  f%02d ink=%6d minRow=%4d zeroRows=%2d full=%d dirty=%2d hit=%2d miss=%2d "
                "reb=%2d text=%3d%s\n",
                f.index, f.ink, f.minRowInk, f.zeroRows, f.fullPaint ? 1 : 0,
                f.dirtyRectCount, f.retainedHits, f.retainedMisses, f.retainedRebuilds,
                f.textDraws, (f.ink < scenarioBase / 2) ? "  <-- DROP" : "");
            if (f.ink < scenarioBase / 2) anyDrop = true;
        }
        check(scenarioBase > 0, sc.name + ": 基线渲染有文字墨量（" +
                                    std::to_string(scenarioBase) + "）");
        check(!anyDrop, sc.name + ": 快速滚动逐帧无整块缺字");
    }

    // 真后端（macOS Corta + 真 zsh）快速输出取证：FLICKER_REAL=1 时跑。
    if (std::getenv("FLICKER_REAL") != nullptr) {
        terminal::TerminalPage page;
        terminal::SessionController controller;
        controller.setBackend(platform::terminalBackendMac());
        controller.startSession();
        terminal::TerminalSettings settings;
        eui::Ui* uiPtr = nullptr;
        terminal::GridLayout layout{};
        auto composeAndUpdate = [&] {
            const auto [actualW, actualH] = probe::windowLogicalSize(window);
            const float cw = actualW > 1.0f ? actualW : kW;
            const float ch = actualH > 1.0f ? actualH : kH;
            runtime.compose("probe", cw, ch, static_cast<float>(capture.scale()),
                            [&](eui::Ui& ui, const eui::Screen& screen) {
                                uiPtr = &ui;
                                layout = page.compose(
                                    ui, screen, controller,
                                    [](const uint8_t*, int32_t) {},
                                    [](const std::string&, bool) {},
                                    [](const std::string&) {},
                                    settings);
                            });
            runtime.update(window, 1.0f / 60.0f, static_cast<float>(capture.scale()),
                           static_cast<float>(capture.scale()));
        };
        // 等会话 Running 且有帧
        for (int i = 0; i < 200; i++) {
            composeAndUpdate();
            std::vector<unsigned char> rgba;
            int w = 0, h = 0;
            capture.readFrame(runtime, rgba, w, h, 1);
            const terminal::Session* s = controller.active();
            if (s != nullptr && s->state == terminal::SessionState::Running && s->frame.rows > 0)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        const std::string cmd = "seq 1 400\n";
        controller.writeToActive(reinterpret_cast<const uint8_t*>(cmd.data()),
                                 static_cast<int32_t>(cmd.size()), false);
        int frameIndex = 0;
        int maxInk = 0;
        std::vector<int> inks;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 160; i++) {
            composeAndUpdate();
            std::vector<unsigned char> rgba;
            int w = 0, h = 0;
            capture.readFrame(runtime, rgba, w, h, 1);
            const auto& st = core::render::lastRenderFrameStats();
            // 网格区主色墨量
            const core::dsl::Element* body = uiPtr->find("term.body");
            float gx = body ? body->frame.x : 0.0f, gy = body ? body->frame.y : 0.0f;
            float gw = body ? body->frame.width : 0.0f, gh = body ? body->frame.height : 0.0f;
            const float sc = capture.scale();
            const int px0 = std::max(0, static_cast<int>(gx * sc));
            const int py0 = std::max(0, static_cast<int>(gy * sc));
            const int px1 = std::min(w, static_cast<int>((gx + gw) * sc));
            const int py1 = std::min(h, static_cast<int>((gy + gh) * sc));
            std::unordered_map<uint32_t, int> hist;
            for (int y = py0; y < py1; y += 3)
                for (int x = px0; x < px1; x += 3) {
                    const unsigned char* p = &rgba[static_cast<size_t>(y * w + x) * 4u];
                    ++hist[(uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | p[2]];
                }
            uint32_t modal = 0;
            int modalN = -1;
            for (const auto& kv : hist)
                if (kv.second > modalN) { modalN = kv.second; modal = kv.first; }
            int ink = 0;
            for (int y = py0; y < py1; y++)
                for (int x = px0; x < px1; x++) {
                    const unsigned char* p = &rgba[static_cast<size_t>(y * w + x) * 4u];
                    if (std::abs(int(p[0]) - int((modal >> 16) & 0xff)) +
                            std::abs(int(p[1]) - int((modal >> 8) & 0xff)) +
                            std::abs(int(p[2]) - int(modal & 0xff)) >
                        40)
                        ++ink;
                }
            inks.push_back(ink);
            maxInk = std::max(maxInk, ink);
            if (frameIndex < 200) {
                std::printf("  real f%03d ink=%6d full=%d dirty=%2d hit=%2d miss=%2d reb=%2d "
                            "text=%3d\n",
                            frameIndex, ink, st.fullPaint ? 1 : 0, st.dirtyRectCount,
                            st.retainedLayerHits, st.retainedLayerMisses,
                            st.retainedLayerRebuilds, st.textDraws);
            }
            ++frameIndex;
            if (std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - t0)
                    .count() > 3000)
                break;
        }
        const terminal::Session* s = controller.active();
        std::printf("real backend done: rows=%d cols=%d state=%d frames=%zu\n",
                    s ? s->rows : -1, s ? s->cols : -1,
                    s ? static_cast<int>(s->state) : -1, inks.size());
    }

    check(g_failures == 0, "汇总：无 FAIL");
    probe::terminateWindowBackend();
    return g_failures == 0 ? 0 : 1;
}
