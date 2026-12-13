// M2 Task 7：终端行内链接识别（URL / 绝对路径）纯逻辑单测。
// 钉死：截止/剥尾规则、路径前缀与排除项、CJK 列口径、多链接升序不重叠、linkAtColumn 边界。
#include "doctest.h"

#include "module_terminal/terminal_links.h"
#include "module_terminal/terminal_text_util.h"

using terminal::findLinks;
using terminal::LinkKind;
using terminal::LinkSpan;

// 单链接识别表驱动（原 URL 尾部标点剥除/引号包裹/CJK 相邻、路径括号/~ 前缀/盘符 6 条
// 同形用例合并；每行 = 输入 → 期望 kind/target/[列区间]，判据原样保留）。
REGISTER_TEST(terminalLinksSingleSpanTable,
              "terminal links: 单链接识别表驱动（URL 标点/引号/CJK，路径括号/~ 前缀/盘符）", {
    struct Row {
        const char* input;
        LinkKind kind;
        const char* target;
        int colBegin;   // <0 表示不断言
        int colEnd;     // <0 表示不断言
    };
    const Row rows[] = {
        {"see https://a.b/c?d=1, then.", LinkKind::Url, "https://a.b/c?d=1", 4, 21},
        {"\"https://x.y/z\"", LinkKind::Url, "https://x.y/z", 1, 14},
        {"错误见 https://a.b/c。", LinkKind::Url, "https://a.b/c", 7, 20},  // 3 CJK×2 + 空格 = 7
        {"(/usr/local/bin/x)", LinkKind::Path, "/usr/local/bin/x", 1, 17},
        {"~/.zshrc", LinkKind::Path, "~/.zshrc", 0, 8},
        {"C:\\Users\\a b", LinkKind::Path, "C:\\Users\\a", 0, 10},
        {"C:/Users/a", LinkKind::Path, "C:/Users/a", -1, 10},
    };
    for (const Row& row : rows) {
        const auto links = findLinks(row.input);
        DOCTEST_REQUIRE(links.size() == 1);
        DOCTEST_CHECK(links[0].kind == row.kind);
        DOCTEST_CHECK_EQ(links[0].target, std::string(row.target));
        if (row.colBegin >= 0) DOCTEST_CHECK_EQ(links[0].colBegin, row.colBegin);
        if (row.colEnd >= 0) DOCTEST_CHECK_EQ(links[0].colEnd, row.colEnd);
    }
    return true;
})

REGISTER_TEST(terminalLinksUrlSchemeCase,
              "terminal links: scheme 大小写不敏感，target 保留原文字节", {
    const auto links = findLinks("HTTPS://A.B/C");
    DOCTEST_REQUIRE(links.size() == 1);
    DOCTEST_CHECK(links[0].kind == LinkKind::Url);
    DOCTEST_CHECK_EQ(links[0].target, std::string("HTTPS://A.B/C"));
    DOCTEST_CHECK_EQ(links[0].colBegin, 0);
    DOCTEST_CHECK_EQ(links[0].colEnd, 13);

    // URL 内的 :// 不会被重复识别成路径（整行仍只有一个链接）
    const auto urlOnly = findLinks("https://a.b/c");
    DOCTEST_REQUIRE(urlOnly.size() == 1);
    DOCTEST_CHECK(urlOnly[0].kind == LinkKind::Url);
    return true;
})

REGISTER_TEST(terminalLinksRelativeAndCommentsExcluded,
              "terminal links: 相对路径 a/b、// 注释、/* 注释不识别", {
    DOCTEST_CHECK(findLinks("a/b").empty());
    DOCTEST_CHECK(findLinks("//comment").empty());
    DOCTEST_CHECK(findLinks("/* note */").empty());
    DOCTEST_CHECK(findLinks("/").empty());
    return true;
})

REGISTER_TEST(terminalLinksTwoLinksColumns,
              "terminal links: 一行两个链接升序不重叠，CJK 前缀列偏移正确", {
    const auto links = findLinks("看 https://a.b/c 和 /usr/bin/x 完");
    DOCTEST_REQUIRE(links.size() == 2);

    DOCTEST_CHECK(links[0].kind == LinkKind::Url);
    DOCTEST_CHECK_EQ(links[0].target, std::string("https://a.b/c"));
    DOCTEST_CHECK_EQ(links[0].colBegin, 3); // 看 2 列 + 空格 1 列
    DOCTEST_CHECK_EQ(links[0].colEnd, 16);

    DOCTEST_CHECK(links[1].kind == LinkKind::Path);
    DOCTEST_CHECK_EQ(links[1].target, std::string("/usr/bin/x"));
    DOCTEST_CHECK_EQ(links[1].colBegin, 20); // 空格 + 和(2) + 空格
    DOCTEST_CHECK_EQ(links[1].colEnd, 30);

    DOCTEST_CHECK(links[0].colEnd <= links[1].colBegin);
    return true;
})

REGISTER_TEST(terminalLinksLinkAtColumn,
              "terminal links: linkAtColumn 命中 [begin,end) 边界与未命中", {
    const auto links = findLinks("看 https://a.b/c 和 /usr/bin/x 完");
    DOCTEST_REQUIRE(links.size() == 2);

    const LinkSpan* first = terminal::linkAtColumn(links, 3);
    DOCTEST_REQUIRE(first != nullptr);
    DOCTEST_CHECK_EQ(first->target, std::string("https://a.b/c"));
    DOCTEST_CHECK_TRUE(terminal::linkAtColumn(links, 15) == first); // colEnd-1 命中
    DOCTEST_CHECK_FALSE(terminal::linkAtColumn(links, 16) == first); // colEnd 不含
    DOCTEST_CHECK_TRUE(terminal::linkAtColumn(links, 16) == nullptr); // 空格

    const LinkSpan* second = terminal::linkAtColumn(links, 20);
    DOCTEST_REQUIRE(second != nullptr);
    DOCTEST_CHECK_EQ(second->target, std::string("/usr/bin/x"));
    DOCTEST_CHECK_TRUE(terminal::linkAtColumn(links, 29) == second); // colEnd-1 命中
    DOCTEST_CHECK_TRUE(terminal::linkAtColumn(links, 30) == nullptr); // colEnd 不含

    DOCTEST_CHECK_TRUE(terminal::linkAtColumn(links, 2) == nullptr);  // 链接前空格
    DOCTEST_CHECK_TRUE(terminal::linkAtColumn(links, 0) == nullptr);  // CJK 前缀
    DOCTEST_CHECK_TRUE(terminal::linkAtColumn(links, -1) == nullptr); // 负列
    DOCTEST_CHECK_TRUE(terminal::linkAtColumn({}, 0) == nullptr);
    return true;
})

REGISTER_TEST(terminalLinksBracketBalance,
              "terminal links: 括号按配平剥尾——成对保留、句读包裹剥掉", {
    // Wikipedia 式 URL 自身括号成对 → 保留
    const auto balanced = findLinks("https://en.wikipedia.org/wiki/Foo_(bar)");
    DOCTEST_REQUIRE(balanced.size() == 1);
    DOCTEST_CHECK_EQ(balanced[0].target,
                     std::string("https://en.wikipedia.org/wiki/Foo_(bar)"));

    // 句读右括号无配对 → 剥掉
    const auto wrapped = findLinks("see (https://a.b/c)");
    DOCTEST_REQUIRE(wrapped.size() == 1);
    DOCTEST_CHECK_EQ(wrapped[0].target, std::string("https://a.b/c"));

    // 闭括号多于开括号：只剥到配平为止
    const auto extra = findLinks("https://x/a(b)c)");
    DOCTEST_REQUIRE(extra.size() == 1);
    DOCTEST_CHECK_EQ(extra[0].target, std::string("https://x/a(b)c"));

    // 方括号同理；配对保留
    const auto bracket = findLinks("https://x/a[1]");
    DOCTEST_REQUIRE(bracket.size() == 1);
    DOCTEST_CHECK_EQ(bracket[0].target, std::string("https://x/a[1]"));
    return true;
})

REGISTER_TEST(terminalLinksTrailingDot,
              "terminal links: URL 尾点按句读剥离，路径尾点保留", {
    const auto url = findLinks("see https://a.b/c.");
    DOCTEST_REQUIRE(url.size() == 1);
    DOCTEST_CHECK_EQ(url[0].target, std::string("https://a.b/c"));

    // 路径可以点结尾（目录名含点）——不得切掉
    const auto path = findLinks("~/.config.");
    DOCTEST_REQUIRE(path.size() == 1);
    DOCTEST_CHECK_EQ(path[0].target, std::string("~/.config."));
    DOCTEST_CHECK_EQ(path[0].colEnd, 10);
    return true;
})

REGISTER_TEST(terminalLinksBoxDrawingColumns,
              "terminal links: 框线前缀按单宽计列（不再右漂一格）", {
    // │ = 1 列 + 空格 1 列 → URL 从第 2 列起
    const auto links = findLinks("│ https://a.b/c");
    DOCTEST_REQUIRE(links.size() == 1);
    DOCTEST_CHECK_EQ(links[0].colBegin, 2);
    DOCTEST_CHECK_EQ(links[0].colEnd, 15);
    return true;
})

REGISTER_TEST(terminalLinksBracketBalanceSymmetric,
              "terminal links: 括号配平——自身成对保留尾括号、句读包裹剥掉、尾点仍剥", {
    // URL 自身成对：( 在路径里、) 收尾 → 尾括号属于实体
    const auto own = findLinks("https://x/(a)");
    DOCTEST_REQUIRE(own.size() == 1);
    DOCTEST_CHECK_EQ(own[0].target, std::string("https://x/(a)"));
    DOCTEST_CHECK_EQ(own[0].colBegin, 0);
    DOCTEST_CHECK_EQ(own[0].colEnd, 13);

    // 句读包裹：右侧多一个 ) → 剥到配平；CJK 前缀列宽照算
    const auto wrapped = findLinks("(见 https://x)");
    DOCTEST_REQUIRE(wrapped.size() == 1);
    DOCTEST_CHECK_EQ(wrapped[0].target, std::string("https://x"));
    DOCTEST_CHECK_EQ(wrapped[0].colBegin, 4); // ( 1 + 见 2 + 空格 1
    DOCTEST_CHECK_EQ(wrapped[0].colEnd, 13);

    // 尾点先剥、再按配平剥括号：https://x/(a). → https://x/(a)
    const auto dotThenBracket = findLinks("https://x/(a).");
    DOCTEST_REQUIRE(dotThenBracket.size() == 1);
    DOCTEST_CHECK_EQ(dotThenBracket[0].target, std::string("https://x/(a)"));

    // 多余闭括号只剥到配平为止
    const auto extra = findLinks("https://x/(a))");
    DOCTEST_REQUIRE(extra.size() == 1);
    DOCTEST_CHECK_EQ(extra[0].target, std::string("https://x/(a)"));

    // URL 尾点仍按句读剥离
    const auto dot = findLinks("https://x.");
    DOCTEST_REQUIRE(dot.size() == 1);
    DOCTEST_CHECK_EQ(dot[0].target, std::string("https://x"));
    DOCTEST_CHECK_EQ(dot[0].colEnd, 9);
    return true;
})

REGISTER_TEST(terminalLinksMultiColumnsMatchTextWidth,
              "terminal links: 多链接升序不重叠、列区半开、每段宽度与 textDisplayColumns 同口径", {
    const std::string line = "前缀 https://a.b/c 与 /tmp/x 尾";
    const auto links = findLinks(line);
    DOCTEST_REQUIRE(links.size() == 2);

    // 列口径唯一权威：前缀显示宽 = 链接起始列
    DOCTEST_CHECK_EQ(links[0].colBegin, terminal::textDisplayColumns("前缀 "));
    DOCTEST_CHECK_EQ(links[1].colBegin,
                     terminal::textDisplayColumns("前缀 https://a.b/c 与 "));

    // 每段宽度必须等于 target 的显示列宽（CJK/框线同口径）
    for (const auto& span : links) {
        DOCTEST_CHECK_EQ(span.colEnd - span.colBegin,
                         terminal::textDisplayColumns(span.target));
    }

    // 升序 + 半开区间：前段 colEnd ≤ 后段 colBegin；colEnd 本身不属于链接
    DOCTEST_CHECK(links[0].colEnd <= links[1].colBegin);
    DOCTEST_CHECK(terminal::linkAtColumn(links, links[0].colEnd) == nullptr);
    DOCTEST_CHECK(terminal::linkAtColumn(links, links[1].colBegin) == &links[1]);
    return true;
})

REGISTER_TEST(terminalLinksWideAndBoxPrefixColumns,
              "terminal links: 框线+CJK 宽字前缀列偏移正确（colBegin/colEnd 与 textDisplayColumns 一致）", {
    const std::string prefix = "│ 杭州 ";
    const std::string url = "https://a.b/c";
    const auto links = findLinks(prefix + url);
    DOCTEST_REQUIRE(links.size() == 1);
    DOCTEST_CHECK_EQ(links[0].target, url);
    DOCTEST_CHECK_EQ(links[0].colBegin, terminal::textDisplayColumns(prefix));
    DOCTEST_CHECK_EQ(links[0].colEnd,
                     terminal::textDisplayColumns(prefix) + terminal::textDisplayColumns(url));

    // 路径同一口径：│ = 1 列 + 空格 1 列
    const auto path = findLinks("│ /tmp/x");
    DOCTEST_REQUIRE(path.size() == 1);
    DOCTEST_CHECK_EQ(path[0].colBegin, 2);
    DOCTEST_CHECK_EQ(path[0].colEnd, 8);
    return true;
})

REGISTER_TEST(terminalLinksFileLineColumn,
              "terminal links: path:line(:col) 解析（相对/绝对/~/盘符），target 只留路径", {
    // 带斜杠相对路径 + 行号
    const auto rel = findLinks("src/main.cpp:12");
    DOCTEST_REQUIRE(rel.size() == 1);
    DOCTEST_CHECK(rel[0].kind == LinkKind::Path);
    DOCTEST_CHECK_EQ(rel[0].target, std::string("src/main.cpp"));
    DOCTEST_CHECK_EQ(rel[0].line, 12);
    DOCTEST_CHECK_EQ(rel[0].column, 0);
    DOCTEST_CHECK_EQ(rel[0].colBegin, 0);
    DOCTEST_CHECK_EQ(rel[0].colEnd, 15);  // 12 字节路径 + ":12"

    // 行 + 列：链接区间覆盖整段定位符，列按显示宽计
    const auto rowcol = findLinks("at foo/bar.cpp:12:5 done");
    DOCTEST_REQUIRE(rowcol.size() == 1);
    DOCTEST_CHECK_EQ(rowcol[0].target, std::string("foo/bar.cpp"));
    DOCTEST_CHECK_EQ(rowcol[0].line, 12);
    DOCTEST_CHECK_EQ(rowcol[0].column, 5);
    DOCTEST_CHECK_EQ(rowcol[0].colBegin, 3);
    DOCTEST_CHECK_EQ(rowcol[0].colEnd, 19);
    DOCTEST_CHECK(terminal::linkAtColumn(rowcol, 18) == &rowcol[0]); // 列号也在命中区
    DOCTEST_CHECK(terminal::linkAtColumn(rowcol, 19) == nullptr);

    // 绝对路径 / ~ 前缀同样支持定位后缀（原路径识别不回退）
    const auto abs = findLinks("/tmp/x:99");
    DOCTEST_REQUIRE(abs.size() == 1);
    DOCTEST_CHECK_EQ(abs[0].target, std::string("/tmp/x"));
    DOCTEST_CHECK_EQ(abs[0].line, 99);
    DOCTEST_CHECK_EQ(abs[0].colEnd, 9);

    const auto home = findLinks("~/a/b.rs:7");
    DOCTEST_REQUIRE(home.size() == 1);
    DOCTEST_CHECK_EQ(home[0].target, std::string("~/a/b.rs"));
    DOCTEST_CHECK_EQ(home[0].line, 7);

    // 盘符路径
    const auto drive = findLinks("C:/Users/a:3:4");
    DOCTEST_REQUIRE(drive.size() == 1);
    DOCTEST_CHECK_EQ(drive[0].target, std::string("C:/Users/a"));
    DOCTEST_CHECK_EQ(drive[0].line, 3);
    DOCTEST_CHECK_EQ(drive[0].column, 4);
    return true;
})

REGISTER_TEST(terminalLinksFileLineExclusions,
              "terminal links: 无冒号相对路径 / 无斜杠 token / 路径尾数字歧义都不误判", {
    // a/b 本身仍不算链接
    DOCTEST_CHECK(findLinks("a/b").empty());
    // 时间/比例这类无路径分隔符的 :数字 不算
    DOCTEST_CHECK(findLinks("12:34").empty());
    DOCTEST_CHECK(findLinks("foo:42").empty());
    // 路径以数字结尾时单冒号按 line 解析（不吞掉路径里的数字当列号）
    const auto trailingDigit = findLinks("src/a1:12");
    DOCTEST_REQUIRE(trailingDigit.size() == 1);
    DOCTEST_CHECK_EQ(trailingDigit[0].target, std::string("src/a1"));
    DOCTEST_CHECK_EQ(trailingDigit[0].line, 12);
    DOCTEST_CHECK_EQ(trailingDigit[0].column, 0);
    // 尾巴句读不吞：区间止于定位号
    const auto trailingColon = findLinks("src/a.cpp:12:5:");
    DOCTEST_REQUIRE(trailingColon.size() == 1);
    DOCTEST_CHECK_EQ(trailingColon[0].target, std::string("src/a.cpp"));
    DOCTEST_CHECK_EQ(trailingColon[0].line, 12);
    DOCTEST_CHECK_EQ(trailingColon[0].column, 5);
    DOCTEST_CHECK_EQ(trailingColon[0].colEnd, 14);
    return true;
})

REGISTER_TEST(terminalHyperlinkRunBounds,
              "terminal links: OSC8 run 区间（中间命中/首尾边界/全 0/越界）", {
    const std::vector<uint16_t> ids = {0, 0, 7, 7, 7, 0, 9, 9, 0};
    // 区间中间与两侧端点都展开到同一非零 id 的完整连续段
    DOCTEST_CHECK(terminal::hyperlinkRunBounds(ids, 3) == std::make_pair(2, 5));
    DOCTEST_CHECK(terminal::hyperlinkRunBounds(ids, 2) == std::make_pair(2, 5));
    DOCTEST_CHECK(terminal::hyperlinkRunBounds(ids, 4) == std::make_pair(2, 5));
    // 行首段 / 行尾段（无右侧邻居）
    DOCTEST_CHECK(terminal::hyperlinkRunBounds({5, 5, 0}, 0) == std::make_pair(0, 2));
    DOCTEST_CHECK(terminal::hyperlinkRunBounds(ids, 7) == std::make_pair(6, 8));
    // 0 与非链接邻居 = 无链接；越界（负数/等于长度/空）同样无链接
    DOCTEST_CHECK(terminal::hyperlinkRunBounds(ids, 5) == std::make_pair(0, 0));
    DOCTEST_CHECK(terminal::hyperlinkRunBounds(ids, 0) == std::make_pair(0, 0));
    DOCTEST_CHECK(terminal::hyperlinkRunBounds(ids, -1) == std::make_pair(0, 0));
    DOCTEST_CHECK(terminal::hyperlinkRunBounds(ids, 9) == std::make_pair(0, 0));
    DOCTEST_CHECK(terminal::hyperlinkRunBounds({}, 0) == std::make_pair(0, 0));
    DOCTEST_CHECK(terminal::hyperlinkRunBounds({0, 0, 0}, 1) == std::make_pair(0, 0));
    return true;
})

REGISTER_TEST(terminalHyperlinkTooltipText,
              "terminal links: 提示文本截断（≤60 码点 + 省略号，不切多字节）", {
    // 超长 ASCII：恰好保留 60 个码点再追加省略号
    const std::string longUrl = "https://example.com/" + std::string(80, 'a');
    const std::string cut = terminal::hyperlinkTooltipText(longUrl);
    DOCTEST_CHECK_EQ(cut.size(), static_cast<size_t>(60 + std::string("…").size()));
    DOCTEST_CHECK_EQ(cut.substr(60), std::string("…"));
    DOCTEST_CHECK_EQ(cut.substr(0, 60), longUrl.substr(0, 60));
    // 恰好 60 码点 / 短文本 = 原样返回，不追加省略号
    const std::string exact60(60, 'x');
    DOCTEST_CHECK_EQ(terminal::hyperlinkTooltipText(exact60), exact60);
    DOCTEST_CHECK_EQ(terminal::hyperlinkTooltipText("https://a.b/c"), std::string("https://a.b/c"));
    // 多字节：每汉字 3 字节，截断点仍落在码点边界（60×3 字节 + "…"）
    std::string cjk;
    for (int i = 0; i < 70; ++i) cjk += "链";
    const std::string cjkCut = terminal::hyperlinkTooltipText(cjk);
    DOCTEST_CHECK_EQ(cjkCut.size(), static_cast<size_t>(60 * 3 + std::string("…").size()));
    DOCTEST_CHECK_EQ(cjkCut.substr(0, 60 * 3), cjk.substr(0, 60 * 3));
    return true;
})

REGISTER_TEST(terminalHyperlinkRuns,
              "terminal links: 整行 id 掩码 → 非零 run 列表（跳过 0 段/相邻同 id 合并/边界）", {
    using terminal::hyperlinkRuns;
    using Runs = std::vector<std::pair<int, int>>;
    // 空行 / 全无链接 → 零 run（不画任何下划线）
    DOCTEST_CHECK(hyperlinkRuns({}) == Runs{});
    DOCTEST_CHECK(hyperlinkRuns({0, 0, 0}) == Runs{});
    // 单链接：左闭右开
    DOCTEST_CHECK(hyperlinkRuns({0, 7, 7, 7, 0}) == (Runs{{1, 4}}));
    // 两个不同链接之间隔 0：两段
    DOCTEST_CHECK(hyperlinkRuns({3, 3, 0, 5, 5}) == (Runs{{0, 2}, {3, 5}}));
    // 相邻不同 id 不合并（视觉上两条下划线仍然相邻，但语义两个链接）
    DOCTEST_CHECK(hyperlinkRuns({1, 2, 2, 1}) == (Runs{{0, 1}, {1, 3}, {3, 4}}));
    // 行首行尾贴边
    DOCTEST_CHECK(hyperlinkRuns({9}) == (Runs{{0, 1}}));
    DOCTEST_CHECK(hyperlinkRuns({9, 0}) == (Runs{{0, 1}}));
    return true;
})

// bug#644①：恒态下划线由 hyperlinkRuns 驱动——链接段出带、非链接段零带、多链接各一段。
// 渲染层按 run 画 1px 带（terminal_page.cpp 层 3.75），本用例钉 run 划分口径。
REGISTER_TEST(terminal_link_static_underline_runs,
              "terminal links: 恒态下划线 run 划分（链接段出带/非链接段零带/多链接各一段）", {
    using terminal::hyperlinkRuns;
    const auto runs = hyperlinkRuns({0, 7, 7, 7, 0});
    DOCTEST_REQUIRE(runs.size() == 1);
    DOCTEST_CHECK_EQ(runs[0].first, 1);
    DOCTEST_CHECK_EQ(runs[0].second, 4);
    DOCTEST_CHECK(hyperlinkRuns({0, 0, 0, 0}).empty());
    const auto two = hyperlinkRuns({0, 7, 7, 0, 9, 9, 0});
    DOCTEST_REQUIRE(two.size() == 2);
    DOCTEST_CHECK_EQ(two[0].first, 1);
    DOCTEST_CHECK_EQ(two[0].second, 3);
    DOCTEST_CHECK_EQ(two[1].first, 4);
    DOCTEST_CHECK_EQ(two[1].second, 6);
    return true;
})
