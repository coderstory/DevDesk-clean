// tests/test_platform/test_terminal_workdir.cpp
// need328：mac 终端 spawn 目录传参链——resolveSpawnWorkDir 空值→$HOME、非空→原值。
// 端到端（设置目录→会话实际落盘 cwd）归打包态真机复测，此处锁纯函数解析语义。
// swift_bridge 为 mac 专用 TU（无 posix 兜底族），非 Apple 平台编空 TU（守卫先例
// 同 test_file_watcher.cpp）。
#if defined(__APPLE__)

#include "doctest.h"
#include "test_support.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

#include <filesystem>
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


#endif // __APPLE__