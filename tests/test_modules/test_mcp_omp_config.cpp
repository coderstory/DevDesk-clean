// 「安装到 omp」（need#616）配置读写用例：~/.omp/agent/mcp.json 顶层 mcpServers
// 的键级安装/卸载（镜像 test_mcp_zcode_config）。
// 防的事故：整文件重写丢掉 omp 自身状态、重复点安装写出重复条目、同名异址条目被
// 覆盖、卸载误删别的 server、agent 目录缺失时凭空造 ~/.omp 树。
#include "doctest.h"

#include "omp_mcp_config.h"

#include "core/fs_text.h"
#include "platform/json.h"

#include <fstream>

namespace {

namespace omp = module::mcp::omp;
namespace pj = platform::json;

const char* kSampleJson = R"({
  "disabledServers": ["old"],
  "unknownA": 7,
  "unknownB": {"nested": [1, 2, 3]},
  "mcpServers": {
    "codegraph": {"type": "stdio", "command": "codegraph", "args": ["serve"]},
    "mt": {"type": "http", "url": "http://127.0.0.1:9200/mcp"}
  }
})";

pj::JsonObject parseObj(const std::string& text) {
    const auto parsed = pj::parse(text);
    if (parsed.isFail() || !parsed.value().isObject()) return pj::JsonObject();
    return parsed.value().asObject();
}

std::string serversJson(const std::string& text) {
    const auto root = parseObj(text);
    const auto out = pj::stringify(root.get("mcpServers"));
    return out.isOk() ? out.value() : std::string();
}

std::filesystem::path makeTempConfig() {
    const auto dir = test_temp::tempPath("omp_cfg");
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir / "agent" / "mcp.json";
}

bool writeSample(const std::filesystem::path& file) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream f(file, std::ios::binary | std::ios::trunc);
    if (!static_cast<bool>(f)) return false;
    f << kSampleJson;
    return true;
}

} // namespace

REGISTER_TEST(omp_install_writes_http_entry,
              "omp: 安装只加 mcpServers.devdesk（type/url），其余完整保留", {
    bool changed = false;
    const auto out = omp::applyServerEntry(kSampleJson, "http://127.0.0.1:8888/mcp",
                                           &changed);
    DOCTEST_REQUIRE(out.isOk());
    DOCTEST_CHECK(changed);

    const auto root = parseObj(out.value());
    DOCTEST_CHECK(root.get("unknownA").asInt() == 7);
    DOCTEST_CHECK(root.get("disabledServers").isArray());

    const auto servers = root.get("mcpServers").asObject();
    DOCTEST_CHECK(servers.keys().size() == 3);
    DOCTEST_CHECK(servers.has("codegraph"));
    DOCTEST_CHECK(servers.has("mt"));
    DOCTEST_REQUIRE(servers.has("devdesk"));
    const auto entry = servers.get("devdesk").asObject();
    DOCTEST_CHECK_EQ(entry.get("type").asString(), std::string("http"));
    DOCTEST_CHECK_EQ(entry.get("url").asString(),
                     std::string("http://127.0.0.1:8888/mcp"));
    DOCTEST_CHECK(entry.keys().size() == 2);
    DOCTEST_CHECK_EQ(servers.get("mt").asObject().get("url").asString(),
                     std::string("http://127.0.0.1:9200/mcp"));
    return true;
})

REGISTER_TEST(omp_install_idempotent_same_url,
              "omp: 已装同址 devdesk 时重复安装 → changed=false 且文本一字节不变", {
    bool first = false;
    const auto once = omp::applyServerEntry(kSampleJson, "http://127.0.0.1:8888/mcp",
                                            &first);
    DOCTEST_REQUIRE(once.isOk());
    DOCTEST_REQUIRE(first);
    bool second = false;
    const auto twice = omp::applyServerEntry(once.value(),
                                             "http://127.0.0.1:8888/mcp", &second);
    DOCTEST_REQUIRE(twice.isOk());
    DOCTEST_CHECK_FALSE(second);
    DOCTEST_CHECK_EQ(twice.value(), once.value());
    return true;
})

REGISTER_TEST(omp_install_conflict_different_url,
              "omp: 同名异址条目 → 安装 fail（不覆盖）中文引导；缺 url 同判冲突", {
    const std::string preset = R"({
      "mcpServers": {
        "codegraph": {"type": "stdio", "command": "codegraph"},
        "devdesk": {"type": "http", "url": "http://127.0.0.1:7777/mcp"}
      }
    })";
    bool changed = true;
    const auto conflict = omp::applyServerEntry(preset, "http://127.0.0.1:8888/mcp",
                                                &changed);
    DOCTEST_REQUIRE(conflict.isFail());
    DOCTEST_CHECK_FALSE(changed);
    DOCTEST_CHECK(conflict.errorMessage().find("地址不同") != std::string::npos);
    DOCTEST_CHECK(conflict.errorMessage().find("移除") != std::string::npos);
    const auto presetServers = parseObj(preset).get("mcpServers").asObject();
    DOCTEST_CHECK_EQ(presetServers.get("devdesk").asObject().get("url").asString(),
                     std::string("http://127.0.0.1:7777/mcp"));

    bool changed2 = true;
    const auto noUrl = omp::applyServerEntry(
        R"({"mcpServers": {"devdesk": {"type": "http"}}})",
        "http://127.0.0.1:8888/mcp", &changed2);
    DOCTEST_CHECK(noUrl.isFail());
    DOCTEST_CHECK_FALSE(changed2);
    return true;
})

REGISTER_TEST(omp_remove_only_target_key,
              "omp: 卸载只删 mcpServers.devdesk，其余条目与顶层键保留（往返守恒）", {
    bool installed = false;
    const auto withDevdesk = omp::applyServerEntry(
        kSampleJson, "http://127.0.0.1:8888/mcp", &installed);
    DOCTEST_REQUIRE(withDevdesk.isOk());
    bool removed = false;
    const auto out = omp::removeServerEntry(withDevdesk.value(), &removed);
    DOCTEST_REQUIRE(out.isOk());
    DOCTEST_CHECK(removed);
    const auto root = parseObj(out.value());
    DOCTEST_CHECK(root.get("unknownA").asInt() == 7);
    const auto servers = root.get("mcpServers").asObject();
    DOCTEST_CHECK_FALSE(servers.has("devdesk"));
    DOCTEST_CHECK(servers.has("codegraph"));
    DOCTEST_CHECK(servers.has("mt"));
    DOCTEST_CHECK(servers.keys().size() == 2);
    DOCTEST_CHECK_EQ(serversJson(out.value()), serversJson(kSampleJson));
    return true;
})

REGISTER_TEST(omp_remove_noop_and_no_container,
              "omp: 本就没装 → 卸载 changed=false；mcpServers 缺失不凭空创建", {
    bool removed = false;
    const auto out = omp::removeServerEntry(kSampleJson, &removed);
    DOCTEST_REQUIRE(out.isOk());
    DOCTEST_CHECK_FALSE(removed);
    DOCTEST_CHECK_EQ(out.value(), std::string(kSampleJson));

    bool r2 = false;
    const auto noServers = omp::removeServerEntry(R"({"unknownA": 1})", &r2);
    DOCTEST_REQUIRE(noServers.isOk());
    DOCTEST_CHECK_FALSE(r2);
    DOCTEST_CHECK_FALSE(parseObj(noServers.value()).has("mcpServers"));
    return true;
})

REGISTER_TEST(omp_servers_non_object_rejected,
              "omp: mcpServers 非对象（数组/字符串）→ 安装/卸载 fail；null 放行新建", {
    bool changed = true;
    const auto arr = omp::applyServerEntry(R"({"mcpServers": [1,2]})",
                                           "http://x/mcp", &changed);
    DOCTEST_CHECK(arr.isFail());
    DOCTEST_CHECK_FALSE(changed);
    bool changed2 = true;
    const auto str = omp::applyServerEntry(R"({"mcpServers": "oops"})",
                                           "http://x/mcp", &changed2);
    DOCTEST_CHECK(str.isFail());
    bool changed3 = true;
    const auto rem = omp::removeServerEntry(R"({"mcpServers": [1,2]})", &changed3);
    DOCTEST_CHECK(rem.isFail());
    bool changed4 = true;
    const auto nullInstall = omp::applyServerEntry(R"({"mcpServers": null})",
                                                   "http://x/mcp", &changed4);
    DOCTEST_REQUIRE(nullInstall.isOk());
    DOCTEST_CHECK(changed4);
    DOCTEST_CHECK(parseObj(nullInstall.value()).get("mcpServers").asObject().has("devdesk"));
    return true;
})

REGISTER_TEST(omp_missing_file_creates_skeleton,
              "omp: agent 目录在 + json 缺失 → 安装新建默认骨架条目，不留备份", {
    const auto file = makeTempConfig();
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::filesystem::remove(file, ec);
    DOCTEST_CHECK_FALSE(std::filesystem::exists(file));

    const auto before = omp::readConfigState(file);
    DOCTEST_CHECK(before.agentDirPresent);
    DOCTEST_CHECK_FALSE(before.filePresent);
    DOCTEST_CHECK_FALSE(before.installed);

    const auto r = omp::installServerFile(file, "http://127.0.0.1:8888/mcp");
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK(std::filesystem::exists(file));
    DOCTEST_CHECK_FALSE(std::filesystem::exists(omp::backupFile(file)));
    const auto root = parseObj(core::readTextFile(file));
    const auto servers = root.get("mcpServers").asObject();
    DOCTEST_CHECK(servers.keys().size() == 1);
    DOCTEST_REQUIRE(servers.has(omp::kServerName));
    const auto entry = servers.get(omp::kServerName).asObject();
    DOCTEST_CHECK_EQ(entry.get("type").asString(), std::string("http"));
    DOCTEST_CHECK_EQ(entry.get("url").asString(),
                     std::string("http://127.0.0.1:8888/mcp"));

    const auto after = omp::readConfigState(file);
    DOCTEST_CHECK(after.filePresent);
    DOCTEST_CHECK(after.installed);
    DOCTEST_CHECK_EQ(after.installedUrl, std::string("http://127.0.0.1:8888/mcp"));
    std::filesystem::remove_all(file.parent_path().parent_path(), ec);
    return true;
})

REGISTER_TEST(omp_missing_dir_fails_clean,
              "omp: agent 目录缺失 → 安装/卸载 fail 且不创建任何文件", {
    const auto file = makeTempConfig();
    std::error_code ec;
    std::filesystem::remove_all(file.parent_path(), ec);
    DOCTEST_CHECK_FALSE(std::filesystem::exists(file.parent_path()));

    const auto st = omp::readConfigState(file);
    DOCTEST_CHECK_FALSE(st.agentDirPresent);
    DOCTEST_CHECK_FALSE(st.filePresent);

    const auto install = omp::installServerFile(file, "http://127.0.0.1:8888/mcp");
    DOCTEST_CHECK(install.isFail());
    DOCTEST_CHECK(install.errorMessage().find("目录不存在") != std::string::npos);
    DOCTEST_CHECK_FALSE(std::filesystem::exists(file));
    DOCTEST_CHECK_FALSE(std::filesystem::exists(file.parent_path()));
    const auto remove = omp::removeServerFile(file);
    DOCTEST_CHECK(remove.isFail());
    return true;
})

REGISTER_TEST(omp_file_roundtrip_with_backup,
              "omp: 文件安装→已装+URL→卸载→内容恢复原状，留 .bak-devdesk 备份", {
    const auto file = makeTempConfig();
    DOCTEST_REQUIRE(writeSample(file));

    const omp::ConfigState before = omp::readConfigState(file);
    DOCTEST_CHECK(before.filePresent);
    DOCTEST_CHECK_FALSE(before.installed);
    DOCTEST_CHECK(before.error.empty());

    const auto install = omp::installServerFile(file, "http://127.0.0.1:8888/mcp");
    DOCTEST_REQUIRE(install.isOk());
    const omp::ConfigState afterInstall = omp::readConfigState(file);
    DOCTEST_CHECK(afterInstall.installed);
    DOCTEST_CHECK_EQ(afterInstall.installedUrl, std::string("http://127.0.0.1:8888/mcp"));
    DOCTEST_CHECK_EQ(core::readTextFile(omp::backupFile(file)), std::string(kSampleJson));

    const auto remove = omp::removeServerFile(file);
    DOCTEST_REQUIRE(remove.isOk());
    const omp::ConfigState afterRemove = omp::readConfigState(file);
    DOCTEST_CHECK_FALSE(afterRemove.installed);
    DOCTEST_CHECK_EQ(serversJson(core::readTextFile(file)), serversJson(kSampleJson));
    DOCTEST_CHECK(parseObj(core::readTextFile(file)).get("unknownA").asInt() == 7);

    std::error_code ec;
    std::filesystem::remove_all(file.parent_path(), ec);
    return true;
})
