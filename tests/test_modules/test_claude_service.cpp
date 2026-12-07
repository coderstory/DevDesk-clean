// tests/test_modules/test_claude_service.cpp
// ClaudeService 单测：Profile CRUD / 凭据两段写补偿 / settings.json 反向同步 / 代理前置校验。
// 跨文件前提：
//   - 凭据本体只落 claude_profiles.api_key_encrypted 列（need305 起唯一来源）。
//   - sidecar（托管键表）是 app_config 表的一行而非文件，故 setSettingsSyncPaths 的 db 必须是已 migrate 的连接。
//   - 数据库走临时文件（temp_directory_path），不碰生产数据。
#include "doctest.h"
#include "test_support.h"

#include "claude_service.h"
#include "upstream_dialect.h"
#include "core/database.h"
#include "core/paths.h"
#include "core/sqlite_db.h"
#include "platform/http_server.h"
#include "platform/json.h"
#include "platform/credential_protection.h"
#include "provider_config.h"
#include "settings_sync.h"
#include "platform/terminal_launch.h"

#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>   // run-settings 权限位断言
#endif

namespace {


// 临时 db 文件名前缀（共享工厂 test_support::tempDbPath / TestDb 的第一实参）
constexpr const char* kDbPrefix = "devdesk_test_claude_";

// 头名大小写不敏感取头与计数：共享实现
using test_support::countCI;
using test_support::DataRootEnv;
using test_support::headerCI;
using test_support::HeaderMap;

// 作用域内把 http_proxy 指到本地 mock、清空 no_proxy，析构还原原值。
// 用途：让 baseUrl host 为 opencode.ai 的探测请求仍落到本地 mock——curl 走代理时请求行是绝对 URI
// （GET http://opencode.ai/... HTTP/1.1），不解析该域名，请求不出本机。
// send() 未显式设 CURLOPT_PROXY，代理只从环境变量取，所以只能靠改 env 来劫持。
struct ScopedProxyEnv {
    std::string savedProxy;
    std::string savedNoProxy;
    bool hadProxy = false;
    bool hadNoProxy = false;

    explicit ScopedProxyEnv(const std::string& proxyUrl) {
        const char* p = std::getenv("http_proxy");
        if (p) {
            hadProxy = true;
            savedProxy = p;
        }
        const char* n = std::getenv("no_proxy");
        if (n) {
            hadNoProxy = true;
            savedNoProxy = n;
        }
        test_support::setEnvVar("http_proxy", proxyUrl.c_str());
        test_support::setEnvVar("no_proxy", "");
    }
    ~ScopedProxyEnv() {
        test_support::setEnvVar("http_proxy", hadProxy ? savedProxy.c_str() : "");
        test_support::setEnvVar("no_proxy", hadNoProxy ? savedNoProxy.c_str() : "");
    }
    ScopedProxyEnv(const ScopedProxyEnv&) = delete;
    ScopedProxyEnv& operator=(const ScopedProxyEnv&) = delete;
};

// 接管通道用的临时 settings.json 文件（绝不碰真实 ~/.claude）。
// 接管/还原回归用例用它断言「settings.json 未被误写」。
// sidecar 是 app_config 表的一行而不是文件，故本结构**不持有 sidecar 路径**，只持一个已 migrate 的连接供 paths() 填 db。
struct TempSyncPaths {
    std::filesystem::path settings;
    core::data::SqliteDb* db = nullptr;

    TempSyncPaths(const std::string& tag, core::data::SqliteDb& database) {
        const std::string base = test_support::tempDbPath(kDbPrefix, tag).string();   // 复用同一 tempPath 工厂
        settings = base + ".settings.json";
        db = &database;
        std::error_code ec;
        std::filesystem::remove(settings, ec);
    }
    ~TempSyncPaths() {
        std::error_code ec;
        std::filesystem::remove(settings, ec);
    }

    void writeSettings(const std::string& content) const {
        std::ofstream(settings, std::ios::binary | std::ios::trunc) << content;
    }
    module::claude::settings_sync::Paths paths() const {
        module::claude::settings_sync::Paths p;
        p.settingsFile = settings;
        p.db = db;
        return p;
    }
};

// 整文件读成字符串（settings.json 未变断言与临时 settings 内容断言共用）
std::string readFileToString(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)),
                       std::istreambuf_iterator<char>());
}

constexpr const char* kRevTempDirPrefix = "devdesk_test_claude_rev_";

// sidecar 在 app_config 表里，paths() 必须一并拿到已 migrate 的连接
// （测试侧一律用同一个 tdb，避免各用例各开一库）。
module::claude::settings_sync::Paths makeSyncPaths(const test_support::TempDir& d,
                                                   core::data::SqliteDb& db) {
    module::claude::settings_sync::Paths p;
    p.settingsFile = d.file("settings.json");
    p.db = &db;
    return p;
}

} // namespace

REGISTER_TEST(claude_service_create_get_profile,
              "claude_service: createProfile + getProfile 往返", {
    test_support::TestDb tdb(kDbPrefix, "create_get");
    module::claude::ClaudeService svc(tdb.handle());

    auto created = svc.createProfile("官方", "https://api.anthropic.com",
                                     "sk-ant-test-0123456789abcdef",
                                     "claude-sonnet-4-5");
    DOCTEST_REQUIRE(created.isOk());
    const auto& p = created.value();
    DOCTEST_CHECK(p.id > 0);
    DOCTEST_CHECK_EQ(p.name, std::string("官方"));
    DOCTEST_CHECK_EQ(p.baseUrl, std::string("https://api.anthropic.com"));
    DOCTEST_CHECK_EQ(p.model, std::string("claude-sonnet-4-5"));
    DOCTEST_CHECK_FALSE(p.isActive);
    DOCTEST_CHECK(p.apiKeyPlain.empty());
    // hint = 前 6 + *** + 尾 4
    DOCTEST_CHECK(p.apiKeyHint.find("***") != std::string::npos);
    // api_key_check = 全量 SHA256 hex（64 字符），不是短前缀
    DOCTEST_CHECK_EQ(p.apiKeyCheck.size(), static_cast<size_t>(64));

    auto got = svc.getProfile(p.id);
    DOCTEST_REQUIRE(got.isOk());
    DOCTEST_CHECK_EQ(got.value().name, p.name);
    DOCTEST_CHECK_EQ(got.value().baseUrl, p.baseUrl);
    DOCTEST_CHECK_EQ(got.value().model, p.model);
    DOCTEST_CHECK(got.value().apiKeyPlain.empty());

    // 不存在的 id → ProfileNotFound
    auto missing = svc.getProfile(99999);
    DOCTEST_CHECK(missing.isFail());
    DOCTEST_CHECK(missing.errorCode() == core::ErrorCode::ProfileNotFound);

    return true;
})

REGISTER_TEST(claude_service_list_profiles,
              "claude_service: listProfiles 返回全部 profile", {
    test_support::TestDb tdb(kDbPrefix, "list");
    module::claude::ClaudeService svc(tdb.handle());

    auto a = svc.createProfile("A", "https://a.example.com",
                               "sk-ant-aaaa-1111", "claude-sonnet-4-5");
    auto b = svc.createProfile("B", "https://b.example.com",
                               "sk-ant-bbbb-2222", "claude-opus-4-5");
    DOCTEST_REQUIRE(a.isOk());
    DOCTEST_REQUIRE(b.isOk());

    auto list = svc.listProfiles();
    DOCTEST_REQUIRE(list.isOk());
    DOCTEST_CHECK_EQ(list.value().size(), 2u);
    for (const auto& p : list.value()) {
        DOCTEST_CHECK(p.apiKeyPlain.empty());
    }

    return true;
})

REGISTER_TEST(claude_service_set_active_profile,
              "claude_service: setActiveProfile 切换激活（唯一）", {
    test_support::TestDb tdb(kDbPrefix, "active");
    module::claude::ClaudeService svc(tdb.handle());

    auto a = svc.createProfile("Active-A", "https://a.example.com",
                               "sk-ant-aaaa-1111", "claude-sonnet-4-5");
    auto b = svc.createProfile("Active-B", "https://b.example.com",
                               "sk-ant-bbbb-2222", "claude-opus-4-5");
    DOCTEST_REQUIRE(a.isOk());
    DOCTEST_REQUIRE(b.isOk());

    auto none = svc.getActiveProfile();
    DOCTEST_CHECK(none.isFail());
    DOCTEST_CHECK(none.errorCode() == core::ErrorCode::NoActiveProfile);

    DOCTEST_REQUIRE(svc.setActiveProfile(a.value().id).isOk());
    auto actA = svc.getActiveProfile();
    DOCTEST_REQUIRE(actA.isOk());
    DOCTEST_CHECK_EQ(actA.value().id, a.value().id);
    DOCTEST_CHECK_EQ(actA.value().name, std::string("Active-A"));

    // 切换到 B：A 应自动取消激活（is_active 唯一索引保证）
    DOCTEST_REQUIRE(svc.setActiveProfile(b.value().id).isOk());
    auto actB = svc.getActiveProfile();
    DOCTEST_REQUIRE(actB.isOk());
    DOCTEST_CHECK_EQ(actB.value().id, b.value().id);
    DOCTEST_CHECK_EQ(actB.value().name, std::string("Active-B"));

    auto list = svc.listProfiles();
    DOCTEST_REQUIRE(list.isOk());
    int activeCount = 0;
    for (const auto& p : list.value()) {
        if (p.isActive) ++activeCount;
    }
    DOCTEST_CHECK_EQ(activeCount, 1);

    DOCTEST_REQUIRE(svc.setActiveProfile(a.value().id).isOk());
    auto actA2 = svc.getActiveProfile();
    DOCTEST_REQUIRE(actA2.isOk());
    DOCTEST_CHECK_EQ(actA2.value().id, a.value().id);

    // 不存在的 id → ProfileNotFound
    auto bad = svc.setActiveProfile(99999);
    DOCTEST_CHECK(bad.isFail());
    DOCTEST_CHECK(bad.errorCode() == core::ErrorCode::ProfileNotFound);

    return true;
})

REGISTER_TEST(claude_service_first_create_auto_activates,
              "claude_service: createProfile 首建自动激活 + 不抢占 + 503 指引文案", {
    test_support::TestDb tdb(kDbPrefix, "autoactivate");
    module::claude::ClaudeService svc(tdb.handle());

    // 1) 省略 activateIfNoneActive → 不激活（默认 false，既有调用方零影响）
    auto legacy = svc.createProfile("Legacy", "https://legacy.example.com",
                                    "sk-ant-legacy-0001", "m");
    DOCTEST_REQUIRE(legacy.isOk());
    DOCTEST_CHECK_FALSE(legacy.value().isActive);
    DOCTEST_CHECK(svc.getActiveProfile().isFail());

    // 2) activateIfNoneActive=true 且无激活 → 自动激活
    auto first = svc.createProfile("First", "https://first.example.com",
                                   "sk-ant-first-0002", "m", true);
    DOCTEST_REQUIRE(first.isOk());
    DOCTEST_CHECK(first.value().isActive);
    auto act = svc.getActiveProfile();
    DOCTEST_REQUIRE(act.isOk());
    DOCTEST_CHECK_EQ(act.value().id, first.value().id);

    // 3) 已有激活 → 不抢占（返回 isActive=false，UI 据此提示右键「设为当前」）
    auto second = svc.createProfile("Second", "https://second.example.com",
                                    "sk-ant-second-0003", "m", true);
    DOCTEST_REQUIRE(second.isOk());
    DOCTEST_CHECK_FALSE(second.value().isActive);
    auto actStill = svc.getActiveProfile();
    DOCTEST_REQUIRE(actStill.isOk());
    DOCTEST_CHECK_EQ(actStill.value().id, first.value().id);

    // 4) 无激活时错误 message 带可操作指引；503 路径原样透传同一份文案
    auto del = svc.deleteProfile(first.value().id);
    DOCTEST_REQUIRE(del.isOk());
    auto none = svc.getActiveProfile();
    DOCTEST_REQUIRE(none.isFail());
    DOCTEST_CHECK(none.errorCode() == core::ErrorCode::NoActiveProfile);
    DOCTEST_CHECK(none.errorMessage().find("并选择『设为当前』") != std::string::npos);

    return true;
})

REGISTER_TEST(claude_service_configured_proxy_port,
              "claude_service: setConfiguredProxyPort 默认/钳制 + 换端口重启保 token", {
    test_support::TestDb tdb(kDbPrefix, "cfgport");
    module::claude::ClaudeService svc(tdb.handle());

    DOCTEST_CHECK_EQ(svc.configuredProxyPort(), 8888);
    svc.setConfiguredProxyPort(9000);
    DOCTEST_CHECK_EQ(svc.configuredProxyPort(), 9000);
    // 非法值回落默认（0 / 负数 / 越界），上界 65535 保留
    svc.setConfiguredProxyPort(0);
    DOCTEST_CHECK_EQ(svc.configuredProxyPort(), 8888);
    svc.setConfiguredProxyPort(-5);
    DOCTEST_CHECK_EQ(svc.configuredProxyPort(), 8888);
    svc.setConfiguredProxyPort(65536);
    DOCTEST_CHECK_EQ(svc.configuredProxyPort(), 8888);
    svc.setConfiguredProxyPort(65535);
    DOCTEST_CHECK_EQ(svc.configuredProxyPort(), 65535);

    // 设置页 applyProxyPort 的运行期原语就是 stop→start 换端口；这里传 port=0 让 OS 分配，
    // 两次 start 拿到不同端口即可证明端口确实换过。
    auto first = svc.startProxy("127.0.0.1", 0);
    DOCTEST_REQUIRE(first.isOk());
    const int portA = first.value();
    svc.stopProxy();
    auto second = svc.startProxy("127.0.0.1", 0);
    DOCTEST_REQUIRE(second.isOk());
    DOCTEST_CHECK(second.value() != portA);          // 端口确实换了
    svc.stopProxy();
    return true;
})

REGISTER_TEST(claude_service_load_api_key,
              "claude_service: loadApiKey 从凭据列读明文", {
    test_support::TestDb tdb(kDbPrefix, "loadkey");
    module::claude::ClaudeService svc(tdb.handle());

    const std::string secret = "sk-ant-api03-XYZ-super-secret-key";
    auto created = svc.createProfile("KeyTest", "https://api.anthropic.com",
                                     secret, "claude-sonnet-4-5");
    DOCTEST_REQUIRE(created.isOk());
    const int64_t id = created.value().id;

    auto key = svc.loadApiKey(id);
    DOCTEST_REQUIRE(key.isOk());
    DOCTEST_CHECK_EQ(key.value(), secret);

    // 反重构：绕开 service 直接查表，是为了确认明文 key 不落 SQLite 的**存储列**——
    // 只调 loadApiKey 看不到这一点。
    auto prep = tdb.handle().prepare(
        "SELECT api_key_hint, api_key_check FROM claude_profiles WHERE id = ?");
    DOCTEST_REQUIRE(prep.isOk());
    DOCTEST_REQUIRE(prep.value().bind(1, id).isOk());
    auto rows = prep.value().fetchAll();
    DOCTEST_REQUIRE(rows.isOk());
    DOCTEST_CHECK_EQ(rows.value().size(), 1u);
    const auto hint = rows.value()[0].getString("api_key_hint").value();
    const auto check = rows.value()[0].getString("api_key_check").value();
    DOCTEST_CHECK(hint.find(secret) == std::string::npos);
    DOCTEST_CHECK(check.find(secret) == std::string::npos);
    DOCTEST_CHECK(hint.find("key") != std::string::npos);

    return true;
})

REGISTER_TEST(claude_service_update_profile,
              "claude_service: updateProfile 改字段 + 可选换 key", {
    test_support::TestDb tdb(kDbPrefix, "update");
    module::claude::ClaudeService svc(tdb.handle());

    auto created = svc.createProfile("Before", "https://old.example.com",
                                     "sk-ant-old-1111", "claude-sonnet-4-5");
    DOCTEST_REQUIRE(created.isOk());
    module::claude::Profile p = created.value();

    // 1) 只改 name / url / model，apiKeyPlain 留空 → 不换 key
    p.name = "After";
    p.baseUrl = "https://new.example.com";
    p.model = "claude-opus-4-5";
    auto upd1 = svc.updateProfile(p);
    DOCTEST_REQUIRE(upd1.isOk());

    auto got = svc.getProfile(p.id);
    DOCTEST_REQUIRE(got.isOk());
    DOCTEST_CHECK_EQ(got.value().name, std::string("After"));
    DOCTEST_CHECK_EQ(got.value().baseUrl, std::string("https://new.example.com"));
    DOCTEST_CHECK_EQ(got.value().model, std::string("claude-opus-4-5"));
    auto key1 = svc.loadApiKey(p.id);
    DOCTEST_REQUIRE(key1.isOk());
    DOCTEST_CHECK_EQ(key1.value(), std::string("sk-ant-old-1111"));

    // 2) 换 key（apiKeyPlain 非空）
    module::claude::Profile p2 = got.value();
    p2.apiKeyPlain = "sk-ant-new-2222";
    auto upd2 = svc.updateProfile(p2);
    DOCTEST_REQUIRE(upd2.isOk());

    auto key2 = svc.loadApiKey(p.id);
    DOCTEST_REQUIRE(key2.isOk());
    DOCTEST_CHECK_EQ(key2.value(), std::string("sk-ant-new-2222"));

    // api_key_check 是密钥的纯函数，随 key 变化
    auto got2 = svc.getProfile(p.id);
    DOCTEST_REQUIRE(got2.isOk());
    DOCTEST_CHECK(got2.value().apiKeyCheck != p.apiKeyCheck);

    return true;
})

REGISTER_TEST(claude_service_update_db_fail_restores_credential_columns,
              "claude_service: updateProfile DB 写失败按旧值回写凭据三列", {
    test_support::TestDb tdb(kDbPrefix, "updcomp");
    module::claude::ClaudeService svc(tdb.handle());

    auto a = svc.createProfile("NameA", "https://a.example.com",
                               "sk-ant-aaa-0001", "m");
    DOCTEST_REQUIRE(a.isOk());
    auto b = svc.createProfile("NameB", "https://b.example.com",
                               "sk-ant-bbb-0002", "m");
    DOCTEST_REQUIRE(b.isOk());
    const int64_t bid = b.value().id;

    // 失败注入：把 B 的 name 改成 A 的 name → UPDATE 撞 claude_profiles.name 的 UNIQUE 约束 = 段二（DB 写）确定性失败。
    // 刻意不经注入缝：本用例的价值就在补偿逻辑走**真实**凭据存储落盘再回写；改走注入缝会让它与下一组用例同形、丧失鉴别力。
    module::claude::Profile pb = b.value();
    pb.name = "NameA";
    pb.apiKeyPlain = "sk-ant-bbb-9999";
    auto upd = svc.updateProfile(pb);
    DOCTEST_CHECK(upd.isFail());
    DOCTEST_CHECK(upd.errorCode() == core::ErrorCode::ProfileAlreadyExists);

    // 补偿生效：凭据里是旧密钥，而不是刚写进去的新密钥
    auto key = svc.loadApiKey(bid);
    DOCTEST_REQUIRE(key.isOk());
    DOCTEST_CHECK_EQ(key.value(), std::string("sk-ant-bbb-0002"));

    // DB 行一字未改 → 元数据与凭据里的密钥一致
    auto got = svc.getProfile(bid);
    DOCTEST_REQUIRE(got.isOk());
    DOCTEST_CHECK_EQ(got.value().name, std::string("NameB"));
    DOCTEST_CHECK_EQ(got.value().apiKeyHint, b.value().apiKeyHint);
    DOCTEST_CHECK_EQ(got.value().apiKeyCheck, b.value().apiKeyCheck);

    // 一致性锚：hint / check 是密钥的纯函数——同一把旧密钥另建一条必须算出相同值（钉「元数据 = 凭据实际值」），
    // 新密钥必须算出不同值（钉本组断言有鉴别力，否则怎么写都恒等）。
    auto twin = svc.createProfile("Twin", "https://t.example.com",
                                  "sk-ant-bbb-0002", "m");
    DOCTEST_REQUIRE(twin.isOk());
    DOCTEST_CHECK_EQ(got.value().apiKeyHint, twin.value().apiKeyHint);
    DOCTEST_CHECK_EQ(got.value().apiKeyCheck, twin.value().apiKeyCheck);
    auto other = svc.createProfile("Other", "https://o.example.com",
                                   "sk-ant-bbb-9999", "m");
    DOCTEST_REQUIRE(other.isOk());
    DOCTEST_CHECK(got.value().apiKeyHint != other.value().apiKeyHint);
    DOCTEST_CHECK(got.value().apiKeyCheck != other.value().apiKeyCheck);

    auto ga = svc.getProfile(a.value().id);
    DOCTEST_REQUIRE(ga.isOk());
    DOCTEST_CHECK_EQ(ga.value().apiKeyHint, a.value().apiKeyHint);

    // 改回原名 + 换 key 走正常路径：补偿没把正常写路径带坏
    pb.name = "NameB";
    pb.apiKeyPlain = "sk-ant-bbb-9999";
    DOCTEST_CHECK(svc.updateProfile(pb).isOk());
    auto key2 = svc.loadApiKey(bid);
    DOCTEST_REQUIRE(key2.isOk());
    DOCTEST_CHECK_EQ(key2.value(), std::string("sk-ant-bbb-9999"));

    return true;
})

// 「段一写失败」注入走 platform/credential_protection.h 的函数指针表（单槽位，默认指真实实现），
// 否则「凭据段自身失败」那一支（段一失败 → 回写旧值）根本走不到。
namespace {
// 「段一写失败」的点 = platform::credential::protect / unprotect，RAII 槽位注入（析构必复位）。
core::Result<std::string> failProtect(const std::string&) {
    return core::Result<std::string>::fail(core::ErrorCode::Internal,
                                           "注入：protect 失败");
}

core::Result<std::string> failUnprotect(const std::string&) {
    return core::Result<std::string>::fail(
        core::ErrorCode::Internal, "注入：列形态损坏，解不开");
}

// protect 恒失败（模拟 Windows DPAPI 报错 / 平台保护不可用）
struct ScopedFailProtect {
    platform::credential::Backend table;
    const platform::credential::Backend* prev;
    ScopedFailProtect() {
        table = platform::credential::Backend{
            &failProtect, &platform::credential::realUnprotect};
        prev = platform::credential::setBackendForTest(&table);
    }
    ~ScopedFailProtect() { platform::credential::setBackendForTest(prev); }
    ScopedFailProtect(const ScopedFailProtect&) = delete;
    ScopedFailProtect& operator=(const ScopedFailProtect&) = delete;
};

// unprotect 恒失败（模拟换机 / 换用户 / 列被篡改）
struct ScopedFailUnprotect {
    platform::credential::Backend table;
    const platform::credential::Backend* prev;
    ScopedFailUnprotect() {
        table = platform::credential::Backend{
            &platform::credential::realProtect, &failUnprotect};
        prev = platform::credential::setBackendForTest(&table);
    }
    ~ScopedFailUnprotect() { platform::credential::setBackendForTest(prev); }
    ScopedFailUnprotect(const ScopedFailUnprotect&) = delete;
    ScopedFailUnprotect& operator=(const ScopedFailUnprotect&) = delete;
};

} // namespace

// 段一（凭据三列）失败 → 旧值完好（写入前就失败，不留半截）
REGISTER_TEST(claude_cpx14_stage1_key_write_fail_restores_old,
              "claude_service: 段一保护失败 → 旧密钥完好", {
    test_support::TestDb tdb(kDbPrefix, "cpx14stage1");
    module::claude::ClaudeService svc(tdb.handle());

    auto created = svc.createProfile("Outer", "https://a.example.com",
                                     "sk-ant-old-0001", "m");
    DOCTEST_REQUIRE(created.isOk());
    const int64_t id = created.value().id;

    // 注入 protect 失败；旧值 = 当前凭据，先捕获
    {
        ScopedFailProtect cred;
        module::claude::Profile p = created.value();
        p.apiKeyPlain = "sk-ant-new-0002";
        auto upd = svc.updateProfile(p);
        DOCTEST_CHECK(upd.isFail());
    }

    // 段一在落任何字节之前失败 → 旧值**压根没被动过**（比「写坏再回写」更强）
    auto key = svc.loadApiKey(id);
    DOCTEST_REQUIRE(key.isOk());
    DOCTEST_CHECK_EQ(key.value(), std::string("sk-ant-old-0001"));
    // 段二没跑过：DB 元数据与旧密钥仍一致
    auto got = svc.getProfile(id);
    DOCTEST_REQUIRE(got.isOk());
    DOCTEST_CHECK_EQ(got.value().apiKeyCheck, created.value().apiKeyCheck);
    DOCTEST_CHECK_EQ(got.value().apiKeyHint, created.value().apiKeyHint);

    // 正常路径未被注入层带坏（同一用例内换回合法密钥 → 写入成功）
    module::claude::Profile p2 = created.value();
    p2.apiKeyPlain = "sk-ant-new-0002";
    DOCTEST_CHECK(svc.updateProfile(p2).isOk());
    auto key2 = svc.loadApiKey(id);
    DOCTEST_REQUIRE(key2.isOk());
    DOCTEST_CHECK_EQ(key2.value(), std::string("sk-ant-new-0002"));
    // 全量 SHA256 随新密钥重算（证明判据在跟，不是恒等）
    auto got2 = svc.getProfile(id);
    DOCTEST_REQUIRE(got2.isOk());
    DOCTEST_CHECK_NE(got2.value().apiKeyCheck, created.value().apiKeyCheck);
    DOCTEST_CHECK_EQ(got2.value().apiKeyCheck.size(), static_cast<size_t>(64));
    return true;
})

// 段二（DB 删行）失败 → 凭据已清时补偿回写 + 行保留可重试
REGISTER_TEST(claude_cpx14_delete_stage2_fail_restores_key,
              "claude_service: 段二删行失败回写已清凭据", {
    test_support::TestDb tdb(kDbPrefix, "cpx14delstage2");
    module::claude::ClaudeService svc(tdb.handle());

    auto created = svc.createProfile("Victim", "https://v.example.com",
                                     "sk-ant-victim-0003", "m");
    DOCTEST_REQUIRE(created.isOk());
    const int64_t id = created.value().id;

    // 段二注入失败：BEFORE DELETE 触发器 RAISE(ABORT) → DELETE 语句确定性失败
    DOCTEST_REQUIRE(tdb.handle().exec(
        "CREATE TRIGGER cpx14_block_delete BEFORE DELETE ON claude_profiles "
        "BEGIN SELECT RAISE(ABORT, 'cpx14: delete blocked'); END").isOk());

    auto del = svc.deleteProfile(id);
    DOCTEST_CHECK(del.isFail());

    // 段一确实清过凭据列（不是「段一失败即中止」）：段二失败后补偿把它写回来
    auto k = svc.loadApiKey(id);
    DOCTEST_REQUIRE(k.isOk());
    DOCTEST_CHECK_EQ(k.value(), std::string("sk-ant-victim-0003"));
    // 行保留（用户可重试，密钥没丢）
    DOCTEST_CHECK(svc.getProfile(id).isOk());

    // 撤掉注入源后重试成功，行没了（凭据随之不可达）
    DOCTEST_REQUIRE(tdb.handle().exec("DROP TRIGGER cpx14_block_delete").isOk());
    DOCTEST_CHECK(svc.deleteProfile(id).isOk());
    DOCTEST_CHECK(svc.getProfile(id).isFail());
    return true;
})

// 建行失败零残留：凭据与元数据同一条 INSERT，天然原子，两条失败路径都不留半截行 / 半截凭据。
REGISTER_TEST(claude_cpx14_create_fail_no_residue,
              "claude_service: 建行失败零残留（重名 / 保护失败）", {
    test_support::TestDb tdb(kDbPrefix, "createfail");
    module::claude::ClaudeService svc(tdb.handle());

    auto base = svc.createProfile("Base", "https://base.example.com",
                                  "sk-ant-base-0004", "m");
    DOCTEST_REQUIRE(base.isOk());
    auto before = svc.listProfiles();
    DOCTEST_REQUIRE(before.isOk());
    const size_t countBefore = before.value().size();

    // 路径一：重名 → INSERT 撞 UNIQUE，单语句原子失败，一行都不落
    auto dup = svc.createProfile("Base", "https://d.example.com",
                                 "sk-ant-doomed-0005", "m");
    DOCTEST_CHECK(dup.isFail());
    DOCTEST_CHECK(dup.errorCode() == core::ErrorCode::ProfileAlreadyExists);

    // 路径二：protect 失败 → 在 INSERT 之前就失败
    {
        ScopedFailProtect cred;
        auto doomed = svc.createProfile("Doomed", "https://d.example.com",
                                        "sk-ant-doomed-0006", "m");
        DOCTEST_CHECK(doomed.isFail());
    }

    auto after = svc.listProfiles();
    DOCTEST_REQUIRE(after.isOk());
    DOCTEST_CHECK_EQ(after.value().size(), countBefore);

    auto baseKey = svc.loadApiKey(base.value().id);
    DOCTEST_REQUIRE(baseKey.isOk());
    DOCTEST_CHECK_EQ(baseKey.value(), std::string("sk-ant-base-0004"));

    // 撤掉注入源后重试成功：正常路径未被注入层带坏
    auto ok = svc.createProfile("Doomed", "https://d.example.com",
                                "sk-ant-doomed-0006", "m");
    DOCTEST_REQUIRE(ok.isOk());
    auto okKey = svc.loadApiKey(ok.value().id);
    DOCTEST_REQUIRE(okKey.isOk());
    DOCTEST_CHECK_EQ(okKey.value(), std::string("sk-ant-doomed-0006"));
    return true;
})

REGISTER_TEST(claude_service_delete_profile,
              "claude_service: deleteProfile 清 SQLite 行 + 凭据三列", {
    test_support::TestDb tdb(kDbPrefix, "delete");
    module::claude::ClaudeService svc(tdb.handle());

    auto created = svc.createProfile("ToDelete", "https://del.example.com",
                                     "sk-ant-del-3333", "claude-haiku-4-5");
    DOCTEST_REQUIRE(created.isOk());
    const int64_t id = created.value().id;

    DOCTEST_REQUIRE(svc.deleteProfile(id).isOk());

    auto got = svc.getProfile(id);
    DOCTEST_CHECK(got.isFail());

    // 再删一次 → ProfileNotFound
    auto again = svc.deleteProfile(id);
    DOCTEST_CHECK(again.isFail());

    return true;
})

// deleteProfile 只清 DB 凭据列 + 删行。「凭据清理失败时中止 deleteProfile、行保留可重试」这条安全属性由
// TwoPhaseKeyWrite 在 DB 层结构性保证（profile_repository.cpp：先清三列、失败即 return，行不动）。



REGISTER_TEST(claude_service_create_validation,
              "claude_service: createProfile 校验重名 + 空字段", {
    test_support::TestDb tdb(kDbPrefix, "validate");
    module::claude::ClaudeService svc(tdb.handle());

    auto e1 = svc.createProfile("", "https://x.example.com", "sk-x", "m");
    DOCTEST_CHECK(e1.isFail());
    DOCTEST_CHECK(e1.errorCode() == core::ErrorCode::ValidationError);

    auto e2 = svc.createProfile("N", "", "sk-x", "m");
    DOCTEST_CHECK(e2.isFail());
    DOCTEST_CHECK(e2.errorCode() == core::ErrorCode::ValidationError);

    auto e3 = svc.createProfile("N", "https://x.example.com", "", "m");
    DOCTEST_CHECK(e3.isFail());
    DOCTEST_CHECK(e3.errorCode() == core::ErrorCode::InvalidApiKey);

    auto ok1 = svc.createProfile("DupName", "https://x.example.com",
                                 "sk-ant-ddd-4444", "m");
    DOCTEST_REQUIRE(ok1.isOk());

    // 重名 → ProfileAlreadyExists（claude_profiles.name UNIQUE）
    auto dup = svc.createProfile("DupName", "https://y.example.com",
                                 "sk-ant-eee-5555", "m");
    DOCTEST_CHECK(dup.isFail());
    DOCTEST_CHECK(dup.errorCode() == core::ErrorCode::ProfileAlreadyExists);

    return true;
})

REGISTER_TEST(claude_service_test_connection,
              "claude_service: testConnection 发 POST /v1/messages（1-token ping）", {
    platform::http::Server upstream("127.0.0.1", 0);
    int hitCount = 0;
    std::string lastPath;
    std::string lastApiKey;
    upstream.route("POST", "/v1/messages",
                   [&](const platform::http::RequestCtx& ctx,
                       platform::http::ResponseWriter& w) {
                       ++hitCount;
                       lastPath = ctx.path;
                       auto it = ctx.headers.find("x-api-key");
                       if (it != ctx.headers.end()) lastApiKey = it->second;
                       w.setStatus(200);
                       w.setHeader("Content-Type", "application/json");
                       w.write(R"({"data":[{"id":"claude-sonnet-4-5"}]})");
                       w.end();
                   });
    DOCTEST_REQUIRE(upstream.start());
    const int port = upstream.actualPort();

    test_support::TestDb tdb(kDbPrefix, "testconn");
    module::claude::ClaudeService svc(tdb.handle());

    const std::string baseUrl = "http://127.0.0.1:" + std::to_string(port);
    auto created = svc.createProfile("Conn", baseUrl,
                                     "sk-ant-conn-6666", "claude-sonnet-4-5");
    DOCTEST_REQUIRE(created.isOk());

    // bind 后端口即可用，这里只是给 accept 循环一点余量
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    auto resp = svc.testConnection(created.value());
    DOCTEST_REQUIRE(resp.isOk());
    DOCTEST_CHECK_EQ(resp.value().statusCode, 200);
    DOCTEST_CHECK(resp.value().body.find("claude-sonnet-4-5") != std::string::npos);
    DOCTEST_CHECK_EQ(hitCount, 1);
    DOCTEST_CHECK_EQ(lastPath, std::string("/v1/messages"));
    // 上游收到的 x-api-key 是凭据列里的明文
    DOCTEST_CHECK_EQ(lastApiKey, std::string("sk-ant-conn-6666"));

    // 上游返回 401 也算 Ok：testConnection 只探测连通性，状态码原样带回给 UI 显示
    upstream.stop();
    platform::http::Server upstream401("127.0.0.1", 0);
    upstream401.route("POST", "/v1/messages",
                      [](const platform::http::RequestCtx&,
                         platform::http::ResponseWriter& w) {
                          w.setStatus(401);
                          w.setHeader("Content-Type", "application/json");
                          w.write(R"({"error":{"type":"authentication_error"}})");
                          w.end();
                      });
    DOCTEST_REQUIRE(upstream401.start());

    module::claude::Profile p401 = created.value();
    p401.baseUrl = "http://127.0.0.1:" + std::to_string(upstream401.actualPort());
    auto resp401 = svc.testConnection(p401);
    DOCTEST_REQUIRE(resp401.isOk());
    DOCTEST_CHECK_EQ(resp401.value().statusCode, 401);
    upstream401.stop();

    return true;
})

// bug#544：ANTHROPIC_BASE_URL 自带 /v1（OpenCode Go 这类配置）时探测不得拼出
// /v1/v1/messages——上游真收到的是 404，会把好配置误报成不通。
REGISTER_TEST(claude_service_probe_base_url_with_v1,
              "claude_service: testConnection 的 base 自带 /v1 时不重复拼 /v1/v1/messages", {
    platform::http::Server upstream("127.0.0.1", 0);
    std::string lastPath;
    upstream.route("POST", ".*",
                   [&](const platform::http::RequestCtx& ctx,
                       platform::http::ResponseWriter& w) {
                       lastPath = ctx.path;
                       w.setStatus(200);
                       w.setHeader("Content-Type", "application/json");
                       w.write(R"({"id":"probe-v1"})");
                       w.end();
                   });
    DOCTEST_REQUIRE(upstream.start());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    test_support::TestDb tdb(kDbPrefix, "conn_v1base");
    module::claude::ClaudeService svc(tdb.handle());
    auto created = svc.createProfile(
        "V1Base", "http://127.0.0.1:" + std::to_string(upstream.actualPort()) + "/v1",
        "sk-ant-probe-v1-0001", "claude-sonnet-4-5");
    DOCTEST_REQUIRE(created.isOk());

    auto resp = svc.testConnection(created.value());
    DOCTEST_REQUIRE(resp.isOk());
    DOCTEST_CHECK_EQ(lastPath, std::string("/v1/messages"));

    upstream.stop();
    return true;
})

// bug212 回归：联通测试 400 根因——model/models_config 里的 [1M] 是 DevDesk 本地
// 上下文标记，bailian 系网关带标记回 400 InvalidParameter（实测「The model `null`
// does not exist」），剥掉即 200。探测体必须与真实转发同源剥标记。
REGISTER_TEST(claude_service_probe_strips_one_m_marker,
              "claude_service: testConnection 探测体剥模型名 [1M] 本地标记（bug212）", {
    platform::http::Server upstream("127.0.0.1", 0);
    std::string lastBody;
    upstream.route("POST", "/v1/messages",
                   [&](const platform::http::RequestCtx& ctx,
                       platform::http::ResponseWriter& w) {
                       lastBody = ctx.body;
                       w.setStatus(200);
                       w.setHeader("Content-Type", "application/json");
                       w.write(R"({"id":"probe-1m"})");
                       w.end();
                   });
    DOCTEST_REQUIRE(upstream.start());
    const int port = upstream.actualPort();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    test_support::TestDb tdb(kDbPrefix, "conn_1m");
    module::claude::ClaudeService svc(tdb.handle());

    // 模型名带本地 [1M] 标记（真实库 id=1 profile 同形态：bailian/glm-5.2[1M]）
    auto created = svc.createProfile(
        "BailianProbe", "http://127.0.0.1:" + std::to_string(port),
        "sk-ant-probe-1m-0001", "bailian/glm-5.2[1M]");
    DOCTEST_REQUIRE(created.isOk());

    auto resp = svc.testConnection(created.value());
    DOCTEST_REQUIRE(resp.isOk());
    DOCTEST_CHECK_EQ(resp.value().statusCode, 200);

    // 上游收到的探测体：model 无 [1M]，基础名与 1-token ping 形态保留
    DOCTEST_CHECK_EQ(lastBody.find("[1M]"), std::string::npos);
    DOCTEST_CHECK_NE(lastBody.find("bailian/glm-5.2"), std::string::npos);
    DOCTEST_CHECK_NE(lastBody.find("\"max_tokens\":1"), std::string::npos);

    upstream.stop();
    return true;
})

// 探测请求必须走 UpstreamDialect，不能自己拼 x-api-key / anthropic-version：
// 对要求 x-opencode-session、且 Cloudflare 按 UA 拦截的网关（opencode.ai/zen）自拼会误报失败，而真实转发是通的。
REGISTER_TEST(claude_service_test_connection_uses_dialect,
              "claude_service: testConnection 经上游方言（UA/鉴权/opencode 会话头）", {
    platform::http::Server upstream("127.0.0.1", 0);
    HeaderMap seen;
    int hitCount = 0;
    upstream.route("POST", ".*",
                   [&](const platform::http::RequestCtx& ctx,
                       platform::http::ResponseWriter& w) {
                       ++hitCount;
                       seen = ctx.headers;
                       w.setStatus(200);
                       w.setHeader("Content-Type", "application/json");
                       w.write(R"({"data":[{"id":"claude-sonnet-4-5"}]})");
                       w.end();
                   });
    DOCTEST_REQUIRE(upstream.start());
    const int port = upstream.actualPort();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    test_support::TestDb tdb(kDbPrefix, "conn_dialect");
    module::claude::ClaudeService svc(tdb.handle());

    // (1) 默认方言（loopback host）：统一 UA + 鉴权头由方言层注入
    const std::string loopbackUrl = "http://127.0.0.1:" + std::to_string(port);
    auto created = svc.createProfile("ConnDialect", loopbackUrl,
                                     "sk-ant-conn-dialect-9999", "m");
    DOCTEST_REQUIRE(created.isOk());

    auto resp = svc.testConnection(created.value());
    DOCTEST_REQUIRE(resp.isOk());
    DOCTEST_CHECK_EQ(resp.value().statusCode, 200);
    DOCTEST_CHECK_EQ(hitCount, 1);
    // 统一 UA：opencode.ai 前置 Cloudflare 按 UA 指纹拦截，客户端签名不能泄漏
    DOCTEST_CHECK_EQ(headerCI(seen, "user-agent"),
                     std::string(module::claude::kProxyUserAgent));
    DOCTEST_CHECK_EQ(countCI(seen, "user-agent"), 1);
    // 鉴权经方言层双发：x-api-key + Authorization: Bearer
    DOCTEST_CHECK_EQ(headerCI(seen, "x-api-key"),
                     std::string("sk-ant-conn-dialect-9999"));
    DOCTEST_CHECK_EQ(headerCI(seen, "authorization"),
                     std::string("Bearer sk-ant-conn-dialect-9999"));
    DOCTEST_CHECK_EQ(countCI(seen, "authorization"), 1);
    DOCTEST_CHECK_EQ(headerCI(seen, "anthropic-version"),
                     std::string("2023-06-01"));
    // 非 opencode host：不注入会话头
    DOCTEST_CHECK_EQ(countCI(seen, "x-opencode-session"), 0);

    // (2) opencode 方言：会话头注入（host 命中 opencode.ai → opencodeZen）
    // 借 http_proxy 把 curl 指到本地 mock：走代理时请求行是绝对 URI，域名不被解析，请求不出本机
    ScopedProxyEnv proxyEnv("http://127.0.0.1:" + std::to_string(port));
    module::claude::Profile p = created.value();
    p.baseUrl = "http://opencode.ai/zen/go";
    seen.clear();
    auto resp2 = svc.testConnection(p);
    DOCTEST_REQUIRE(resp2.isOk());
    DOCTEST_CHECK_EQ(resp2.value().statusCode, 200);
    DOCTEST_CHECK_EQ(hitCount, 2);
    DOCTEST_CHECK_EQ(headerCI(seen, "x-opencode-session"),
                     module::claude::claudeUpstreamSessionId());
    DOCTEST_CHECK_EQ(countCI(seen, "x-opencode-session"), 1);
    DOCTEST_CHECK_EQ(headerCI(seen, "user-agent"),
                     std::string(module::claude::kProxyUserAgent));
    DOCTEST_CHECK_EQ(headerCI(seen, "x-api-key"),
                     std::string("sk-ant-conn-dialect-9999"));

    upstream.stop();
    return true;
})

REGISTER_TEST(claude_service_test_connection_unreachable,
              "claude_service: testConnection 上游不可达返回失败", {
    test_support::TestDb tdb(kDbPrefix, "connfail");
    module::claude::ClaudeService svc(tdb.handle());

    auto created = svc.createProfile("Bad", "http://127.0.0.1:1",
                                     "sk-ant-bad-7777", "m");
    DOCTEST_REQUIRE(created.isOk());

    auto resp = svc.testConnection(created.value());
    DOCTEST_CHECK(resp.isFail());
    DOCTEST_CHECK(resp.errorCode() == core::ErrorCode::NetworkUnreachable);

    return true;
})

REGISTER_TEST(claude_proxy_event_slot,
              "claude_service: 代理事件槽 take-once/覆盖/过期语义", {
    test_support::TestDb tdb(kDbPrefix, "proxy_event");
    module::claude::ClaudeService svc(tdb.handle());

    // 初始无事件
    DOCTEST_CHECK(!svc.takeProxyEvent().has_value());

    // record 后 take 拿到同一码；再 take 已被消费（读走即清）
    svc.recordProxyEvent(200);
    const auto first = svc.takeProxyEvent();
    DOCTEST_REQUIRE(first.has_value());
    DOCTEST_CHECK_EQ(*first, 200);
    DOCTEST_CHECK(!svc.takeProxyEvent().has_value());

    // 单槽覆盖：连续 record 只留最后一条（0 = 上游不可达口径）
    svc.recordProxyEvent(200);
    svc.recordProxyEvent(0);
    const auto second = svc.takeProxyEvent();
    DOCTEST_REQUIRE(second.has_value());
    DOCTEST_CHECK_EQ(*second, 0);
    DOCTEST_CHECK(!svc.takeProxyEvent().has_value());

    // 过期丢弃：显式传 now = 记录时刻 + 窗口 + 1 → nullopt，且事件被消费
    //（不是留在槽里等下一个读取者）
    svc.recordProxyEvent(503);
    const std::time_t staleNow =
        std::time(nullptr) + module::claude::ClaudeService::kProxyEventFreshSec + 1;
    DOCTEST_CHECK(!svc.takeProxyEvent(staleNow).has_value());
    DOCTEST_CHECK(!svc.takeProxyEvent().has_value());

    // 新鲜事件正常取；显式传当前时刻等价默认参
    svc.recordProxyEvent(429);
    const auto fresh = svc.takeProxyEvent(std::time(nullptr));
    DOCTEST_REQUIRE(fresh.has_value());
    DOCTEST_CHECK_EQ(*fresh, 429);

    // 时钟回摆（now < 记录时刻）按未过期处理：宁可多弹不误吞
    svc.recordProxyEvent(500);
    const auto rolledBack = svc.takeProxyEvent(std::time(nullptr) - 3600);
    DOCTEST_REQUIRE(rolledBack.has_value());
    DOCTEST_CHECK_EQ(*rolledBack, 500);
    return true;
})

// queryCalls：search 按 path/method 模糊匹配（LIKE 通配符已转义）、statusClass 分桶、limit/offset 翻页。

REGISTER_TEST(claude_service_proxy_lifecycle,
              "claude_service: startProxy / stopProxy 生命周期", {
    test_support::TestDb tdb(kDbPrefix, "proxy");
    module::claude::ClaudeService svc(tdb.handle());

    DOCTEST_CHECK_FALSE(svc.isProxyRunning());
    DOCTEST_CHECK_EQ(svc.proxyPort(), 0);

    // port=0 → OS 分配
    auto started = svc.startProxy("127.0.0.1", 0);
    DOCTEST_REQUIRE(started.isOk());
    const int port = started.value();
    DOCTEST_CHECK(port > 0);
    DOCTEST_CHECK(svc.isProxyRunning());
    DOCTEST_CHECK_EQ(svc.proxyPort(), port);

    // 重复启动 → AlreadyExists
    auto again = svc.startProxy("127.0.0.1", 0);
    DOCTEST_CHECK(again.isFail());
    DOCTEST_CHECK(again.errorCode() == core::ErrorCode::AlreadyExists);

    svc.stopProxy();
    DOCTEST_CHECK_FALSE(svc.isProxyRunning());
    DOCTEST_CHECK_EQ(svc.proxyPort(), 0);

    auto restarted = svc.startProxy("127.0.0.1", 0);
    DOCTEST_REQUIRE(restarted.isOk());
    DOCTEST_CHECK(restarted.value() > 0);
    DOCTEST_CHECK(svc.isProxyRunning());

    svc.stopProxy();
    DOCTEST_CHECK_FALSE(svc.isProxyRunning());
    return true;
})

// 02-proxy-host-validation：代理启动即启用 Host 白名单（白名单由实际 bind 地址
// 推导，不写死）——伪造 Host 的请求 403 在路由前被拦，合法回环 Host 照常进代理
// 路由（这里无激活 profile，走业务错而非 403）。
REGISTER_TEST(claude_service_proxy_host_whitelist,
              "claude_service: 代理启动即启用 Host 白名单（host-allowlist，bind 推导，伪造 403）", {
    test_support::TestDb tdb(kDbPrefix, "hostwl");
    module::claude::ClaudeService svc(tdb.handle());

    auto started = svc.startProxy("127.0.0.1", 0);
    DOCTEST_REQUIRE(started.isOk());
    const int port = started.value();
    const std::string url =
        "http://127.0.0.1:" + std::to_string(port) + "/v1/messages";

    // 伪造 Host → 403（应用层 Host 校验，与连接目标无关）
    platform::http::Request forged;
    forged.method = "GET";
    forged.url = url;
    forged.headers["Host"] = "evil.com";
    forged.timeoutMs = 5000;
    auto fr = platform::http::send(forged);
    DOCTEST_REQUIRE(fr.isOk());
    DOCTEST_CHECK_EQ(fr.value().statusCode, 403);

    // 合法 Host（URL 派生的 127.0.0.1:port）→ 不是 403：进代理路由后按无激活
    // profile 回业务错（4xx/5xx），证明放行且路由正常
    platform::http::Request legit;
    legit.method = "GET";
    legit.url = url;
    legit.timeoutMs = 5000;
    auto lr = platform::http::send(legit);
    DOCTEST_REQUIRE(lr.isOk());
    DOCTEST_CHECK(lr.value().statusCode != 403);

    svc.stopProxy();
    return true;
})

// 反向同步：全部经临时 settings_sync::Paths 注入，绝不碰真实 ~/.claude。
REGISTER_TEST(claude_reverse_capture_on_switch,
              "claude_service: 反向同步① 切 profile 前捕获 settings.json", {
    using namespace module::claude;
    test_support::TestDb tdb(kDbPrefix, "revcap");
    test_support::TempDir d("revcap", kRevTempDirPrefix);
    auto paths = makeSyncPaths(d, tdb.handle());

    ClaudeService svc(tdb.handle());
    svc.setSettingsSyncPaths(paths);

    auto a = svc.createProfile("源A", "https://old.example.com",
                               "sk-old-key-0123456789abcdef", "");
    DOCTEST_REQUIRE(a.isOk());
    Profile pa = a.value();
    pa.modelsConfigJson =
        R"({"default": {"model": "old-default"},)"
        R"("sonnet": {"model": "old-sonnet"},)"
        R"("haiku": {"model": "old-haiku"}})";
    pa.extraEnvJson = R"({"OLD_KEY": "old"})";
    DOCTEST_REQUIRE(svc.updateProfile(pa).isOk());
    // 无前置激活 profile → setActiveProfile 不读 settings.json
    DOCTEST_REQUIRE(svc.setActiveProfile(pa.id).isOk());

    auto b = svc.createProfile("目标B", "https://b.example.com",
                               "sk-b-key-0123456789abcdef", "");
    DOCTEST_REQUIRE(b.isOk());

    // Claude Code / cc-switch 侧改过的真实上游值
    d.write(paths.settingsFile, R"({"env": {
        "ANTHROPIC_BASE_URL": "https://new.example.com/",
        "ANTHROPIC_AUTH_TOKEN": "sk-new-upstream-9876543210",
        "ANTHROPIC_MODEL": "new-default",
        "ANTHROPIC_DEFAULT_SONNET_MODEL": "new-sonnet",
        "ANTHROPIC_DEFAULT_SONNET_MODEL_NAME": "Sonnet 显示名",
        "MY_EXTRA": "extra-value"
    }})");

    DOCTEST_REQUIRE(svc.setActiveProfile(b.value().id).isOk());

    auto gotA = svc.getProfile(pa.id);
    DOCTEST_REQUIRE(gotA.isOk());
    // base_url：尾斜杠清洗后覆盖
    DOCTEST_CHECK_EQ(gotA.value().baseUrl,
                     std::string("https://new.example.com"));
    // 上游 token 经 updateProfile.apiKeyPlain 落到凭据列
    auto keyA = svc.loadApiKey(pa.id);
    DOCTEST_REQUIRE(keyA.isOk());
    DOCTEST_CHECK_EQ(keyA.value(), std::string("sk-new-upstream-9876543210"));
    // 槽位 model + 显示名
    auto mc = parseModelsConfig(gotA.value().modelsConfigJson);
    DOCTEST_REQUIRE(mc.isOk());
    DOCTEST_CHECK_EQ(mc.value().def.model, std::string("new-default"));
    DOCTEST_CHECK_EQ(mc.value().sonnet.model, std::string("new-sonnet"));
    DOCTEST_CHECK_EQ(mc.value().sonnet.name, std::string("Sonnet 显示名"));
    // 缺席的非守卫槽位（haiku）被清空
    DOCTEST_CHECK(mc.value().haiku.model.empty());
    DOCTEST_CHECK_EQ(gotA.value().model, std::string("new-default"));
    // extra_env：出现覆盖 + 缺席删除（OLD_KEY 消失）
    auto ee = parseExtraEnv(gotA.value().extraEnvJson);
    DOCTEST_REQUIRE(ee.isOk());
    DOCTEST_CHECK_EQ(ee.value().at("MY_EXTRA"), std::string("extra-value"));
    DOCTEST_CHECK(ee.value().find("OLD_KEY") == ee.value().end());
    // 目标 profile 正常激活且未被误写；源 profile 取消激活
    auto gotB = svc.getProfile(b.value().id);
    DOCTEST_REQUIRE(gotB.isOk());
    DOCTEST_CHECK(gotB.value().isActive);
    DOCTEST_CHECK_EQ(gotB.value().baseUrl, std::string("https://b.example.com"));
    DOCTEST_CHECK(!gotA.value().isActive);

    return true;
})

// 守卫键不写也不清：loopback BASE_URL 联动 token / 占位 PROXY_MANAGED / 值为空串，三形态。
// 反重构：每形态同批那个 MY_EXTRA 不能省——它保证确实发生了一次写库；没有它整次 no-op，
// 「没被覆盖」会白白通过（真正的回归会被它掩盖）。
// 反重构：a/b 交替激活的两次 setActiveProfile 不能合并成一次——捕获对象是「切换前那个激活 profile」，
// 只切一次的话被捕获的不是 a，下面全部断言指向错行、恒真通过。
REGISTER_TEST(claude_reverse_guard_keys_not_touched,
              "claude_service: 反向同步② 守卫键不写也不清", {
    using namespace module::claude;
    test_support::TestDb tdb(kDbPrefix, "revguard");
    test_support::TempDir d("revguard", kRevTempDirPrefix);
    auto paths = makeSyncPaths(d, tdb.handle());

    ClaudeService svc(tdb.handle());
    svc.setSettingsSyncPaths(paths);

    auto a = svc.createProfile("守卫A", "https://old.example.com",
                               "sk-old-key-0123456789abcdef", "");
    DOCTEST_REQUIRE(a.isOk());
    DOCTEST_REQUIRE(svc.setActiveProfile(a.value().id).isOk());
    auto b = svc.createProfile("旁观B", "https://b.example.com",
                               "sk-b-key-0123456789abcdef", "");
    DOCTEST_REQUIRE(b.isOk());

    // loopback BASE_URL + 非占位 token（本机 cc-switch 形态）
    d.write(paths.settingsFile, R"({"env": {
        "ANTHROPIC_BASE_URL": "http://127.0.0.1:15721",
        "ANTHROPIC_AUTH_TOKEN": "local-cc-switch-token",
        "MY_EXTRA": "extra-v1"
    }})");
    DOCTEST_REQUIRE(svc.setActiveProfile(b.value().id).isOk());
    {
        auto g = svc.getProfile(a.value().id);
        DOCTEST_REQUIRE(g.isOk());
        DOCTEST_CHECK_EQ(g.value().baseUrl,
                         std::string("https://old.example.com"));
        auto k = svc.loadApiKey(a.value().id);
        DOCTEST_REQUIRE(k.isOk());
        DOCTEST_CHECK_EQ(k.value(),
                         std::string("sk-old-key-0123456789abcdef"));
        auto ee = parseExtraEnv(g.value().extraEnvJson);
        DOCTEST_REQUIRE(ee.isOk());
        DOCTEST_CHECK_EQ(ee.value().at("MY_EXTRA"), std::string("extra-v1"));
    }

    // 占位 token PROXY_MANAGED
    d.write(paths.settingsFile, R"({"env": {
        "ANTHROPIC_BASE_URL": "https://old.example.com",
        "ANTHROPIC_AUTH_TOKEN": "PROXY_MANAGED",
        "MY_EXTRA": "extra-v2"
    }})");
    DOCTEST_REQUIRE(svc.setActiveProfile(a.value().id).isOk());
    DOCTEST_REQUIRE(svc.setActiveProfile(b.value().id).isOk());
    {
        auto g = svc.getProfile(a.value().id);
        DOCTEST_REQUIRE(g.isOk());
        DOCTEST_CHECK_EQ(g.value().baseUrl,
                         std::string("https://old.example.com"));
        auto k = svc.loadApiKey(a.value().id);
        DOCTEST_REQUIRE(k.isOk());
        DOCTEST_CHECK_EQ(k.value(),
                         std::string("sk-old-key-0123456789abcdef"));
        auto ee = parseExtraEnv(g.value().extraEnvJson);
        DOCTEST_REQUIRE(ee.isOk());
        DOCTEST_CHECK_EQ(ee.value().at("MY_EXTRA"), std::string("extra-v2"));
    }

    // 键存在但值为空串：不拿空串覆盖，也不因空值清空
    d.write(paths.settingsFile, R"({"env": {
        "ANTHROPIC_BASE_URL": "https://old.example.com",
        "ANTHROPIC_AUTH_TOKEN": "",
        "MY_EXTRA": "extra-v3"
    }})");
    DOCTEST_REQUIRE(svc.setActiveProfile(a.value().id).isOk());
    DOCTEST_REQUIRE(svc.setActiveProfile(b.value().id).isOk());
    {
        auto g = svc.getProfile(a.value().id);
        DOCTEST_REQUIRE(g.isOk());
        DOCTEST_CHECK_EQ(g.value().baseUrl,
                         std::string("https://old.example.com"));
        auto k = svc.loadApiKey(a.value().id);
        DOCTEST_REQUIRE(k.isOk());
        DOCTEST_CHECK_EQ(k.value(),
                         std::string("sk-old-key-0123456789abcdef"));
        auto ee = parseExtraEnv(g.value().extraEnvJson);
        DOCTEST_REQUIRE(ee.isOk());
        DOCTEST_CHECK_EQ(ee.value().at("MY_EXTRA"), std::string("extra-v3"));
    }

    return true;
})

REGISTER_TEST(claude_reverse_absent_clears,
              "claude_service: 反向同步③ 缺席即清空", {
    using namespace module::claude;
    test_support::TestDb tdb(kDbPrefix, "revclear");
    test_support::TempDir d("revclear", kRevTempDirPrefix);
    auto paths = makeSyncPaths(d, tdb.handle());

    ClaudeService svc(tdb.handle());
    svc.setSettingsSyncPaths(paths);

    auto a = svc.createProfile("清空A", "https://old.example.com",
                               "sk-old-key-0123456789abcdef", "");
    DOCTEST_REQUIRE(a.isOk());
    Profile pa = a.value();
    pa.modelsConfigJson =
        R"({"default": {"model": "old-default"},)"
        R"("sonnet": {"model": "old-sonnet"}})";
    pa.extraEnvJson = R"({"OLD_KEY": "old"})";
    DOCTEST_REQUIRE(svc.updateProfile(pa).isOk());
    DOCTEST_REQUIRE(svc.setActiveProfile(pa.id).isOk());
    auto b = svc.createProfile("目标B", "https://b.example.com",
                               "sk-b-key-0123456789abcdef", "");
    DOCTEST_REQUIRE(b.isOk());

    // 只有 default 槽位 + 一个新 extra 键 → 其余托管字段全清
    d.write(paths.settingsFile,
            R"({"env": {"ANTHROPIC_MODEL": "only-default", "NEW_KEY": "n"}})");
    DOCTEST_REQUIRE(svc.setActiveProfile(b.value().id).isOk());

    auto g = svc.getProfile(a.value().id);
    DOCTEST_REQUIRE(g.isOk());
    DOCTEST_CHECK(g.value().baseUrl.empty());          // 缺席 → 清空
    DOCTEST_CHECK(g.value().apiKeyHint.empty());       // 三列一并清空
    DOCTEST_CHECK(g.value().apiKeyCheck.empty());
    auto k = svc.loadApiKey(a.value().id);             // 凭据列已清
    DOCTEST_CHECK(k.isFail());
    DOCTEST_CHECK(k.errorCode() == core::ErrorCode::NotFound);
    DOCTEST_CHECK_EQ(g.value().model, std::string("only-default"));
    auto mc = parseModelsConfig(g.value().modelsConfigJson);
    DOCTEST_REQUIRE(mc.isOk());
    DOCTEST_CHECK_EQ(mc.value().def.model, std::string("only-default"));
    DOCTEST_CHECK(mc.value().sonnet.model.empty());
    // extra_env 键集合完全由 settings.json 决定
    auto ee = parseExtraEnv(g.value().extraEnvJson);
    DOCTEST_REQUIRE(ee.isOk());
    DOCTEST_CHECK_EQ(static_cast<int>(ee.value().size()), 1);
    DOCTEST_CHECK_EQ(ee.value().at("NEW_KEY"), std::string("n"));

    return true;
})

REGISTER_TEST(claude_reverse_broken_json_aborts,
              "claude_service: 反向同步④ 坏 JSON 中止切换且 profile 一字未改", {
    using namespace module::claude;
    test_support::TestDb tdb(kDbPrefix, "revbad");
    test_support::TempDir d("revbad", kRevTempDirPrefix);
    auto paths = makeSyncPaths(d, tdb.handle());

    ClaudeService svc(tdb.handle());
    svc.setSettingsSyncPaths(paths);

    auto a = svc.createProfile("坏JSON-A", "https://old.example.com",
                               "sk-old-key-0123456789abcdef", "");
    DOCTEST_REQUIRE(a.isOk());
    Profile pa = a.value();
    pa.modelsConfigJson = R"({"default": {"model": "old-default"}})";
    pa.extraEnvJson = R"({"OLD_KEY": "old"})";
    DOCTEST_REQUIRE(svc.updateProfile(pa).isOk());
    DOCTEST_REQUIRE(svc.setActiveProfile(pa.id).isOk());
    auto b = svc.createProfile("坏JSON-B", "https://b.example.com",
                               "sk-b-key-0123456789abcdef", "");
    DOCTEST_REQUIRE(b.isOk());

    const auto abortsAndKeepsA = [&](const char* what) -> bool {
        auto r = svc.setActiveProfile(b.value().id);
        if (r.isOk()) {
            std::cerr << "FAIL: " << what << " 未中止切换" << std::endl;
            return false;
        }
        auto act = svc.getActiveProfile();
        if (act.isFail() || act.value().id != pa.id) {
            std::cerr << "FAIL: " << what << " 后 is_active 变了" << std::endl;
            return false;
        }
        return true;
    };

    // 非法 JSON → fail，is_active 仍是 a、a 的字段一字未改
    d.write(paths.settingsFile, R"({"env": {"ANTHROPIC_MODEL": )");
    DOCTEST_CHECK(abortsAndKeepsA("坏 JSON"));
    {
        auto g = svc.getProfile(pa.id);
        DOCTEST_REQUIRE(g.isOk());
        DOCTEST_CHECK_EQ(g.value().baseUrl,
                         std::string("https://old.example.com"));
        DOCTEST_CHECK_EQ(g.value().modelsConfigJson, pa.modelsConfigJson);
        DOCTEST_CHECK_EQ(g.value().extraEnvJson, pa.extraEnvJson);
        auto k = svc.loadApiKey(pa.id);
        DOCTEST_REQUIRE(k.isOk());
        DOCTEST_CHECK_EQ(k.value(),
                         std::string("sk-old-key-0123456789abcdef"));
    }

    // env 非对象 → 同款中止
    d.write(paths.settingsFile, R"({"env": "not-an-object"})");
    DOCTEST_CHECK(abortsAndKeepsA("env 非对象"));
    {
        auto g = svc.getProfile(pa.id);
        DOCTEST_REQUIRE(g.isOk());
        DOCTEST_CHECK_EQ(g.value().baseUrl,
                         std::string("https://old.example.com"));
        auto k = svc.loadApiKey(pa.id);
        DOCTEST_REQUIRE(k.isOk());
        DOCTEST_CHECK_EQ(k.value(),
                         std::string("sk-old-key-0123456789abcdef"));
    }

    return true;
})

REGISTER_TEST(claude_reverse_missing_or_empty_noop,
              "claude_service: 反向同步⑤ 缺失或空文件 no-op 且照常切换", {
    using namespace module::claude;
    test_support::TestDb tdb(kDbPrefix, "revnoop");
    test_support::TempDir d("revnoop", kRevTempDirPrefix);
    auto paths = makeSyncPaths(d, tdb.handle());

    ClaudeService svc(tdb.handle());
    svc.setSettingsSyncPaths(paths);

    auto a = svc.createProfile("空-A", "https://old.example.com",
                               "sk-old-key-0123456789abcdef", "");
    DOCTEST_REQUIRE(a.isOk());
    Profile pa = a.value();
    pa.extraEnvJson = R"({"OLD_KEY": "old"})";
    DOCTEST_REQUIRE(svc.updateProfile(pa).isOk());
    DOCTEST_REQUIRE(svc.setActiveProfile(pa.id).isOk());
    auto b = svc.createProfile("空-B", "https://b.example.com",
                               "sk-b-key-0123456789abcdef", "");
    DOCTEST_REQUIRE(b.isOk());

    // 文件不存在：no-op 成功 + 照常切换 + a 一字未改
    {
        DOCTEST_REQUIRE(svc.setActiveProfile(b.value().id).isOk());
        auto act = svc.getActiveProfile();
        DOCTEST_REQUIRE(act.isOk());
        DOCTEST_CHECK_EQ(act.value().id, b.value().id);
        auto g = svc.getProfile(pa.id);
        DOCTEST_REQUIRE(g.isOk());
        DOCTEST_CHECK_EQ(g.value().baseUrl,
                         std::string("https://old.example.com"));
        DOCTEST_CHECK_EQ(g.value().extraEnvJson, pa.extraEnvJson);
        auto k = svc.loadApiKey(pa.id);
        DOCTEST_REQUIRE(k.isOk());
        DOCTEST_CHECK_EQ(k.value(),
                         std::string("sk-old-key-0123456789abcdef"));
    }

    // 0 字节空文件按「视为不存在」处理
    d.write(paths.settingsFile, "");
    DOCTEST_REQUIRE(svc.setActiveProfile(a.value().id).isOk());
    DOCTEST_REQUIRE(svc.setActiveProfile(b.value().id).isOk());
    {
        auto g = svc.getProfile(pa.id);
        DOCTEST_REQUIRE(g.isOk());
        DOCTEST_CHECK_EQ(g.value().baseUrl,
                         std::string("https://old.example.com"));
        auto k = svc.loadApiKey(pa.id);
        DOCTEST_REQUIRE(k.isOk());
        DOCTEST_CHECK_EQ(k.value(),
                         std::string("sk-old-key-0123456789abcdef"));
        auto ee = parseExtraEnv(g.value().extraEnvJson);
        DOCTEST_REQUIRE(ee.isOk());
        DOCTEST_CHECK_EQ(ee.value().at("OLD_KEY"), std::string("old"));
    }

    // 解析成功但无 env 键 → 同为 no-op
    d.write(paths.settingsFile, R"({"permissions": {"allow": ["Bash"]}})");
    DOCTEST_REQUIRE(svc.setActiveProfile(a.value().id).isOk());
    DOCTEST_REQUIRE(svc.setActiveProfile(b.value().id).isOk());
    {
        auto g = svc.getProfile(pa.id);
        DOCTEST_REQUIRE(g.isOk());
        DOCTEST_CHECK_EQ(g.value().baseUrl,
                         std::string("https://old.example.com"));
        auto k = svc.loadApiKey(pa.id);
        DOCTEST_REQUIRE(k.isOk());
        DOCTEST_CHECK_EQ(k.value(),
                         std::string("sk-old-key-0123456789abcdef"));
    }

    return true;
})

REGISTER_TEST(claude_reverse_no_active_skips,
              "claude_service: 反向同步⑥ 无激活 profile 时不读文件", {
    using namespace module::claude;
    test_support::TestDb tdb(kDbPrefix, "revnoact");
    test_support::TempDir d("revnoact", kRevTempDirPrefix);
    auto paths = makeSyncPaths(d, tdb.handle());

    ClaudeService svc(tdb.handle());
    svc.setSettingsSyncPaths(paths);

    // 坏 settings.json 不得挡住首建自动激活（无前置激活 profile → 不读文件）
    d.write(paths.settingsFile, "{ not json at all");
    auto c = svc.createProfile("首建", "https://first.example.com",
                               "sk-first-key-0123456789", "",
                               /*activateIfNoneActive=*/true);
    DOCTEST_REQUIRE(c.isOk());
    DOCTEST_CHECK(c.value().isActive);
    auto act = svc.getActiveProfile();
    DOCTEST_REQUIRE(act.isOk());
    DOCTEST_CHECK_EQ(act.value().id, c.value().id);

    return true;
})

REGISTER_TEST(claude_reverse_no_change_zero_write,
              "claude_service: 反向同步⑦ 无变化零写入 updated_at 不变", {
    using namespace module::claude;
    test_support::TestDb tdb(kDbPrefix, "revsame");
    test_support::TempDir d("revsame", kRevTempDirPrefix);
    auto paths = makeSyncPaths(d, tdb.handle());

    ClaudeService svc(tdb.handle());
    svc.setSettingsSyncPaths(paths);

    const std::string key = "sk-same-key-0123456789abcdef";
    auto a = svc.createProfile("同值A", "https://same.example.com", key, "");
    DOCTEST_REQUIRE(a.isOk());
    Profile pa = a.value();
    ModelsConfig mc;
    mc.def.model = "m-default";
    mc.sonnet.model = "m-sonnet";
    auto mcText = serializeModelsConfig(mc);
    DOCTEST_REQUIRE(mcText.isOk());
    pa.modelsConfigJson = mcText.value();
    pa.extraEnvJson = R"({"SAME_KEY": "same"})";
    DOCTEST_REQUIRE(svc.updateProfile(pa).isOk());
    DOCTEST_REQUIRE(svc.setActiveProfile(pa.id).isOk());

    auto before = svc.getProfile(pa.id);
    DOCTEST_REQUIRE(before.isOk());

    auto b = svc.createProfile("同值B", "https://b.example.com",
                               "sk-b-key-0123456789abcdef", "");
    DOCTEST_REQUIRE(b.isOk());

    // settings.json 与 a 现值逐字段一致 → 不该发生任何写入
    d.write(paths.settingsFile,
            std::string(R"({"env": {)") +
                R"("ANTHROPIC_BASE_URL": "https://same.example.com",)" +
                R"("ANTHROPIC_AUTH_TOKEN": ")" + key + R"(",)" +
                R"("ANTHROPIC_MODEL": "m-default",)" +
                R"("ANTHROPIC_DEFAULT_SONNET_MODEL": "m-sonnet",)" +
                R"("SAME_KEY": "same"}})");

    DOCTEST_REQUIRE(svc.setActiveProfile(b.value().id).isOk());
    auto after = svc.getProfile(pa.id);
    DOCTEST_REQUIRE(after.isOk());
    DOCTEST_CHECK_EQ(after.value().updatedAt, before.value().updatedAt);
    DOCTEST_CHECK_EQ(after.value().baseUrl, before.value().baseUrl);
    DOCTEST_CHECK_EQ(after.value().modelsConfigJson,
                     before.value().modelsConfigJson);
    DOCTEST_CHECK_EQ(after.value().extraEnvJson, before.value().extraEnvJson);
    DOCTEST_CHECK_EQ(after.value().apiKeyCheck, before.value().apiKeyCheck);
    auto k = svc.loadApiKey(pa.id);
    DOCTEST_REQUIRE(k.isOk());
    DOCTEST_CHECK_EQ(k.value(), key);

    return true;
})

REGISTER_TEST(claude_reverse_sidecar_managed_key_skipped,
              "claude_service: 反向同步⑧ sidecar 托管键不被覆盖", {
    using namespace module::claude;
    test_support::TestDb tdb(kDbPrefix, "revside");
    test_support::TempDir d("revside", kRevTempDirPrefix);
    auto paths = makeSyncPaths(d, tdb.handle());

    ClaudeService svc(tdb.handle());
    svc.setSettingsSyncPaths(paths);

    auto a = svc.createProfile("托管A", "https://old.example.com",
                               "sk-old-key-0123456789abcdef", "");
    DOCTEST_REQUIRE(a.isOk());
    Profile pa = a.value();
    ModelsConfig mc;
    mc.def.model = "keep-me";
    auto mcText = serializeModelsConfig(mc);
    DOCTEST_REQUIRE(mcText.isOk());
    pa.modelsConfigJson = mcText.value();
    DOCTEST_REQUIRE(svc.updateProfile(pa).isOk());
    DOCTEST_REQUIRE(svc.setActiveProfile(pa.id).isOk());
    auto b = svc.createProfile("托管B", "https://b.example.com",
                               "sk-b-key-0123456789abcdef", "");
    DOCTEST_REQUIRE(b.isOk());

    // sidecar 声明 ANTHROPIC_MODEL 是托管键。NEW_KEY 不能省：它保证确实写了一次库，
    // 否则整次 no-op 会让「未被覆盖」白白通过。
    test_support::writeRawSecretRow(
        &tdb.handle(), module::claude::settings_sync::kSidecarSecretService,
        module::claude::settings_sync::kSidecarConfigKey,
        R"({"managedKeys": {"ANTHROPIC_MODEL": ""}, "envSnapshot": {}})");
    d.write(paths.settingsFile, R"({"env": {
        "ANTHROPIC_MODEL": "from-settings",
        "NEW_KEY": "n"
    }})");
    DOCTEST_REQUIRE(svc.setActiveProfile(b.value().id).isOk());

    auto g = svc.getProfile(pa.id);
    DOCTEST_REQUIRE(g.isOk());
    auto mc2 = parseModelsConfig(g.value().modelsConfigJson);
    DOCTEST_REQUIRE(mc2.isOk());
    DOCTEST_CHECK_EQ(mc2.value().def.model, std::string("keep-me"));
    DOCTEST_CHECK_EQ(g.value().model, std::string("keep-me"));
    auto ee = parseExtraEnv(g.value().extraEnvJson);
    DOCTEST_REQUIRE(ee.isOk());
    DOCTEST_CHECK_EQ(ee.value().at("NEW_KEY"), std::string("n"));

    return true;
})

REGISTER_TEST(claude_service_auth_field_default_and_roundtrip,
              "claude_service: 认证字段默认 both + getProfile/getActiveProfile 往返", {
    using namespace module::claude;
    test_support::TestDb tdb(kDbPrefix, "authfield_rt");
    ClaudeService svc(tdb.handle());

    // 不传尾参 → 默认 both
    auto d = svc.createProfile("默认", "https://d.example.com",
                               "sk-def-test-0123456789abcdef", "m");
    DOCTEST_REQUIRE(d.isOk());
    DOCTEST_CHECK_EQ(d.value().authField, std::string("both"));
    auto gd = svc.getProfile(d.value().id);
    DOCTEST_REQUIRE(gd.isOk());
    DOCTEST_CHECK_EQ(gd.value().authField, std::string("both"));

    // 显式 bearer：三条 SELECT 都要读到
    auto b = svc.createProfile("Bearer", "https://b.example.com",
                               "sk-bear-test-0123456789abcdef", "m",
                               /*activateIfNoneActive=*/false, "bearer");
    DOCTEST_REQUIRE(b.isOk());
    DOCTEST_CHECK_EQ(b.value().authField, std::string("bearer"));
    auto gb = svc.getProfile(b.value().id);
    DOCTEST_REQUIRE(gb.isOk());
    DOCTEST_CHECK_EQ(gb.value().authField, std::string("bearer"));
    DOCTEST_REQUIRE(svc.setActiveProfile(b.value().id).isOk());
    auto gact = svc.getActiveProfile();
    DOCTEST_REQUIRE(gact.isOk());
    DOCTEST_CHECK_EQ(gact.value().id, b.value().id);
    DOCTEST_CHECK_EQ(gact.value().authField, std::string("bearer"));
    auto all = svc.listProfiles();
    DOCTEST_REQUIRE(all.isOk());
    bool listed = false;
    for (const auto& p : all.value()) {
        if (p.id == b.value().id) {
            listed = true;
            DOCTEST_CHECK_EQ(p.authField, std::string("bearer"));
        }
    }
    DOCTEST_CHECK(listed);

    return true;
})

REGISTER_TEST(claude_service_auth_field_update_both_branches,
              "claude_service: 认证字段 updateProfile 两分支（换 key / 不换 key）", {
    using namespace module::claude;
    test_support::TestDb tdb(kDbPrefix, "authfield_upd");
    ClaudeService svc(tdb.handle());

    auto a = svc.createProfile("双分支", "https://u.example.com",
                               "sk-upd-test-0123456789abcdef", "m");
    DOCTEST_REQUIRE(a.isOk());

    // 分支一：apiKeyPlain 非空（换 key）
    Profile p1 = a.value();
    p1.apiKeyPlain = "sk-upd-test-newkey-0123456789";
    p1.authField = "api_key";
    DOCTEST_REQUIRE(svc.updateProfile(p1).isOk());
    auto g1 = svc.getProfile(a.value().id);
    DOCTEST_REQUIRE(g1.isOk());
    DOCTEST_CHECK_EQ(g1.value().authField, std::string("api_key"));

    // 反重构：分支二必须走 apiKeyPlain 留空这条。两条 UPDATE 语句是分开写的，只跑换 key 那条覆盖不到它。
    Profile p2 = g1.value();
    p2.authField = "bearer";
    DOCTEST_REQUIRE(svc.updateProfile(p2).isOk());
    auto g2 = svc.getProfile(a.value().id);
    DOCTEST_REQUIRE(g2.isOk());
    DOCTEST_CHECK_EQ(g2.value().authField, std::string("bearer"));

    return true;
})

REGISTER_TEST(claude_service_auth_field_survives_two_stage_update,
              "claude_service: 认证字段经二段补写（models/env）仍保持", {
    using namespace module::claude;
    test_support::TestDb tdb(kDbPrefix, "authfield_two");
    ClaudeService svc(tdb.handle());

    auto c = svc.createProfile("二段", "https://two.example.com",
                               "sk-two-test-0123456789abcdef", "m",
                               /*activateIfNoneActive=*/false, "bearer");
    DOCTEST_REQUIRE(c.isOk());
    // 模拟 UI 新建：以 createProfile 返回值为基，二段补写 models/env。反重构：必须以 createProfile 的返回值
    // 为基（而非重读一遍），否则二段补写用不到 createProfile 装进内存的那份字段，覆盖不回写路径。
    Profile p = c.value();
    p.modelsConfigJson = R"({"default": {"model": "m-def"}})";
    p.extraEnvJson = R"({"EXTRA_A": "1"})";
    DOCTEST_REQUIRE(svc.updateProfile(p).isOk());

    auto g = svc.getProfile(c.value().id);
    DOCTEST_REQUIRE(g.isOk());
    DOCTEST_CHECK_EQ(g.value().authField, std::string("bearer"));
    DOCTEST_CHECK_EQ(g.value().modelsConfigJson, p.modelsConfigJson);

    return true;
})

REGISTER_TEST(claude_service_auth_field_invalid_normalized,
              "claude_service: 认证字段非法值写侧规范化为 both", {
    using namespace module::claude;
    test_support::TestDb tdb(kDbPrefix, "authfield_norm");
    ClaudeService svc(tdb.handle());

    // createProfile 传非法串 → 落库与返回值都是 both
    auto a = svc.createProfile("规范化建", "https://n.example.com",
                               "sk-norm-test-0123456789abcdef", "m",
                               /*activateIfNoneActive=*/false, "X");
    DOCTEST_REQUIRE(a.isOk());
    DOCTEST_CHECK_EQ(a.value().authField, std::string("both"));

    // updateProfile 传非法串（直接构造 Profile）→ 读回 both
    Profile p;
    p.id = a.value().id;
    p.name = "规范化建";
    p.baseUrl = "https://n.example.com";
    p.authField = "X";
    DOCTEST_REQUIRE(svc.updateProfile(p).isOk());
    auto g = svc.getProfile(a.value().id);
    DOCTEST_REQUIRE(g.isOk());
    DOCTEST_CHECK_EQ(g.value().authField, std::string("both"));

    return true;
})

// buildDirectEnv 是纯函数：直连形态下最终落到 --settings 临时文件里的 env 全由它生成。
REGISTER_TEST(claude_build_direct_env_three_state_auth_and_base_url,
              "buildDirectEnv: 认证字段三态密钥键名 + BASE_URL 去尾斜杠 + 空值不写键", {
    // bearer → 只写 ANTHROPIC_AUTH_TOKEN
    {
        auto env = module::claude::buildDirectEnv(
            "https://api.anthropic.com/", "sk-bearer-1", "bearer", "", "");
        DOCTEST_CHECK_EQ(env["ANTHROPIC_BASE_URL"],
                         std::string("https://api.anthropic.com"));  // 去尾斜杠
        DOCTEST_CHECK_EQ(env["ANTHROPIC_AUTH_TOKEN"], std::string("sk-bearer-1"));
        DOCTEST_CHECK(env.find("ANTHROPIC_API_KEY") == env.end());
    }
    // api_key → 只写 ANTHROPIC_API_KEY
    {
        auto env = module::claude::buildDirectEnv(
            "https://gw.example.com", "sk-api-1", "api_key", "", "");
        DOCTEST_CHECK_EQ(env["ANTHROPIC_API_KEY"], std::string("sk-api-1"));
        DOCTEST_CHECK(env.find("ANTHROPIC_AUTH_TOKEN") == env.end());
    }
    // both（默认）与未知值走同一分支：authFieldFromText 对未知值兜底成 both
    {
        auto env = module::claude::buildDirectEnv(
            "https://api.anthropic.com", "sk-both-1", "both", "", "");
        DOCTEST_CHECK_EQ(env["ANTHROPIC_AUTH_TOKEN"], std::string("sk-both-1"));
        DOCTEST_CHECK(env.find("ANTHROPIC_API_KEY") == env.end());
        auto env2 = module::claude::buildDirectEnv(
            "https://x.example.com", "sk-both-2", "什么奇怪的值", "", "");
        DOCTEST_CHECK_EQ(env2["ANTHROPIC_AUTH_TOKEN"], std::string("sk-both-2"));
        DOCTEST_CHECK(env2.find("ANTHROPIC_API_KEY") == env2.end());
    }
    // 空 baseUrl / 空密钥 → 不产生空值键（BASE_URL 空 = Claude Code 回落内置默认上游）
    {
        auto env = module::claude::buildDirectEnv("", "", "both", "", "");
        DOCTEST_CHECK(env.find("ANTHROPIC_BASE_URL") == env.end());
        DOCTEST_CHECK(env.find("ANTHROPIC_AUTH_TOKEN") == env.end());
        DOCTEST_CHECK(env.find("ANTHROPIC_API_KEY") == env.end());
    }
    return true;
})

REGISTER_TEST(claude_build_direct_env_slots_extra_env_and_managed_override,
              "buildDirectEnv: 槽位/extra_env 并入 + 托管键压过 extra_env + 别名归一（片段 env 形参已拆）", {
    const std::string models =
        R"({"default": {"model": "claude-sonnet-4", "name": ""},
            "sonnet": {"model": "claude-sonnet-4-5", "name": "S4.5"},
            "opus": {"model": "", "name": ""}})";
    const std::string extra = R"({
        "ANTHROPIC_BASE_URL": "http://127.0.0.1:8888",
        "ANTHROPIC_AUTH_TOKEN": "PROXY_MANAGED",
        "ANTHROPIC_MODEL": "extra-model",
        "AUTO_COMPACT_ENABLED": "1",
        "MY_VAR": "v"
    })";
    // 反重构：env 写入只走 extra_env 一条链，别再引入额外的配置域
    auto env = module::claude::buildDirectEnv(
        "https://api.anthropic.com/", "sk-real-key", "both",
        models, extra);

    // 托管键压过 extra_env 的同名旧值（BASE_URL 去尾斜杠后取 profile 值）
    DOCTEST_CHECK_EQ(env["ANTHROPIC_BASE_URL"],
                     std::string("https://api.anthropic.com"));
    DOCTEST_CHECK_EQ(env["ANTHROPIC_AUTH_TOKEN"], std::string("sk-real-key"));
    // extra 带进的另一个密钥键不存活：直连只写托管的那一个
    DOCTEST_CHECK(env.find("ANTHROPIC_API_KEY") == env.end());
    // 非托管 extra_env 键原样入表
    DOCTEST_CHECK_EQ(env["MY_VAR"], std::string("v"));
    // 非空槽位写 envKey；name 空 → 派生显示名（剥 [1M] 类标记）
    DOCTEST_CHECK_EQ(env["ANTHROPIC_MODEL"], std::string("claude-sonnet-4"));
    DOCTEST_CHECK_EQ(env["ANTHROPIC_DEFAULT_SONNET_MODEL"],
                     std::string("claude-sonnet-4-5"));
    DOCTEST_CHECK_EQ(env["ANTHROPIC_DEFAULT_SONNET_MODEL_NAME"],
                     std::string("S4.5"));
    // model 为空的槽位跳过，不生成 env 键
    DOCTEST_CHECK(env.find("ANTHROPIC_DEFAULT_OPUS_MODEL") == env.end());
    // extra_env 别名归一：AUTO_COMPACT_ENABLED=1 → DISABLE_AUTO_COMPACT=0
    DOCTEST_CHECK_EQ(env["DISABLE_AUTO_COMPACT"], std::string("0"));
    DOCTEST_CHECK(env.find("AUTO_COMPACT_ENABLED") == env.end());
    return true;
})

// 惰性装配反转 atexit LIFO：main.cpp 的 getClaudeService() 持有 static unique_ptr<ClaudeService>，
// 惰性装配路径下它构造在 armExitHook 注册之后 → 退出时析构先于 exit hook，hook 里的模块 onStop
// （claude_module.cpp 的 ClaudeService::global() 分支）读到的是已析构对象。
// 契约：析构即摘牌，global() 回 nullptr → onStop 走「未运行」分支，不悬垂读、不进 stopProxy。
REGISTER_TEST(claude_service_destroy_clears_global,
              "claude_service: 析构清 global 单例指针（退出时序 UAF 防护）", {
    test_support::TestDb tdb(kDbPrefix, "global_clear");
    {
        module::claude::ClaudeService svc(tdb.handle());
        module::claude::ClaudeService::setGlobal(&svc);
        // 反恒真：这一行保证契约没有退化成「setGlobal 根本不生效」——那样析构后的 nullptr 断言会恒绿
        DOCTEST_CHECK(module::claude::ClaudeService::global() == &svc);
    }   // ← svc 析构（等价于退出时 unique_ptr 先析构、exit hook 的 onStop 后跑）
    DOCTEST_CHECK(module::claude::ClaudeService::global() == nullptr);
    return true;
})

// 守卫反向：析构里的 `if (g == this)` 只摘自己的牌，未注册对象不得误清别人的注册。
REGISTER_TEST(claude_service_destroy_keeps_other_global,
              "claude_service: 析构未注册实例不动他人 global 注册（this 守卫）", {
    test_support::TestDb tdb(kDbPrefix, "global_guard");
    module::claude::ClaudeService registered(tdb.handle());
    module::claude::ClaudeService::setGlobal(&registered);
    {
        module::claude::ClaudeService other(tdb.handle());
    }   // other 析构：global 指向 registered，不该被清
    DOCTEST_CHECK(module::claude::ClaudeService::global() == &registered);
    module::claude::ClaudeService::setGlobal(nullptr);   // 用例内自清（同 resetCaseGlobals 口径）
    return true;
})

// validateProxyPreconditions：无激活 profile / 上游不可达 / 非 2xx 都不得起代理，也不得留下接管痕迹。
REGISTER_TEST(claude_pv_no_active_profile,
              "claude_service: 前置校验① 无激活 profile → fail（NoActiveProfile）且零副作用", {
    test_support::TestDb tdb(kDbPrefix, "pv_noactive");
    module::claude::ClaudeService svc(tdb.handle());

    auto r = svc.validateProxyPreconditions();
    DOCTEST_CHECK(r.isFail());
    DOCTEST_CHECK(r.errorCode() == core::ErrorCode::NoActiveProfile);
    DOCTEST_CHECK(r.errorMessage().find("前置校验未通过（1/2 激活 Profile）") !=
                  std::string::npos);
    DOCTEST_CHECK(r.errorMessage().find("没有激活的 Claude profile") !=
                  std::string::npos);          // 可操作指引随错误码原样透传
    DOCTEST_CHECK_FALSE(svc.isProxyRunning());  // 不 bind
    DOCTEST_CHECK_EQ(svc.proxyPort(), 0);
    return true;
})

REGISTER_TEST(claude_pv_unreachable_no_takeover,
              "claude_service: 前置校验② 上游不可达 → fail（NetworkUnreachable）且 settings.json 未被接管", {
    test_support::TestDb tdb(kDbPrefix, "pv_conn");
    TempSyncPaths sync("pv_conn", tdb.handle());                   // 文件内桩：临时 settings.json + sidecar
    module::claude::ClaudeService svc(tdb.handle());
    svc.setSettingsSyncPaths(sync.paths());
    svc.setSettingsTakeOverEnabled(true);            // 接管开关默认即 true，此处显式钉住
    const std::string kOriginal = R"({"env":{"FOO":"bar"}})";
    sync.writeSettings(kOriginal);

    // 端口 1 几乎必然拒绝连接
    auto created = svc.createProfile("Bad", "http://127.0.0.1:1",
                                     "sk-ant-pv-7777", "m");
    DOCTEST_REQUIRE(created.isOk());
    DOCTEST_REQUIRE(svc.setActiveProfile(created.value().id).isOk());  // 首次激活：不读文件

    auto r = svc.validateProxyPreconditions(500);
    DOCTEST_CHECK(r.isFail());
    DOCTEST_CHECK(r.errorCode() == core::ErrorCode::NetworkUnreachable);
    DOCTEST_CHECK(r.errorMessage().find("前置校验未通过（2/2 连通测试）") !=
                  std::string::npos);
    DOCTEST_CHECK_FALSE(svc.isProxyRunning());
    DOCTEST_CHECK_EQ(svc.proxyPort(), 0);
    // settings.json 一字未改、无 sidecar：没走到 syncTakeOver
    DOCTEST_CHECK_EQ(readFileToString(sync.settings), kOriginal);
    DOCTEST_CHECK_FALSE(test_support::configRowExists(
        &tdb.handle(), module::claude::settings_sync::kSidecarConfigKey));
    DOCTEST_CHECK(svc.lastSyncWarnings().empty());
    return true;
})

REGISTER_TEST(claude_pv_non_2xx_fails,
              "claude_service: 前置校验③ 上游 401 → fail（无/坏 key 不得起代理）", {
    platform::http::Server upstream401("127.0.0.1", 0);   // 模式照 :994-1010
    upstream401.route("POST", "/v1/messages",
                      [](const platform::http::RequestCtx&,
                         platform::http::ResponseWriter& w) {
                          w.setStatus(401);
                          w.setHeader("Content-Type", "application/json");
                          w.write(R"({"error":{"type":"authentication_error"}})");
                          w.end();
                      });
    DOCTEST_REQUIRE(upstream401.start());

    test_support::TestDb tdb(kDbPrefix, "pv_401");
    module::claude::ClaudeService svc(tdb.handle());
    auto created = svc.createProfile(
        "NoKey", "http://127.0.0.1:" + std::to_string(upstream401.actualPort()),
        "sk-ant-pv-401", "m");
    DOCTEST_REQUIRE(created.isOk());
    DOCTEST_REQUIRE(svc.setActiveProfile(created.value().id).isOk());

    auto r = svc.validateProxyPreconditions(2000);
    DOCTEST_CHECK(r.isFail());
    DOCTEST_CHECK(r.errorCode() == core::ErrorCode::HttpError);
    DOCTEST_CHECK(r.errorMessage().find("401") != std::string::npos);
    DOCTEST_CHECK_FALSE(svc.isProxyRunning());
    upstream401.stop();
    return true;
})

REGISTER_TEST(claude_pv_ok_then_start_proxy,
              "claude_service: 前置校验④ 通过（2xx）→ 校验只探一次，startProxy 仍可用", {
    platform::http::Server upstream("127.0.0.1", 0);       // 模式照 :952-968
    int hitCount = 0;
    std::string lastPath;
    upstream.route("POST", "/v1/messages",
                   [&](const platform::http::RequestCtx& ctx,
                       platform::http::ResponseWriter& w) {
                       ++hitCount;
                       lastPath = ctx.path;
                       w.setStatus(200);
                       w.setHeader("Content-Type", "application/json");
                       w.write(R"({"data":[{"id":"claude-sonnet-4-5"}]})");
                       w.end();
                   });
    DOCTEST_REQUIRE(upstream.start());

    test_support::TestDb tdb(kDbPrefix, "pv_ok");
    module::claude::ClaudeService svc(tdb.handle());
    auto created = svc.createProfile(
        "Good", "http://127.0.0.1:" + std::to_string(upstream.actualPort()),
        "sk-ant-pv-ok-8888", "claude-sonnet-4-5");
    DOCTEST_REQUIRE(created.isOk());
    DOCTEST_REQUIRE(svc.setActiveProfile(created.value().id).isOk());

    auto v = svc.validateProxyPreconditions(2000);
    DOCTEST_CHECK(v.isOk());
    DOCTEST_CHECK_EQ(hitCount, 1);
    DOCTEST_CHECK_EQ(lastPath, std::string("/v1/messages"));
    DOCTEST_CHECK_FALSE(svc.isProxyRunning());   // 校验本身绝不 bind

    // 通过后 startProxy 照常，端口 0 = OS 分配
    auto started = svc.startProxy("127.0.0.1", 0);
    DOCTEST_REQUIRE(started.isOk());
    DOCTEST_CHECK(svc.isProxyRunning());
    DOCTEST_CHECK(svc.proxyPort() > 0);
    // 不变式：校验不在 startProxy 内部。反重构：不能为「省一次探测」把校验塞进 startProxy——
    // 那会让这里变成 2，且破坏 startProxy「无激活 profile 仍接管」的既有契约。
    DOCTEST_CHECK_EQ(hitCount, 1);
    svc.stopProxy();
    upstream.stop();
    return true;
})

REGISTER_TEST(claude_pv_timeout_honored,
              "claude_service: 前置校验⑤ 探测超时按入参生效（不静默回落 15s）", {
    // mock 上游挂 1500ms 才回 200，probeTimeoutMs=150 → 必须 fail。
    // 超时参数若没接上（回落 testConnection 的 15000），请求会在 1.5s 后成功 → 本用例红。
    // 断言是 ok/fail 二值、不测墙钟，10× 余量保证负载抖动下也不误判；收尾 slow.stop() 会 join
    // 上游 worker，故本用例总耗时 ≈1.5s。
    platform::http::Server slow("127.0.0.1", 0);
    slow.route("POST", "/v1/messages",
               [](const platform::http::RequestCtx&,
                  platform::http::ResponseWriter& w) {
                   std::this_thread::sleep_for(std::chrono::milliseconds(1500));
                   w.setStatus(200);
                   w.setHeader("Content-Type", "application/json");
                   w.write(R"({"data":[]})");
                   w.end();
               });
    DOCTEST_REQUIRE(slow.start());

    test_support::TestDb tdb(kDbPrefix, "pv_timeout");
    module::claude::ClaudeService svc(tdb.handle());
    auto created = svc.createProfile(
        "Slow", "http://127.0.0.1:" + std::to_string(slow.actualPort()),
        "sk-ant-pv-slow", "m");
    DOCTEST_REQUIRE(created.isOk());
    DOCTEST_REQUIRE(svc.setActiveProfile(created.value().id).isOk());

    auto r = svc.validateProxyPreconditions(150);
    DOCTEST_CHECK(r.isFail());
    DOCTEST_CHECK_FALSE(svc.isProxyRunning());
    slow.stop();
    return true;
})

