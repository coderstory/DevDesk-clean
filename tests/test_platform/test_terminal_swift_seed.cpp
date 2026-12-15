// bug#667：mac 桥动态默认色链路——宿主播种（OSC 10/11 查询答实际值）+ 子进程
// OSC 11 改写读回（frame dyn 字段）+ takeFrameState 顺带取铃的补发。
// 查询应答本身（reportDynamicColor 读 state.dynamicColors）与帧读回同源：本用例
// 断言的 state 即应答源，等价锁定「答出的就是画出的」。非 Apple 平台编空 TU
//（守卫先例同 test_terminal_workdir.cpp）。
#if defined(__APPLE__)

#include "doctest.h"

#include <chrono>
#include <cstring>

#include <unistd.h>

#include "platform/terminal/swift_bridge.h"

namespace {

// 墙钟 deadline 轮询（禁空等）：gen 变化即返回 true，超时 false。
bool waitGeneration(platform::SwiftBridgeSession& s, int gen0, int budgetMs) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(budgetMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (s.pendingGeneration() != gen0) return true;
        usleep(100000);
    }
    return s.pendingGeneration() != gen0;
}

} // namespace

REGISTER_TEST(terminal_swift_seed_and_child_rewrite,
              "terminal swift bridge: 播种动态默认色 + 子进程 OSC 11 改写读回（bug#667）", {
    // 子进程输出 OSC 11 set 0x405060 + BEL（同批）：改写读回与 bell 补发一次验齐
    const char* cmd = "printf '\\033]11;rgb:40/50/60\\033\\\\\\a'\n";
    auto s = platform::SwiftBridgeSession::spawn("/bin/zsh", 24, 80, "");
    DOCTEST_REQUIRE(s != nullptr);

    // spawn 后播种（overrides 尚空 → 完整播种）：未改写态 = 播种值、flag=0
    s->setDefaultColors(0x123456, 0xF0E1D2, true);
    {
        platform::TerminalReadSnapshot snap;
        DOCTEST_REQUIRE(s->readSnapshot(snap));
        DOCTEST_CHECK_EQ(snap.frame.dynFg, 0x123456u);
        DOCTEST_CHECK_EQ(snap.frame.dynBg, 0xF0E1D2u);
        DOCTEST_CHECK_EQ(snap.frame.dynFgOverridden, 0);
        DOCTEST_CHECK_EQ(snap.frame.dynBgOverridden, 0);
    }

    const int gen0 = s->pendingGeneration();
    DOCTEST_REQUIRE(s->write(reinterpret_cast<const uint8_t*>(cmd),
                             static_cast<int32_t>(std::strlen(cmd)), false));
    DOCTEST_REQUIRE(waitGeneration(*s, gen0, 10000));

    // 子进程改写：bg 换子进程值 + flag=1；fg 未动（OSC 10 未发）保持播种值
    {
        platform::TerminalReadSnapshot snap;
        DOCTEST_REQUIRE(s->readSnapshot(snap));
        DOCTEST_CHECK_EQ(snap.frame.dynBg, 0x405060u);
        DOCTEST_CHECK_EQ(snap.frame.dynBgOverridden, 1);
        DOCTEST_CHECK_EQ(snap.frame.dynFg, 0x123456u);
        DOCTEST_CHECK_EQ(snap.frame.dynFgOverridden, 0);
    }

    // bell 补发：readSnapshot 走的 takeFrameState 把边沿转存，takeBell 取回一次一真
    DOCTEST_CHECK(s->takeBell());
    DOCTEST_CHECK_FALSE(s->takeBell());

    s->stop();
    return true;
})

#endif
