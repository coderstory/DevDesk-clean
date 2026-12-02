// src/module_markdown/md_mermaid_render.cpp
// md 预览 mermaid 图渲染适配层（need559，路线 A：vendor pthom/imgui_rich_md mermaid
// 后端 + EUI-NEO shim 重放）。管线：块源码 → scanFences 提 lang/content →
// RichMd::Mermaid::Parse（失败/非 flowchart → 降级）→ Layout（EUI-NEO 真实测宽，
// CJK 精确）→ Draw 记录 ImDrawCmd → 重放为 EUI-NEO DSL。
// 线段画法 = 胶囊 polygon（linechart.h / logo.cpp 已验证的圆帽斜线惯例——dsl 无
// stroke 原语）；多边形描边同因 PolygonPrimitive 无 border，退化为逐边胶囊。
#include "md_mermaid_render.h"
#include <eui/dsl_layout.h>
#include <eui/dsl_shapes.h>
#include <eui/dsl_text.h>
#include "md_block_interact.h"

#include "mermaid_model.h"

#include <core/render/text.h>
#include <ui_kit/text_highlight/md_fence_scan.h>
#include <ui_kit/text_metrics.h>

#include <core/logging.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>

namespace module::markdown {

namespace {

// EUI-NEO 真实文本测宽注入（一次注册，进程生命周期有效）：shim 的 CalcTextSize
// 全部经此——CJK 标签按 FreeType shaping 精确测宽，禁等宽近似（need559 红线）。
// [[maybe_unused]] 不可删：本 TU 无引用，clang -Wunused-const-variable 会报。
[[maybe_unused]] const bool kMeasureRegistered = [] {
    ImGui::ShimSetMeasure([](const char* begin, const char* end,
                             const ImGui::ShimFont& font) -> float {
        const std::string text(begin, end);
        return core::TextPrimitive::measureTextWidth(text, font.fontFamily,
                                                      font.fontSize, 400);
    });
    return true;
}();

bool isFenceSpace(char c) {
    return c == ' ' || c == '\t' || c == '\r';
}

// 围栏拆解（md4c MD_LANG 语义，与 mdPreviewCodeHighlight 同源口径）：
// 单围栏块的 lang（info 首词）+ 内容源码；非单围栏 = 上游分块异常，valid=false。
struct FenceParts {
    bool valid = false;
    std::string lang;
    std::string content;
};

FenceParts fencePartsOf(const std::string& src) {
    const std::vector<MdFenceBlock> fences = scanFences(src);
    if (fences.size() != 1) return {};
    const MdFenceBlock& f = fences[0];
    if (f.openLineStart > f.contentStart || f.contentStart > f.contentEnd ||
        f.contentEnd > src.size()) {
        return {};  // 防御：区间不自洽（理论不可达，同高亮路径）
    }
    FenceParts out;
    out.valid = true;
    const size_t openLineEnd = src.find('\n', f.openLineStart);
    const size_t openLineLen = (openLineEnd == std::string::npos ? src.size()
                                                                 : openLineEnd) -
                                f.openLineStart;
    std::string_view openLine(src.data() + f.openLineStart, openLineLen);
    while (!openLine.empty() && openLine.back() == '\r') openLine.remove_suffix(1);
    size_t i = 0;
    while (i < openLine.size() && isFenceSpace(openLine[i])) ++i;
    if (i < openLine.size() && (openLine[i] == '`' || openLine[i] == '~')) {
        const char fenceChar = openLine[i];
        size_t ticks = 0;
        while (i + ticks < openLine.size() && openLine[i + ticks] == fenceChar) ++ticks;
        std::string_view info = openLine.substr(std::min(i + ticks, openLine.size()));
        size_t s = 0;
        while (s < info.size() && isFenceSpace(info[s])) ++s;
        size_t e = s;
        while (e < info.size() && !isFenceSpace(info[e])) ++e;
        out.lang.assign(info.substr(s, e - s));
    }
    out.content = src.substr(f.contentStart, f.contentEnd - f.contentStart);
    return out;
}

std::string lowercaseAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

ImVec4 toImVec4(const eui::Color& c) {
    return ImVec4(c.r, c.g, c.b, c.a);
}

eui::Color toEuiColor(const ImVec4& c) {
    return eui::Color{c.x, c.y, c.z, c.w};
}

eui::Color colorFromU32(ImU32 col) {
    return toEuiColor(ImGui::ColorConvertU32ToFloat4(col));
}

// ── 几何采样助手（linechart.h 同款惯例；局部实现避免跨头私有依赖） ──────────
constexpr int kArcSegments = 8;      // 半圆弧采样（胶囊端帽，linechart 同值）
constexpr int kEllipseSegments = 24; // 椭圆/圆多边形采样（填充）

void appendArc(std::vector<core::Vec2>& points, float cx, float cy, float rx,
               float ry, float angleStart, float angleEnd) {
    for (int i = 0; i <= kArcSegments; ++i) {
        const float t =
            angleStart + (angleEnd - angleStart) * static_cast<float>(i) / kArcSegments;
        points.push_back({cx + rx * std::cos(t), cy + ry * std::sin(t)});
    }
}

std::vector<ImVec2> ellipsePoints(float cx, float cy, float rx, float ry) {
    std::vector<ImVec2> points;
    points.reserve(kEllipseSegments);
    constexpr float kTau = 6.28318530718f;
    for (int i = 0; i < kEllipseSegments; ++i) {
        const float t = kTau * static_cast<float>(i) / kEllipseSegments;
        points.push_back(ImVec2(cx + rx * std::cos(t), cy + ry * std::sin(t)));
    }
    return points;
}

// 圆帽线段 = 胶囊 polygon（dsl 无 stroke 原语的仓库惯例画法，linechart.h 同款）。
// 坐标契约：points 相对 (originX, originY)，元素 x/y/size 用同一 origin 与外扩 bbox。
void drawCapsule(eui::Ui& ui, const std::string& id, float x1, float y1, float x2,
                 float y2, float thickness, const eui::Color& color) {
    const float radius = std::max(0.5f, thickness * 0.5f);
    const float dx = x2 - x1, dy = y2 - y1;
    const float length = std::sqrt(dx * dx + dy * dy);
    std::vector<core::Vec2> points;
    points.reserve(18u);
    if (length <= 0.001f) {
        appendArc(points, x1, y1, radius, radius, 0.0f, 6.28318530718f);
    } else {
        const float angle = std::atan2(dy, dx);
        const float normal = angle + 1.57079632679f;
        appendArc(points, x2, y2, radius, radius, normal, normal - 3.14159265359f);
        appendArc(points, x1, y1, radius, radius, normal - 3.14159265359f,
                  normal - 6.28318530718f);
    }
    const float originX = std::min(x1, x2) - radius;
    const float originY = std::min(y1, y2) - radius;
    for (auto& p : points) {
        p.x -= originX;
        p.y -= originY;
    }
    ui.polygon(id)
        .position(originX, originY)
        .size(std::fabs(x2 - x1) + radius * 2.0f, std::fabs(y2 - y1) + radius * 2.0f)
        .points(std::move(points))
        .color(color)
        .build();
}

// 重放缩放：内容宽超可用宽时等比缩到适配（只缩不放），缩放系数对坐标/线宽/字号统一。
float fitScale(const MdMermaidEntry& e, float contentWidth,
               const components::MarkdownStyle& style) {
    const float avail = std::max(1.0f, contentWidth - style.codePadding * 2.0f);
    return (e.width > avail) ? avail / e.width : 1.0f;
}

// 折线（开放/闭合）逐边胶囊；闭合补尾→首段。PolygonPrimitive 无 border，
// 多边形族描边统一退化为本画法（边数少的形状视觉圆角连接，可接受）。
void drawPolylineEdges(eui::Ui& ui, const std::string& id,
                       const std::vector<ImVec2>& pts, bool closed, float thickness,
                       const eui::Color& color, float scale, float pad) {
    const size_t count = pts.size();
    if (count < 2) return;
    const size_t segments = closed ? count : count - 1;
    for (size_t i = 0; i < segments; ++i) {
        const ImVec2& p = pts[i];
        const ImVec2& q = pts[(i + 1) % count];
        drawCapsule(ui, id + ".e" + std::to_string(i), pad + p.x * scale,
                    pad + p.y * scale, pad + q.x * scale, pad + q.y * scale,
                    thickness * scale, color);
    }
}

// 多边形填充（点已缩放 + 平移 pad）。元素 origin = 外扩 1px 的 bbox 左上，点转局部。
void drawFilledPoly(eui::Ui& ui, const std::string& id, std::vector<ImVec2> pts,
                    const eui::Color& color, float scale, float pad) {
    if (pts.size() < 3) return;
    float minX = pts[0].x, minY = pts[0].y, maxX = pts[0].x, maxY = pts[0].y;
    std::vector<core::Vec2> local;
    local.reserve(pts.size());
    for (const ImVec2& p : pts) {
        const float x = pad + p.x * scale, y = pad + p.y * scale;
        minX = std::min(minX, x);
        minY = std::min(minY, y);
        maxX = std::max(maxX, x);
        maxY = std::max(maxY, y);
    }
    for (const ImVec2& p : pts) {
        local.push_back({pad + p.x * scale - minX, pad + p.y * scale - minY});
    }
    ui.polygon(id)
        .position(minX, minY)
        .size(std::max(1.0f, maxX - minX), std::max(1.0f, maxY - minY))
        .points(std::move(local))
        .color(color)
        .build();
}

} // namespace

MdMermaidStyle mdMermaidStyleFor(const components::MarkdownStyle& style,
                                 const core::theme::Tokens& t) {
    // 字号/行高与预览代码块同口径（codeSize + 6）；图内色全部来自现有 token，
    // 映射：Text→textPrimary（标签），WindowBg→surface（subgraph 盒），FrameBg→
    // surfaceElevated（节点底，压 surface 盒上再抬一档），FrameBgHovered→
    // primarySoftBg（note/判定节点底），TextDisabled→textSecondary（次级字）。
    MdMermaidStyle s;
    s.fontSize = style.codeSize;
    s.lineHeight = style.codeSize + 6.0f;
    s.text = t.colors.textPrimary;
    s.textDisabled = t.colors.textSecondary;
    s.windowBg = t.colors.surface;
    s.frameBg = t.colors.surfaceElevated;
    s.frameBgHovered = t.colors.primarySoftBg;
    return s;
}

MdMermaidEntry mdMermaidCompute(std::string_view blockSource,
                                const MdMermaidStyle& style) {
    MdMermaidEntry out;
    out.style = style;
    const std::string src(blockSource);
    const FenceParts fence = fencePartsOf(src);
    if (!fence.valid || lowercaseAscii(fence.lang) != "mermaid") {
        out.status = MdMermaidStatus::NotMermaid;
        return out;
    }

    // 注入会话字体与配色（Layout 与 Draw 共用同一状态；标签走默认 UI 字体族）
    ImGui::ShimFont shimFont;
    shimFont.fontSize = style.fontSize;
    shimFont.lineHeight = style.lineHeight;
    ImGui::ShimSetFont(shimFont);
    ImGui::ShimSetStyleColor(ImGuiCol_Text, toImVec4(style.text));
    ImGui::ShimSetStyleColor(ImGuiCol_TextDisabled, toImVec4(style.textDisabled));
    ImGui::ShimSetStyleColor(ImGuiCol_WindowBg, toImVec4(style.windowBg));
    ImGui::ShimSetStyleColor(ImGuiCol_FrameBg, toImVec4(style.frameBg));
    ImGui::ShimSetStyleColor(ImGuiCol_FrameBgHovered, toImVec4(style.frameBgHovered));

    RichMd::Mermaid::Diagram diagram = RichMd::Mermaid::Parse(fence.content);
    if (!diagram.error.empty()) {
        // parse 失败（语法错误 / erDiagram 等引擎不支持类型）：vendor 哲学 = 原样
        // 代码块 + 出错行号；降级由调用方走原高亮路径。
        out.status = MdMermaidStatus::Failed;
        out.error = diagram.error;
        LOG_DEBUG("[mermaid] 块降级为代码块: " + out.error);
        return out;
    }
    if (diagram.kind != RichMd::Mermaid::DiagramKind::Flowchart) {
        // 引擎支持 sequence/class，但 need559 本期只交付 flowchart（ER 二期）：
        // 其余类型降级代码块（回原路，不是新画法）。
        out.status = MdMermaidStatus::Failed;
        out.error = "line 1: only flowchart is enabled in this build";
        return out;
    }

    RichMd::Mermaid::Layout(diagram);
    const ImVec2 size = RichMd::Mermaid::DiagramSize(diagram);
    ImDrawList recorder;
    ImGui::ShimBeginDraw(&recorder, ImVec2(0.0f, 0.0f));
    RichMd::Mermaid::Draw(diagram);
    ImGui::ShimEndDraw();
    out.cmds = recorder.take();
    out.width = size.x;
    out.height = size.y;
    out.status = MdMermaidStatus::Ok;
    return out;
}

float mdMermaidBlockHeight(const MdMermaidEntry& e, float contentWidth,
                           const components::MarkdownStyle& style) {
    return e.height * fitScale(e, contentWidth, style) + style.codePadding * 2.0f;
}

const MdMermaidEntry* mdMermaidCachedEntry(MdMermaidCache& cache, const MdBlock& b,
                                           std::string_view docText,
                                           const MdMermaidStyle& style) {
    const MdMermaidEntry* entry = cache.get(b.stableId, b.hash, style);
    if (!entry) {
        cache.put(b.stableId, b.hash,
                  mdMermaidCompute(docText.substr(b.start, b.end - b.start), style));
        entry = cache.get(b.stableId, b.hash, style);
    }
    return entry;
}

void mdMermaidDrawBlock(eui::Ui& ui, const std::string& partId,
                        const MdMermaidEntry& e, float contentWidth,
                        const components::MarkdownStyle& style, bool hovered,
                        const eui::Color& hoverTint) {
    const float scale = fitScale(e, contentWidth, style);
    const float blockHeight = mdMermaidBlockHeight(e, contentWidth, style);
    const float pad = style.codePadding;
    ui.stack(partId)
        .width(contentWidth)
        .height(blockHeight)
        .content([&] {
            // 底板与代码块同款（codeBackground + hover 混色 + 同圆角）
            ui.rect(partId + ".bg")
                .size(contentWidth, blockHeight)
                .color(hovered ? mdHoverMix(style.codeBackground, hoverTint, 0.5f)
                               : style.codeBackground)
                .radius(style.radius)
                .build();

            // 命令流重放：记录序 = 绘制序（subgraph 盒 → 边 → 节点 → 文本），
            // EUI-NEO stack 后序在上，z 序与 vendor 绘制序一致。
            for (size_t i = 0; i < e.cmds.size(); ++i) {
                const ImDrawCmd& c = e.cmds[i];
                const std::string id = partId + ".m" + std::to_string(i);
                const eui::Color col = colorFromU32(c.col);
                switch (c.kind) {
                case ImDrawCmd::Line:
                    drawCapsule(ui, id, pad + c.a.x * scale, pad + c.a.y * scale,
                                pad + c.b.x * scale, pad + c.b.y * scale,
                                c.thickness, col);
                    break;
                case ImDrawCmd::RectFilled:
                    ui.rect(id)
                        .position(pad + c.a.x * scale, pad + c.a.y * scale)
                        .size((c.b.x - c.a.x) * scale, (c.b.y - c.a.y) * scale)
                        .radius(c.rounding * scale)
                        .color(col)
                        .build();
                    break;
                case ImDrawCmd::RectStroke:
                    // rect 原生 border：描边矩形走 border（多边形族无此能力才退化胶囊）
                    ui.rect(id)
                        .position(pad + c.a.x * scale, pad + c.a.y * scale)
                        .size((c.b.x - c.a.x) * scale, (c.b.y - c.a.y) * scale)
                        .radius(c.rounding * scale)
                        .color(eui::Color{0.0f, 0.0f, 0.0f, 0.0f})
                        .border(std::max(1.0f, c.thickness * scale), col)
                        .build();
                    break;
                case ImDrawCmd::CircleFilled:
                    ui.rect(id)
                        .position(pad + c.a.x * scale - c.b.x * scale,
                                  pad + c.a.y * scale - c.b.x * scale)
                        .size(c.b.x * 2.0f * scale, c.b.x * 2.0f * scale)
                        .radius(c.b.x * scale)
                        .color(col)
                        .build();
                    break;
                case ImDrawCmd::CircleStroke:
                    ui.rect(id)
                        .position(pad + c.a.x * scale - c.b.x * scale,
                                  pad + c.a.y * scale - c.b.x * scale)
                        .size(c.b.x * 2.0f * scale, c.b.x * 2.0f * scale)
                        .radius(c.b.x * scale)
                        .color(eui::Color{0.0f, 0.0f, 0.0f, 0.0f})
                        .border(std::max(1.0f, c.thickness * scale), col)
                        .build();
                    break;
                case ImDrawCmd::EllipseFilled:
                    drawFilledPoly(ui, id,
                                   ellipsePoints(c.a.x, c.a.y, c.b.x, c.b.y), col,
                                   scale, pad);
                    break;
                case ImDrawCmd::EllipseStroke: {
                    // PolygonPrimitive 无 border：椭圆描边 = 采样点逐边胶囊
                    const auto pts = ellipsePoints(c.a.x, c.a.y, c.b.x, c.b.y);
                    drawPolylineEdges(ui, id, pts, /*closed=*/true, c.thickness, col,
                                      scale, pad);
                    break;
                }
                case ImDrawCmd::TriangleFilled:
                    drawFilledPoly(ui, id, {c.a, c.b, c.c}, col, scale, pad);
                    break;
                case ImDrawCmd::TriangleStroke: {
                    const std::vector<ImVec2> pts{c.a, c.b, c.c};
                    drawPolylineEdges(ui, id, pts, /*closed=*/true, c.thickness, col,
                                      scale, pad);
                    break;
                }
                case ImDrawCmd::PolyFilled:
                    drawFilledPoly(ui, id, c.pts, col, scale, pad);
                    break;
                case ImDrawCmd::PolyStroke:
                    drawPolylineEdges(ui, id, c.pts, /*closed=*/true, c.thickness, col,
                                      scale, pad);
                    break;
                case ImDrawCmd::PolylineOpen:
                    drawPolylineEdges(ui, id, c.pts, /*closed=*/false, c.thickness,
                                      col, scale, pad);
                    break;
                case ImDrawCmd::Text: {
                    // 单行盒：高 = lineHeight*scale、不换行（vendor 居中定位已按
                    // 测宽算好 x 左缘）；宽用真实测宽 × scale 防 EUI 侧截断。
                    const float fs = c.fontSize * scale;
                    const float lh = c.lineHeight * scale;
                    const float tw = ui_kit::cachedTextWidth(c.text, fs, 400.0f) * scale;
                    ui.text(id)
                        .position(pad + c.a.x * scale, pad + c.a.y * scale)
                        .width(tw + 1.0f)
                        .height(std::max(1.0f, lh))
                        .text(c.text)
                        .fontSize(std::max(1.0f, fs))
                        .lineHeight(std::max(1.0f, lh))
                        .color(col)
                        .build();
                    break;
                }
                }
            }
        })
        .build();
}

// ── 缓存（语义对齐 MdPreviewCodeCache：双键 + style 快照 + prune 回收） ──────

const MdMermaidEntry* MdMermaidCache::get(int stableId, uint64_t hash,
                                          const MdMermaidStyle& style) const {
    const auto it = entries_.find(stableId);
    if (it == entries_.end()) {
        ++misses_;
        return nullptr;
    }
    const Entry& e = it->second;
    // hash + style（字号/行高/五色）全等才命中：块内容变或注入面变都重算。
    const auto colorEq = [](const eui::Color& a, const eui::Color& b) {
        return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
    };
    const MdMermaidStyle& s = e.rendered.style;
    const bool styleEq =
        s.fontSize == style.fontSize && s.lineHeight == style.lineHeight &&
        colorEq(s.text, style.text) && colorEq(s.textDisabled, style.textDisabled) &&
        colorEq(s.windowBg, style.windowBg) && colorEq(s.frameBg, style.frameBg) &&
        colorEq(s.frameBgHovered, style.frameBgHovered);
    if (e.hash != hash || !styleEq) {
        ++misses_;
        return nullptr;
    }
    ++hits_;
    return &e.rendered;
}

void MdMermaidCache::put(int stableId, uint64_t hash, MdMermaidEntry entry) {
    entries_[stableId] = Entry{hash, std::move(entry)};
}

void MdMermaidCache::pruneActive(const std::vector<int>& activeStableIds) {
    std::unordered_map<int, Entry> next;
    next.reserve(activeStableIds.size());
    for (int id : activeStableIds) {
        const auto it = entries_.find(id);
        if (it != entries_.end()) {
            next.emplace(id, std::move(it->second));
        }
    }
    entries_.swap(next);
}

} // namespace module::markdown
