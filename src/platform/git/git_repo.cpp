// 生产 Repo 实现：走系统 git 可执行文件（ProcessRunner 同源），公共接口见
// git_repo.h（open / status / diff / isIgnored / blame）。
//
// 行为契约（口径见 git_repo.h）：
//   status：porcelain v1 -z，untracked 目录整体一条不递归、submodule 内部排除、
//           head→index 侧开 rename；ignored 不进 status；staged/unstaged 双侧同文件
//           出两条（X 列 = staged，Y 列 = unstaged）。
//   diff：raw -z 取 delta/路径/rename，patch 文本取 hunk/行；untracked 由 ls-files
//         单独枚举后与 tracked delta 合并按路径排序。
//   isIgnored：git check-ignore -q。
// 平台差异全部经 platform::systemProcessRunner()（三平台拆文件实现），业务代码零平台宏。
#include "platform/git/git_repo.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

#include "platform/git/git_paths.h"  // pathToUtf8 / utf8ToPath（UTF-8 通道复用）
#include "platform/process_runner.h"

namespace platform::git {

namespace {

constexpr long kGitTimeoutMs = 30000;
// 空树 OID（git 常量 4b825dc…）：unborn HEAD 时作为 diff 基准。
constexpr const char* kEmptyTreeOid = "4b825dc642cb6eb9a060e54bf8d69288fbee4904";

struct GitRun {
    int exitCode = -1;
    std::string out;
    std::string err;
};

// 跑一条 git 子命令。workdir 经 `git -C <dir>` 传入而非 runner 的 cwd 参数：
// macOS ProcessRunner 在 cwd 非空时用**进程级 chdir** 实现（process_runner_macos.cpp
// 注明「调用方保证单线程」），本后端在 GitWorker 后台线程 spawn，进程级 chdir 会与主
// 线程的 getcwd 竞争、把进程 cwd 搅成悬垂目录（实测：与 agent fs 用例同跑时 fs 全部
// getcwd failed）。`-C` 只改子进程工作目录，线程安全、三平台一致。
// --no-optional-locks：禁 git 隐式刷新/回写 index（status/diff 默认会在 stat cache
// 落后时写 .git/index）。FileWatcher 靠 index mtime 判定是否自触发——见 test_git_threads
// 恒 mtime 断言。
core::Result<GitRun> runGit(const std::string& workdir, std::vector<std::string> args) {
    std::vector<std::string> argv;
    argv.reserve(args.size() + 4);
    argv.push_back("git");
    argv.push_back("--no-optional-locks");
    argv.push_back("-C");
    argv.push_back(workdir);
    for (auto& a : args) argv.push_back(std::move(a));
    auto r = platform::systemProcessRunner()(argv, "", "", kGitTimeoutMs);
    if (r.isFail()) return core::Result<GitRun>::fail(r.errorCode(), r.errorMessage());
    GitRun out;
    out.exitCode = r.value().exitCode;
    out.out = std::move(r.value().stdoutText);
    out.err = std::move(r.value().stderrText);
    return core::Result<GitRun>::ok(std::move(out));
}

// 去掉尾部 '\n'/'\r'（content 不含行尾换行）。
std::string trimEol(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}

// 首尾空白裁掉（git 版本/路径输出容错）
std::string trimSpace(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}

// ---- status ----

StatusKind kindFromIndexChar(char c) {
    switch (c) {
        case 'A': return StatusKind::New;
        case 'D': return StatusKind::Deleted;
        case 'R': case 'C': return StatusKind::Renamed;
        default: return StatusKind::Modified;  // M / T
    }
}

StatusKind kindFromWorkdirChar(char c) {
    switch (c) {
        case 'D': return StatusKind::Deleted;
        default: return StatusKind::Modified;  // M / T
    }
}

bool isConflictPair(char x, char y) {
    if (x == 'U' || y == 'U') return true;
    // DD / AA 也是 unmerged
    return (x == 'D' && y == 'D') || (x == 'A' && y == 'A');
}

core::Result<StatusSnapshot> parseStatus(const std::string& raw) {
    StatusSnapshot snapshot;
    // -z 记录：`XY <path>\0`，rename/copy 时随后再跟一个 `<oldpath>\0`
    size_t i = 0;
    while (i < raw.size()) {
        size_t end = raw.find('\0', i);
        if (end == std::string::npos) end = raw.size();
        const std::string rec = raw.substr(i, end - i);
        i = end + 1;
        if (rec.size() < 4) continue;  // XY + 空格 + 至少 1 字符路径
        const char x = rec[0];
        const char y = rec[1];
        std::string path = rec.substr(3);
        std::string oldPath;
        if (x == 'R' || x == 'C' || y == 'R' || y == 'C') {
            size_t oend = raw.find('\0', i);
            if (oend == std::string::npos) oend = raw.size();
            oldPath = raw.substr(i, oend - i);
            i = oend + 1;
        }
        if (isConflictPair(x, y)) {
            snapshot.entries.push_back({std::move(path), StatusKind::Modified, false, {}});
            continue;
        }
        // staged 侧（head→index）：X 非空格/'?' 时出一条
        if (x != ' ' && x != '?') {
            StatusEntry e{path, kindFromIndexChar(x), true, {}};
            if (e.kind == StatusKind::Renamed) e.oldPath = oldPath;
            snapshot.entries.push_back(std::move(e));
        }
        // unstaged 侧（index→workdir）：Y 非空格时出一条
        if (y == '?') {
            snapshot.entries.push_back({std::move(path), StatusKind::Untracked, false, {}});
        } else if (y != ' ') {
            StatusEntry e{path, kindFromWorkdirChar(y), false, {}};
            if (e.kind == StatusKind::Renamed) e.oldPath = oldPath;
            snapshot.entries.push_back(std::move(e));
        }
    }
    // 统一排序：git status 是「tracked 组 + untracked 组」分块序，这里按路径字节序
    // 全量重排。stable 保同文件 staged 在前、unstaged 在后（双侧条目相邻）。
    std::stable_sort(snapshot.entries.begin(), snapshot.entries.end(),
                     [](const StatusEntry& a, const StatusEntry& b) { return a.path < b.path; });
    return core::Result<StatusSnapshot>::ok(std::move(snapshot));
}

// ---- 工作区侧 rename 补偿 ----
// git CLI 的 status/diff 只做 head→index 侧配对；工作区侧（未暂存 mv）恒出
// 「D 旧名 + ?? 新名」两条。libgit2 时代由 GIT_STATUS_OPT_RENAMES_INDEX_TO_WORKDIR
// 提供该配对，是列表 R 徽标与「旧名 → 新名」tooltip 在未暂存态的唯一来源
//（F-06②），故在 CLI 输出上补一层：删除条目与 untracked 文件按相似度配对，
// 阈值 50%（libgit2 默认），命中合并为单条 unstaged Renamed(oldPath=旧名)。
// diff() 不补偿：libgit2 的 diff 本身也不配对工作区侧，保持两侧同口径。

constexpr std::size_t kRenameMaxFileBytes = 4u << 20;  // 单文件 4MiB 上限（大文件不读）
// shortcut: 64 对；单次 status 出现 >64 个 deleted×untracked 组合时整体退回 CLI 口径
// （D + ?? 两条），不逐文件读盘。触发条件=大搬迁面（如换目录批量移动）且测到 status
// 耗时回退；届时改为按路径前缀分桶再配对。
constexpr std::size_t kRenameMaxPairs = 64;

std::uint64_t fnv1a(std::string_view s) {
    std::uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

// 行级相似度：2 × 相同行字节数 / 两侧总字节数。同内容 = 1.0，无共同行 = 0。
// 用行哈希做多集匹配（不要求行序一致），对「行内小改」与「整块移动」都稳。
double lineSimilarity(std::string_view a, std::string_view b) {
    if (a.empty() || b.empty()) return a == b ? 1.0 : 0.0;
    auto tally = [](std::string_view s, std::unordered_map<std::uint64_t, std::size_t>& out) {
        std::size_t pos = 0;
        while (pos < s.size()) {
            const std::size_t nl = s.find('\n', pos);
            const std::size_t end = (nl == std::string_view::npos) ? s.size() : nl + 1;
            const std::string_view line = s.substr(pos, end - pos);
            out[fnv1a(line)] += line.size();
            pos = end;
        }
    };
    std::unordered_map<std::uint64_t, std::size_t> ta, tb;
    tally(a, ta);
    tally(b, tb);
    std::size_t matched = 0;
    for (const auto& [h, bytesA] : ta) {
        const auto it = tb.find(h);
        if (it != tb.end()) matched += std::min(bytesA, it->second);
    }
    return 2.0 * static_cast<double>(matched) /
           static_cast<double>(a.size() + b.size());
}

// 读 index 里的 blob（已从工作区删除的文件内容只能从 index 取）。失败返回空。
std::string readIndexBlob(const std::string& cwd, const std::string& relPath) {
    auto r = runGit(cwd, {"cat-file", "blob", ":" + relPath});
    if (r.isFail() || r.value().exitCode != 0) return std::string();
    return r.value().out;
}

// 读工作区文件；目录/超限/打不开返回 false（不参与配对）。
bool readWorkdirFile(const std::filesystem::path& full, std::string& out) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(full, ec) || ec) return false;
    const auto size = std::filesystem::file_size(full, ec);
    if (ec || size > kRenameMaxFileBytes) return false;
    std::ifstream in(full, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

void pairWorkdirRenames(const std::filesystem::path& workdir, StatusSnapshot& snap) {
    std::vector<std::size_t> deleted;
    std::vector<std::size_t> untracked;
    for (std::size_t i = 0; i < snap.entries.size(); ++i) {
        const StatusEntry& e = snap.entries[i];
        if (e.staged) continue;  // staged 侧已由 git 配对
        if (e.kind == StatusKind::Deleted) {
            deleted.push_back(i);
        } else if (e.kind == StatusKind::Untracked && !e.path.empty() &&
                   e.path.back() != '/') {  // untracked 目录条目（尾 '/'）不参与
            untracked.push_back(i);
        }
    }
    if (deleted.empty() || untracked.empty()) return;
    if (deleted.size() * untracked.size() > kRenameMaxPairs) return;

    const std::string cwd = pathToUtf8(workdir);
    std::vector<bool> used(untracked.size(), false);
    std::vector<std::pair<std::size_t, std::size_t>> pairs;  // (deleted idx, untracked idx)
    for (std::size_t di : deleted) {
        const std::string& oldRel = snap.entries[di].path;
        const std::string oldBlob = readIndexBlob(cwd, oldRel);
        if (oldBlob.empty()) continue;
        const bool oldBinary = oldBlob.find('\0') != std::string::npos;
        int best = -1;
        for (std::size_t ui = 0; ui < untracked.size(); ++ui) {
            if (used[ui]) continue;
            std::string newContent;
            if (!readWorkdirFile(workdir / utf8ToPath(snap.entries[untracked[ui]].path),
                                 newContent)) {
                continue;
            }
            if (oldBinary || newContent.find('\0') != std::string::npos) {
                if (oldBlob != newContent) continue;
            } else if (lineSimilarity(oldBlob, newContent) < 0.5) {
                continue;
            }
            best = static_cast<int>(ui);
            break;
        }
        if (best >= 0) {
            used[static_cast<std::size_t>(best)] = true;
            pairs.emplace_back(di, untracked[static_cast<std::size_t>(best)]);
        }
    }
    if (pairs.empty()) return;

    std::vector<bool> drop(snap.entries.size(), false);
    std::vector<StatusEntry> merged;
    merged.reserve(snap.entries.size());
    for (const auto& [di, ui] : pairs) {
        drop[di] = true;
        drop[ui] = true;
        merged.push_back({snap.entries[ui].path, StatusKind::Renamed, false,
                          snap.entries[di].path});
    }
    std::vector<StatusEntry> out;
    out.reserve(snap.entries.size());
    for (std::size_t i = 0; i < snap.entries.size(); ++i) {
        if (!drop[i]) out.push_back(std::move(snap.entries[i]));
    }
    for (auto& e : merged) out.push_back(std::move(e));
    std::stable_sort(out.begin(), out.end(),
                     [](const StatusEntry& a, const StatusEntry& b) { return a.path < b.path; });
    snap.entries = std::move(out);
}

// ---- diff ----
// 行号推进：按**内容里的 '\n' 个数**推进。关键：文件末行缺换行（patch 文本后跟
// "\ No newline at end of file"）时该行内容不含 '\n'，行号推进 0——不能按「每行 +1」，
// 否则缺尾换行文件行号漂移。
struct LineCursor {
    int oldNo = 0;
    int newNo = 0;
};

int countNewlines(const std::string& raw) {
    int n = 0;
    for (char c : raw) if (c == '\n') ++n;
    return n;
}

// origin 语义：'+'/DEL_EOFNL('<') 只推进 new；'-'/ADD_EOFNL('>') 只推进 old；
// ' '/CONTEXT_EOFNL('=') 双推进。
void pushLine(DiffHunk& cur, LineCursor& c, char origin, const std::string& raw) {
    const int n = countNewlines(raw);
    DiffLine dl;
    dl.origin = origin;
    if (origin == '+' || origin == '<') {
        dl.newNo = c.newNo;
        c.newNo += n;
    } else if (origin == '-' || origin == '>') {
        dl.oldNo = c.oldNo;
        c.oldNo += n;
    } else {
        dl.oldNo = c.oldNo;
        dl.newNo = c.newNo;
        c.oldNo += n;
        c.newNo += n;
    }
    dl.content = trimEol(raw);  // 只剥尾部 \r/\n
    cur.lines.push_back(std::move(dl));
}

// 解析单个 patch 段（hunk 与行）；不解析路径（路径以 raw 为准）。
void parsePatchSection(const std::string& text, size_t begin, size_t end, DiffPatch& p,
                       bool& binary) {
    // 先切行（保留各行文本）
    std::vector<std::string> lines;
    size_t pos = begin;
    while (pos < end) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos || nl >= end) {
            lines.push_back(text.substr(pos, end - pos));
            break;
        }
        lines.push_back(text.substr(pos, nl - pos));
        pos = nl + 1;
    }

    auto isNoEolMarker = [&](size_t idx) {
        return idx < lines.size() && !lines[idx].empty() && lines[idx][0] == '\\' &&
               lines[idx].rfind("\\ No newline at end of file", 0) == 0;
    };

    enum State { kHeader, kHunk } state = kHeader;
    DiffHunk cur;
    LineCursor cur2;
    char lastOrigin = 0;
    auto flushHunk = [&] {
        if (state == kHunk && !cur.header.empty()) p.hunks.push_back(std::move(cur));
        cur = DiffHunk{};
    };
    for (size_t idx = 0; idx < lines.size(); ++idx) {
        const std::string& line = lines[idx];
        if (line.rfind("diff --git ", 0) == 0) {
            if (idx == 0) continue;  // 段首行是自身边界，跳过；其后出现 = 越界兜底
            break;
        }
        if (line.rfind("Binary files ", 0) == 0 || line.rfind("GIT binary patch", 0) == 0) {
            binary = true;
            continue;
        }
        if (line.rfind("@@ ", 0) == 0) {
            flushHunk();
            state = kHunk;
            cur.header = line + "\n";
            int a = 0, b = 1, c = 0, d = 1;
            const char* s = line.c_str() + 3;
            // 区间数字本身非负；'-'/'+' 是 old/new 区间前缀（不是符号位）
            auto scanInt = [](const char*& q, int& out) {
                long v = 0;
                const char* st = q;
                while (*q >= '0' && *q <= '9') { v = v * 10 + (*q - '0'); ++q; }
                if (q == st) return false;
                out = static_cast<int>(v);
                return true;
            };
            if (*s == '-') ++s;
            scanInt(s, a);
            if (*s == ',') { ++s; scanInt(s, b); }
            while (*s == ' ') ++s;
            if (*s == '+') ++s;
            scanInt(s, c);
            if (*s == ',') { ++s; scanInt(s, d); }
            (void)b; (void)d;
            cur2.oldNo = a;
            cur2.newNo = c;
            lastOrigin = 0;
            continue;
        }
        if (state != kHunk || line.empty()) continue;

        const char origin = line[0];
        if (origin == ' ' || origin == '+' || origin == '-') {
            // 末行缺换行：下一行是 "\ No newline" 标记 → 本行内容是 line.substr(1) 无 '\n'
            const bool noEol = isNoEolMarker(idx + 1);
            const std::string raw = line.substr(1) + (noEol ? "" : "\n");
            pushLine(cur, cur2, origin, raw);
            lastOrigin = origin;
        } else if (origin == '\\') {
            // 该标记转成独立伪行 '>'/'<'/'='，content 原文
            // "\n\\ No newline at end of file\n"（trimEol 后保留前导 '\n'）
            const char pseudo = lastOrigin == '-' ? '>' : (lastOrigin == '+' ? '<' : '=');
            pushLine(cur, cur2, pseudo, "\n\\ No newline at end of file\n");
        }
    }
    flushHunk();
}

struct RawDelta {
    char status = 'M';
    std::string path;     // new path
    std::string oldPath;  // rename/copy 时旧名
};

std::vector<RawDelta> parseRaw(const std::string& raw) {
    std::vector<RawDelta> deltas;
    std::vector<std::string> toks;
    size_t start = 0;
    while (start <= raw.size()) {
        size_t end = raw.find('\0', start);
        if (end == std::string::npos) end = raw.size();
        if (start < end) toks.push_back(raw.substr(start, end - start));
        if (end == raw.size()) break;
        start = end + 1;
    }
    size_t i = 0;
    while (i < toks.size()) {
        const std::string& hdr = toks[i++];
        if (hdr.empty() || hdr[0] != ':') continue;
        // :<oldmode> <newmode> <oldsha> <newsha> <status...>
        std::vector<std::string> f;
        size_t s = 1;
        while (s <= hdr.size()) {
            size_t sp = hdr.find(' ', s);
            if (sp == std::string::npos) sp = hdr.size();
            f.push_back(hdr.substr(s, sp - s));
            if (sp == hdr.size()) break;
            s = sp + 1;
        }
        if (f.size() < 5) continue;
        RawDelta d;
        d.status = f[4].empty() ? 'M' : f[4][0];
        if (d.status == 'R' || d.status == 'C') {
            if (i + 1 < toks.size()) { d.oldPath = toks[i]; d.path = toks[i + 1]; i += 2; }
            else if (i < toks.size()) { d.path = toks[i++]; d.oldPath = d.path; }
        } else {
            if (i < toks.size()) { d.path = toks[i++]; d.oldPath = d.path; }
        }
        deltas.push_back(std::move(d));
    }
    return deltas;
}

// 拆分 patch 文本为按 delta 顺序的段边界。
std::vector<std::pair<size_t, size_t>> splitPatchSections(const std::string& text) {
    std::vector<size_t> starts;
    size_t pos = 0;
    while (pos < text.size()) {
        if (text.compare(pos, 11, "diff --git ") == 0 &&
            (pos == 0 || text[pos - 1] == '\n')) {
            starts.push_back(pos);
        }
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    std::vector<std::pair<size_t, size_t>> out;
    for (size_t k = 0; k < starts.size(); ++k) {
        out.emplace_back(starts[k], k + 1 < starts.size() ? starts[k + 1] : text.size());
    }
    return out;
}

// untracked 枚举（文件或目录整体一条，路径带 '/' 表目录）。
std::vector<std::string> listUntracked(const std::string& cwd,
                                       const std::string& pathFilter) {
    std::vector<std::string> args{"ls-files", "--others", "--exclude-standard",
                                  "--directory", "-z"};
    if (!pathFilter.empty()) { args.push_back("--"); args.push_back(pathFilter); }
    auto r = runGit(cwd, std::move(args));
    if (r.isFail() || r.value().exitCode != 0) return {};
    std::vector<std::string> out;
    const std::string& raw = r.value().out;
    size_t start = 0;
    while (start < raw.size()) {
        size_t end = raw.find('\0', start);
        if (end == std::string::npos) end = raw.size();
        if (start < end) out.push_back(raw.substr(start, end - start));
        start = end + 1;
    }
    return out;
}

core::Result<DiffResult> buildDiff(const std::filesystem::path& workdir, DiffBasis basis,
                                   const std::string& pathFilter, const std::string& headRef) {
    const std::string cwd = pathToUtf8(workdir);
    const bool unborn = headRef.empty();

    std::string base;
    if (basis == DiffBasis::WorkdirToHead) {
        base = unborn ? std::string(kEmptyTreeOid) : headRef;
    } else if (basis == DiffBasis::TreeToIndex) {
        base = unborn ? std::string(kEmptyTreeOid) : headRef;
    } else {
        base.clear();
    }

    // raw 取结构（路径/rename），patch 取 hunk；两命令顺序一致，按序对齐。
    std::vector<std::string> rawArgs{"-c", "core.quotepath=false", "diff", "-M", "--raw", "-z"};
    std::vector<std::string> patchArgs{"-c", "core.quotepath=false", "diff", "-M",
                                       "--no-color", "--no-ext-diff", "--no-textconv"};
    auto addBase = [&](std::vector<std::string>& a) {
        if (basis == DiffBasis::TreeToIndex) a.push_back("--cached");
        if (!base.empty()) a.push_back(base);
    };
    addBase(rawArgs);
    addBase(patchArgs);
    if (!pathFilter.empty()) {
        rawArgs.push_back("--"); rawArgs.push_back(pathFilter);
        patchArgs.push_back("--"); patchArgs.push_back(pathFilter);
    }

    auto rawR = runGit(cwd, rawArgs);
    if (rawR.isFail()) return core::Result<DiffResult>::fail(rawR.errorCode(), rawR.errorMessage());
    if (rawR.value().exitCode != 0) {
        return core::Result<DiffResult>::fail(core::ErrorCode::Internal,
                                              "git diff --raw 失败: " + trimSpace(rawR.value().err));
    }
    auto patchR = runGit(cwd, patchArgs);
    if (patchR.isFail()) return core::Result<DiffResult>::fail(patchR.errorCode(), patchR.errorMessage());
    if (patchR.value().exitCode != 0) {
        return core::Result<DiffResult>::fail(core::ErrorCode::Internal,
                                              "git diff 失败: " + trimSpace(patchR.value().err));
    }

    const auto deltas = parseRaw(rawR.value().out);
    const auto sections = splitPatchSections(patchR.value().out);
    const bool aligned = deltas.size() == sections.size();

    DiffResult result;
    result.patches.reserve(deltas.size() + 8);
    for (size_t i = 0; i < deltas.size(); ++i) {
        const RawDelta& d = deltas[i];
        DiffPatch p;
        p.oldPath = d.oldPath;
        p.newPath = d.path;
        p.isUntracked = false;
        bool binary = false;
        if (aligned && i < sections.size()) {
            parsePatchSection(patchR.value().out, sections[i].first, sections[i].second, p,
                              binary);
        }
        p.binary = binary;
        result.patches.push_back(std::move(p));
    }

    // untracked：TreeToIndex 基准不比工作区；其余两基准追加 untracked 条目
    if (basis != DiffBasis::TreeToIndex) {
        for (const auto& rel : listUntracked(cwd, pathFilter)) {
            DiffPatch p;
            p.oldPath = rel;
            p.newPath = rel;
            p.isUntracked = true;
            result.patches.push_back(std::move(p));
        }
    }

    // 按路径字节序对合并结果重排
    std::stable_sort(result.patches.begin(), result.patches.end(),
                     [](const DiffPatch& a, const DiffPatch& b) {
                         return a.newPath < b.newPath;
                     });
    return core::Result<DiffResult>::ok(std::move(result));
}

// ---- 仓库头解析 ----

// HEAD 可解析 → 返回 "HEAD" 交给 git diff HEAD；unborn → 空串（调用方换空树基准）。
// 用 "HEAD" 而非 commit oid：git diff HEAD 对 worktree 语义直接（且免二次解析）。
core::Result<std::string> resolveHead(const std::string& cwd) {
    auto r = runGit(cwd, {"rev-parse", "--verify", "-q", "HEAD"});
    if (r.isFail()) return core::Result<std::string>::fail(r.errorCode(), r.errorMessage());
    if (r.value().exitCode == 0) return core::Result<std::string>::ok("HEAD");
    if (r.value().exitCode == 1) return core::Result<std::string>::ok(std::string());
    // 其它退出码（非仓等）→ 上抛
    return core::Result<std::string>::fail(core::ErrorCode::Internal,
                                           "git rev-parse HEAD 失败: " + trimSpace(r.value().err));
}

} // namespace

struct Repo::Impl {
    std::filesystem::path workdir;
};

Repo::Repo(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Repo::~Repo() = default;

Repo::Repo(Repo&& other) noexcept = default;

Repo& Repo::operator=(Repo&& other) noexcept = default;

core::Result<Repo> Repo::open(const std::filesystem::path& dir) {
    std::error_code ec;
    const bool isDir = std::filesystem::is_directory(dir, ec);
    if (ec) {
        if (ec == std::errc::no_such_file_or_directory) {
            return core::Result<Repo>::fail(core::ErrorCode::FileNotFound,
                                            "目录不存在: " + pathToUtf8(dir));
        }
        return core::Result<Repo>::fail(core::ErrorCode::FilePermissionDenied,
                                        "无法访问目录: " + pathToUtf8(dir));
    }
    if (!isDir) {
        return core::Result<Repo>::fail(core::ErrorCode::ValidationError,
                                        "该目录不是 git 仓库: " + pathToUtf8(dir));
    }

    // NO_SEARCH 语义：toplevel 必须就是 dir 本身（在父仓内的子目录不算本仓）。
    const std::string cwd = pathToUtf8(dir);
    auto topR = runGit(cwd, {"rev-parse", "--show-toplevel"});
    if (topR.isFail()) return core::Result<Repo>::fail(topR.errorCode(), topR.errorMessage());
    if (topR.value().exitCode != 0) {
        return core::Result<Repo>::fail(
            core::ErrorCode::ValidationError,
            "该目录不是 git 仓库（" + trimSpace(topR.value().err) + "）");
    }
    const std::string top = trimSpace(topR.value().out);
    if (top.empty()) {
        // bare 仓等无工作区场景：v1 只读工作区，按非仓处理
        return core::Result<Repo>::fail(core::ErrorCode::ValidationError,
                                        "该目录不是 git 仓库: " + cwd);
    }
    std::error_code ec2;
    const auto dirCanon = std::filesystem::weakly_canonical(dir, ec2);
    if (ec2) return core::Result<Repo>::fail(core::ErrorCode::Internal,
                                             "路径解析失败: " + cwd);
    const auto topCanon = std::filesystem::weakly_canonical(utf8ToPath(top), ec2);
    if (ec2) return core::Result<Repo>::fail(core::ErrorCode::Internal,
                                             "仓根解析失败: " + top);
    if (dirCanon != topCanon) {
        return core::Result<Repo>::fail(core::ErrorCode::ValidationError,
                                        "该目录不是 git 仓库: " + cwd);
    }

    auto impl = std::make_unique<Impl>();
    // workdir 契约：UTF-8、'/' 分隔、无结尾 '/'。dir 已是仓根 → 直接回填输入形态
    //（与 open 入参 roundtrip 一致，见 test_git_raii/git_paths 的 workdir 断言）。
    std::filesystem::path wd = dir.lexically_normal();
    std::string wdStr = pathToUtf8(wd);
    if (!wdStr.empty() && wdStr.back() == '/') wdStr.pop_back();
    impl->workdir = utf8ToPath(wdStr);
    return core::Result<Repo>::ok(Repo(std::move(impl)));
}

const std::filesystem::path& Repo::workdir() const {
    return impl_->workdir;
}

core::Result<StatusSnapshot> Repo::status() {
    auto r = runGit(pathToUtf8(impl_->workdir),
                    {"-c", "status.renames=true", "status", "--porcelain=v1", "-z",
                     "--untracked-files=normal", "--ignore-submodules=all"});
    if (r.isFail()) return core::Result<StatusSnapshot>::fail(r.errorCode(), r.errorMessage());
    if (r.value().exitCode != 0) {
        return core::Result<StatusSnapshot>::fail(core::ErrorCode::Internal,
                                                  "git status 失败: " + trimSpace(r.value().err));
    }
    auto parsed = parseStatus(r.value().out);
    if (parsed.isFail()) return parsed;
    pairWorkdirRenames(impl_->workdir, parsed.value());
    return parsed;
}

core::Result<DiffResult> Repo::diff(DiffBasis basis, const std::string& pathFilter) {
    const std::string cwd = pathToUtf8(impl_->workdir);
    auto head = resolveHead(cwd);
    if (head.isFail()) return core::propagate<DiffResult>(head);
    return buildDiff(impl_->workdir, basis, pathFilter, head.value());
}

core::Result<bool> Repo::isIgnored(const std::string& path) {
    auto r = runGit(pathToUtf8(impl_->workdir), {"check-ignore", "-q", "--", path});
    if (r.isFail()) return core::Result<bool>::fail(r.errorCode(), r.errorMessage());
    if (r.value().exitCode == 0) return core::Result<bool>::ok(true);
    if (r.value().exitCode == 1) return core::Result<bool>::ok(false);
    return core::Result<bool>::fail(core::ErrorCode::Internal,
                                    "git check-ignore 失败: " + trimSpace(r.value().err));
}

// 批量 ignore 判定（bug#607）：一次 git 子进程取代逐条 check-ignore spawn。
// 多路径 `check-ignore -- p1 p2 …` 输出被忽略的路径子集，语义与逐条 `-q` 完全
// 一致（含目录判定）。不用 `ls-files --others --ignored --directory`：它把「含被
// 忽略内容的目录」整体报出（实测 嵌套/ 报而 嵌套 不报），与 check-ignore 不等价；
// 也不走 `--stdin`：执行器 stdin 写端在 macOS runner 下子进程等不到 EOF（实测超时）。
// core.quotepath=false：非 ASCII 路径原样 UTF-8 输出，否则被转义成 \xxx 对不上。
core::Result<std::vector<std::string>> Repo::ignoredPaths(
    const std::vector<std::string>& paths) {
    std::vector<std::string> ignored;
    if (paths.empty()) return core::Result<std::vector<std::string>>::ok({});
    std::vector<std::string> args{"-c", "core.quotepath=false",
                                  "check-ignore", "--"};
    for (const auto& p : paths) args.push_back(p);
    auto r = runGit(pathToUtf8(impl_->workdir), std::move(args));
    if (r.isFail()) {
        return core::Result<std::vector<std::string>>::fail(r.errorCode(),
                                                            r.errorMessage());
    }
    // 多路径模式：0 = 至少一个被忽略（输出即被忽略者）；1 = 全未忽略（无输出）
    if (r.value().exitCode != 0 && r.value().exitCode != 1) {
        return core::Result<std::vector<std::string>>::fail(
            core::ErrorCode::Internal,
            "git check-ignore 失败: " + trimSpace(r.value().err));
    }
    const std::string& raw = r.value().out;
    size_t start = 0;
    while (start < raw.size()) {
        const size_t end = raw.find('\n', start);
        if (end == std::string::npos) {
            ignored.push_back(raw.substr(start));
            break;
        }
        if (end > start) ignored.push_back(raw.substr(start, end - start));
        start = end + 1;
    }
    return core::Result<std::vector<std::string>>::ok(std::move(ignored));
}

core::Result<DiffResult> Repo::blame(const std::string& path) {
    (void)path;
    return core::Result<DiffResult>::fail(core::ErrorCode::NotImplemented,
                                          "blame 未实现（v1 留接口，PRD 非目标 2）");
}

} // namespace platform::git
