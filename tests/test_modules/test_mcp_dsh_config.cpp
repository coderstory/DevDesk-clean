// 「安装到 dsh」（need#616）配置读写用例：$DSH_HOME/profiles/<p>/cordis.patch.yml
// 顶层 loader patch 数组的 id=devdesk 行级安装/卸载（镜像 omp/zcode 用例）。
// 防的事故：重复安装写出重复行、同名异址被覆盖、卸载误删别的 patch 行、
// profile 目录缺失时凭空造 ~/.dsh 树、非数组 YAML 被误改。
#include "doctest.h"

#include "dsh_mcp_config.h"

#include "core/fs_text.h"

#include <fstream>

namespace {

namespace dsh = module::mcp::dsh;

const char* kSampleYaml = R"(# profile patch layer
- id: llm-pi-ai
  name: "@deepseek-ai/dsh-llm-pi-ai"
  config:
    providers: {}
- id: skill-filesystem
  name: "@deepseek-ai/dsh-skill-filesystem"
  disabled: false
)";

std::filesystem::path makeTempConfig() {
    const auto dir = test_temp::tempPath("dsh_cfg");
    std::error_code ec;
    std::filesystem::create_directories(dir / "profiles" / "desktop", ec);
    return dir / "profiles" / "desktop" / "cordis.patch.yml";
}

bool writeSample(const std::filesystem::path& file) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream f(file, std::ios::binary | std::ios::trunc);
    if (!static_cast<bool>(f)) return false;
    f << kSampleYaml;
    return true;
}

int countId(const std::string& text, const std::string& id) {
    int n = 0;
    std::size_t pos = 0;
    const std::string needle = "- id: " + id;
    while ((pos = text.find(needle, pos)) != std::string::npos) {
        ++n;
        pos += needle.size();
    }
    return n;
}

} // namespace

REGISTER_TEST(dsh_install_appends_row,
              "dsh: 安装只追加 id=devdesk loader 行，其余 patch 行完整保留", {
    bool changed = false;
    const auto out = dsh::applyServerEntry(kSampleYaml, "http://127.0.0.1:8888/mcp",
                                           &changed);
    DOCTEST_REQUIRE(out.isOk());
    DOCTEST_CHECK(changed);
    DOCTEST_CHECK_EQ(countId(out.value(), "devdesk"), 1);
    DOCTEST_CHECK(out.value().find("- id: llm-pi-ai") != std::string::npos);
    DOCTEST_CHECK(out.value().find("- id: skill-filesystem") != std::string::npos);
    DOCTEST_CHECK(out.value().find("serverName: devdesk") != std::string::npos);
    DOCTEST_CHECK(out.value().find("transport: streamable-http") != std::string::npos);
    DOCTEST_CHECK(out.value().find("url: http://127.0.0.1:8888/mcp") != std::string::npos);
    DOCTEST_CHECK(out.value().find("@deepseek-ai/dsh-mcp-client") != std::string::npos);
    return true;
})

REGISTER_TEST(dsh_install_idempotent_same_url,
              "dsh: 已装同址 devdesk 时重复安装 → changed=false 且文本一字节不变", {
    bool first = false;
    const auto once = dsh::applyServerEntry(kSampleYaml, "http://127.0.0.1:8888/mcp",
                                            &first);
    DOCTEST_REQUIRE(once.isOk());
    DOCTEST_REQUIRE(first);
    bool second = false;
    const auto twice = dsh::applyServerEntry(once.value(),
                                             "http://127.0.0.1:8888/mcp", &second);
    DOCTEST_REQUIRE(twice.isOk());
    DOCTEST_CHECK_FALSE(second);
    DOCTEST_CHECK_EQ(twice.value(), once.value());
    DOCTEST_CHECK_EQ(countId(once.value(), "devdesk"), 1);
    return true;
})

REGISTER_TEST(dsh_install_conflict_different_url,
              "dsh: 同名异址条目 → 安装 fail（不覆盖）中文引导", {
    bool first = false;
    const auto once = dsh::applyServerEntry(kSampleYaml, "http://127.0.0.1:8888/mcp",
                                            &first);
    DOCTEST_REQUIRE(once.isOk());
    bool changed = true;
    const auto conflict = dsh::applyServerEntry(once.value(),
                                                "http://127.0.0.1:9999/mcp", &changed);
    DOCTEST_REQUIRE(conflict.isFail());
    DOCTEST_CHECK_FALSE(changed);
    DOCTEST_CHECK(conflict.errorMessage().find("地址不同") != std::string::npos);
    DOCTEST_CHECK(conflict.errorMessage().find("移除") != std::string::npos);
    DOCTEST_CHECK_EQ(countId(once.value(), "devdesk"), 1);
    return true;
})

REGISTER_TEST(dsh_remove_only_target_row,
              "dsh: 卸载只摘 id=devdesk 行，其余 patch 行保留", {
    bool installed = false;
    const auto withDevdesk = dsh::applyServerEntry(
        kSampleYaml, "http://127.0.0.1:8888/mcp", &installed);
    DOCTEST_REQUIRE(withDevdesk.isOk());
    bool removed = false;
    const auto out = dsh::removeServerEntry(withDevdesk.value(), &removed);
    DOCTEST_REQUIRE(out.isOk());
    DOCTEST_CHECK(removed);
    DOCTEST_CHECK_EQ(countId(out.value(), "devdesk"), 0);
    DOCTEST_CHECK(out.value().find("- id: llm-pi-ai") != std::string::npos);
    DOCTEST_CHECK(out.value().find("- id: skill-filesystem") != std::string::npos);
    return true;
})

REGISTER_TEST(dsh_remove_noop_and_non_array,
              "dsh: 本就没装 → 卸载 changed=false；非数组 YAML → fail 不误改", {
    bool removed = false;
    const auto out = dsh::removeServerEntry(kSampleYaml, &removed);
    DOCTEST_REQUIRE(out.isOk());
    DOCTEST_CHECK_FALSE(removed);
    DOCTEST_CHECK_EQ(out.value(), std::string(kSampleYaml));

    bool changed = true;
    const auto notArray = dsh::applyServerEntry("just: a mapping\n",
                                               "http://x/mcp", &changed);
    DOCTEST_CHECK(notArray.isFail());
    DOCTEST_CHECK_FALSE(changed);
    return true;
})

REGISTER_TEST(dsh_missing_file_creates_skeleton,
              "dsh: profile 目录在 + patch 缺失 → 安装新建默认骨架行，不留备份", {
    const auto file = makeTempConfig();
    std::error_code ec;
    std::filesystem::remove(file, ec);
    DOCTEST_CHECK_FALSE(std::filesystem::exists(file));

    const auto before = dsh::readConfigState(file);
    DOCTEST_CHECK(before.profileDirPresent);
    DOCTEST_CHECK_FALSE(before.filePresent);
    DOCTEST_CHECK_FALSE(before.installed);

    const auto r = dsh::installServerFile(file, "http://127.0.0.1:8888/mcp");
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK(std::filesystem::exists(file));
    DOCTEST_CHECK_FALSE(std::filesystem::exists(dsh::backupFile(file)));
    const std::string text = core::readTextFile(file);
    DOCTEST_CHECK_EQ(countId(text, "devdesk"), 1);
    DOCTEST_CHECK(text.find("url: http://127.0.0.1:8888/mcp") != std::string::npos);

    const auto after = dsh::readConfigState(file);
    DOCTEST_CHECK(after.filePresent);
    DOCTEST_CHECK(after.installed);
    DOCTEST_CHECK_EQ(after.installedUrl, std::string("http://127.0.0.1:8888/mcp"));
    std::filesystem::remove_all(file.parent_path().parent_path(), ec);
    return true;
})

REGISTER_TEST(dsh_missing_dir_fails_clean,
              "dsh: profile 目录缺失 → 安装/卸载 fail 且不创建任何文件", {
    const auto file = makeTempConfig();
    std::error_code ec;
    std::filesystem::remove_all(file.parent_path(), ec);
    DOCTEST_CHECK_FALSE(std::filesystem::exists(file.parent_path()));

    const auto st = dsh::readConfigState(file);
    DOCTEST_CHECK_FALSE(st.profileDirPresent);
    DOCTEST_CHECK_FALSE(st.filePresent);

    const auto install = dsh::installServerFile(file, "http://127.0.0.1:8888/mcp");
    DOCTEST_CHECK(install.isFail());
    DOCTEST_CHECK(install.errorMessage().find("目录不存在") != std::string::npos);
    DOCTEST_CHECK_FALSE(std::filesystem::exists(file));
    DOCTEST_CHECK_FALSE(std::filesystem::exists(file.parent_path()));
    const auto remove = dsh::removeServerFile(file);
    DOCTEST_CHECK(remove.isFail());
    return true;
})

REGISTER_TEST(dsh_file_roundtrip_with_backup,
              "dsh: 文件安装→已装+URL→卸载→内容恢复，留 .bak-devdesk 备份", {
    const auto file = makeTempConfig();
    DOCTEST_REQUIRE(writeSample(file));

    const dsh::ConfigState before = dsh::readConfigState(file);
    DOCTEST_CHECK(before.filePresent);
    DOCTEST_CHECK_FALSE(before.installed);
    DOCTEST_CHECK(before.error.empty());

    const auto install = dsh::installServerFile(file, "http://127.0.0.1:8888/mcp");
    DOCTEST_REQUIRE(install.isOk());
    const dsh::ConfigState afterInstall = dsh::readConfigState(file);
    DOCTEST_CHECK(afterInstall.installed);
    DOCTEST_CHECK_EQ(afterInstall.installedUrl, std::string("http://127.0.0.1:8888/mcp"));
    DOCTEST_CHECK_EQ(core::readTextFile(dsh::backupFile(file)), std::string(kSampleYaml));

    const auto remove = dsh::removeServerFile(file);
    DOCTEST_REQUIRE(remove.isOk());
    const dsh::ConfigState afterRemove = dsh::readConfigState(file);
    DOCTEST_CHECK_FALSE(afterRemove.installed);
    DOCTEST_CHECK_EQ(countId(core::readTextFile(file), "devdesk"), 0);
    DOCTEST_CHECK(core::readTextFile(file).find("- id: llm-pi-ai") != std::string::npos);

    std::error_code ec;
    std::filesystem::remove_all(file.parent_path(), ec);
    return true;
})
