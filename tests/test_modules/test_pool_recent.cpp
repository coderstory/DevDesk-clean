// 组 6 最近项目 LRU 与去重 UT-RECENT-01..09,11（原 10/12 已删/并入）。
#include "doctest.h"
#include "test_support.h"

#include "module_pool/pool_page.h"
#include "module_pool/pool_project_store.h"
#include "platform/git/git_paths.h"
#include "platform/json.h"
#include "platform/process_runner.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>

namespace fs = std::filesystem;
using namespace module::pool;

namespace {

std::string u8(const fs::path& p) { return platform::git::pathToUtf8(p); }

std::string makeProject(const fs::path& root, const std::string& name) {
    const fs::path dir = root / name;
    fs::create_directories(dir / "docs" / "pool");
    std::ofstream o(dir / "docs" / "pool" / "pool.db", std::ios::binary | std::ios::trunc);
    o << "x";
    return u8(dir);
}

void makeFakeHome(const fs::path& home, const fs::path& pluginDir) {
    const auto& closure = pluginClosureFiles();
    for (const auto& rel : closure) {
        const fs::path f = pluginDir / platform::git::utf8ToPath(rel);
        fs::create_directories(f.parent_path());
        std::ofstream o(f, std::ios::binary | std::ios::trunc);
        o << "# stub";
    }
    const fs::path ij = home / ".omp" / "plugins";
    fs::create_directories(ij);
    std::ofstream o(ij / "installed_plugins.json", std::ios::binary | std::ios::trunc);
    o << "{\"version\":1,\"plugins\":{\"devflow@dev-zcode-plugins\":[{\"installPath\":\""
      << u8(fs::absolute(pluginDir)) << "\",\"lastUpdated\":\"2026-01-01\"}]}}";
}

platform::ProcessRunner okRunner(std::atomic<int>* calls) {
    return [calls](const std::vector<std::string>& argv, const std::string& stdinText,
                   const std::string&, long) -> core::Result<platform::ProcessResult> {
        if (calls) ++(*calls);
        platform::ProcessResult r;
        r.exitCode = 0;
        const bool isToolCall = argv.size() > 3 && argv[1] == "-u";
        if (isToolCall && stdinText.find("tools/call") != std::string::npos) {
            r.stdoutText =
                "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"protocolVersion\":\"2024-11-05\","
                "\"serverInfo\":{\"name\":\"pool\"}}}\n"
                "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"isError\":false,\"content\":"
                "[{\"type\":\"text\",\"text\":\"{\\\"ok\\\":true,\\\"rows\\\":[],"
                "\\\"current\\\":null}\"}]}}\n";
        }
        return core::Result<platform::ProcessResult>::ok(r);
    };
}

struct RecentEnv {
    test_support::TempDir root;
    test_support::ScopedEnv dataRoot;
    explicit RecentEnv(const std::string& tag)
        : root(tag, "devdesk_pool_recent_"),
          dataRoot("DEVDESK_DATA_ROOT", u8(root.path / "data").c_str()) {
        fs::create_directories(root.path / "data");
    }
};

} // namespace

REGISTER_TEST(ut_recent_01, "UT-RECENT-01 空文件：打开 A 再 B → [B,A] last=B", {
    RecentEnv env("r01");
    DOCTEST_CHECK(recordProjectOpened("D:/Proj/A").isOk());
    DOCTEST_CHECK(recordProjectOpened("D:/Proj/B").isOk());
    const auto mem = loadProjectMemory();
    DOCTEST_REQUIRE_EQ(mem.recentProjects.size(), static_cast<size_t>(2));
    DOCTEST_CHECK_EQ(mem.recentProjects[0], std::string("D:/Proj/B"));
    DOCTEST_CHECK_EQ(mem.recentProjects[1], std::string("D:/Proj/A"));
    DOCTEST_CHECK_EQ(mem.lastProjectPath, std::string("D:/Proj/B"));
    return true;
})

REGISTER_TEST(ut_recent_02, "UT-RECENT-02 已有 8 条再打开第 9 个 → 淘汰最旧", {
    RecentEnv env("r02");
    PoolProjectMemory mem;
    for (int i = 0; i < 8; ++i) mem.recentProjects.push_back("D:/Proj/P" + std::to_string(i));
    mem.lastProjectPath = mem.recentProjects[0];
    DOCTEST_REQUIRE(saveProjectMemory(mem).isOk());
    DOCTEST_CHECK(recordProjectOpened("D:/Proj/Ninth").isOk());
    const auto after = loadProjectMemory();
    DOCTEST_REQUIRE_EQ(after.recentProjects.size(), static_cast<size_t>(8));
    DOCTEST_CHECK_EQ(after.recentProjects.front(), std::string("D:/Proj/Ninth"));
    for (const auto& p : after.recentProjects) DOCTEST_CHECK(p != "D:/Proj/P7");
    return true;
})

REGISTER_TEST(ut_recent_03, "UT-RECENT-03 重复打开 A 去重前移", {
    RecentEnv env("r03");
    PoolProjectMemory mem;
    mem.recentProjects = {"D:/Proj/B", "D:/Proj/A"};
    mem.lastProjectPath = "D:/Proj/B";
    DOCTEST_REQUIRE(saveProjectMemory(mem).isOk());
    DOCTEST_CHECK(recordProjectOpened("D:/Proj/A").isOk());
    const auto after = loadProjectMemory();
    DOCTEST_REQUIRE_EQ(after.recentProjects.size(), static_cast<size_t>(2));
    DOCTEST_CHECK_EQ(after.recentProjects[0], std::string("D:/Proj/A"));
    DOCTEST_CHECK_EQ(after.recentProjects[1], std::string("D:/Proj/B"));
    return true;
})

REGISTER_TEST(ut_recent_04, "UT-RECENT-04 规范化去重（折叠尾分隔/./../大小写，保留后打开显示）", {
    RecentEnv env("r04");
    DOCTEST_CHECK(recordProjectOpened("D:/Proj/A/").isOk());
    DOCTEST_CHECK(recordProjectOpened("d:/proj/a").isOk());
    auto mem = loadProjectMemory();
    DOCTEST_REQUIRE_EQ(mem.recentProjects.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(mem.recentProjects[0], std::string("d:/proj/a"));
    // ./ ../ 混合大小写
    DOCTEST_CHECK(recordProjectOpened("D:/Proj/Sub/../A/./").isOk());
    DOCTEST_CHECK(recordProjectOpened("d:/proj/a").isOk());
    mem = loadProjectMemory();
    DOCTEST_REQUIRE_EQ(mem.recentProjects.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(normalizeProjectKey("D:/Proj/A/"), normalizeProjectKey("d:/proj/a"));
    return true;
})

REGISTER_TEST(ut_recent_05, "UT-RECENT-05 坏 JSON / 缺字段 / 类型不符 → 回退空记忆；写失败不阻断", {
    RecentEnv env("r05");
    const fs::path file = poolManagerFile();
    const char* bad[] = {"{", "{}", "{\"lastProjectPath\":123,\"recentProjects\":\"x\"}"};
    for (const char* text : bad) {
        {
            std::ofstream o(file, std::ios::binary | std::ios::trunc);
            o << text;
        }
        const auto mem = loadProjectMemory();
        DOCTEST_CHECK(mem.lastProjectPath.empty());
        DOCTEST_CHECK(mem.recentProjects.empty());
    }
    // 写失败（目标位置被目录占用）：返回失败不崩、调用方只记日志
    fs::remove(file);
    fs::create_directories(file);
    const auto res = saveProjectMemory(PoolProjectMemory{});
    DOCTEST_CHECK(res.isFail());
    fs::remove_all(file);
    return true;
})

REGISTER_TEST(ut_recent_06, "UT-RECENT-06 清理失效项（2 可用 + 1 本地失效 + 1 DB_* 会话标记）", {
    PoolProjectMemory mem;
    mem.recentProjects = {"D:/Proj/A", "D:/Proj/B", "D:/Proj/Missing", "D:/Proj/OldDb"};
    mem.lastProjectPath = "D:/Proj/OldDb";
    std::set<std::string> unavailable = {normalizeProjectKey("D:/Proj/Missing"),
                                         normalizeProjectKey("D:/Proj/OldDb")};
    const size_t removed = cleanupUnavailableProjects(mem, unavailable);
    DOCTEST_CHECK_EQ(removed, static_cast<size_t>(2));
    DOCTEST_REQUIRE_EQ(mem.recentProjects.size(), static_cast<size_t>(2));
    DOCTEST_CHECK_EQ(mem.recentProjects[0], std::string("D:/Proj/A"));
    DOCTEST_CHECK_EQ(mem.recentProjects[1], std::string("D:/Proj/B"));
    DOCTEST_CHECK(mem.lastProjectPath.empty());
    return true;
})

REGISTER_TEST(ut_recent_07, "UT-RECENT-07 打开失败（本地类/工具类）不落盘", {
    RecentEnv env("r07");
    const std::string a = makeProject(env.root.path, "A");
    PoolProjectMemory mem;
    mem.lastProjectPath = a;
    DOCTEST_REQUIRE(saveProjectMemory(mem).isOk());
    const auto before = loadProjectMemory();

    // 本地类失败
    {
        PoolPageOptions opt;
        opt.syncCalls = true;  // UT-RECENT 钉打开收口语义
        opt.syncCalls = true;  // UT-RECENT 钉打开收口语义（异步打开见 PR-03）
        opt.localProbe = [](const std::string&) { return LocalFailKind::DirMissing; };
        opt.homeDir = u8(env.root.path / "empty_home");
        PoolPage page(opt);
        page.onPageEnter();
        DOCTEST_CHECK(page.state() == PageState::Empty);
    }
    // 工具类失败（无插件闭包）
    {
        PoolPageOptions opt;
        opt.syncCalls = true;  // UT-RECENT 钉打开收口语义
        opt.homeDir = u8(env.root.path / "empty_home");
        opt.runner = okRunner(nullptr);
        PoolPage page(opt);
        page.onPageEnter();
        DOCTEST_CHECK(page.state() == PageState::Empty);
        DOCTEST_CHECK(page.hasPageError());
    }
    const auto after = loadProjectMemory();
    DOCTEST_CHECK_EQ(after.lastProjectPath, before.lastProjectPath);
    DOCTEST_CHECK_EQ(after.recentProjects.size(), before.recentProjects.size());
    return true;
})

REGISTER_TEST(ut_recent_08, "UT-RECENT-08 成功打开写盘时机与内容（单份有效 JSON）", {
    RecentEnv env("r08");
    DOCTEST_CHECK(recordProjectOpened("D:/Proj/A").isOk());
    const auto mem = loadProjectMemory();
    DOCTEST_CHECK_EQ(mem.lastProjectPath, std::string("D:/Proj/A"));
    DOCTEST_REQUIRE_EQ(mem.recentProjects.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(mem.recentProjects[0], std::string("D:/Proj/A"));
    // 文件是一份可解析 JSON（写盘单次格式化）
    std::ifstream in(poolManagerFile(), std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto parsed = platform::json::parse(text);
    DOCTEST_CHECK(parsed.isOk());
    DOCTEST_CHECK(parsed.value().isObject());
    return true;
})

REGISTER_TEST(ut_recent_09, "UT-RECENT-09 本地类失败标不可用（会话内不落盘）；工具故障不落行标记", {
    RecentEnv env("r09");
    const std::string a = makeProject(env.root.path, "A");
    // 本地类失败：last=A 且探测 DirMissing
    {
        PoolProjectMemory mem;
        mem.recentProjects = {a};
        mem.lastProjectPath = a;
        DOCTEST_REQUIRE(saveProjectMemory(mem).isOk());
        PoolPageOptions opt;
        opt.syncCalls = true;  // UT-RECENT 钉打开收口语义
        opt.localProbe = [](const std::string&) { return LocalFailKind::DirMissing; };
        PoolPage page(opt);
        page.onPageEnter();
        DOCTEST_CHECK(page.isUnavailable(a));
        const auto onDisk = loadProjectMemory();
        DOCTEST_CHECK_EQ(onDisk.recentProjects.size(), static_cast<size_t>(1));  // 不落盘
        DOCTEST_CHECK_EQ(onDisk.lastProjectPath, a);
    }
    // 工具故障：本地有效但插件缺失 → 不标行
    {
        PoolProjectMemory mem;
        mem.recentProjects = {a};
        mem.lastProjectPath = a;
        DOCTEST_REQUIRE(saveProjectMemory(mem).isOk());
        PoolPageOptions opt;
        opt.syncCalls = true;  // UT-RECENT 钉打开收口语义
        opt.homeDir = u8(env.root.path / "empty_home");
        opt.runner = okRunner(nullptr);
        PoolPage page(opt);
        page.onPageEnter();
        DOCTEST_CHECK_FALSE(page.isUnavailable(a));
        DOCTEST_CHECK(page.hasPageError());
    }
    return true;
})

REGISTER_TEST(ut_recent_11, "UT-RECENT-11 重启恢复三分支（有效/本地失效/工具失败）", {
    RecentEnv env("r11");
    const std::string a = makeProject(env.root.path, "A");
    const fs::path home = env.root.path / "home";
    makeFakeHome(home, env.root.path / "plugin");
    const fs::path dataDir = env.root.path / "data";
    (void)dataDir;

    // 有效 → 走打开流程并 Ready；不更新 lastProjectPath
    {
        PoolProjectMemory mem;
        mem.recentProjects = {a};
        mem.lastProjectPath = a;
        DOCTEST_REQUIRE(saveProjectMemory(mem).isOk());
        std::atomic<int> calls{0};
        PoolPageOptions opt;
        opt.syncCalls = true;  // UT-RECENT 钉打开收口语义
        opt.homeDir = u8(home);
        opt.runner = okRunner(&calls);
        opt.syncCalls = true;  // 打开流程在 worker（卡 §6）；本用例钉同步收口语义
        PoolPage page(opt);
        page.onPageEnter();
        DOCTEST_CHECK(page.state() == PageState::Ready);
        DOCTEST_CHECK(calls.load() >= 1);
        DOCTEST_CHECK_EQ(loadProjectMemory().lastProjectPath, a);
    }
    // 本地失效 → Empty + §7.4 错误 + 行标不可用
    {
        PoolProjectMemory mem;
        mem.recentProjects = {a};
        mem.lastProjectPath = a;
        DOCTEST_REQUIRE(saveProjectMemory(mem).isOk());
        PoolPageOptions opt;
        opt.syncCalls = true;  // UT-RECENT 钉打开收口语义
        opt.homeDir = u8(home);
        opt.localProbe = [](const std::string&) { return LocalFailKind::DirMissing; };
        PoolPage page(opt);
        page.onPageEnter();
        DOCTEST_CHECK(page.state() == PageState::Empty);
        DOCTEST_CHECK(page.pageError().key == ErrorKey::LocalDirMissing);
        DOCTEST_CHECK(page.isUnavailable(a));
        DOCTEST_CHECK_EQ(loadProjectMemory().lastProjectPath, a);
    }
    // 工具探测失败 → Empty + 首次打开/恢复失败 + 不标行
    {
        PoolProjectMemory mem;
        mem.recentProjects = {a};
        mem.lastProjectPath = a;
        DOCTEST_REQUIRE(saveProjectMemory(mem).isOk());
        PoolPageOptions opt;
        opt.syncCalls = true;  // UT-RECENT 钉打开收口语义
        opt.homeDir = u8(env.root.path / "empty_home");
        opt.runner = okRunner(nullptr);
        PoolPage page(opt);
        page.onPageEnter();
        DOCTEST_CHECK(page.state() == PageState::Empty);
        DOCTEST_CHECK(page.pageError().key == ErrorKey::FirstOpenFailed);
        DOCTEST_CHECK(page.pageError().action == std::string("重试"));
        DOCTEST_CHECK_FALSE(page.isUnavailable(a));
        DOCTEST_CHECK_EQ(loadProjectMemory().lastProjectPath, a);
    }
    return true;
})