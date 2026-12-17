// terminal_image_probe.cpp — 终端内联图片（Kitty graphics）元素级断言（不截图、不比像素）。
//
// 假后端返回 1 个 placement + 2x2 PNG 字节，离屏 compose TerminalPage 后断言：
// ① image 元素存在、source 指向 <data_root>/cache/terminal-images/ 的缓存文件且已落盘
//    （PNG 魔数）；② 几何钉在网格 cell 上（x=列×cellW、y=行×cellH、宽高=columns/rows×cell）。
// 防回归：placement→像素换算错位、缓存键/扩展名写错、图片层不在网格坐标系内。
#include "probes/probe_harness.h"
#include <eui/detail/dsl_app_impl.h>  // app:: 层内联实现自给（链接需要）

#include "core/paths.h"
#include <iterator>
#include "module_terminal/terminal_page.h"
#include "module_terminal/terminal_session_controller.h"
#include "module_terminal/terminal_settings.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

// app:: 层实现随 dsl_app_impl.h 自给；空实现仅为满足链接。
namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const app::DslAppConfig config{};
    return config;
}
void compose(eui::Ui&, const eui::Screen&) {}
}  // namespace app

namespace {

int g_failures = 0;
void check(bool ok, const std::string& what) {
    if (!ok) {
        ++g_failures;
        std::cerr << "FAIL: " << what << "\n";
    }
}

bool nearEq(float a, float b, float tol = 0.6f) { return std::fabs(a - b) <= tol; }

// 2x2 RGBA PNG（红/绿两行），73 字节。EUI 异步解码；探针只断言元素/几何，不等解码。
constexpr uint8_t kPng2x2[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48,
    0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x06, 0x00, 0x00,
    0x00, 0x72, 0xb6, 0x0d, 0x24, 0x00, 0x00, 0x00, 0x10, 0x49, 0x44, 0x41, 0x54, 0x78,
    0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xf0, 0x1f, 0x0a, 0x21, 0x14, 0x00, 0x45, 0xcc, 0x07,
    0xf9, 0x66, 0xcb, 0xff, 0x39, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae,
    0x42, 0x60, 0x82,
};

class ImageFakeHandle : public platform::TerminalSessionHandle {
public:
    core::Result<void> write(const uint8_t*, int32_t, bool) override {
        return core::Result<void>::ok();
    }
    core::Result<void> resize(const platform::TerminalSize&) override {
        return core::Result<void>::ok();
    }
    void terminate() override {}
    bool exited(int32_t*) override { return false; }
    platform::TerminalFrame poll() override { return frame; }
    int pendingGeneration() override { return 1; }
    int scrollbackCount() override { return 0; }
    bool scrollbackLine(int, std::string&) override { return false; }
    bool scrollbackCells(int, std::vector<platform::TerminalCell>&) override { return false; }
    bool selectionText(int, int, int, int, std::string&) override { return false; }

    void imagePlacements(std::vector<platform::TerminalImagePlacement>& out) override {
        out.clear();
        platform::TerminalImagePlacement p;
        p.imageID = 1;
        p.placementID = 7;
        p.row = 0;
        p.column = 3;
        p.columns = 2;
        p.rows = 1;
        p.baseScrollbackTotal = 0;
        p.pixelWidth = 2;
        p.pixelHeight = 2;
        p.generation = 1;
        out.push_back(p);
    }
    bool imageBytes(uint32_t imageID, std::vector<uint8_t>& out) override {
        if (imageID != 1) return false;
        out.assign(std::begin(kPng2x2), std::end(kPng2x2));
        return true;
    }

    platform::TerminalFrame frame;
};

class ImageFakeBackend : public platform::TerminalBackend {
public:
    core::Result<std::unique_ptr<platform::TerminalSessionHandle>> spawn(
        const std::string&, const platform::TerminalSize&, const std::string&) override {
        auto handle = std::make_unique<ImageFakeHandle>();
        constexpr int kRows = 6;
        constexpr int kCols = 40;
        handle->frame.rows = kRows;
        handle->frame.cols = kCols;
        handle->frame.cells.assign(static_cast<size_t>(kRows) * kCols,
                                   platform::TerminalCell{' ', 0, 0, 0, 1});
        handle->frame.cells[0] = platform::TerminalCell{'x', 0, 0, 0, 1};
        last = handle.get();
        return core::Result<std::unique_ptr<platform::TerminalSessionHandle>>::ok(
            std::move(handle));
    }
    bool available() const override { return true; }
    const char* unavailableReason() const override { return nullptr; }

    ImageFakeHandle* last = nullptr;
};

}  // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    if (!probe::initializeWindowBackend()) return 1;
    auto window = probe::makeWindow("terminal_image_probe", args.windowW, args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        return 2;
    }

    core::dsl::Runtime runtime;
    runtime.initialize(window);

    terminal::TerminalPage page;
    terminal::SessionController controller;
    ImageFakeBackend backend;
    controller.setBackend(&backend);
    controller.startSession();
    terminal::TerminalSettings settings;

    const float kW = static_cast<float>(args.windowW);
    const float kH = static_cast<float>(args.windowH);
    eui::Ui* uiPtr = nullptr;
    terminal::GridLayout layout{};
    probe::composeModuleFrame(runtime, window, "probe", kW, kH,
                              [&](eui::Ui& ui, const eui::Screen& screen) {
                                  uiPtr = &ui;
                                  layout = page.compose(
                                      ui, screen, controller, [](const uint8_t*, int32_t) {},
                                      [](const std::string&, bool) {},
                                      [](const std::string&) {}, settings);
                              });

    const float cellW = layout.cellW;
    const float cellH = layout.cellH;
    const bool setupOk = controller.active() != nullptr && uiPtr != nullptr &&
                         cellW > 0.0f && cellH > 0.0f && layout.rows > 0;
    check(setupOk, "I0 会话在位且网格度量可用（cellW=" + std::to_string(cellW) +
                       " cellH=" + std::to_string(cellH) + "）");
    if (!setupOk) {
        runtime.shutdown();
        probe::terminateWindowBackend();
        return 1;
    }

    const core::dsl::Element* row0Elem = uiPtr->find("term.grid.row.0");
    const bool hasRow = row0Elem != nullptr;
    const float row0X = hasRow ? row0Elem->frame.x : 0.0f;
    const float row0Y = hasRow ? row0Elem->frame.y : 0.0f;
    const core::dsl::Element* img = uiPtr->find("term.img.1.1.7");
    check(hasRow, "I1 首行容器在位（几何参照系）");
    check(img != nullptr, "I2 内联图片元素 term.img.1.1.7 存在");
    if (hasRow && img != nullptr) {
        check(nearEq(img->frame.x, row0X + 3.0f * cellW),
              "I3 图片 x = 3×cellW（实测=" + std::to_string(img->frame.x) +
                  " 期望=" + std::to_string(row0X + 3.0f * cellW) + "）");
        check(nearEq(img->frame.y, row0Y),
              "I4 图片 y 贴第 0 行（实测=" + std::to_string(img->frame.y) +
                  " 期望=" + std::to_string(row0Y) + "）");
        check(nearEq(img->frame.width, 2.0f * cellW) && nearEq(img->frame.height, cellH),
              "I5 图片尺寸 = columns/rows×cell（实测=" +
                  std::to_string(img->frame.width) + "×" +
                  std::to_string(img->frame.height) + "）");
    }

    const std::filesystem::path cached =
        core::paths::appDataDir() / "cache" / "terminal-images" / "s1_i1_g1.png";
    std::ifstream in(cached, std::ios::binary);
    uint8_t head[8] = {0};
    if (in) in.read(reinterpret_cast<char*>(head), sizeof head);
    bool pngMagic = true;
    for (size_t i = 0; i < sizeof head; ++i) pngMagic = pngMagic && head[i] == kPng2x2[i];
    check(in.good() && pngMagic, "I6 缓存文件按魔数落盘 .png：" + cached.string());
    if (img != nullptr) {
        check(img->imageSource == core::paths::toUtf8(cached),
              "I7 图元 source 指向缓存文件（实测=" + img->imageSource + "）");
    }

    runtime.shutdown();
    probe::terminateWindowBackend();
    if (g_failures > 0) {
        std::cout << "FAILURES=" << g_failures << "\n";
        return 1;
    }
    std::cout << "ALL PASS\n";
    return 0;
}
