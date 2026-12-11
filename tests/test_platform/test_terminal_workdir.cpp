// need328：mac 终端 spawn 目录传参链——resolveSpawnWorkDir 空值→$HOME、非空→原值。
// 端到端（设置目录→会话实际落盘 cwd）归打包态真机复测，此处锁纯函数解析语义。
// swift_bridge 为 mac 专用 TU（无 posix 兜底族），非 Apple 平台编空 TU（守卫先例
// 同 test_file_watcher.cpp）。
#if defined(__APPLE__)

#include "doctest.h"
#include "test_support.h"

#include <chrono>
#include <cstring>
#include <fstream>

#include <unistd.h>

#include "platform/terminal/swift_bridge.h"

#include "platform/terminal/terminal_backend.h"

REGISTER_TEST(terminal_workdir_resolve,
              "terminal_workdir: spawn 目录解析——非空原值、空→$HOME（need328）", {
    // 非空 → 原值直传
    DOCTEST_REQUIRE_EQ(platform::resolveSpawnWorkDir("/tmp/devdesk-wd-check"),
                       std::string("/tmp/devdesk-wd-check"));
    // 空 → $HOME（读当前进程 env，不主动改写避免污染其它用例）
    const char* home = std::getenv("HOME");
    DOCTEST_REQUIRE(home != nullptr);
    DOCTEST_REQUIRE_EQ(platform::resolveSpawnWorkDir(""),
                       std::string(home));
    return true;
})

// 端到端（need328 验收：目录真实落盘）：真 spawn → 会话内 pwd 写文件 → 回读比对。
// 两分支各一次：非空目录落之、空 → $HOME。纯进程判据，无 UI 点击。
namespace {
// sanitizer 独立档整机慢化 2-10×（家族先例 ci-asan-wallclock-flakes：窗口型用例
// 专爆）→ 轮询窗口 ×5 加宽；常规档窗口不变防拖慢。CI ASan 档 flake（need348）
// 实证：usleep 被提前打断时迭代计数预算会坍缩（174ms 即挂），故预算按墙钟
// deadline 计——打断只烧掉一次睡眠，窗宽不受影响。
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(undefined_behavior_sanitizer)
#define TERMINAL_WD_TEST_SANITIZED 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__)
#define TERMINAL_WD_TEST_SANITIZED 1
#endif

// 轮询预算（墙钟 deadline）：sanitizer 档 25s，常规档 10s。
#if defined(TERMINAL_WD_TEST_SANITIZED)
constexpr int kTerminalPollBudgetMs = 25000;
#else
constexpr int kTerminalPollBudgetMs = 10000;
#endif

// 状态驱动轮询：读到期望值即过（断言条件满足，不空等）；轮询上限 = 墙钟
// deadline（耐心非阈值，禁缩短等待）。超时返回最后读到的非空内容供断言
// 输出诊断；从未写出则返回空。
std::string pollPwdOut(const std::string& path, const std::string& expected) {
#if defined(TERMINAL_WD_TEST_SANITIZED)
    constexpr int kPollBudgetMs = 25000; // sanitize 慢化档：5s × 5
#else
    constexpr int kPollBudgetMs = 5000;
#endif
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(kPollBudgetMs);
    std::string last;
    while (std::chrono::steady_clock::now() < deadline) {
        usleep(100000);
        std::ifstream f(path);
        std::string line;
        if (f && std::getline(f, line) && !line.empty()) {
            if (line == expected) return line;
            last = line; // 非期望内容：继续等（禁提前死），留给断言做诊断
        }
    }
    return last;
}

// 回滚区扫描：存在一行整行等于 needle（不含行尾 NUL；读失败的行跳过）。
bool hasScrollbackLine(platform::SwiftBridgeSession& s, const std::string& needle) {
    const int n = s.scrollbackCount();
    std::string line;
    for (int i = 0; i < n; ++i) {
        line.clear();
        if (s.scrollbackLineText(i, line) && line == needle) return true;
    }
    return false;
}
} // namespace

REGISTER_TEST(terminal_workdir_e2e_spawn_chdir,
              "terminal_workdir: 端到端——spawn 带目录会话 pwd 落之、空→$HOME（need328）", {
    std::filesystem::create_directories("/tmp/devdesk-wd-e2e");
    // macOS /tmp → /private/tmp 符号链接：chdir 后 shell pwd 打物理路径，断言用 canonical
    const std::string wd = std::filesystem::canonical("/tmp/devdesk-wd-e2e").string();
    const char* cmd = "pwd > /tmp/devdesk-wd-e2e/pwd.out; echo __WD_DONE__\n";

    // ① 非空目录 → 会话 cwd 落该目录
    {
        auto s = platform::SwiftBridgeSession::spawn("/bin/zsh", 24, 80, wd);
        DOCTEST_REQUIRE(s != nullptr);
        DOCTEST_REQUIRE(s->write(reinterpret_cast<const uint8_t*>(cmd),
                                 static_cast<int32_t>(std::strlen(cmd)), false));
        std::string got = pollPwdOut(wd + "/pwd.out", wd);
        DOCTEST_REQUIRE_EQ(got, wd);
        s->stop();
    }
    // ② 空目录 → 解析成 $HOME
    {
        std::filesystem::remove(wd + "/pwd.out"); // 清 ① 残留，防读到旧值误判
        const char* home = std::getenv("HOME");
        DOCTEST_REQUIRE(home != nullptr);
        const std::string homeCanon =
            std::filesystem::canonical(home).string();
        auto s = platform::SwiftBridgeSession::spawn("/bin/zsh", 24, 80, "");
        DOCTEST_REQUIRE(s != nullptr);
        DOCTEST_REQUIRE(s->write(reinterpret_cast<const uint8_t*>(cmd),
                                 static_cast<int32_t>(std::strlen(cmd)), false));
        std::string got = pollPwdOut(wd + "/pwd.out", homeCanon);
        DOCTEST_REQUIRE_EQ(got, homeCanon);
        s->stop();
    }
    return true;
})

// need330：设置面板 shell 裸名（"bash"）走 UI 真实入口 TerminalBackend::spawn——
// 上游 Spawn 要求绝对路径（executablePathNotAbsolute），裸名未解析 = 装机态 bash 会话
// 全灭。锁四象限的 bash 一对：裸名 spawn 可用 + {非空目录落之、空→$HOME}。
REGISTER_TEST(terminal_workdir_e2e_bash_bare_name,
              "terminal_workdir: bash 裸名经 backend spawn——目录落之/空→$HOME（need330）", {
    std::filesystem::create_directories("/tmp/devdesk-wd-e2e");
    const std::string wd = std::filesystem::canonical("/tmp/devdesk-wd-e2e").string();
    const char* cmd = "pwd > /tmp/devdesk-wd-e2e/pwd-bash.out; echo __WD_DONE__\n";
    const char* home = std::getenv("HOME");
    DOCTEST_REQUIRE(home != nullptr);
    const std::string homeCanon = std::filesystem::canonical(home).string();
    platform::TerminalSize size;
    size.rows = 24;
    size.cols = 80;

    // ① 裸名 "bash" + 非空目录 → 会话 cwd 落该目录
    {
        auto backend = platform::terminalBackendMac();
        auto spawned = backend->spawn("bash", size, wd);
        DOCTEST_REQUIRE(spawned.isOk());
        auto& h = spawned.value();
        DOCTEST_REQUIRE(h->write(reinterpret_cast<const uint8_t*>(cmd),
                                 static_cast<int32_t>(std::strlen(cmd)), false)
                            .isOk());
        std::string got = pollPwdOut(wd + "/pwd-bash.out", wd);
        DOCTEST_REQUIRE_EQ(got, wd);
        h->terminate();
    }
    // ② 裸名 "bash" + 空目录 → 解析成 $HOME
    {
        std::filesystem::remove(wd + "/pwd-bash.out");
        auto backend = platform::terminalBackendMac();
        auto spawned = backend->spawn("bash", size, "");
        DOCTEST_REQUIRE(spawned.isOk());
        auto& h = spawned.value();
        DOCTEST_REQUIRE(h->write(reinterpret_cast<const uint8_t*>(cmd),
                                 static_cast<int32_t>(std::strlen(cmd)), false)
                            .isOk());
        std::string got = pollPwdOut(wd + "/pwd-bash.out", homeCanon);
        DOCTEST_REQUIRE_EQ(got, homeCanon);
        h->terminate();
    }
    return true;
})


REGISTER_TEST(terminal_bridge_clamp,
              "terminal_bridge: 网格尺寸钳制到快照镜像上限（bug508）", {
    auto normal = platform::clampGridSize(24, 80);
    DOCTEST_CHECK_EQ(normal.rows, 24);
    DOCTEST_CHECK_EQ(normal.cols, 80);
    DOCTEST_CHECK_FALSE(normal.clamped);

    // 4K 外接屏 + 12px 字号：约 135 行 × 550 列——旧上限 200×60 会整帧丢弃
    auto wide = platform::clampGridSize(135, 550);
    DOCTEST_CHECK_EQ(wide.rows, 135);
    DOCTEST_CHECK_EQ(wide.cols, 550);
    DOCTEST_CHECK_FALSE(wide.clamped);

    // 超上限（6K/更小字号）→ 钳到 240×640 并标记
    auto huge = platform::clampGridSize(400, 900);
    DOCTEST_CHECK_EQ(huge.rows, 240);
    DOCTEST_CHECK_EQ(huge.cols, 640);
    DOCTEST_CHECK_TRUE(huge.clamped);

    // 下限兜底：非法 0/负值不产生空网格
    auto zero = platform::clampGridSize(0, 0);
    DOCTEST_CHECK_EQ(zero.rows, 1);
    DOCTEST_CHECK_EQ(zero.cols, 1);
    return true;
})

// need513：老板 2026-11-29 令「PS1 去掉 @hostname」——只做 mac zsh，会话内注入
//（ZDOTDIR overlay），不动 ~/.zshrc。此处锁纯函数产出的注入内容：POSIX 确定性断言，
// 不真起 shell（真机观感归打包态复测）。
REGISTER_TEST(terminal_prompt_trim_hostname_plan,
              "terminal_prompt: zsh overlay 注入内容——抹 %n@%m + 转发用户 rc（need513）", {
    const std::string exe = "/bin/zsh";
    const std::string real = "/Users/demo";
    const std::string overlay = "/tmp/devdesk-zsh-prompt-1234";

    const platform::ZshPromptOverlay plan =
        platform::planZshPromptOverlay(exe, real, overlay);

    // ① overlay 目录进方案（spawn 会以 ZDOTDIR 注入）
    DOCTEST_REQUIRE_EQ(plan.zdotDir, overlay);

    // ② .zshrc 必须转发用户真 rc（用户配置全保留：颜色/git 分支/alias）
    DOCTEST_CHECK(plan.zshrc.find("source '/Users/demo/.zshrc'") != std::string::npos);
    // ③ 必须抹 `%n@%m`（老板报的默认形态）与 `%n@%M`
    DOCTEST_CHECK(plan.zshrc.find("${PROMPT//'%n@%m'/}") != std::string::npos);
    DOCTEST_CHECK(plan.zshrc.find("${p//'%n@%M'/}") != std::string::npos);
    // ④ 必须挂 precmd 钩子：多数主题每次 precmd 重算 PROMPT，只抹一次会复原
    DOCTEST_CHECK(plan.zshrc.find("add-zsh-hook precmd __devdesk_trim_prompt_hostname") !=
                  std::string::npos);
    // ⑤ HISTFILE 收口：overlay 目录是临时的，历史不能写进去
    DOCTEST_CHECK(plan.zshrc.find("HISTFILE='/Users/demo/.zsh_history'") != std::string::npos);
    // ⑥ ZDOTDIR 复原成用户真值（会话内再起的 zsh 不再吃到 overlay）
    DOCTEST_CHECK(plan.zshrc.find("export ZDOTDIR='/Users/demo'") != std::string::npos);
    // ⑦ .zshenv 只转发、不含提示符逻辑（登录 shell 与子 zsh 都不改 PROMPT）
    DOCTEST_CHECK(plan.zshenv.find("source '/Users/demo/.zshenv'") != std::string::npos);
    DOCTEST_CHECK(plan.zshenv.find("PROMPT") == std::string::npos);

    // ⑧ 非 zsh 一律不注入（Windows pwsh 提示符是另一套语法，本卡不改）
    for (const char* other : {"/bin/bash", "/bin/sh", "/bin/dash", "/opt/homebrew/bin/pwsh"}) {
        const platform::ZshPromptOverlay none =
            platform::planZshPromptOverlay(other, real, overlay);
        DOCTEST_CHECK(none.zdotDir.empty());
        DOCTEST_CHECK(none.zshrc.empty());
    }
    // ⑨ 取不到用户配置根 → 不注入（绝不能生成 source 空路径的 rc）
    DOCTEST_CHECK(platform::planZshPromptOverlay(exe, "", overlay).zdotDir.empty());
    DOCTEST_CHECK(platform::planZshPromptOverlay(exe, real, "").zdotDir.empty());

    // ⑩ 路径含单引号/空格不破坏 rc 语法（zsh 单引号转义 '\''）
    const platform::ZshPromptOverlay tricky =
        platform::planZshPromptOverlay(exe, "/Users/o'brien dir", overlay);
    DOCTEST_REQUIRE_EQ(tricky.zdotDir, overlay);
    DOCTEST_CHECK(tricky.zshrc.find("source '/Users/o'\\''brien dir/.zshrc'") !=
                  std::string::npos);
    return true;
})

// need513：spawn 侧唯一入口 resolveZshPromptOverlay——断言「zsh 会带上 overlay、
// 其它 shell 不带」，并顺带验证 overlay 文件真能落盘且内容与方案一致。
REGISTER_TEST(terminal_prompt_trim_hostname_spawn_wiring,
              "terminal_prompt: spawn 前 overlay 落盘——zsh 注入 / 非 zsh 跳过（need513）", {
    const platform::ZshPromptOverlay zsh =
        platform::resolveZshPromptOverlay("/bin/zsh");
    // 本机必有 $HOME，故 zsh 分支必须真的产出注入（否则等于功能失效）
    DOCTEST_REQUIRE(!zsh.zdotDir.empty());
    DOCTEST_CHECK(zsh.zdotDir.find("devdesk-zsh-prompt-") != std::string::npos);

    // 落盘的两个文件真实存在且非空（zsh 启动时找不到 .zshrc = 用户配置全丢）
    for (const char* name : {".zshenv", ".zshrc"}) {
        std::string body;
        std::ifstream f(zsh.zdotDir + "/" + name);
        DOCTEST_REQUIRE(f.good());
        std::string line;
        while (std::getline(f, line)) body += line + "\n";
        DOCTEST_CHECK(!body.empty());
    }
    {
        std::ifstream f(zsh.zdotDir + "/.zshrc");
        std::string body;
        std::string line;
        while (std::getline(f, line)) body += line + "\n";
        DOCTEST_CHECK(body.find("__devdesk_trim_prompt_hostname") != std::string::npos);
    }

    // 非 zsh → 空方案（不写盘、不注入）
    DOCTEST_CHECK(platform::resolveZshPromptOverlay("/bin/bash").zdotDir.empty());
    return true;
})

// need513 端到端：真 zsh 起来后 PROMPT 里不再有 `%n@%m`，且用户 rc 的 alias 仍在
//（证明 overlay 是「叠加」而不是「替换」用户配置）。用隔离假 HOME 造 rc，不读开发者真实 rc。
REGISTER_TEST(terminal_prompt_trim_hostname_e2e,
              "terminal_prompt: 端到端——zsh 会话 PROMPT 无 %n@%m 且用户 rc 生效（need513）", {
    const std::string fakeHome = "/tmp/devdesk-prompt-e2e-home";
    const std::string out = "/tmp/devdesk-prompt-e2e.out";
    std::filesystem::create_directories(fakeHome);
    std::filesystem::remove(out);
    {
        std::ofstream rc(fakeHome + "/.zshrc");
        DOCTEST_REQUIRE(rc.good());
        rc << "PROMPT='%n@%m %1~ %# '\n"
              "alias devdesk_e2e_alias='echo ok'\n";
    }
    // 子进程 HOME 指到假 HOME：overlay 内烘焙的 rc 路径与 spawn 侧解析同源
    const std::string savedHome = std::getenv("HOME") ? std::getenv("HOME") : "";
    ::setenv("HOME", fakeHome.c_str(), 1);
    auto s = platform::SwiftBridgeSession::spawn("/bin/zsh", 24, 80, fakeHome);
    ::setenv("HOME", savedHome.c_str(), 1);
    DOCTEST_REQUIRE(s != nullptr);

    const std::string cmd =
        "print -r -- \"PS:[$PROMPT]:\" > /tmp/devdesk-prompt-e2e.out; "
        "print -r -- \"AL:[$(alias devdesk_e2e_alias 2>/dev/null)]:\" >> "
        "/tmp/devdesk-prompt-e2e.out; "
        "echo __DONE__\n";
    DOCTEST_REQUIRE(s->write(reinterpret_cast<const uint8_t*>(cmd.c_str()),
                             static_cast<int32_t>(cmd.size()), false));

    std::string body;
    for (int i = 0; i < 100 && body.find("AL:[") == std::string::npos; ++i) {
        usleep(100000);
        body.clear();
        std::ifstream f(out);
        std::string line;
        while (std::getline(f, line)) body += line + "\n";
    }
    s->stop();

    DOCTEST_CHECK_MESSAGE(body.find("%n@%m") == std::string::npos,
                          std::string("PROMPT 仍含 %n@%m：") + body);
    DOCTEST_CHECK_MESSAGE(body.find("devdesk_e2e_alias='echo ok'") != std::string::npos,
                          std::string("用户 rc 的 alias 未生效（overlay 替换而非叠加）：") + body);
    DOCTEST_CHECK_MESSAGE(body.find("%1~") != std::string::npos,
                          std::string("目录段 %1~ 丢失（老板只要去掉 @hostname）：") + body);
    return true;
})

// P1：选区文本旧实现固定 8K 缓冲，整屏×多行选区（>8K）静默失败。本用例真会话说
// 「清屏 + 40 行 × 250 列 x」，选满这 40 行查长后完整拷回（10039 字节 = 40*250+39）。
// 行起点按内容探测（用户 rc 的 preexec 可能插行），不钉绝对行号。
REGISTER_TEST(terminal_bridge_selection_large,
              "terminal_bridge: 大选区（>8K）完整拷回，不再固定 8K 截断", {
    auto s = platform::SwiftBridgeSession::spawn("/bin/zsh", 50, 300, "");
    DOCTEST_REQUIRE(s != nullptr);
    const char* cmd =
        "printf '\\033[2J\\033[H'; for i in {1..40}; do "
        "printf 'x%.0s' {1..250}; printf '\\n'; done\n";
    DOCTEST_REQUIRE(s->write(reinterpret_cast<const uint8_t*>(cmd),
                             static_cast<int32_t>(std::strlen(cmd)), false));

    int32_t rows = 0, cols = 0, cursorRow = 0, cursorCol = 0;
    std::vector<platform::TerminalCell> cells;
    int firstX = -1;
    for (int i = 0; i < 200 && firstX < 0; ++i) {
        usleep(50000);
        if (!s->snapshotCells(&rows, &cols, &cursorRow, &cursorCol, cells)) continue;
        if (cols != 300) continue;
        for (int32_t r = 0; r + 39 < rows; ++r) {
            bool block = true;
            for (int32_t k = 0; k < 40 && block; ++k) {
                block = cells[static_cast<size_t>(r + k) * static_cast<size_t>(cols)].cp == 'x';
            }
            if (block) {
                firstX = r;
                break;
            }
        }
    }
    DOCTEST_REQUIRE_MESSAGE(firstX >= 0, "清屏后 40 行 x 未就绪");

    std::string sel;
    DOCTEST_REQUIRE(s->selectionText(firstX, 0, firstX + 39, 249, sel));
    const size_t expected = 40 * 250 + 39;  // 每行 250 字符 + 39 个换行
    DOCTEST_CHECK_EQ(sel.size(), expected);
    DOCTEST_CHECK(sel.size() > 8192);
    DOCTEST_CHECK_EQ(sel[0], 'x');
    DOCTEST_CHECK_EQ(sel[249], 'x');
    DOCTEST_CHECK_EQ(sel[250], '\n');
    DOCTEST_CHECK_EQ(sel.back(), 'x');
    s->stop();
    return true;
})

// P1：回滚读取按唤醒代际复用快照——新输出推进代际后行数/文本必须刷新（缓存不失效则
// 第二批内容永远读不到）。两批输出夹 2s 睡眠；断言只认「第二批独有」的整行 14，
// 且 14 后面必有 15..20 六行 → 必已滚入历史，不受提示符/回显行数影响。
REGISTER_TEST(terminal_bridge_scrollback_generation,
              "terminal_bridge: 回滚读取跨输出代际刷新快照（不读陈旧缓存）", {
    const auto waitLine = [](platform::SwiftBridgeSession& sess, const char* needle,
                             int budgetMs) {
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(budgetMs);
        while (std::chrono::steady_clock::now() < deadline) {
            if (hasScrollbackLine(sess, needle)) return true;
            usleep(50000);
        }
        return hasScrollbackLine(sess, needle);
    };

    auto s = platform::SwiftBridgeSession::spawn("/bin/zsh", 6, 80, "");
    DOCTEST_REQUIRE(s != nullptr);
    const char* cmd = "seq 1 10; sleep 2; seq 11 20\n";
    DOCTEST_REQUIRE(s->write(reinterpret_cast<const uint8_t*>(cmd),
                             static_cast<int32_t>(std::strlen(cmd)), false));

    DOCTEST_REQUIRE_MESSAGE(waitLine(*s, "4", kTerminalPollBudgetMs),
                            "首批输出未进回滚（seq 1 10 在 6 行屏应把 4 推入历史）");
    DOCTEST_CHECK_FALSE(hasScrollbackLine(*s, "14"));
    DOCTEST_CHECK_MESSAGE(waitLine(*s, "14", kTerminalPollBudgetMs),
                          "第二批输出后回滚未刷新（快照缓存跨代际未重取）");
    DOCTEST_CHECK(hasScrollbackLine(*s, "1"));
    s->stop();
    return true;
})


// 回看历史带样式（W3-A）：带色行滚入历史后 scrollbackRowCells 必须保 fg/attrs/宽度，
// 且与 scrollbackLineText 同编码（cell 拼出的文本逐行相等）；totalPushed 单调且
// >= 当前回滚行数（历史选区文档锚点 base = totalPushed - count）。
REGISTER_TEST(terminal_bridge_scrollback_cells,
              "terminal_bridge: 回滚行 cell 保样式且与行文本同编码（mac）", {
    auto s = platform::SwiftBridgeSession::spawn("/bin/zsh", 6, 80, "");
    DOCTEST_REQUIRE(s != nullptr);
    const char* cmd = "printf '\\033[31;1mCOLOURED\\033[0m\\n'; seq 1 10\n";
    DOCTEST_REQUIRE(s->write(reinterpret_cast<const uint8_t*>(cmd),
                             static_cast<int32_t>(std::strlen(cmd)), false));

    // 6 行屏 + 11 行输出：COLOURED 必被推入历史。按行文本定位（rc 提示符可插行）。
    int idx = -1;
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(kTerminalPollBudgetMs);
    while (std::chrono::steady_clock::now() < deadline) {
        const int n = s->scrollbackCount();
        std::string line;
        for (int i = 0; i < n && idx < 0; ++i) {
            line.clear();
            if (s->scrollbackLineText(i, line) && line == "COLOURED") idx = i;
        }
        if (idx >= 0) break;
        usleep(50000);
    }
    DOCTEST_REQUIRE_MESSAGE(idx >= 0, "COLOURED 未滚入回滚区");

    std::vector<platform::TerminalCell> cells;
    DOCTEST_REQUIRE(s->scrollbackRowCells(idx, cells));
    DOCTEST_REQUIRE(cells.size() >= 8);
    DOCTEST_CHECK_EQ(cells[0].cp, uint32_t('C'));
    DOCTEST_CHECK_EQ(cells[0].fg, 0x01000001u); // 索引红（ANSI 31）
    DOCTEST_CHECK(cells[0].attrs != 0);          // 粗体
    DOCTEST_CHECK_EQ(cells[0].width, uint8_t(1));

    // 同编码：cell 拼出的文本与 scrollbackLineText 完全一致
    std::string fromCells;
    for (const platform::TerminalCell& c : cells) {
        if (c.cp == 0) continue;
        fromCells.push_back(char(c.cp)); // 本行仅 ASCII
    }
    DOCTEST_CHECK_EQ(fromCells, std::string("COLOURED"));
    DOCTEST_CHECK(s->scrollbackTotalPushed() >= uint64_t(s->scrollbackCount()));
    DOCTEST_CHECK_FALSE(s->scrollbackRowCells(idx + 1000, cells));
    s->stop();
    return true;
})

// 大输出 + 分屏缩高（reflow）内容完整性：20x80 会话打 80 行 LINE-<n>，缩到 10 行
//（老板分屏场景）再长回 20 行。判据只看整行形态 LINE-<n> 的行号序列——提示符/回显
// 等杂行自动过滤。用户反馈「大输出后上滚缺段」「reflow 丢光标下方行」在此复现：
// 缺口/重复的行号必须原样写进失败消息，作为证据（本卡只取证，不改源码）。
namespace {

// 整行形态 "LINE-<十进制>" → 行号；其余返回 -1。
int parseLineNo(const std::string& text) {
    constexpr char kPrefix[] = "LINE-";
    constexpr size_t kPrefixLen = sizeof(kPrefix) - 1;
    if (text.size() <= kPrefixLen || text.compare(0, kPrefixLen, kPrefix) != 0) return -1;
    int n = 0;
    for (size_t i = kPrefixLen; i < text.size(); ++i) {
        if (text[i] < '0' || text[i] > '9') return -1;
        n = n * 10 + (text[i] - '0');
    }
    return n;
}

std::string trimRightSpaces(std::string s) {
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

// 阅读顺序的行文本：先回滚 0..n-1，再 frame 自上而下（includeFrame=false 只取回滚）。
// 跨两次桥调用可能跨代际，但用在本会话静止态（输出已收尾 / resize 后已轮询到目标行数）。
std::vector<std::string> readLines(platform::SwiftBridgeSession& s, bool includeFrame) {
    std::vector<std::string> lines;
    std::string line;
    const int n = s.scrollbackCount();
    for (int i = 0; i < n; ++i) {
        line.clear();
        if (s.scrollbackLineText(i, line)) lines.push_back(trimRightSpaces(std::move(line)));
    }
    if (includeFrame) {
        int32_t rows = 0, cols = 0, cursorRow = 0, cursorCol = 0;
        std::vector<platform::TerminalCell> cells;
        if (s.snapshotCells(&rows, &cols, &cursorRow, &cursorCol, cells)) {
            for (int32_t r = 0; r < rows; ++r) {
                line.clear();
                const platform::TerminalCell* row =
                    cells.data() + static_cast<size_t>(r) * static_cast<size_t>(cols);
                for (int32_t c = 0; c < cols; ++c) {
                    const uint32_t cp = row[c].cp;
                    if (cp == 0) break; // 空白/宽字占位
                    line.push_back(cp < 0x80 ? static_cast<char>(cp) : '?'); // 本卡输出纯 ASCII
                }
                lines.push_back(trimRightSpaces(std::move(line)));
            }
        }
    }
    return lines;
}

std::vector<int> numbersIn(const std::vector<std::string>& lines) {
    std::vector<int> nums;
    for (const std::string& line : lines) {
        const int n = parseLineNo(line);
        if (n >= 0) nums.push_back(n);
    }
    return nums;
}

bool hasLine(const std::vector<std::string>& lines, const std::string& needle) {
    for (const std::string& line : lines)
        if (line == needle) return true;
    return false;
}

// 行号序列完整性判定（空 = 通过）。expectedLast < 0 = 不校验末行（回滚只是前缀）。
// 失败描述列出具体缺口/重复/回退的 LINE 编号——本卡的红就是证据。
std::string sequenceProblem(const std::vector<int>& nums, int expectedLast) {
    if (nums.empty()) return "没有任何 LINE-<n> 行";
    std::string err;
    if (nums.front() != 0) err += " 首行是 LINE-" + std::to_string(nums.front()) + "（期望 LINE-0）";
    if (expectedLast >= 0 && nums.back() != expectedLast)
        err += " 末行是 LINE-" + std::to_string(nums.back()) + "（期望 LINE-" +
               std::to_string(expectedLast) + "）";
    for (size_t i = 1; i < nums.size(); ++i) {
        if (nums[i] == nums[i - 1]) {
            err += " 重复 LINE-" + std::to_string(nums[i]);
        } else if (nums[i] < nums[i - 1]) {
            err += " 顺序回退 LINE-" + std::to_string(nums[i - 1]) + "→LINE-" +
                   std::to_string(nums[i]);
        } else if (nums[i] != nums[i - 1] + 1) {
            err += " 缺口:";
            for (int k = nums[i - 1] + 1; k < nums[i]; ++k)
                err += " LINE-" + std::to_string(k);
        }
    }
    return err;
}

// 末 5 行（75..79）在阅读顺序中按序出现的判定描述（空 = 通过）。
std::string lastFiveProblem(const std::vector<std::string>& lines) {
    std::string err;
    size_t cursor = 0;
    for (int want = 75; want <= 79; ++want) {
        size_t pos = lines.size();
        for (size_t i = cursor; i < lines.size(); ++i) {
            if (parseLineNo(lines[i]) == want) {
                pos = i;
                break;
            }
        }
        if (pos == lines.size()) {
            err += " LINE-" + std::to_string(want) + " 缺失或乱序";
            continue;
        }
        cursor = pos + 1;
    }
    return err;
}

int32_t frameRows(platform::SwiftBridgeSession& s) {
    int32_t rows = 0, cols = 0, cursorRow = 0, cursorCol = 0;
    std::vector<platform::TerminalCell> cells;
    return s.snapshotCells(&rows, &cols, &cursorRow, &cursorCol, cells) ? rows : 0;
}

template <typename Fn>
bool pollUntil(Fn fn, int budgetMs) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(budgetMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (fn()) return true;
        usleep(50000);
    }
    return fn();
}

} // namespace

REGISTER_TEST(terminal_reflow_scrollback_integrity,
              "terminal_reflow: 大输出→缩高 10 行→回 20 行，LINE 行号连续不丢（真会话）", {
    auto s = platform::SwiftBridgeSession::spawn("/bin/zsh", 20, 80, "");
    DOCTEST_REQUIRE(s != nullptr);

    const char* cmd = "for i in {0..79}; do echo LINE-$i; done; echo __LINES_DONE__\n";
    DOCTEST_REQUIRE(s->write(reinterpret_cast<const uint8_t*>(cmd),
                             static_cast<int32_t>(std::strlen(cmd)), false));

    // ① 等 80 行全部打出且 >50 行滚入历史（末行 + done 标记双条件，不空等）。
    const bool settled = pollUntil(
        [&] {
            if (s->scrollbackCount() <= 50) return false;
            const std::vector<std::string> lines = readLines(*s, true);
            return hasLine(lines, "LINE-79") && hasLine(lines, "__LINES_DONE__");
        },
        kTerminalPollBudgetMs);
    DOCTEST_REQUIRE_MESSAGE(settled, "① 80 行输出未就绪（回滚 " +
                                         std::to_string(s->scrollbackCount()) + " 行）");
    {
        std::vector<int> sbNums = numbersIn(readLines(*s, false));
        const std::string sbProblem = sequenceProblem(sbNums, -1);
        DOCTEST_CHECK_MESSAGE(sbProblem.empty(), "① 回滚行号异常：" + sbProblem);
        const std::vector<std::string> all = readLines(*s, true);
        DOCTEST_CHECK_MESSAGE(hasLine(all, "LINE-0"),
                              "① LINE-0 不在回滚/frame 中（顶部已丢段）");
        const std::string tailProblem = lastFiveProblem(all);
        DOCTEST_CHECK_MESSAGE(tailProblem.empty(), "① 末 5 行不可见：" + tailProblem);
    }

    // ② 缩高到 10 行（分屏）：已滚入历史的内容与行号序列必须原样保留。
    s->resize(10, 80);
    DOCTEST_REQUIRE_MESSAGE(pollUntil([&] { return frameRows(*s) == 10; },
                                     kTerminalPollBudgetMs),
                            "② resize 到 10x80 未生效（frame rows=" +
                                std::to_string(frameRows(*s)) + "）");
    // 重排可能懒执行（等下一次输出才 fold）：以完整序列为静止判据，有损则等满预算后报证据。
    pollUntil(
        [&] {
            return sequenceProblem(numbersIn(readLines(*s, true)), 79).empty();
        },
        kTerminalPollBudgetMs);
    {
        const std::vector<std::string> all = readLines(*s, true);
        const std::vector<int> nums = numbersIn(all);
        const std::string problem = sequenceProblem(nums, 79);
        DOCTEST_CHECK_MESSAGE(problem.empty(),
                              "② 缩高 10 行后内容不完整（回滚 " +
                                  std::to_string(s->scrollbackCount()) + " 行, frame 10 行）：" +
                                  problem);
        for (int key : {0, 40, 79}) {
            const std::string needle = "LINE-" + std::to_string(key);
            DOCTEST_CHECK_MESSAGE(hasLine(all, needle),
                                  "② 关键行 " + needle + " 在回滚/frame 中均丢失");
        }
    }

    // ③ 长回 20 行：再次校验同一完整性（reflow 往返不产生缺口/重复）。
    s->resize(20, 80);
    DOCTEST_REQUIRE_MESSAGE(pollUntil([&] { return frameRows(*s) == 20; },
                                     kTerminalPollBudgetMs),
                            "③ resize 回 20x80 未生效（frame rows=" +
                                std::to_string(frameRows(*s)) + "）");
    pollUntil(
        [&] {
            return sequenceProblem(numbersIn(readLines(*s, true)), 79).empty();
        },
        kTerminalPollBudgetMs);
    {
        const std::vector<std::string> all = readLines(*s, true);
        const std::vector<int> nums = numbersIn(all);
        const std::string problem = sequenceProblem(nums, 79);
        DOCTEST_CHECK_MESSAGE(problem.empty(),
                              "③ 长回 20 行后内容不完整（回滚 " +
                                  std::to_string(s->scrollbackCount()) + " 行, frame 20 行）：" +
                                  problem);
        const std::string tailProblem = lastFiveProblem(all);
        DOCTEST_CHECK_MESSAGE(tailProblem.empty(), "③ 末 5 行不可见：" + tailProblem);
    }
    s->stop();
    return true;
})

// 光标下方内容场景：清屏 → 第 6 行 MARKER-TOP → 第 15 行 FOOTER-1..3 →
// 光标搬到第 8 行（屏中）。缩高/缩宽后 FOOTER（及 MARKER）必须仍能按序找到、不重。
// 缩宽档在第 10 行插 60 字符长行：40 列下必折成两行，强制走折行重排。
namespace {

// 末尾 exec cat：不让 zsh 回到提示符——ZLE 刷新提示符时会清掉光标下方内容（shell 行为，
// 会掩盖终端引擎的 reflow 判定）。cat 阻塞后光标停在原处，屏下内容才是引擎要保的东西。
constexpr const char* kSceneBelowCursor =
    "printf '\\033[2J\\033[6;1HMARKER-TOP\\n\\033[15;1HFOOTER-1\\nFOOTER-2\\nFOOTER-3\\n\\033[8;1H'; "
    "exec cat\n";
constexpr const char* kSceneBelowCursorWrapped =
    "printf '\\033[2J\\033[6;1HMARKER-TOP\\n\\033[10;1H'; printf 'W%.0s' {1..60}; "
    "printf '\\n\\033[15;1HFOOTER-1\\nFOOTER-2\\nFOOTER-3\\n\\033[8;1H'; exec cat\n";

int32_t frameCols(platform::SwiftBridgeSession& s) {
    int32_t rows = 0, cols = 0, cursorRow = 0, cursorCol = 0;
    std::vector<platform::TerminalCell> cells;
    return s.snapshotCells(&rows, &cols, &cursorRow, &cursorCol, cells) ? cols : 0;
}

// 阅读顺序中的出现次数与相对顺序判定（空 = 每段各出现一次且按传入顺序）。
// 缺/重复/顺序错逐条写出具体文本——红即取证。
std::string sequenceOfTextsProblem(const std::vector<std::string>& lines,
                                   const std::vector<std::string>& needles) {
    std::string err;
    size_t cursor = 0;
    for (const std::string& needle : needles) {
        int count = 0;
        size_t first = lines.size();
        for (size_t i = 0; i < lines.size(); ++i) {
            if (lines[i] != needle) continue;
            ++count;
            if (first == lines.size()) first = i;
        }
        if (count == 0) {
            err += " 缺 " + needle;
            continue;
        }
        if (count > 1) err += " 重复 " + needle + "×" + std::to_string(count);
        if (first < cursor) {
            err += " 顺序错 " + needle;
        } else {
            cursor = first + 1;
        }
    }
    return err;
}

// 发场景指令并等到全部文本在 frame+scrollback 中出现（稳定态才做 resize）。
bool drawMarkerScene(platform::SwiftBridgeSession& s, const char* cmd,
                     const std::vector<std::string>& needles) {
    if (!s.write(reinterpret_cast<const uint8_t*>(cmd),
                 static_cast<int32_t>(std::strlen(cmd)), false)) {
        return false;
    }
    return pollUntil(
        [&] {
            const std::vector<std::string> lines = readLines(s, true);
            for (const std::string& needle : needles)
                if (!hasLine(lines, needle)) return false;
            return true;
        },
        kTerminalPollBudgetMs);
}

} // namespace

REGISTER_TEST(terminal_reflow_below_cursor_shrink_rows,
              "terminal_reflow: 光标屏中+下方有内容，缩高 10 行——FOOTER 不丢不重（真会话）", {
    auto s = platform::SwiftBridgeSession::spawn("/bin/zsh", 20, 80, "");
    DOCTEST_REQUIRE(s != nullptr);
    const std::vector<std::string> sceneTexts = {"MARKER-TOP", "FOOTER-1", "FOOTER-2",
                                                 "FOOTER-3"};
    DOCTEST_REQUIRE_MESSAGE(drawMarkerScene(*s, kSceneBelowCursor, sceneTexts),
                            "场景未画出（第 6 行标记 / 第 15-17 行 FOOTER 缺失）");
    // 前置自检：缩前四段各一次且顺序正确，否则后续红与 reflow 无关。
    DOCTEST_REQUIRE_MESSAGE(sequenceOfTextsProblem(readLines(*s, true), sceneTexts).empty(),
                            "缩前场景异常：" + sequenceOfTextsProblem(readLines(*s, true), sceneTexts));

    s->resize(10, 80);
    DOCTEST_REQUIRE_MESSAGE(pollUntil([&] { return frameRows(*s) == 10; },
                                     kTerminalPollBudgetMs),
                            "resize 到 10x80 未生效（rows=" +
                                std::to_string(frameRows(*s)) + "）");
    // 内容若真被丢不会自愈：等满预算只为给懒 reflow 留余量，再落证据。
    const std::vector<std::string> footers = {"FOOTER-1", "FOOTER-2", "FOOTER-3"};
    pollUntil([&] { return sequenceOfTextsProblem(readLines(*s, true), footers).empty(); },
              kTerminalPollBudgetMs);
    const std::vector<std::string> lines = readLines(*s, true);
    const std::string problem = sequenceOfTextsProblem(lines, footers);
    DOCTEST_CHECK_MESSAGE(problem.empty(),
                          "缩高 10 行后光标下方 FOOTER 异常（回滚 " +
                              std::to_string(s->scrollbackCount()) + " 行）：" + problem);
    s->stop();
    return true;
})

REGISTER_TEST(terminal_reflow_below_cursor_shrink_cols,
              "terminal_reflow: 光标屏中+下方内容，缩宽 40 列折行再恢复——内容不丢不乱序（真会话）", {
    auto s = platform::SwiftBridgeSession::spawn("/bin/zsh", 20, 80, "");
    DOCTEST_REQUIRE(s != nullptr);
    const std::vector<std::string> sceneTexts = {"MARKER-TOP", "FOOTER-1", "FOOTER-2",
                                                 "FOOTER-3"};
    DOCTEST_REQUIRE_MESSAGE(drawMarkerScene(*s, kSceneBelowCursorWrapped, sceneTexts),
                            "场景未画出（第 6 行标记 / 第 15-17 行 FOOTER 缺失）");
    DOCTEST_REQUIRE_MESSAGE(sequenceOfTextsProblem(readLines(*s, true), sceneTexts).empty(),
                            "缩前场景异常：" + sequenceOfTextsProblem(readLines(*s, true), sceneTexts));

    s->resize(20, 40);
    DOCTEST_REQUIRE_MESSAGE(pollUntil([&] { return frameCols(*s) == 40; },
                                     kTerminalPollBudgetMs),
                            "resize 到 40 列未生效（cols=" +
                                std::to_string(frameCols(*s)) + "）");
    pollUntil([&] { return sequenceOfTextsProblem(readLines(*s, true), sceneTexts).empty(); },
              kTerminalPollBudgetMs);
    {
        const std::vector<std::string> lines = readLines(*s, true);
        const std::string problem = sequenceOfTextsProblem(lines, sceneTexts);
        DOCTEST_CHECK_MESSAGE(problem.empty(),
                              "缩宽 40 列折行后内容异常（回滚 " +
                                  std::to_string(s->scrollbackCount()) + " 行）：" + problem);
    }

    // 恢复 80 列：折行必须回卷，同一批内容仍各一次且顺序不变。
    s->resize(20, 80);
    DOCTEST_REQUIRE_MESSAGE(pollUntil([&] { return frameCols(*s) == 80; },
                                     kTerminalPollBudgetMs),
                            "resize 回 80 列未生效（cols=" +
                                std::to_string(frameCols(*s)) + "）");
    pollUntil([&] { return sequenceOfTextsProblem(readLines(*s, true), sceneTexts).empty(); },
              kTerminalPollBudgetMs);
    {
        const std::vector<std::string> lines = readLines(*s, true);
        const std::string problem = sequenceOfTextsProblem(lines, sceneTexts);
        DOCTEST_CHECK_MESSAGE(problem.empty(),
                              "恢复 80 列后内容异常（回滚 " +
                                  std::to_string(s->scrollbackCount()) + " 行）：" + problem);
    }
    s->stop();
    return true;
})

#endif // __APPLE__