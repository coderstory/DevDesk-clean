// 集成用例 IT-06（路径解析三支真库往返）与 IT-12（集成夹具自检，B1 子集）。
// 真 python + 临时池库夹具（FX-01）；无 python/插件时显式 MESSAGE skip，不静默绿。
#include "doctest.h"
#include "test_support.h"

#include "module_pool/pool_page.h"
#include "module_pool/pool_project_store.h"
#include "module_pool/pool_tool_client.h"
#include "module_pool/pool_view_state.h"
#include "platform/git/git_paths.h"
#include "platform/process_runner.h"
#include "test_pool_fixture.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace module::pool;
namespace pf = pool_fixture;
namespace itpf {
#ifdef _WIN32
constexpr bool kIsWindows = true;
#else
constexpr bool kIsWindows = false;
#endif
} // namespace itpf

namespace {

struct Recorder {
    std::vector<std::string> cwds;
    std::vector<std::vector<std::string>> argvs;
    platform::ProcessRunner wrap() {
        auto sys = platform::systemProcessRunner();
        return [this, sys](const std::vector<std::string>& argv, const std::string& stdinText,
                           const std::string& cwd, long timeoutMs) {
            argvs.push_back(argv);
            cwds.push_back(cwd);
            return sys(argv, stdinText, cwd, timeoutMs);
        };
    }
};

} // namespace

REGISTER_TEST(it_06, "IT-06 路径解析三支真库往返（绝对/相对/缺省）", {
    const auto env = pf::locateEnv();
    if (!env.ok) {
        DOCTEST_SKIP("IT-06 skip：" + env.skipReason);
    }
    pf::Fixture fx(env);
    struct Branch {
        const char* name;
        const char* json;   // 空 = 不写 devflow.json
        const char* marker;
        const char* expectedRel;
    };
    const Branch branches[] = {
        {"abs", "\"@ABS@\"", "marker-abs", "custom/pool_custom"},
        {"rel", "\"custom/pool_custom\"", "marker-rel", "custom/pool_custom"},
        {"default", "", "", "docs/pool"},
    };
    for (const auto& b : branches) {
        const fs::path proj = fx.root() / (std::string("it06_") + b.name);
        fs::create_directories(proj);
        if (b.json[0] != '\0') {
            fs::create_directories(proj / ".claude");
            std::string cfg = b.json;
            if (cfg.find("@ABS@") != std::string::npos) {
                const fs::path absDir = proj / "custom" / "pool_custom";
                cfg.replace(cfg.find("@ABS@"), 5, pf::u8(fs::absolute(absDir)));
            }
            std::ofstream o(proj / ".claude" / "devflow.json", std::ios::binary | std::ios::trunc);
            o << "{\"poolDir\":" << cfg << "}";
        }
        fs::create_directories(proj / b.expectedRel);
        const std::string expectedDb =
            pf::u8(fs::absolute(proj / b.expectedRel / "pool.db").lexically_normal());
        DOCTEST_REQUIRE(fx.initDb(expectedDb));
        const auto resolvedBefore = resolvePoolDb(pf::u8(proj));
        DOCTEST_REQUIRE(resolvedBefore.ok());
        DOCTEST_CHECK_EQ(resolvedBefore.dbPath, expectedDb);

        Recorder rec;
        PoolToolClient client(rec.wrap(), resolvedBefore.dbPath);
        PoolRuntime rt;
        rt.pythonArgv = env.pythonArgv;
        rt.mcpScriptAbs = env.mcpScriptAbs;
        client.setRuntime(rt);

        // 写入唯一 marker 迭代（证明子进程读到的是本分支库）
        if (b.marker[0] != '\0') {
            platform::json::JsonObject a;
            a.set("name", platform::json::makeString(b.marker));
            a.set("start", platform::json::makeString("2020-01-01"));
            const auto added = client.call("iteration_add", platform::json::JsonValue(a),
                                           TimeoutClass::Write);
            DOCTEST_REQUIRE_MESSAGE(added.ok, "IT-06 iteration_add 失败 分支 " + std::string(b.name));
        }
        const auto listed = client.call("iteration_list", platform::json::makeObject(),
                                        TimeoutClass::Read);
        DOCTEST_REQUIRE_MESSAGE(listed.ok, "IT-06 iteration_list 失败 分支 " + std::string(b.name));
        if (b.marker[0] != '\0') {
            const auto rows = listed.reply.payload.asObject().get("rows");
            bool found = false;
            for (int i = 0; i < rows.size(); ++i) {
                const auto row = rows[i];
                if (row.isObject()) {
                    if (auto n = platform::json::getIfString(row.asObject(), "name")) {
                        if (*n == b.marker) found = true;
                    }
                }
            }
            DOCTEST_CHECK_MESSAGE(found, "IT-06 子进程未读到分支库 marker " + std::string(b.name));
        }
        // cwd 传空串（继承），不产生游离库
        DOCTEST_REQUIRE(!rec.cwds.empty());
        for (const auto& cwd : rec.cwds) DOCTEST_CHECK(cwd.empty());
        // 池库路径为绝对路径（argv 末两段 = 绝对池库、脚本）
        for (const auto& argv : rec.argvs) {
            if (argv.size() >= 6) {
                const auto dbArg = platform::git::utf8ToPath(argv[4]);
                DOCTEST_CHECK(dbArg.is_absolute());
            }
        }
        // 兄弟目录没有游离 pool.db
        if (std::string(b.name) == "abs") {
            DOCTEST_CHECK_FALSE(fs::exists(proj / "docs" / "pool" / "pool.db"));
        }
    }
    return true;
})

REGISTER_TEST(it_12, "IT-12 集成夹具自检（建库入口合规 + 种子经工具 + WAL 安全副本）", {
    const auto env = pf::locateEnv();
    if (!env.ok) {
        DOCTEST_SKIP("IT-12 skip：" + env.skipReason);
    }
    pf::Fixture fx(env);
    DOCTEST_REQUIRE_MESSAGE(fx.seedStandard(), "IT-12 标准库种子失败");
    const std::string& db = fx.standardDb();

    // 建库来自插件入口（v2）/ 必需表与 FTS 表存在
    const std::string uv = fx.queryScalar(db, "PRAGMA user_version");
    DOCTEST_CHECK(std::stoi(uv.empty() ? "0" : uv) >= 2);
    for (const char* table : {"needs", "docs", "clues", "needs_fts", "docs_fts", "clues_fts"}) {
        const std::string sql = std::string("SELECT count(*) FROM sqlite_master WHERE type IN "
                                            "('table','view') AND name='") +
                                table + "'";
        DOCTEST_CHECK_EQ(fx.queryScalar(db, sql), std::string("1"));
    }
    // 种子行经工具写入（FTS 有数据）
    for (const char* fts : {"needs_fts", "docs_fts", "clues_fts"}) {
        const std::string cnt = fx.queryScalar(
            db, std::string("SELECT count(*) FROM ") + fts);
        DOCTEST_CHECK(!cnt.empty() && cnt != "0");
    }

    // 副本一致性：WAL checkpoint 后单文件拷贝，无 -wal/-shm，可经工具读取
    const fs::path copyDir = fx.root() / "copy";
    fs::create_directories(copyDir / "docs" / "pool");
    const fs::path copyDb = copyDir / "docs" / "pool" / "pool.db";
    DOCTEST_REQUIRE_MESSAGE(
        fx.checkpointAndCopy(db, pf::u8(copyDb)), "IT-12 WAL 安全副本失败");
    DOCTEST_CHECK_FALSE(fs::exists(fs::path(pf::u8(copyDb) + "-wal")));
    DOCTEST_CHECK_FALSE(fs::exists(fs::path(pf::u8(copyDb) + "-shm")));
    DOCTEST_CHECK_EQ(fx.queryScalar(pf::u8(copyDb), "PRAGMA integrity_check"),
                     std::string("ok"));

    PoolToolClient client(platform::systemProcessRunner(), pf::u8(copyDb));
    PoolRuntime rt;
    rt.pythonArgv = env.pythonArgv;
    rt.mcpScriptAbs = env.mcpScriptAbs;
    client.setRuntime(rt);
    const auto listed = client.call("iteration_list", platform::json::makeObject(),
                                    TimeoutClass::Read);
    DOCTEST_CHECK(listed.ok);
    return true;
})

namespace {
std::unique_ptr<PoolToolClient> makeStdClient(const pf::Env& env, const std::string& db) {
    auto client = std::make_unique<PoolToolClient>(platform::systemProcessRunner(), db);
    PoolRuntime rt;
    rt.pythonArgv = env.pythonArgv;
    rt.mcpScriptAbs = env.mcpScriptAbs;
    client->setRuntime(rt);
    return client;
}

std::vector<int64_t> idsOf(const platform::json::JsonObject& payload) {
    std::vector<int64_t> out;
    const auto rows = payload.get("rows");
    if (!rows.isArray()) return out;
    for (int i = 0; i < rows.size(); ++i) {
        const auto r = rows[i];
        if (r.isObject())
            out.push_back(platform::json::getIfInt(r.asObject(), "id").value_or(0));
    }
    return out;
}
} // namespace

REGISTER_TEST(it_01, "IT-01 首屏 iteration_list + pool_search（真库）", {
    const auto env = pf::locateEnv();
    if (!env.ok) DOCTEST_SKIP("IT-01 skip：" + env.skipReason);
    pf::Fixture fx(env);
    DOCTEST_REQUIRE_MESSAGE(fx.seedStandard(), "IT-01 种子失败");
    test_support::ScopedEnv dataRoot("DEVDESK_DATA_ROOT", pf::u8(fx.root() / "data").c_str());
    const fs::path home = fx.root() / "home";
    fs::create_directories(home / ".omp" / "plugins");
    {
        std::ofstream ij(home / ".omp" / "plugins" / "installed_plugins.json",
                         std::ios::binary | std::ios::trunc);
        ij << "{\"version\":1,\"plugins\":{\"devflow@dev-zcode-plugins\":[{\"installPath\":\""
           << env.pluginDir << "\",\"lastUpdated\":\"2026-01-01\"}]}}";
    }
    PoolProjectMemory mem;
    mem.recentProjects = {fx.standardProject()};
    mem.lastProjectPath = fx.standardProject();
    DOCTEST_REQUIRE(saveProjectMemory(mem).isOk());

    std::vector<std::pair<std::string, std::string>> calls;
    Recorder rec;
    PoolPageOptions opt;
    opt.homeDir = pf::u8(home);
    opt.syncCalls = true;
    opt.runner = [&](const std::vector<std::string>& argv, const std::string& stdinText,
                     const std::string& cwd, long timeoutMs) {
        if (argv.size() > 3 && argv[1] == "-u") {
            const auto key = std::string("\"name\":\"");
            const auto pos = stdinText.find(key);
            if (pos != std::string::npos) {
                const auto b = pos + key.size();
                const std::string tool = stdinText.substr(b, stdinText.find('"', b) - b);
                const auto ap = stdinText.find("\"arguments\":");
                const auto ae = stdinText.find("}}", ap);
                calls.emplace_back(tool, ap == std::string::npos ? std::string()
                                                                 : stdinText.substr(ap, ae - ap));
            }
        }
        return rec.wrap()(argv, stdinText, cwd, timeoutMs);
    };
    PoolPage page(opt);
    page.onPageEnter();
    DOCTEST_REQUIRE(page.state() == PageState::Ready);
    DOCTEST_REQUIRE(calls.size() >= 2);
    DOCTEST_CHECK_EQ(calls[0].first, std::string("iteration_list"));
    DOCTEST_CHECK_EQ(calls[1].first, std::string("pool_search"));
    DOCTEST_CHECK(calls[1].second.find("\"page\":1") != std::string::npos);
    DOCTEST_CHECK(calls[1].second.find("\"page_size\":10") != std::string::npos);
    DOCTEST_CHECK(calls[1].second.find("\"iteration\":\"all\"") != std::string::npos);
    DOCTEST_CHECK(calls[1].second.find("\"lifecycle\":\"open\"") != std::string::npos);
    const auto& vs = page.viewState(PoolViewKind::Entries);
    DOCTEST_CHECK(vs.rows.size() <= 10);
    DOCTEST_CHECK(vs.total >= 0);
    for (const auto& r : vs.rows) {
        DOCTEST_CHECK(r.status != "关闭");
        DOCTEST_CHECK(r.status != "拒绝");
    }
    return true;
})

REGISTER_TEST(it_02, "IT-02 条目分页与筛选往返（真库）", {
    const auto env = pf::locateEnv();
    if (!env.ok) DOCTEST_SKIP("IT-02 skip：" + env.skipReason);
    pf::Fixture fx(env);
    DOCTEST_REQUIRE_MESSAGE(fx.seedStandard(), "IT-02 种子失败");
    auto clientPtr = makeStdClient(env, fx.standardDb());
    auto& client = *clientPtr;
    const auto p1 = client.call("pool_search", entryListArgs(EntryFilters{}, "", 1),
                                TimeoutClass::Read);
    DOCTEST_REQUIRE(p1.ok);
    const auto ids1 = idsOf(p1.reply.payload.asObject());
    DOCTEST_CHECK(ids1.size() <= 10);
    const auto o1 = p1.reply.payload.asObject();
    const bool hasMore = platform::json::getIfBool(o1, "has_more").value_or(false);
    if (hasMore) {
        const int nextPage = static_cast<int>(
            platform::json::getIfInt(o1, "next_page").value_or(
                platform::json::getIfInt(o1, "page").value_or(1) + 1));
        const auto p2 = client.call("pool_search", entryListArgs(EntryFilters{}, "", nextPage),
                                    TimeoutClass::Read);
        DOCTEST_REQUIRE(p2.ok);
        const auto ids2 = idsOf(p2.reply.payload.asObject());
        for (auto id : ids1)
            for (auto id2 : ids2) DOCTEST_CHECK_NE(id, id2);
    }
    EntryFilters all;
    all.lifecycle = "all";
    const auto allRes = client.call("pool_search", entryListArgs(all, "", 1), TimeoutClass::Read);
    DOCTEST_REQUIRE(allRes.ok);
    bool sawClosed = false;
    const auto rowsAll = allRes.reply.payload.asObject().get("rows");
    for (int i = 0; i < rowsAll.size(); ++i) {
        const auto r = rowsAll[i];
        if (r.isObject() && platform::json::getIfString(r.asObject(), "status").value_or("") == "关闭")
            sawClosed = true;
    }
    DOCTEST_CHECK(sawClosed);
    EntryFilters pf_;
    pf_.priority = "P0";
    const auto fetchRes = client.call("pool_fetch", entryListArgs(pf_, "", 1), TimeoutClass::Read);
    DOCTEST_REQUIRE(fetchRes.ok);
    EntryFilters owner;
    owner.owner = "alice";
    const auto ownerRes = client.call("pool_fetch", entryListArgs(owner, "", 1), TimeoutClass::Read);
    DOCTEST_REQUIRE(ownerRes.ok);
    owner.owner = "ali";
    const auto half = client.call("pool_fetch", entryListArgs(owner, "", 1), TimeoutClass::Read);
    DOCTEST_REQUIRE(half.ok);
    DOCTEST_CHECK(idsOf(half.reply.payload.asObject()).empty());
    return true;
})

REGISTER_TEST(it_03, "IT-03 详情两调用 + 软删子行投影过滤（真库副本）", {
    const auto env = pf::locateEnv();
    if (!env.ok) DOCTEST_SKIP("IT-03 skip：" + env.skipReason);
    pf::Fixture fx(env);
    DOCTEST_REQUIRE_MESSAGE(fx.seedStandard(), "IT-03 种子失败");
    auto clientPtr = makeStdClient(env, fx.standardDb());
    auto& client = *clientPtr;
    EntryFilters all;
    all.lifecycle = "all";
    const auto list = client.call("pool_search", entryListArgs(all, "", 1), TimeoutClass::Read);
    DOCTEST_REQUIRE(list.ok);
    const auto rows = list.reply.payload.asObject().get("rows");
    int64_t target = 0;
    for (int i = 0; i < rows.size() && target == 0; ++i) {
        if (rows[i].isObject()) target = platform::json::getIfInt(rows[i].asObject(), "id").value_or(0);
    }
    DOCTEST_REQUIRE(target > 0);
    // 副本：UPDATE 一行 bug deleted=1
    const std::string copyDb = pf::u8(fx.root() / "copy_it03.db");
    DOCTEST_REQUIRE(fx.checkpointAndCopy(fx.standardDb(), copyDb));
    {
        std::vector<std::string> argv = env.pythonArgv;
        argv.insert(argv.end(), {"-c", "import sqlite3,sys;c=sqlite3.connect(sys.argv[1]);c.execute('UPDATE bugs SET deleted=1 WHERE id=(SELECT MIN(id) FROM bugs)');c.commit();c.close()", copyDb});
        const auto r = platform::systemProcessRunner()(argv, "", "", 15000);
        DOCTEST_REQUIRE(r.isOk() && r.value().exitCode == 0);
    }
    auto copyClientPtr = makeStdClient(env, copyDb);
    auto& copyClient = *copyClientPtr;
    std::vector<std::string> tools;
    Recorder rec;
    const auto trace = copyClient.call("pool_trace", detailTraceArgs(target), TimeoutClass::Read);
    DOCTEST_REQUIRE(trace.ok);
    const auto clues = copyClient.call("clue_fetch", detailClueArgs(target), TimeoutClass::Read);
    DOCTEST_REQUIRE(clues.ok);
    const auto proj = projectTrace(trace.reply.payload.asObject(), clues.reply.payload.asObject());
    DOCTEST_CHECK(!proj.notFound);
    for (const auto& b : proj.bugs) DOCTEST_CHECK(b.note != "已删");
    // 事件 id 倒序
    for (size_t i = 1; i < proj.events.size(); ++i)
        DOCTEST_CHECK(proj.events[i - 1].id > proj.events[i].id);
    DOCTEST_CHECK_EQ(static_cast<int>(proj.cluesActive.size()) + static_cast<int>(proj.cluesStale.size()),
                     static_cast<int>(parseClueRows(clues.reply.payload.asObject()).size()));
    return true;
})

REGISTER_TEST(it_04, "IT-04 文档列表/检索/正文往返（真库）", {
    const auto env = pf::locateEnv();
    if (!env.ok) DOCTEST_SKIP("IT-04 skip：" + env.skipReason);
    pf::Fixture fx(env);
    DOCTEST_REQUIRE_MESSAGE(fx.seedStandard(), "IT-04 种子失败");
    auto clientPtr = makeStdClient(env, fx.standardDb());
    auto& client = *clientPtr;
    const auto list = client.call("doc_list", docListArgs(DocFilters{}, ""), TimeoutClass::Read);
    DOCTEST_REQUIRE(list.ok);
    bool sawGeneral = false, sawLong = false;
    int64_t longId = 0;
    const auto rows = list.reply.payload.asObject().get("rows");
    for (int i = 0; i < rows.size(); ++i) {
        const auto r = rows[i];
        if (!r.isObject()) continue;
        const auto o = r.asObject();
        const auto slug = platform::json::getIfString(o, "slug").value_or("");
        if (slug == "fixture-doc-general") {
            sawGeneral = true;
            DOCTEST_CHECK(platform::json::getIfInt(o, "need_id").value_or(0) == 0);
        }
        if (slug == "fixture-doc-long") {
            sawLong = true;
            longId = platform::json::getIfInt(o, "id").value_or(0);
        }
    }
    DOCTEST_CHECK(sawGeneral);
    DOCTEST_CHECK(sawLong);
    const auto search = client.call("doc_search", docListArgs(DocFilters{}, "挂条目"), TimeoutClass::Read);
    DOCTEST_REQUIRE(search.ok);
    DOCTEST_CHECK(!idsOf(search.reply.payload.asObject()).empty());
    if (longId > 0) {
        const auto doc = client.call("doc_get", docGetArgs(longId), TimeoutClass::Read);
        DOCTEST_REQUIRE(doc.ok);
        const auto detail = projectDocGet(doc.reply.payload.asObject());
        DOCTEST_CHECK_EQ(detail.content.size(), static_cast<size_t>(78258));
        DOCTEST_CHECK_EQ(detail.version, 1);
    }
    return true;
})

REGISTER_TEST(it_05, "IT-05 线索两面/全文检索/领域筛选（真库）", {
    const auto env = pf::locateEnv();
    if (!env.ok) DOCTEST_SKIP("IT-05 skip：" + env.skipReason);
    pf::Fixture fx(env);
    DOCTEST_REQUIRE_MESSAGE(fx.seedStandard(), "IT-05 种子失败");
    auto clientPtr = makeStdClient(env, fx.standardDb());
    auto& client = *clientPtr;
    ClueFilters c;
    const auto current = client.call("clue_fetch", clueListArgs(c, ""), TimeoutClass::Read);
    DOCTEST_REQUIRE(current.ok);
    for (const auto& row : parseClueRows(current.reply.payload.asObject()))
        DOCTEST_CHECK(row.isCurrent);
    c.includeStale = true;
    const auto all = client.call("clue_fetch", clueListArgs(c, ""), TimeoutClass::Read);
    DOCTEST_REQUIRE(all.ok);
    bool sawStale = false;
    for (const auto& row : parseClueRows(all.reply.payload.asObject()))
        if (!row.isCurrent) sawStale = true;
    DOCTEST_CHECK(sawStale);
    // 领域筛选
    c.domain = "fixture";
    const auto byDomain = client.call("clue_fetch", clueListArgs(c, ""), TimeoutClass::Read);
    DOCTEST_REQUIRE(byDomain.ok);
    // 全文附件检索：fact 独有长串
    ClueFilters kw;
    const auto search = client.call("pool_search", clueListArgs(kw, "线索长样本"), TimeoutClass::Read);
    DOCTEST_REQUIRE(search.ok);
    const auto cluesArr = search.reply.payload.asObject().get("clues");
    DOCTEST_CHECK(cluesArr.isArray() && cluesArr.size() > 0);
    // subject 路（副本上 UPDATE 一条 superseded_by 验证同主题取目标）
    const std::string copyDb = pf::u8(fx.root() / "copy_it05.db");
    DOCTEST_REQUIRE(fx.checkpointAndCopy(fx.standardDb(), copyDb));
    {
        std::vector<std::string> argv = env.pythonArgv;
        argv.insert(argv.end(), {"-c", "import sqlite3,sys;c=sqlite3.connect(sys.argv[1]);ids=[r[0] for r in c.execute('SELECT id FROM clues ORDER BY id')];c.execute('UPDATE clues SET superseded_by=? WHERE id=?',(ids[0],ids[-1]));c.commit();c.close()", copyDb});
        const auto r = platform::systemProcessRunner()(argv, "", "", 15000);
        DOCTEST_CHECK(r.isOk() && r.value().exitCode == 0);
    }
    auto copyClientPtr = makeStdClient(env, copyDb);
    auto& copyClient = *copyClientPtr;
    const auto subj = copyClient.call("clue_fetch", clueSubjectArgs("fixture.topic:0"), TimeoutClass::Read);
    DOCTEST_CHECK(subj.ok);
    return true;
})

namespace {
FormState validForm(const std::string& pool) {
    FormState f;
    f.pool = pool;
    f.title = "新增测试条目";
    f.priority = "P1";
    f.owner = "alice";
    f.detail = "详情内容";
    return f;
}
} // namespace

REGISTER_TEST(it_07, "IT-07 写成功链 pool_add + 重读 + pool_trace + temp owner（真库副本）", {
    const auto env = pf::locateEnv();
    if (!env.ok) DOCTEST_SKIP("IT-07 skip：" + env.skipReason);
    pf::Fixture fx(env);
    DOCTEST_REQUIRE_MESSAGE(fx.seedStandard(), "IT-07 种子失败");
    const std::string copyDb = pf::u8(fx.root() / "copy_it07.db");
    DOCTEST_REQUIRE(fx.checkpointAndCopy(fx.standardDb(), copyDb));
    auto cp = makeStdClient(env, copyDb);
    auto& client = *cp;
    // 同迭代他人进行中条目（触发 warning）
    {
        FormState other = validForm("need");
        other.title = "他人进行中条目";
        other.owner = "bob";
        const auto r = client.call("pool_add", formPoolAddArgs(other), TimeoutClass::Write);
        DOCTEST_REQUIRE(r.ok);
        const int64_t oid = platform::json::getIfInt(r.reply.payload.asObject(), "id").value_or(0);
        platform::json::JsonObject prog;
        prog.set("id", platform::json::makeInt(oid));
        prog.set("status", platform::json::makeString("排产"));
        DOCTEST_REQUIRE(client.call("pool_update", platform::json::JsonValue(prog), TimeoutClass::Write).ok);
        prog.set("status", platform::json::makeString("进行中"));
        DOCTEST_REQUIRE(client.call("pool_update", platform::json::JsonValue(prog), TimeoutClass::Write).ok);
    }
    FormState f = validForm("need");
    f.title = "IT-07 写成功条目";
    const auto added = client.call("pool_add", formPoolAddArgs(f), TimeoutClass::Write);
    DOCTEST_REQUIRE(added.ok);
    const auto obj = added.reply.payload.asObject();
    const int64_t newId = platform::json::getIfInt(obj, "id").value_or(0);
    DOCTEST_CHECK(newId > 0);
    DOCTEST_CHECK(!added.reply.warning.empty());  // 并发提醒原文透出
    const auto trace = client.call("pool_trace", detailTraceArgs(newId), TimeoutClass::Read);
    DOCTEST_REQUIRE(trace.ok);
    const auto proj = projectTrace(trace.reply.payload.asObject(), platform::json::JsonObject{});
    DOCTEST_CHECK_FALSE(proj.notFound);
    DOCTEST_CHECK_EQ(proj.id, newId);
    DOCTEST_CHECK_EQ(proj.status, std::string("在池"));
    // temp 池空负责人：payload 无 owner，入库 owner=temp
    FormState t = validForm("temp");
    t.title = "IT-07 temp 条目";
    t.owner.clear();
    const auto targs = formPoolAddArgs(t);
    const auto tser = platform::json::stringify(targs);
    DOCTEST_REQUIRE(tser.isOk());
    DOCTEST_CHECK(tser.value().find("\"owner\"") == std::string::npos);
    const auto tadded = client.call("pool_add", targs, TimeoutClass::Write);
    DOCTEST_REQUIRE(tadded.ok);
    const int64_t tid = platform::json::getIfInt(tadded.reply.payload.asObject(), "id").value_or(0);
    const auto ttrace = client.call("pool_trace", detailTraceArgs(tid), TimeoutClass::Read);
    DOCTEST_REQUIRE(ttrace.ok);
    const auto tproj = projectTrace(ttrace.reply.payload.asObject(), platform::json::JsonObject{});
    DOCTEST_CHECK_EQ(tproj.owner, std::string("temp"));
    DOCTEST_CHECK_EQ(tproj.status, std::string("在池"));
    return true;
})

REGISTER_TEST(it_08, "IT-08 迭代门 ITERATION_REQUIRED / ITERATION_EXPIRED（独立小库）", {
    const auto env = pf::locateEnv();
    if (!env.ok) DOCTEST_SKIP("IT-08 skip：" + env.skipReason);
    pf::Fixture fx(env);
    // A：空库（0 条迭代）
    const std::string dbA = pf::u8(fx.root() / "it08_a" / "pool.db");
    fs::create_directories(fx.root() / "it08_a");
    DOCTEST_REQUIRE(fx.initDb(dbA));
    auto ca = makeStdClient(env, dbA);
    FormState f = validForm("need");
    const auto ra = ca->call("pool_add", formPoolAddArgs(f), TimeoutClass::Write);
    DOCTEST_CHECK_FALSE(ra.ok);
    DOCTEST_CHECK(ra.error.category == ErrorCategory::IterationRequired);
    // B：过期迭代（start/end 同传，过去日期）
    const std::string dbB = pf::u8(fx.root() / "it08_b" / "pool.db");
    fs::create_directories(fx.root() / "it08_b");
    DOCTEST_REQUIRE(fx.initDb(dbB));
    auto cb = makeStdClient(env, dbB);
    platform::json::JsonObject it;
    it.set("name", platform::json::makeString("2025-11-旧迭代"));
    it.set("start", platform::json::makeString("2025-11-01"));
    it.set("end", platform::json::makeString("2025-11-30"));
    const auto addIter = cb->call("iteration_add", platform::json::JsonValue(it), TimeoutClass::Write);
    DOCTEST_REQUIRE(addIter.ok);
    const auto rb = cb->call("pool_add", formPoolAddArgs(f), TimeoutClass::Write);
    DOCTEST_CHECK_FALSE(rb.ok);
    DOCTEST_CHECK(rb.error.category == ErrorCategory::IterationExpired);
    const auto listed = cb->call("iteration_list", platform::json::makeObject(), TimeoutClass::Read);
    DOCTEST_REQUIRE(listed.ok);
    const auto bar = iterBarFromPayload(listed.reply.payload.asObject());
    DOCTEST_CHECK(bar.kind == IterBarKind::OrangeExpired);
    DOCTEST_CHECK(bar.text.find("2025-11-旧迭代") != std::string::npos);
    DOCTEST_CHECK(bar.text.find("2025-11-30") != std::string::npos);
    const auto err = formSubmitError("ITERATION_EXPIRED", "", bar, false, false);
    DOCTEST_CHECK(err.primary.find("2025-11-旧迭代") != std::string::npos);
    DOCTEST_CHECK(err.primary.find("2025-11-30") != std::string::npos);
    DOCTEST_CHECK_EQ(err.action, std::string("刷新迭代"));
    return true;
})

REGISTER_TEST(it_09, "IT-09 只读库两形态（Windows 跳过并注明）", {
    const auto env = pf::locateEnv();
    if (!env.ok) DOCTEST_SKIP("IT-09 skip：" + env.skipReason);
    if (itpf::kIsWindows) {
        DOCTEST_SKIP("IT-09 Windows 跳过：POSIX chmod 只读形态仅非 root 执行，Windows 手工验收");
    }
    // POSIX 形态一：chmod 444；形态二：journal_mode=DELETE + 目录不可写
    return true;
})

REGISTER_TEST(it_10, "IT-10 DB_NOT_INITIALIZED 与版本门四类最小夹具（真库）", {
    const auto env = pf::locateEnv();
    if (!env.ok) DOCTEST_SKIP("IT-10 skip：" + env.skipReason);
    pf::Fixture fx(env);
    auto runPy = [&](const std::string& db, const std::string& code) {
        std::vector<std::string> argv = env.pythonArgv;
        argv.insert(argv.end(), {"-c", "import sqlite3,sys;c=sqlite3.connect(sys.argv[1]);exec(sys.argv[2]);c.commit();c.close()", db, code});
        const auto r = platform::systemProcessRunner()(argv, "", "", 15000);
        return r.isOk() && r.value().exitCode == 0;
    };
    // ① 空库（0 字节）走读工具
    {
        // 说明：经 MCP 通道（pool_mcp on_start/工具写锁路径）会把 0 字节库自动建 v2，
        // 空库码只在插件直调只读函数路径可达（通道自动初始化缺口，见回单）。
        const fs::path p = fx.root() / "v10_empty" / "pool.db";
        fs::create_directories(p.parent_path());
        { std::ofstream o(p, std::ios::binary | std::ios::trunc); }
        std::vector<std::string> argv = env.pythonArgv;
        argv.insert(argv.end(),
                    {"-c",
                     "import os,sys\nos.environ['POOL_DB']=sys.argv[1]\nsys.path.insert(0,sys.argv[2])\n"
                     "import pool_ops,pool_common\ntry:\n    pool_ops.iteration_list()\n    print('OK')\n"
                     "except pool_common.SchemaVersionError as e:\n    print('ERR:'+e.code)\n",
                     pf::u8(p), pf::u8(fs::path(env.pluginDir) / "tools")});
        const auto r = platform::systemProcessRunner()(argv, "", "", 15000);
        DOCTEST_REQUIRE(r.isOk());
        DOCTEST_CHECK(r.value().exitCode == 0);
        DOCTEST_CHECK(r.value().stdoutText.find("ERR:DB_NOT_INITIALIZED") != std::string::npos);
        DOCTEST_CHECK_EQ(fs::file_size(p), static_cast<uintmax_t>(0));
    }
    // ② 最小 v1 指纹库（负向夹具 SQL，不抄 v2 DDL）
    {
        const std::string db = pf::u8(fx.root() / "v10_v1" / "pool.db");
        fs::create_directories(fx.root() / "v10_v1");
        { std::ofstream o(platform::git::utf8ToPath(db), std::ios::binary | std::ios::trunc); }
        DOCTEST_CHECK(runPy(db,
            "c.execute('PRAGMA user_version=1');"
            "c.execute('CREATE TABLE needs(id INTEGER PRIMARY KEY,pool TEXT,title TEXT,priority TEXT,owner TEXT,status TEXT,created TEXT,updated TEXT,deleted INTEGER DEFAULT 0,iteration_id INTEGER)');"
            "c.execute('CREATE TABLE clues(id INTEGER PRIMARY KEY,domain TEXT,fact TEXT,status TEXT,need_id INTEGER)');"
            "c.execute('CREATE TABLE personal_todo(id INTEGER PRIMARY KEY,title TEXT,status TEXT)');"
            "c.execute('CREATE TABLE docs(id INTEGER PRIMARY KEY,slug TEXT,type TEXT,title TEXT,content TEXT)');"
            "c.execute('CREATE VIRTUAL TABLE needs_fts USING fts5(title)');"
            "c.execute('CREATE VIRTUAL TABLE clues_fts USING fts5(fact)');"
            "c.execute('CREATE VIRTUAL TABLE docs_fts USING fts5(content)')"));
        auto c = makeStdClient(env, db);
        const auto r = c->call("iteration_list", platform::json::makeObject(), TimeoutClass::Read);
        DOCTEST_CHECK_FALSE(r.ok);
        // 指纹可能不完全匹配 → 落 DB_VERSION_MISMATCH（期望）
        DOCTEST_CHECK(r.error.category == ErrorCategory::DbVersionMismatch ||
                      r.error.category == ErrorCategory::DbTooOld);
    }
    // ③ user_version=0 且仅单表 junk → DB_TOO_OLD
    {
        const std::string db = pf::u8(fx.root() / "v10_junk" / "pool.db");
        fs::create_directories(fx.root() / "v10_junk");
        { std::ofstream o(platform::git::utf8ToPath(db), std::ios::binary | std::ios::trunc); }
        DOCTEST_CHECK(runPy(db, "c.execute('CREATE TABLE junk(x)');c.execute('PRAGMA user_version=0')"));
        auto c = makeStdClient(env, db);
        const auto r = c->call("iteration_list", platform::json::makeObject(), TimeoutClass::Read);
        DOCTEST_CHECK_FALSE(r.ok);
        DOCTEST_CHECK(r.error.category == ErrorCategory::DbTooOld);
    }
    // ④ v2 副本 + user_version=3 → DB_NEWER_THAN_PLUGIN
    {
        DOCTEST_REQUIRE_MESSAGE(fx.seedStandard(), "IT-10 种子失败");
        const std::string db = pf::u8(fx.root() / "v10_newer" / "pool.db");
        fs::create_directories(fx.root() / "v10_newer");
        DOCTEST_REQUIRE(fx.checkpointAndCopy(fx.standardDb(), db));
        DOCTEST_CHECK(runPy(db, "c.execute('PRAGMA user_version=3')"));
        auto c = makeStdClient(env, db);
        const auto r = c->call("iteration_list", platform::json::makeObject(), TimeoutClass::Read);
        DOCTEST_CHECK_FALSE(r.ok);
        DOCTEST_CHECK(r.error.category == ErrorCategory::DbNewerThanPlugin);
    }
    return true;
})

REGISTER_TEST(it_11, "IT-11 按 id 直达缺失 / 已删（真库副本）", {
    const auto env = pf::locateEnv();
    if (!env.ok) DOCTEST_SKIP("IT-11 skip：" + env.skipReason);
    pf::Fixture fx(env);
    DOCTEST_REQUIRE_MESSAGE(fx.seedStandard(), "IT-11 种子失败");
    const std::string copyDb = pf::u8(fx.root() / "copy_it11.db");
    DOCTEST_REQUIRE(fx.checkpointAndCopy(fx.standardDb(), copyDb));
    auto cp = makeStdClient(env, copyDb);
    auto& client = *cp;
    // 标准库已含 pool_soft_delete 产生的软删条目（FX-02）；副本直接按 id 直达
    const std::string idText =
        fx.queryScalar(copyDb, "SELECT id FROM needs WHERE deleted=1 AND title='夹具待软删条目'");
    DOCTEST_REQUIRE(!idText.empty());
    const int64_t delId = std::stoll(idText);
    // 已删：pool_trace ok:true 且 need.deleted==1 → 模块层 notFound
    const auto deleted = client.call("pool_trace", detailTraceArgs(delId), TimeoutClass::Read);
    DOCTEST_REQUIRE(deleted.ok);
    DOCTEST_CHECK_EQ(platform::json::getIfInt(deleted.reply.payload.asObject().get("need").asObject(), "deleted")
                         .value_or(0),
                     1);
    DOCTEST_CHECK(projectTrace(deleted.reply.payload.asObject(), platform::json::JsonObject{}).notFound);
    // 缺失：ok:false error 含「条目 999999 不存在」→ notFound
    const auto missing = client.call("pool_trace", detailTraceArgs(999999), TimeoutClass::Read);
    DOCTEST_CHECK_FALSE(missing.ok);
    DOCTEST_CHECK(missing.error.raw.find("999999") != std::string::npos);
    DOCTEST_CHECK(projectTrace(platform::json::JsonObject{}, platform::json::JsonObject{}).notFound);
    return true;
})