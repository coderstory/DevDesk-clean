// tests/test_modules/test_md_mermaid.cpp
// need559 mermaid 预览分流模型层单测：分流决策（flowchart 出图 / 非 mermaid 不
// 劫持 / parse 失败与 erDiagram、sequence 降级）+ 脏块缓存（命中/作废/回收/
// 负结果缓存）+ 块高缩放（超宽只缩不放）。重放为 DSL 的真窗口观感属收口阶段
// 探针（任务书验证口径：开发阶段只编译不跑）。
// 跨文件前提：vendor 引擎对 erDiagram 报 "not supported"、对 sequence 能 parse——
// 但本期门控 flowchart-only（任务书范围），sequence 也降级是【有意行为】不是漏。
#include "doctest.h"
#include "module_markdown/md_block_model.h"
#include "module_markdown/md_mermaid_render.h"

#include <cmath>
#include <string>

using module::markdown::MdBlockKind;
using module::markdown::MdMermaidCache;
using module::markdown::MdMermaidEntry;
using module::markdown::MdMermaidStatus;
using module::markdown::MdMermaidStyle;
using module::markdown::mdBlockHash;
using module::markdown::mdMermaidBlockHeight;
using module::markdown::mdMermaidCompute;
using module::markdown::mdMermaidCachedEntry;
using module::markdown::segmentMarkdownBlocks;

namespace {

// 测试注入面：值任意可辨，只要求两两不同（缓存作废断言用色差）
MdMermaidStyle testStyle() {
    MdMermaidStyle s;
    s.fontSize = 14.0f;
    s.lineHeight = 20.0f;
    s.text = eui::Color{1.0f, 0.0f, 0.0f, 1.0f};
    s.textDisabled = eui::Color{0.0f, 1.0f, 0.0f, 1.0f};
    s.windowBg = eui::Color{0.0f, 0.0f, 1.0f, 1.0f};
    s.frameBg = eui::Color{1.0f, 1.0f, 0.0f, 1.0f};
    s.frameBgHovered = eui::Color{1.0f, 0.0f, 1.0f, 1.0f};
    return s;
}

// 块模型切出的 CodeFence 块源码（与生产同源：mdDrawBlockFlowCore 拿到的就是它）
std::string fenceSourceOf(const std::string& doc) {
    const auto blocks = segmentMarkdownBlocks(doc);
    for (const auto& b : blocks) {
        if (b.kind == MdBlockKind::CodeFence) {
            return doc.substr(b.start, b.end - b.start);
        }
    }
    return "";
}

// 简单 flowchart LR：矩形/菱形节点 + 带标签边（用户实际用法形态）
const char* kFlowchartDoc =
    "```mermaid\nflowchart LR\nA[开始] --> B{判定}\nB -->|是| C[结束]\nB -->|否| A\n```\n";

bool hasTextCmd(const MdMermaidEntry& e) {
    for (const auto& c : e.cmds) {
        if (c.kind == ImDrawCmd::Text) return true;
    }
    return false;
}

} // namespace

REGISTER_TEST(md_mermaid_dispatch_flowchart_ok,
              "md_mermaid: flowchart 出图（分流不误降级，防用户图不渲染回归）", {
    const std::string src = fenceSourceOf(kFlowchartDoc);
    DOCTEST_REQUIRE(!src.empty());
    const MdMermaidEntry e = mdMermaidCompute(src, testStyle());
    DOCTEST_CHECK_EQ(static_cast<int>(e.status), static_cast<int>(MdMermaidStatus::Ok));
    DOCTEST_CHECK(e.error.empty());
    DOCTEST_CHECK(e.width > 0.0f);
    DOCTEST_CHECK(e.height > 0.0f);
    DOCTEST_REQUIRE(e.cmds.size() >= 5u);  // 节点+边+箭头+标签的命令面
    DOCTEST_CHECK(hasTextCmd(e));          // 标签文本必须进命令流
    // 命令坐标落在图内容盒内（±1px 采样余量）——越界即记录/尺寸契约破坏
    for (const auto& c : e.cmds) {
        DOCTEST_CHECK(c.a.x <= e.width + 1.0f);
        DOCTEST_CHECK(c.a.y <= e.height + 1.0f);
    }
    return true;
})

REGISTER_TEST(md_mermaid_dispatch_not_mermaid,
              "md_mermaid: 非 mermaid 代码块 NotMermaid（防分流劫持普通高亮块）", {
    const std::string src = fenceSourceOf("```cpp\nint a;\n```\n");
    const MdMermaidEntry e = mdMermaidCompute(src, testStyle());
    DOCTEST_CHECK_EQ(static_cast<int>(e.status),
                     static_cast<int>(MdMermaidStatus::NotMermaid));
    DOCTEST_CHECK(e.cmds.empty());
    // lang 大小写不敏感（Mermaid 也命中）
    const MdMermaidEntry upper = mdMermaidCompute(
        fenceSourceOf("```Mermaid\nflowchart TD\nA --> B\n```\n"), testStyle());
    DOCTEST_CHECK_EQ(static_cast<int>(upper.status), static_cast<int>(MdMermaidStatus::Ok));
    return true;
})

REGISTER_TEST(md_mermaid_dispatch_parse_error,
              "md_mermaid: 语法错误 Failed（防坏源码走图路径而非降级）", {
    const MdMermaidEntry e = mdMermaidCompute(
        fenceSourceOf("```mermaid\nflowchart LR\nA -->>\n```\n"), testStyle());
    DOCTEST_CHECK_EQ(static_cast<int>(e.status), static_cast<int>(MdMermaidStatus::Failed));
    DOCTEST_CHECK(!e.error.empty());
    DOCTEST_CHECK(e.error.rfind("line", 0) == 0);  // vendor 错误契约 "line N: ..."
    DOCTEST_CHECK(e.cmds.empty());
    return true;
})

REGISTER_TEST(md_mermaid_dispatch_er_unsupported,
              "md_mermaid: erDiagram 降级（引擎不支持，ER 属二期，防误吞）", {
    const MdMermaidEntry e = mdMermaidCompute(
        fenceSourceOf("```mermaid\nerDiagram\nCUSTOMER ||--o{ ORDER : places\n```\n"),
        testStyle());
    DOCTEST_CHECK_EQ(static_cast<int>(e.status), static_cast<int>(MdMermaidStatus::Failed));
    DOCTEST_CHECK(!e.error.empty());
    return true;
})

REGISTER_TEST(md_mermaid_dispatch_sequence_flowchart_only,
              "md_mermaid: sequenceDiagram 降级（本期 flowchart-only 门，有意行为）", {
    // 引擎本身能 parse sequence；范围门把它降级。若未来放开 sequence，改门条件
    // 时本用例同步改——先锁「今天不该渲染」。
    const MdMermaidEntry e = mdMermaidCompute(
        fenceSourceOf("```mermaid\nsequenceDiagram\nA->>B: hi\n```\n"), testStyle());
    DOCTEST_CHECK_EQ(static_cast<int>(e.status), static_cast<int>(MdMermaidStatus::Failed));
    DOCTEST_CHECK(e.cmds.empty());
    return true;
})

REGISTER_TEST(md_mermaid_cache_hit_invalidate,
              "md_mermaid: 缓存命中/作废（hash、字号、色变都重算，防主题切换残图）", {
    MdMermaidCache cache;
    const std::string src = fenceSourceOf(kFlowchartDoc);
    const uint64_t hash = mdBlockHash(src);
    const MdMermaidStyle s = testStyle();

    DOCTEST_CHECK(cache.get(1, hash, s) == nullptr);   // 冷 miss
    cache.put(1, hash, mdMermaidCompute(src, s));
    DOCTEST_CHECK(cache.get(1, hash, s) != nullptr);   // 命中
    DOCTEST_CHECK_EQ(cache.hits(), 1u);
    DOCTEST_CHECK_EQ(cache.misses(), 1u);

    DOCTEST_CHECK(cache.get(1, hash + 1, s) == nullptr);  // 内容变 → 重算
    DOCTEST_CHECK(cache.get(2, hash, s) == nullptr);      // 块实例变 → 重算

    MdMermaidStyle bigger = s;
    bigger.fontSize = 18.0f;  // layout 字号变 → 必须重排
    DOCTEST_CHECK(cache.get(1, hash, bigger) == nullptr);

    MdMermaidStyle recolored = s;
    recolored.frameBg = eui::Color{0.5f, 0.5f, 0.5f, 1.0f};  // 主题切色 → 必须重录
    DOCTEST_CHECK(cache.get(1, hash, recolored) == nullptr);

    // 回收：活跃集不含 1 → 条目删除（防删除块的条目常驻）
    cache.pruneActive({2});
    DOCTEST_CHECK_EQ(cache.size(), 0u);
    DOCTEST_CHECK(cache.get(1, hash, s) == nullptr);
    return true;
})

REGISTER_TEST(md_mermaid_cached_entry_negative_caching,
              "md_mermaid: Failed/NotMermaid 负结果入缓存（防逐帧重 parse 降级块）", {
    MdMermaidCache cache;
    const std::string doc = "```mermaid\nerDiagram\nX ||--|| Y : r\n```\n";
    const auto blocks = segmentMarkdownBlocks(doc);
    DOCTEST_REQUIRE(!blocks.empty());
    const MdMermaidStyle s = testStyle();

    const MdMermaidEntry* e1 = mdMermaidCachedEntry(cache, blocks[0], doc, s);
    DOCTEST_REQUIRE(e1 != nullptr);
    DOCTEST_CHECK_EQ(static_cast<int>(e1->status), static_cast<int>(MdMermaidStatus::Failed));
    const uint64_t missesBefore = cache.misses();
    const MdMermaidEntry* e2 = mdMermaidCachedEntry(cache, blocks[0], doc, s);
    DOCTEST_CHECK(e2 != nullptr);
    DOCTEST_CHECK_EQ(cache.misses(), missesBefore);  // 二次取值零重算
    DOCTEST_CHECK_EQ(cache.size(), 1u);
    return true;
})

REGISTER_TEST(md_mermaid_block_height_fit_scale,
              "md_mermaid: 块高 = 图高 + 双 padding；超宽只缩不放（几何与渲染同源）", {
    MdMermaidEntry e;
    e.status = MdMermaidStatus::Ok;
    e.width = 400.0f;
    e.height = 200.0f;

    components::MarkdownStyle style;  // 缺省：codePadding 12
    const float pad = style.codePadding * 2.0f;

    // 窄图不放大：可用宽 800 → 高 200 + pad
    DOCTEST_CHECK_EQ(mdMermaidBlockHeight(e, 800.0f, style), 200.0f + pad);
    // 超宽等比缩到适配：contentWidth=224 → avail=200 → scale=0.5 → 高 100 + pad
    const float h = mdMermaidBlockHeight(e, 224.0f, style);
    DOCTEST_CHECK(std::abs(h - (100.0f + pad)) <= 0.01f);
    return true;
})

REGISTER_TEST(md_mermaid_cjk_label_laid_out,
              "md_mermaid: CJK 标签完整进命令流（防多字节截断/丢标签）", {
    const std::string src = fenceSourceOf(
        "```mermaid\nflowchart TD\n节点甲[中文标签一] --> 节点乙[中文标签二]\n```\n");
    const MdMermaidEntry e = mdMermaidCompute(src, testStyle());
    DOCTEST_CHECK_EQ(static_cast<int>(e.status), static_cast<int>(MdMermaidStatus::Ok));
    bool sawFull = false;
    for (const auto& c : e.cmds) {
        if (c.kind == ImDrawCmd::Text && c.text.find("中文标签一") != std::string::npos) {
            sawFull = true;
        }
    }
    DOCTEST_CHECK(sawFull);
    return true;
})
