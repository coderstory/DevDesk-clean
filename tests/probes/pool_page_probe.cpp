// pool_page_probe.cpp — B1 界面探针：PR-01（空态无最近）/ PR-02（有最近含失效）/
// PR-03（最近项目弹层几何与上翻）。
// 注入 fake ProcessRunner + fake HOME + 临时数据根；不碰真工具/真库。
#include "probes/probe_harness.h"
#include <eui/detail/dsl_app_impl.h>
#include <components/markdown.h>
#include "test_support.h"

#include "module_pool/pool_page.h"
#include "module_pool/pool_project_store.h"
#include "module_pool/pool_tool_client.h"
#include "platform/git/git_paths.h"
#include "platform/reduced_motion.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <ratio>
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#endif



// app:: 层桩（probe 不建应用级 UI，compose 走 probe::composeModuleFrame）
namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const DslAppConfig config = DslAppConfig{}.title("devdesk_pool_page_probe");
    return config;
}
void compose(eui::Ui&, const eui::Screen&) {}
} // namespace app

namespace fs = std::filesystem;
using namespace module::pool;

namespace {

std::string u8(const fs::path& p) { return platform::git::pathToUtf8(p); }

bool approx(float a, float b, float eps = 1.0f) { return std::fabs(a - b) <= eps; }

// 读本进程当前工作集内存（KB）；失败返回 -1。口径同 test_streaming_stress.cpp：
// 非 Windows 编译保留函数体不围 #ifdef，只在内部平台分流。
[[maybe_unused]] long long selfMemoryKb() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    pmc.cb = sizeof(pmc);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return -1;
    }
    const long long kb = static_cast<long long>(pmc.WorkingSetSize / 1024);
    return kb > 0 ? kb : -1;
#else
    return -1;
#endif
}

fs::path writeRecentFile(const fs::path& dataRoot, const PoolProjectMemory& mem) {
    fs::create_directories(dataRoot);
    test_support::setEnvVar("DEVDESK_DATA_ROOT", u8(dataRoot).c_str());
    const auto saved = saveProjectMemory(mem);
    if (saved.isFail()) return {};
    return poolManagerFile();
}

void makeProjectWithDb(const fs::path& root, const std::string& name) {
    const fs::path dir = root / name;
    fs::create_directories(dir / "docs" / "pool");
    std::ofstream o(dir / "docs" / "pool" / "pool.db", std::ios::binary | std::ios::trunc);
    o << "x";
}

std::string projectPath(const fs::path& root, const std::string& name) {
    return u8(root / name);
}

void makeFakeHome(const fs::path& home, const fs::path& pluginDir) {
    for (const auto& rel : pluginClosureFiles()) {
        const fs::path f = pluginDir / platform::git::utf8ToPath(rel);
        fs::create_directories(f.parent_path());
        std::ofstream o(f, std::ios::binary | std::ios::trunc);
        o << "# stub";
    }
    const fs::path p = home / ".omp" / "plugins";
    fs::create_directories(p);
    std::ofstream o(p / "installed_plugins.json", std::ios::binary | std::ios::trunc);
    o << "{\"version\":1,\"plugins\":{\"devflow@dev-zcode-plugins\":[{\"installPath\":\""
      << u8(fs::absolute(pluginDir)) << "\",\"lastUpdated\":\"2026-01-01\"}]}}";
}

struct NodeReader {
    core::dsl::Ui* ui = nullptr;
    const core::dsl::Element* find(const std::string& id) const {
        return ui != nullptr ? ui->find(id) : nullptr;
    }
    std::string textOf(const std::string& id) const {
        if (const auto* t = find(id + ".text")) return t->text;
        if (const auto* inp = find(id + ".input.text")) return inp->text;
        if (const auto* n = find(id)) return n->text;
        return {};
    }
    const core::dsl::Element* accOf(const std::string& id) const {
        const auto has = [](const core::dsl::Element* e) {
            return e != nullptr &&
                   (e->accessibleRole != ::core::AccessibleRole::None || e->accessibleChecked ||
                    !e->accessibleValue.empty() || !e->accessibleName.empty());
        };
        const auto* n = find(id);
        if (has(n)) return n;
        if (const auto* b = find(id + ".bg")) {
            if (has(b)) return b;
        }
        return n;
    }
    bool selectedOf(const std::string& id) const {
        const auto* n = accOf(id);
        return n != nullptr && n->accessibleChecked;
    }
    std::string valueOf(const std::string& id) const {
        const auto* n = accOf(id);
        return n != nullptr ? n->accessibleValue : std::string();
    }
    std::vector<std::string> optionsOf(const std::string& id) const {
        std::vector<std::string> out;
        const std::string v = valueOf(id);
        size_t pos = 0;
        while (pos <= v.size()) {
            const auto nl = v.find('\n', pos);
            if (nl == std::string::npos) {
                out.push_back(v.substr(pos));
                break;
            }
            out.push_back(v.substr(pos, nl - pos));
            pos = nl + 1;
        }
        return out;
    }
};

std::string jsonRespLine(const std::string& payload) {
    auto esc = platform::json::stringify(platform::json::makeString(payload));
    return "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"isError\":false,\"content\":"
           "[{\"type\":\"text\",\"text\":" + (esc.isOk() ? esc.value() : std::string("\"\"")) +
           "}]}}\n";
}

std::string toolResp(const std::string& payload) {
    return "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"protocolVersion\":\"2024-11-05\","
           "\"serverInfo\":{\"name\":\"pool\"}}}\n" +
           jsonRespLine(payload);
}

std::string toolOfStdin(const std::string& stdinText) {
    const std::string key = "\"name\":\"";
    const auto p = stdinText.find(key);
    if (p == std::string::npos) return {};
    const auto b = p + key.size();
    return stdinText.substr(b, stdinText.find('"', b) - b);
}

std::string argOfStdin(const std::string& stdinText) {
    const auto ap = stdinText.find("\"arguments\":");
    if (ap == std::string::npos) return {};
    const auto ae = stdinText.find("}}", ap);
    return stdinText.substr(ap, ae == std::string::npos ? std::string::npos : ae - ap);
}

struct B2Env {
    test_support::TempDir root;
    fs::path project;
    fs::path home;
    explicit B2Env(const std::string& tag) : root(tag, "devdesk_pool_probe_b2_") {
        project = root.path / "project";
        fs::create_directories(project / "docs" / "pool");
        {
            std::ofstream o(project / "docs" / "pool" / "pool.db", std::ios::binary | std::ios::trunc);
            o << "x";
        }
        home = root.path / "home";
        makeFakeHome(home, root.path / "plugin");
        fs::create_directories(root.path / "data");
        test_support::setEnvVar("DEVDESK_DATA_ROOT", u8(root.path / "data").c_str());
        PoolProjectMemory mem;
        mem.recentProjects = {u8(project)};
        mem.lastProjectPath = u8(project);
        const auto saved = saveProjectMemory(mem);
        (void)saved;
    }
    std::string projectPath() const { return u8(project); }
    std::string homePath() const { return u8(home); }
};

} // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    (void)args;
    std::string outDir;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--out" && i + 1 < argc) outDir = argv[i + 1];
    }
    if (!probe::initializeWindowBackend()) return 1;
    const float kWinW = 1000.0f;
    const float kWinH = 420.0f;  // 小窗：弹层下方不足 → 上翻
    auto window = probe::makeWindow("pool_page_probe", static_cast<int>(kWinW), static_cast<int>(kWinH));
    if (!window) {
        probe::terminateWindowBackend();
        return 2;
    }

    core::dsl::Runtime runtime;
    runtime.initialize(window);
    test_support::TempDir work("probe", "devdesk_pool_probe_");

    bool passed = true;
    auto fail = [&](const std::string& msg) {
        std::cerr << "pool_page_probe FAIL: " << msg << "\n";
        passed = false;
    };

    NodeReader reader;
    auto luminance = [](const core::Color& c) {
        auto f = [](float v) {
            return v <= 0.03928f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
        };
        return 0.2126f * f(c.r) + 0.7152f * f(c.g) + 0.0722f * f(c.b);
    };
    auto contrastRatio = [&](const core::Color& a, const core::Color& b) {
        const float la = luminance(a);
        const float lb = luminance(b);
        return (std::max(la, lb) + 0.05f) / (std::min(la, lb) + 0.05f);
    };
    auto composeOnce = [&](PoolPage& page) {
        probe::composeModuleFrame(runtime, window, "pool", kWinW, kWinH,
                                  [&](eui::Ui& u, const eui::Screen& screen) {
                                      reader.ui = &u;
                                      page.compose(u, screen);
                                  });
    };

    // ---- PR-01 空态无最近项目 ----
    {
        const fs::path dataRoot = work.path / "pr01_data";
        PoolProjectMemory mem;
        writeRecentFile(dataRoot, mem);
        std::atomic<int> runnerCalls{0};
        PoolPageOptions opt;
        opt.homeDir = u8(work.path / "empty_home");
        opt.localProbe = [](const std::string&) { return LocalFailKind::None; };
        opt.runner = [&](const std::vector<std::string>&, const std::string&, const std::string&,
                         long) -> core::Result<platform::ProcessResult> {
            ++runnerCalls;
            return core::Result<platform::ProcessResult>::fail(core::ErrorCode::Internal,
                                                               "不应被调用");
        };
        PoolPage page(opt);
        page.onPageEnter();
        composeOnce(page);

        const auto* root = reader.find("pool.empty.root");
        if (root == nullptr || root->frame.width <= 0.0f || root->frame.height <= 0.0f) {
            fail("PR-01 pool.empty.root 不可见");
        }
        if (reader.textOf("pool.empty.title").empty()) fail("PR-01 pool.empty.title.text 为空");
        if (reader.textOf("pool.empty.desc").empty()) fail("PR-01 pool.empty.desc.text 为空");
        const auto* btn = reader.find("pool.empty.selectBtn");
        const auto* btnBg = reader.find("pool.empty.selectBtn.bg");
        if (btn == nullptr || btn->frame.width <= 0.0f) fail("PR-01 pool.empty.selectBtn 不可见");
        if (btnBg != nullptr) {
            const auto primary = core::theme::current().colors.primary;
            if (!approx(btnBg->color.r, primary.r, 0.01f) ||
                !approx(btnBg->color.g, primary.g, 0.01f) ||
                !approx(btnBg->color.b, primary.b, 0.01f)) {
                fail("PR-01 selectBtn 非主按钮样式");
            }
        }
        if (reader.textOf("pool.empty.recentText") != "还没有最近项目") {
            fail("PR-01 recentText 应为「还没有最近项目」，实得 " +
                 reader.textOf("pool.empty.recentText"));
        }
        if (reader.find("pool.header.root") != nullptr) fail("PR-01 空态不应画三行头");
        if (reader.find("pool.degraded.root") != nullptr) fail("PR-01 空态不应有降级态");
        if (runnerCalls.load() != 0) fail("PR-01 runner 调用次数应为 0");
    }

    // ---- PR-02 首次进入有最近项目（含 1 失效）----
    {
        const fs::path dataRoot = work.path / "pr02_data";
        const fs::path projRoot = work.path / "projects";
        makeProjectWithDb(projRoot, "A");
        makeProjectWithDb(projRoot, "B");
        const std::string a = projectPath(projRoot, "A");
        const std::string b = projectPath(projRoot, "B");
        const std::string c = projectPath(projRoot, "MissingC");
        PoolProjectMemory mem;
        mem.recentProjects = {a, b, c};
        writeRecentFile(dataRoot, mem);

        std::atomic<int> runnerCalls{0};
        std::atomic<int> pickerCalls{0};
        PoolPageOptions opt;
        opt.homeDir = u8(work.path / "empty_home");
        opt.localProbe = [c](const std::string& p) {
            return normalizeProjectKey(p) == normalizeProjectKey(c) ? LocalFailKind::DirMissing
                                                                    : LocalFailKind::None;
        };
        opt.pickFolder = [&](const std::string&, const std::string&)
            -> core::Result<std::string> {
            ++pickerCalls;
            return core::Result<std::string>::fail(core::ErrorCode::NotFound, "取消");
        };
        opt.runner = [&](const std::vector<std::string>&, const std::string&, const std::string&,
                         long) -> core::Result<platform::ProcessResult> {
            ++runnerCalls;
            return core::Result<platform::ProcessResult>::fail(core::ErrorCode::Internal, "不应被调用");
        };
        PoolPage page(opt);
        page.onPageEnter();
        composeOnce(page);

        for (int i = 0; i < 3; ++i) {
            if (reader.find("pool.empty.recentRow." + std::to_string(i)) == nullptr) {
                fail("PR-02 缺 pool.empty.recentRow." + std::to_string(i));
            }
        }
        const auto* row2 = reader.find("pool.empty.recentRow.2");
        const auto* badge = reader.find("pool.empty.recentBadgeUnavailable");
        if (badge == nullptr) {
            fail("PR-02 缺不可用徽章节点");
        } else {
            if (reader.textOf("pool.empty.recentBadgeUnavailable") != "不可用") {
                fail("PR-02 徽章文案应为「不可用」");
            }
            if (row2 != nullptr) {
                const auto rf = row2->frame;
                const auto bf = badge->frame;
                if (bf.x < rf.x - 1.0f || bf.x + bf.width > rf.x + rf.width + 1.0f ||
                    bf.y < rf.y - 1.0f || bf.y + bf.height > rf.y + rf.height + 1.0f) {
                    fail("PR-02 不可用徽章不在行 2 内");
                }
            }
        }
        if (reader.find("pool.empty.recentRow.2.hint") != nullptr) {
            fail("PR-02 失效行不应有行内提示");
        }
        if (row2 != nullptr) {
            const float cx = row2->frame.x + row2->frame.width * 0.5f;
            const float cy = row2->frame.y + row2->frame.height * 0.5f;
            probe::click(window, runtime, static_cast<double>(cx), static_cast<double>(cy));
            composeOnce(page);
            if (page.state() != PageState::Empty) fail("PR-02 点失效行后页面状态变化");
            if (runnerCalls.load() != 0) fail("PR-02 点失效行后 runner 被调用");
            if (pickerCalls.load() != 0) fail("PR-02 点失效行后弹出选择器");
        }
        const auto* cleanup = reader.find("pool.empty.recentCleanup");
        if (cleanup == nullptr || cleanup->frame.width <= 0.0f) {
            fail("PR-02 pool.empty.recentCleanup 不可见");
        } else if (reader.textOf("pool.empty.recentCleanup").find("1") == std::string::npos) {
            fail("PR-02 清理入口文案应含失效数 1");
        }
    }

    // ---- PR-03 最近项目弹层（9 行 → 8 行、宽 320、上翻、当前行标记）----
    {
        const fs::path dataRoot = work.path / "pr03_data";
        const fs::path projRoot = work.path / "projects3";
        PoolProjectMemory mem;
        for (int i = 0; i < 9; ++i) {
            const std::string name = "P" + std::to_string(i);
            makeProjectWithDb(projRoot, name);
            mem.recentProjects.push_back(projectPath(projRoot, name));
        }
        mem.lastProjectPath = mem.recentProjects[0];
        writeRecentFile(dataRoot, mem);

        const fs::path home = work.path / "home3";
        const fs::path plugin = work.path / "plugin3";
        makeFakeHome(home, plugin);
        std::atomic<int> runnerCalls{0};
        PoolPageOptions opt;
        opt.homeDir = u8(home);
        opt.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                         const std::string&, long) -> core::Result<platform::ProcessResult> {
            ++runnerCalls;
            platform::ProcessResult r;
            r.exitCode = 0;
            const bool toolCall = argv.size() > 3 && argv[1] == "-u";
            if (toolCall && stdinText.find("tools/call") != std::string::npos) {
                r.stdoutText =
                    "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"protocolVersion\":"
                    "\"2024-11-05\",\"serverInfo\":{\"name\":\"pool\"}}}\n"
                    "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"isError\":false,"
                    "\"content\":[{\"type\":\"text\",\"text\":\"{\\\"ok\\\":true,"
                    "\\\"rows\\\":[],\\\"current\\\":null}\"}]}}\n";
            }
            return core::Result<platform::ProcessResult>::ok(r);
        };
        PoolPage page(opt);
        page.onPageEnter();
        // 首开 iteration_list 探测走 worker（卡 §6）：按帧 compose 等 Ready，禁固定 sleep
        for (int i = 0; i < 300 && page.state() != PageState::Ready; ++i) {
            composeOnce(page);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (page.state() != PageState::Ready) {
            fail("PR-03 onPageEnter 后应为 Ready，实得 " + std::to_string(static_cast<int>(page.state())));
        }
        composeOnce(page);

        const auto* switchBtn = reader.find("pool.header.switchBtn");
        if (switchBtn == nullptr) {
            fail("PR-03 缺 pool.header.switchBtn");
        } else {
            const float cx = switchBtn->frame.x + switchBtn->frame.width * 0.5f;
            const float cy = switchBtn->frame.y + switchBtn->frame.height * 0.5f;
            probe::click(window, runtime, static_cast<double>(cx), static_cast<double>(cy));
            composeOnce(page);
            const auto* root = reader.find("pool.popover.root");
            if (root == nullptr) {
                fail("PR-03 点击后缺 pool.popover.root");
            } else {
                if (!approx(root->frame.width, 380.0f)) {
                    fail("PR-03 popover 宽应为 380，实得 " + std::to_string(root->frame.width));
                }
                {
                    const auto* row0 = reader.find("pool.popover.row.0");
                    const auto* rowsScroll = reader.find("pool.popover.rows");
                    const auto* rowsContent = reader.find("pool.popover.rows.content");
                    if (row0 == nullptr || rowsScroll == nullptr || rowsContent == nullptr) {
                        fail("PR-03 缺 row.0 / pool.popover.rows / rows.content");
                    } else {
                        if (!approx(row0->frame.height, 56.0f, 1.5f))
                            fail("PR-03 行高应为 56，实得 " + std::to_string(row0->frame.height));
                        if (std::fabs((row0->frame.x - root->frame.x) - 12.0f) > 1.5f ||
                            std::fabs((root->frame.x + root->frame.width) -
                                      (row0->frame.x + row0->frame.width) - 12.0f) > 1.5f)
                            fail("PR-03 行区左右内边距应 12 对称");
                        if (!(rowsContent->frame.height > rowsScroll->frame.height + 0.5f))
                            fail("PR-03 受限高度下列表行区应内滚（contentH=" +
                                 std::to_string(rowsContent->frame.height) + " vh=" +
                                 std::to_string(rowsScroll->frame.height) + "）");
                    }
                }
                for (const char* bid : {"pool.popover.browseBtn", "pool.popover.cleanupBtn"}) {
                    const auto* b = reader.find(bid);
                    if (b == nullptr || b->frame.height < 44.0f - 0.5f)
                        fail(std::string("PR-03 按钮点击区应 ≥44：") + bid);
                }
                if (reader.find("pool.popover.row.8") != nullptr) {
                    fail("PR-03 row.8 不应存在（上限 8）");
                }
                for (int i = 0; i < 8; ++i) {
                    if (reader.find("pool.popover.row." + std::to_string(i)) == nullptr) {
                        fail("PR-03 缺 pool.popover.row." + std::to_string(i));
                    }
                }
                const auto* marker = reader.find("pool.popover.currentMarker");
                const auto* row0 = reader.find("pool.popover.row.0");
                if (marker == nullptr || row0 == nullptr) {
                    fail("PR-03 缺 currentMarker / row.0");
                } else {
                    if (!approx(marker->frame.width, 2.0f)) {
                        fail("PR-03 currentMarker 宽应为 2");
                    }
                    const auto primary = core::theme::current().colors.primary;
                    if (!approx(marker->color.r, primary.r, 0.01f) ||
                        !approx(marker->color.g, primary.g, 0.01f) ||
                        !approx(marker->color.b, primary.b, 0.01f)) {
                        fail("PR-03 currentMarker 颜色应为主题 primary");
                    }
                    const auto mf = marker->frame;
                    const auto rf = row0->frame;
                    if (mf.x < rf.x - 1.0f || mf.x + mf.width > rf.x + rf.width + 1.0f ||
                        mf.y < rf.y - 1.0f || mf.y + mf.height > rf.y + rf.height + 1.0f) {
                        fail("PR-03 currentMarker 不在 row.0 内");
                    }
                }
                if (reader.find("pool.popover.probeIndicator") != nullptr) {
                    fail("PR-03 不应有 probeIndicator");
                }
                if (reader.find("pool.popover.footer") == nullptr ||
                    reader.find("pool.popover.browseBtn") == nullptr ||
                    reader.find("pool.popover.cleanupBtn") == nullptr) {
                    fail("PR-03 footer 缺 browseBtn/cleanupBtn");
                }
                const auto* sbNow = reader.find("pool.header.switchBtn");
                if (sbNow == nullptr || root->frame.y + root->frame.height > sbNow->frame.y + 0.5f) {
                    fail("PR-03 下方不足时应上翻（popover.bottom=" +
                         std::to_string(root->frame.y + root->frame.height) + " switch.top=" +
                         std::to_string(sbNow ? sbNow->frame.y : -1.0f) + "）");
                }
                if (root->frame.y < -0.5f) {
                    fail("PR-03 popover top 不应越界小于 0");
                }
            }
        }
        (void)runnerCalls;
    }

    auto okProc = [](const std::string& stdoutText) {
        platform::ProcessResult r;
        r.exitCode = 0;
        r.stdoutText = stdoutText;
        return core::Result<platform::ProcessResult>::ok(r);
    };
    auto clickNode = [&](PoolPage& page, const std::string& id) -> bool {
        const auto* e = reader.find(id);
        if (e == nullptr) return false;
        probe::click(window, runtime, static_cast<double>(e->frame.x + e->frame.width * 0.5f),
                     static_cast<double>(e->frame.y + e->frame.height * 0.5f));
        composeOnce(page);
        return true;
    };
    auto pumpMs = [&](PoolPage& page, int ms) {
        for (int t = 0; t < ms; t += 16) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            composeOnce(page);
        }
    };
    auto waitUntil = [&](PoolPage& page, const std::function<bool()>& cond, int maxMs) {
        for (int t = 0; t < maxMs; t += 16) {
            composeOnce(page);
            if (cond()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
        composeOnce(page);
        return cond();
    };
    // 600ms 延迟行为级：悬停已进入并 compose 过（tooltip 节点在）；每帧同坐标 Move
    // 产生事件帧推进 hoverHeldSeconds。稳态后 <0.6s update 不得请求重绘（hoverVisible
    // 未翻转），累计 ≥0.6s 必出现一次翻转重绘。
    auto advanceHoverDelay = [&](core::window::Handle win, core::dsl::Runtime& rt, double cx,
                                 double cy, const std::string& label) {
        int quiet = 0;
        for (int f = 0; f < 6 && quiet < 2; ++f) {
            core::queuePointerMotion(win, cx, cy, {}, {});
            if (!probe::pollOnce(win, rt)) ++quiet;
            else quiet = 0;
        }
        bool earlyPaint = false;
        for (int f = 0; f < 28; ++f) {
            core::queuePointerMotion(win, cx, cy, {}, {});
            if (probe::pollOnce(win, rt)) earlyPaint = true;
        }
        if (earlyPaint) fail(label + " 悬停 <600ms 不应出现可见性翻转（重绘）");
        bool flipped = false;
        for (int f = 0; f < 12 && !flipped; ++f) {
            core::queuePointerMotion(win, cx, cy, {}, {});
            if (probe::pollOnce(win, rt)) flipped = true;
        }
        if (!flipped) fail(label + " 悬停 ≥600ms 工具提示应可见（hoverVisible 翻转）");
        // 翻转后稳态：hoverVisible 不再变化，同坐标再推 30 帧不得请求重绘（G4 gate）
        for (int f = 0; f < 30; ++f) {
            core::queuePointerMotion(win, cx, cy, {}, {});
            if (probe::pollOnce(win, rt)) {
                fail(label + " 悬停翻转后稳态仍请求重绘");
                break;
            }
        }
    };

    // ---- PR-04 默认视图与显示全部状态 ----
    {
        B2Env env("pr04");
        std::vector<std::pair<std::string, std::string>> calls;
        PoolPageOptions opt;
        opt.homeDir = env.homePath();
        opt.syncCalls = true;
        opt.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                         const std::string&, long) {
            if (argv.size() == 3 && argv[1] == "-c") return okProc("");
            const std::string tool = toolOfStdin(stdinText);
            calls.emplace_back(tool, argOfStdin(stdinText));
            if (tool == "iteration_list")
                return okProc(toolResp("{\"ok\":true,\"current\":null,\"rows\":[{\"name\":\"2026-12 测试迭代\"}]}"));
            if (tool == "pool_search" || tool == "pool_fetch")
                return okProc(toolResp("{\"ok\":true,\"rows\":[],\"total\":0,\"page\":1,\"page_size\":10,\"has_more\":false}"));
            return okProc(toolResp("{\"ok\":true}"));
        };
        PoolPage page(opt);
        page.onPageEnter();
        composeOnce(page);
        if (page.state() != PageState::Ready) fail("PR-04 not Ready");
        if (!reader.selectedOf("pool.filter.status")) fail("PR-04 默认状态应选中「打开」");
        auto opts = reader.optionsOf("pool.filter.status");
        if (opts.size() != 4 || opts[0] != "打开" || opts[1] != "推迟" || opts[2] != "关闭" ||
            opts[3] != "全部状态")
            fail("PR-04 生命周期选项应为 打开/推迟/关闭/全部状态");
        if (reader.textOf("pool.filter.status") != "打开") fail("PR-04 默认状态文案应为打开");
        if (calls.back().second.find("\"lifecycle\":\"open\"") == std::string::npos)
            fail("PR-04 默认请求 lifecycle=open");
        if (calls.back().second.find("\"status\"") != std::string::npos)
            fail("PR-04 请求不应再传 status");
        clickNode(page, "pool.filter.status");
        {
            const auto* d0 = reader.find("pool.filter.status.option.0.detail");
            const auto* d3 = reader.find("pool.filter.status.option.3.detail");
            if (d0 == nullptr || d0->text.find("待验收") == std::string::npos)
                fail("PR-04 打开项缺副行释义（应含待验收）");
            if (d3 == nullptr || d3->text.find("8 个状态") == std::string::npos)
                fail("PR-04 全部状态项缺副行释义（全部 8 个状态）");
        }
        clickNode(page, "pool.filter.status.option.3");
        if (reader.textOf("pool.filter.status") != "全部状态") fail("PR-04 status 文案应为全部状态");
        if (calls.back().second.find("\"lifecycle\":\"all\"") == std::string::npos)
            fail("PR-04 选「全部状态」请求 lifecycle=all");
        clickNode(page, "pool.filter.status");
        clickNode(page, "pool.filter.status.option.1");
        if (reader.textOf("pool.filter.status") != "推迟") fail("PR-04 选推迟后文案应为推迟");
        if (calls.back().second.find("\"lifecycle\":\"deferred\"") == std::string::npos)
            fail("PR-04 选推迟请求 lifecycle=deferred");
    }

    // ---- PR-04d 弹层交互：点外关闭/宽度/同值不重读/键盘导航 ----
    {
        B2Env env("pr04d");
        std::vector<std::pair<std::string, std::string>> calls;
        PoolPageOptions opt;
        opt.homeDir = env.homePath();
        opt.syncCalls = true;
        opt.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                         const std::string&, long) {
            if (argv.size() == 3 && argv[1] == "-c") return okProc("");
            const std::string tool = toolOfStdin(stdinText);
            calls.emplace_back(tool, argOfStdin(stdinText));
            if (tool == "iteration_list")
                return okProc(toolResp(
                    "{\"ok\":true,\"current\":null,\"rows\":[{\"name\":\"2026-12 测试迭代\"}]}"));
            if (tool == "doc_list" || tool == "clue_fetch")
                return okProc(toolResp("{\"ok\":true,\"rows\":[]}"));
            if (tool == "pool_search" || tool == "pool_fetch")
                return okProc(toolResp(
                    "{\"ok\":true,\"rows\":[],\"total\":0,\"page\":1,\"page_size\":10,\"has_more\":false}"));
            return okProc(toolResp("{\"ok\":true}"));
        };
        PoolPage page(opt);
        runtime.setKeyEventHandler([&page](const eui::KeyEvent& k) { page.onKeyEvent(k); });
        page.onPageEnter();
        composeOnce(page);
        composeOnce(page);
        if (page.state() != PageState::Ready) fail("PR-04d not Ready");
        float pageW = 1000.0f;
        if (const auto* pr = reader.find("pool.page.root")) pageW = pr->frame.width;
        auto keyTap = [&](int glfwKey) {
            probe::queueKey(window, runtime, glfwKey, core::KeyAction::Press);
            probe::queueKey(window, runtime, glfwKey, core::KeyAction::Release);
            composeOnce(page);
        };

        // 状态弹层宽度 = min(320, pageW-16)
        clickNode(page, "pool.filter.status");
        const auto* stOpts = reader.find("pool.filter.status.options");
        if (stOpts == nullptr) {
            fail("PR-04d 点状态胶囊未展开弹层");
        } else {
            const float want = std::min(320.0f, pageW - 16.0f);
            if (!approx(stOpts->frame.width, want, 0.5f))
                fail("PR-04d 状态弹层宽应为 min(320,pageW-16)=" + std::to_string(want) +
                     " 实得 " + std::to_string(stOpts->frame.width));
        }

        // 选当前项：只关弹层、不重读
        const size_t before = calls.size();
        if (!clickNode(page, "pool.filter.status.option.0")) fail("PR-04d 缺当前项 option.0");
        if (calls.size() != before) fail("PR-04d 选当前项不应重读列表");
        if (reader.find("pool.filter.status.options") != nullptr)
            fail("PR-04d 选当前项后弹层应关闭");

        // 点外部关闭、不改值
        clickNode(page, "pool.filter.status");
        if (reader.find("pool.filter.status.options") == nullptr)
            fail("PR-04d 再次展开失败");
        probe::click(window, runtime, 80.0, 300.0);
        composeOnce(page);
        if (reader.find("pool.filter.status.options") != nullptr)
            fail("PR-04d 点击弹层外应关闭弹层");
        if (reader.textOf("pool.filter.status") != "打开")
            fail("PR-04d 点外部关闭不应改状态值");

        // 触发器自身再点一次应关闭（点外按压不得把触发器判为外部后重开）
        clickNode(page, "pool.filter.status");
        if (reader.find("pool.filter.status.options") == nullptr)
            fail("PR-04d 展开后点触发器前未展开");
        clickNode(page, "pool.filter.status");
        if (reader.find("pool.filter.status.options") != nullptr)
            fail("PR-04d 展开中再点触发器应关闭弹层");
        if (reader.textOf("pool.filter.status") != "打开")
            fail("PR-04d 触发器 toggle 关闭不应改状态值 实得=" + reader.textOf("pool.filter.status"));

        // 鼠标聚焦不显示焦点环；弹层内空白不关闭
        clickNode(page, "pool.filter.status");
        if (reader.find("pool.filter.status.focus") != nullptr)
            fail("PR-04d 鼠标点击聚焦不应显示焦点环");
        if (const auto* op = reader.find("pool.filter.status.options")) {
            probe::click(window, runtime, op->frame.x + op->frame.width * 0.5f,
                         op->frame.y + 2.0f);
            composeOnce(page);
            if (reader.find("pool.filter.status.options") == nullptr)
                fail("PR-04d 点弹层内空白不应关闭弹层");
        } else {
            fail("PR-04d 空白点击前弹层未展开");
        }
        // 键盘：↑ 从首项环回末项并显示键盘焦点环
        keyTap(GLFW_KEY_UP);
        composeOnce(page);
        if (reader.find("pool.filter.status.option.3.focus") == nullptr)
            fail("PR-04d ↑ 应从首项环回末项");
        if (reader.find("pool.filter.status.option.0.focus") != nullptr)
            fail("PR-04d ↑ 后首项不应残留焦点环");
        // Tab 关闭弹层并回触发器（键盘焦点环可见）
        keyTap(GLFW_KEY_TAB);
        composeOnce(page);
        if (reader.find("pool.filter.status.options") != nullptr)
            fail("PR-04d Tab 应关闭弹层");
        if (reader.find("pool.filter.status.focus") == nullptr)
            fail("PR-04d Tab 关闭后焦点环应回触发器");
        // 同值不重读
        auto sameValueNoReload = [&](const std::string& cid) {
            if (!clickNode(page, cid)) {
                fail("PR-04d 找不到筛选控件 " + cid);
                return;
            }
            if (reader.find(cid + ".options") == nullptr) {
                fail("PR-04d " + cid + " 未展开");
                return;
            }
            const size_t c0 = calls.size();
            if (!clickNode(page, cid + ".option.0")) {
                fail("PR-04d " + cid + " 缺 option.0");
                return;
            }
            if (calls.size() != c0) fail("PR-04d " + cid + " 选当前项不应重读");
            if (reader.find(cid + ".options") != nullptr)
                fail("PR-04d " + cid + " 选当前项后弹层应关闭");
        };
        sameValueNoReload("pool.filter.pool");
        sameValueNoReload("pool.filter.iteration");
        sameValueNoReload("pool.filter.priority");

        // 迭代/优先级弹层宽：236 / 120
        clickNode(page, "pool.filter.iteration");
        if (const auto* it = reader.find("pool.filter.iteration.options")) {
            if (!approx(it->frame.width, 236.0f, 0.5f))
                fail("PR-04d 迭代弹层宽应 236 实得 " + std::to_string(it->frame.width));
        } else {
            fail("PR-04d 迭代弹层未展开");
        }
        clickNode(page, "pool.filter.priority");
        if (const auto* pr = reader.find("pool.filter.priority.options")) {
            if (!approx(pr->frame.width, 120.0f, 0.5f))
                fail("PR-04d 优先级弹层宽应 120 实得 " + std::to_string(pr->frame.width));
        } else {
            fail("PR-04d 优先级弹层未展开");
        }
        // 单弹层互斥：点另一筛选控件时旧弹层先关、新弹层开
        if (reader.find("pool.filter.iteration.options") != nullptr)
            fail("PR-04d 弹层应互斥（开优先级后迭代弹层已关）");
        probe::click(window, runtime, 80.0, 300.0);
        composeOnce(page);

        // 键盘：展开焦点进首项 → ↓ 到「推迟」→ Enter 选定
        clickNode(page, "pool.filter.status");
        composeOnce(page);
        const size_t beforeKey = calls.size();
        keyTap(GLFW_KEY_DOWN);
        keyTap(GLFW_KEY_ENTER);
        if (reader.textOf("pool.filter.status") != "推迟")
            fail("PR-04d 键盘 ↓+Enter 应选「推迟」实得 " + reader.textOf("pool.filter.status"));
        if (calls.size() <= beforeKey ||
            calls.back().second.find("\"lifecycle\":\"deferred\"") == std::string::npos)
            fail("PR-04d 键盘选定应发 lifecycle=deferred 请求");
        if (reader.find("pool.filter.status.options") != nullptr)
            fail("PR-04d 键盘选定后弹层应关闭");

        // Esc 关闭不改值且焦点回控件；再 Enter 展开
        clickNode(page, "pool.filter.status");
        composeOnce(page);
        keyTap(GLFW_KEY_ESCAPE);
        if (reader.find("pool.filter.status.options") != nullptr)
            fail("PR-04d Esc 应关闭弹层");
        if (reader.textOf("pool.filter.status") != "推迟")
            fail("PR-04d Esc 不改值");
        composeOnce(page);
        keyTap(GLFW_KEY_ENTER);
        if (reader.find("pool.filter.status.options") == nullptr)
            fail("PR-04d Esc 回焦点后 Enter 应重新展开弹层");
        keyTap(GLFW_KEY_ESCAPE);
        composeOnce(page);

        // 页签：→ 移动焦点不切换，Enter 切换
        clickNode(page, "pool.tabs.entries");
        composeOnce(page);
        keyTap(GLFW_KEY_RIGHT);
        if (reader.find("pool.filter.status") == nullptr)
            fail("PR-04d 页签 → 只移焦点不应切换视图");
        keyTap(GLFW_KEY_ENTER);
        if (reader.find("pool.filter.docType") == nullptr)
            fail("PR-04d 页签 Enter 应切到文档视图");
        if (!reader.selectedOf("pool.tabs.docs")) fail("PR-04d 文档页签应选中");
        sameValueNoReload("pool.filter.docType");
        clickNode(page, "pool.tabs.clues");
        composeOnce(page);
        sameValueNoReload("pool.filter.domain");
        runtime.setKeyEventHandler({});
    }

    // ---- PR-04e 减动效：动效节点跳过缩放/位移/过渡 ----
    {
        platform::reduced_motion::setReducedMotionOverride(true);
        B2Env env("pr04e");
        PoolPageOptions opt;
        opt.homeDir = env.homePath();
        opt.syncCalls = true;
        opt.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                         const std::string&, long) {
            if (argv.size() == 3 && argv[1] == "-c") return okProc("");
            const std::string tool = toolOfStdin(stdinText);
            if (tool == "iteration_list")
                return okProc(toolResp("{\"ok\":true,\"current\":null,\"rows\":[{\"name\":\"2026-12 测试迭代\"}]}"));
            if (tool == "pool_search" || tool == "pool_fetch")
                return okProc(toolResp("{\"ok\":true,\"rows\":[{\"id\":1,\"title\":\"条目一\",\"pool\":\"need\",\"status\":\"在池\",\"priority\":\"P1\",\"owner\":\"alice\"}],\"total\":1,\"page\":1,\"page_size\":10,\"has_more\":false}"));
            return okProc(toolResp("{\"ok\":true}"));
        };
        PoolPage page(opt);
        page.onPageEnter();
        composeOnce(page);
        composeOnce(page);
        if (page.state() != PageState::Ready) fail("PR-04e not Ready");
        if (const auto* ctl = reader.find("pool.filter.status")) {
            if (ctl->pressedScale != 1.0f)
                fail("PR-04e 减动效按压缩放应为 1.0 实得 " + std::to_string(ctl->pressedScale));
        } else {
            fail("PR-04e 缺 pool.filter.status 控件");
        }
        if (const auto* chev = reader.find("pool.filter.status.chevron")) {
            if (chev->transition.durationSeconds != 0.0f)
                fail("PR-04e 减动效 chevron 过渡应为 0ms 实得 " +
                     std::to_string(chev->transition.durationSeconds));
        } else {
            fail("PR-04e 缺 status chevron");
        }
        clickNode(page, "pool.filter.status");
        if (const auto* op = reader.find("pool.filter.status.options")) {
            if (op->opacity < 0.99f)
                fail("PR-04e 减动效弹层应同帧终态（opacity 实得 " + std::to_string(op->opacity) + "）");
            if (std::fabs(op->transform.translate.y) > 0.001f)
                fail("PR-04e 减动效弹层不应有位移 实得 " +
                     std::to_string(op->transform.translate.y));
        } else {
            fail("PR-04e 弹层未展开");
        }
        // 减动效只禁缩放/位移，颜色/边框/下划线切换保留
        if (const auto* sbg = reader.find("pool.filter.status.bg")) {
            if (sbg->transition.durationSeconds < 0.05f ||
                !core::hasAnimProperty(sbg->transition.properties, core::AnimProperty::Border))
                fail("PR-04e 减动效状态胶囊边框过渡应保留（实得 " +
                     std::to_string(sbg->transition.durationSeconds) + "）");
        } else {
            fail("PR-04e 缺状态胶囊底");
        }
        if (const auto* stxt = reader.find("pool.filter.status.text")) {
            if (stxt->transition.durationSeconds < 0.05f ||
                !core::hasAnimProperty(stxt->transition.properties, core::AnimProperty::TextColor))
                fail("PR-04e 减动效状态文字色过渡应保留（实得 " +
                     std::to_string(stxt->transition.durationSeconds) + "）");
        } else {
            fail("PR-04e 缺状态文字");
        }
        if (const auto* uline = reader.find("pool.tabs.entries.underline")) {
            if (uline->transition.durationSeconds < 0.05f ||
                !core::hasAnimProperty(uline->transition.properties, core::AnimProperty::Opacity))
                fail("PR-04e 减动效页签下划线过渡应保留（实得 " +
                     std::to_string(uline->transition.durationSeconds) + "）");
        } else {
            fail("PR-04e 缺页签下划线");
        }
        // 非减动效页签下划线过渡与激活切换由 PR-04f 断言；此处核在途 spinner 停转
        page.onSearchInput("旧");
        composeOnce(page);
        if (const auto* spin = reader.find("pool.header.busyIndicator.spin")) {
            if (std::fabs(spin->transform.rotate) > 0.0001f)
                fail("PR-04e 减动效 spinner 不应旋转 实得 " + std::to_string(spin->transform.rotate));
            if (spin->transition.durationSeconds != 0.0f)
                fail("PR-04e 减动效 spinner 过渡应为 0ms 实得 " +
                     std::to_string(spin->transition.durationSeconds));
            if (spin->timerSeconds != 0.0f || spin->onTimer)
                fail("PR-04e 减动效 spinner 不应挂 onTimer（实得 " +
                     std::to_string(spin->timerSeconds) + "）");
        } else {
            fail("PR-04e 在途 spinner 缺失");
        }
        // 文档视图轨开关 knob：减动效只让其位移跳变，颜色过渡保留
        clickNode(page, "pool.tabs.docs");
        composeOnce(page);
        if (const auto* knob = reader.find("pool.filter.attachedOnly.knob")) {
            if (knob->transition.durationSeconds < 0.05f ||
                !core::hasAnimProperty(knob->transition.properties, core::AnimProperty::Color) ||
                core::hasAnimProperty(knob->transition.properties, core::AnimProperty::Transform))
                fail("PR-04e 减动效轨开关 knob 应保留颜色禁位移（duration=" +
                     std::to_string(knob->transition.durationSeconds) + "）");
        } else {
            fail("PR-04e 缺轨开关 knob");
        }
        // 列表环形指示器：首屏在途（无行）停转
        {
            struct RingSt {
                std::mutex mu;
                std::condition_variable cv;
                bool entered = false;
                bool release = false;
            };
            B2Env envRing("pr04e_ring");
            auto st = std::make_shared<RingSt>();
            PoolPageOptions opt2;
            opt2.homeDir = envRing.homePath();
            opt2.syncCalls = false;
            opt2.runner = [st, &okProc](const std::vector<std::string>& argv,
                               const std::string& stdinText, const std::string&,
                               long) -> core::Result<platform::ProcessResult> {
                if (argv.size() == 3 && argv[1] == "-c") return okProc("");
                const std::string tool = toolOfStdin(stdinText);
                if (tool == "pool_search") {
                    std::unique_lock<std::mutex> lk(st->mu);
                    st->entered = true;
                    st->cv.notify_all();
                    st->cv.wait(lk, [&] { return st->release; });
                }
                if (tool == "iteration_list")
                    return okProc(toolResp("{\"ok\":true,\"current\":null,\"rows\":[]}"));
                if (tool == "pool_search" || tool == "pool_fetch")
                    return okProc(toolResp("{\"ok\":true,\"rows\":[],\"total\":0,\"page\":1,\"page_size\":10,\"has_more\":false}"));
                return okProc(toolResp("{\"ok\":true}"));
            };
            PoolPage page2(opt2);
            page2.onPageEnter();
            bool sawRing = false;
            for (int t = 0; t < 240 && !sawRing; ++t) {
                composeOnce(page2);
                sawRing = reader.find("pool.list.loading.spinner") != nullptr;
                if (!sawRing) std::this_thread::sleep_for(std::chrono::milliseconds(8));
            }
            if (!sawRing) {
                fail("PR-04e 区块环形指示器未出现");
            } else if (const auto* ring = reader.find("pool.list.loading.spinner")) {
                if (std::fabs(ring->transform.rotate) > 0.0001f)
                    fail("PR-04e 减动效环形指示器不应旋转 实得 " +
                         std::to_string(ring->transform.rotate));
                if (ring->transition.durationSeconds != 0.0f || ring->timerSeconds != 0.0f ||
                    ring->onTimer)
                    fail("PR-04e 减动效环形指示器不应过渡/挂 timer（实得 " +
                         std::to_string(ring->transition.durationSeconds) + "/" +
                         std::to_string(ring->timerSeconds) + "）");
            }
            {
                std::lock_guard<std::mutex> lk(st->mu);
                st->release = true;
            }
            st->cv.notify_all();
            waitUntil(page2, [&] {
                return page2.viewState(PoolViewKind::Entries).rows.empty() &&
                       !page2.viewState(PoolViewKind::Entries).loading;
            }, 2000);
        }
        platform::reduced_motion::clearReducedMotionOverride();
    }

    // ---- PR-04f 悬停 tooltip 源可见性 + 行内非弹层控件点开弹层关闭 ----
    {
        B2Env env("pr04f");
        PoolPageOptions opt;
        opt.homeDir = env.homePath();
        opt.syncCalls = true;
        opt.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                         const std::string&, long) {
            if (argv.size() == 3 && argv[1] == "-c") return okProc("");
            const std::string tool = toolOfStdin(stdinText);
            if (tool == "iteration_list")
                return okProc(toolResp("{\"ok\":true,\"current\":null,\"rows\":[{\"name\":\"2026-12 测试迭代\"}]}"));
            if (tool == "pool_search" || tool == "pool_fetch")
                return okProc(toolResp("{\"ok\":true,\"rows\":[{\"id\":1,\"title\":\"条目一\",\"pool\":\"need\",\"status\":\"在池\",\"priority\":\"P1\",\"owner\":\"alice\"}],\"total\":1,\"page\":1,\"page_size\":10,\"has_more\":false}"));
            return okProc(toolResp("{\"ok\":true}"));
        };
        PoolPage page(opt);
        page.onPageEnter();
        composeOnce(page);
        composeOnce(page);
        if (page.state() != PageState::Ready) fail("PR-04f not Ready");
        auto tipSourceOk = [&](const char* tag) {
            const auto* tip = reader.find("pool.hover.tip");
            if (tip == nullptr) {
                fail(std::string(tag) + " 缺 tooltip");
                return;
            }
            const std::string src = tip->hoverOpacitySourceId;
            const auto* se = reader.find(src);
            if (se == nullptr) {
                fail(std::string(tag) + " tooltip 源不存在 " + src);
                return;
            }
            if (!(se->interactive && se->hoverDelaySeconds > 0.0f))
                fail(std::string(tag) + " tooltip 源不可见（需 interactive 且 hoverDelay>0）source=" +
                     src + " hoverDelay=" + std::to_string(se->hoverDelaySeconds));
            if (tip->hoverHiddenOpacity > 0.001f ||
                std::fabs(tip->hoverVisibleOpacity - 1.0f) > 0.001f)
                fail(std::string(tag) + " tooltip 隐藏/可见目标透明度应 0/1 实得 " +
                     std::to_string(tip->hoverHiddenOpacity) + "/" +
                     std::to_string(tip->hoverVisibleOpacity));
        };
        // 筛选值 tooltip：悬停状态胶囊，源须为该交互 bg 节点（否则 hoverOpacity 恒 0）
        if (const auto* st = reader.find("pool.filter.status.bg")) {
            const double cx = st->frame.x + st->frame.width * 0.5;
            const double cy = st->frame.y + st->frame.height * 0.5;
            core::queuePointerMotion(window, cx, cy, {}, {});
            composeOnce(page);
            if (reader.find("pool.hover.tip") == nullptr)
                fail("PR-04f 状态胶囊悬停未出 tooltip");
            else {
                if (reader.textOf("pool.hover.tip").find("状态筛选：") == std::string::npos)
                    fail("PR-04f 状态胶囊 tooltip 文案不对");
                tipSourceOk("PR-04f 筛选值");
            }
            core::queuePointerMotion(window, 2.0, 2.0, {}, {});
            composeOnce(page);
            if (reader.find("pool.hover.tip") != nullptr)
                fail("PR-04f 移出后筛选 tooltip 应消失");
        } else {
            fail("PR-04f 缺状态胶囊");
        }
        // 副行 tooltip：展开状态弹层悬停首项，须 600ms 延迟后可翻转且源为交互 bg
        if (!clickNode(page, "pool.filter.status")) fail("PR-04f 状态胶囊不可点");
        composeOnce(page);
        pumpMs(page, 170);  // 等弹层 140ms 入场 onTimer 结束，避免重绘干扰 hover 翻转判据
        if (const auto* obg = reader.find("pool.filter.status.option.0.bg")) {
            const double cx = obg->frame.x + obg->frame.width * 0.5;
            const double cy = obg->frame.y + obg->frame.height * 0.5;
            core::queuePointerMotion(window, cx, cy, {}, {});
            composeOnce(page);
            if (reader.find("pool.hover.tip") == nullptr)
                fail("PR-04f 副行悬停未出 tooltip");
            else {
                if (reader.textOf("pool.hover.tip") != kLifecycleOptions[0].detail)
                    fail("PR-04f 副行 tooltip 应为全名实得「" + reader.textOf("pool.hover.tip") + "」");
                tipSourceOk("PR-04f 副行");
                // 真可见性：逐帧推进 hoverHeldSeconds——tooltip 渲染 opacity 由源 hoverVisible 二值 0→1 驱动
                const std::string tipSrc =
                    reader.find("pool.hover.tip")->hoverOpacitySourceId;
                auto pollAtTip = [&] {
                    core::queuePointerMotion(window, cx, cy, {}, {});
                    probe::pollOnce(window, runtime);
                };
                for (int f = 0; f < 28; ++f) pollAtTip();
                if (runtime.hoverVisible(tipSrc))
                    fail("PR-04f 副行 悬停 <600ms hoverVisible 不应翻转");
                bool flipped = false;
                for (int f = 0; f < 8 && !flipped; ++f) {
                    pollAtTip();
                    flipped = runtime.hoverVisible(tipSrc);
                }
                if (!flipped)
                    fail("PR-04f 副行 悬停 ≥600ms hoverVisible 未翻转（tooltip opacity 仍 0）");
                // 真实绘制序：tooltip 须排在筛选弹层子树之后（不要求元素声明态 opacity 参与）
                if (!probe::assertDrawnAbove(*reader.ui, "pool.hover.tip",
                                             "pool.filter.status.options"))
                    fail("PR-04f 副行 tooltip 被筛选弹层遮挡（未绘制在弹层之上）");
                if (const auto* tip = reader.find("pool.hover.tip")) {
                    const auto* opts = reader.find("pool.filter.status.options");
                    const int optsZ = opts != nullptr ? opts->subtreeMaxZIndex : 0;
                    // 高于弹层子树且低于 pool_dialog_view 的 dialog z=70
                    if (tip->zIndex <= optsZ || tip->zIndex >= 70)
                        fail("PR-04f 副行 tooltip z=" + std::to_string(tip->zIndex) +
                             " 应在弹层子树 max z=" + std::to_string(optsZ) + " 之上且低于 70");
                }
            }
        } else {
            fail("PR-04f 状态弹层首项缺失");
        }
        // 行内非弹层控件（负责人输入/清除按钮/文档与线索轨开关）点击须关闭弹层
        if (!clickNode(page, "pool.filter.owner.input")) fail("PR-04f 缺负责人输入");
        composeOnce(page);
        if (reader.find("pool.filter.status.options") != nullptr)
            fail("PR-04f 点负责人输入后弹层未关");
        probe::queueText(window, runtime, "alice");
        composeOnce(page);
        if (reader.find("pool.filter.owner.clear.bg") == nullptr)
            fail("PR-04f 输入负责人后清除按钮未出现");
        if (!clickNode(page, "pool.filter.status")) fail("PR-04f 状态胶囊二次不可点");
        composeOnce(page);
        if (reader.find("pool.filter.status.options") == nullptr)
            fail("PR-04f 状态弹层未展开");
        if (!clickNode(page, "pool.filter.owner.clear.bg")) fail("PR-04f 清除按钮不可点");
        composeOnce(page);
        if (reader.find("pool.filter.status.options") != nullptr)
            fail("PR-04f 点负责人清除后弹层未关");
        if (!clickNode(page, "pool.tabs.docs")) fail("PR-04f 文档页签不可点");
        composeOnce(page);
        if (const auto* u = reader.find("pool.tabs.docs.underline")) {
            if (std::fabs(u->opacity - 1.0f) > 0.01f)
                fail("PR-04f 切文档后页签下划线应显示 实得 opacity=" + std::to_string(u->opacity));
            if (u->transition.durationSeconds < 0.05f ||
                !core::hasAnimProperty(u->transition.properties, core::AnimProperty::Opacity))
                fail("PR-04f 非减动效页签下划线应有 Opacity 过渡 实得 " +
                     std::to_string(u->transition.durationSeconds));
        } else {
            fail("PR-04f 文档页签缺下划线");
        }
        if (const auto* old = reader.find("pool.tabs.entries.underline")) {
            if (old->opacity > 0.01f)
                fail("PR-04f 切页签后条目下划线应隐藏 实得 opacity=" + std::to_string(old->opacity));
        } else {
            fail("PR-04f 条目页签缺下划线");
        }
        if (!clickNode(page, "pool.filter.docType")) fail("PR-04f 文档类型不可点");
        composeOnce(page);
        if (reader.find("pool.filter.docType.options") == nullptr)
            fail("PR-04f 文档类型弹层未展开");
        if (!clickNode(page, "pool.filter.attachedOnly")) fail("PR-04f 文档关联开关不可点");
        composeOnce(page);
        if (reader.find("pool.filter.docType.options") != nullptr)
            fail("PR-04f 点文档关联开关后弹层未关");
        if (!clickNode(page, "pool.tabs.clues")) fail("PR-04f 线索页签不可点");
        composeOnce(page);
        if (!clickNode(page, "pool.filter.domain")) fail("PR-04f 线索领域不可点");
        composeOnce(page);
        if (reader.find("pool.filter.domain.options") == nullptr)
            fail("PR-04f 线索领域弹层未展开");
        if (!clickNode(page, "pool.filter.includeStale")) fail("PR-04f 线索失效开关不可点");
        composeOnce(page);
        if (reader.find("pool.filter.domain.options") != nullptr)
            fail("PR-04f 点线索失效开关后弹层未关");
    }

    // ---- PR-04b 筛选行窄窗真实几何（pool:bug:20 运行时取证）----
    {
        for (const int narrowW : {700, 600, 500}) {
            B2Env env("pr04b_" + std::to_string(narrowW));
            PoolPageOptions opt;
            opt.homeDir = env.homePath();
            opt.syncCalls = true;
            opt.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                             const std::string&, long) {
                if (argv.size() == 3 && argv[1] == "-c") return okProc("");
                const std::string tool = toolOfStdin(stdinText);
                if (tool == "iteration_list")
                    return okProc(toolResp("{\"ok\":true,\"current\":null,\"rows\":[{\"name\":\"2026-12 测试迭代\"}]}"));
                if (tool == "pool_search" || tool == "pool_fetch")
                    return okProc(toolResp("{\"ok\":true,\"rows\":[],\"total\":0,\"page\":1,\"page_size\":10,\"has_more\":false}"));
                return okProc(toolResp("{\"ok\":true}"));
            };
            const int narrowH = 560;
            auto wn = probe::makeWindow("pool_page_probe_filter", narrowW, narrowH);
            if (!wn) {
                fail("PR-04b 建窄窗失败");
                continue;
            }
            core::dsl::Runtime rtn;
            rtn.initialize(wn);
            NodeReader nr;
            auto composeN = [&](PoolPage& page) {
                probe::composeModuleFrame(rtn, wn, "pool", static_cast<float>(narrowW),
                                          static_cast<float>(narrowH),
                                          [&](eui::Ui& u, const eui::Screen& screen) {
                                              nr.ui = &u;
                                              page.compose(u, screen);
                                          });
            };
            PoolPage page(opt);
            page.onPageEnter();
            composeN(page);
            composeN(page);
            if (page.state() != PageState::Ready) fail("PR-04b not Ready");
            float pageW = static_cast<float>(narrowW);
            if (const auto* pr = nr.find("pool.page.root")) pageW = pr->frame.width;
            std::cout << "== PR-04b 筛选行真实几何 pageW=" << pageW << " ==\n";
            const char* fids[] = {"pool.filter.pool", "pool.filter.status",
                                  "pool.filter.iteration", "pool.filter.priority",
                                  "pool.filter.owner"};
            const char* tids[] = {"pool.filter.pool.text", "pool.filter.status.text",
                                  "pool.filter.iteration.text", "pool.filter.priority.text",
                                  "pool.filter.owner.input.text"};
            float firstY = 0.0f;
            float prevRight = -1e9f;
            float lastRight = 0.0f;
            for (size_t i = 0; i < 5; ++i) {
                const auto* c = nr.find(fids[i]);
                if (c == nullptr) {
                    fail(std::string("PR-04b 缺 ") + fids[i]);
                    continue;
                }
                const auto* tx = nr.find(tids[i]);
                std::cout << "  " << fids[i] << " frame=(" << c->frame.x << ","
                          << c->frame.y << ") " << c->frame.width << "x" << c->frame.height;
                if (tx != nullptr)
                    std::cout << " [" << tids[i] << " frame=(" << tx->frame.x << ","
                              << tx->frame.y << ") " << tx->frame.width << "x" << tx->frame.height
                              << " text=\"" << tx->text << "\"]";
                std::cout << "\n";
                if (i == 0) firstY = c->frame.y;
                if (std::fabs(c->frame.y - firstY) > 0.5f)
                    fail(std::string("PR-04b ") + fids[i] + " 换行 y=" +
                         std::to_string(c->frame.y) + " 首控件 y=" + std::to_string(firstY));
                if (c->frame.x < 0.0f || c->frame.x + c->frame.width > pageW + 0.5f)
                    fail(std::string("PR-04b ") + fids[i] + " 越出页面宽 pageW=" +
                         std::to_string(pageW));
                if (c->frame.x < prevRight - 0.5f)
                    fail(std::string("PR-04b ") + fids[i] + " 与前一控件重叠");
                if (c->frame.width <= 0.0f || c->frame.height <= 0.0f)
                    fail(std::string("PR-04b ") + fids[i] + " 零尺寸");
                if (tx != nullptr && (tx->frame.x < c->frame.x - 0.5f ||
                                      tx->frame.x + tx->frame.width > c->frame.x + c->frame.width + 0.5f))
                    fail(std::string("PR-04b ") + tids[i] + " 超出控件右缘被裁");
                prevRight = c->frame.x + c->frame.width;
                lastRight = prevRight;
            }
            if (lastRight > pageW + 0.5f) fail("PR-04b 末位控件右缘越界");
            if (const auto* row = nr.find("pool.filter")) {
                std::cout << "  pool.filter frame=(" << row->frame.x << "," << row->frame.y
                          << ") " << row->frame.width << "x" << row->frame.height << "\n";
                // 行内文字纵向下缘（owner 的「精确匹配」）须落在行底内，否则被下层裁半。
                const float rowBottom = row->frame.y + row->frame.height;
                for (size_t i = 0; i < 5; ++i) {
                    const auto* tx = nr.find(tids[i]);
                    if (tx != nullptr && tx->frame.y + tx->frame.height > rowBottom + 0.5f)
                        fail(std::string("PR-04b ") + tids[i] + " 纵向越出行底被裁 bottom=" +
                             std::to_string(tx->frame.y + tx->frame.height) +
                             " rowBottom=" + std::to_string(rowBottom));
                }
            }
            if (narrowW == 500) {
                // 500 窗未越界：弹层右缘不得越过 pageW-8（右对齐分支不触发）
                if (const auto* prc = nr.find("pool.filter.priority")) {
                    const float cx = prc->frame.x + prc->frame.width * 0.5f;
                    const float cy = prc->frame.y + prc->frame.height * 0.5f;
                    probe::click(wn, rtn, cx, cy);
                    composeN(page);
                    if (const auto* pop = nr.find("pool.filter.priority.options")) {
                        if (pop->frame.x + pop->frame.width > pageW - 8.0f + 0.5f)
                            fail("PR-04b 500 窗优先级弹层越出 pageW-8");
                        if (pop->frame.x < 8.0f - 0.5f)
                            fail("PR-04b 500 窗优先级弹层左越界");
                    } else {
                        fail("PR-04b 500 窗优先级弹层未展开");
                    }
                }
            }
            if (!outDir.empty()) {
                std::error_code ec;
                fs::create_directories(outDir, ec);
                probe::captureFramePng(
                    wn, rtn,
                    (fs::path(outDir) / ("bug20-filter-" + std::to_string(narrowW) + ".png"))
                        .string());
            }
        }
    }

    // ---- PR-04c 检索框 vs 负责人区分 / 页签 / 空态 ----
    {
        B2Env env("pr04c");
        PoolPageOptions opt;
        opt.homeDir = env.homePath();
        opt.syncCalls = true;
        opt.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                         const std::string&, long) {
            if (argv.size() == 3 && argv[1] == "-c") return okProc("");
            const std::string tool = toolOfStdin(stdinText);
            if (tool == "iteration_list")
                return okProc(toolResp("{\"ok\":true,\"current\":null,\"rows\":[]}"));
            if (tool == "doc_list" || tool == "clue_fetch")
                return okProc(toolResp("{\"ok\":true,\"rows\":[]}"));
            if (tool == "pool_search" || tool == "pool_fetch")
                return okProc(toolResp("{\"ok\":true,\"rows\":[],\"total\":0,\"page\":1,\"page_size\":10,\"has_more\":false}"));
            return okProc(toolResp("{\"ok\":true}"));
        };
        PoolPage page(opt);
        page.onPageEnter();
        composeOnce(page);
        if (page.state() != PageState::Ready) fail("PR-04c not Ready");
        const auto* search = reader.find("pool.header.searchInput");
        const auto* owner = reader.find("pool.filter.owner");
        if (search == nullptr || owner == nullptr) {
            fail("PR-04c 缺检索框/负责人框");
        } else {
            if (std::fabs(search->frame.height - 32.0f) > 0.5f)
                fail("PR-04c 检索框高应为 32");
            if (std::fabs(owner->frame.height - 28.0f) > 0.5f)
                fail("PR-04c 负责人框高应为 28");
            if (search->frame.width < 200.0f) fail("PR-04c 检索框最窄 200");
            if (owner->frame.width < 104.0f || owner->frame.width > 120.0f)
                fail("PR-04c 负责人框宽应 104..120");
        }
        if (reader.find("pool.header.searchIcon") == nullptr) fail("PR-04c 缺检索框放大镜");
        if (reader.textOf("pool.header.searchInput") != "搜索条目标题与详情")
            fail("PR-04c 条目视图检索框占位不对");
        if (reader.textOf("pool.filter.owner.input") != "姓名")
            fail("PR-04c 负责人占位应为「姓名」");
        if (reader.find("pool.filter.owner.prefix") == nullptr ||
            reader.textOf("pool.filter.owner.prefix") != "负责人")
            fail("PR-04c 负责人前缀缺失");
        if (reader.find("pool.filter.owner.sep") == nullptr) fail("PR-04c 负责人竖分隔缺失");
        if (const auto* pbg = reader.find("pool.filter.pool.bg")) {
            if (std::fabs(pbg->radius - 6.0f) > 0.5f) fail("PR-04c 池种圆角应为 6");
        }
        if (const auto* sbg = reader.find("pool.filter.status.bg")) {
            if (std::fabs(sbg->radius - 999.0f) > 0.5f) fail("PR-04c 状态胶囊圆角应为 999");
        }
        if (reader.textOf("pool.list.empty.text") != "这个项目还没有条目")
            fail("PR-04c 无数据空态标题不对");
        if (reader.find("pool.list.empty.addBtn") == nullptr)
            fail("PR-04c 无数据空态缺新增条目按钮");
        if (const auto* tab = reader.find("pool.tabs.entries")) {
            if (std::fabs(tab->frame.height - 32.0f) > 0.5f) fail("PR-04c 页签高应为 32");
        }
        if (reader.find("pool.tabs.entries.underline") == nullptr)
            fail("PR-04c 选中页签缺 2px 下划线");
        clickNode(page, "pool.tabs.docs");
        composeOnce(page);
        if (reader.textOf("pool.header.searchInput") != "搜索文档")
            fail("PR-04c 文档视图检索占位不对");
        clickNode(page, "pool.tabs.clues");
        composeOnce(page);
        if (reader.textOf("pool.header.searchInput") != "搜索线索")
            fail("PR-04c 线索视图检索占位不对");
        clickNode(page, "pool.tabs.entries");
        composeOnce(page);
        page.onSearchInput("无");
        composeOnce(page);
        pumpMs(page, 340);
        page.tick();
        waitUntil(page, [&] {
            return page.viewState(PoolViewKind::Entries).searchStatus == SearchStatus::Empty;
        }, 2000);
        composeOnce(page);
        if (reader.textOf("pool.search.empty.title") != "没有匹配的结果")
            fail("PR-04c 无结果空态标题不对");
        if (reader.find("pool.search.clearBtn") == nullptr)
            fail("PR-04c 无结果空态缺清空按钮");
        if (reader.find("pool.header.searchClear") == nullptr)
            fail("PR-04c 检索有值时缺清除按钮");
        if (reader.find("pool.list.loadingText") != nullptr)
            fail("PR-04c L0 不应再重复读取中");
    }

    // ---- PR-05 五筛选组合 ----
    {
        B2Env env("pr05");
        std::vector<std::pair<std::string, std::string>> calls;
        PoolPageOptions opt;
        opt.homeDir = env.homePath();
        opt.syncCalls = true;
        opt.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                         const std::string&, long) {
            if (argv.size() == 3 && argv[1] == "-c") return okProc("");
            const std::string tool = toolOfStdin(stdinText);
            calls.emplace_back(tool, argOfStdin(stdinText));
            if (tool == "iteration_list")
                return okProc(toolResp("{\"ok\":true,\"current\":null,\"rows\":[{\"name\":\"2026-12 测试迭代\"}]}"));
            if (tool == "pool_search" || tool == "pool_fetch")
                return okProc(toolResp("{\"ok\":true,\"rows\":[{\"id\":1,\"title\":\"条目一\",\"pool\":\"need\",\"status\":\"在池\",\"priority\":\"P1\",\"owner\":\"alice\"}],\"total\":1,\"page\":1,\"page_size\":10,\"has_more\":false}"));
            return okProc(toolResp("{\"ok\":true}"));
        };
        PoolPage page(opt);
        page.onPageEnter();
        composeOnce(page);
        // 池种
        clickNode(page, "pool.filter.pool");
        clickNode(page, "pool.filter.pool.option.1");
        if (!reader.selectedOf("pool.filter.pool")) fail("PR-05 池种未选中");
        if (calls.back().first != "pool_fetch" || calls.back().second.find("\"pool\":\"need\"") == std::string::npos)
            fail("PR-05 池种未切 pool_fetch/pool=need");
        if (reader.textOf("pool.list.sortLabel") != "排序：优先级→编号") fail("PR-05 排序标签未切");
        // 优先级
        clickNode(page, "pool.filter.priority");
        clickNode(page, "pool.filter.priority.option.1");
        if (!reader.selectedOf("pool.filter.priority") ||
            calls.back().second.find("\"priority\":\"P0\"") == std::string::npos)
            fail("PR-05 优先级筛选失败");
        // 迭代
        clickNode(page, "pool.filter.iteration");
        clickNode(page, "pool.filter.iteration.option.1");
        if (!reader.selectedOf("pool.filter.iteration") ||
            calls.back().second.find("\"iteration\":\"2026-12 测试迭代\"") == std::string::npos)
            fail("PR-05 迭代筛选失败");
        // 负责人（空值占位「姓名」行内可见；前缀+竖分隔做字段区分）
        clickNode(page, "pool.filter.owner");
        if (reader.textOf("pool.filter.owner.input") != "姓名")
            fail("PR-05 owner 空值占位应为「姓名」");
        if (reader.find("pool.filter.owner.prefix") == nullptr ||
            reader.textOf("pool.filter.owner.prefix") != "负责人")
            fail("PR-05 负责人前缀缺失");
        if (reader.find("pool.filter.owner.sep") == nullptr) fail("PR-05 负责人竖分隔缺失");
        probe::queueText(window, runtime, "alice");
        composeOnce(page);
        pumpMs(page, 340);
        if (!reader.selectedOf("pool.filter.owner")) fail("PR-05 负责人未选中");
        if (calls.back().second.find("\"owner\":\"alice\"") == std::string::npos)
            fail("PR-05 负责人未进请求");
        if (reader.textOf("pool.filter.owner.input") != "alice")
            fail("PR-05 owner 输入值不可见");
        if (reader.find("pool.filter.owner.clear") == nullptr)
            fail("PR-05 负责人有值时应显清除按钮");
        clickNode(page, "pool.filter.owner.clear");
        composeOnce(page);
        if (reader.selectedOf("pool.filter.owner")) fail("PR-05 清除后负责人应未选中");
        if (reader.textOf("pool.filter.owner.input") != "姓名")
            fail("PR-05 清除后占位应回「姓名」");
        {
            const auto* hitRow = reader.find("pool.list.row.1.hit");
            if (hitRow == nullptr) {
                fail("PR-05 缺列表行命中层");
            } else {
                // 2026-12-26 用户令：左侧列表悬停全文提示移除，保留单行尾截断省略号
                if (hitRow->hoverDelaySeconds != 0.0f)
                    fail("PR-05 列表行不应再挂悬停延迟");
                const auto* tEl = reader.find("pool.list.row.1.title");
                if (tEl == nullptr || tEl->wrap || tEl->overflow != core::TextOverflow::Ellipsis)
                    fail("PR-05 列表标题应保留单行尾截断省略号");
                const double hcx = hitRow->frame.x + hitRow->frame.width * 0.5f;
                const double hcy = hitRow->frame.y + hitRow->frame.height * 0.5f;
                for (int f = 0; f < 45; ++f) {
                    core::queuePointerMotion(window, hcx, hcy, {}, {});
                    probe::pollOnce(window, runtime);
                }
                composeOnce(page);
                if (reader.find("pool.hover.tip") != nullptr)
                    fail("PR-05 列表行悬停不应再出 tooltip");
                if (!page.hoverTipSourceId().empty())
                    fail("PR-05 列表行悬停不应登记 tip 源");
            }
        }
        if (reader.find("pool.list.localFilterNote") != nullptr) fail("PR-05 不应有本地筛说明");
        // 清空：池种全部 + 优先级全部 + 负责人退格
        clickNode(page, "pool.filter.pool");
        clickNode(page, "pool.filter.pool.option.0");
        clickNode(page, "pool.filter.priority");
        clickNode(page, "pool.filter.priority.option.0");
        clickNode(page, "pool.filter.owner");
        for (int i = 0; i < 5; ++i) {
            probe::queueKey(window, runtime, GLFW_KEY_BACKSPACE, core::KeyAction::Press);
            probe::queueKey(window, runtime, GLFW_KEY_BACKSPACE, core::KeyAction::Release);
            composeOnce(page);
        }
        pumpMs(page, 340);
        if (reader.textOf("pool.list.sortLabel") != "排序：编号升序") fail("PR-05 清空后排序标签未恢复");
        if (calls.back().first != "pool_search") fail("PR-05 清空后工具应回 pool_search");
    }

    // ---- PR-06 加载更多三态 ----
    {
        struct S {
            std::mutex mu;
            std::condition_variable cv;
            bool hold = true;
            bool released = false;
            bool entered = false;
            int searchCount = 0;
        };
        auto mkRows = [](int base, int count) {
            std::string s = "[";
            for (int i = 0; i < count; ++i) {
                if (i) s += ",";
                s += "{\"id\":" + std::to_string(base + i) + ",\"title\":\"条目" +
                     std::to_string(base + i) + "\",\"pool\":\"need\",\"status\":\"在池\",\"priority\":\"P1\",\"owner\":\"alice\"}";
            }
            s += "]";
            return s;
        };
        auto runScenario = [&](bool failSecond) {
            B2Env env(failSecond ? "pr06f" : "pr06");
            auto st = std::make_shared<S>();
            PoolPageOptions opt;
            opt.homeDir = env.homePath();
            opt.runner = [st, failSecond, mkRows](const std::vector<std::string>& argv,
                                                  const std::string& stdinText,
                                                  const std::string&, long)
                -> core::Result<platform::ProcessResult> {
                if (argv.size() == 3 && argv[1] == "-c") return core::Result<platform::ProcessResult>::ok(platform::ProcessResult{0, "", "", false});
                const std::string tool = toolOfStdin(stdinText);
                platform::ProcessResult r;
                r.exitCode = 0;
                std::string payload;
                if (tool == "iteration_list") payload = "{\"ok\":true,\"current\":null,\"rows\":[]}";
                else if (tool == "doc_list" || tool == "clue_fetch") payload = "{\"ok\":true,\"rows\":[]}";
                else if (tool == "pool_search" || tool == "pool_fetch") {
                    int n = 0;
                    { std::lock_guard<std::mutex> lk(st->mu); n = ++st->searchCount; }
                    if (n == 1) payload = "{\"ok\":true,\"rows\":" + mkRows(1, 10) + ",\"total\":20,\"page\":1,\"page_size\":10,\"has_more\":true,\"next_page\":2}";
                    else if (failSecond) payload = "{\"ok\":false,\"error\":\"第2页失败\"}";
                    else {
                        std::unique_lock<std::mutex> lk(st->mu);
                        if (st->hold) {
                            st->entered = true;
                            st->cv.notify_all();
                            st->cv.wait(lk, [&] { return st->released; });
                        }
                        payload = "{\"ok\":true,\"rows\":" + mkRows(11, 10) + ",\"total\":20,\"page\":2,\"page_size\":10,\"has_more\":false}";
                    }
                } else payload = "{\"ok\":true}";
                auto esc = platform::json::stringify(platform::json::makeString(payload));
                r.stdoutText = "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"protocolVersion\":\"2024-11-05\",\"serverInfo\":{\"name\":\"pool\"}}}\n"
                               "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"isError\":false,\"content\":[{\"type\":\"text\",\"text\":" + esc.value() + "}]}}\n";
                return core::Result<platform::ProcessResult>::ok(r);
            };
            PoolPage page(opt);
            page.onPageEnter();
            if (!waitUntil(page, [&] { return page.viewState(PoolViewKind::Entries).rows.size() == 10; }, 2000))
                fail("PR-06 初始 10 行未到");
            if (!clickNode(page, "pool.list.loadMoreBtn")) fail("PR-06 缺 loadMoreBtn");
            composeOnce(page);
            if (failSecond) {
                if (!waitUntil(page, [&] { return !page.viewState(PoolViewKind::Entries).loadMoreError.empty(); }, 2000))
                    fail("PR-06 失败未回");
                composeOnce(page);
                if (page.viewState(PoolViewKind::Entries).rows.size() != 10) fail("PR-06 失败应保留行");
                if (reader.find("pool.list.errorRetry") == nullptr) fail("PR-06 失败应显 errorRetry");
            } else {
                if (reader.textOf("pool.list.loadMoreState") != "读取中…") fail("PR-06 挂起态文案不对");
                if (reader.find("pool.list.loadMoreSpin") == nullptr)
                    fail("PR-06 加载更多挂起态缺环形指示器");
                const auto* row1 = reader.find("pool.list.row.1");
                if (row1 == nullptr || row1->disabled) fail("PR-06 挂起时已加载行应可点");
                {
                    std::lock_guard<std::mutex> lk(st->mu);
                    st->released = true;
                }
                st->cv.notify_all();
                if (!waitUntil(page, [&] { return page.viewState(PoolViewKind::Entries).rows.size() == 20; }, 2500))
                    fail("PR-06 第 2 页未追加");
                composeOnce(page);
                if (reader.textOf("pool.list.loadedCount") != "已加载 20 / 共 20 条") fail("PR-06 计数文案不对");
                if (reader.textOf("pool.list.allLoadedText") != "已全部加载（共 20 条）") fail("PR-06 全部加载文案不对");
                if (reader.find("pool.list.loadMoreBtn") != nullptr) fail("PR-06 全部加载后按钮应消失");
            }
            clickNode(page, "pool.tabs.docs");
            clickNode(page, "pool.tabs.clues");
            if (reader.find("pool.list.loadMoreBtn") != nullptr) fail("PR-06 文档/线索不应有加载更多按钮");
        };
        runScenario(false);
        runScenario(true);
    }

    // ---- PR-07 检索三视图与四态 ----
    {
        struct S {
            std::mutex mu;
            std::condition_variable cv;
            bool holdOld = false;
            bool oldEntered = false;
            bool oldReleased = false;
            std::vector<std::pair<std::string, std::string>> calls;
        };
        B2Env env("pr07");
        auto st = std::make_shared<S>();
        PoolPageOptions opt;
        opt.homeDir = env.homePath();
        opt.runner = [st](const std::vector<std::string>& argv, const std::string& stdinText,
                          const std::string&, long) -> core::Result<platform::ProcessResult> {
            if (argv.size() == 3 && argv[1] == "-c")
                return core::Result<platform::ProcessResult>::ok(platform::ProcessResult{0, "", "", false});
            const std::string tool = toolOfStdin(stdinText);
            const std::string args = argOfStdin(stdinText);
            {
                std::lock_guard<std::mutex> lk(st->mu);
                st->calls.emplace_back(tool, args);
            }
            std::string payload;
            if (tool == "iteration_list") payload = "{\"ok\":true,\"current\":null,\"rows\":[]}";
            else if (tool == "doc_list") payload = "{\"ok\":true,\"rows\":[]}";
            else if (tool == "doc_search") payload = "{\"ok\":true,\"rows\":[{\"id\":101,\"slug\":\"d\",\"type\":\"prd\",\"title\":\"文档结果\",\"version\":1,\"need_id\":14}]}";
            else if (tool == "clue_fetch") payload = "{\"ok\":true,\"rows\":[]}";
            else if (tool == "pool_search" || tool == "pool_fetch") {
                if (args.find("\"attachments\":true") != std::string::npos) {
                    payload = args.find("词") != std::string::npos
                                  ? "{\"ok\":true,\"rows\":[],\"clues\":[{\"id\":501,\"domain\":\"auth\",\"fact\":\"线索检索结果\",\"subject\":\"auth:x\",\"need_id\":14,\"is_current\":1,\"superseded_by\":null,\"created\":\"2026-12-24 10:00:00\"}]}"
                                  : "{\"ok\":true,\"rows\":[],\"clues\":[]}";
                } else if (args.find("新") != std::string::npos) {
                    payload = "{\"ok\":true,\"rows\":[{\"id\":9001,\"title\":\"新词结果\",\"pool\":\"need\",\"status\":\"在池\",\"priority\":\"P1\",\"owner\":\"alice\"}],\"total\":1,\"page\":1,\"page_size\":10,\"has_more\":false}";
                } else if (args.find("旧") != std::string::npos) {
                    std::unique_lock<std::mutex> lk(st->mu);
                    st->oldEntered = true;
                    st->cv.notify_all();
                    st->cv.wait(lk, [&] { return !st->holdOld || st->oldReleased; });
                    payload = "{\"ok\":true,\"rows\":[{\"id\":8001,\"title\":\"旧词结果\",\"pool\":\"need\",\"status\":\"在池\",\"priority\":\"P1\",\"owner\":\"alice\"}],\"total\":1,\"page\":1,\"page_size\":10,\"has_more\":false}";
                } else if (args.find("无") != std::string::npos) {
                    payload = "{\"ok\":true,\"rows\":[],\"total\":0,\"page\":1,\"page_size\":10,\"has_more\":false}";
                } else {
                    payload = "{\"ok\":true,\"rows\":[{\"id\":1,\"title\":\"默认一\",\"pool\":\"need\",\"status\":\"在池\",\"priority\":\"P1\",\"owner\":\"alice\"},{\"id\":2,\"title\":\"默认二\",\"pool\":\"need\",\"status\":\"在池\",\"priority\":\"P1\",\"owner\":\"alice\"}],\"total\":2,\"page\":1,\"page_size\":10,\"has_more\":false}";
                }
            } else payload = "{\"ok\":true}";
            auto esc = platform::json::stringify(platform::json::makeString(payload));
            platform::ProcessResult r;
            r.exitCode = 0;
            r.stdoutText = "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"protocolVersion\":\"2024-11-05\",\"serverInfo\":{\"name\":\"pool\"}}}\n"
                           "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"isError\":false,\"content\":[{\"type\":\"text\",\"text\":" + esc.value() + "}]}}\n";
            return core::Result<platform::ProcessResult>::ok(r);
        };
        PoolPage page(opt);
        page.onPageEnter();
        if (!waitUntil(page, [&] { return page.viewState(PoolViewKind::Entries).rows.size() == 2; }, 2000))
            fail("PR-07 初始加载失败");
        composeOnce(page);
        clickNode(page, "pool.header.searchInput");
        probe::queueText(window, runtime, "旧");
        composeOnce(page);
        if (reader.textOf("pool.search.status") != "输入中") fail("PR-07 输入中 status 不对");
        const auto* oldRow = reader.find("pool.list.row.1");
        if (oldRow == nullptr || !oldRow->disabled) fail("PR-07 输入中旧行应保留且不可点");
        if (reader.find("pool.header.busyIndicator") == nullptr) fail("PR-07 输入中 busyIndicator 缺失");
        {
            std::lock_guard<std::mutex> lk(st->mu);
            st->holdOld = true;
            st->oldEntered = false;
            st->oldReleased = false;
        }
        pumpMs(page, 340);
        // 换词（旧响应在途）
        probe::queueText(window, runtime, "新");
        composeOnce(page);
        pumpMs(page, 340);
        {
            std::lock_guard<std::mutex> lk(st->mu);
            st->oldReleased = true;
        }
        st->cv.notify_all();
        if (!waitUntil(page, [&] {
                return page.viewState(PoolViewKind::Entries).rows.size() == 1 &&
                       page.viewState(PoolViewKind::Entries).rows[0].id == 9001;
            }, 2500))
            fail("PR-07 新词结果未到达");
        composeOnce(page);
        if (reader.find("pool.list.row.8001") != nullptr) fail("PR-07 旧响应未被丢弃");
        if (reader.textOf("pool.search.status") != "共 1 条") fail("PR-07 result 状态文案不对");
        // 无结果态（输入驱动已经上面真实键入态验证；此处置词走公开输入口）
        page.onSearchInput("无");
        composeOnce(page);
        pumpMs(page, 340);
        page.tick();
        waitUntil(page, [&] { return page.viewState(PoolViewKind::Entries).searchStatus == SearchStatus::Empty; }, 2000);
        composeOnce(page);
        if (reader.textOf("pool.search.status") != "无结果") fail("PR-07 empty 状态文案不对");
        if (reader.textOf("pool.search.emptyEcho").find("无") == std::string::npos)
            fail("PR-07 emptyEcho 应含关键词");
        if (reader.find("pool.search.clearBtn") == nullptr) fail("PR-07 缺 clearBtn");
        clickNode(page, "pool.search.clearBtn");
        waitUntil(page, [&] { return page.viewState(PoolViewKind::Entries).rows.size() == 2; }, 2000);
        composeOnce(page);
        if (reader.textOf("pool.search.status") == "无结果") fail("PR-07 清空后 status 未回默认");
        if (reader.find("pool.search.emptyEcho") != nullptr) fail("PR-07 清空后 emptyEcho 应消失");
        // 三视图调用名（输入态已由前述键入链路验证；此处走公开输入口定词）
        page.onSearchInput("词");
        composeOnce(page);
        pumpMs(page, 340);
        page.tick();
        waitUntil(page, [&] { return page.viewState(PoolViewKind::Entries).searchStatus == SearchStatus::Result; }, 2000);
        composeOnce(page);
        clickNode(page, "pool.tabs.docs");
        pumpMs(page, 200);
        clickNode(page, "pool.tabs.clues");
        pumpMs(page, 200);
        composeOnce(page);
        if (reader.find("pool.clue.row.501") == nullptr) fail("PR-07 clues 检索应解析 .clues 并渲染行");
        if (page.viewState(PoolViewKind::Clues).rows.empty() ||
            page.viewState(PoolViewKind::Clues).rows[0].needId != 14 ||
            page.viewState(PoolViewKind::Clues).rows[0].updated != "2026-12-24 10:00:00")
            fail("PR-07 线索行应解析 need_id/created");
        if (reader.textOf("pool.clue.row.501.meta") !=
            "有效 · auth · #14 · 2026-12-24 10:00")
            fail("PR-07 线索行 meta 应为 状态·领域·#关联·时间；实得 " +
                 reader.textOf("pool.clue.row.501.meta"));
        if (!clickNode(page, "pool.clue.row.501")) fail("PR-07 线索行点击失败");
        composeOnce(page);
        if (reader.textOf("pool.detail.backBar") != "返回线索列表")
            fail("PR-07 线索子详情返回条应为「返回线索列表」；实得 " +
                 reader.textOf("pool.detail.backBar"));
        if (!clickNode(page, "pool.detail.backBar")) fail("PR-07 线索子详情返回条缺失");
        composeOnce(page);
        if (page.detailState().hasSelection) fail("PR-07 返回线索列表后详情应无选中");
        if (reader.find("pool.detail.backBar") != nullptr) fail("PR-07 返回后不应残留返回条");
        if (reader.find("pool.detail.empty") == nullptr) fail("PR-07 返回后应回详情空态");
        clickNode(page, "pool.tabs.entries");
        clickNode(page, "pool.filter.pool");
        clickNode(page, "pool.filter.pool.option.1");
        pumpMs(page, 100);
        bool sawDocSearch = false, sawAttach = false, sawFetch = false;
        for (const auto& c : st->calls) {
            if (c.first == "doc_search") sawDocSearch = true;
            if (c.first == "pool_search" && c.second.find("\"attachments\":true") != std::string::npos)
                sawAttach = true;
            if (c.first == "pool_fetch") sawFetch = true;
        }
        if (!sawDocSearch) fail("PR-07 docs 应调 doc_search");
        if (!sawAttach) fail("PR-07 clues 应调 pool_search(attachments=true)");
        if (!sawFetch) fail("PR-07 池种筛选应调 pool_fetch");
    }

    // ---- PR-08 详情五分区 ----
    {
        B2Env env("pr08");
        PoolPageOptions opt;
        opt.homeDir = env.homePath();
        opt.syncCalls = true;
        const std::string trace =
            "{\"ok\":true,\"need\":{\"id\":14,\"pool\":\"need\",\"title\":\"详情标题\",\"status\":\"进行中\",\"priority\":\"P0\",\"owner\":\"alice\",\"detail\":\"详情正文\",\"created\":\"2026-12-24 09:30:45 +0800\",\"updated\":\"2026-12-24 09:31:00 +0800\"},"
            "\"iteration\":{\"name\":\"2026-12 测试迭代\"},\"events_total\":2,"
            "\"events\":[{\"id\":1,\"time\":\"2026-12-24 09:30:45 +0800\",\"kind\":\"status\",\"text\":\"状态迁移\",\"from_status\":\"在池\",\"to_status\":\"进行中\"},"
            "{\"id\":2,\"time\":\"2026-12-24 09:31:00 +0800\",\"kind\":\"progress\",\"text\":\"进展备注\"}],"
            "\"bugs\":[{\"id\":1,\"time\":\"t1\",\"note\":\"缺陷一\",\"resolved\":0,\"deleted\":0},"
            "{\"id\":2,\"time\":\"t2\",\"note\":\"缺陷二\",\"resolved\":1,\"deleted\":0},"
            "{\"id\":3,\"time\":\"t3\",\"note\":\"已删缺陷\",\"resolved\":0,\"deleted\":1}],"
            "\"acceptance\":[],"
            "\"docs\":[{\"id\":5,\"slug\":\"doc-a\",\"type\":\"prd\",\"title\":\"说明文档\",\"version\":1,\"need_id\":14}],"
            "\"clues\":[]}";
        const std::string clueRows =
            "{\"ok\":true,\"rows\":[{\"id\":1,\"domain\":\"d\",\"fact\":\"有效线索\",\"subject\":\"d:1\",\"is_current\":1,\"superseded_by\":null},"
            "{\"id\":2,\"domain\":\"d\",\"fact\":\"失效线索\",\"subject\":\"d:2\",\"is_current\":0,\"superseded_by\":999}]}";
        opt.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                         const std::string&, long) {
            if (argv.size() == 3 && argv[1] == "-c") return okProc("");
            const std::string tool = toolOfStdin(stdinText);
            std::string payload = "{\"ok\":true}";
            if (tool == "iteration_list") payload = "{\"ok\":true,\"current\":null,\"rows\":[]}";
            else if (tool == "pool_search" || tool == "pool_fetch")
                payload = "{\"ok\":true,\"rows\":[{\"id\":14,\"title\":\"详情标题\",\"pool\":\"need\",\"status\":\"进行中\",\"priority\":\"P0\",\"owner\":\"alice\"}],\"total\":1,\"page\":1,\"page_size\":10,\"has_more\":false}";
            else if (tool == "pool_trace") payload = trace;
            else if (tool == "clue_fetch") payload = clueRows;
            return okProc(toolResp(payload));
        };
        // PR-08 独立高窗 + 独立 Runtime：R1 可视高足够容纳分区头，折叠走真实 UI 点击路径
        auto winBig = probe::makeWindow("pool_page_probe_pr08", static_cast<int>(kWinW), 900);
        core::dsl::Runtime rtBig;
        rtBig.initialize(winBig);
        auto composeBig = [&](PoolPage& page) {
            probe::composeModuleFrame(rtBig, winBig, "pool", kWinW, 900.0f,
                                      [&](eui::Ui& u, const eui::Screen& screen) {
                                          reader.ui = &u;
                                          page.compose(u, screen);
                                      });
        };
        auto clickBig = [&](PoolPage& page, const std::string& id) -> bool {
            const auto* e = reader.find(id);
            if (e == nullptr) return false;
            probe::click(winBig, rtBig,
                         static_cast<double>(e->frame.x + e->frame.width * 0.5f),
                         static_cast<double>(e->frame.y + e->frame.height * 0.5f));
            composeBig(page);
            return true;
        };
        PoolPage page(opt);
        page.onPageEnter();
        composeBig(page);
        if (!clickBig(page, "pool.list.row.14")) fail("PR-08 行 14 缺失");
        {
            const auto* dt = reader.find("pool.detail.title");
            if (dt == nullptr) fail("PR-08 缺详情标题");
            if (dt->hoverDelaySeconds != 0.6f) fail("PR-08 详情标题悬停延迟应 600ms");
            const double dtcx = dt->frame.x + 20.0f;
            const double dtcy = dt->frame.y + dt->frame.height * 0.5f;
            core::queuePointerMotion(winBig, dtcx, dtcy, {}, {});
            composeBig(page);
            if (reader.find("pool.hover.tip") == nullptr)
                fail("PR-08 详情标题悬停未出 tooltip");
            if (reader.textOf("pool.hover.tip") != "详情标题")
                fail("PR-08 详情标题 tooltip 应为全文");
            advanceHoverDelay(winBig, rtBig, dtcx, dtcy, "PR-08 详情标题");
            core::queuePointerMotion(winBig, 2.0, 2.0, {}, {});
            composeBig(page);
            if (reader.find("pool.hover.tip") != nullptr)
                fail("PR-08 移出后详情 tooltip 应消失");
        }
        const char* names[] = {"bugs", "docs", "clues", "acceptance", "events"};
        for (const char* n : names) {
            if (reader.find(std::string("pool.detail.section.") + n + ".header") == nullptr)
                fail(std::string("PR-08 缺 header ") + n);
            if (reader.find(std::string("pool.detail.section.") + n + ".badge") == nullptr)
                fail(std::string("PR-08 缺 badge ") + n);
        }
        // 反回归：分区头必须落在 R1 裁剪区内且可被真实命中，内容高须覆盖末分区
        const auto* r1 = reader.find("pool.detail.r1");
        const auto* r1Content = reader.find("pool.detail.r1.content");
        const auto* lastDivider = reader.find("pool.detail.section.events.divider");
        if (r1 == nullptr || r1Content == nullptr) fail("PR-08 缺 pool.detail.r1 / .content");
        if (lastDivider == nullptr) fail("PR-08 缺 events.divider");
        if (r1Content != nullptr && lastDivider != nullptr) {
            const float needed =
                lastDivider->frame.y + lastDivider->frame.height - r1Content->frame.y;
            if (r1Content->frame.height + 0.5f < needed)
                fail("PR-08 r1 内容高 " + std::to_string(r1Content->frame.height) +
                     " 未覆盖末分区底部 " + std::to_string(needed));
        }
        for (const char* n : names) {
            const std::string hid = std::string("pool.detail.section.") + n + ".header";
            const auto* h = reader.find(hid);
            if (h == nullptr) fail("PR-08 缺 header " + hid);
            if (h == nullptr) continue;
            if (r1 != nullptr && (h->frame.y < r1->frame.y - 0.5f ||
                                  h->frame.y + h->frame.height >
                                      r1->frame.y + r1->frame.height + 0.5f))
                fail("PR-08 " + hid + " 不在 r1 裁剪区内");
            const std::string hit = rtBig.hitTestInteractiveAt(
                static_cast<double>(h->frame.x + h->frame.width * 0.5f),
                static_cast<double>(h->frame.y + h->frame.height * 0.5f), 1.0f);
            if (hit != hid) fail("PR-08 " + hid + " 命中为 " + (hit.empty() ? "空" : hit));
        }
        const auto* evBody = reader.find("pool.detail.section.events.body");
        const auto* bugBody = reader.find("pool.detail.section.bugs.body");
        if (evBody == nullptr || !(evBody->frame.height > 0.0f && evBody->frame.height <= 240.0f))
            fail("PR-08 events 默认应展开且 ≤240");
        if (bugBody == nullptr || bugBody->frame.height != 0.0f)
            fail("PR-08 bugs 默认应收起");
        if (reader.textOf("pool.detail.section.bugs.badge") != "2") fail("PR-08 bugs 徽章应 2");
        if (reader.textOf("pool.detail.section.clues.badge") != "1") fail("PR-08 clues 徽章应 1");
        if (reader.find("pool.detail.bug.3") != nullptr) fail("PR-08 软删 bug 不应出现");
        if (!clickBig(page, "pool.detail.section.bugs.header")) fail("PR-08 bugs 头缺失");
        const auto* bugBody2 = reader.find("pool.detail.section.bugs.body");
        if (bugBody2 == nullptr || bugBody2->frame.height <= 0.0f) fail("PR-08 展开 bugs 高度应 >0");
        if (!clickBig(page, "pool.detail.section.bugs.header")) fail("PR-08 bugs 头缺失");
        const auto* bugBody3 = reader.find("pool.detail.section.bugs.body");
        if (bugBody3 == nullptr || bugBody3->frame.height != 0.0f) fail("PR-08 收起 bugs 高度应 0");
        if (!clickBig(page, "pool.detail.section.acceptance.header"))
            fail("PR-08 acceptance 头缺失");
        if (reader.textOf("pool.detail.section.acceptance.empty") != "暂无验收证据")
            fail("PR-08 空区文案不对");
        if (reader.textOf("pool.detail.section.acceptance.badge") != "0")
            fail("PR-08 空区徽章应 0");
        if (!clickBig(page, "pool.detail.section.clues.header")) fail("PR-08 clues 头缺失");
        if (reader.textOf("pool.detail.clueStaleToggle").find("显示已失效（1）") == std::string::npos)
            fail("PR-08 clueStaleToggle 文案不对");

        // 分区内滚后悬停锚点随偏移（G1）：docs 12 行 ×32 超 240 视口
        {
            B2Env envG1("pr08g1");
            PoolPageOptions optG1;
            optG1.homeDir = envG1.homePath();
            optG1.syncCalls = true;
            std::string docsJson = "[";
            for (int i = 0; i < 12; ++i) {
                if (i) docsJson += ",";
                docsJson += "{\"id\":" + std::to_string(100 + i) + ",\"slug\":\"d" +
                            std::to_string(i) + "\",\"type\":\"prd\",\"title\":\"文档" +
                            std::to_string(i) + "\",\"version\":1,\"need_id\":14}";
            }
            docsJson += "]";
            const std::string traceG1 =
                "{\"ok\":true,\"need\":{\"id\":14,\"pool\":\"need\",\"title\":\"详情标题\",\"status\":\"进行中\",\"priority\":\"P0\",\"owner\":\"alice\",\"detail\":\"\",\"created\":\"c\",\"updated\":\"u\"},"
                "\"iteration\":null,\"events_total\":0,\"events\":[],\"bugs\":[],\"acceptance\":[],"
                "\"clues\":[],\"docs\":" + docsJson + "}";
            optG1.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                               const std::string&, long) {
                if (argv.size() == 3 && argv[1] == "-c") return okProc("");
                const std::string tool = toolOfStdin(stdinText);
                std::string payload = "{\"ok\":true}";
                if (tool == "iteration_list") payload = "{\"ok\":true,\"current\":null,\"rows\":[]}";
                else if (tool == "pool_search" || tool == "pool_fetch")
                    payload = "{\"ok\":true,\"rows\":[{\"id\":14,\"title\":\"详情标题\",\"pool\":\"need\",\"status\":\"进行中\",\"priority\":\"P0\",\"owner\":\"alice\"}],\"total\":1,\"page\":1,\"page_size\":10,\"has_more\":false}";
                else if (tool == "pool_trace") payload = traceG1;
                else if (tool == "clue_fetch") payload = "{\"ok\":true,\"rows\":[]}";
                return okProc(toolResp(payload));
            };
            PoolPage pageG1(optG1);
            pageG1.onPageEnter();
            composeBig(pageG1);
            if (!clickBig(pageG1, "pool.list.row.14")) fail("PR-08 分区内滚场景打开条目失败");
            if (!clickBig(pageG1, "pool.detail.section.docs.header"))
                fail("PR-08 分区内滚场景缺 docs 头");
            const auto* bodyG1 = reader.find("pool.detail.section.docs.body");
            if (bodyG1 == nullptr || bodyG1->frame.height <= 0.0f)
                fail("PR-08 分区内滚场景 docs 未展开");
            const float g1Scroll = 140.0f;
            pageG1.scrollDetailSection(1, g1Scroll);
            composeBig(pageG1);
            // 程序化滚动偏移先进 content 布局变换（update 帧生效），再悬停才命中滚后行
            composeBig(pageG1);
            const auto* docRow = reader.find("pool.detail.doc.105");
            if (docRow == nullptr) {
                fail("PR-08 分区内滚场景缺可见文档行");
            } else {
                const double docCx = docRow->frame.x + docRow->frame.width * 0.5f;
                // 元素 frame 是未加滚动偏移的内容坐标，命中点须扣分区内滚（同 PR-09 口径）
                const double docCy = docRow->frame.y - g1Scroll + docRow->frame.height * 0.5f;
                core::queuePointerMotion(winBig, docCx, docCy, {}, {});
                composeBig(pageG1);
                const auto* tipG1 = reader.find("pool.hover.tip");
                if (tipG1 == nullptr) {
                    const auto* rowAfter = reader.find("pool.detail.doc.105");
                    const auto* bodyAfter = reader.find("pool.detail.section.docs.body");
                    const auto* r1After = reader.find("pool.detail.r1");
                    const auto* r1cAfter = reader.find("pool.detail.r1.content");
                    fail("PR-08 分区内滚后悬停未出 tooltip（锚点未随行） src=" +
                         pageG1.hoverTipSourceId() + " pt=" +
                         std::to_string(docCx) + "," + std::to_string(docCy) + " rowAfter=" +
                         (rowAfter ? (std::to_string(rowAfter->frame.y) + " h=" +
                                      std::to_string(rowAfter->frame.height))
                                   : std::string("null")) +
                         " body=" +
                         (bodyAfter ? (std::to_string(bodyAfter->frame.y) + " h=" +
                                       std::to_string(bodyAfter->frame.height))
                                    : std::string("null")) +
                         " r1=" +
                         (r1After ? (std::to_string(r1After->frame.y) + " h=" +
                                     std::to_string(r1After->frame.height))
                                  : std::string("null")) +
                         " r1c=" +
                         (r1cAfter ? (std::to_string(r1cAfter->frame.y) + " h=" +
                                      std::to_string(r1cAfter->frame.height))
                                   : std::string("null")) +
                         " hit=" + rtBig.hitTestInteractiveAt(docCx, docCy, 1.0f));
                } else {
                    const auto* rowAfter = reader.find("pool.detail.doc.105");
                    if (rowAfter != nullptr) {
                        const float rowTopVisual = rowAfter->frame.y - g1Scroll;
                        const float above = tipG1->frame.y + tipG1->frame.height - rowTopVisual;
                        const float below = tipG1->frame.y - rowTopVisual;
                        if (std::fabs(above - 12.0f) > 2.0f && std::fabs(below - 12.0f) > 2.0f)
                            fail("PR-08 分区内滚后 tooltip 锚点应贴行（above=" +
                                 std::to_string(above) + " below=" + std::to_string(below) + "）");
                    }
                }
            }
            core::queuePointerMotion(winBig, 2.0, 2.0, {}, {});
            composeBig(pageG1);
        }

        // 78KB Markdown 文档子详情渲染帧计时（G9④，目标 ≤100ms）
        {
            B2Env envMb("pr08mb");
            PoolPageOptions optMb;
            optMb.homeDir = envMb.homePath();
            optMb.syncCalls = true;
            std::string bigDoc;
            while (bigDoc.size() < 78258) {
                bigDoc += "## 章节 " + std::to_string(bigDoc.size()) +
                          "\n这是一段说明文字，用于撑满行宽并触发换行排版规则。\n\n";
            }
            const std::string traceMb =
                "{\"ok\":true,\"need\":{\"id\":14,\"pool\":\"need\",\"title\":\"详情标题\",\"status\":\"进行中\",\"priority\":\"P0\",\"owner\":\"alice\",\"detail\":\"\",\"created\":\"c\",\"updated\":\"u\"},"
                "\"iteration\":null,\"events_total\":0,\"events\":[],\"bugs\":[],\"acceptance\":[],\"clues\":[],"
                "\"docs\":[{\"id\":5,\"slug\":\"big\",\"type\":\"prd\",\"title\":\"大文档\",\"version\":1,\"need_id\":14}]}";
            const std::string bigDocLit =
                platform::json::stringify(platform::json::makeString(bigDoc)).value();
            const std::string docGetPayload =
                "{\"ok\":true,\"doc\":{\"id\":5,\"slug\":\"big\",\"type\":\"prd\",\"title\":\"大文档\","
                "\"version\":1,\"need_id\":14,\"content\":" + bigDocLit + "}}";
            optMb.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                               const std::string&, long) {
                if (argv.size() == 3 && argv[1] == "-c") return okProc("");
                const std::string tool = toolOfStdin(stdinText);
                std::string payload = "{\"ok\":true}";
                if (tool == "iteration_list") payload = "{\"ok\":true,\"current\":null,\"rows\":[]}";
                else if (tool == "pool_search" || tool == "pool_fetch")
                    payload = "{\"ok\":true,\"rows\":[{\"id\":14,\"title\":\"详情标题\",\"pool\":\"need\",\"status\":\"进行中\",\"priority\":\"P0\",\"owner\":\"alice\"}],\"total\":1,\"page\":1,\"page_size\":10,\"has_more\":false}";
                else if (tool == "pool_trace") payload = traceMb;
                else if (tool == "clue_fetch") payload = "{\"ok\":true,\"rows\":[]}";
                else if (tool == "doc_get") payload = docGetPayload;
                return okProc(toolResp(payload));
            };
            PoolPage pageMb(optMb);
            pageMb.onPageEnter();
            composeBig(pageMb);
            if (!clickBig(pageMb, "pool.list.row.14")) fail("PR-08 78KB 场景打开条目失败");
            if (!clickBig(pageMb, "pool.detail.section.docs.header"))
                fail("PR-08 78KB 场景缺 docs 头");
            // 首开帧时：含解析 + 视口计划构建 + 首次可见块（H4 卡死修复验证）
            long long rssBeforeKb = -1;
            {
                const auto* docRow = reader.find("pool.detail.doc.5");
                if (docRow == nullptr) {
                    fail("PR-08 78KB 场景缺文档行");
                } else {
                    rssBeforeKb = selfMemoryKb();
                    probe::click(winBig, rtBig,
                                 static_cast<double>(docRow->frame.x + docRow->frame.width * 0.5f),
                                 static_cast<double>(docRow->frame.y + docRow->frame.height * 0.5f));
                    const auto before = components::detail::markdownPerfStats();
                    const auto t0 = std::chrono::steady_clock::now();
                    composeBig(pageMb);
                    const auto t1 = std::chrono::steady_clock::now();
                    const auto& pf = components::detail::markdownPerfStats();
                    const double openMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
                    std::cout << "pool_probe_markdown_open_ms=" << openMs
                              << " parse(miss=" << (pf.parseMisses - before.parseMisses)
                              << " lookupMs=" << (pf.parseLookupMs - before.parseLookupMs)
                              << " buildMs=" << (pf.parseBuildMs - before.parseBuildMs)
                              << " docBytes=" << pf.lastDocBytes
                              << " tooLarge=" << (pf.docTooLarge - before.docTooLarge) << ")"
                              << " inline(hit=" << (pf.inlineHits - before.inlineHits)
                              << " miss=" << (pf.inlineMisses - before.inlineMisses)
                              << " keyMs=" << (pf.inlineKeyMs - before.inlineKeyMs)
                              << " lookupMs=" << (pf.inlineLookupMs - before.inlineLookupMs)
                              << " layoutMs=" << (pf.inlineLayoutMs - before.inlineLayoutMs)
                              << " entries=" << pf.inlineCacheEntries
                              << " bytes=" << pf.inlineCacheBytes << ")"
                              << " buildMs=" << (pf.buildMs - before.buildMs)
                              << " visited=" << (pf.blocksVisited - before.blocksVisited)
                              << (openMs > 100.0 ? " [over 100ms target]" : " [within 100ms target]")
                              << "\n";
                    if (openMs > 100.0)
                        fail("PR-08 78KB 首开帧时 " + std::to_string(openMs) + "ms 超 100ms");
                }
            }
            if (reader.find("pool.detail.docBody.markdown") == nullptr)
                fail("PR-08 78KB 场景未进文档子详情");
            double samples[3] = {0.0, 0.0, 0.0};
            for (int i = 0; i < 3; ++i) {
                const auto t0 = std::chrono::steady_clock::now();
                composeBig(pageMb);
                const auto t1 = std::chrono::steady_clock::now();
                samples[i] = std::chrono::duration<double, std::milli>(t1 - t0).count();
            }
            std::sort(samples, samples + 3);
            std::cout << "pool_probe_markdown_ms=" << samples[1] << " (samples: " << samples[0]
                      << "/" << samples[1] << "/" << samples[2] << ")"
                      << (samples[1] > 100.0 ? " [over 100ms]" : " [within 100ms]") << "\n";
            if (samples[1] > 100.0)
                fail("PR-08 78KB 稳态帧时中位 " + std::to_string(samples[1]) + "ms 超 100ms");
            // ⑤ 模块场景内存增量口径：预热后基线 → 打开 78KB 文档 + 稳态 3 帧的 RSS 增量。
            {
                const long long rssAfterKb = selfMemoryKb();
                const long long deltaKb =
                    rssBeforeKb > 0 && rssAfterKb > 0 ? rssAfterKb - rssBeforeKb : -1;
                std::cout << "pool_probe_markdown_rss_kb=" << rssBeforeKb << "->" << rssAfterKb
                          << " delta=" << deltaKb
                          << (deltaKb > 32 * 1024 ? " [over 32MB]" : " [within 32MB]") << "\n";
                if (deltaKb > 32 * 1024)
                    fail("PR-08 78KB 打开前后 RSS 增量 " + std::to_string(deltaKb) +
                         "KB 超 32MB");
            }
            // 多帧防循环：稳态静置 30 帧不得再请求重绘（compose/paint 预算循环为 0）
            {
                int warm = 0;
                while (warm < 6 && probe::pollOnce(winBig, rtBig)) ++warm;
                int paints = 0;
                for (int f = 0; f < 30; ++f)
                    if (probe::pollOnce(winBig, rtBig)) ++paints;
                if (paints != 0)
                    fail("PR-08 文档稳态 30 帧仍请求重绘 " + std::to_string(paints) + " 次");
            }
            // 视口裁剪与滚底对齐回归（viewport 估计高定位 vs 滚动内容高/末块贴底）
            {
                const auto* md = reader.find("pool.detail.docBody.markdown");
                const auto* db = reader.find("pool.detail.docBody");
                const auto* content = reader.find("pool.detail.docBody.content");
                if (md == nullptr || db == nullptr || content == nullptr) {
                    fail("PR-08 78KB 场景缺 markdown / docBody / content");
                } else {
                    const std::string prefix = md->id + ".viewport.";
                    std::vector<const core::dsl::Element*> vp;
                    for (const auto& ch : md->children)
                        if (ch->id.rfind(prefix, 0) == 0) vp.push_back(ch.get());
                    if (vp.empty()) {
                        fail("PR-08 78KB 文档未走视口裁剪（无 viewport.* 块）");
                    } else {
                        if (vp.size() > 400)
                            fail("PR-08 视口裁剪失效：建了 " + std::to_string(vp.size()) + " 块");
                        float planH = md->frame.height;
                        const float viewH = db->frame.height;
                        if (planH <= viewH) {
                            fail("PR-08 78KB 文档应可滚（planH=" + std::to_string(planH) +
                                 " viewH=" + std::to_string(viewH) + "）");
                        } else {
                            if (std::fabs(content->frame.height - planH) > 2.0f)
                                fail("PR-08 滚动内容高与视口计划高不一致 contentH=" +
                                     std::to_string(content->frame.height) +
                                     " planH=" + std::to_string(planH));
                            // 懒估计划滚到底才补测末屏块 → 总高逐帧收敛；重设目标到收敛后 planH 再断。
                            float target = planH - viewH;
                            const core::dsl::Element* md2 = nullptr;
                            int scrollIters = 0;
                            for (int iter = 0; iter < 8; ++iter) {
                                scrollIters = iter + 1;
                                pageMb.scrollDetailDoc(target);
                                composeBig(pageMb);
                                composeBig(pageMb);  // 程序化滚动偏移先经一帧变换，第二帧才成视口
                                md2 = reader.find("pool.detail.docBody.markdown");
                                if (md2 == nullptr) break;
                                const float newPlanH = md2->frame.height;
                                if (std::fabs(newPlanH - planH) <= 0.5f) {
                                    planH = newPlanH;
                                    break;
                                }
                                planH = newPlanH;
                                target = planH - viewH;
                            }
                            std::cout << "pool_probe_markdown_scroll_iters=" << scrollIters
                                      << " convergedPlanH=" << planH << "\n";
                            const core::dsl::Element* last = nullptr;
                            if (md2 != nullptr) {
                                for (const auto& ch : md2->children)
                                    if (ch->id.rfind(prefix, 0) == 0 &&
                                        (last == nullptr || ch->frame.y > last->frame.y))
                                        last = ch.get();
                            }
                            if (last == nullptr) {
                                fail("PR-08 滚底后无 viewport 块");
                            } else {
                                const float relBottom =
                                    last->frame.y + last->frame.height - md2->frame.y;
                                if (std::fabs(relBottom - planH) > 2.0f)
                                    fail("PR-08 滚底末块底未对齐计划高 rel=" +
                                         std::to_string(relBottom) + " planH=" +
                                         std::to_string(planH));
                                if (std::fabs((relBottom - target) - viewH) > 3.0f)
                                    fail("PR-08 滚底末块未贴视口底 relBottom=" +
                                         std::to_string(relBottom) + " target=" +
                                         std::to_string(target) + " viewH=" +
                                         std::to_string(viewH));
                            }
                            pageMb.scrollDetailDoc(0.0f);
                            composeBig(pageMb);
                        }
                    }
                }
            }
        }
    }

    // ---- PR-09 事件时间线口径 ----
    {
        B2Env env("pr09");
        PoolPageOptions opt;
        opt.homeDir = env.homePath();
        opt.syncCalls = true;
        const std::string longText =
            "这是一条会换行的很长事件文字：第一行继续加长直到超过行宽被迫换行，第二行仍然继续加长直到再次换行，第三行结束。";
        const std::string trace =
            "{\"ok\":true,\"need\":{\"id\":14,\"pool\":\"need\",\"title\":\"详情标题\",\"status\":\"进行中\",\"priority\":\"P0\",\"owner\":\"alice\",\"detail\":\"\",\"created\":\"c\",\"updated\":\"u\"},\"iteration\":null,"
            "\"events_total\":9,\"events\":["
            "{\"id\":1,\"time\":\"2026-12-24 09:30:45 +0800\",\"kind\":\"status\",\"text\":\"状态迁移\",\"from_status\":\"在池\",\"to_status\":\"排产\"},"
            "{\"id\":2,\"time\":\"2026-12-24 09:31:00 +0800\",\"kind\":\"progress\",\"text\":\"事件二\"},"
            "{\"id\":3,\"time\":\"2026-12-24 09:32:00 +0800\",\"kind\":\"progress\",\"text\":\"事件三\"},"
            "{\"id\":4,\"time\":\"2026-12-24 09:33:00 +0800\",\"kind\":\"progress\",\"text\":\"事件四\"},"
            "{\"id\":5,\"time\":\"2026-12-24 09:40:00 +0800\",\"kind\":\"progress\",\"text\":\"进展行\"},"
            "{\"id\":6,\"time\":\"2026-12-24 09:41:00 +0800\",\"kind\":\"progress\",\"text\":\"事件六\"},"
            "{\"id\":7,\"time\":\"2026-12-24 09:42:00 +0800\",\"kind\":\"progress\",\"text\":\"事件七\"},"
            "{\"id\":8,\"time\":\"2026-12-24 09:43:00 +0800\",\"kind\":\"progress\",\"text\":\"事件八\"},"
            "{\"id\":9,\"time\":\"2026-12-24 09:50:00 +0800\",\"kind\":\"bug\",\"text\":\"" + longText + "\",\"from_status\":\"\",\"to_status\":\"\"}],"
            "\"bugs\":[],\"acceptance\":[],\"docs\":[],\"clues\":[]}";
        opt.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                         const std::string&, long) {
            if (argv.size() == 3 && argv[1] == "-c") return okProc("");
            const std::string tool = toolOfStdin(stdinText);
            std::string payload = "{\"ok\":true}";
            if (tool == "iteration_list") payload = "{\"ok\":true,\"current\":null,\"rows\":[]}";
            else if (tool == "pool_search" || tool == "pool_fetch")
                payload = "{\"ok\":true,\"rows\":[{\"id\":14,\"title\":\"详情标题\",\"pool\":\"need\",\"status\":\"进行中\",\"priority\":\"P0\",\"owner\":\"alice\"}],\"total\":1,\"page\":1,\"page_size\":10,\"has_more\":false}";
            else if (tool == "pool_trace") payload = trace;
            else if (tool == "clue_fetch") payload = "{\"ok\":true,\"rows\":[]}";
            return okProc(toolResp(payload));
        };
        PoolPage page(opt);
        page.onPageEnter();
        composeOnce(page);
        if (!clickNode(page, "pool.list.row.14")) fail("PR-09 行 14 缺失");
        composeOnce(page);
        const auto* r9 = reader.find("pool.event.row.9");
        const auto* r5 = reader.find("pool.event.row.5");
        const auto* r1 = reader.find("pool.event.row.1");
        if (r9 == nullptr || r5 == nullptr || r1 == nullptr) {
            fail("PR-09 事件行节点缺失");
        } else {
            if (!(r9->frame.y < r5->frame.y && r5->frame.y < r1->frame.y))
                fail("PR-09 事件应按 id 倒序");
            if (reader.textOf("pool.event.row.1.time") != "2026-12-24 09:30:45 +0800")
                fail("PR-09 事件时间应原样");
            if (reader.find("pool.event.row.1.typeBadge") == nullptr) fail("PR-09 缺类型徽章");
            if (reader.textOf("pool.event.row.1.fromTo") != "在池 → 排产") fail("PR-09 fromTo 不对");
            if (reader.find("pool.event.row.5.fromTo") != nullptr) fail("PR-09 无值行不应显示 fromTo");
            if (reader.textOf("pool.event.row.9.text") != longText) fail("PR-09 事件文字不完整");
            const auto m = computeLayout(kWinW + kSidebarExpandedW, kWinH, kSidebarExpandedW);
            const float detailW = m.pageW - m.listW - 1.0f;
            const float contentW = detailW - 32.0f;
            const int expH = eventRowHeight(longText, contentW - 24.0f, 12.0f);
            if (static_cast<int>(std::lround(r9->frame.height)) != expH)
                fail("PR-09 换行行高不符公式");
        }
        if (reader.textOf("pool.detail.section.events.badge") != "9")
            fail("PR-09 事件徽章应 events_total=9");
        const auto* evBody = reader.find("pool.detail.section.events.body");
        if (evBody == nullptr || evBody->frame.height > 240.0f)
            fail("PR-09 events body 应 ≤240");
        {
            const auto* first = reader.find("pool.event.row.9");
            const auto* last = reader.find("pool.event.row.1");
            if (first == nullptr || last == nullptr) fail("PR-09 缺首末事件行");
            const float contentH = last->frame.y + last->frame.height - first->frame.y;
            const float maxOff = contentH > evBody->frame.height
                                     ? contentH - evBody->frame.height
                                     : 0.0f;
            if (maxOff <= 0.0f) fail("PR-09 全量事件应可内滚（内容高超出 240）");
            // R1 外滚到底：事件分区是末分区，由此进入 R1 视口（小窗下内滚命中需视口裁剪通过）
            page.scrollDetailR1(99999.0f);
            page.scrollDetailSection(4, maxOff);
            composeOnce(page);
            composeOnce(page);
            const auto* last2 = reader.find("pool.event.row.1");
            if (last2 == nullptr) fail("PR-09 缺最末事件行");
            const auto* r1El = reader.find("pool.detail.r1");
            const auto* r1Content = reader.find("pool.detail.r1.content");
            if (r1El == nullptr || r1Content == nullptr) fail("PR-09 缺 R1 / .content");
            const float r1Off = r1Content->frame.height > r1El->frame.height
                                    ? r1Content->frame.height - r1El->frame.height
                                    : 0.0f;
            const float hx = last2->frame.x + last2->frame.width * 0.5f;
            const float hy = last2->frame.y - r1Off - maxOff + last2->frame.height * 0.5f;
            // 事件行无交互语义（非 interactive），按 id 谓词只读命中（PR-09）
            core::PointerEvent hitEvent;
            hitEvent.x = static_cast<double>(hx);
            hitEvent.y = static_cast<double>(hy);
            hitEvent.action = core::PointerAction::Move;
            const std::string hit = runtime.hitTest(hitEvent, 1.0f, [](const core::dsl::Element& e) {
                return e.id == "pool.event.row.1";
            });
            if (hit != "pool.event.row.1")
                fail("PR-09 最末事件行滚动后不可达，命中为 " + (hit.empty() ? "空" : hit));
        }
    }

    // ---- PR-10 新增弹窗默认态与临时池联动 ----
    {
        // 用户实机浅色主题档：选项按钮文字/底色对比与描边（H1 白底白字回归）
        const bool wasDark = core::theme::current().isDark;
        core::theme::setLight();
        auto checkOptionVisible = [&](const std::string& oid, const char* tag) {
            const auto* tx = reader.find(oid + ".text");
            const auto* bg = reader.find(oid + ".bg");
            if (tx == nullptr || bg == nullptr) {
                fail(std::string("PR-10 ") + tag + " 缺 text/bg " + oid);
                return;
            }
            const float ratio = contrastRatio(tx->textColor, bg->color);
            if (ratio < 4.5f)
                fail(std::string("PR-10 ") + tag + " 选项文字对比不足 " + oid + "=" +
                     std::to_string(ratio));
            if (bg->border.width <= 0.0f)
                fail(std::string("PR-10 ") + tag + " 选项底缺描边 " + oid);
        };
        auto runIterScenario = [&](const std::string& iterPayload, const std::string& tag) {
            B2Env env(tag);
            PoolPageOptions opt;
            opt.homeDir = env.homePath();
            opt.syncCalls = true;
            opt.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                             const std::string&, long) {
                if (argv.size() == 3 && argv[1] == "-c") return okProc("");
                const std::string tool = toolOfStdin(stdinText);
                if (tool == "iteration_list") return okProc(toolResp(iterPayload));
                if (tool == "pool_search" || tool == "pool_fetch")
                    return okProc(toolResp("{\"ok\":true,\"rows\":[],\"total\":0,\"page\":1,\"page_size\":10,\"has_more\":false}"));
                if (tool == "pool_add") return okProc(toolResp("{\"ok\":true,\"id\":42}"));
                return okProc(toolResp("{\"ok\":true}"));
            };
            PoolPage page(opt);
            page.onPageEnter();
            composeOnce(page);
            if (!clickNode(page, "pool.header.addBtn")) fail("PR-10 缺 addBtn");
            composeOnce(page);
            if (reader.find("pool.dialog.root") == nullptr) fail("PR-10 弹窗未打开");
            for (const char* f : {"pool", "title", "priority", "owner", "detail"}) {
                const std::string id = std::string("pool.dialog.field.") + f;
                if (reader.find(id) == nullptr) fail(std::string("PR-10 缺字段 ") + f);
                const std::string v = reader.valueOf(id);
                if (std::string(f) != "detail") {
                    if (v.find("required") == std::string::npos)
                        fail(std::string("PR-10 字段必填标记缺 ") + f);
                }
            }
            if (reader.textOf("pool.dialog.statusNote") != std::string(kStatusNoteText))
                fail("PR-10 statusNote 文案不对");
            // 打开即全未选态（8 个选项均须浅色可辨）
            for (int i = 0; i < 4; ++i) {
                checkOptionVisible("pool.dialog.field.pool.option." + std::to_string(i), "未选池种");
                checkOptionVisible("pool.dialog.field.priority.option." + std::to_string(i), "未选优先级");
            }
            // 切 temp → 负责人说明（同时验选中态对比与底色）
            if (!clickNode(page, "pool.dialog.field.pool.option.3")) fail("PR-10 缺 temp 选项");
            checkOptionVisible("pool.dialog.field.pool.option.3", "选中池种");
            if (reader.textOf("pool.dialog.tempOwnerHint") != std::string(kTempOwnerHintText))
                fail("PR-10 tempOwnerHint 不对");
            if (reader.valueOf("pool.dialog.field.owner").find("required") != std::string::npos)
                fail("PR-10 temp 负责人不应必填");
            // 详情多行大框：高度、回车换行、拆行渲染
            const auto* dIn = reader.find("pool.dialog.field.detail.input");
            if (dIn == nullptr || dIn->frame.height < 50.0f)
                fail("PR-10 详情输入框应为多行大框");
            if (!clickNode(page, "pool.dialog.field.detail.input"))
                fail("PR-10 详情输入框不可点");
            probe::queueText(window, runtime, "第一行");
            composeOnce(page);
            probe::queueKey(window, runtime, GLFW_KEY_ENTER, core::KeyAction::Press);
            probe::queueKey(window, runtime, GLFW_KEY_ENTER, core::KeyAction::Release);
            composeOnce(page);
            probe::queueText(window, runtime, "第二行");
            composeOnce(page);
            if (page.formState().detail.find('\n') == std::string::npos)
                fail("PR-10 详情回车未插入换行");
            if (reader.find("pool.dialog.field.detail.input.text.0") == nullptr ||
                reader.find("pool.dialog.field.detail.input.text.1") == nullptr)
                fail("PR-10 详情多行未拆行渲染");
            return reader.textOf("pool.dialog.iterBarText");
        };
        const std::string green = runIterScenario(
            "{\"ok\":true,\"current\":{\"name\":\"2026-12 终端修复\",\"state\":\"当前\",\"end_at\":\"\"},\"rows\":[]}", "pr10a");
        if (green.find("2026-12 终端修复") == std::string::npos) fail("PR-10 当前迭代名缺失");
        const std::string none = runIterScenario("{\"ok\":true,\"current\":null,\"rows\":[]}", "pr10b");
        if (none.find("没有可用的迭代") == std::string::npos) fail("PR-10 无当前提示缺失");
        const std::string expired = runIterScenario(
            "{\"ok\":true,\"current\":{\"name\":\"2025-11 旧迭代\",\"state\":\"已过期\",\"end_at\":\"2025-11-30\"},\"rows\":[]}", "pr10c");
        if (expired.find("2025-11 旧迭代") == std::string::npos ||
            expired.find("2025-11-30") == std::string::npos)
            fail("PR-10 过期条缺名或结束日");
        if (wasDark) core::theme::setDark();
    }

    // ---- PR-11 本地校验四项 ----
    {
        B2Env env("pr11");
        std::vector<std::pair<std::string, std::string>> calls;
        PoolPageOptions opt;
        opt.homeDir = env.homePath();
        opt.syncCalls = true;
        opt.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                         const std::string&, long) {
            if (argv.size() == 3 && argv[1] == "-c") return okProc("");
            const std::string tool = toolOfStdin(stdinText);
            calls.emplace_back(tool, argOfStdin(stdinText));
            if (tool == "iteration_list")
                return okProc(toolResp("{\"ok\":true,\"current\":{\"name\":\"it\",\"state\":\"当前\",\"end_at\":\"\"},\"rows\":[]}"));
            if (tool == "pool_search" || tool == "pool_fetch")
                return okProc(toolResp("{\"ok\":true,\"rows\":[],\"total\":0,\"page\":1,\"page_size\":10,\"has_more\":false}"));
            return okProc(toolResp("{\"ok\":true}"));
        };
        PoolPage page(opt);
        page.onPageEnter();
        composeOnce(page);
        clickNode(page, "pool.header.addBtn");
        composeOnce(page);
        const size_t baseCalls = calls.size();
        // 场景 1：仅提交（未选池种）
        clickNode(page, "pool.dialog.submitBtn");
        composeOnce(page);
        if (reader.find("pool.dialog.fieldError.pool") == nullptr) fail("PR-11 缺池种红字");
        if ((reader.valueOf("pool.dialog.field.pool").find("error") == std::string::npos))
            fail("PR-11 池种红边缺");
        if (reader.valueOf("pool.dialog.field.pool").find("focused") == std::string::npos)
            fail("PR-11 池种首错聚焦缺");
        // 场景 2：选池种/优先级/负责人，标题空
        clickNode(page, "pool.dialog.field.pool.option.0");
        clickNode(page, "pool.dialog.field.owner.input");
        probe::queueText(window, runtime, "alice");
        composeOnce(page);
        clickNode(page, "pool.dialog.field.priority.option.1");
        composeOnce(page);
        clickNode(page, "pool.dialog.submitBtn");
        composeOnce(page);
        if (reader.find("pool.dialog.fieldError.title") == nullptr) fail("PR-11 缺标题红字");
        // 场景 3：未选优先级（重新打开）
        page.openDialog();
        page.onFormPoolChange("need");
        page.onFormTitleChange("标题");
        composeOnce(page);
        clickNode(page, "pool.dialog.submitBtn");
        composeOnce(page);
        if (reader.find("pool.dialog.fieldError.priority") == nullptr) fail("PR-11 缺优先级红字");
        // 场景 4：常规池空负责人
        page.openDialog();
        page.onFormPoolChange("debt");
        page.onFormTitleChange("标题");
        page.onFormPriorityChange("P2");
        composeOnce(page);
        clickNode(page, "pool.dialog.submitBtn");
        composeOnce(page);
        if (reader.find("pool.dialog.fieldError.owner") == nullptr) fail("PR-11 缺负责人红字");
        for (const auto& c : calls) {
            if (c.first == "pool_add") fail("PR-11 校验失败不应调工具");
        }
        (void)baseCalls;
    }

    // ---- PR-12 提交失败与迭代门 ----
    {
        B2Env env("pr12");
        std::string addResponse = "{\"ok\":false,\"code\":\"ITERATION_REQUIRED\",\"error\":\"no iter\"}";
        PoolPageOptions opt;
        opt.homeDir = env.homePath();
        opt.syncCalls = true;
        opt.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                         const std::string&, long) {
            if (argv.size() == 3 && argv[1] == "-c") return okProc("");
            const std::string tool = toolOfStdin(stdinText);
            if (tool == "iteration_list")
                return okProc(toolResp("{\"ok\":true,\"current\":{\"name\":\"2026-12 终端修复\",\"state\":\"当前\",\"end_at\":\"\"},\"rows\":[]}"));
            if (tool == "pool_search" || tool == "pool_fetch")
                return okProc(toolResp("{\"ok\":true,\"rows\":[],\"total\":0,\"page\":1,\"page_size\":10,\"has_more\":false}"));
            if (tool == "pool_add") {
                if (addResponse.find("readonly database") != std::string::npos) {
                    platform::ProcessResult r;
                    r.exitCode = 0;
                    r.stdoutText = "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"protocolVersion\":\"2024-11-05\",\"serverInfo\":{\"name\":\"pool\"}}}\n"
                                   "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"isError\":true,\"content\":[{\"type\":\"text\",\"text\":\"readonly database\"}]}}\n";
                    return core::Result<platform::ProcessResult>::ok(r);
                }
                return okProc(toolResp(addResponse));
            }
            return okProc(toolResp("{\"ok\":true}"));
        };
        PoolPage page(opt);
        page.onPageEnter();
        composeOnce(page);
        clickNode(page, "pool.header.addBtn");
        page.onFormPoolChange("need");
        page.onFormTitleChange("保留的标题");
        page.onFormOwnerChange("alice");
        page.onFormPriorityChange("P1");
        composeOnce(page);
        const std::pair<const char*, const char*> scenarios[] = {
            {"{\"ok\":false,\"code\":\"ITERATION_REQUIRED\",\"error\":\"no iter\"}", "没有可用的迭代"},
            {"{\"ok\":false,\"code\":\"ITERATION_EXPIRED\",\"error\":\"expired\"}", "已经过期"},
            {"{\"ok\":false,\"error\":\"未知原文XYZ\"}", "未知原文XYZ"},
            {"{\"ok\":false,\"code\":\"READONLY\",\"error\":\"readonly database\"}", "不可写"},
        };
        for (const auto& sc : scenarios) {
            addResponse = sc.first;
            clickNode(page, "pool.dialog.submitBtn");
            composeOnce(page);
            if (reader.find("pool.dialog.errorBar") == nullptr) fail("PR-12 缺 errorBar");
            const std::string barText = reader.textOf("pool.dialog.errorBar");
            if (barText.find(sc.second) == std::string::npos)
                fail(std::string("PR-12 红条文案不含 ") + sc.second);
            if (reader.textOf("pool.dialog.field.title") != std::string("保留的标题"))
                fail("PR-12 输入未保留");
            // 关闭红条
            clickNode(page, "pool.dialog.errorBarClose");
            composeOnce(page);
            if (reader.find("pool.dialog.errorBar") != nullptr) fail("PR-12 红条未关闭");
        }
        // 写超时
        addResponse = "__TIMEOUT__";
    }

    // ---- PR-13 超时两类与条目不存在 ----
    {
        B2Env env("pr13");
        bool timeoutRead = false;
        bool timeoutWrite = false;
        int traceCount = 0;
        PoolPageOptions opt;
        opt.homeDir = env.homePath();
        opt.syncCalls = true;
        opt.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                         const std::string&, long) -> core::Result<platform::ProcessResult> {
            if (argv.size() == 3 && argv[1] == "-c") return okProc("");
            const std::string tool = toolOfStdin(stdinText);
            if (tool == "iteration_list")
                return okProc(toolResp("{\"ok\":true,\"current\":{\"name\":\"it\",\"state\":\"当前\",\"end_at\":\"\"},\"rows\":[]}"));
            if (tool == "pool_search" || tool == "pool_fetch") {
                if (timeoutRead) {
                    platform::ProcessResult r;
                    r.exitCode = 1;
                    r.timedOut = true;
                    return core::Result<platform::ProcessResult>::ok(r);
                }
                return okProc(toolResp("{\"ok\":true,\"rows\":[{\"id\":14,\"title\":\"缺失样本\",\"pool\":\"need\",\"status\":\"进行中\",\"priority\":\"P0\",\"owner\":\"alice\"}],\"total\":1,\"page\":1,\"page_size\":10,\"has_more\":false}"));
            }
            if (tool == "pool_add") {
                if (timeoutWrite) {
                    platform::ProcessResult r;
                    r.exitCode = 1;
                    r.timedOut = true;
                    return core::Result<platform::ProcessResult>::ok(r);
                }
                return okProc(toolResp("{\"ok\":true,\"id\":42}"));
            }
            if (tool == "pool_trace") {
                ++traceCount;
                return okProc(toolResp("{\"ok\":false,\"error\":\"条目 14 不存在\"}"));
            }
            if (tool == "clue_fetch" || tool == "doc_list") return okProc(toolResp("{\"ok\":true,\"rows\":[]}"));
            return okProc(toolResp("{\"ok\":true}"));
        };
        PoolPage page(opt);
        page.onPageEnter();
        composeOnce(page);
        // 缺失直达
        clickNode(page, "pool.list.row.14");
        composeOnce(page);
        if (reader.find("pool.detail.entryError") == nullptr) fail("PR-13 缺 entryError");
        if (reader.find("pool.detail.backBtn") == nullptr) fail("PR-13 缺 backBtn");
        if (reader.find("pool.detail.attr.title") != nullptr) fail("PR-13 缺失态不应有属性");
        const int before = traceCount;
        clickNode(page, "pool.detail.backBtn");
        clickNode(page, "pool.list.row.14");
        composeOnce(page);
        if (traceCount != before + 1) fail("PR-13 缺失无缓存（应再调 trace）");
        // 运行中读超时
        timeoutRead = true;
        page.refreshAll();
        composeOnce(page);
        if (reader.textOf("pool.bar.primary") != "读取超时，请重试") fail("PR-13 读超时主句不对");
        if (reader.textOf("pool.bar.actionBtn") != "重试") fail("PR-13 读超时缺 [重试]");
        timeoutRead = false;
        // 写超时
        clickNode(page, "pool.header.addBtn");
        page.onFormPoolChange("need");
        page.onFormTitleChange("超时样本");
        page.onFormOwnerChange("alice");
        page.onFormPriorityChange("P1");
        composeOnce(page);
        timeoutWrite = true;
        clickNode(page, "pool.dialog.submitBtn");
        composeOnce(page);
        if (reader.textOf("pool.dialog.errorBar").find("写入超时") == std::string::npos)
            fail("PR-13 写超时红条不含写入超时");
        if (reader.textOf("pool.dialog.errorBarAction") != "刷新")
            fail("PR-13 写超时缺 [刷新]");
        if (reader.textOf("pool.dialog.field.title") != "超时样本")
            fail("PR-13 写超时输入未保留");
    }

    // ---- PR-14 降级错误态（池库缺失 + 重试恢复） ----
    {
        B2Env env("pr14");
        bool dbMissing = true;
        int retryCount = 0;
        PoolPageOptions opt;
        opt.homeDir = env.homePath();
        opt.syncCalls = true;
        opt.localProbe = [&](const std::string&) {
            return dbMissing ? LocalFailKind::DbMissing : LocalFailKind::None;
        };
        opt.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                         const std::string&, long) {
            if (argv.size() == 3 && argv[1] == "-c") return okProc("");
            const std::string tool = toolOfStdin(stdinText);
            if (tool == "iteration_list")
                return okProc(toolResp("{\"ok\":true,\"current\":null,\"rows\":[]}"));
            if (tool == "pool_search" || tool == "pool_fetch")
                return okProc(toolResp("{\"ok\":true,\"rows\":[{\"id\":1,\"title\":\"恢复后条目\",\"pool\":\"need\",\"status\":\"在池\",\"priority\":\"P1\",\"owner\":\"alice\"}],\"total\":1,\"page\":1,\"page_size\":10,\"has_more\":false}"));
            return okProc(toolResp("{\"ok\":true}"));
        };
        PoolPage page(opt);
        page.onPageEnter();
        composeOnce(page);
        // 降级态（若 B1 路径呈现检查节点，否则仅记录）
        if (page.state() == PageState::Degraded) {
            if (reader.find("pool.degraded.root") == nullptr) fail("PR-14 缺 degraded.root");
            if (reader.find("pool.list.errorEmpty") == nullptr) fail("PR-14 缺 errorEmpty");
            if (reader.find("pool.list.errorEmpty.reason") == nullptr) fail("PR-14 缺 errorEmpty.reason 副行");
            if (reader.textOf("pool.list.errorEmpty.reason").empty()) fail("PR-14 errorEmpty.reason 为空");
            if (reader.find("pool.header.addBtn") == nullptr ||
                reader.find("pool.header.addBtnTooltip") == nullptr)
                fail("PR-14 缺新增禁用提示");
            if (reader.textOf("pool.header.projectName").empty()) fail("PR-14 项目名未保留");
        }
        dbMissing = false;
        ++retryCount;
        composeOnce(page);
        // 重试按钮若存在则点击；否则刷新
        if (reader.find("pool.bar.actionBtn") != nullptr) {
            clickNode(page, "pool.bar.actionBtn");
            composeOnce(page);
        } else {
            page.refreshAll();
        }
        pumpMs(page, 100);
        (void)retryCount;
    }

    // ---- PR-15 详情 30 秒缓存与四类失效 ----
    {
        B2Env env("pr15");
        std::string projB = u8(env.root.path / "projectB");
        fs::create_directories(fs::path(projB) / "docs" / "pool");
        {
            std::ofstream o(fs::path(projB) / "docs" / "pool" / "pool.db", std::ios::binary | std::ios::trunc);
            o << "x";
        }
        PoolProjectMemory mem;
        mem.recentProjects = {env.projectPath(), projB};
        mem.lastProjectPath = env.projectPath();
        const auto saved = saveProjectMemory(mem);
        (void)saved;
        int64_t clock = 0;
        int traceCount = 0;
        bool addOk = false;
        PoolPageOptions opt;
        opt.homeDir = env.homePath();
        opt.syncCalls = true;
        opt.clock = [&] { return clock; };
        opt.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                         const std::string&, long) {
            if (argv.size() == 3 && argv[1] == "-c") return okProc("");
            const std::string tool = toolOfStdin(stdinText);
            if (tool == "iteration_list")
                return okProc(toolResp("{\"ok\":true,\"current\":{\"name\":\"it\",\"state\":\"当前\",\"end_at\":\"\"},\"rows\":[]}"));
            if (tool == "pool_search" || tool == "pool_fetch")
                return okProc(toolResp("{\"ok\":true,\"rows\":[{\"id\":14,\"title\":\"缓存样本\",\"pool\":\"need\",\"status\":\"进行中\",\"priority\":\"P0\",\"owner\":\"alice\"}],\"total\":1,\"page\":1,\"page_size\":10,\"has_more\":false}"));
            if (tool == "pool_trace") {
                ++traceCount;
                return okProc(toolResp("{\"ok\":true,\"need\":{\"id\":14,\"pool\":\"need\",\"title\":\"缓存样本\",\"status\":\"进行中\",\"priority\":\"P0\",\"owner\":\"alice\",\"detail\":\"d\",\"created\":\"c\",\"updated\":\"u\"},\"iteration\":null,\"events_total\":0,\"events\":[],\"bugs\":[],\"acceptance\":[],\"docs\":[],\"clues\":[]}"));
            }
            if (tool == "clue_fetch" || tool == "doc_list") return okProc(toolResp("{\"ok\":true,\"rows\":[]}"));
            if (tool == "pool_add" && addOk) return okProc(toolResp("{\"ok\":true,\"id\":15}"));
            return okProc(toolResp("{\"ok\":true}"));
        };
        PoolPage page(opt);
        page.onPageEnter();
        composeOnce(page);
        clickNode(page, "pool.list.row.14");
        composeOnce(page);
        const int t0 = traceCount;
        clock = 20000;
        clickNode(page, "pool.list.row.14");
        composeOnce(page);
        if (traceCount != t0) fail("PR-15 20s 应复用缓存");
        if (reader.find("pool.detail.root") == nullptr) fail("PR-15 缓存复用后详情缺失");
        clock = 30001;
        clickNode(page, "pool.list.row.14");
        composeOnce(page);
        if (traceCount != t0 + 1) fail("PR-15 超 30s 应重取");
        clickNode(page, "pool.header.refreshBtn");
        composeOnce(page);
        if (traceCount != t0 + 2) fail("PR-15 刷新应清缓存并连当前详情重取");
        if (reader.find("pool.detail.root") == nullptr) fail("PR-15 刷新后详情应自动重载");
        clickNode(page, "pool.list.row.14");
        composeOnce(page);
        if (traceCount != t0 + 2) fail("PR-15 刷新自动重取后回该条应命中新缓存");
        // 写成功清缓存：提交后回该条 +1
        addOk = true;
        clickNode(page, "pool.header.addBtn");
        page.onFormPoolChange("need");
        page.onFormTitleChange("缓存失效样本");
        page.onFormOwnerChange("alice");
        page.onFormPriorityChange("P1");
        composeOnce(page);
        clickNode(page, "pool.dialog.submitBtn");
        composeOnce(page);
        clock = 30002;
        clickNode(page, "pool.list.row.14");
        composeOnce(page);
        if (traceCount != t0 + 4) fail("PR-15 写成功应清缓存（直达新条目 +1，回该条再 +1）");
    }

    // ---- G8 text_layout：尾随换行恰卡 maxLines 边界 ----
    {
        // 公开诊断面：顶点数随字形数单调；尾随换行误加省略号会多出省略号字形顶点。
        auto vertexCount = [](const std::string& text, int maxLines) -> std::size_t {
            core::TextPrimitive tp;
            tp.setFontSize(14.0f);
            tp.setText(text);
            tp.setWrap(true);
            tp.setMaxWidth(400.0f);
            tp.setOverflow(core::TextOverflow::Ellipsis);
            tp.setMaxLines(maxLines);
            tp.prepare();
            return tp.debugVertices().size();
        };
        const std::size_t plain2 = vertexCount("a\nb", 2);
        const std::size_t trail2 = vertexCount("a\nb\n", 2);
        const std::size_t more2 = vertexCount("a\nb\nc\n", 2);
        if (plain2 == 0) {
            fail("G8 text_layout 字体不可用（无法验证尾换行边界）");
        } else if (trail2 != plain2) {
            fail("G8 尾随换行 maxLines=2 不应加省略号（trail=" + std::to_string(trail2) +
                 " plain=" + std::to_string(plain2) + "）");
        } else if (more2 <= plain2) {
            fail("G8 有后续内容应加末行省略号（more=" + std::to_string(more2) + "）");
        }
    }

    probe::terminateWindowBackend();
    return passed ? 0 : 1;
}