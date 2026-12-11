// EUI 自绘终端网格（need241 v2 度量改造）：快照→行级 run 合并→**逐 run 绝对定位**
// text 元素（x=列前缀宽和，宽字 ×2cellW）——弃整行空格拼接（列漂移根因，bug244）；
// 度量来自 TerminalCellMetrics（真实 advance/行高，弃估算）。
// 纯视图逻辑不持会话；滚动偏移与 resize 量化由 page/module 编排。
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <eui/dsl_base.h>

#include "platform/terminal/terminal_backend.h"
#include "terminal_metrics.h"

namespace terminal {

// Corta CellAttributes.rawValue 视觉位（与 platform/terminal/terminal_vterm_core.cpp 同拍）。
constexpr uint16_t kAttrBold = 1u << 0;
constexpr uint16_t kAttrItalic = 1u << 2;
constexpr uint16_t kAttrUnderline = 1u << 3;
constexpr uint16_t kAttrReverse = 1u << 5;
constexpr uint16_t kAttrInvisible = 1u << 6;
constexpr uint16_t kAttrStrikethrough = 1u << 7;
constexpr uint16_t kAttrDoubleUnderline = 1u << 10;
constexpr uint16_t kAttrCurlyUnderline = 1u << 11;

enum UnderlineStyle : uint8_t {
    kUnderlineNone = 0,
    kUnderlineSingle = 1,
    kUnderlineDouble = 2,
    kUnderlineCurly = 3,
};

// 可复用纯函数（doctest 直测）：cell 行 → 颜色 run 列表（列区间半开）。
// attrs 是切分键：粗体/斜体/下划线族/删除线/反显/不可见不同不能并段。
struct RowRun {
    int colBegin = 0;
    int colEnd = 0;
    core::Color color;
    uint16_t attrs = 0;
    bool defaultColor = false; // 核心默认色（fg kind=default）→ 用主题默认前景
};

// 可复用纯函数（doctest 直测）：单 run 的视觉解算。反显 = 前景/背景对调——字形用
// 画布底（显式背景时用该背景）、底色用前景色（默认前景→ defaultFg）；默认底的普通
// 格仍不画底（drawBg=false，底由 bgRuns 承担）。invisible 保留底色、隐藏字形。
struct RunPaint {
    core::Color fg;
    core::Color bg;
    bool drawBg = false;
    bool drawGlyph = true;
    bool bold = false;
    bool underline = false;
    bool italic = false;
    bool strikethrough = false;
    uint8_t underlineStyle = kUnderlineNone;
};
RunPaint runPaint(const platform::TerminalCell& cell, bool darkTheme,
                  const core::Color& defaultFg, const core::Color& canvasBg);
// 回滚历史行解算：默认前景非反显 → dimFg（回看观感）；反显的默认色配对保持正常
// defaultFg（反显底不能被染成 dim）。
RunPaint historyRunPaint(const platform::TerminalCell& cell, bool darkTheme,
                         const core::Color& defaultFg, const core::Color& dimFg,
                         const core::Color& canvasBg);
std::vector<RowRun> rowRuns(const platform::TerminalCell* row, int cols, bool darkTheme);
// 同一逻辑的追加版：out 清空后填充（compose 每帧复用缓冲，避免逐行 vector 分配）。
void rowRunsInto(const platform::TerminalCell* row, int cols, bool darkTheme,
                 std::vector<RowRun>& out);

// 可复用纯函数（doctest 直测，bug#603）：行是否「真空白」——全部格无字符（cp=0）且无
// 可见底色（bg=默认）。libvterm 的 BCE 擦除格 cp=0 但保留 SGR 背景色（erase_internal
// 只清 chars 不清 pen），TUI 的背景块/边框/间距行全靠它——判空漏 bg 维度即整行误杀、
// 行容器缺位后内容整体上移（Claude Code 界面错乱根因）。
bool rowAllBlank(const platform::TerminalCell* row, int cols);

// 可复用纯函数（doctest 直测）：行内一段 cell 区间拼 UTF-8（run 文本组装）。
std::string rowSliceText(const platform::TerminalCell* row, int cols, int colBegin, int colEnd);

// run 内的文本段（列区间半开）：宽字/半角换类处切段。字距是整段均摊，同段字形只有
// 同宽类时亏空才落到亏空的字上（与半角/尾随空格同段即被稀释）；宽字占位格跟随 lead
// （连续中文不拆，bug248），矢量自绘格不进段。
struct TextSegment {
    int colBegin = 0;
    int colEnd = 0;
};
std::vector<TextSegment> textSegments(const platform::TerminalCell* row, int colBegin, int colEnd);
void textSegmentsInto(const platform::TerminalCell* row, int colBegin, int colEnd,
                      std::vector<TextSegment>& out);

// 可复用纯函数（doctest 直测）：列 → 像素 x（前缀宽和；宽字 ×2cellW）；越界行按半角折算。
float cellXOf(const platform::TerminalCell* row, int cols, int col, float cellW);
// 行内列前缀宽预计算：prefix[0]=0，prefix[c+1]=prefix[c]+width(c)*cellW，c∈[0,cols)。
// compose 每行建一次后按列 O(1) 取 x/span，取代逐段 cellXOf/cellSpanOf 的 O(col) 扫描。
void columnPrefix(const platform::TerminalCell* row, int cols, float cellW,
                  std::vector<float>& out);
// cell 区间 [colBegin, colEnd) 的像素宽（同上口径）。
float cellSpanOf(const platform::TerminalCell* row, int cols, int colBegin, int colEnd, float cellW);

// 可复用纯函数（doctest 直测，bug516 ②）：文本段右缘对齐网格所需字距——
// (网格宽 span − 自然 advance) / 字形数，两向都摊；纯 ASCII 段不测量、恒 0。
// weight 入测宽缓存键：粗体 advance 不同（400/700 两档）。
float segmentLetterSpacing(const std::string& text, float span, const std::string& fontFamily,
                           float fontSize, int fontWeight = 400);

// ANSI indexed 0-15 → 设计 §3.3 主题色（darkTheme 选套）；非 indexed/rawValue 透传不在此表。
core::Color ansiIndexedColor(int index, bool darkTheme);

// 独立色板（Independent 模式）的默认画布/字色；FollowApp 仍走主题 textPrimary。
core::Color paletteDefaultBg(bool darkTheme);
core::Color paletteDefaultFg(bool darkTheme);
// 回滚历史行字色（render.js PALETTES.dim）；FollowApp 用主题 textSecondary。
core::Color paletteDim(bool darkTheme);
// 光标实色（render.js PALETTES.cursor）。
core::Color paletteCursor(bool darkTheme);

// 可复用纯函数（doctest 直测）：一行 cell 的背景色 run（列区间半开，0xRRGGBBAA）。
// 默认底色不画；隐含背景色（BCE：cp==0 但 width>=1）必须参与——TUI/背景块全靠它。
// width==0 的宽字占位格跳过且不切断 run。
struct BgRun {
    int colBegin = 0;
    int colEnd = 0;
    uint32_t rgba = 0;
};
std::vector<BgRun> bgRuns(const platform::TerminalCell* row, int cols, bool darkTheme);
void bgRunsInto(const platform::TerminalCell* row, int cols, bool darkTheme,
                std::vector<BgRun>& out);

// cell fg/bg rawValue（kind 高 8 位 + payload）→ 0xRRGGBBAA。桌面渲染与网页帧编码
// 必须共用本函数，复制即漂移。默认背景 rgba=0（alpha 0 = 网页透出页底色）。
struct CellColor {
    uint32_t rgba;
    bool isDefault;
};
CellColor decodeCellColor(uint32_t raw, bool darkTheme, bool isForeground);

// bug244（clue103 行业口径）：框线/块字符程序矢量自绘分类器。true = 该码点走矩形
// 精确填充（U+2500-257F 单/重/双线族 + 半行线、U+2580-259F 八分/四分块；阴影块
// 2591-2593 走字体字形——横条纹近似看着是横线不是网点灰，bug516 ④）；
// false = 落回字体字形（圆角框线 256D-2570、对角线 2571-2573、虚线族、单双混合族
// 不入表——画错比不画更糟）。doctest 直测。
bool isVectorGlyphCp(uint32_t cp);

struct GridLayout {
    int rows = 0;
    int cols = 0;
    float cellW = 0.0f;
    float cellH = 0.0f;
};

class TerminalGridWidget {
public:
    // 装配可视网格：total = scrollbackCount + frame.rows；scrollOffset=N = 向上回滚 N 行（0=贴底）。
    // metrics=真实 cell 度量（terminalCellMetrics(fs) 传入）；out 回填量化行列数与 cell 尺寸。
    // defaultFg=核心默认前景色（FollowApp=主题 textPrimary / 独立=色板 fg）；
    // dimFg=回滚历史行字色；canvasBg=网格可视图层实际底色（反显字形的「背景」侧）。
    // scrollbackCells=false/空 → 回退 scrollbackLine 纯文本（dimFg 整行）。
    void compose(eui::Ui& ui, const platform::TerminalFrame& frame, int scrollbackCount,
                 int scrollOffset, float availW, float availH, bool darkTheme,
                 const core::Color& defaultFg, const core::Color& dimFg,
                 const core::Color& canvasBg, const TerminalCellMetrics& metrics,
                 const std::function<bool(int, std::string&)>& scrollbackLine,
                 const std::function<bool(int, std::vector<platform::TerminalCell>&)>&
                     scrollbackCells,
                 GridLayout& out);

    // need250：排版设置（面板即时生效）。family 空 = 内置等宽（"monospace" token）。
    void setTypography(const std::string& fontFamily, float fontSize) {
        fontFamily_ = fontFamily.empty() ? std::string("monospace") : fontFamily;
        fontSize_ = fontSize;
    }

private:
    float fontSize_ = 13.0f;
    std::string fontFamily_ = "monospace";
    // compose 每帧复用（纯视图，单 UI 线程）：避免逐行 vector / id 字符串分配。
    std::vector<RowRun> runsBuf_;
    std::vector<BgRun> bgBuf_;
    std::vector<TextSegment> segBuf_;
    std::vector<float> prefixBuf_;
    std::string idScratch_;
};

} // namespace terminal
