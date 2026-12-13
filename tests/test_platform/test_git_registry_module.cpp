// git 管理器批次二（need:7）：模块登记 + 门控 + 记忆仓持久化——
//   ① 注册表行：PageId::Git 存在、门控键 kModuleIdGit、位于笔记（Markdown）之后、
//     pageIdToString/短名/图标同值三处（app_registry 契约）；
//   ② 门控默认：git 进默认启用清单（迁移 v4）+ moduleEnabled 谓词；
//   ③ 真工厂：create_git_module 返回模块，pageId/名字/图标一致；
//   ④ GitRepoStore：save/load 往返 + clear 失效清除（DEVDESK_DATA_ROOT 隔离）。
#include "doctest.h"
#include "test_support.h"

#include "app_registry.h"
#include "module_git/git_module.h"
#include "module_git/git_repo_store.h"
#include "platform/git/git_paths.h"
#include "settings_config.h"


namespace fs = std::filesystem;
using module::git::GitRepoMemory;
using module::git::GitRepoStore;
using namespace module::settings;

namespace {

// 注册表内查行（恒存在，门控键非空）
const app::registry::ModuleEntry* findGitEntry() {
    for (const auto& e : app::registry::kModuleRegistry) {
        if (e.page == ::core::PageId::Git) return &e;
    }
    return nullptr;
}

} // namespace

REGISTER_TEST(gitRegistryRowAndOrder, "注册表：Git 行存在 + 门控键 + 位于笔记之后 + 三处同值", {
    const auto* entry = findGitEntry();
    DOCTEST_REQUIRE(entry != nullptr);
    if (entry == nullptr) return false;
    DOCTEST_CHECK(std::string(entry->gatingKey) == kModuleIdGit);
    DOCTEST_CHECK(std::string(entry->shortName) == "变更管理");  // need563 改名

    // 位置：紧跟笔记（Markdown）之后（决策④），枚举序 = 表序
    int markdownIdx = -1, gitIdx = -1, i = 0;
    for (const auto& e : app::registry::kModuleRegistry) {
        if (e.page == ::core::PageId::Markdown) markdownIdx = i;
        if (e.page == ::core::PageId::Git) gitIdx = i;
        ++i;
    }
    DOCTEST_CHECK_EQ(gitIdx, markdownIdx + 1);

    // pageIdToString 与枚举同步（core/module_interface.h）
    DOCTEST_CHECK(std::string(::core::pageIdToString(::core::PageId::Git)) == "Git");
    return true;
})

REGISTER_TEST(gitGatingDefaultEnabled, "门控：git 默认启用（迁移 v4）+ moduleEnabled 谓词 + 可被显式关闭", {
    // 默认清单含 git 且与 defaultEnabledModules() 同源（随模块增删自动同步，不再写死数量）
    const SettingsConfig cfg;
    DOCTEST_CHECK_EQ(cfg.enabledModules.size(), defaultEnabledModules().size());
    DOCTEST_CHECK(moduleEnabled(cfg, kModuleIdGit));
    DOCTEST_CHECK_EQ(kModuleDefaultsVersion, 4);
    // 显式关闭语义
    SettingsConfig off;
    off.enabledModules = {kModuleIdHome, kModuleIdSettings};
    off.userDisabledModules = {kModuleIdGit};
    DOCTEST_CHECK_FALSE(moduleEnabled(SettingsStore::sanitized(off), kModuleIdGit));
    return true;
})

REGISTER_TEST(gitModuleFactoryContract, "真工厂：create_git_module 三同值 + compose 不炸（空态页路径）", {
    std::unique_ptr<::core::Module> mod(create_git_module());
    DOCTEST_REQUIRE(mod != nullptr);
    if (mod == nullptr) return false;
    DOCTEST_CHECK(mod->pageId() == ::core::PageId::Git);
    DOCTEST_CHECK(mod->displayName() == "变更管理");  // need563：与注册表同源
    DOCTEST_CHECK(mod->shortName() == "变更管理");
    DOCTEST_CHECK_FALSE(mod->iconGlyph().empty());
    // 首启（无记忆）compose = 空态页，无仓库路径输入也能安全出帧
    eui::Screen screen;
    screen.width = 1280.0f;
    screen.height = 720.0f;
    eui::Ui ui;
    ui.begin("git_module_smoke");
    mod->compose(ui, screen);
    ui.end();
    DOCTEST_CHECK(ui.find("git.empty.title") != nullptr);
    DOCTEST_CHECK(ui.find("git.empty.pick") != nullptr);
    return true;
})

REGISTER_TEST(gitRepoStoreRoundtripAndClear, "记忆仓：save/load 往返 + clear 失效清除（数据根隔离）", {
    const auto root = test_support::makeTempDir("devdesk_git_store_", "root");
    const test_support::ScopedEnv dataRoot("DEVDESK_DATA_ROOT",
                                           platform::git::pathToUtf8(root).c_str());
    // ① 无记忆态
    DOCTEST_CHECK_FALSE(GitRepoStore::hasMemory());
    DOCTEST_CHECK(GitRepoStore::load().lastRepoPath.empty());
    // ② 往返（中文路径全链 UTF-8）
    GitRepoMemory mem;
    mem.lastRepoPath = "D:\\repos\\说明文档仓";
    // need:299：最近仓历史 ≤8 条有序 LRU 往返（控制器负责去重，存储只存取）
    for (int i = 0; i < 10; ++i) {
        mem.recentRepos.push_back("D:\\repos\\仓" + std::to_string(i));
    }
    DOCTEST_CHECK(GitRepoStore::save(mem).isOk());
    DOCTEST_CHECK(GitRepoStore::hasMemory());
    const auto loaded = GitRepoStore::load();
    DOCTEST_CHECK_EQ(loaded.lastRepoPath, "D:\\repos\\说明文档仓");
    DOCTEST_REQUIRE_EQ(loaded.recentRepos.size(), GitRepoStore::kMaxRecentRepos);
    DOCTEST_CHECK_EQ(loaded.recentRepos[0], "D:\\repos\\仓0");   // 新→旧有序
    DOCTEST_CHECK_EQ(loaded.recentRepos[7], "D:\\repos\\仓7");   // 截前 8 条
    // ③ clear = 空记忆落盘（N1 失效清除语义）
    DOCTEST_CHECK(GitRepoStore::clear().isOk());
    DOCTEST_CHECK_FALSE(GitRepoStore::hasMemory());
    DOCTEST_CHECK(GitRepoStore::load().lastRepoPath.empty());
    DOCTEST_CHECK(GitRepoStore::load().recentRepos.empty());
    return true;
})

// bug#609：失效记忆仓只清 lastRepoPath——最近仓历史保留，仅剔除已失效（路径不存在）
// 条目；UI 文案「已清除该条记忆」不是清空历史。全清语义仍归 clear()。
REGISTER_TEST(gitStaleRepoKeepHistory,
             "bug609：记忆仓失效只清 lastRepoPath——保留最近仓历史并剔除已失效路径（git_stale_repo_keep_history）",
             {
    const auto root = test_support::makeTempDir("devdesk_git_stale_", "root");
    const test_support::ScopedEnv dataRoot("DEVDESK_DATA_ROOT",
                                           platform::git::pathToUtf8(root).c_str());
    const auto alive = root / "存活仓";
    const auto gone = root / "已删仓";  // 故意不创建 = 已失效
    std::filesystem::create_directories(alive);
    GitRepoMemory mem;
    mem.lastRepoPath = platform::git::pathToUtf8(gone);
    mem.recentRepos = {platform::git::pathToUtf8(alive),
                       platform::git::pathToUtf8(gone)};
    DOCTEST_REQUIRE(GitRepoStore::save(mem).isOk());

    DOCTEST_CHECK(GitRepoStore::clearLast().isOk());
    const auto after = GitRepoStore::load();
    DOCTEST_CHECK(after.lastRepoPath.empty());  // 只清该条记忆
    DOCTEST_REQUIRE_EQ(after.recentRepos.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(after.recentRepos[0], platform::git::pathToUtf8(alive));

    // 对照：原 clear() 仍整表清空，语义未被动到
    DOCTEST_REQUIRE(GitRepoStore::save(mem).isOk());
    DOCTEST_CHECK(GitRepoStore::clear().isOk());
    DOCTEST_CHECK(GitRepoStore::load().lastRepoPath.empty());
    DOCTEST_CHECK(GitRepoStore::load().recentRepos.empty());
    return true;
})
