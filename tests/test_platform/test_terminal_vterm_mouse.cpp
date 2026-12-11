// platform::VtermCore 鼠标上报（DECSET 1000/1002/1003 跟踪 + libvterm SGR 编码）。
// 用例面：点击/拖动/自由移动/滚轮/关闭模式/多参合并形/跨 chunk/备屏 getter。
// 字节锁值 = libvterm mouse.c 编码（SGR）= `ESC [ < code ; col+1 ; row+1 M|m`，
// 坐标 0 基进、1 基出（列在前）；motion 码 32+ 为拖动、35 为无键移动、64/65 为滚轮。
#include "doctest.h"


#include "platform/terminal/terminal_vterm_core.h"

namespace {

void feed(platform::VtermCore& core, const std::string& s) {
    core.feed(reinterpret_cast<const uint8_t*>(s.data()), int32_t(s.size()), nullptr);
}

bool has(const std::string& reply, const char* needle) {
    return reply.find(needle) != std::string::npos;
}

} // namespace

REGISTER_TEST(vtermMouseClickSgr, "vterm core: 1000 点击 → SGR 上报（列在前，0 基进 1 基出）", {
    platform::VtermCore core(10, 20);
    DOCTEST_CHECK_FALSE(core.mouseReporting());
    feed(core, "\x1b[?1000h\x1b[?1006h");
    DOCTEST_CHECK(core.mouseReporting());

    std::string reply;
    core.mouseButton(3, 5, 0, true, &reply);  // 左上键按下 @ row=3 col=5（0 基）
    DOCTEST_CHECK(has(reply, "\x1b[<0;6;4M"));

    reply.clear();
    core.mouseButton(3, 5, 0, false, &reply);  // 松开：同码 + 'm'
    DOCTEST_CHECK(has(reply, "\x1b[<0;6;4m"));
    return true;
})

REGISTER_TEST(vtermMouseSilentWithoutMode, "vterm core: 未开鼠标模式零产出（含 4 参页面调用面）", {
    platform::VtermCore core(10, 20);
    std::string reply;
    core.mouseButton(1, 1, 0, true, &reply);
    DOCTEST_CHECK(reply.empty());
    core.mouseMove(2, 2, true, &reply);
    DOCTEST_CHECK(reply.empty());
    // 页面契约面（4 参、默认丢弃）：不得崩溃、不得产出可观测状态
    core.mouseButton(0, 0, 0, true);
    core.mouseMove(0, 0, false);
    DOCTEST_CHECK_FALSE(core.mouseReporting());
    return true;
})

REGISTER_TEST(vtermMouseDrag1002, "vterm core: 1002 按住拖动 → 32+x 报告，无键移动不报", {
    platform::VtermCore core(10, 20);
    feed(core, "\x1b[?1002h\x1b[?1006h");
    DOCTEST_CHECK(core.mouseReporting());

    std::string reply;
    core.mouseButton(3, 5, 0, true, &reply);  // 按下
    DOCTEST_CHECK(has(reply, "\x1b[<0;6;4M"));
    reply.clear();
    core.mouseMove(4, 6, true, &reply);  // 按住拖到 row=4 col=6
    DOCTEST_CHECK(has(reply, "\x1b[<32;7;5M"));
    reply.clear();
    core.mouseButton(4, 6, 0, false, &reply);  // 松开
    DOCTEST_CHECK(has(reply, "\x1b[<0;7;5m"));
    reply.clear();
    core.mouseMove(5, 7, false, &reply);  // 1002 只报拖动，无键移动零产出
    DOCTEST_CHECK(reply.empty());
    return true;
})

REGISTER_TEST(vtermMouseMove1003, "vterm core: 1003 自由移动 → 35 报告", {
    platform::VtermCore core(10, 20);
    feed(core, "\x1b[?1003h\x1b[?1006h");
    DOCTEST_CHECK(core.mouseReporting());
    std::string reply;
    core.mouseMove(1, 2, false, &reply);
    DOCTEST_CHECK(has(reply, "\x1b[<35;3;2M"));
    return true;
})

REGISTER_TEST(vtermMouseWheel, "vterm core: 滚轮 4/5 → SGR 64/65", {
    platform::VtermCore core(10, 20);
    feed(core, "\x1b[?1000h\x1b[?1006h");
    std::string reply;
    core.mouseButton(3, 5, 4, true, &reply);  // 上滚按下
    DOCTEST_CHECK(has(reply, "\x1b[<64;6;4M"));
    reply.clear();
    // 滚轮抬手不产出（xterm/mac 桥同语义；libvterm 会编码出 Mm 双发，已在入口拦住）
    core.mouseButton(3, 5, 4, false, &reply);
    DOCTEST_CHECK(reply.empty());
    reply.clear();
    core.mouseButton(3, 5, 5, true, &reply);  // 下滚按下
    DOCTEST_CHECK(has(reply, "\x1b[<65;6;4M"));
    return true;
})

REGISTER_TEST(vtermMouseModeTracking,
             "vterm core: 1000l 关闭 + 多参合并形 + 跨 chunk + 备屏 getter", {
    platform::VtermCore core(10, 20);
    feed(core, "\x1b[?1000h");
    DOCTEST_CHECK(core.mouseReporting());
    feed(core, "\x1b[?1000l");
    DOCTEST_CHECK_FALSE(core.mouseReporting());
    std::string reply;
    core.mouseButton(0, 0, 0, true, &reply);
    DOCTEST_CHECK(reply.empty());

    // 多参合并形（部分 TUI 如此发送）：`?1000;1006h` 只认 1000 一项
    feed(core, "\x1b[?1000;1006h");
    DOCTEST_CHECK(core.mouseReporting());
    feed(core, "\x1b[?1000;1006l");
    DOCTEST_CHECK_FALSE(core.mouseReporting());

    // 终结符跨 chunk：候选残留在 tail 里等下一批
    feed(core, "\x1b[?10");
    feed(core, "03h");
    DOCTEST_CHECK(core.mouseReporting());

    // 备屏 getter（VTERM_PROP_ALTSCREEN 镜像）
    DOCTEST_CHECK_FALSE(core.altscreen());
    feed(core, "\x1b[?1049h");
    DOCTEST_CHECK(core.altscreen());
    feed(core, "\x1b[?1049l");
    DOCTEST_CHECK_FALSE(core.altscreen());
    return true;
})

REGISTER_TEST(vtermFocusReporting1004, "vterm core: DECSET/DECRST 1004 焦点上报跟踪（含合并形）", {
    platform::VtermCore core(10, 20);
    DOCTEST_CHECK_FALSE(core.focusReporting());
    feed(core, "\x1b[?1004h");
    DOCTEST_CHECK(core.focusReporting());
    // 1004 不冒充鼠标上报（页面门控仍按 1000/1002/1003）
    DOCTEST_CHECK_FALSE(core.mouseReporting());
    feed(core, "\x1b[?1004l");
    DOCTEST_CHECK_FALSE(core.focusReporting());
    // 多参合并形：焦点与 SGR 鼠标同批下发
    feed(core, "\x1b[?1004;1006h");
    DOCTEST_CHECK(core.focusReporting());
    feed(core, "\x1b[?1004;1006l");
    DOCTEST_CHECK_FALSE(core.focusReporting());
    return true;
})

REGISTER_TEST(vtermSyncedOutput2026, "vterm core: DECSET/DECRST 2026 同步输出跟踪", {
    platform::VtermCore core(10, 20);
    DOCTEST_CHECK_FALSE(core.syncedOutputActive());
    feed(core, "\x1b[?2026h");
    DOCTEST_CHECK(core.syncedOutputActive());
    feed(core, "\x1b[?2026l");
    DOCTEST_CHECK_FALSE(core.syncedOutputActive());
    return true;
})

REGISTER_TEST(vtermCursorShapeDecscusr, "vterm core: DECSCUSR 光标形状跟踪（CSI Ps SP q）", {
    platform::VtermCore core(10, 20);
    DOCTEST_CHECK(core.cursorShape() == -1);
    feed(core, "\x1b[4 q");  // 静止下划线
    DOCTEST_CHECK(core.cursorShape() == 4);
    feed(core, "\x1b[6 q");  // 静止竖线
    DOCTEST_CHECK(core.cursorShape() == 6);
    feed(core, "\x1b[ q");   // 无参 = 0（默认块）
    DOCTEST_CHECK(core.cursorShape() == 0);
    feed(core, "\x1b[9 q");  // 未知参数忽略
    DOCTEST_CHECK(core.cursorShape() == 0);
    // 跨 chunk：参数与终结符分批到达
    feed(core, "\x1b[3");
    feed(core, " q");
    DOCTEST_CHECK(core.cursorShape() == 3);
    return true;
})

REGISTER_TEST(vtermKeyboardProtocolFlags,
             "vterm core: kitty 键盘协议 CSI > / < / = u 栈跟踪（跨 chunk）", {
    platform::VtermCore core(10, 20);
    DOCTEST_CHECK(core.keyboardProtocolFlags() == 0);
    feed(core, "\x1b[>1u");  // push disambiguate
    DOCTEST_CHECK(core.keyboardProtocolFlags() == 1);
    feed(core, "\x1b[>3u");  // push disambiguate|reportEventTypes
    DOCTEST_CHECK(core.keyboardProtocolFlags() == 3);
    feed(core, "\x1b[<u");   // pop 1 → 回 1
    DOCTEST_CHECK(core.keyboardProtocolFlags() == 1);
    // set：mode 1 替换（unsupported 位被 intersect）
    feed(core, "\x1b[=4;1u");
    DOCTEST_CHECK(core.keyboardProtocolFlags() == 0);
    // mode 2 加、mode 3 减
    feed(core, "\x1b[=2;2u");
    DOCTEST_CHECK(core.keyboardProtocolFlags() == 2);
    feed(core, "\x1b[=2;3u");  // mode 3 移除 reportEventTypes
    DOCTEST_CHECK(core.keyboardProtocolFlags() == 0);
    // 跨 chunk + pop 0（按 1 处理）不掏空栈底
    feed(core, "\x1b[>");
    feed(core, "1u");
    DOCTEST_CHECK(core.keyboardProtocolFlags() == 1);
    feed(core, "\x1b[<0u");
    DOCTEST_CHECK(core.keyboardProtocolFlags() == 0);
    return true;
})

REGISTER_TEST(vtermMouseCjkColumnAndAltscreen,
             "vterm core: CJK 宽字/占位格后点击列号不偏移 + 备屏内鼠标照常上报", {
    platform::VtermCore core(10, 20);
    feed(core, "\x1b[?1000h\x1b[?1006h");
    // 中（width=2，占 col0/1）后 A 在 col2：点击 col2 → SGR 1 基列 3
    feed(core, "\xe4\xb8\xad" "A");
    platform::TerminalFrame f = core.snapshot();
    DOCTEST_REQUIRE(f.cells.size() >= 4);
    DOCTEST_CHECK(f.cells[0].width == 2);
    DOCTEST_CHECK(f.cells[1].width == 0);  // spacer 列
    DOCTEST_CHECK(f.cells[2].cp == 'A');
    std::string reply;
    core.mouseButton(0, 2, 0, true, &reply);
    DOCTEST_CHECK(has(reply, "\x1b[<0;3;1M"));
    reply.clear();
    core.mouseButton(0, 2, 0, false, &reply);
    DOCTEST_CHECK(has(reply, "\x1b[<0;3;1m"));

    // 备屏（全屏 TUI）：同一会话的鼠标上报坐标不变
    feed(core, "\x1b[?1049h");
    DOCTEST_CHECK(core.altscreen());
    reply.clear();
    core.mouseButton(3, 5, 4, true, &reply);  // 上滚 @ row=3 col=5
    DOCTEST_CHECK(has(reply, "\x1b[<64;6;4M"));
    return true;
})

REGISTER_TEST(vtermSnapshotAllConsistency,
             "vterm core: snapshotAll frame/count/pushed 同锁一致（接缝修复锚）", {
    platform::VtermCore core(4, 20);
    for (int i = 1; i <= 10; ++i) feed(core, std::to_string(i) + "\r\n");
    platform::TerminalReadSnapshot bundle;
    DOCTEST_CHECK(core.snapshotAll(bundle));
    DOCTEST_CHECK_EQ(bundle.frame.rows, 4);
    DOCTEST_CHECK_EQ(bundle.frame.cols, 20);
    DOCTEST_CHECK(bundle.scrollbackCount > 0);
    DOCTEST_CHECK(bundle.totalPushed >= static_cast<uint64_t>(bundle.scrollbackCount));
    // 与两条分离读接口逐值一致（同一状态）
    DOCTEST_CHECK(bundle.scrollbackCount == core.scrollbackCount());
    DOCTEST_CHECK(bundle.totalPushed == core.scrollbackTotalPushed());
    const platform::TerminalFrame live = core.snapshot();
    DOCTEST_CHECK(bundle.frame.cursorRow == live.cursorRow);
    DOCTEST_CHECK(bundle.frame.cursorCol == live.cursorCol);
    DOCTEST_CHECK_EQ(bundle.frame.cells.size(), live.cells.size());
    return true;
})
