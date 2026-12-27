// 组 5 缓存失效与上限 UT-CACHE-01..14（B2）。
#include "doctest.h"
#include "test_support.h"

#include "module_pool/pool_page.h"
#include "module_pool/pool_project_store.h"
#include "module_pool/pool_tool_client.h"
#include "platform/git/git_paths.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace module::pool;

namespace {

std::string u8(const fs::path& p) { return platform::git::pathToUtf8(p); }

std::string jsonResp(const std::string& payload) {
    auto esc = platform::json::stringify(platform::json::makeString(payload));
    return "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"protocolVersion\":\"2024-11-05\","
           "\"serverInfo\":{\"name\":\"pool\"}}}\n"
           "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"isError\":false,\"content\":"
           "[{\"type\":\"text\",\"text\":" + esc.value() + "}]}}\n";
}

std::string toolOf(const std::string& stdinText) {
    const std::string key = "\"name\":\"";
    const auto p = stdinText.find(key);
    if (p == std::string::npos) return {};
    const auto b = p + key.size();
    const auto e = stdinText.find('"', b);
    return stdinText.substr(b, e - b);
}

std::string makeTrace(int64_t id, bool deleted = false) {
    return std::string("{\"ok\":true,\"need\":{\"id\":") + std::to_string(id) +
           ",\"pool\":\"need\",\"title\":\"标题" + std::to_string(id) + "\",\"status\":\"进行中\"," +
           "\"priority\":\"P0\",\"owner\":\"alice\",\"detail\":\"详情\",\"created\":\"c\",\"updated\":\"u\"" +
           (deleted ? ",\"deleted\":1" : "") +
           "},\"iteration\":{\"name\":\"it\"},\"events_total\":2,\"events\":["
           "{\"id\":1,\"time\":\"t1\",\"kind\":\"status\",\"text\":\"e1\"},"
           "{\"id\":2,\"time\":\"t2\",\"kind\":\"progress\",\"text\":\"e2\"}],"
           "\"bugs\":[{\"id\":1,\"time\":\"t\",\"note\":\"B\",\"resolved\":0,\"deleted\":0}],"
           "\"acceptance\":[],\"docs\":[{\"id\":3,\"slug\":\"s\",\"type\":\"prd\",\"title\":\"D\","
           "\"version\":1,\"need_id\":14}],\"clues\":[]}";
}

struct Harness {
    test_support::TempDir root;
    test_support::ScopedEnv dataRoot;
    std::string projA;
    std::string projB;
    std::string home;
    int64_t clockMs = 0;
    std::vector<std::pair<std::string, std::string>> calls;
    bool failClue = false;
    std::string subjectPayload = "{\"ok\":true,\"rows\":[]}";
    std::string tracePayload;
    std::string cluePayload = "{\"ok\":true,\"rows\":[]}";

    explicit Harness(const std::string& tag)
        : root(tag, "devdesk_pool_cache_"),
          dataRoot("DEVDESK_DATA_ROOT", (root.path / "data").string().c_str()) {
        fs::create_directories(root.path / "data");
        projA = makeProject("A");
        projB = makeProject("B");
        home = u8(root.path / "home");
        makePlugin(root.path / "plugin");
        const fs::path ij = root.path / "home" / ".omp" / "plugins";
        fs::create_directories(ij);
        std::ofstream o(ij / "installed_plugins.json", std::ios::binary | std::ios::trunc);
        o << "{\"version\":1,\"plugins\":{\"devflow@dev-zcode-plugins\":[{\"installPath\":\""
          << u8(fs::absolute(root.path / "plugin")) << "\",\"lastUpdated\":\"2026-01-01\"}]}}";
        tracePayload = makeTrace(14);
    }

    std::string makeProject(const std::string& name) {
        const fs::path dir = root.path / name;
        fs::create_directories(dir / "docs" / "pool");
        std::ofstream o(dir / "docs" / "pool" / "pool.db", std::ios::binary | std::ios::trunc);
        o << "x";
        return u8(dir);
    }

    void makePlugin(const fs::path& dir) {
        for (const auto& rel : pluginClosureFiles()) {
            const fs::path f = dir / platform::git::utf8ToPath(rel);
            fs::create_directories(f.parent_path());
            std::ofstream o(f, std::ios::binary | std::ios::trunc);
            o << "# stub";
        }
    }

    platform::ProcessRunner runner() {
        return [this](const std::vector<std::string>& argv, const std::string& stdinText,
                      const std::string&, long) -> core::Result<platform::ProcessResult> {
            platform::ProcessResult pr;
            pr.exitCode = 0;
            if (argv.size() == 3 && argv[1] == "-c") return core::Result<platform::ProcessResult>::ok(pr);
            const std::string tool = toolOf(stdinText);
            std::string args;
            const auto ap = stdinText.find("\"arguments\":");
            if (ap != std::string::npos) {
                const auto ae = stdinText.find("}}", ap);
                args = stdinText.substr(ap, ae == std::string::npos ? std::string::npos : ae - ap);
            }
            calls.emplace_back(tool, args);
            std::string payload;
            if (tool == "iteration_list") {
                payload = "{\"ok\":true,\"current\":null,\"rows\":[]}";
            } else if (tool == "pool_search" || tool == "pool_fetch") {
                payload = "{\"ok\":true,\"rows\":[],\"total\":0,\"page\":1,\"page_size\":10,\"has_more\":false}";
            } else if (tool == "pool_trace") {
                payload = tracePayload;
            } else if (tool == "clue_fetch") {
                if (args.find("subject") != std::string::npos) payload = subjectPayload;
                else if (failClue) payload = "{\"ok\":false,\"error\":\"clue boom\"}";
                else payload = cluePayload;
            } else if (tool == "doc_get") {
                payload = "{\"ok\":true,\"doc\":{\"id\":3,\"slug\":\"s\",\"type\":\"prd\",\"title\":\"D\",\"version\":1,\"need_id\":14,\"content\":\"# 正文\"}}";
            } else {
                payload = "{\"ok\":true}";
            }
            pr.stdoutText = jsonResp(payload);
            return core::Result<platform::ProcessResult>::ok(pr);
        };
    }

    PoolPageOptions opts() {
        PoolPageOptions o;
        o.runner = runner();
        o.homeDir = home;
        o.syncCalls = true;
        o.clock = [this] { return clockMs; };
        return o;
    }

    void writeMemory(const std::vector<std::string>& recent, const std::string& last) {
        PoolProjectMemory m;
        m.recentProjects = recent;
        m.lastProjectPath = last;
        const auto r = saveProjectMemory(m);
        if (r.isFail()) throw std::runtime_error("saveProjectMemory failed");
    }
};

std::unique_ptr<PoolPage> readyPage(Harness& h, bool twoProjects = false) {
    h.writeMemory(twoProjects ? std::vector<std::string>{h.projA, h.projB}
                              : std::vector<std::string>{h.projA},
                  h.projA);
    auto page = std::make_unique<PoolPage>(h.opts());
    page->onPageEnter();
    if (page->state() != PageState::Ready) throw std::runtime_error("page not ready");
    h.calls.clear();
    return page;
}

CachedDetail cachedWith(int64_t fetchedAt, int64_t lastUsed) {
    CachedDetail c;
    c.trace = platform::json::makeInt(1);
    c.clues = platform::json::makeInt(2);
    c.fetchedAtMs = fetchedAt;
    c.lastUsedMs = lastUsed;
    return c;
}

} // namespace

REGISTER_TEST(ut_cache_01, "UT-CACHE-01 30s 内（含边界 30000）复用", {
    DetailCache cache;
    cache.put(1, cachedWith(1000, 1000));
    CachedDetail out;
    DOCTEST_CHECK(cache.lookup(1, 31000, out));
    return true;
})

REGISTER_TEST(ut_cache_02, "UT-CACHE-02 超过 30s（30001）未命中", {
    DetailCache cache;
    cache.put(1, cachedWith(1000, 1000));
    CachedDetail out;
    DOCTEST_CHECK_FALSE(cache.lookup(1, 31001, out));
    DOCTEST_CHECK_EQ(cache.size(), static_cast<size_t>(0));
    return true;
})

REGISTER_TEST(ut_cache_03, "UT-CACHE-03 命中只刷新 lastUsed，不滑动过期", {
    DetailCache cache;
    cache.put(1, cachedWith(0, 0));
    CachedDetail out;
    DOCTEST_CHECK(cache.lookup(1, 20000, out));
    DOCTEST_CHECK_EQ(out.lastUsedMs, 20000);
    DOCTEST_CHECK_EQ(out.fetchedAtMs, 0);
    DOCTEST_CHECK_FALSE(cache.lookup(1, 30001, out));
    return true;
})

REGISTER_TEST(ut_cache_04, "UT-CACHE-04 LRU 按 lastUsed 淘汰（B 被淘汰，A 保留）", {
    DetailCache cache;
    for (int i = 0; i < 8; ++i) cache.put(i + 1, cachedWith(i * 10, i * 10));
    CachedDetail out;
    DOCTEST_CHECK(cache.lookup(1, 100, out));  // A lastUsed 刷新 100
    cache.put(9, cachedWith(110, 110));         // 超限，淘汰 lastUsed 最小 = B(2) 10
    DOCTEST_CHECK_EQ(cache.size(), static_cast<size_t>(8));
    DOCTEST_CHECK_FALSE(cache.lookup(2, 111, out));
    DOCTEST_CHECK(cache.lookup(1, 111, out));
    CachedDetail dummy;
    DOCTEST_CHECK(cache.lookup(9, 111, dummy));
    return true;
})

REGISTER_TEST(ut_cache_05, "UT-CACHE-05 连续写入 9 个 → 上限 8", {
    DetailCache cache;
    for (int i = 0; i < 9; ++i) cache.put(i + 1, cachedWith(i, i));
    DOCTEST_CHECK_EQ(cache.size(), static_cast<size_t>(8));
    CachedDetail out;
    DOCTEST_CHECK_FALSE(cache.lookup(1, 10, out));
    return true;
})

REGISTER_TEST(ut_cache_06, "UT-CACHE-06 同 id 重取双时间刷新", {
    DetailCache cache;
    cache.put(1, cachedWith(0, 0));
    cache.put(1, cachedWith(5000, 5000));
    CachedDetail out;
    DOCTEST_CHECK(cache.lookup(1, 35000, out));
    DOCTEST_CHECK_EQ(out.fetchedAtMs, 5000);
    DOCTEST_CHECK_EQ(out.lastUsedMs, 35000);
    DOCTEST_CHECK(cache.lookup(1, 5000, out));
    DOCTEST_CHECK_EQ(out.lastUsedMs, 5000);
    return true;
})

REGISTER_TEST(ut_cache_07, "UT-CACHE-07 刷新清旧缓存并重取当前详情", {
    Harness h("c07");
    auto page = readyPage(h);
    page->openDetail(14);
    page->openDetail(15);
    DOCTEST_CHECK_EQ(page->detailCacheSize(), static_cast<size_t>(2));
    const size_t callsBefore = h.calls.size();
    page->refreshAll();
    DOCTEST_CHECK_EQ(page->detailCacheSize(), static_cast<size_t>(1));  // 旧 2 条清掉，仅当前详情 15 重取回填
    DOCTEST_CHECK(page->detailState().hasSelection);
    DOCTEST_CHECK_EQ(page->detailState().originEntryId, static_cast<int64_t>(15));
    int refetch15 = 0;
    for (size_t i = callsBefore; i < h.calls.size(); ++i)
        if (h.calls[i].first == "pool_trace" &&
            h.calls[i].second.find("\"id\":15") != std::string::npos)
            ++refetch15;
    DOCTEST_CHECK_EQ(refetch15, 1);
    return true;
})

REGISTER_TEST(ut_cache_08, "UT-CACHE-08 切换项目成功清空缓存", {
    Harness h("c08");
    auto page = readyPage(h, true);
    page->openDetail(14);
    DOCTEST_CHECK_EQ(page->detailCacheSize(), static_cast<size_t>(1));
    page->switchProject(h.projB);
    DOCTEST_CHECK(page->state() == PageState::Ready);
    DOCTEST_CHECK_EQ(page->detailCacheSize(), static_cast<size_t>(0));
    return true;
})

REGISTER_TEST(ut_cache_09, "UT-CACHE-09 写成功立即清空", {
    Harness h("c09");
    auto page = readyPage(h);
    page->openDetail(14);
    DOCTEST_CHECK_EQ(page->detailCacheSize(), static_cast<size_t>(1));
    page->onWriteSucceeded();
    DOCTEST_CHECK_EQ(page->detailCacheSize(), static_cast<size_t>(0));
    return true;
})

REGISTER_TEST(ut_cache_10, "UT-CACHE-10 onPageEnter 立即清空", {
    Harness h("c10");
    auto page = readyPage(h);
    page->openDetail(14);
    DOCTEST_CHECK_EQ(page->detailCacheSize(), static_cast<size_t>(1));
    page->onPageEnter();
    DOCTEST_CHECK_EQ(page->detailCacheSize(), static_cast<size_t>(0));
    return true;
})

REGISTER_TEST(ut_cache_11, "UT-CACHE-11 重取失败不写缓存并保留错误态", {
    Harness h("c11");
    auto page = readyPage(h);
    page->openDetail(14);
    DOCTEST_CHECK_EQ(page->detailCacheSize(), static_cast<size_t>(1));
    h.tracePayload = "{\"ok\":false,\"error\":\"boom\"}";
    h.clockMs = 1000;
    page->openDetail(15);
    DOCTEST_CHECK_FALSE(page->detailState().errorText.empty());
    DOCTEST_CHECK_EQ(page->detailCacheSize(), static_cast<size_t>(1));  // 旧 A 完整保留
    CachedDetail dummy;
    // 15 未被写入
    DetailCache probe;
    DOCTEST_CHECK_EQ(page->detailCacheSize(), static_cast<size_t>(1));
    (void)dummy;
    (void)probe;
    return true;
})

REGISTER_TEST(ut_cache_12, "UT-CACHE-12 缺失/已删直达不缓存 + 「条目不存在或已删除」", {
    Harness h("c12");
    auto page = readyPage(h);
    h.tracePayload = "{\"ok\":true,\"need\":{\"id\":42,\"deleted\":1,\"pool\":\"need\",\"title\":\"x\"},\"iteration\":null,"
                     "\"events_total\":0,\"events\":[],\"bugs\":[],\"acceptance\":[],\"docs\":[],\"clues\":[]}";
    page->openDetail(42);
    DOCTEST_CHECK(page->detailState().notFound);
    DOCTEST_CHECK_EQ(page->detailState().errorText,
                     std::string("读取失败：条目 #42 不存在或已删除"));
    DOCTEST_CHECK_EQ(page->detailCacheSize(), static_cast<size_t>(0));
    h.tracePayload = "{\"ok\":false,\"error\":\"条目 42 不存在\"}";
    page->openDetail(42);
    DOCTEST_CHECK(page->detailState().notFound);
    DOCTEST_CHECK_EQ(page->detailState().errorText,
                     std::string("读取失败：条目 #42 不存在或已删除"));
    DOCTEST_CHECK_EQ(page->detailCacheSize(), static_cast<size_t>(0));
    return true;
})

REGISTER_TEST(ut_cache_13, "UT-CACHE-13 两调用序列与任一失败不写缓存", {
    Harness h("c13");
    auto page = readyPage(h);
    page->openDetail(14);
    DOCTEST_REQUIRE_EQ(h.calls.size(), static_cast<size_t>(2));
    DOCTEST_CHECK_EQ(h.calls[0].first, std::string("pool_trace"));
    DOCTEST_CHECK(h.calls[0].second.find("\"events_limit\":0") != std::string::npos);
    DOCTEST_CHECK(h.calls[0].second.find("\"id\":14") != std::string::npos);
    DOCTEST_CHECK_EQ(h.calls[1].first, std::string("clue_fetch"));
    DOCTEST_CHECK(h.calls[1].second.find("\"need_id\":14") != std::string::npos);
    DOCTEST_CHECK(h.calls[1].second.find("\"status\":\"all\"") != std::string::npos);
    DOCTEST_CHECK_EQ(page->detailCacheSize(), static_cast<size_t>(1));
    // clue_fetch 失败：不写缓存
    h.tracePayload = makeTrace(16);
    h.failClue = true;
    page->openDetail(16);
    DOCTEST_CHECK_FALSE(page->detailState().errorText.empty());
    DOCTEST_CHECK_EQ(page->detailCacheSize(), static_cast<size_t>(1));
    return true;
})

REGISTER_TEST(ut_cache_14, "UT-CACHE-14 线索子详情不缓存 + 取代跳转两路 + 空结果降级", {
    Harness h("c14");
    h.cluePayload =
        "{\"ok\":true,\"rows\":["
        "{\"id\":1,\"domain\":\"d\",\"fact\":\"A\",\"subject\":\"d:a\",\"is_current\":1,\"superseded_by\":7},"
        "{\"id\":2,\"domain\":\"d\",\"fact\":\"C\",\"subject\":\"d:c\",\"is_current\":1,\"superseded_by\":99},"
        "{\"id\":7,\"domain\":\"d\",\"fact\":\"B\",\"subject\":\"d:b\",\"is_current\":0,\"superseded_by\":null}]}";
    auto page = readyPage(h);
    page->openDetail(14);
    const size_t callsAfterDetail = h.calls.size();
    // 子详情不缓存（不额外调用）
    page->openClueDetail(1);
    DOCTEST_CHECK(page->detailState().subKind == DetailSubKind::Clue);
    DOCTEST_CHECK_EQ(page->detailState().clue.id, 1);
    DOCTEST_CHECK_EQ(h.calls.size(), callsAfterDetail);
    // 目标在返回集内 → 集内直切，不额外调用
    page->clickSupersede(1, 7);
    DOCTEST_CHECK_EQ(page->detailState().clue.id, 7);
    DOCTEST_CHECK_EQ(h.calls.size(), callsAfterDetail);
    // 不在集内 → clue_fetch(subject=被取代行自身 subject, status="all")
    h.subjectPayload = "{\"ok\":true,\"rows\":[{\"id\":99,\"domain\":\"d\",\"fact\":\"T\",\"subject\":\"d:c\",\"is_current\":1}]}";
    page->openClueDetail(2);
    page->clickSupersede(2, 99);
    DOCTEST_CHECK_EQ(h.calls.size(), callsAfterDetail + 1);
    DOCTEST_CHECK_EQ(h.calls.back().first, std::string("clue_fetch"));
    DOCTEST_CHECK(h.calls.back().second.find("\"subject\":\"d:c\"") != std::string::npos);
    DOCTEST_CHECK(h.calls.back().second.find("\"status\":\"all\"") != std::string::npos);
    DOCTEST_CHECK(h.calls.back().second.find("\"id\"") == std::string::npos);
    DOCTEST_CHECK_EQ(page->detailState().clue.id, 99);
    // subject 路空结果 → 链接降级纯文本，不造错误态、不额外调用
    h.subjectPayload = "{\"ok\":true,\"rows\":[]}";
    page->openClueDetail(2);
    const size_t callsBeforeDegrade = h.calls.size();
    page->clickSupersede(2, 99);
    DOCTEST_CHECK_EQ(h.calls.size(), callsBeforeDegrade + 1);
    DOCTEST_CHECK(page->detailState().clueSupersedeDegraded);
    DOCTEST_CHECK(page->detailState().supersedeUnavailable.count(2) == 1);
    DOCTEST_CHECK_FALSE(page->detailState().notFound);
    return true;
})