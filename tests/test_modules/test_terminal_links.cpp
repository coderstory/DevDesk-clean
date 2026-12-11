// M2 Task 7：终端行内链接识别（URL / 绝对路径）纯逻辑单测。
// 钉死：截止/剥尾规则、路径前缀与排除项、CJK 列口径、多链接升序不重叠、linkAtColumn 边界。
#include "doctest.h"

#include "module_terminal/terminal_links.h"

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
