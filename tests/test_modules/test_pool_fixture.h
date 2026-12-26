// FX-01 池台账集成夹具（真实 python + 临时池库；套件级标准库 + WAL 安全副本）。
// 无 python / 插件闭包时返回 skip 原因（调用方显式 MESSAGE 注明，不静默绿）。
#pragma once

#include "test_support.h"

#include "module_pool/pool_platform.h"
#include "module_pool/pool_project_store.h"
#include "module_pool/pool_tool_client.h"
#include "platform/git/git_paths.h"
#include "platform/process_runner.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace pool_fixture {

namespace fs = std::filesystem;
using namespace module::pool;

inline std::string u8(const fs::path& p) { return platform::git::pathToUtf8(p); }

struct Env {
    bool ok = false;
    std::string skipReason;
    std::vector<std::string> pythonArgv;
    std::string pluginDir;
    std::string mcpScriptAbs;
    std::string upgradeScriptAbs;
};

inline Env locateEnv() {
    Env env;
    const auto dir = discoverPluginDir();
    if (!dir.ok) {
        env.skipReason = "未找到 omp devflow 插件（9 文件闭包缺失）：" + dir.diagnostic;
        return env;
    }
    const auto up = platform::git::utf8ToPath(dir.pluginDir) / "tools" / "pool_upgrade.py";
    std::error_code ec;
    if (!fs::is_regular_file(up, ec)) {
        env.skipReason = "插件缺 tools/pool_upgrade.py";
        return env;
    }
    const auto py = probePython(platform::systemProcessRunner(), pythonCandidates());
    if (!py.ok()) {
        env.skipReason = "无可用 Python ≥3.9：" + py.diagnostic;
        return env;
    }
    env.ok = true;
    env.pythonArgv = py.pythonArgv;
    env.pluginDir = dir.pluginDir;
    env.mcpScriptAbs = dir.mcpScriptAbs;
    env.upgradeScriptAbs = u8(up);
    return env;
}

class Fixture {
public:
    explicit Fixture(Env env) : env_(std::move(env)) {
        root_ = std::make_unique<test_support::TempDir>("fx", "devdesk_pool_fx_");
    }

    const Env& env() const { return env_; }
    fs::path root() const { return root_->path; }

    // FX-01 建库唯一入口：POOL_DB=<abs> python tools/pool_upgrade.py --apply
    bool initDb(const std::string& dbAbs) const {
        const std::string code =
            "import os,sys,runpy;os.environ['POOL_DB']=sys.argv[1];s=sys.argv[2];"
            "sys.argv=[s,'--apply'];runpy.run_path(s,run_name='__main__')";
        std::vector<std::string> argv = env_.pythonArgv;
        argv.insert(argv.end(), {"-c", code, dbAbs, env_.upgradeScriptAbs});
        const auto res = platform::systemProcessRunner()(argv, "", "", 30000);
        return res.isOk() && !res.value().timedOut && res.value().exitCode == 0;
    }

    // WAL 安全副本：先 wal_checkpoint(TRUNCATE) 再拷单个 pool.db（不带 -wal/-shm）。
    bool checkpointAndCopy(const std::string& srcDbAbs, const std::string& dstDbAbs) const {
        const std::string code =
            "import sqlite3,sys; c=sqlite3.connect(sys.argv[1]); "
            "c.execute('PRAGMA wal_checkpoint(TRUNCATE)'); c.close()";
        std::vector<std::string> argv = env_.pythonArgv;
        argv.insert(argv.end(), {"-c", code, srcDbAbs});
        const auto res = platform::systemProcessRunner()(argv, "", "", 15000);
        if (res.isFail() || res.value().exitCode != 0) return false;
        std::error_code ec;
        fs::copy_file(platform::git::utf8ToPath(srcDbAbs), platform::git::utf8ToPath(dstDbAbs),
                      fs::copy_options::overwrite_existing, ec);
        return !ec;
    }

    // 用 python 查库元数据（user_version / 表存在 / integrity_check）
    std::string queryScalar(const std::string& dbAbs, const std::string& sql) const {
        const std::string code =
            "import sqlite3,sys; c=sqlite3.connect(sys.argv[1]); "
            "r=c.execute(sys.argv[2]).fetchone(); c.close(); print(r[0] if r else '')";
        std::vector<std::string> argv = env_.pythonArgv;
        argv.insert(argv.end(), {"-c", code, dbAbs, sql});
        const auto res = platform::systemProcessRunner()(argv, "", "", 15000);
        if (res.isFail() || res.value().exitCode != 0) return {};
        std::string out = res.value().stdoutText;
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
        return out;
    }

    // 套件级标准库（FX-01/02 种子）：初始化为 v2 + 经工具写入迭代/条目/文档/线索。
    bool seedStandard() {
        const fs::path proj = root_->path / "std_project";
        fs::create_directories(proj / "docs" / "pool");
        { std::ofstream touchFile(proj / "docs" / "pool" / "pool.db", std::ios::binary | std::ios::trunc); }
        stdProj_ = u8(proj);
        const auto resolved = resolvePoolDb(stdProj_);
        if (!resolved.ok()) return false;
        stdDb_ = resolved.dbPath;
        if (!initDb(stdDb_)) return false;

        PoolToolClient client(platform::systemProcessRunner(), stdDb_);
        PoolRuntime rt;
        rt.pythonArgv = env_.pythonArgv;
        rt.mcpScriptAbs = env_.mcpScriptAbs;
        client.setRuntime(rt);

        auto add = [&](const std::string& tool, const platform::json::JsonValue& args) {
            auto res = client.call(tool, args, TimeoutClass::Write);
            return res.ok;
        };
        {
            platform::json::JsonObject a;
            a.set("name", platform::json::makeString("2026-12 测试迭代"));
            a.set("start", platform::json::makeString("2020-01-01"));
            if (!add("iteration_add", platform::json::JsonValue(a))) return false;
        }
        const char* pools[] = {"need", "bug", "debt", "temp"};
        const char* prios[] = {"P0", "P1", "P2", "P3"};
        const char* owners[] = {"alice", "bob"};
        int64_t firstId = 0;
        int64_t secondId = 0;
        for (int i = 0; i < 12; ++i) {
            platform::json::JsonObject a;
            const std::string pool = pools[i % 4];
            a.set("pool", platform::json::makeString(pool));
            a.set("priority", platform::json::makeString(prios[i % 4]));
            a.set("title", platform::json::makeString("夹具条目 " + std::to_string(i)));
            a.set("owner", platform::json::makeString(owners[i % 2]));
            a.set("detail", platform::json::makeString("种子详情 " + std::to_string(i)));
            auto res = client.call("pool_add", platform::json::JsonValue(a), TimeoutClass::Write);
            if (!res.ok) return false;
            const auto id = platform::json::getIfInt(res.reply.payload.asObject(), "id").value_or(0);
            if (i == 0) firstId = id;
            if (i == 1) secondId = id;
        }
        // 缺陷子行挂到未关闭条目
        if (secondId > 0) {
            platform::json::JsonObject b;
            b.set("id", platform::json::makeInt(secondId));
            b.set("bug", platform::json::makeString("夹具缺陷一"));
            if (!add("pool_update", platform::json::JsonValue(b))) return false;
            b.set("bug", platform::json::makeString("夹具缺陷二"));
            if (!add("pool_update", platform::json::JsonValue(b))) return false;
        }
        if (firstId > 0) {
            platform::json::JsonObject close;
            close.set("id", platform::json::makeInt(firstId));
            close.set("status", platform::json::makeString("关闭"));
            close.set("evidence", platform::json::makeString("夹具关闭样本"));
            if (!add("pool_update", platform::json::JsonValue(close))) return false;
        }
        if (firstId > 0) {
            platform::json::JsonObject rej;
            rej.set("id", platform::json::makeInt(secondId > 0 ? secondId : firstId));
            rej.set("status", platform::json::makeString("拒绝"));
            rej.set("reason", platform::json::makeString("夹具拒绝样本"));
            if (!add("pool_update", platform::json::JsonValue(rej))) return false;
        }
        // 软删条目（pool_soft_delete；在池态可删）
        {
            platform::json::JsonObject a;
            a.set("pool", platform::json::makeString("debt"));
            a.set("priority", platform::json::makeString("P3"));
            a.set("title", platform::json::makeString("夹具待软删条目"));
            a.set("owner", platform::json::makeString("alice"));
            a.set("detail", platform::json::makeString("软删样本"));
            auto res = client.call("pool_add", platform::json::JsonValue(a), TimeoutClass::Write);
            if (!res.ok) return false;
            const auto id = platform::json::getIfInt(res.reply.payload.asObject(), "id").value_or(0);
            if (id > 0) {
                platform::json::JsonObject d;
                d.set("id", platform::json::makeInt(id));
                d.set("reason", platform::json::makeString("夹具软删样本"));
                if (!add("pool_soft_delete", platform::json::JsonValue(d))) return false;
            }
        }
        // 文档：通用 + 挂条目 + 78KB 长文
        {
            platform::json::JsonObject a;
            a.set("slug", platform::json::makeString("fixture-doc-general"));
            a.set("type", platform::json::makeString("policy"));
            a.set("title", platform::json::makeString("通用文档"));
            a.set("content", platform::json::makeString("# 通用文档"));
            if (!add("doc_save", platform::json::JsonValue(a))) return false;
        }
        {
            platform::json::JsonObject a;
            a.set("slug", platform::json::makeString("fixture-doc-attached"));
            a.set("type", platform::json::makeString("prd"));
            a.set("title", platform::json::makeString("挂条目文档"));
            a.set("content", platform::json::makeString("# 挂条目文档"));
            a.set("need_id", platform::json::makeInt(firstId));
            if (!add("doc_save", platform::json::JsonValue(a))) return false;
        }
        {
            platform::json::JsonObject a;
            a.set("slug", platform::json::makeString("fixture-doc-long"));
            a.set("type", platform::json::makeString("tech"));
            a.set("title", platform::json::makeString("长文文档"));
            a.set("content", platform::json::makeString(std::string(78258, 'x')));
            if (!add("doc_save", platform::json::JsonValue(a))) return false;
        }
        // 线索：有效 + 长 fact + 失效
        int64_t firstClueId = 0;
        int64_t validClueId = 0;
        for (int i = 0; i < 2; ++i) {
            platform::json::JsonObject a;
            a.set("domain", platform::json::makeString("fixture"));
            a.set("subject", platform::json::makeString("fixture.topic:" + std::to_string(i)));
            a.set("fact", platform::json::makeString(
                               i == 0 ? (std::string("线索长样本 ") + std::string(1396, 'y'))
                                         : std::string("夹具线索事实一")));
            a.set("kind", platform::json::makeString("fact"));
            a.set("need_id", platform::json::makeInt(firstId));
            auto res = client.call("clue_add", platform::json::JsonValue(a), TimeoutClass::Write);
            if (!res.ok) return false;
            const auto id = platform::json::getIfInt(res.reply.payload.asObject(), "id").value_or(0);
            if (i == 0) firstClueId = id;
            if (i == 1) validClueId = id;
        }
        // 失效线索（clue_resolve refuted）
        if (validClueId > 0) {
            platform::json::JsonObject r;
            r.set("id", platform::json::makeInt(validClueId));
            r.set("reason", platform::json::makeString("refuted:夹具失效样本"));
            r.set("by", platform::json::makeString("fixture"));
            if (!add("clue_resolve", platform::json::JsonValue(r))) return false;
        }
        // 被取代线索：同主题新事实 supersedes 旧线索（subject 路目标）
        if (firstClueId > 0) {
            platform::json::JsonObject a;
            a.set("domain", platform::json::makeString("fixture"));
            a.set("subject", platform::json::makeString("fixture.topic:0"));
            a.set("fact", platform::json::makeString("夹具线索事实新版本（取代旧线索）"));
            a.set("kind", platform::json::makeString("fact"));
            a.set("need_id", platform::json::makeInt(firstId));
            // clue_add 的 supersedes 参数为 int 数组；直接构造参数对象
            platform::json::JsonValue supArr = platform::json::makeArray();
            supArr.append(platform::json::makeInt(firstClueId));
            platform::json::JsonObject full;
            full.set("domain", a.get("domain"));
            full.set("subject", a.get("subject"));
            full.set("fact", a.get("fact"));
            full.set("kind", a.get("kind"));
            full.set("need_id", a.get("need_id"));
            full.set("supersedes", supArr);
            auto res = client.call("clue_add", platform::json::JsonValue(full), TimeoutClass::Write);
            if (!res.ok) return false;
        }
        return true;
    }

    const std::string& standardProject() const { return stdProj_; }
    const std::string& standardDb() const { return stdDb_; }

private:
    Env env_;
    std::unique_ptr<test_support::TempDir> root_;
    std::string stdProj_;
    std::string stdDb_;
};

} // namespace pool_fixture