// walkChildren 实现：自 git_tree_model.cpp:258-328 逐行迁出（语义零变），
// 仅 TreeRow/WalkResult → FsEntry/WalkResult 类型替换。
#include "git_fs_walk.h"

#include "platform/git/git_paths.h"

#include <algorithm>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace module::git::fs_walk {

namespace {

// 展示排序：目录类（Directory/Subrepo）在前，其余（File）在后；
// 各段内按 name 字节序（对中文 UTF-8 稳定确定，两跑幂等——clue#22）。
int kindRank(EntryKind kind) {
    switch (kind) {
        case EntryKind::Directory:
        case EntryKind::Subrepo:
            return 0;
        default:
            return 1;
    }
}

bool entryLess(const FsEntry& a, const FsEntry& b) {
    const int ra = kindRank(a.kind);
    const int rb = kindRank(b.kind);
    if (ra != rb) return ra < rb;
    return a.name < b.name;
}

} // namespace

WalkResult walkChildren(platform::git::Repo* repo,
                        const std::filesystem::path& workdir,
                        const std::string& dirRelUtf8) {
    WalkResult result;
    std::vector<FsEntry>& out = result.entries;
    const std::filesystem::path dir =
        dirRelUtf8.empty() ? workdir
                           : workdir / platform::git::utf8ToPath(dirRelUtf8);
    std::error_code ec;
    std::filesystem::directory_iterator it(dir, ec);
    if (ec) {
        result.ok = false;
        result.permission = ec == std::errc::permission_denied ||
                            ec == std::errc::operation_not_permitted;
        result.message = ec.message();
        return result;
    }
    result.ok = true;
    // ignore 判定延后成一次批量（bug#607）：逐条目 git check-ignore 是 N 次子进程，
    // 200 文件目录 ~1.7s 卡单 worker。symlink 目录/子仓库按原语义不判 ignore，
    // 故只把「普通目录/文件」行进 probe 表，drop 位按 out 下标回填。
    std::vector<std::string> ignoreProbe;
    std::vector<size_t> ignoreIdx;
    for (; it != std::filesystem::directory_iterator(); it.increment(ec)) {
        if (ec) break;  // 迭代中途失败：已收条目照常返回，剩余靠重试补
        ec.clear();
        const std::filesystem::path entryPath = it->path();
        const std::string name = platform::git::pathToUtf8(entryPath.filename());
        // 相对 workdir POSIX 路径（UTF-8 通道，F-10③ 禁窄构造）
        std::string rel = dirRelUtf8.empty() ? name : dirRelUtf8 + "/" + name;
        const bool isDir = it->is_directory(ec);
        if (ec) {
            ec.clear();
            continue;  // 竞态删除等：跳过该条目
        }
        // 根层 .git 管理目录恒隐藏
        if (dirRelUtf8.empty() && name == ".git") continue;

        FsEntry row;
        row.name = name;
        row.relPath = rel;

        if (isDir) {
            // symlink 目录不跟随（spec §7 树·子层边界）：按叶节点展示
            std::error_code symEc;
            const bool isSymlink = std::filesystem::is_symlink(
                std::filesystem::symlink_status(entryPath, symEc));
            if (isSymlink) {
                row.kind = EntryKind::File;
                out.push_back(std::move(row));
                continue;
            }
            // 子仓库：目录内含 .git（目录或 worktree 文件均算）→ 禁展开降级（F-12）
            std::error_code subEc;
            const bool isSubrepo =
                std::filesystem::exists(entryPath / ".git", subEc);
            if (isSubrepo) {
                row.kind = EntryKind::Subrepo;
                out.push_back(std::move(row));
                continue;
            }
            row.kind = EntryKind::Directory;
        } else {
            row.kind = EntryKind::File;
        }
        if (repo != nullptr) {
            ignoreIdx.push_back(out.size());
            ignoreProbe.push_back(rel);
        }
        out.push_back(std::move(row));
    }
    // ignore 过滤（git 权威判定；判定失败按未忽略放行——宁可多显不少显）
    if (repo != nullptr && !ignoreProbe.empty()) {
        auto ignored = repo->ignoredPaths(ignoreProbe);
        if (ignored.isOk()) {
            const std::unordered_set<std::string> ignoredSet(
                ignored.value().begin(), ignored.value().end());
            size_t write = 0;
            // ignoreIdx 与 out 下标按插入序一一对应；被忽略项就地前移删除
            std::vector<bool> drop(out.size(), false);
            for (size_t i = 0; i < ignoreProbe.size(); ++i) {
                if (ignoredSet.count(ignoreProbe[i]) != 0) drop[ignoreIdx[i]] = true;
            }
            for (size_t i = 0; i < out.size(); ++i) {
                // write == i 时不能走 std::move 自赋值（libc++ 基本串自移动赋值会清空）
                if (write != i) out[write] = std::move(out[i]);
                if (!drop[i]) ++write;  // 删除位不推进 write：被忽略项被后继覆盖，末尾截断
            }
            out.resize(write);
        }
    }
    std::sort(out.begin(), out.end(), entryLess);
    result.ok = true;
    return result;
}

} // namespace module::git::fs_walk
