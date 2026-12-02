// src/module_markdown/md_mermaid_render.h
// need559：CodeFence(mermaid) → vendored RichMd::Mermaid 引擎 parse/layout/draw，
// Draw 命令经 imgui shim 落成 ImDrawCmd 流，由本文件的重放器画成 EUI-NEO DSL。
// 分层：vendor（third_party/imgui_rich_md_mermaid，纯 C++17 零 EUI 依赖）→
// 本适配层（字体/测宽/主题色注入 + 缓存 + DSL 重放）→ mdDrawBlockFlowCore 分流。
// 降级契约：非 mermaid 块 / parse 失败 / 非 flowchart 类型（erDiagram、sequence、
// gantt 等）status != Ok，调用方走原高亮代码块路径（回原路，零新画法）。
// 线程契约：同 MdPreviewCodeCache——纯状态、单 UI 线程。
#pragma once

#include "imgui.h"  // vendor shim：ImDrawCmd / ImGui 注入面
#include "md_block_model.h"

#include <eui/dsl_base.h>

#include <components/markdown.h>

#include <core/theme.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace module::markdown {

// 注入面：一次渲染会话的字体与配色（ImGuiCol_* 槽映射，全部来自现有 token，
// 图内不引入新色值）。fontSize/lineHeight 参与 layout，改字号 = 重排。
struct MdMermaidStyle {
    float fontSize = 14.0f;
    float lineHeight = 20.0f;
    eui::Color text;            // ImGuiCol_Text：节点/边标签
    eui::Color textDisabled;    // ImGuiCol_TextDisabled：frame 头等次级字
    eui::Color windowBg;        // ImGuiCol_WindowBg：subgraph 盒底
    eui::Color frameBg;         // ImGuiCol_FrameBg：节点底
    eui::Color frameBgHovered;  // ImGuiCol_FrameBgHovered：note/判定节点底
};

// 从预览 style + 主题 tokens 构造（预览渲染与几何测高共用同一构造，保证同源）。
MdMermaidStyle mdMermaidStyleFor(const components::MarkdownStyle& style,
                                 const core::theme::Tokens& t);

enum class MdMermaidStatus {
    NotMermaid,  // 围栏 lang != mermaid：不归本层管（走高亮路径，无需缓存重试）
    Failed,      // lang 是 mermaid 但 parse/layout 失败（错误源码 / erDiagram 等不支持类型）
    Ok,          // flowchart parse+layout+draw 命令已就绪
};

// 一个 mermaid 块的渲染产物。cmds 坐标 = 图局部（缩放 1.0），重放时按可用宽缩放。
struct MdMermaidEntry {
    MdMermaidStatus status = MdMermaidStatus::NotMermaid;
    std::string error;                    // Failed：parse 错误（"line N: ..."，日志/测试）
    std::vector<ImDrawCmd> cmds;          // Ok：绘制命令流
    float width = 0.0f;                   // Ok：图内容宽
    float height = 0.0f;                  // Ok：图内容高
    MdMermaidStyle style;                 // 记录时的注入面快照（命中校验）
};

// blockSource = MdBlock(kind==CodeFence) 块源码（含围栏行）。计算一个条目：
// lang 提取（scanFences 单围栏，与高亮路径同源）→ Parse → Flowchart 门 →
// Layout（真实测宽）→ Draw 记录。任何一步不过 → status 降级，不抛错。
MdMermaidEntry mdMermaidCompute(std::string_view blockSource,
                                const MdMermaidStyle& style);

// 脏块缓存：按 (stableId, 块内容 hash) 双键 + style 快照全等命中——块不变且
// 字号/配色不变零重算；pruneActive 回收删除块。语义对齐 MdPreviewCodeCache。
class MdMermaidCache {
public:
    // 命中返回条目（引用到下一次 put/prune 前有效）；未命中 nullptr 并计 miss。
    const MdMermaidEntry* get(int stableId, uint64_t hash, const MdMermaidStyle& style) const;
    void put(int stableId, uint64_t hash, MdMermaidEntry entry);
    // 只保留 activeStableIds 中的条目（预览块循环末尾调用；裁剪模式跳过，同 codeCache）
    void pruneActive(const std::vector<int>& activeStableIds);

    size_t size() const { return entries_.size(); }
    uint64_t hits() const { return hits_; }
    uint64_t misses() const { return misses_; }

private:
    struct Entry {
        uint64_t hash = 0;
        MdMermaidEntry rendered;
    };
    std::unordered_map<int, Entry> entries_;
    mutable uint64_t hits_ = 0;
    mutable uint64_t misses_ = 0;
};

// Ok 条目的块高：内容宽超可用宽时等比缩到适配（只缩不放），含双侧 padding。
// 几何测高（rebuildSyncMap）与渲染重放必须同用本函数（同源零漂移）。
float mdMermaidBlockHeight(const MdMermaidEntry& e, float contentWidth,
                           const components::MarkdownStyle& style);

// 缓存取值（miss 即计算回填，负结果也入缓存防逐帧重 parse）：几何测高与渲染核
// 共用同一条目，status Ok 时块高与渲染同源。
const MdMermaidEntry* mdMermaidCachedEntry(MdMermaidCache& cache, const MdBlock& b,
                                           std::string_view docText,
                                           const MdMermaidStyle& style);

// 重放：命令流 → EUI-NEO DSL（stack + codeBackground 底板 + 逐命令元素）。
// 线段 = 胶囊多边形（logo.cpp 同款圆帽采样）；文本 = ui.text 单行盒。
void mdMermaidDrawBlock(eui::Ui& ui, const std::string& partId,
                        const MdMermaidEntry& e, float contentWidth,
                        const components::MarkdownStyle& style, bool hovered,
                        const eui::Color& hoverTint);

} // namespace module::markdown
