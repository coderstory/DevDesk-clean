// tests/test_platform/git_fixture.h
// git 管理器 POC 夹具：系统 git CLI 本地建仓（零网络；git 须在 PATH）。
// 仅测试用——生产代码一律走 platform::git 包装层。
// 所有夹具构造失败即抛 std::runtime_error（test_support.h 同款 fail-fast）；git
// 子进程非零退出同样抛错并带 stderr。
//
// 走 platform::systemProcessRunner()（三平台拆文件、不弹窗）；cwd 传空串 + `git -C`
// 定位仓库——macOS runner 在 cwd 非空时用进程级 chdir，会与后台线程 getcwd 竞争。
#pragma once

#include "doctest.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "core/result.h"
#include "platform/git/git_paths.h"
#include "platform/process_runner.h"

namespace git_fixture {

// fs::path ↔ UTF-8：夹具内部路径一律转 UTF-8 喂 git，避免 Windows ACP 误读中文。
using platform::git::pathToUtf8;
using platform::git::utf8ToPath;

namespace detail {
inline std::string trimTrailing(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}
} // namespace detail

// 跑一条 git 子命令（-C dir 定位仓库；固定测试身份/关行尾转换，不依赖宿主 config）。
// 失败（spawn 失败或退出码非零）即抛 std::runtime_error 并附 stderr。
inline std::string runGit(const std::filesystem::path& dir,
                          const std::vector<std::string>& args) {
    std::vector<std::string> argv = {
        "git",       "-c", "core.autocrlf=false", "-c", "core.safecrlf=false",
        "-c",        "core.quotepath=false",      "-c", "user.name=devdesk-test",
        "-c",        "user.email=devdesk-test@local", "-C", pathToUtf8(dir)};
    for (const auto& a : args) argv.push_back(a);
    auto r = platform::systemProcessRunner()(argv, "", "", 30000);
    if (r.isFail()) {
        throw std::runtime_error("git spawn failed: " + r.errorMessage());
    }
    const auto& pr = r.value();
    if (pr.exitCode != 0) {
        throw std::runtime_error("git " + (args.empty() ? std::string() : args[0]) +
                                 " failed (" + std::to_string(pr.exitCode) + "): " +
                                 pr.stderrText);
    }
    return pr.stdoutText;
}

// git init 空仓（dir 必须已存在）。显式钳制行尾转换（CI runner 系统级 gitconfig 常设
// core.autocrlf=true），夹具全链自持，不依赖宿主 config。
inline void initRepo(const std::filesystem::path& dir) {
    runGit(dir, {"init", "-q"});
}

// 写文件并把当前 workdir 全部内容提交为一个 commit（history=1）。
// files: {相对路径（UTF-8，'/' 分隔）, 内容}
inline void commitAll(
    const std::filesystem::path& dir,
    const std::vector<std::pair<std::string, std::string>>& files) {
    for (const auto& [rel, content] : files) {
        const auto fullPath = dir / utf8ToPath(rel);
        std::error_code mkEc;
        std::filesystem::create_directories(fullPath.parent_path(), mkEc);
        if (mkEc) {
            throw std::runtime_error("create fixture dir failed: " + rel);
        }
        std::ofstream f(fullPath, std::ios::binary);
        f << content;
        f.close();
        if (!f.good()) {
            throw std::runtime_error("write fixture file failed: " + rel);
        }
    }
    runGit(dir, {"add", "-A"});
    runGit(dir, {"commit", "-q", "-m", "fixture commit"});
}

// 把 workdir 现有文件内容加入 index（不改 workdir）——造「已暂存未提交」改动。
inline void stageExistingFile(const std::filesystem::path& dir, const std::string& rel) {
    runGit(dir, {"add", "--", rel});
}

// 往 index 写入一条 gitlink（mode 160000）条目，模拟 submodule 占位（不改 workdir）。
// 等价直写 index_entry：path = 子目录名，mode = 0160000，oid = fake。
inline void addGitlinkEntry(const std::filesystem::path& dir, const std::string& rel) {
    runGit(dir, {"update-index", "--add", "--cacheinfo",
                 "160000,0123456789abcdef0123456789abcdef01234567," + rel});
}

// 在 index 内把 oldRel 内容原样改名为 newRel（staged 侧 rename 造数）：等价
// 等价 index remove(old) + add(new=同 blob)。复用旧 blob oid：内容不变 →
// rename 高相似。调用方负责同步删除 workdir 旧名（git mv 语义）。
inline void stageRename(const std::filesystem::path& dir, const std::string& oldRel,
                        const std::string& newRel) {
    const std::string oid = detail::trimTrailing(runGit(dir, {"rev-parse", ":" + oldRel}));
    // ls-files -s 输出：<mode> <oid> <stage>\t<path>
    const std::string lsLine = detail::trimTrailing(runGit(dir, {"ls-files", "-s", "--", oldRel}));
    const std::string modeStr = lsLine.substr(0, lsLine.find(' '));
    runGit(dir, {"update-index", "--force-remove", "--", oldRel});
    runGit(dir, {"update-index", "--add", "--cacheinfo", modeStr + "," + oid + "," + newRel});
}

// 测试收尾：断言体通过后删夹具仓目录。
// bodyOk=false（用例已红）时跳过清理，不掩盖原失败 note。
// 两道 Windows 特有障碍：git 落 loose objects 的只读位（先递归清）+ 杀软实时扫描
// 短暂锁（remove_all 带 10×200ms 退避重试兜底）。
inline bool cleanupRepoDir(const std::filesystem::path& dir, bool bodyOk) {
    DOCTEST_CHECK(bodyOk);
    if (bodyOk) {
        std::error_code ec;
        for (auto it = std::filesystem::recursive_directory_iterator(
                 dir, std::filesystem::directory_options::skip_permission_denied, ec);
             !ec && it != std::filesystem::recursive_directory_iterator();
             it.increment(ec)) {
            // add 语义只加不清：文件 +w（清 loose objects 只读位）、目录 +rwx（保持
            // 可遍历——replace 会把目录剥成 0200 导致 ENOTEMPTY）。
            const std::filesystem::perms add =
                it->is_directory(ec)
                    ? std::filesystem::perms::owner_all
                    : std::filesystem::perms::owner_write;
            std::filesystem::permissions(it->path(), add,
                                         std::filesystem::perm_options::add, ec);
        }
        std::error_code rmEc;
        for (int attempt = 0; attempt < 10; ++attempt) {
            std::error_code attemptEc;
            std::filesystem::remove_all(dir, attemptEc);
            rmEc = attemptEc;
            if (!rmEc) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        if (rmEc) {
            std::cout << "[git_fixture] remove_all failed: " << rmEc.message() << " | "
                      << pathToUtf8(dir) << "\n";
        }
        DOCTEST_CHECK(!rmEc);
    }
    return true;
}

} // namespace git_fixture
