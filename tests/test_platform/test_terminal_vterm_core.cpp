// platform::VtermCore（libvterm→TerminalFrame 转译层）——need:127 Phase 1 本机 doctest。
// 用例面 = 技术卡 v2 §10-1：录制 VT 字节流喂 feed()，断言 cell/光标/attrs/颜色三档
// 锁值/alt-screen/reflow 尺寸/scrollback 差一/damage→generation/bracketed 跟踪/DSR 应答。
// 颜色锁值口径 = Corta Color.rawValue（kind 高 8 位+payload 低 24 位）；
// attrs 锁值口径 = Corta CellAttributes.rawValue 位面。
#include "doctest.h"


#include "platform/terminal/terminal_vterm_core.h"

namespace {

constexpr uint32_t kIndexed(uint8_t idx) { return 0x01000000u | idx; }
constexpr uint32_t kRgb(uint8_t r, uint8_t g, uint8_t b) {
    return 0x02000000u | (uint32_t(r) << 16) | (uint32_t(g) << 8) | uint32_t(b);
}
constexpr uint16_t kAttrBold = 1 << 0;
constexpr uint16_t kAttrItalic = 1 << 2;
constexpr uint16_t kAttrUnderline = 1 << 3;
constexpr uint16_t kAttrReverse = 1 << 5;

void feed(platform::VtermCore& core, const std::string& s) {
    core.feed(reinterpret_cast<const uint8_t*>(s.data()), int32_t(s.size()), nullptr);
}

const platform::TerminalCell& cellAt(const platform::TerminalFrame& f, int row, int col) {
    return f.cells[size_t(row) * f.cols + col];
}

std::string rowText(const platform::TerminalFrame& f, int row) {
    std::string out;
    for (int c = 0; c < f.cols && cellAt(f, row, c).cp != 0; ++c)
        out.push_back(char(cellAt(f, row, c).cp));
    return out;
}

} // namespace

REGISTER_TEST(vtermPlainText, "vterm core: plain text 与光标推进", {
    platform::VtermCore core(5, 20);
    feed(core, "hello");
    auto f = core.snapshot();
    DOCTEST_CHECK_EQ(f.rows, 5);
    DOCTEST_CHECK_EQ(f.cols, 20);
    DOCTEST_CHECK_EQ(f.cursorRow, 0);
    DOCTEST_CHECK_EQ(f.cursorCol, 5);
    DOCTEST_CHECK_EQ(cellAt(f, 0, 0).cp, uint32_t('h'));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 4).cp, uint32_t('o'));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 5).cp, uint32_t(0));
    // 未设色 = 默认色 kind 0；空 cell 默认宽 1
    DOCTEST_CHECK_EQ(cellAt(f, 0, 0).fg, uint32_t(0));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 0).bg, uint32_t(0));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 0).width, uint8_t(1));
    DOCTEST_CHECK(core.pendingGeneration() > 0);
    return true;
})

REGISTER_TEST(vtermCrLf, "vterm core: CRLF 换行落行", {
    platform::VtermCore core(5, 20);
    feed(core, "ab\r\ncd");
    auto f = core.snapshot();
    DOCTEST_CHECK_EQ(cellAt(f, 0, 0).cp, uint32_t('a'));
    DOCTEST_CHECK_EQ(cellAt(f, 1, 0).cp, uint32_t('c'));
    DOCTEST_CHECK_EQ(cellAt(f, 1, 1).cp, uint32_t('d'));
    DOCTEST_CHECK_EQ(f.cursorRow, 1);
    return true;
})

REGISTER_TEST(vtermCjkWide, "vterm core: CJK 宽字占 2 cell（width==2 + spacer）", {
    platform::VtermCore core(5, 20);
    feed(core, "\xe4\xbd\xa0\xe5\xa5\xbdx"); // 你好x
    auto f = core.snapshot();
    DOCTEST_CHECK_EQ(cellAt(f, 0, 0).cp, uint32_t(0x4f60)); // 你
    DOCTEST_CHECK_EQ(cellAt(f, 0, 0).width, uint8_t(2));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 1).cp, uint32_t(0));      // 宽字 spacer
    DOCTEST_CHECK_EQ(cellAt(f, 0, 2).cp, uint32_t(0x597d)); // 好
    DOCTEST_CHECK_EQ(cellAt(f, 0, 4).cp, uint32_t('x'));    // x 落第 4 列
    return true;
})

REGISTER_TEST(vtermSgrThreeColorKinds, "vterm core: SGR 前景三档色锁值（16 色/256/RGB）", {
    platform::VtermCore core(5, 20);
    feed(core, "\x1b[31mR"); // ANSI 16 色 red=1
    auto f = core.snapshot();
    DOCTEST_CHECK_EQ(cellAt(f, 0, 0).fg, kIndexed(1));

    feed(core, "\x1b[0m\x1b[38;5;196mX"); // 256 色索引 196
    f = core.snapshot();
    DOCTEST_CHECK_EQ(cellAt(f, 0, 1).fg, kIndexed(196));

    feed(core, "\x1b[0m\x1b[38;2;255;128;0mO"); // RGB 直色
    f = core.snapshot();
    DOCTEST_CHECK_EQ(cellAt(f, 0, 2).fg, kRgb(255, 128, 0));
    return true;
})

REGISTER_TEST(vtermSgrReset, "vterm core: SGR reset 恢复默认色", {
    platform::VtermCore core(5, 20);
    feed(core, "\x1b[31mR\x1b[0mN");
    auto f = core.snapshot();
    DOCTEST_CHECK_EQ(cellAt(f, 0, 0).fg, kIndexed(1));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 1).fg, uint32_t(0)); // default kind
    DOCTEST_CHECK_EQ(cellAt(f, 0, 1).bg, uint32_t(0));
    return true;
})

REGISTER_TEST(vtermAttrsBits, "vterm core: attrs 位面锁值（bold/italic/underline/reverse + reset）", {
    platform::VtermCore core(5, 20);
    feed(core, "\x1b[1;3;4;7mB");
    auto f = core.snapshot();
    DOCTEST_CHECK_EQ(cellAt(f, 0, 0).attrs,
                     uint16_t(kAttrBold | kAttrItalic | kAttrUnderline | kAttrReverse));
    feed(core, "\x1b[;m");
    f = core.snapshot();
    DOCTEST_CHECK_EQ(cellAt(f, 0, 1).attrs, uint16_t(0));
    return true;
})

REGISTER_TEST(vtermCursorCup, "vterm core: CUP 光标定位（1 基转 0 基）", {
    platform::VtermCore core(5, 20);
    feed(core, "\x1b[3;5H");
    auto f = core.snapshot();
    DOCTEST_CHECK_EQ(f.cursorRow, 2);
    DOCTEST_CHECK_EQ(f.cursorCol, 4);
    return true;
})

REGISTER_TEST(vtermAltScreen, "vterm core: alt-screen 进出不崩 + 主屏覆盖", {
    platform::VtermCore core(5, 20);
    feed(core, "\x1b[?1049h");
    feed(core, "alt");
    feed(core, "\x1b[?1049l");
    feed(core, "main");
    auto f = core.snapshot();
    DOCTEST_CHECK_EQ(cellAt(f, 0, 0).cp, uint32_t('m'));
    return true;
})

REGISTER_TEST(vtermScrollbackDiffOne, "vterm core: scrollback 差一语义（corta #22 口径）", {
    platform::VtermCore core(5, 20); // 5 行视口
    std::string script;
    for (int i = 1; i <= 12; ++i) script += "L" + std::to_string(i) + "\r\n";
    feed(core, script);
    DOCTEST_CHECK_EQ(core.scrollbackCount(), 8); // 12-5+1（尾部空行推送差一）
    std::string line;
    DOCTEST_REQUIRE(core.scrollbackLine(0, line));
    DOCTEST_CHECK_EQ(line, "L1");
    DOCTEST_REQUIRE(core.scrollbackLine(7, line));
    DOCTEST_CHECK_EQ(line, "L8");
    DOCTEST_CHECK_FALSE(core.scrollbackLine(8, line));
    auto f = core.snapshot();
    DOCTEST_CHECK_EQ(cellAt(f, 0, 0).cp, uint32_t('L')); // 视口顶=L9
    DOCTEST_CHECK_EQ(cellAt(f, 0, 1).cp, uint32_t('9'));
    return true;
})

REGISTER_TEST(vtermScrollbackCjkWide,
              "vterm core: CJK 回滚行占位规范化（宽字 spacer 不出乱码，P1-4）", {
    platform::VtermCore core(3, 20); // 3 行视口
    std::string script;
    for (int i = 0; i < 5; ++i) script += "\xe4\xbd\xa0\xe5\xa5\xbd\xe4\xb8\x96\xe7\x95\x8c\r\n"; // 你好世界
    feed(core, script);
    DOCTEST_CHECK(core.scrollbackCount() >= 2);
    std::string line;
    DOCTEST_REQUIRE(core.scrollbackLine(0, line));
    // 宽字 spacer（chars[0]=-1）被跳过：回滚行=连续 CJK，无空隙无乱码
    DOCTEST_CHECK(line == "\xe4\xbd\xa0\xe5\xa5\xbd\xe4\xb8\x96\xe7\x95\x8c"); // 你好世界
    return true;
})

REGISTER_TEST(vtermScrollbackCellsStyle,
              "vterm core: 回滚行 cell 保真（文本/色/attrs/宽度）与 totalPushed 单调", {
    platform::VtermCore core(3, 20); // 3 行视口
    feed(core, "\x1b[31;1mAB\x1b[0m\r\n");
    feed(core, "\xe4\xbd\xa0\xe5\xa5\xbd\r\n"); // 你好
    feed(core, "C\r\nD\r\nE\r\n");
    const int count = core.scrollbackCount();
    DOCTEST_REQUIRE(count >= 3);
    const uint64_t total = core.scrollbackTotalPushed();
    DOCTEST_CHECK_EQ(total, uint64_t(count)); // 未裁旧：一一对应

    // ① 首行（红 + 粗体）全 cell 保留样式；② 宽字行 lead/spacer 宽度口径与屏幕一致
    std::vector<platform::TerminalCell> cells;
    DOCTEST_REQUIRE(core.scrollbackCells(0, cells));
    DOCTEST_CHECK_EQ(cells.size(), size_t(20));
    DOCTEST_CHECK_EQ(cells[0].cp, uint32_t('A'));
    DOCTEST_CHECK_EQ(cells[0].fg, kIndexed(1));
    DOCTEST_CHECK_EQ(cells[0].attrs, kAttrBold);
    DOCTEST_CHECK_EQ(cells[0].width, uint8_t(1));
    DOCTEST_CHECK_EQ(cells[1].cp, uint32_t('B'));
    DOCTEST_CHECK_EQ(cells[1].attrs, kAttrBold);

    DOCTEST_REQUIRE(core.scrollbackCells(1, cells));
    DOCTEST_CHECK_EQ(cells[0].cp, uint32_t(0x4f60)); // 你
    DOCTEST_CHECK_EQ(cells[0].width, uint8_t(2));
    DOCTEST_CHECK_EQ(cells[1].cp, uint32_t(0));      // 宽字 spacer
    DOCTEST_CHECK_EQ(cells[1].width, uint8_t(0));

    // ③ 每行 cell 文本 == scrollbackLine 文本（同一行号空间、同一空白口径）
    for (int i = 0; i < count; ++i) {
        DOCTEST_REQUIRE(core.scrollbackCells(i, cells));
        std::string fromCells;
        for (const platform::TerminalCell& c : cells) {
            if (c.cp == 0) continue;
            if (c.cp < 0x80) fromCells.push_back(char(c.cp));
            else if (c.cp < 0x800) {
                fromCells.push_back(char(0xC0 | (c.cp >> 6)));
                fromCells.push_back(char(0x80 | (c.cp & 0x3F)));
            } else {
                fromCells.push_back(char(0xE0 | (c.cp >> 12)));
                fromCells.push_back(char(0x80 | ((c.cp >> 6) & 0x3F)));
                fromCells.push_back(char(0x80 | (c.cp & 0x3F)));
            }
        }
        std::string line;
        DOCTEST_REQUIRE(core.scrollbackLine(i, line));
        DOCTEST_CHECK_EQ(fromCells, line);
    }
    DOCTEST_CHECK_FALSE(core.scrollbackCells(count, cells));  // 越界
    DOCTEST_CHECK_FALSE(core.scrollbackCells(-1, cells));     // 越界

    // ④ 裁旧：totalPushed 不回退，base = total - count 指向当前最旧行
    std::vector<platform::TerminalCell> newest;
    DOCTEST_REQUIRE(core.scrollbackCells(count - 1, newest));
    core.setScrollbackLimit(1);
    DOCTEST_CHECK_EQ(core.scrollbackCount(), 1);
    DOCTEST_CHECK_EQ(core.scrollbackTotalPushed(), total);
    std::vector<platform::TerminalCell> only;
    DOCTEST_REQUIRE(core.scrollbackCells(0, only));
    DOCTEST_CHECK_EQ(only.size(), newest.size());
    DOCTEST_CHECK_EQ(only[0].cp, newest[0].cp);
    DOCTEST_CHECK_EQ(only[0].fg, newest[0].fg);

    // ⑤ alt-screen 进出只增不减
    const uint64_t beforeAlt = core.scrollbackTotalPushed();
    feed(core, "\x1b[?1049h");
    feed(core, "alt\r\n");
    feed(core, "\x1b[?1049l");
    DOCTEST_CHECK(core.scrollbackTotalPushed() >= beforeAlt);
    return true;
})

REGISTER_TEST(vtermResize, "vterm core: resize 行列重排 + 全量重转译", {
    platform::VtermCore core(5, 20);
    feed(core, "keep");
    int genBefore = core.pendingGeneration();
    core.resize(3, 8);
    auto f = core.snapshot();
    DOCTEST_CHECK_EQ(f.rows, 3);
    DOCTEST_CHECK_EQ(f.cols, 8);
    DOCTEST_CHECK_EQ(f.cells.size(), size_t(24));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 0).cp, uint32_t('k'));
    DOCTEST_CHECK_EQ(cellAt(f, 0, 3).cp, uint32_t('p'));
    DOCTEST_CHECK(core.pendingGeneration() >= genBefore);
    return true;
})

REGISTER_TEST(vtermReflowWiden, "vterm core: reflow 加宽不丢锚点文本", {
    platform::VtermCore core(4, 10);
    feed(core, "aaaaaaaaaabbbbbbbbbbcccc"); // 10 列下折行
    core.resize(4, 30);                     // 加宽：reflow 合并 continuation 行
    auto f = core.snapshot();
    DOCTEST_CHECK_EQ(f.cols, 30);
    std::string row0 = rowText(f, 0);
    DOCTEST_CHECK(row0.size() >= 10);
    DOCTEST_CHECK(row0.compare(0, 10, "aaaaaaaaaa") == 0);
    DOCTEST_CHECK(row0.find('b') != std::string::npos);
    DOCTEST_CHECK(row0.find('c') != std::string::npos);
    return true;
})

REGISTER_TEST(vtermBracketedPaste, "vterm core: bracketed paste 模式跟踪（含跨 chunk）", {
    platform::VtermCore core(5, 20);
    DOCTEST_CHECK_FALSE(core.bracketedPasteEnabled());
    feed(core, "\x1b[?2004h");
    DOCTEST_CHECK(core.bracketedPasteEnabled());
    feed(core, "\x1b[?200");
    feed(core, "4l");
    DOCTEST_CHECK_FALSE(core.bracketedPasteEnabled());
    return true;
})

REGISTER_TEST(vtermDsrReply, "vterm core: DSR 光标查询经 output 回调应答", {
    platform::VtermCore core(5, 20);
    feed(core, "\x1b[2;3H");
    std::string reply;
    core.feed(reinterpret_cast<const uint8_t*>("\x1b[6n"), 4, &reply);
    DOCTEST_CHECK(reply.size() > 0);
    DOCTEST_CHECK(reply.compare(0, 2, "\x1b[") == 0);
    DOCTEST_CHECK(reply.find("2;3R") != std::string::npos);
    return true;
})

REGISTER_TEST(vtermSelectionText, "vterm core: selectionText 双端闭区间 + 行尾 trim", {
    platform::VtermCore core(5, 20);
    feed(core, "abcdef");
    std::string out;
    DOCTEST_REQUIRE(core.selectionText(0, 1, 0, 3, out));
    DOCTEST_CHECK_EQ(out, "bcd");
    DOCTEST_REQUIRE(core.selectionText(0, 0, 0, 19, out)); // 超出内容列→trim 尾空白
    DOCTEST_CHECK_EQ(out, "abcdef");
    return true;
})

REGISTER_TEST(vtermSelectionTextCjkWide,
              "vterm core: selectionText CJK 宽字行不插占位空格（与屏幕一致，复审 P1-2）", {
    platform::VtermCore core(5, 20);
    feed(core, "\xe4\xbd\xa0\xe5\xa5\xbdx"); // 你好x（col1/col3=宽字 spacer，x 落 col4）
    std::string out;
    DOCTEST_REQUIRE(core.selectionText(0, 0, 0, 2, out));
    DOCTEST_CHECK_EQ(out, "\xe4\xbd\xa0\xe5\xa5\xbd"); // 你好：spacer 不落空格
    DOCTEST_REQUIRE(core.selectionText(0, 0, 0, 4, out));
    DOCTEST_CHECK_EQ(out, "\xe4\xbd\xa0\xe5\xa5\xbdx"); // 你好x：含尾半角，spacer 不落空格
    // 整行选区（超内容列 trim 尾空白后）与屏幕文本一致
    DOCTEST_REQUIRE(core.selectionText(0, 0, 0, 19, out));
    DOCTEST_CHECK_EQ(out, "\xe4\xbd\xa0\xe5\xa5\xbdx");
    return true;
})

REGISTER_TEST(vtermOscTitleAndBell,
              "terminal vterm: OSC 0/2 设标题、\\a 计 bell（M2 Task 6）", {
    platform::VtermCore core(24, 80);
    std::string reply;
    DOCTEST_CHECK_EQ(core.title(), std::string());
    DOCTEST_CHECK_EQ(core.bellCount(), 0u);
    const std::string osc = std::string("\x1b]0;ssh host\x07");
    core.feed(reinterpret_cast<const uint8_t*>(osc.data()),
              static_cast<int32_t>(osc.size()), &reply);
    DOCTEST_CHECK_EQ(core.title(), std::string("ssh host"));
    const std::string osc2 = std::string("\x1b]2;vim README\x07");
    core.feed(reinterpret_cast<const uint8_t*>(osc2.data()),
              static_cast<int32_t>(osc2.size()), &reply);
    DOCTEST_CHECK_EQ(core.title(), std::string("vim README"));
    int bells = 0;
    core.setBellHandler([&bells] { ++bells; });
    core.feed(reinterpret_cast<const uint8_t*>("\a"), 1, &reply);
    DOCTEST_CHECK_EQ(core.bellCount(), 1u);
    DOCTEST_CHECK_EQ(bells, 1);
    return true;
})

namespace {

// 测试用 base64 编码（RFC 4648 标准字母表 + '=' 填充），只服务 OSC 52 用例。
std::string base64Encode(const std::string& in) {
    static const char* kTable =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    size_t i = 0;
    while (i + 3 <= in.size()) {
        const uint32_t v = (uint32_t(uint8_t(in[i])) << 16) |
                           (uint32_t(uint8_t(in[i + 1])) << 8) | uint32_t(uint8_t(in[i + 2]));
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out.push_back(kTable[(v >> 6) & 0x3F]);
        out.push_back(kTable[v & 0x3F]);
        i += 3;
    }
    const size_t rem = in.size() - i;
    if (rem == 1) {
        const uint32_t v = uint32_t(uint8_t(in[i])) << 16;
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out += "==";
    } else if (rem == 2) {
        const uint32_t v = (uint32_t(uint8_t(in[i])) << 16) |
                           (uint32_t(uint8_t(in[i + 1])) << 8);
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out.push_back(kTable[(v >> 6) & 0x3F]);
        out += '=';
    }
    return out;
}

} // namespace

REGISTER_TEST(vtermOsc52ClipboardWrite,
              "terminal vterm: OSC 52 写方向 base64 解码进剪贴板队列（need#490）", {
    platform::VtermCore core(24, 80);
    std::string reply;
    // ESC ] 52 ; c ; <b64> ST ——"hello world"
    const std::string seq = "\x1b]52;c;" + base64Encode("hello world") + "\x1b\\";
    core.feed(reinterpret_cast<const uint8_t*>(seq.data()),
              static_cast<int32_t>(seq.size()), &reply);
    std::string copied;
    DOCTEST_REQUIRE(core.takeClipboardWrite(copied));
    DOCTEST_CHECK_EQ(copied, "hello world");
    DOCTEST_CHECK(!core.takeClipboardWrite(copied)); // 队列已空
    // 写方向不回话（不能让流文本回流到子进程）
    DOCTEST_CHECK(reply.empty());
    return true;
})

REGISTER_TEST(vtermOsc52OversizeRejected,
              "terminal vterm: OSC 52 超 100KB payload 被整条丢弃（need#490 防炸弹）", {
    platform::VtermCore core(24, 80);
    std::string reply;
    // 解码后 100KB+1 的 'A'；base64 后远超上限 → 整条作废，不入队。
    const std::string big(platform::kOsc52MaxBytes + 1, 'A');
    const std::string seq = "\x1b]52;c;" + base64Encode(big) + "\x1b\\";
    core.feed(reinterpret_cast<const uint8_t*>(seq.data()),
              static_cast<int32_t>(seq.size()), &reply);
    std::string copied;
    DOCTEST_CHECK(!core.takeClipboardWrite(copied));
    // 超限不影响后续正常写入
    const std::string ok = "\x1b]52;c;" + base64Encode("after") + "\x1b\\";
    core.feed(reinterpret_cast<const uint8_t*>(ok.data()),
              static_cast<int32_t>(ok.size()), &reply);
    DOCTEST_REQUIRE(core.takeClipboardWrite(copied));
    DOCTEST_CHECK_EQ(copied, "after");
    return true;
})

REGISTER_TEST(vtermOsc52ReadRefused,
              "terminal vterm: OSC 52 读方向（查询）被拒、不回话（need#490 安全红线）", {
    DOCTEST_CHECK(!platform::kAllowOsc52Read); // 策略常量默认关闭
    platform::VtermCore core(24, 80);
    std::string reply;
    const std::string query = "\x1b]52;c;?\x1b\\";
    core.feed(reinterpret_cast<const uint8_t*>(query.data()),
              static_cast<int32_t>(query.size()), &reply);
    std::string copied;
    DOCTEST_CHECK(!core.takeClipboardWrite(copied)); // 不入队
    DOCTEST_CHECK(reply.empty());                    // 不把剪贴板回给程序
    return true;
})

REGISTER_TEST(vtermOsc7WorkingDirectoryParse,
              "terminal vterm: OSC 7 file URI 解码、本机 host 校验与双平台路径规范化", {
    DOCTEST_CHECK_EQ(
        platform::parseOsc7WorkingDirectory("file://mac.local/Users/dev/my%20repo", "mac.local"),
        "/Users/dev/my repo");
    // 短主机名与 .local 互认、大小写不敏感、localhost/空 host 接受
    DOCTEST_CHECK_EQ(
        platform::parseOsc7WorkingDirectory("file://mac/Users/dev/proj", "mac.local"),
        "/Users/dev/proj");
    DOCTEST_CHECK_EQ(
        platform::parseOsc7WorkingDirectory("file://LOCALHOST/tmp/work/", "other"),
        "/tmp/work");
    DOCTEST_CHECK_EQ(platform::parseOsc7WorkingDirectory("file:///tmp/work/"), "/tmp/work");
    DOCTEST_CHECK_EQ(platform::parseOsc7WorkingDirectory("file:///"), "/");
    DOCTEST_CHECK_EQ(
        platform::parseOsc7WorkingDirectory("FILE://WIN11/C:/Users/dev/DevDesk/", "win11"),
        "C:/Users/dev/DevDesk");
    DOCTEST_CHECK_EQ(platform::parseOsc7WorkingDirectory("file:///D:/"), "D:/");
    // P2 (#534)：SSH 远端 host 拒绝；短名前缀相近的不同域名同样拒绝
    //（dev.corp.x 与 dev.local 短名同为 dev，但互非本机）
    DOCTEST_CHECK(
        platform::parseOsc7WorkingDirectory("file://remote.example.com/etc", "mac.local").empty());
    DOCTEST_CHECK(
        platform::parseOsc7WorkingDirectory("file://prod-server/home/u", "mac.local").empty());
    DOCTEST_CHECK(
        platform::parseOsc7WorkingDirectory("file://dev.corp.x/etc", "dev.local").empty());
    // FQDN 与短名两形态互认（一方等于另一方 + ".local"）
    DOCTEST_CHECK(
        platform::parseOsc7WorkingDirectory("file://dev.local/Users/u", "dev") == "/Users/u");
    // 非法 URI / 控制字节拒绝
    DOCTEST_CHECK(platform::parseOsc7WorkingDirectory("http://example.com/a").empty());
    DOCTEST_CHECK(platform::parseOsc7WorkingDirectory("file://hostonly").empty());
    DOCTEST_CHECK(platform::parseOsc7WorkingDirectory("file:///tmp/%00bad").empty());
    return true;
})

REGISTER_TEST(vtermOsc7FeedUpdatesWorkingDir,
              "terminal vterm: feed 收到 OSC 7（BEL/ST/分片）后更新 workingDirectory 且拒远端 host", {
    platform::VtermCore core(24, 80);
    DOCTEST_CHECK(core.workingDirectory().empty());

    const std::string seqBel = "\x1b]7;file://localhost/Users/dev/proj\x07";
    core.feed(reinterpret_cast<const uint8_t*>(seqBel.data()),
              static_cast<int32_t>(seqBel.size()), nullptr);
    DOCTEST_CHECK_EQ(core.workingDirectory(), "/Users/dev/proj");

    // 分片 + ST 终结 + Windows 盘符路径（空 host = 本机）
    const std::string part1 = "\x1b]7;file:///C:/Users/";
    const std::string part2 = "demo%20dir\x1b\\";
    core.feed(reinterpret_cast<const uint8_t*>(part1.data()),
              static_cast<int32_t>(part1.size()), nullptr);
    core.feed(reinterpret_cast<const uint8_t*>(part2.data()),
              static_cast<int32_t>(part2.size()), nullptr);
    DOCTEST_CHECK_EQ(core.workingDirectory(), "C:/Users/demo dir");

    // 远端 SSH host 不覆盖既有本机目录
    const std::string remote = "\x1b]7;file://remote-ssh-host.invalid/var/log\x07";
    core.feed(reinterpret_cast<const uint8_t*>(remote.data()),
              static_cast<int32_t>(remote.size()), nullptr);
    DOCTEST_CHECK_EQ(core.workingDirectory(), "C:/Users/demo dir");

    // 非法 OSC 7 不覆盖既有有效目录
    const std::string bad = "\x1b]7;not-a-file-uri\x07";
    core.feed(reinterpret_cast<const uint8_t*>(bad.data()),
              static_cast<int32_t>(bad.size()), nullptr);
    DOCTEST_CHECK_EQ(core.workingDirectory(), "C:/Users/demo dir");
    return true;
})
