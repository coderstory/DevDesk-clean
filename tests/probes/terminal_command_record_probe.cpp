// terminal_command_record_probe — OSC133 命令记录的纯函数探针（不启窗口/不连真 shell）。
//
// 断言两组用户可见行为（无头可跑，CI 并入 probe 链会直接过）：
//   ① 有命令记录时右键菜单出现「跳上/下一条命令 / 复制上一条命令输出」三项，
//      无记录时不出现（Windows libvterm 恒无记录，菜单保持原样）。
//   ② 失败命令的滚动条标记几何（文档行 → 2px 线 y）与跳转偏移（方向/居中/钳制）。
#include "module_terminal/terminal_context_menu.h"
#include "module_terminal/terminal_page.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

bool hasEntry(const std::vector<terminal::TerminalCtxEntry>& entries,
              terminal::TerminalCtxAction action, const std::string& label) {
    for (const auto& e : entries) {
        if (!e.isSeparator && e.action == action && e.label == label) return true;
    }
    return false;
}

}  // namespace

int main() {
    using platform::kTerminalCommandNoValue;
    using platform::TerminalCommandRecord;

    // ① 菜单：有记录 → 三项存在；无记录 → 不出现（保持 9 行旧菜单）
    const auto withCmds = terminal::buildTerminalContextMenuEntries(true, "在访达中打开", true);
    check(hasEntry(withCmds, terminal::TerminalCtxAction::JumpPrevCommand, "跳上一条命令"),
          "menu: 有记录 → 跳上一条命令");
    check(hasEntry(withCmds, terminal::TerminalCtxAction::JumpNextCommand, "跳下一条命令"),
          "menu: 有记录 → 跳下一条命令");
    check(hasEntry(withCmds, terminal::TerminalCtxAction::CopyLastCommandOutput,
                   "复制上一条命令输出"),
          "menu: 有记录 → 复制上一条命令输出");
    const auto noCmds = terminal::buildTerminalContextMenuEntries(true, "在访达中打开", false);
    check(noCmds.size() == 9u &&
              !hasEntry(noCmds, terminal::TerminalCtxAction::JumpPrevCommand, "跳上一条命令"),
          "menu: 无记录 → 命令组不出现（原 9 行）");

    // ② 失败标记几何：100 行文档、200px 轨道，行 50 → 100px；越界不画
    float y = -1.0f;
    check(terminal::commandFailMarkY(50, 100, 200.0f, y) && std::fabs(y - 100.0f) < 0.01f,
          "marker: 文档行 50/100 → 轨道 y=100");
    check(!terminal::commandFailMarkY(100, 100, 200.0f, y), "marker: 行越界不画");
    check(terminal::commandFailMarkY(99, 100, 200.0f, y) && std::fabs(y - 198.0f) < 0.01f,
          "marker: 末行钳到 轨道−2px");

    // ③ 跳转偏移（记录含一条运行中：endRow 哨兵仍可按 promptRow 跳）
    std::vector<TerminalCommandRecord> records(3);
    records[0].promptRow = 10;
    records[1].promptRow = 30;
    records[2].promptRow = 50;
    records[2].endRow = kTerminalCommandNoValue;
    check(terminal::jumpCommandOffset(records, 40, -1, 100, 10, 100) == 65,
          "jump: 中心 40 向上 → 30 居中（offset 65）");
    check(terminal::jumpCommandOffset(records, 40, +1, 100, 10, 100) == 45,
          "jump: 中心 40 向下 → 运行中命令 50 居中（offset 45）");
    check(terminal::jumpCommandOffset(records, 10, -1, 100, 10, 100) == -1,
          "jump: 最上一条之上无目标");

    std::printf("%s (%d failure%s)\n", g_failures == 0 ? "ALL PASS" : "FAILED", g_failures,
                g_failures == 1 ? "" : "s");
    return g_failures == 0 ? 0 : 1;
}
