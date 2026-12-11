// terminal_hyperlink_probe.cpp — OSC 8 显式超链接纯逻辑探针（池 BUG-592）
//
// 无头：stub id 数组直接驱动 hyperlinkRunBounds / hyperlinkTooltipText，断言
// run 区间换算出的下划线几何与提示文本截断。不建窗口、不起 shell。
// 退出码：0=全部断言过，1=有断言失败。

#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "module_terminal/terminal_links.h"

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

void checkEq(int got, int want, const char* what) {
    if (got != want) {
        std::fprintf(stderr, "FAIL: %s (got %d, want %d)\n", what, got, want);
        ++failures;
    }
}

} // namespace

int main() {
    using terminal::hyperlinkRunBounds;
    using terminal::hyperlinkTooltipText;

    // ---- run 区间：中间命中 / 首尾边界 / 全 0 / 越界 ----
    const std::vector<uint16_t> ids = {0, 0, 7, 7, 7, 0, 9};
    check(hyperlinkRunBounds(ids, 3) == std::make_pair(2, 5), "run: 中间命中 2..5");
    check(hyperlinkRunBounds(ids, 2) == std::make_pair(2, 5), "run: 左端点 2..5");
    check(hyperlinkRunBounds(ids, 4) == std::make_pair(2, 5), "run: 右端点 2..5");
    check(hyperlinkRunBounds(ids, 6) == std::make_pair(6, 7), "run: 行尾段 6..7");
    check(hyperlinkRunBounds(ids, 0) == std::make_pair(0, 0), "run: 0 列无链接");
    check(hyperlinkRunBounds(ids, 5) == std::make_pair(0, 0), "run: 非链接邻居无链接");
    check(hyperlinkRunBounds(ids, -1) == std::make_pair(0, 0), "run: 负列越界");
    check(hyperlinkRunBounds(ids, 7) == std::make_pair(0, 0), "run: 超末尾越界");
    check(hyperlinkRunBounds({}, 0) == std::make_pair(0, 0), "run: 空数组");
    check(hyperlinkRunBounds({0, 0, 0}, 1) == std::make_pair(0, 0), "run: 全 0");

    // ---- 几何换算（与页面同口径：x=col*cellW，w=span*cellW，下划线贴行底）----
    const float cellW = 10.0f;
    const float cellH = 18.0f;
    const float gridTop = 44.0f;
    const int row = 4;
    const auto run = hyperlinkRunBounds(ids, 3);
    const float x = static_cast<float>(run.first) * cellW;
    const float w = static_cast<float>(run.second - run.first) * cellW;
    const float y = gridTop + static_cast<float>(row) * cellH + cellH - 1.0f;
    checkEq(static_cast<int>(x), 20, "geom: run x");
    checkEq(static_cast<int>(w), 30, "geom: run w");
    checkEq(static_cast<int>(y), 133, "geom: underline y");

    // ---- 提示文本截断（≤60 码点 + 省略号，多字节不切半）----
    const std::string longUrl = "https://example.com/" + std::string(80, 'a');
    const std::string cut = hyperlinkTooltipText(longUrl);
    checkEq(static_cast<int>(cut.size()), 60 + 3, "tip: 60 ASCII + 3 字节省略号");
    check(cut.substr(60) == "…", "tip: 省略号收尾");
    check(cut.substr(0, 60) == longUrl.substr(0, 60), "tip: 前缀原样");

    const std::string exact60(60, 'x');
    check(hyperlinkTooltipText(exact60) == exact60, "tip: 恰好 60 不截断");
    check(hyperlinkTooltipText("https://a.b/c") == "https://a.b/c", "tip: 短文本原样");

    std::string cjk;
    for (int i = 0; i < 70; ++i) cjk += "链";
    const std::string cjkCut = hyperlinkTooltipText(cjk);
    checkEq(static_cast<int>(cjkCut.size()), 60 * 3 + 3, "tip: CJK 按码点截断");
    check(cjkCut.substr(0, 60 * 3) == cjk.substr(0, 60 * 3), "tip: CJK 截断不切字节");

    if (failures == 0) std::printf("terminal_hyperlink_probe: OK\n");
    return failures == 0 ? 0 : 1;
}
