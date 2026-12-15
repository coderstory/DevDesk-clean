#include "terminal_grid_widget.h"
#include <eui/dsl_layout.h>
#include <eui/dsl_shapes.h>
#include <eui/dsl_text.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <functional>
#include <unordered_map>
#include <utility>

#include "core/render/text.h"

namespace terminal {

using core::Color;

namespace {

Color hexRGB(uint32_t hex, float alpha = 1.0f) {
    return Color{
        static_cast<float>((hex >> 16) & 0xff) / 255.0f,
        static_cast<float>((hex >> 8) & 0xff) / 255.0f,
        static_cast<float>(hex & 0xff) / 255.0f,
        alpha};
}

void appendScalar(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xc0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3f));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xe0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (cp & 0x3f));
    } else {
        out += static_cast<char>(0xf0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3f));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (cp & 0x3f));
    }
}

void appendInt(std::string& out, int value) {
    char buf[16];
    const auto r = std::to_chars(buf, buf + sizeof(buf), value);
    out.append(buf, r.ptr);
}

// ── 框线/块字符程序矢量自绘（bug244，clue103 行业口径）───────────────────────
// alacritty builtin_font / wezterm custom_block_glyphs / kitty box_drawing 同款：
// 框线与块字符不走字体字形，用矩形精确填充——宽度精确 = cellW（宽字 2cellW），
// 杜绝回退字形 advance 抖动导致的表格线错位/断线。单元格归一化坐标 [0,1]²；
// 线宽逻辑 px：单 1 / 重 2；双线 = 两条 1px 线（中心距 2px，缝 1px）。

// 框线臂权重：0 无 / 1 单线 / 2 重线 / 3 双线
struct BoxArms {
    uint8_t u = 0, d = 0, l = 0, r = 0;
};

struct GlyphRect {
    float x, y, w, h;  // 归一化 [0,1]
};

constexpr int kMaxGlyphRects = 8;

struct VectorGlyphPlan {
    BoxArms arms;
    int fillN = 0;
    GlyphRect fills[kMaxGlyphRects];
};

// 框线族（单/重/双三套 + 半行线）。单双混合族（2552 ╒ / 2553 ╓ / 2555 ╕ 等）与
// 圆角（256D-2570）、对角线（2571-2573）、虚线族（2504-2509 / 254C-254F / 257C-257F）
// 不入表：画错比落回字体字形更糟，这些码点走字体路径（仍绝对网格定位，不影响列对齐）。
bool boxArmsPlan(uint32_t cp, BoxArms& a) {
    switch (cp) {
        case 0x2500: a = {0, 0, 1, 1}; return true;  // ─
        case 0x2501: a = {0, 0, 2, 2}; return true;  // ━
        case 0x2502: a = {1, 1, 0, 0}; return true;  // │
        case 0x2503: a = {2, 2, 0, 0}; return true;  // ┃
        case 0x250C: a = {0, 1, 0, 1}; return true;  // ┌
        case 0x250F: a = {0, 2, 0, 2}; return true;  // ┏
        case 0x2510: a = {0, 1, 1, 0}; return true;  // ┐
        case 0x2513: a = {0, 2, 2, 0}; return true;  // ┓
        case 0x2514: a = {1, 0, 0, 1}; return true;  // └
        case 0x2517: a = {2, 0, 0, 2}; return true;  // ┗
        case 0x2518: a = {1, 0, 1, 0}; return true;  // ┘
        case 0x251B: a = {2, 0, 2, 0}; return true;  // ┛
        case 0x251C: a = {1, 1, 0, 1}; return true;  // ├
        case 0x2523: a = {2, 2, 0, 2}; return true;  // ┣
        case 0x2524: a = {1, 1, 1, 0}; return true;  // ┤
        case 0x252B: a = {2, 2, 2, 0}; return true;  // ┫
        case 0x252C: a = {0, 1, 1, 1}; return true;  // ┬
        case 0x2533: a = {0, 2, 2, 2}; return true;  // ┳
        case 0x2534: a = {1, 0, 1, 1}; return true;  // ┴
        case 0x253B: a = {2, 0, 2, 2}; return true;  // ┻
        case 0x253C: a = {1, 1, 1, 1}; return true;  // ┼
        case 0x254B: a = {2, 2, 2, 2}; return true;  // ╋
        case 0x2550: a = {0, 0, 3, 3}; return true;  // ═
        case 0x2551: a = {3, 3, 0, 0}; return true;  // ║
        case 0x2554: a = {0, 3, 0, 3}; return true;  // ╔
        case 0x2557: a = {0, 3, 3, 0}; return true;  // ╗
        case 0x255A: a = {3, 0, 0, 3}; return true;  // ╚
        case 0x255D: a = {3, 0, 3, 0}; return true;  // ╝
        case 0x2560: a = {3, 3, 0, 3}; return true;  // ╠
        case 0x2563: a = {3, 3, 3, 0}; return true;  // ╣
        case 0x2566: a = {0, 3, 3, 3}; return true;  // ╦
        case 0x2569: a = {3, 0, 3, 3}; return true;  // ╩
        case 0x256C: a = {3, 3, 3, 3}; return true;  // ╬
        case 0x2574: a = {0, 0, 1, 0}; return true;  // ╴
        case 0x2575: a = {1, 0, 0, 0}; return true;  // ╵
        case 0x2576: a = {0, 0, 0, 1}; return true;  // ╶
        case 0x2577: a = {0, 1, 0, 0}; return true;  // ╷
        case 0x2578: a = {0, 0, 2, 0}; return true;  // ╸
        case 0x2579: a = {2, 0, 0, 0}; return true;  // ╹
        case 0x257A: a = {0, 0, 0, 2}; return true;  // ╺
        case 0x257B: a = {0, 2, 0, 0}; return true;  // ╻
        default: return false;
    }
}

// 块元素族：八分块（U+2580-2595）+ 四分块（U+2596-259F）；阴影块 ░▒▓ 走字体字形（bug516 ④）
bool boxFillPlan(uint32_t cp, GlyphRect* out, int& n) {
    n = 0;
    if (cp == 0x2588) { out[n++] = {0.0f, 0.0f, 1.0f, 1.0f}; return true; }     // █ 全块
    if (cp == 0x2580) { out[n++] = {0.0f, 0.0f, 1.0f, 0.5f}; return true; }     // ▀ 上半
    if (cp == 0x2594) { out[n++] = {0.0f, 0.0f, 1.0f, 0.125f}; return true; }   // ▔ 上 1/8
    if (cp >= 0x2581 && cp <= 0x2587) {  // ▁▂▃▄▅▆▇ 下 (k+1)/8
        const float f = static_cast<float>(cp - 0x2580) / 8.0f;
        out[n++] = {0.0f, 1.0f - f, 1.0f, f};
        return true;
    }
    if (cp >= 0x2589 && cp <= 0x258F) {  // ▉▊▋▌▍▎▏ 左 (2590−cp)/8
        const float f = static_cast<float>(0x2590 - cp) / 8.0f;
        out[n++] = {0.0f, 0.0f, f, 1.0f};
        return true;
    }
    if (cp == 0x2590) { out[n++] = {0.5f, 0.0f, 0.5f, 1.0f}; return true; }     // ▐ 右半
    if (cp == 0x2595) { out[n++] = {0.875f, 0.0f, 0.125f, 1.0f}; return true; } // ▕ 右 1/8
    // 四分块（UL/UR/LL/LR 组合）
    const bool ul = (cp == 0x2598 || cp == 0x2599 || cp == 0x259A || cp == 0x259B || cp == 0x259C);
    const bool ur = (cp == 0x259B || cp == 0x259C || cp == 0x259D || cp == 0x259E || cp == 0x259F);
    const bool ll = (cp == 0x2596 || cp == 0x2599 || cp == 0x259A || cp == 0x259E || cp == 0x259F);
    const bool lr = (cp == 0x2596 || cp == 0x2597 || cp == 0x2599 || cp == 0x259B || cp == 0x259F);
    if (ul || ur || ll || lr) {
        if (ul) out[n++] = {0.0f, 0.0f, 0.5f, 0.5f};
        if (ur) out[n++] = {0.5f, 0.0f, 0.5f, 0.5f};
        if (ll) out[n++] = {0.0f, 0.5f, 0.5f, 0.5f};
        if (lr) out[n++] = {0.5f, 0.5f, 0.5f, 0.5f};
        return true;
    }
    return false;
}

bool decodeVectorGlyph(uint32_t cp, VectorGlyphPlan& plan) {
    if (cp < 0x2500 || cp > 0x259F) return false;
    return boxArmsPlan(cp, plan.arms) || boxFillPlan(cp, plan.fills, plan.fillN);
}

// 解码结果 → 像素矩形（臂条带端点延伸半线宽，保证角/三通接缝无 hairline 缝隙；
// 显式 .color 防 DSL 默认不透明白整面覆盖——clue37 陷阱）
void drawVectorGlyph(eui::Ui& ui, const std::string& id, float x, float y, float cellW,
                     float cellH, uint32_t cp, const core::Color& color) {
    VectorGlyphPlan plan;
    if (!decodeVectorGlyph(cp, plan)) return;
    for (int i = 0; i < plan.fillN; i++) {
        const GlyphRect& q = plan.fills[i];
        ui.rect(id + ".f." + std::to_string(i))
            .position(x + q.x * cellW, y + q.y * cellH)
            .size(q.w * cellW, q.h * cellH)
            .color(color)
            .build();
    }
    const BoxArms& a = plan.arms;
    if (a.u == 0 && a.d == 0 && a.l == 0 && a.r == 0) return;
    const float cx = cellW * 0.5f;
    const float cy = cellH * 0.5f;
    GlyphRect strips[kMaxGlyphRects];
    int n = 0;
    const auto pushV = [&](uint8_t weight) {
        const float half = (weight == 2) ? 1.0f : 0.5f;  // 重 2px / 单 1px
        const float y0 = a.u ? 0.0f : (cy - half) / cellH;
        const float y1 = a.d ? 1.0f : (cy + half) / cellH;
        if (weight == 3) {  // 双线：两条 1px，中心距 2px
            strips[n++] = {(cx - 1.5f) / cellW, y0, 1.0f / cellW, y1 - y0};
            strips[n++] = {(cx + 0.5f) / cellW, y0, 1.0f / cellW, y1 - y0};
        } else {
            strips[n++] = {(cx - half) / cellW, y0, half * 2.0f / cellW, y1 - y0};
        }
    };
    const auto pushH = [&](uint8_t weight) {
        const float half = (weight == 2) ? 1.0f : 0.5f;
        const float x0 = a.l ? 0.0f : (cx - half) / cellW;
        const float x1 = a.r ? 1.0f : (cx + half) / cellW;
        if (weight == 3) {
            strips[n++] = {x0, (cy - 1.5f) / cellH, x1 - x0, 1.0f / cellH};
            strips[n++] = {x0, (cy + 0.5f) / cellH, x1 - x0, 1.0f / cellH};
        } else {
            strips[n++] = {x0, (cy - half) / cellH, x1 - x0, half * 2.0f / cellH};
        }
    };
    const uint8_t vw = std::max(a.u, a.d);
    const uint8_t hw = std::max(a.l, a.r);
    if (vw != 0) pushV(vw);
    if (hw != 0) pushH(hw);
    for (int i = 0; i < n; i++) {
        const GlyphRect& q = strips[i];
        ui.rect(id + ".s." + std::to_string(i))
            .position(x + q.x * cellW, y + q.y * cellH)
            .size(q.w * cellW, q.h * cellH)
            .color(color)
            .build();
    }
}

// 合成斜体：字体无 italic face，用斜切矩阵（约 10°，原点贴基线）。只改视觉——
// 字距/列宽仍由网格决定，不影响光标与选区换算。负角 = 顶部右倾。
constexpr float kSyntheticItalicSkew = -0.175f;

// 下划线样式：单线沿旧观感（y=cellH-2）；双线两条 1px；波浪用 2px 短划在两条 y 上
// 交替近似（终端只需「波浪下划线」信号，不做曲线路径）。w 由调用方按可视图宽裁好。
void drawUnderline(eui::Ui& ui, const std::string& id, float x, float w, float cellH,
                   uint8_t style, const Color& color) {
    const auto line = [&](const std::string& lid, float y) {
        ui.rect(lid).position(x, y).size(w, 1.0f).color(color).build();
    };
    if (style == kUnderlineDouble) {
        line(id + ".u1", cellH - 4.0f);
        line(id + ".u2", cellH - 2.0f);
        return;
    }
    if (style == kUnderlineCurly) {
        std::string dashId;
        int i = 0;
        for (float dx = 0.0f; dx < w; dx += 3.0f, ++i) {
            dashId.assign(id);
            dashId.append(".uw");
            appendInt(dashId, i);
            ui.rect(dashId)
                .position(x + dx, cellH - ((i & 1) ? 2.0f : 4.0f))
                .size(std::min(3.0f, w - dx), 1.0f)
                .color(color)
                .build();
        }
        return;
    }
    line(id + ".ul", cellH - 2.0f);
}

} // namespace

// 导出分类器（terminal_grid_widget.h 声明；doctest 直测）——单一真相在 decodeVectorGlyph
bool isVectorGlyphCp(uint32_t cp) {
    VectorGlyphPlan plan;
    return decodeVectorGlyph(cp, plan);
}

// ANSI 16 色：0-15 与网页 render.js PALETTES 逐项对齐（含 0=底色、7=默认前景约定）。
core::Color ansiIndexedColor(int index, bool darkTheme) {
    static const Color kDark[16] = {
        hexRGB(0x1A1816), hexRGB(0xF87171), hexRGB(0x36D399), hexRGB(0xFBBF24),
        hexRGB(0x60A5FA), hexRGB(0xA18FC8), hexRGB(0x5EEAD4), hexRGB(0xFAF9F5),
        hexRGB(0x9A948A), hexRGB(0xF87171), hexRGB(0x36D399), hexRGB(0xFBBF24),
        hexRGB(0x60A5FA), hexRGB(0xA18FC8), hexRGB(0x5EEAD4), hexRGB(0xFFFFFF),
    };
    static const Color kLight[16] = {
        hexRGB(0xFAFCFB), hexRGB(0xB91C1C), hexRGB(0x157E4E), hexRGB(0xB45309),
        hexRGB(0x1D4ED8), hexRGB(0x71639B), hexRGB(0x0E7490), hexRGB(0x1F2937),
        hexRGB(0x6B6D80), hexRGB(0xB91C1C), hexRGB(0x157E4E), hexRGB(0xB45309),
        hexRGB(0x1D4ED8), hexRGB(0x71639B), hexRGB(0x0E7490), hexRGB(0x111111),
    };
    if (index < 0 || index > 255) return darkTheme ? kDark[7] : kLight[7];
    if (index <= 15) return darkTheme ? kDark[index] : kLight[index];
    // bug509：16–255 走 xterm 标准表，与主题无关（两套主题表只覆盖 0–15）。
    // 16–231 = 6×6×6 色立方（各级 0/95/135/175/215/255），232–255 = 24 级灰（8 + 10n）。
    if (index < 232) {
        const int n = index - 16;
        auto level = [](int v) { return static_cast<uint32_t>(v == 0 ? 0 : 55 + 40 * v); };
        const uint32_t rgb = (level(n / 36) << 16) | (level((n % 36) / 6) << 8) |
                             level(n % 6);
        return hexRGB(rgb);
    }
    const uint32_t gray = static_cast<uint32_t>(8 + 10 * (index - 232));
    return hexRGB((gray << 16) | (gray << 8) | gray);
}

// 独立色板默认色（与网页 render.js PALETTES 对齐）。
core::Color paletteDefaultBg(bool darkTheme) {
    return darkTheme ? hexRGB(0x1A1816) : hexRGB(0xFAFCFB);
}
core::Color paletteDefaultFg(bool darkTheme) {
    return darkTheme ? hexRGB(0xFAF9F5) : hexRGB(0x1F2937);
}
core::Color paletteDim(bool darkTheme) {
    return darkTheme ? hexRGB(0x9A948A) : hexRGB(0x6B6D80);
}
core::Color paletteCursor(bool darkTheme) {
    return darkTheme ? hexRGB(0x36D399) : hexRGB(0x157E4E);
}

namespace {
uint32_t rgbaOf(const Color& c) {
    auto q = [](float v) {
        const int n = static_cast<int>(v * 255.0f + 0.5f);
        return static_cast<uint32_t>(std::clamp(n, 0, 255));
    };
    return (q(c.r) << 24) | (q(c.g) << 16) | (q(c.b) << 8) | 0xffu;
}
Color colorFromRgba(uint32_t rgba) {
    return Color{static_cast<float>((rgba >> 24) & 0xff) / 255.0f,
                 static_cast<float>((rgba >> 16) & 0xff) / 255.0f,
                 static_cast<float>((rgba >> 8) & 0xff) / 255.0f,
                 static_cast<float>(rgba & 0xff) / 255.0f};
}
} // namespace

CellColor decodeCellColor(uint32_t raw, bool darkTheme, bool isForeground) {
    const uint32_t kind = raw >> 24;
    if (kind == 0) {
        // 默认前景 = 主题默认字色（index 7）；默认背景 = 透明（网页透出页底色）。
        if (!isForeground) return {0u, true};
        return {rgbaOf(ansiIndexedColor(7, darkTheme)), true};
    }
    if (kind == 1) {
        return {rgbaOf(ansiIndexedColor(static_cast<int>(raw & 0xff), darkTheme)), false};
    }
    if (kind == 2) {
        const uint32_t r = (raw >> 16) & 0xff;
        const uint32_t g = (raw >> 8) & 0xff;
        const uint32_t b = raw & 0xff;
        return {(r << 24) | (g << 16) | (b << 8) | 0xffu, false};
    }
    // 未知 kind：按默认色降级，不引入越界读。
    if (!isForeground) return {0u, true};
    return {rgbaOf(ansiIndexedColor(7, darkTheme)), true};
}

RunPaint runPaint(const platform::TerminalCell& cell, bool darkTheme,
                  const core::Color& defaultFg, const core::Color& canvasBg) {
    RunPaint p;
    const CellColor f = decodeCellColor(cell.fg, darkTheme, true);
    const core::Color fg = f.isDefault ? defaultFg : colorFromRgba(f.rgba);
    const CellColor b = decodeCellColor(cell.bg, darkTheme, false);
    if (cell.attrs & kAttrReverse) {
        // 反显：字形吃原本的背景（默认底→画布底），底色吃原本的前景。
        p.bg = fg;
        p.drawBg = true;
        p.fg = b.isDefault ? canvasBg : colorFromRgba(b.rgba);
    } else {
        p.fg = fg;
    }
    p.bold = (cell.attrs & kAttrBold) != 0;
    p.underline = (cell.attrs & kAttrUnderline) != 0;
    p.italic = (cell.attrs & kAttrItalic) != 0;
    p.strikethrough = (cell.attrs & kAttrStrikethrough) != 0;
    if (cell.attrs & kAttrDoubleUnderline)
        p.underlineStyle = kUnderlineDouble;
    else if (cell.attrs & kAttrCurlyUnderline)
        p.underlineStyle = kUnderlineCurly;
    else if (p.underline)
        p.underlineStyle = kUnderlineSingle;
    p.drawGlyph = (cell.attrs & kAttrInvisible) == 0;
    return p;
}

RunPaint historyRunPaint(const platform::TerminalCell& cell, bool darkTheme,
                         const core::Color& defaultFg, const core::Color& dimFg,
                         const core::Color& canvasBg) {
    const bool reverse = (cell.attrs & kAttrReverse) != 0;
    return runPaint(cell, darkTheme, reverse ? defaultFg : dimFg, canvasBg);
}

std::vector<BgRun> bgRuns(const platform::TerminalCell* row, int cols, bool darkTheme) {
    std::vector<BgRun> runs;
    bgRunsInto(row, cols, darkTheme, runs);
    return runs;
}

void bgRunsInto(const platform::TerminalCell* row, int cols, bool darkTheme,
                std::vector<BgRun>& runs) {
    runs.clear();
    if (row == nullptr) return;
    int i = 0;
    while (i < cols) {
        if (row[i].width == 0) { i++; continue; }  // 宽字占位格：零宽，跳过不切断
        const CellColor cc = decodeCellColor(row[i].bg, darkTheme, false);
        if (cc.isDefault) { i++; continue; }        // 默认底色透明，不画
        const int start = i;
        const uint32_t rgba = cc.rgba;
        i++;
        while (i < cols) {
            if (row[i].width == 0) { i++; continue; }
            const CellColor n = decodeCellColor(row[i].bg, darkTheme, false);
            if (n.isDefault || n.rgba != rgba) break;
            i++;
        }
        runs.push_back({start, i, rgba});
    }
}

bool rowAllBlank(const platform::TerminalCell* row, int cols) {
    for (int c = 0; c < cols; c++) {
        if (row[c].cp != 0) return false;
        // bug#603：BCE 擦除格 cp=0 但带 SGR 背景色（libvterm erase_internal 只清 chars
        // 不清 pen）——非默认底色行是内容（TUI 背景块/边框间距），跳过=整行消失+后续行上移。
        if (row[c].bg != platform::kColorKindDefault) return false;
    }
    return true;
}

std::vector<RowRun> rowRuns(const platform::TerminalCell* row, int cols, bool darkTheme) {
    std::vector<RowRun> runs;
    rowRunsInto(row, cols, darkTheme, runs);
    return runs;
}

void rowRunsInto(const platform::TerminalCell* row, int cols, bool darkTheme,
                 std::vector<RowRun>& runs) {
    runs.clear();
    constexpr uint32_t kKindShift = 24;
    int i = 0;
    while (i < cols) {
        const platform::TerminalCell& c = row[i];
        if (c.cp == 0) {
            i++;
            continue;
        }
        const uint32_t fg = c.fg;
        const uint32_t bg = c.bg;  // 反显格的字形色取自 bg，必须同进切分键
        const uint16_t attrs = c.attrs;
        const int start = i;
        Color color = ansiIndexedColor(7, darkTheme);
        bool defaultColor = (fg >> kKindShift) == 0;
        if (!defaultColor) {
            uint32_t kind = fg >> kKindShift;
            if (kind == 1) {
                color = ansiIndexedColor(static_cast<int>(fg & 0xff), darkTheme);
            } else if (kind == 2) {
                color = Color{static_cast<float>((fg >> 16) & 0xff) / 255.0f,
                              static_cast<float>((fg >> 8) & 0xff) / 255.0f,
                              static_cast<float>(fg & 0xff) / 255.0f, 1.0f};
            }
        }
        int j = i;
        // 池 bug248：合并同色相邻 cell 时，宽字占位格（cp==0 **且 width==0**）必须
        // 跟着 lead 一起走，不能切断 run。宽字布局 = 杭/占位/州/占位，旧条件
        // `row[j].cp != 0` 一遇占位格就断 → 每个汉字自成一个 run → 下游每 run 各建
        // 一个 ui.text → 任意文本节点都不含完整 "杭州" → 中文连续匹配（UI 自动化
        // 断言、文本提取）全部失效，而 UI 渲染看不出异样。
        // ⚠️ 不能「cp==0 一律跳过」：真空白 cell 也是 cp==0，但 width==1，它占一格、
        // 必须切断 run（既有契约 frameRunBoundaries / frameDefaultColorSingleRun
        // 钉住了这条）。宽字占位格才是 width==0。
        while (j < cols) {
            if (row[j].cp == 0 && row[j].width == 0) { j++; continue; }  // 宽字占位：跟随 lead
            if (row[j].cp == 0) break;   // 真空白 cell：切断（既有契约）
            if (row[j].fg != fg) break;  // 换色：切断
            if (row[j].attrs != attrs) break;  // 样式位不同：不能并段（粗体/反显/不可见）
            // 反显格的字形色 = bg（runPaint 只取首格），bg 异色必须断开。
            if ((attrs & kAttrReverse) && row[j].bg != bg) break;
            j++;
        }
        RowRun r;
        r.colBegin = start;
        r.colEnd = j;
        r.color = color;
        r.attrs = attrs;
        r.defaultColor = defaultColor;
        runs.push_back(r);
        i = j;
    }
}

std::string rowSliceText(const platform::TerminalCell* row, int cols, int colBegin, int colEnd) {
    std::string out;
    const int end = std::min(colEnd, cols);
    for (int c = colBegin; c < end; c++) {
        // 池 bug248：宽字右侧占位格 cp=0（terminal_vterm_core.cpp:172 把 libvterm 的
        // (uint32_t)-1 规范化成 0），旧实现直接 appendScalar(out, 0) → cp<0x80 分支
        // 往字符串里塞了一个 **NUL 字节**。后果：逻辑上 "杭州" 变成 "杭\0州\0"，
        // std::string::find("杭州") 永远不命中（内嵌 NUL 参与比较），而 find("杭")
        // 能命中——表现为「中文无法连续匹配」，UI 渲染正常但文本提取是脏的。
        // 占位格本就无字符，跳过即可（与 cellXOf/cellSpanOf 的 width==0 零宽口径一致）。
        if (row[c].cp == 0) continue;
        appendScalar(out, row[c].cp);
    }
    return out;
}

std::vector<TextSegment> textSegments(const platform::TerminalCell* row, int colBegin, int colEnd) {
    std::vector<TextSegment> out;
    textSegmentsInto(row, colBegin, colEnd, out);
    return out;
}

void textSegmentsInto(const platform::TerminalCell* row, int colBegin, int colEnd,
                      std::vector<TextSegment>& out) {
    out.clear();
    int start = -1;
    for (int c = colBegin; c < colEnd; c++) {
        const platform::TerminalCell& cell = row[c];
        if (cell.cp == 0 && cell.width == 0) continue;  // 宽字占位格：跟随 lead
        const bool vector = isVectorGlyphCp(cell.cp);
        if (start >= 0 && (vector || (cell.width >= 2) != (row[start].width >= 2))) {
            out.push_back(TextSegment{start, c});
            start = -1;
        }
        if (start < 0 && !vector) start = c;
    }
    if (start >= 0) out.push_back(TextSegment{start, colEnd});
}

namespace { // bug#598：文本段测宽缓存（两代替换、容量封顶）。屏上没变的行逐帧原样重排，同一文本段
// 每帧重测是纯浪费（一次 shaping 远贵于建一个节点）。键空间无界（滚动输出不断换行），
// ui_kit「128 条满则整体清空」会把常驻行一起清掉，故这里分两代：当前代满 → 整体降为
// 旧代，旧代里仍被量到的键迁回当前代，没再被量的随下一次换代出局。上限取「一屏内不同
// 非 ASCII 段」现实上限（行 × 段，百级）之上，超出才会逐帧重测。仅 UI 线程（compose）
// 调用；离开终端页后残留在代内的条目随之稳定不再增长。
constexpr std::size_t kSegmentWidthCacheCap = 4096;

float cachedSegmentWidth(const std::string& text, const std::string& fontFamily,
                         float fontSize, int fontWeight) {
    struct Cache {
        std::unordered_map<std::string, float> cur;
        std::unordered_map<std::string, float> prev;
        std::string family;
        float size = 0.0f;
        int weight = 400;
    };
    // 两档（常规/粗体）各自一套缓存：粗体 advance 与常规不同，并一套会串字距。
    static Cache caches[2];
    Cache& c = caches[fontWeight >= 600 ? 1 : 0];
    const int weight = fontWeight >= 600 ? 700 : 400;
    if (c.family != fontFamily || c.size != fontSize || c.weight != weight) {
        c.cur.clear();
        c.prev.clear();
        c.family = fontFamily;
        c.size = fontSize;
        c.weight = weight;
    }
    auto it = c.cur.find(text);
    if (it != c.cur.end()) return it->second;
    it = c.prev.find(text);
    const bool fromPrev = it != c.prev.end();
    const float w = fromPrev
                        ? it->second
                        : core::TextPrimitive::measureTextWidth(text, fontFamily, fontSize, weight);
    if (c.cur.size() >= kSegmentWidthCacheCap) c.prev = std::move(c.cur);
    c.cur.emplace(text, w);
    return w;
}
} // namespace

float segmentLetterSpacing(const std::string& text, float span, const std::string& fontFamily,
                           float fontSize, int fontWeight) {
    int glyphs = 0;
    bool nonAscii = false;
    for (char ch : text) {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte >= 0x80) nonAscii = true;
        if ((byte & 0xC0) != 0x80) glyphs++;  // UTF-8 首字节 = 一个码点 = EUI 一个字形
    }
    // 纯 ASCII 段零测量：等宽字体下 advance 本就贴格，且这是绝大多数行。
    if (!nonAscii || glyphs == 0) return 0.0f;
    const float gap = span - cachedSegmentWidth(text, fontFamily, fontSize, fontWeight);
    return (gap > 0.5f || gap < -0.5f) ? gap / static_cast<float>(glyphs) : 0.0f;
}

float cellXOf(const platform::TerminalCell* row, int cols, int col, float cellW) {
    if (row == nullptr) {
        // 无行数据（空帧/滚动态兜底）：按半角折算，不贴 0
        return col > 0 ? static_cast<float>(col) * cellW : 0.0f;
    }
    if (col < 0) return 0.0f;
    if (cols <= 0 || col >= cols) return static_cast<float>(col) * cellW;
    float x = 0.0f;
    for (int c = 0; c < col; c++) {
        // 宽字 spacer 占位 width=0（P1-1）：零宽不计列前缀；空 cell 默认 width=1 不受影响。
        // 布局口径（bug244/clue103 ③）：列宽恒 = cell.width × cellW（半角 cellW /
        // CJK 2×cellW / spacer 0），只读核心给定的 cell.width，**不读**字形测量
        // advance——字体回退字形（框线/生僻字）advance ≠ cellW 只影响字形间隙，
        // 永不影响列位与列宽。
        x += std::max(0, static_cast<int>(row[c].width)) * cellW;
    }
    return x;
}

void columnPrefix(const platform::TerminalCell* row, int cols, float cellW,
                  std::vector<float>& out) {
    out.resize(static_cast<size_t>(std::max(cols, 0)) + 1);
    out[0] = 0.0f;
    for (int c = 0; c < cols; c++) {
        const int w = row == nullptr ? 1 : std::max(0, static_cast<int>(row[c].width));
        out[static_cast<size_t>(c) + 1] = out[static_cast<size_t>(c)] + static_cast<float>(w) * cellW;
    }
}

float cellSpanOf(const platform::TerminalCell* row, int cols, int colBegin, int colEnd,
                 float cellW) {
    if (colEnd <= colBegin) return 0.0f;
    if (row == nullptr || cols <= 0 || colBegin >= cols) {
        return static_cast<float>(colEnd - colBegin) * cellW;
    }
    float w = 0.0f;
    const int end = std::min(colEnd, cols);
    for (int c = colBegin; c < end; c++) {
        w += std::max(0, static_cast<int>(row[c].width)) * cellW; // spacer 零宽（P1-1）
    }
    if (colEnd > cols) w += static_cast<float>(colEnd - cols) * cellW;
    return w;
}

void TerminalGridWidget::compose(eui::Ui& ui, const platform::TerminalFrame& frame,
                                 int scrollbackCount, int scrollOffset, float availW,
                                 float availH, bool darkTheme, const core::Color& defaultFg,
                                 const core::Color& dimFg, const core::Color& canvasBg,
                                 const TerminalCellMetrics& metrics,
                                 const std::function<bool(int, std::string&)>& scrollbackLine,
                                 const std::function<bool(int,
                                                          std::vector<platform::TerminalCell>&)>&
                                     scrollbackCells,
                                 GridLayout& out) {
    // 真实度量（need241）；查询失败 metrics 内含估算回落值，布局恒可用
    const float cellH = metrics.cellH;
    const float cellW = metrics.cellW;
    const int viewRows = std::max(1, static_cast<int>(availH / cellH));
    const int viewCols = std::max(1, static_cast<int>(availW / cellW));
    out.rows = viewRows;
    out.cols = viewCols;
    out.cellW = cellW;
    out.cellH = cellH;

    const int totalLines = scrollbackCount + frame.rows;
    int start = totalLines - viewRows - scrollOffset;
    if (start < 0) start = 0;

    // bug#606：行容器缺位 ≠ 行槽消失。term.body 是流式列，光标/选区/IME 锚却按
    // 行号绝对定位（gridTop + visRow*cellH）——空行不建容器时下方文字整体上移，
    // 光标落在所在文字行的下面、IME 锚被推低（贴底时候选窗画出窗外）。跳过的空行
    // 必须以占位元素补槽；连续空行坍缩成单个 n×cellH spacer，空屏成本仍是 1 元素
    //（bug#598 的省建目标不丢）。尾部连续空行无内容跟随、绝对定位覆盖层也不依赖其
    // 后的流位置，不补。
    int blankRun = 0;
    std::vector<platform::TerminalCell> sbCells;  // 逐行复用，避免每行分配
    std::string childId;                          // 行内元素 id 拼装缓冲（每帧复用）
    for (int v = 0; v < viewRows; v++) {
        const int lineIdx = start + v;
        const int frameRow = lineIdx - scrollbackCount;
        const bool historyRow = frameRow < 0;
        // bug#598：帧行先定位 cell 指针；全空行 / 越界行不建容器（空提示符屏的大片空白
        // 每帧白建 viewRows 个 stack）。行容器只是内容载体——光标、选区、搜索带由页另画。
        const platform::TerminalCell* cells = nullptr;
        int drawCols = 0;
        bool hasContent = historyRow;  // 回滚行恒建容器（原逻辑）
        if (historyRow) {
            sbCells.clear();
            if (scrollbackCells && scrollbackCells(lineIdx, sbCells) && !sbCells.empty()) {
                cells = sbCells.data();
                drawCols = std::min(viewCols, static_cast<int>(sbCells.size()));
            }
        } else if (frameRow < frame.rows && !frame.cells.empty()) {
            cells = &frame.cells[static_cast<size_t>(frameRow) * frame.cols];
            drawCols = std::min(viewCols, frame.cols);
            hasContent = !rowAllBlank(cells, drawCols);
        }
        if (!hasContent) {
            ++blankRun;
            continue;
        }
        if (blankRun > 0) {
            idScratch_.assign("term.grid.gap.");
            appendInt(idScratch_, v - blankRun);
            ui.stack(idScratch_)
                .size(availW, static_cast<float>(blankRun) * cellH)
                .content([] {})
                .build();
            blankRun = 0;
        }
        idScratch_.assign("term.grid.row.");
        appendInt(idScratch_, v);
        const std::string& id = idScratch_;
        // 行内子元素 id = row id + 类别 + 列号；复用缓冲（build 时即拷贝进 element）。
        const auto childIdOf = [&](const char* kind, int col) -> const std::string& {
            childId.assign(id);
            childId.append(kind);
            appendInt(childId, col);
            return childId;
        };
        // 行容器：固定高 stack，run 元素按列前缀宽绝对定位（列漂移根除）。
        // 末列是宽字 lead 时字形会越过可视图宽 → 该行开 clip（仅稀有条带付 scissor）。
        const bool rowClip = cells != nullptr && drawCols > 0 && cells[drawCols - 1].width >= 2;
        ui.stack(id)
            .size(availW, cellH)
            .clip(rowClip)
            .content([&] {
                if (historyRow && cells == nullptr) {
                    // 回滚行无 cell 导出面：纯文本整行（v1 观感回退）
                    std::string text;
                    if (!scrollbackLine(lineIdx, text) || text.empty()) text = " ";
                    childId.assign(id);
                    childId.append(".sb");
                    ui.text(childId)
                        .size(availW, cellH)
                        .text(text)
                        .fontFamily(fontFamily_)
                        .fontSize(fontSize_)
                        .color(dimFg)
                        .build();
                    return;
                }
                // 行内列前缀宽和建一次：之后所有 x/span O(1)，不再逐段 O(col) 扫描。
                columnPrefix(cells, drawCols, cellW, prefixBuf_);
                const auto xOf = [&](int col) { return prefixBuf_[static_cast<size_t>(col)]; };
                const auto spanOf = [&](int a, int b) {
                    return prefixBuf_[static_cast<size_t>(b)] - prefixBuf_[static_cast<size_t>(a)];
                };
                // 层：格子背景（须在文字之前 build，文字在上层）。默认底色不画；BCE 空格
                // （cp=0 带底）照画——TUI/背景块靠它。
                bgRunsInto(cells, drawCols, darkTheme, bgBuf_);
                for (const BgRun& b : bgBuf_) {
                    const float bx = xOf(b.colBegin);
                    if (bx >= availW) break;
                    ui.rect(childIdOf(".bg.", b.colBegin))
                        .position(bx, 0.0f)
                        .size(std::max(std::min(spanOf(b.colBegin, b.colEnd), availW - bx), 1.0f),
                              cellH)
                        .color(colorFromRgba(b.rgba))
                        .build();
                }
                // 绝对网格定位（clue103，bug244 ②）：段 x/宽取自行前缀宽和——run 之间
                // 不再接力累加 runX，取整/浮点残差不跨 run 累积；fallback 字形 advance
                // 不参与布局（列宽恒 cellW / CJK=2×cellW）。贴右缘的宽字按该行 clip 栽掉。
                const auto emitTextSegment = [&](int colBegin, int colEnd,
                                                 const core::Color& segColor, int weight,
                                                 bool italic) {
                    if (colEnd <= colBegin) return;
                    const float x = xOf(colBegin);
                    if (x >= availW) return;
                    const float span = spanOf(colBegin, colEnd);
                    const float w = std::max(std::min(span, availW - x), 1.0f);
                    std::string text = rowSliceText(cells, drawCols, colBegin, colEnd);
                    if (text.empty()) return;
                    // bug516 ②：段内字形按字体真实 advance 流排 ≠ 网格列宽 → 段右缘与
                    // xOf(colEnd) 错位、光标前留缝。用字距把差值均摊到每个字形（可负）。
                    const float letterSpacing =
                        segmentLetterSpacing(text, span, fontFamily_, fontSize_, weight);
                    auto tb = ui.text(childIdOf(".run.", colBegin))
                                  .position(x, 0.0f)
                                  .size(w, cellH)
                                  .text(text)
                                  .fontFamily(fontFamily_)
                                  .fontSize(fontSize_)
                                  .fontWeight(weight)
                                  .color(segColor)
                                  .letterSpacing(letterSpacing);
                    if (italic) tb.skewX(kSyntheticItalicSkew).transformOrigin(0.5f, 0.9f);
                    tb.build();
                };
                rowRunsInto(cells, drawCols, darkTheme, runsBuf_);
                for (const RowRun& r : runsBuf_) {
                    const float rx = xOf(r.colBegin);
                    if (rx >= availW) break;
                    const float rw =
                        std::max(std::min(spanOf(r.colBegin, r.colEnd), availW - rx), 1.0f);
                    // attrs 已进切分键：整段样式一致，取段首格解算。
                    const RunPaint paint =
                        historyRow
                            ? historyRunPaint(cells[r.colBegin], darkTheme, defaultFg, dimFg,
                                              canvasBg)
                            : runPaint(cells[r.colBegin], darkTheme, defaultFg, canvasBg);
                    if (paint.drawBg) {
                        // 反显底色（其余底色由 bgRuns 承担）。默认前景反显也要画，
                        // 故不能只靠 bgRuns（它把默认底当透明跳过）。
                        ui.rect(childIdOf(".rv.", r.colBegin))
                            .position(rx, 0.0f)
                            .size(rw, cellH)
                            .color(paint.bg)
                            .build();
                    }
                    const int weight = paint.bold ? 700 : 400;
                    if (paint.drawGlyph) {
                        // 框线/块字符段拆分（bug244 ①）：矢量自绘码点从文本 run 中切出，
                        // 逐格矩形精确填充（宽度精确=cellW，不走字体字形）
                        textSegmentsInto(cells, r.colBegin, r.colEnd, segBuf_);
                        for (const TextSegment& seg : segBuf_) {
                            emitTextSegment(seg.colBegin, seg.colEnd, paint.fg, weight,
                                            paint.italic);
                        }
                        for (int c = r.colBegin; c < r.colEnd; c++) {
                            if (!isVectorGlyphCp(cells[c].cp)) continue;
                            drawVectorGlyph(ui, childIdOf(".bx.", c), xOf(c), 0.0f, cellW,
                                            cellH, cells[c].cp, paint.fg);
                        }
                        if (paint.strikethrough) {
                            ui.rect(childIdOf(".st.", r.colBegin))
                                .position(rx, fontSize_ * 0.55f)
                                .size(rw, 1.0f)
                                .color(paint.fg)
                                .build();
                        }
                    }
                    if (paint.underlineStyle != kUnderlineNone && paint.drawGlyph) {
                        drawUnderline(ui, childIdOf(".ul.", r.colBegin), rx, rw, cellH,
                                      paint.underlineStyle, paint.fg);
                    }
                }
            })
            .build();
    }
}

} // namespace terminal
