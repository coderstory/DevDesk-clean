#include "terminal_page.h"

#include <algorithm>
#include <ratio>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <system_error>
#include <mutex>
#include <thread>
#include <unordered_map> // bug248：textWidth 缓存
#include <utility>
#include <vector>
#include "core/logging.h"
#include "core/paths.h"
#include "core/platform_info.h"  // need#511：空态页脚快捷键文案（⌘/Ctrl 唯一来源）
#include "core/router.h"  // bug245：指针窗口坐标→页面坐标经 Router 页面原点换算
#include "core/platform/ime_bridge.h" // eui_ime_trace_log（ImeTrace 段1 与 EUI/win 段2/3 同落 ime-trace.log）
#include <core/platform/platform.h>   // bug305/306：requestUiUpdate（低频自唤醒泵）
#include <core/window/window_backend.h>  // clipboardText（右键粘贴）
#include "core/render/text.h"
#include "core/render/image_stream.h"
#include "core/component_theme.h"
#include "core/theme.h"
#include "git_open_bridge.h"
#include "platform/folder_picker.h"
#include "platform/notification.h"
#include "platform/terminal_launch.h"
#include "terminal_context_menu.h"
#include "terminal_keyencoder.h"
#include "terminal_links.h"
#include "platform/file_open.h"
#include "terminal_quit_guard.h"
#include "terminal_text_util.h"
#include "core/ui_geometry.h"
#include <components/contextmenu.h>
#include <components/dropdown.h>
#include <components/input.h>
#include <components/scroll.h>
#include <components/scrollview.h>
#include <components/segmented.h>
#include <components/stepper.h>
#include <components/switch.h>
#include "ui_kit/button.h"
#include "ui_kit/card.h"
#include "ui_kit/text_metrics.h"  // need:296 D2：textWidth 归一（helper 补字重维度）

namespace terminal {

using core::Color;

int viewportStartLine(int totalLines, int viewRows, int scrollOffset) {
    return std::max(0, totalLines - viewRows - scrollOffset);
}

int64_t documentBaseLine(uint64_t totalPushed, int scrollbackCount) {
    const int64_t sb = std::max(0, scrollbackCount);
    // 后端未接/未填 totalPushed（值 < count）时取 0，不得产出负文档行。
    return static_cast<int64_t>(totalPushed) >= sb ? static_cast<int64_t>(totalPushed) - sb : 0;
}

int64_t documentTopLine(uint64_t totalPushed, int scrollbackCount, int totalLines,
                        int viewRows, int scrollOffset) {
    return documentBaseLine(totalPushed, scrollbackCount) +
           viewportStartLine(totalLines, viewRows, scrollOffset);
}

CommandRowRange commandOutputRowRange(const platform::TerminalCommandRecord& record,
                                      int64_t fallbackEndRowExclusive) {
    CommandRowRange out;
    const int64_t start = record.outputStartRow == platform::kTerminalCommandNoValue
                              ? static_cast<int64_t>(record.promptRow) + 1
                              : static_cast<int64_t>(record.outputStartRow);
    // Corta `endRow` / running fallback 都是「输出结束后的下一行」（排他），
    // 复制区间要含最后一行输出 → end = 排他端 − 1。
    const int64_t endExclusive =
        record.endRow == platform::kTerminalCommandNoValue
            ? fallbackEndRowExclusive
            : static_cast<int64_t>(record.endRow);
    if (endExclusive <= start) return out;
    out.begin = start;
    out.end = endExclusive - 1;
    out.valid = true;
    return out;
}

int jumpCommandOffset(const std::vector<platform::TerminalCommandRecord>& records,
                      int64_t currentDocLine, int direction, int64_t totalDocLines,
                      int viewRows, int maxOffset) {
    if (viewRows <= 0 || maxOffset < 0 || direction == 0) return -1;
    int64_t target = platform::kTerminalCommandNoValue;
    if (direction < 0) {
        // 记录按 promptRow 升序：取中心线之上最近的一条。
        for (const auto& r : records) {
            if (r.promptRow < currentDocLine) target = r.promptRow;
            else break;
        }
    } else {
        // 中心线之下最近的一条（运行中的命令同样是有效目标：可跳去看它的输出）。
        for (const auto& r : records) {
            if (r.promptRow > currentDocLine) {
                target = r.promptRow;
                break;
            }
        }
    }
    if (target == platform::kTerminalCommandNoValue) return -1;
    const int64_t offset = totalDocLines - viewRows / 2 - target;
    return static_cast<int>(std::clamp<int64_t>(offset, 0, maxOffset));
}

bool commandFailMarkY(int64_t docRow, int64_t totalDocLines, float trackH, float& outY) {
    if (totalDocLines <= 0 || trackH <= 0.0f) return false;
    if (docRow < 0 || docRow >= totalDocLines) return false;
    const float raw = static_cast<float>(static_cast<double>(docRow) /
                                         static_cast<double>(totalDocLines)) * trackH;
    outY = std::clamp(raw, 0.0f, std::max(0.0f, trackH - 2.0f));
    return true;
}

SelectionLineMap mapSelectionLines(int topRow, int bottomRow, int startLine,
                                   int scrollbackCount, int frameRows) {
    SelectionLineMap m;
    if (topRow > bottomRow) return m;
    const int sb = std::max(0, scrollbackCount);
    const int total = sb + std::max(0, frameRows);
    if (total <= 0) return m;
    int top = startLine + topRow;
    int bottom = startLine + bottomRow;
    if (bottom < 0 || top >= total) return m;
    top = std::clamp(top, 0, total - 1);
    bottom = std::clamp(bottom, 0, total - 1);
    m.valid = true;
    m.historyBegin = std::min(top, sb);
    m.historyEnd = std::min(bottom + 1, sb);
    m.screenBegin = m.screenEnd = 0;
    if (bottom >= sb) {
        m.screenBegin = std::max(top, sb) - sb;
        m.screenEnd = bottom + 1 - sb;
    }
    return m;
}

int rebaseSearchMatchLine(int matchLine, int scrollbackGrowth, int scrollOffset) {
    if (matchLine < 0 || scrollbackGrowth <= 0 || scrollOffset > 0) return matchLine;
    return matchLine + scrollbackGrowth;
}

std::string sliceTextColumns(const std::string& text, int colBegin, int colEnd) {
    if (colBegin < 0) colBegin = 0;
    if (colEnd < colBegin) return {};
    std::string out;
    int col = 0;
    for (size_t i = 0; i < text.size();) {
        int len = 0;
        int w = 0;
        utf8CharAt(text, i, len, w);
        if (len <= 0) break;
        if (col + w > colBegin && col <= colEnd) {
            out.append(text, i, static_cast<size_t>(len));
        }
        col += w;
        i += static_cast<size_t>(len);
    }
    return out;
}

bool cursorBlinkVisible(bool phaseOn, uint64_t nowMs, uint64_t lastOutputMs) {
    if (lastOutputMs != 0 && nowMs >= lastOutputMs &&
        nowMs - lastOutputMs < static_cast<uint64_t>(kCursorOutputPauseMs)) {
        return true; // 输出活跃：恒亮，不闪
    }
    return phaseOn;
}

int mouseReportColumn(const platform::TerminalCell* row, int cols, int col) {
    if (col < 0) return 0;
    if (row == nullptr || cols <= 0) return col;
    if (col >= cols) col = cols - 1;
    while (col > 0 && row[col].width == 0) col--; // 宽字尾随格回退到 lead
    return col;
}

int logicalLineLastColumn(int frameCols, int visibleCols) {
    const int cols = frameCols > 0 ? frameCols : visibleCols;
    return std::max(1, cols) - 1;
}

int dragEdgeDirection(int row, int viewRows) {
    if (row < 0) return -1;
    if (viewRows > 0 && row >= viewRows) return 1;
    return 0;
}

int maxScrollOffsetFor(int scrollbackCount, int frameRows, int viewRows) {
    return std::max(0, std::max(0, scrollbackCount) + std::max(0, frameRows) -
                           std::max(1, viewRows));
}

int scrollOffsetOnOutput(int scrollOffset, bool userScrolledUp) {
    return userScrolledUp ? std::max(0, scrollOffset) : 0;
}

ImagePlacementRect imagePlacementRect(const platform::TerminalImagePlacement& p,
                                      int64_t documentTop, int viewRows, int viewCols,
                                      float cellW, float cellH, float backingScale) {
    ImagePlacementRect r;
    if (viewRows <= 0 || viewCols <= 0 || cellW <= 0.0f || cellH <= 0.0f) return r;
    const double docRow =
        static_cast<double>(p.baseScrollbackTotal) + static_cast<double>(p.row);
    const double screenRow = docRow - static_cast<double>(documentTop);
    r.x = static_cast<float>(p.column) * cellW;
    r.y = static_cast<float>(screenRow) * cellH;
    // 协议像素是物理设备像素：逻辑尺寸 = 像素 / backingScale（物理 = 逻辑 × scale）。
    const float scale = backingScale > 0.0f ? backingScale : 1.0f;
    r.w = p.columns > 0 ? static_cast<float>(p.columns) * cellW
                        : static_cast<float>(std::max(0, p.pixelWidth)) / scale;
    r.h = p.rows > 0 ? static_cast<float>(p.rows) * cellH
                     : static_cast<float>(std::max(0, p.pixelHeight)) / scale;
    if (!(r.w > 0.0f) || !(r.h > 0.0f) || !std::isfinite(r.x) || !std::isfinite(r.y)) {
        return r;
    }
    const float gridW = static_cast<float>(viewCols) * cellW;
    const float gridH = static_cast<float>(viewRows) * cellH;
    const float left = std::max(r.x, 0.0f);
    const float top = std::max(r.y, 0.0f);
    const float right = std::min(r.x + r.w, gridW);
    const float bottom = std::min(r.y + r.h, gridH);
    if (!(right > left) || !(bottom > top)) return r;  // 完全在视口外/反向矩形
    r.visible = true;
    r.clipX = left;
    r.clipY = top;
    r.clipW = right - left;
    r.clipH = bottom - top;
    return r;
}

// 只缓存 EUI 可解码的文件格式：PNG / JPEG / GIF（EUI 按扩展名走 loadGifFrames 动图）。
// raw RGB/RGBA 无魔数，返回 nullptr，由调用方走 rawImageToFrame 像素流。
const char* imageExtensionForMagic(const std::vector<uint8_t>& bytes) {
    static constexpr uint8_t kPng[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (bytes.size() >= sizeof(kPng) &&
        std::equal(std::begin(kPng), std::end(kPng), bytes.begin())) {
        return ".png";
    }
    if (bytes.size() >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF) {
        return ".jpg";
    }
    if (bytes.size() >= 6 &&
        (std::equal(bytes.begin(), bytes.begin() + 6,
                    reinterpret_cast<const uint8_t*>("GIF87a")) ||
         std::equal(bytes.begin(), bytes.begin() + 6,
                    reinterpret_cast<const uint8_t*>("GIF89a")))) {
        return ".gif";
    }
    return nullptr;
}

bool rawImageToFrame(const std::vector<uint8_t>& bytes, int pixelWidth, int pixelHeight,
                     core::render::ImageFrame& out) {
    if (pixelWidth <= 0 || pixelHeight <= 0) return false;
    const uint64_t w = static_cast<uint64_t>(pixelWidth);
    const uint64_t h = static_cast<uint64_t>(pixelHeight);
    if (w > (std::numeric_limits<uint32_t>::max() / 4)) return false;
    if (h > (std::numeric_limits<uint64_t>::max() / 4) / w) return false;
    const uint64_t rgbaBytes = w * h * 4;
    const uint64_t rgbBytes = w * h * 3;
    std::vector<uint8_t> rgba;
    if (bytes.size() == rgbaBytes) {
        rgba = bytes;
    } else if (bytes.size() == rgbBytes) {
        rgba.resize(static_cast<size_t>(rgbaBytes));
        for (uint64_t i = 0; i < w * h; ++i) {
            rgba[static_cast<size_t>(i * 4 + 0)] = bytes[static_cast<size_t>(i * 3 + 0)];
            rgba[static_cast<size_t>(i * 4 + 1)] = bytes[static_cast<size_t>(i * 3 + 1)];
            rgba[static_cast<size_t>(i * 4 + 2)] = bytes[static_cast<size_t>(i * 3 + 2)];
            rgba[static_cast<size_t>(i * 4 + 3)] = 255;
        }
    } else {
        return false;  // 长度对不上既非 RGB 也非 RGBA（如压缩/未知编码）
    }
    out = core::render::ImageFrame{};
    out.pixels = std::make_shared<const std::vector<uint8_t>>(std::move(rgba));
    out.width = static_cast<uint32_t>(pixelWidth);
    out.height = static_cast<uint32_t>(pixelHeight);
    out.stride = static_cast<uint32_t>(w * 4);
    out.format = core::render::ImagePixelFormat::RGBA8;
    return true;
}

namespace {

// 内联图片缓存：<data_root>/cache/terminal-images/，按 (会话号,imageID,store 代际)
// 命名。EUI 图片源按路径异步解码，文件在即复用。
constexpr std::uintmax_t kImageCacheMaxBytes = 64ull * 1024 * 1024;

std::filesystem::path imageCacheDir() {
    return core::paths::appDataDir() / "cache" / "terminal-images";
}

// 超 64MB 按最旧写入时间删，直到回到上限内（含刚写入的文件）。
void pruneImageCache() {
    std::error_code ec;
    const std::filesystem::path dir = imageCacheDir();
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
    std::uintmax_t total = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) return;
        if (!entry.is_regular_file(ec)) continue;
        const auto size = entry.file_size(ec);
        if (ec) continue;
        files.emplace_back(entry.last_write_time(ec), entry.path());
        total += size;
    }
    if (total <= kImageCacheMaxBytes) return;
    std::sort(files.begin(), files.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& f : files) {
        if (total <= kImageCacheMaxBytes) break;
        const auto size = std::filesystem::file_size(f.second, ec);
        if (std::filesystem::remove(f.second, ec) && !ec) total -= size;
        ec.clear();
    }
}

// 文件存在即复用（同一代际不重写）；返回 UTF-8 路径，失败空串。
std::string writeImageCacheFile(const std::string& key, const std::vector<uint8_t>& bytes,
                                const char* extension) {
    std::error_code ec;
    const std::filesystem::path dir = imageCacheDir();
    std::filesystem::create_directories(dir, ec);
    if (ec) return {};
    const std::filesystem::path path = dir / (key + extension);
    if (!std::filesystem::exists(path, ec)) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out) return {};
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
        if (!out) return {};
        pruneImageCache();
    }
    return core::paths::toUtf8(path);
}

}  // namespace

void TerminalPage::clearImageCacheExcept(int keepTitle) {
    imageCachePaths_.clear();
    imageStreams_.clear();
    std::error_code ec;
    const std::filesystem::path dir = imageCacheDir();
    if (!std::filesystem::exists(dir, ec)) return;
    const std::string keep =
        keepTitle >= 0 ? "s" + std::to_string(keepTitle) + "_" : std::string();
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) return;
        const std::string name = entry.path().filename().string();
        if (!keep.empty() && name.rfind(keep, 0) == 0) continue;
        std::filesystem::remove(entry.path(), ec);
        ec.clear();
    }
}

void TerminalPage::jumpToCommand(SessionController& controller, int direction, int viewRows,
                                 int maxOffset) {
    Session* s = controller.active();
    if (s == nullptr || commandRecords_.empty()) return;
    const int sbNow = controller.activeScrollbackCountCached();
    const uint64_t pushed = controller.activeScrollbackTotalPushedCached();
    const int totalNow = sbNow + s->frame.rows;
    const int64_t base = documentBaseLine(pushed, sbNow);
    const int64_t docTop =
        documentTopLine(pushed, sbNow, totalNow, viewRows, s->scrollOffset);
    const int offset = jumpCommandOffset(commandRecords_, docTop + viewRows / 2, direction,
                                         base + totalNow, viewRows, maxOffset);
    if (offset < 0) return;
    s->scrollOffset = offset;
    userScrolledUp_ = offset > 0;  // bug#642：命令跳转＝用户主动回看
    input_.clear();
}

void TerminalPage::closeSearchBar() {
    search_.open = false;
    search_.matchLine = -1;
    search_.matchOrdinal = 0;
    search_.matchCount = 0;
    search_.searched = false;
    search_.pendingStep = false;
    focusSearch_ = false;
}

void TerminalPage::copyLastCommandOutput(SessionController& controller) {
    if (!copySink_ || commandRecords_.empty()) return;
    const Session* s = controller.active();
    if (s == nullptr) return;
    // 「上一条」= 最近一条记录（运行中也可复制已产出的部分）。
    const platform::TerminalCommandRecord& target = commandRecords_.back();
    const int sbNow = controller.activeScrollbackCountCached();
    const int totalNow = sbNow + s->frame.rows;
    const int64_t base = documentBaseLine(controller.activeScrollbackTotalPushedCached(), sbNow);
    // 运行中的命令没有 endRow：截到当前屏末行（排他端），末行光标所在的那行不复制。
    const CommandRowRange range = commandOutputRowRange(target, base + totalNow - 1);
    if (!range.valid) return;
    std::string acc;
    bool first = true;
    for (int64_t doc = range.begin; doc <= range.end; ++doc) {
        const int64_t global = doc - base;
        std::string text;
        if (global < 0 || global >= totalNow) continue;
        if (global < sbNow) {
            if (!controller.activeScrollbackLine(static_cast<int>(global), text)) continue;
        } else {
            const int fr = static_cast<int>(global - sbNow);
            if (fr < 0 || fr >= s->frame.rows || s->frame.cols <= 0) continue;
            text = rowSliceText(&s->frame.cells[static_cast<size_t>(fr) * s->frame.cols],
                                s->frame.cols, 0, s->frame.cols - 1);
        }
        while (!text.empty() && text.back() == ' ') text.pop_back();
        if (!first) acc.push_back('\n');
        first = false;
        acc += text;
    }
    if (!first) copySink_(acc);  // 提取失败/空输出静默，不弹窗
}

int edgeScrollOffset(int scrollOffset, int maxOffset, int edgeDir) {
    const int maxOff = std::max(0, maxOffset);
    const int off = std::clamp(scrollOffset, 0, maxOff);
    if (edgeDir < 0) return std::min(maxOff, off + 1);
    if (edgeDir > 0) return std::max(0, off - 1);
    return off;
}

bool pasteNeedsConfirm(const std::string& text) {
    int lines = 1;
    for (char c : text) {
        if (c == '\n') ++lines;
    }
    return lines >= 3;
}

namespace {

// 选区文本提取：可视行 → 历史/屏幕两段同一映射；历史走 scrollbackLine，屏幕走后端
// selectionText（其行号系=当前视口）。任一段取不到 → false，不产出半截。
// 页面内复制与 module 级 Cmd+C 兜底共用。
bool buildSelectionText(const SessionController& controller, const TerminalInputRouter& input,
                        int viewRows, int viewCols, std::string& out) {
    const Session* s = controller.active();
    if (!input.hasSelection() || s == nullptr) return false;
    const int sbNow = controller.activeScrollbackCountCached();
    const int totalNow = sbNow + s->frame.rows;
    const int startLine = viewportStartLine(totalNow, viewRows, s->scrollOffset);
    const int topRow = std::min(input.anchor().row, input.head().row);
    const int bottomRow = std::max(input.anchor().row, input.head().row);
    const SelectionLineMap map =
        mapSelectionLines(topRow, bottomRow, startLine, sbNow, s->frame.rows);
    if (!map.valid) return false;
    const int topLine = startLine + topRow;
    const int bottomLine = startLine + bottomRow;
    const int cTop = std::min(input.anchor().col, input.head().col);
    const int cBottom = std::max(input.anchor().col, input.head().col);
    const int fullCols = std::max(1, s->frame.cols > 0 ? s->frame.cols : viewCols);
    std::string acc;
    bool first = true;
    const auto append = [&acc, &first](const std::string& t) {
        std::string line = t;
        while (!line.empty() && line.back() == ' ') line.pop_back();
        if (!first) acc.push_back('\n');
        first = false;
        acc += line;
    };
    for (int line = map.historyBegin; line < map.historyEnd; ++line) {
        std::string text;
        if (!controller.activeScrollbackLine(line, text)) return false;
        const int c0 = line == topLine ? cTop : 0;
        const int c1 = line == bottomLine ? cBottom : fullCols - 1;
        append(sliceTextColumns(text, c0, c1));
    }
    if (map.screenEnd > map.screenBegin) {
        const int r0 = map.screenBegin;
        const int r1 = map.screenEnd - 1;
        const int c0 = sbNow + r0 == topLine ? cTop : 0;
        const int c1 = sbNow + r1 == bottomLine ? cBottom : fullCols - 1;
        std::string text;
        if (!controller.activeSelectionText(r0, c0, r1, c1, text)) return false;
        append(text);
    }
    if (first) return false;
    out = std::move(acc);
    return true;
}

// 选中可见行的文本签名（FNV-1a）：TUI 每帧原地重绘时行列不变但内容可能全换，
// 旧选区指向的已不是原文 → 调用方据此清选区。只扫可见段，不碰整段历史。
uint64_t selectionVisibleSignature(const SessionController& controller,
                                   const TerminalInputRouter& input, int startLine,
                                   int scrollbackCount, const platform::TerminalFrame& frame,
                                   int viewRows) {
    if (!input.hasSelection() || viewRows <= 0) return 0;
    const int top =
        std::clamp(std::min(input.anchor().row, input.head().row), 0, viewRows - 1);
    const int bottom =
        std::clamp(std::max(input.anchor().row, input.head().row), 0, viewRows - 1);
    uint64_t h = 1469598103934665603ull;
    std::string text;
    for (int r = top; r <= bottom; ++r) {
        const int line = startLine + r;
        text.clear();
        if (line < scrollbackCount) {
            (void)controller.activeScrollbackLine(line, text);
        } else {
            const int fr = line - scrollbackCount;
            if (fr >= 0 && fr < frame.rows && !frame.cells.empty() && frame.cols > 0) {
                text = rowSliceText(
                    &frame.cells[static_cast<size_t>(fr) * frame.cols], frame.cols, 0,
                    frame.cols);
            }
        }
        for (unsigned char c : text) h = (h ^ c) * 1099511628211ull;
        h = (h ^ 0xFFull) * 1099511628211ull; // 行边界，防跨行拼接碰撞
    }
    return h;
}

} // namespace

namespace {
constexpr float kPanelW = 520.0f;
constexpr float kPanelPad = 16.0f;
constexpr float kLabelW = 128.0f;
constexpr float kLabelGap = 12.0f;
constexpr float kRowBlockH = 44.0f;          // 横排行高
constexpr float kRowBlockHNarrow = 68.0f;    // 堆叠行高（label 行 20 + 4 + 控件行 44）
constexpr float kControlH = 32.0f;
constexpr float kGroupHeadH = 20.0f;
constexpr uint32_t kCursorBlinkMs = 1100;    // 光标闪烁周期（阶跃，§4.2⑦）

// 字体/shell 选项表（值表来自平台文件；标签首项 = 默认语义）。静态单例：dropdown
// onChange 闭包跨帧存留，指针/引用捕获必须指稳对象。
struct OptionTable {
    std::vector<std::string> values;
    std::vector<std::string> labels;
};

OptionTable buildFontTable() {
    OptionTable t;
    t.values = terminalFontOptionValues();
    for (const std::string& v : t.values)
        t.labels.push_back(v.empty() ? "默认（内置等宽）" : v);
    return t;
}

OptionTable buildShellTable() {
    OptionTable t;
    t.values = terminalShellOptionValues();
    const std::string def = "默认（" + terminalDefaultShellName() + "）";
    for (const std::string& v : t.values)
        t.labels.push_back(v.empty() ? def : v);
    return t;
}

const OptionTable& fontOptionTable() {
    static const OptionTable t = buildFontTable();
    return t;
}

const OptionTable& shellOptionTable() {
    static const OptionTable t = buildShellTable();
    return t;
}

int indexOfValue(const OptionTable& t, const std::string& v) {
    for (size_t i = 0; i < t.values.size(); i++) {
        if (t.values[i] == v) return static_cast<int>(i);
    }
    return 0; // 枚举外回默认（首项 = 平台默认语义）
}

// need#452：目录展示名（toast「<名>」= 末段）
std::string lastPathSegment(const std::string& path) {
    const size_t s = path.find_last_of("/\\");
    if (s == std::string::npos || s + 1 >= path.size()) return path;
    return path.substr(s + 1);
}

constexpr float kToolbarH = 44.0f;   // TAB 栏带高（设计 §2.1，全屏保留）
constexpr float kTabH = 32.0f;       // TAB 高（栏内垂直居中，上下各 6）
constexpr float kTabY = 6.0f;
constexpr float kTabGap = 4.0f;
constexpr float kTabMaxW = 200.0f;
constexpr float kTabMinW = 120.0f;       // 设计 §8：页面区 720–1199 档 TAB min 120
constexpr float kTabMinWNarrow = 100.0f; // 设计 §8：<720 窄窗档 TAB min 100（复审 P3 两档）
constexpr float kTabTitleMaxW = 120.0f;
constexpr float kActionGap = 8.0f;
constexpr float kRightPad = 12.0f;
// 滚轮档位→行数（池#364）：ScrollEvent.y 是 GLFW/EUI-NEO 档位语义（win 鼠标一档
// ±1.0，mac 触控板为精确小数增量），终端惯例一档 3 行；对齐 EUI-NEO 滚动族与 TAB 横滚。
constexpr float kWheelLinesPerNotch = 3.0f;
constexpr uint32_t kFaXmark = 0xF00D;
// 设置钮用 sliders（0xF1DE）不用 gear（0xF013）——FA gear 在 16px 下形似「光芒小圆」
// 与亮暗切换图标混淆（老板 2026-11-05 实测，fontTools 实证字体含 sliders 字形）
constexpr uint32_t kFaSliders = 0xF1DE;
constexpr uint32_t kFaSearch = 0xF002;  // fa-magnifying-glass（池#365 历史搜索钮）
constexpr uint32_t kFaExpand = 0xF065;
constexpr uint32_t kFaCompress = 0xF066;
constexpr uint32_t kFaPlus = 0xF067;
constexpr uint32_t kFaCircleExclamation = 0xF06A;
constexpr uint32_t kFaCircleCheck = 0xF058;
constexpr uint32_t kFaTerminal = 0xF120;
// need#452：分体钮 chevron / 弹层目录与主目录图标
constexpr uint32_t kFaChevronDown = 0xF078;
constexpr uint32_t kFaFolder = 0xF07B;
constexpr uint32_t kFaHouse = 0xF015;
constexpr uint32_t kFaEllipsis = 0xF141;  // need#511：空态「查看全部 n 个目录…」
const Color kTransparent{0.0f, 0.0f, 0.0f, 0.0f};

// ---- TermPerf 诊断（bug248 临时，UI 侧；删诊断时整块移除）：只累加计数，5s 一条
struct TermPerfUi {
    std::chrono::steady_clock::time_point lastLog{};
    std::chrono::steady_clock::time_point lastCompose{};
    bool hasLog = false;
    bool hasCompose = false;
    double pollMs = 0.0;
    double pollMaxMs = 0.0;
    double composeMs = 0.0;
    double composeMaxMs = 0.0;
    double gapMs = 0.0;
    double gapMaxMs = 0.0;
    int frames = 0;
};

TermPerfUi& termPerfUi() {
    static TermPerfUi s;
    return s;
}

// bug248 估宽缓存已归一至 ui_kit::cachedTextWidth（need:296 D2；bug267 字族入键
// 防御随归一带入 helper），本文件直调、显式传 weight=400（与原实现同口径）。

// M2 Task 8③：eui 指针键 → 终端鼠标上报键号（xterm：左0/中1/右2）；其余键不报。
int reportButtonOf(eui::PointerButton button) {
    switch (button) {
        case eui::PointerButton::Left: return 0;
        case eui::PointerButton::Middle: return 1;
        case eui::PointerButton::Right: return 2;
        default: return -1;
    }
}

} // namespace

namespace {
// bug305/bug306：低频自唤醒泵（有输出通知路径时使用；替代 0 常驻 onFrame 泵的空档）。
// 问题面：拆掉常驻泵后终端空闲零帧——①子进程退出（ConPTY 不断管道）没有任何帧去
// 巡检；②光标闪烁相位只在 compose 时按 steady_clock 算，无帧即不闪。这一路按
// kIdleFrameTickMs 节拍 requestUiUpdate 恰好唤醒一帧，覆盖两者，且**绝不**回到
// 60fps 常驻出帧（bug249 验收口径）；无 Running 会话即置闲，退出后零帧。
// 线程语义照 app_sidebar.cpp FluidPump（bug#194 先例）：compose 线程写 active、
// 泵线程只判读，跨线程不碰 controller 状态。
struct IdleFrameTick {
    std::mutex m;
    std::condition_variable cv;
    std::atomic<bool> active{false}; // compose 写、泵线程读
    std::atomic<bool> stop{false};
    std::thread t;
    IdleFrameTick() : t([this] { run(); }) {}
    ~IdleFrameTick() {
        stop.store(true);
        cv.notify_all();
        t.join();
    }
    void run() {
        std::unique_lock<std::mutex> lk(m);
        while (!stop.load(std::memory_order_relaxed)) {
            if (!active.load(std::memory_order_relaxed)) {
                cv.wait(lk, [this] { return active.load(std::memory_order_relaxed) || stop.load(); });
                continue;
            }
            if (cv.wait_for(lk, std::chrono::milliseconds(kIdleFrameTickMs)) ==
                std::cv_status::timeout) {
                if (active.load(std::memory_order_relaxed) && !stop.load())
                    ::core::platform::requestUiUpdate(); // 置 ui+frame 双旗标 + postEmptyEvent
            }
        }
    }
    void setActive(bool a) {
        if (active.exchange(a) == a) return; // compose 每帧都调：值不变零 notify
        cv.notify_all();
    }
};
IdleFrameTick& idleFrameTick() {
    static IdleFrameTick p;
    return p;
}
} // namespace

void TerminalPage::requestQuitConfirm() {
    confirmKind_ = ConfirmKind::QuitAll;
    confirmIndex_ = -1;
}

void TerminalPage::requestCloseConfirm(int index) {
    confirmKind_ = ConfirmKind::CloseOne;
    confirmIndex_ = index;
}

bool TerminalPage::selectionText(const SessionController& controller, std::string& out) const {
    return buildSelectionText(controller, input_, lastViewRows_, lastViewCols_, out);
}

bool TerminalPage::startNewSession(SessionController& controller,
                                   const TerminalSettings& settings) {
    if (!settings.startupDir.empty() && !workDirUsableForSpawn(settings.startupDir)) {
        toast_.show("", "默认目录不可用，请重新选择", ui_kit::ToastLevel::Error);
        dirMenuOpen_ = true;
        return false;
    }
    controller.startSessionAsync();
    return true;
}

bool TerminalPage::requestPaste(const std::string& text) {
    if (text.empty()) return true;
    if (!textSink_) return false;  // 页面未装配文本通道：调用方回落直写 PTY
    if (pasteNeedsConfirm(text) && confirmKind_ == ConfirmKind::None) {
        int lines = 1;
        for (char c : text) {
            if (c == '\n') ++lines;
        }
        pendingPaste_ = text;
        pendingPasteLines_ = lines;
        confirmKind_ = ConfirmKind::PasteText;
        confirmIndex_ = -1;
        return true;
    }
    textSink_(text, true);
    return true;
}

void TerminalPage::cancelConfirm() {
    if (confirmKind_ == ConfirmKind::None) return;
    confirmKind_ = ConfirmKind::None;
    confirmIndex_ = -1;
    pendingPaste_.clear();
    pendingPasteLines_ = 0;
    if (onConfirm_) onConfirm_(ConfirmKind::None, -1, false);
}

// 设置面板滚动画布高——必须与 compose 内容 lambda 的 y 累加同式：五行外观/两行
// 会话（shell + 后台通知）每行后都有 8px 间隙（含末行），目录块底缘即「+ 添加目录」
// 钮底缘。少算一个间隙 = 画布低于内容底缘，滚动区永远裁掉末尾元素底部、无法滚入。
float settingsPanelCanvasHeight(float rowH, int dirCount) {
    const float groupHead = 12.0f + kGroupHeadH + 8.0f;
    return groupHead + 5.0f * (rowH + 8.0f) + groupHead + 2.0f * (rowH + 8.0f) +
           groupHead + startupDirsBlockHeight(dirCount);
}

namespace {
// bug#667：Color → 0xRRGGBB（播种载荷；alpha 不参与——OSC 只答 RGB）
uint32_t rgbOfColor(const core::Color& c) {
    const auto q = [](float v) {
        return static_cast<uint32_t>(
            std::clamp(static_cast<int>(v * 255.0f + 0.5f), 0, 255));
    };
    return (q(c.r) << 16) | (q(c.g) << 8) | q(c.b);
}

core::Color colorOfRgb(uint32_t v) {
    return core::Color{static_cast<float>((v >> 16) & 0xff) / 255.0f,
                       static_cast<float>((v >> 8) & 0xff) / 255.0f,
                       static_cast<float>(v & 0xff) / 255.0f, 1.0f};
}
} // namespace

// bug#667：子进程 OSC 10/11 改写消费解算（声明见 terminal_page.h）。
DynGridColors resolveGridDynColors(const platform::TerminalFrame& frame, core::Color fg,
                                   core::Color bg) {
    DynGridColors out{fg, bg, false};
    if (frame.dynFgOverridden) out.fg = colorOfRgb(frame.dynFg);
    if (frame.dynBgOverridden) {
        out.bg = colorOfRgb(frame.dynBg);
        out.bgOverridden = true;
    }
    return out;
}

GridLayout TerminalPage::compose(
    eui::Ui& ui, const eui::Screen& screen, SessionController& controller,
    const std::function<void(const uint8_t*, int32_t)>& onKeyBytes,
    const std::function<void(const std::string&, bool paste)>& onTextInput,
    const std::function<void(const std::string&)>& onCopyText,
    TerminalSettings& settings) {
    textSink_ = onTextInput;  // module Ctrl+V 兜底/多行粘贴确认共用同一送达通道
    copySink_ = onCopyText;   // 「复制上一条命令输出」与选区复制同通道
    // TermPerf（bug248）：compose 入口时间戳 + 与上次 compose 的帧间隔
    const auto composeT0 = std::chrono::steady_clock::now();
    TermPerfUi& pf = termPerfUi();
    if (pf.hasCompose) {
        const double gap =
            std::chrono::duration<double, std::milli>(composeT0 - pf.lastCompose).count();
        pf.gapMs += gap;
        pf.gapMaxMs = std::max(pf.gapMaxMs, gap);
    }
    pf.lastCompose = composeT0;
    pf.hasCompose = true;

    const auto& t = core::theme::current();
    // need#452：工具栏/弹层/面板区的设置草稿指针（跨帧闭包只捕稳对象＝模块成员）
    TerminalSettings* settingsPtr = &settings;
    const bool hasDirs = !settings.startupDirs.empty();
    if (settingsOpen_) dirMenuOpen_ = false;  // 面板打开时弹层不存活（避免关闭后复现）
    GridLayout layout;
    layout.rows = 0;
    layout.cols = 0;

    if (!fullscreenInit_) {
        fullscreenInit_ = true;
        fullscreen_ = std::getenv("DEVDESK_TERMINAL_FULLSCREEN") != nullptr;
    }

    // need250：字体/字号来自设置面板（即时生效——度量链重算 → 量化 resize 全会话）
    metrics_ = terminalCellMetrics(static_cast<float>(settings.fontSize), settings.fontFamily);
    grid_.setTypography(settings.fontFamily, static_cast<float>(settings.fontSize));
    const float cellW = metrics_.cellW;
    const float cellH = metrics_.cellH;
    // ANSI 色板取哪套（跟随应用/独立锁定，§4.2③）：渲染面零新增，仅选表
    const bool gridDark = gridPaletteDark(t.isDark, settings.colorMode, settings.colorPalette);
    // 独立色板：默认字色/画布底随色板走；跟随应用：卡面实色（need#664 去半透）。
    const bool indep = settings.colorMode == TerminalColorMode::Independent;
    // bug#667：非 const——子进程 OSC 10/11 改写后按帧覆盖（见下方 resolveGridDynColors）。
    core::Color gridFg = indep ? paletteDefaultFg(gridDark) : t.colors.textPrimary;
    // 回滚历史行：独立色板走色板 dim（render.js 同值），跟随应用仍用主题次要字色。
    const core::Color gridDim = indep ? paletteDim(gridDark) : t.colors.textSecondary;
    // 反显字形的「背景」侧 = 网格可视图层实际底色（独立=色板实底；跟随=卡面实色）。
    core::Color gridCanvas = indep ? paletteDefaultBg(gridDark)
                                   : Color{t.colors.surface.r, t.colors.surface.g,
                                           t.colors.surface.b, 1.0f};
    // bug#667：播种 OSC 10/11 动态默认色——取值与渲染同一份 gridFg/gridCanvas
    //（「答出的就是画出的」）；色板/主题/模式换档由 controller 比对后重播全部会话。
    controller.seedDefaultColors(rgbOfColor(gridFg), rgbOfColor(gridCanvas), t.isDark);

    const auto pollT0 = std::chrono::steady_clock::now();
    controller.pollAll();
    const double pollMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - pollT0)
            .count();
    pf.pollMs += pollMs; // TermPerf（bug248）：全会话 snapshot 总耗时
    pf.pollMaxMs = std::max(pf.pollMaxMs, pollMs);
    if (controller.activeIndex() != lastActiveIndex_) {
        // 切换会话：选区行列锚在旧会话可视网格上，跨会话无效；滚动余量同理。
        // tabScroll_ 不清（P3-3）：TAB 栏横滚是栏视口态非会话态，切会话保位
        lastActiveIndex_ = controller.activeIndex();
        {
            const Session* nextActive = controller.active();
            const int keepTitle = imageCacheSwept_ && nextActive != nullptr
                                      ? nextActive->titleNumber
                                      : -1;
            clearImageCacheExcept(keepTitle);
            imageCacheSwept_ = true;
        }
        input_.reset();
        hasSelSig_ = false;
        linkHover_ = false;
        linkHoverHand_ = false;
        osc8HoverUrl_.clear();
        osc8HoverRow_ = -1;
        osc8HoverCol_ = -1;
        newOutputPending_ = false;
        // bug#642：回看意图随会话走——新会话自己的 scrollOffset 才是判据
        userScrolledUp_ = controller.active() != nullptr &&
                          controller.active()->scrollOffset > 0;
        dragEdgeDir_ = 0;
        lastOutputAtMs_ = 0;
        lastFrameRowsSeen_ = 0;
        lastFrameColsSeen_ = 0;
        // 文档锚定基线随会话作废：新会话的 docTop 与旧会话不可比（不遗留旧 shift）
        hasDocTop_ = false;
        lastDocTitleNumber_ = -1;
        lastDocTotalPushed_ = 0;
        // 池#365：搜索命中行号锚在旧会话行号空间，切会话作废（查询保留续搜）
        search_.matchLine = -1;
        search_.matchOrdinal = 0;
        search_.matchCount = 0;
        search_.searched = false;
        // bug267-P3a：切会话清 resize 去抖态——pendingSince_ 锚在旧会话的 resize 帧，
        // 新会话若复用旧计时器，wantsResize() 直接视为已超时 → 去抖窗口缩水成 0ms，
        // ConPTY resize 退化回逐帧抖动（bug248 去抖本意失效）。清掉后下方 pending
        // 块对新会话重新武装完整 100ms 窗口。
        clearPendingResize();
    }
    Session* act = controller.active();
    // OSC 133 命令记录（右键菜单/快捷键/失败标记共用本帧快照）。Windows 默认空。
    commandRecords_.clear();
    if (act != nullptr && act->handle) act->handle->commandRecords(commandRecords_);
    const int sessionCount = controller.count();
    const int sb = controller.activeScrollbackCountCached();
    if (sessionCount < lastTabCount_) {
        // 关 TAB 后索引左移/越界，hover 记忆指向错 TAB（P3-6）：瞬态直接清除
        // 关掉的可能就是激活会话（索引原地顶移）：旧会话的内联图片缓存文件一并清掉。
        {
            const Session* nextActive = controller.active();
            clearImageCacheExcept(nextActive != nullptr ? nextActive->titleNumber : -1);
        }
        hoveredTabIndex_ = -1;
        hoveredCloseIndex_ = -1;
        newOutputPending_ = false;
        userScrolledUp_ = controller.active() != nullptr &&
                          controller.active()->scrollOffset > 0;
        dragEdgeDir_ = 0;
        lastOutputAtMs_ = 0;
        lastFrameRowsSeen_ = 0;
        lastFrameColsSeen_ = 0;
        // 池#365：关的可能就是激活 TAB（activeIndex 原地顶移、上块不触发）——
        // 会话已换，搜索命中态同口径作废
        search_.matchLine = -1;
        search_.matchOrdinal = 0;
        search_.matchCount = 0;
        search_.searched = false;
        // bug267-P3a：关会话同口径——激活索引可能不变但会话已换（关掉的就是激活 TAB
        // 时 activeIndex 原地顶移），旧 pendingSince_ 同样造成 0ms 去抖窗口
        clearPendingResize();
    }
    lastTabCount_ = sessionCount;

    // bug#596/#597：终端页键盘主战场——有会话且没有文本入口在用时，焦点恒回网格。
    // 焦点一离开网格（按下重定焦、元素消失后的陈旧焦点），文本输入与输入法提交全部
    // 落空、IME 锚点停更。不抢：改名框、搜索框（搜索框到本帧后段才建，只能按状态判，
    // 不能查元素树）；设置面板 / 目录弹层 / 确认卡开着时不动——Esc 关闭走模块级兜底，
    // 模态卡背后也不能收键。
    const bool searchTyping = search_.open && ui.isFocused("term.search.input.hit");
    if (act != nullptr && renamingTab_ < 0 && !settingsOpen_ && !dirMenuOpen_ &&
        !confirmOpen() && !searchTyping && !ui.isFocused("term.input")) {
        ui.requestFocus("term.input");
    }

    // 全屏 = 侧栏 0 宽全隐（clue92 终裁，72px 折叠已作废），TAB 栏带保留 → gridTop 恒 44
    const float gridTop = kToolbarH;
    const float bodyH = std::max(0.0f, screen.height - gridTop);

    // ---- 右动作组几何（顺序写死 §4.2：分隔线→搜索→设置→全屏切换→新建；进/退全屏同槽位
    // 纯图标钮位置不换——老板 2026-11-05 裁决，设计 §4.2「两套视觉/退出胶囊」作废。
    // 搜索钮（池#365）插在设置钮左侧）
    const bool narrowWindow = screen.width < 720.0f;
    const float titleFs = core::theme::scaled(14.0f);
    const float detailFs = core::theme::scaled(12.0f);
    const float newLabelW = ui_kit::cachedTextWidth("新建", titleFs, 400);
    const float newMainW = narrowWindow ? 32.0f : 12.0f + 14.0f + 6.0f + newLabelW + 12.0f;
    // need#452 分体条件（§4.2）：列表 ≥1 且非窄窗才渲染 24 宽选择段；0 条宽度同现状
    const float newSplitW = (!narrowWindow && hasDirs) ? 24.0f : 0.0f;
    const float newBtnW = newMainW + newSplitW;
    float sepX = 0.0f, gearX = 0.0f, midX = 0.0f, rightX = 0.0f, searchX = 0.0f;
    {
        // 从右缘向左排（两态一致）：新建（right）→ 全屏切换 32 图标钮（mid）→ 设置 →
        // 搜索（池#365）→ 分隔线
        constexpr float kNewSlotGap = 4.0f;  // need342：新建钮左侧槽位距——老板 2026-11-18 实测偏大，自 kActionGap 8 收窄至 4（仅此槽位，动作组其余间距不动）
        float x = screen.width - kRightPad;
        rightX = x - newBtnW;
        x = rightX - kNewSlotGap;
        midX = x - 32.0f;
        x = midX - kActionGap;
        gearX = x - 32.0f;
        x = gearX - kActionGap;
        searchX = x - 32.0f;
        x = searchX - kActionGap;
        sepX = x - 1.0f;
    }
    const float tabAreaX = 8.0f;
    const float tabAreaW = std::max(0.0f, sepX - kActionGap - tabAreaX);

    // ---- TAB 几何规划（内容自适应 clamp[120,200]；溢出走横滚偏移）
    // bug248：标题字符串缓存——titleNumber 会话内稳定，仅会话数变化时重建
    if (static_cast<int>(tabTitles_.size()) != sessionCount ||
        lastTitleRevision_ != controller.titleRevision()) {
        lastTitleRevision_ = controller.titleRevision();
        tabTitles_.resize(static_cast<size_t>(sessionCount));
        for (int i = 0; i < sessionCount; i++) {
            const Session* s = controller.at(i);
            tabTitles_[static_cast<size_t>(i)] =
                (s != nullptr && !s->title.empty())
                    ? s->title
                    : (s != nullptr && !s->oscTitle.empty()
                           ? s->oscTitle
                           : ("终端 " + std::to_string(s ? s->titleNumber : i + 1)));
        }
    }
    tabWidths_.assign(static_cast<size_t>(sessionCount), 0.0f);
    float tabsTotalW = 0.0f;
    for (int i = 0; i < sessionCount; i++) {
        const std::string& title = tabTitles_[static_cast<size_t>(i)];
        const float titleW = std::min(ui_kit::cachedTextWidth(title, titleFs, 400) + 2.0f, kTabTitleMaxW);
        float w = 12.0f + 8.0f + 6.0f + titleW + 6.0f + 16.0f + 12.0f;
        w = std::clamp(w, narrowWindow ? kTabMinWNarrow : kTabMinW, kTabMaxW);
        tabWidths_[static_cast<size_t>(i)] = w;
        tabsTotalW += w + (i > 0 ? kTabGap : 0.0f);
    }
    const float maxTabScroll = std::max(0.0f, tabsTotalW - tabAreaW);
    tabScroll_ = std::clamp(tabScroll_, 0.0f, maxTabScroll);

    const platform::TerminalFrame emptyFrame;
    const platform::TerminalFrame& frame = act ? act->frame : emptyFrame;
    // bug#667：子进程 OSC 10/11 改写默认色 → 默认前景/画布底换子进程值（跟随档也
    // 换——画布底是默认底色格实际显示色；答=画）。gridDim 维持宿主口径（回滚历史
    // 观感属宿主层，核心读回也不含 dim 语义）。
    const DynGridColors dynGrid = resolveGridDynColors(frame, gridFg, gridCanvas);
    gridFg = dynGrid.fg;
    gridCanvas = dynGrid.bg;
    const bool gridBgChild = dynGrid.bgOverridden;
    const int totalLines = sb + frame.rows;
    // 回滚上界按「内容总行 − 可视行」精确取（不能用 sb：窗口高于内容时 sb 仍会
    // 让视口滚过最后一行/空屏）。viewRows 预算与 grid_.compose 同式。
    const int viewRowsBudget = std::max(1, static_cast<int>(bodyH / cellH));
    const int maxScrollOffset = maxScrollOffsetFor(sb, frame.rows, viewRowsBudget);
    // reflow（帧行列变化）：不做选区 docTop 平移、不按 pushed 增量挪 offset（controller
    // 已处理），只 clip；尺寸稳定后自动恢复。
    const bool frameReflow =
        lastFrameRowsSeen_ > 0 && lastFrameColsSeen_ > 0 &&
        (frame.rows != lastFrameRowsSeen_ || frame.cols != lastFrameColsSeen_);
    if (act != nullptr) {
        act->scrollOffset = std::clamp(act->scrollOffset, 0, maxScrollOffset);
    }
    const auto nowT = std::chrono::steady_clock::now();
    const uint64_t nowMs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(nowT.time_since_epoch())
            .count());

    // 输出活跃检测（光标暂停闪烁 + 回看中新输出角标）：帧内容/回滚累计签名变化即视为
    // 有新输出。后端无 generation 访问器，按 cell 内容取签名（每帧 ≤ 一次屏容量）。
    if (act != nullptr && act->state == SessionState::Running) {
        uint64_t sig = 1469598103934665603ull;
        const auto mix = [&sig](uint64_t v) {
            sig ^= v;
            sig *= 1099511628211ull;
        };
        mix(controller.activeScrollbackTotalPushedCached());
        mix(static_cast<uint64_t>(sb));
        mix((static_cast<uint64_t>(frame.cursorRow) << 32) |
            static_cast<uint32_t>(frame.cursorCol));
        mix((static_cast<uint64_t>(frame.rows) << 32) | static_cast<uint32_t>(frame.cols));
        for (const platform::TerminalCell& c : frame.cells) {
            mix(c.cp);
            mix((static_cast<uint64_t>(c.fg) << 32) | c.bg);
            mix((static_cast<uint64_t>(c.attrs) << 8) | c.width);
        }
        if (lastOutputTitle_ == act->titleNumber && lastOutputSig_ != sig &&
            !frameReflow) {
            lastOutputAtMs_ = nowMs;
            // bug#642 贴底承诺：用户没主动上滚就把视口钉回底部。旧逻辑只维护
            // newOutputPending_ 角标，任何把偏移顶离 0 的来源（滚轮余量、滚动条
            // 回写、搜索定位残留）都让视口永久停在半空——洪峰后最新提示符不可见。
            act->scrollOffset = scrollOffsetOnOutput(act->scrollOffset, userScrolledUp_);
            if (act->scrollOffset > 0) newOutputPending_ = true;
        }
        lastOutputSig_ = sig;
        lastOutputTitle_ = act->titleNumber;
    } else {
        lastOutputTitle_ = -1;
        newOutputPending_ = false;
    }
    if (act != nullptr && act->scrollOffset == 0) newOutputPending_ = false;

    // 后台会话监视：响铃（视觉/声音/静音）+ 进程自然退出的系统通知。首见只建基线。
    for (int i = 0; i < sessionCount; ++i) {
        const Session* ws = controller.at(i);
        if (ws == nullptr) continue;
        SessionWatch& w = watched_[ws->titleNumber];
        if (!w.seen) {
            w.seen = true;
        } else {
            if (w.state == static_cast<int>(SessionState::Running) &&
                ws->state == SessionState::Exited && i != controller.activeIndex() &&
                settings.backgroundNotify) {
                platform::notify::Notification n;
                n.id = "terminal-exit-" + std::to_string(ws->titleNumber);
                n.title = "终端会话已完成";
                n.body = "「" + tabTitles_[static_cast<size_t>(i)] + "」已退出（code " +
                         std::to_string(ws->exitCode) + "）";
                n.level = ws->exitCode == 0 ? platform::notify::Level::Success
                                            : platform::notify::Level::Warning;
                (void)platform::notify::send(n);
            }
            if (ws->bells > w.bells) {
                if (settings.bellMode == TerminalBellMode::Visual) {
                    bellFlashUntilMs_ = nowMs + 550; // 低频唤醒一拍内熄灭
                    ::core::platform::requestUiUpdate();
                } else if (settings.bellMode == TerminalBellMode::Sound) {
                    platform::notify::Notification n;
                    n.id = "terminal-bell-" + std::to_string(ws->titleNumber);
                    n.title = "终端响铃";
                    n.body = "「" + tabTitles_[static_cast<size_t>(i)] + "」";
                    (void)platform::notify::send(n);
                }
            }
        }
        w.state = static_cast<int>(ws->state);
        w.bells = ws->bells;
    }

    // 拖选到上下边缘：按住期间按 40ms 一步自动滚屏（拖出视口仍在选）。
    if (act != nullptr && input_.pressing() && dragEdgeDir_ != 0) {
        const auto elapsed = nowT - lastEdgeScrollAt_;
        if (lastEdgeScrollAt_ == std::chrono::steady_clock::time_point{} ||
            elapsed >= std::chrono::milliseconds(40)) {
            lastEdgeScrollAt_ = nowT;
            const int next =
                edgeScrollOffset(act->scrollOffset, maxScrollOffset, dragEdgeDir_);
            if (next != act->scrollOffset) {
                act->scrollOffset = next;
                userScrolledUp_ = next > 0;  // bug#642：拖选越界滚屏＝用户主动回看
                ::core::platform::requestUiUpdate();
            }
        }
    }

    // 池#365/P1：命中行锚定——与 pollAll 的 scrollOffset 锚定同口径重基准，持续输出时
    // Enter 从「当前视口相对位置」继续而不是旧行号（贴底时视口下移，命中同量下移）。
    // shortcut: 回滚满上限后 sb 不再增长（trim 无计数），此下标平移感知不到；后端已
    // 导出 scrollbackTotalPushed()，要根治须改用累计推入增量并减去裁旧量。
    if (search_.matchLine >= 0 && lastSearchSb_ >= 0 && totalLines > 0) {
        search_.matchLine = std::clamp(
            rebaseSearchMatchLine(search_.matchLine, sb - lastSearchSb_,
                                  act ? act->scrollOffset : 0),
            0, std::max(0, totalLines - 1));
    }
    lastSearchSb_ = sb;

    // 池#365：搜索步进消费——必须在 grid_.compose **之前**（本帧网格即按新偏移
    // 组行，命中行同帧滚入视口 + 高亮带行号同口径）。onEnter 只置 pendingStep，
    // 此处用本帧现值扫描（事件期旧捕获的 totalLines 在 scrollback 增长后已过期，
    // P3-2 同款坑）。起点行 = 上次命中 +1（无上次命中 → 当前视口顶行），扫到尾
    // 回绕首处；居中写 Session.scrollOffset（复用池#364 滚动链路）。
    // viewRows 预算与 grid_.compose 同式（availH=bodyH；rows/cols 量化差异 ≤1 行
    // 只影响居中偏置，不影响命中正确性）。
    if (search_.open && search_.pendingStep) {
        search_.pendingStep = false;
        search_.searched = true;
        if (search_.query.empty()) {
            search_.matchLine = -1;
            search_.matchOrdinal = 0;
            search_.matchCount = 0;
            search_.regexFallback = false;
        } else {
            // 正则开关但模式非法/超长：匹配函数已退回子串，这里置提示位
            search_.regexFallback =
                search_.regexMode && !searchPatternUsable(search_.query, true);
            const auto matches = collectMatchLines(
                search_.query, totalLines, sb,
                [&controller](int idx, std::string& out) {
                    return controller.activeScrollbackLine(idx, out);
                },
                frame, search_.caseSensitive, search_.regexMode);
            search_.matchCount = static_cast<int>(matches.size());
            if (matches.empty()) {
                search_.matchLine = -1;
                search_.matchOrdinal = 0;
            } else {
                const int viewRows =
                    std::max(1, static_cast<int>(bodyH / cellH));
                const int startLine = viewportStartLine(
                    totalLines, viewRows, act ? act->scrollOffset : 0);
                // 方向：+1 下一处（回绕首处）/ -1 上一处（回绕末处）
                const bool forward = search_.stepDirection >= 0;
                int chosen = forward ? matches[0] : matches.back();
                int chosenIdx = forward ? 0 : static_cast<int>(matches.size()) - 1;
                if (forward) {
                    const int fromLine =
                        search_.matchLine >= 0 ? search_.matchLine + 1 : startLine;
                    for (int mi = 0; mi < static_cast<int>(matches.size()); ++mi) {
                        if (matches[static_cast<size_t>(mi)] >= fromLine) {
                            chosen = matches[static_cast<size_t>(mi)];
                            chosenIdx = mi;
                            break;
                        }
                    }
                } else {
                    const int beforeLine =
                        search_.matchLine >= 0 ? search_.matchLine - 1 : startLine - 1;
                    for (int mi = static_cast<int>(matches.size()) - 1; mi >= 0; --mi) {
                        if (matches[static_cast<size_t>(mi)] <= beforeLine) {
                            chosen = matches[static_cast<size_t>(mi)];
                            chosenIdx = mi;
                            break;
                        }
                    }
                }
                search_.matchLine = chosen;
                search_.matchOrdinal = chosenIdx + 1;
                if (act != nullptr) {
                    act->scrollOffset = scrollOffsetToCenter(
                        chosen, totalLines, viewRows, maxScrollOffset);
                    // bug#642：搜索定位也是回看意图（命中在底则仍算贴底）
                    userScrolledUp_ = act->scrollOffset > 0;
                }
            }
        }
    }

    ui.stack("term.root")
        .size(screen.width, screen.height)
        .content([&] {
            // 层 0：容器卡（唯一卡面；need#664 老板令去半透——实色不透底、不漏壁纸。
            // alpha 恒 1，fluid/窗口纱不再透进内容区）。
            ui.rect("term.bg")
                .size(screen.width, screen.height)
                .color(Color{t.colors.surface.r, t.colors.surface.g, t.colors.surface.b,
                             1.0f});

            // 层 0.5：画布底（独立=色板实底；跟随档平时与 term.bg 同色不重复绘制；
            // 子进程 OSC 11 改写过底色时两档都画改写值——bug#667「答=画」，单 rect
            // 即全语义，不做逐格默认底 rect）。
            if (indep || gridBgChild) {
                ui.rect("term.gridbg")
                    .position(0.0f, gridTop)
                    .size(screen.width, bodyH)
                    .color(gridCanvas);
            }

            // 层 0.6：TAB 栏带/网格区分割线
            ui.rect("term.divider")
                .position(0.0f, gridTop - 1.0f)
                .size(screen.width, 1.0f)
                .color(t.colors.borderDefault);

            // 层 1：网格体（逐 run 定位，真实度量；左内边距与 colOf/IME/选区/光标同源）
            const float gridAvailW = std::max(0.0f, screen.width - kTerminalGridPadLeft);
            ui.column("term.body")
                .width(gridAvailW)
                .height(bodyH)
                .margin(kTerminalGridPadLeft, gridTop, 0.0f, 0.0f)
                .content([&] {
                    grid_.compose(
                        ui, frame, sb, act ? act->scrollOffset : 0, gridAvailW, bodyH, gridDark,
                        gridFg, gridDim, gridCanvas, metrics_,
                        [&controller](int idx, std::string& out) {
                            return controller.activeScrollbackLine(idx, out);
                        },
                        [&controller](int idx, std::vector<platform::TerminalCell>& out) {
                            return controller.activeScrollbackCells(idx, out);
                        },
                        layout);
                });
            // resize 量化：激活会话与视口行列不一致时回填（切换会话也自动补 resize）；
            // bug248：pending 首次出现时起计时，由 wantsResize() 的 100ms 去抖统一放行
            if (act != nullptr && layout.rows > 0 &&
                (act->rows != layout.rows || act->cols != layout.cols)) {
                pendingRows_ = layout.rows;
                pendingCols_ = layout.cols;
                if (!pendingTimer_) {
                    pendingSince_ = std::chrono::steady_clock::now();
                    pendingTimer_ = true;
                }
            } else {
                pendingRows_ = 0;
                pendingCols_ = 0;
                pendingTimer_ = false;
            }

            // 层 1.5：内联图片（Kitty graphics / iTerm2 OSC 1337 静态 PNG/JPEG）。
            // zIndex 升序；只画与视口相交的，超出网格部分由容器 scissor 裁掉。
            // Windows 后端默认空实现 → 无图。
            if (act != nullptr && act->handle && layout.rows > 0 && layout.cols > 0) {
                std::vector<platform::TerminalImagePlacement> placements;
                act->handle->imagePlacements(placements);
                if (!placements.empty()) {
                    const int64_t docTop = documentTopLine(
                        controller.activeScrollbackTotalPushedCached(), sb, totalLines,
                        layout.rows, act->scrollOffset);
                    const auto imagePathFor = [this, act](
                                                  const platform::TerminalImagePlacement& p,
                                                  std::shared_ptr<core::render::ImageStream>&
                                                      streamOut) -> std::string {
                        const std::string key =
                            "s" + std::to_string(act->titleNumber) + "_i" +
                            std::to_string(p.imageID) + "_g" +
                            std::to_string(p.generation);
                        const auto streamed = imageStreams_.find(key);
                        if (streamed != imageStreams_.end()) {
                            streamOut = streamed->second;  // raw 像素流（无文件源）
                            return {};
                        }
                        const auto known = imageCachePaths_.find(key);
                        if (known != imageCachePaths_.end()) {
                            if (known->second.empty()) return std::string();  // 不支持的格式
                            std::error_code existsEc;
                            if (std::filesystem::exists(known->second, existsEc)) {
                                return known->second;
                            }
                            imageCachePaths_.erase(known);  // 被 64MB 上限剪掉 → 重写
                        }
                        std::vector<uint8_t> bytes;
                        if (!act->handle->imageBytes(p.imageID, bytes) || bytes.empty()) {
                            imageCachePaths_[key] = std::string();
                            return {};
                        }
                        const char* ext = imageExtensionForMagic(bytes);
                        if (ext != nullptr) {
                            const std::string path = writeImageCacheFile(key, bytes, ext);
                            imageCachePaths_[key] = path;
                            return path;
                        }
                        core::render::ImageFrame frame;
                        if (rawImageToFrame(bytes, p.pixelWidth, p.pixelHeight, frame)) {
                            auto stream =
                                std::make_shared<core::render::ImageStream>();
                            if (stream->submit(std::move(frame))) {
                                imageStreams_[key] = stream;
                                streamOut = stream;
                                imageCachePaths_[key] = std::string();
                                return {};
                            }
                        }
                        imageCachePaths_[key] = std::string();  // 不支持/长度不匹配
                        return {};
                    };
                    ui.stack("term.img.layer")
                        .position(static_cast<float>(kTerminalGridPadLeft), gridTop)
                        .size(gridAvailW, bodyH)
                        .clip(true)
                        .content([&] {
                            for (const auto& p : placements) {
                                const ImagePlacementRect rect = imagePlacementRect(
                                    p, docTop, layout.rows, layout.cols, cellW, cellH,
                                    screen.scale);
                                if (!rect.visible) continue;
                                std::shared_ptr<core::render::ImageStream> stream;
                                const std::string path = imagePathFor(p, stream);
                                if (path.empty() && !stream) continue;
                                const std::string imageId =
                                    "term.img." + std::to_string(act->titleNumber) + "." +
                                    std::to_string(p.imageID) + "." +
                                    std::to_string(p.placementID);
                                if (stream) {
                                    ui.image(imageId)
                                        .position(rect.x, rect.y)
                                        .size(rect.w, rect.h)
                                        .stream(stream)
                                        .build();
                                } else {
                                    ui.image(imageId)
                                        .position(rect.x, rect.y)
                                        .size(rect.w, rect.h)
                                        .source(path)
                                        .build();
                                }
                            }
                        });
                }
            }

            // 选区文档锚定：视口顶的文档绝对行跨帧变化时反向平移选区行，选中内容不随
            // 输出增长 / 回滚 / 裁旧漂移。会话身份变（handle 换、pushed 回退=重启）→ 重建基线。
            if (act != nullptr && layout.rows > 0) {
                const uint64_t pushed = controller.activeScrollbackTotalPushedCached();
                const int64_t docTop =
                    documentTopLine(pushed, sb, totalLines, layout.rows, act->scrollOffset);
                // 身份用 titleNumber（进程内唯一不复用）；重启 = 同 titleNumber 但 pushed 回退
                const bool sameSession =
                    hasDocTop_ && act->titleNumber == lastDocTitleNumber_ &&
                    pushed >= lastDocTotalPushed_;
                if (!sameSession) {
                    input_.clear();  // 旧会话/旧内容的选区跨身份无意义
                    hasSelSig_ = false;
                } else if (!frameReflow && docTop != lastDocTop_ && input_.hasSelection()) {
                    input_.shiftRows(static_cast<int>(lastDocTop_ - docTop));
                }
                if (totalLines > 0 && input_.hasSelection()) {
                    // 裁旧：选区行必须落在现存文档内（不存在的内容不画/不复制）
                    const int startLine =
                        viewportStartLine(totalLines, layout.rows, act->scrollOffset);
                    input_.clipRows(-startLine, totalLines - 1 - startLine);
                    if (input_.hasSelection()) {
                        const uint64_t sig = selectionVisibleSignature(
                            controller, input_, startLine, sb, frame, layout.rows);
                        const int selTop = std::clamp(
                            std::min(input_.anchor().row, input_.head().row), 0,
                            layout.rows - 1);
                        const int selBottom = std::clamp(
                            std::max(input_.anchor().row, input_.head().row), 0,
                            layout.rows - 1);
                        // 文档顶/尺寸/选区行区间都没变（未滚动、未缩放、未改选区）但文本
                        // 变了 = TUI 原地重绘，旧行列已不指向原文 → 清选区，避免复制错内容。
                        if (hasSelSig_ && !frameReflow && docTop == lastDocTop_ &&
                            selTop == lastSelTop_ && selBottom == lastSelBottom_ &&
                            sig != lastSelSig_) {
                            input_.clear();
                            hasSelSig_ = false;
                        } else {
                            lastSelSig_ = sig;
                            lastSelTop_ = selTop;
                            lastSelBottom_ = selBottom;
                            hasSelSig_ = input_.hasSelection();
                        }
                    } else {
                        hasSelSig_ = false;
                    }
                } else {
                    hasSelSig_ = false;
                }
                lastDocTop_ = docTop;
                lastDocTitleNumber_ = act->titleNumber;
                lastDocTotalPushed_ = pushed;
                hasDocTop_ = true;
            }
            // 边缘自动滚屏后文档锚定会整体平移选区行；拖拽端必须钉在边缘行，选区继续增长。
            if (input_.pressing() && dragEdgeDir_ != 0 && layout.rows > 0) {
                input_.moveHead(dragEdgeDir_ < 0 ? 0 : layout.rows - 1, input_.head().col);
            }

            // 行/列 → 逻辑像素（选区/IME/光标共用；真实 cell 度量——bug243/245 错位根因）。
            // bug245：折算后仍是窗口绝对坐标（含侧栏宽 + 标题条带），而 gridTop 是页面局部
            // 常量——先经 Router 页面原点（app_sidebar 每帧写入）落到页面坐标再进 rowOf/colOf
            //（与 todo 拖拽 windowToCompose 同缝）；读一次捕获值，勿在指针回调里现取
            const core::Router* router = ::core::appRouter();
            const float pageOriginX = router != nullptr ? router->pageOriginX() : 0.0f;
            const float pageOriginY = router != nullptr ? router->pageOriginY() : 0.0f;
            const float gridTopV = gridTop;
            const float cellHV = cellH;
            const auto rowOf = [gridTopV, cellHV](double pageY) {
                return static_cast<int>((pageY - gridTopV) / cellHV);
            };
            const auto colOf = [cellW](double pageX) {
                return gridColOf(pageX, cellW, kTerminalGridPadLeft);
            };
            // Press/Release=物理（除 scale），Move=逻辑（input_types.h 契约）——统一折算
            // 到页面坐标再进 rowOf/colOf
            auto toPage = [pageOriginX, pageOriginY](const eui::PointerEvent& e) {
                const double s = e.scale > 0.0 ? static_cast<double>(e.scale) : 1.0;
                const bool physical = e.space != eui::PointerSpace::Logical;
                return std::pair<double, double>(
                    (physical ? e.x / s : e.x) - pageOriginX,
                    (physical ? e.y / s : e.y) - pageOriginY);
            };
            SessionController* ctrl = &controller;

            // 层 4 前置：IME 锚位（bug363 根因）。Runtime::updateImeCursorRect 只
            // 消费「聚焦元素」的 imeRect；bug245 时代的独立锚元素（term.ime.anchor，
            // 无 focusable、从不获焦）是死线——终端聚焦的是本交互层，锚位必须挂在
            // 这里。偏移口径：imeRect 是 element.frame 之上的偏移
            //（runtime_geometry.h imeCursorPixelRect：frame+imeRect 再过变换），
            // term.input frame=(0, gridTop)，光标 cell 页面坐标
            // (ix, gridTop+visRow*cellH) → 偏移 (ix, visRow*cellH)。锚不可见
            //（无会话/光标滚出视口）时落 (0,0)=网格左上角。
            float imeAnchorX = kTerminalGridPadLeft;
            float imeAnchorY = 0.0f;
            if (act != nullptr && !frame.cells.empty() && layout.rows > 0 &&
                layout.cols > 0) {
                const int startLine =
                    viewportStartLine(totalLines, layout.rows, act->scrollOffset);
                const int visRow = (sb + frame.cursorRow) - startLine;
                if (visRow >= 0 && visRow < layout.rows && frame.cursorCol < frame.cols) {
                    const int frameRow = visRow + startLine - sb;
                    const platform::TerminalCell* row =
                        frameRow >= 0 && frameRow < frame.rows
                            ? &frame.cells[static_cast<size_t>(frameRow) * frame.cols]
                            : nullptr;
                    imeAnchorX = gridCellX(cellXOf(row, frame.cols, frame.cursorCol, cellW));
                    imeAnchorY = static_cast<float>(visRow) * cellH;
                    // ImeTrace 段1（bug245 临时诊断，≤30 条；锚改挂 term.input 后
                    // 数值=相对网格偏移，与段2/3 同落 ime-trace.log 对齐阅读）
                    {
                        static int imeTraceN = 0;
                        static int imeTraceFrame = 0;
                        static int lastCr = -1;
                        static int lastCc = -1;
                        static int lastSb = -1;
                        ++imeTraceFrame;
                        const bool changed = frame.cursorRow != lastCr ||
                                             frame.cursorCol != lastCc ||
                                             act->scrollOffset != lastSb;
                        if (imeTraceN < 30 && (changed || imeTraceFrame % 120 == 0)) {
                            ++imeTraceN;
                            lastCr = frame.cursorRow;
                            lastCc = frame.cursorCol;
                            lastSb = act->scrollOffset;
                            char line[192];
                            std::snprintf(line, sizeof(line),
                                          "ImeTrace: src ix=%.1f iy=%.1f cellW=%.2f cellH=%.2f "
                                          "cursorRow=%d cursorCol=%d scrollOffset=%d",
                                          static_cast<double>(imeAnchorX),
                                          static_cast<double>(imeAnchorY),
                                          static_cast<double>(cellW), static_cast<double>(cellH),
                                          frame.cursorRow, frame.cursorCol, act->scrollOffset);
                            eui_ime_trace_log(line);
                        }
                    }
                }
            }

            // M2 Task 2：可视行文本（多击选词/选行用；历史行取文本，屏上行拼 cell 串）
    auto lineTextAtVisibleRow = [ctrl, layout](int r) -> std::string {
        std::string text;
        Session* s = ctrl->active();
        if (s == nullptr) return text;
        const int sbNow = ctrl->activeScrollbackCountCached();
        const int totalNow = sbNow + s->frame.rows;
        const int start = viewportStartLine(totalNow, layout.rows, s->scrollOffset);
        const int line = start + r;
        if (line < sbNow) {
            (void)ctrl->activeScrollbackLine(line, text);
            return text;
        }
        const int fr = line - sbNow;
        if (fr < 0 || fr >= s->frame.rows || s->frame.cells.empty() || s->frame.cols <= 0) {
            return text;
        }
        return rowSliceText(&s->frame.cells[static_cast<size_t>(fr) * s->frame.cols],
                            s->frame.cols, 0, s->frame.cols);
    };

    // 可视行 → 屏幕帧行（回滚行 = -1）。OSC 8 id 只存在于当前屏，不回看。
    auto frameRowAtVisibleRow = [ctrl, layout](int r) -> int {
        Session* s = ctrl->active();
        if (s == nullptr) return -1;
        const int sbNow = ctrl->activeScrollbackCountCached();
        const int totalNow = sbNow + s->frame.rows;
        const int start = viewportStartLine(totalNow, layout.rows, s->scrollOffset);
        const int fr = start + r - sbNow;
        return fr >= 0 && fr < s->frame.rows ? fr : -1;
    };

    // OSC 8 命中：返回真实 URL（空=false）并回填 run 列区间。优先于文本扫描。
    auto hyperlinkAtVisibleRow = [ctrl, this, frameRowAtVisibleRow](
                                     int r, int col, std::string& url, int* runBegin,
                                     int* runEnd) -> bool {
        Session* s = ctrl->active();
        if (s == nullptr || !s->handle || col < 0) return false;
        const int fr = frameRowAtVisibleRow(r);
        if (fr < 0) return false;
        if (!s->handle->rowHyperlinkIDs(fr, hyperlinkIdScratch_)) return false;
        if (col >= static_cast<int>(hyperlinkIdScratch_.size()) ||
            hyperlinkIdScratch_[static_cast<size_t>(col)] == 0) {
            return false;
        }
        std::string found;
        if (!s->handle->hyperlinkAt(fr, col, found) || found.empty()) return false;
        const auto run = hyperlinkRunBounds(hyperlinkIdScratch_, col);
        if (run.second <= run.first) return false;
        url = std::move(found);
        if (runBegin != nullptr) *runBegin = run.first;
        if (runEnd != nullptr) *runEnd = run.second;
        return true;
    };

    // 选区文本提取（P0）：两段映射的实现在 buildSelectionText（页面内复制与 module
    // Cmd+C 兜底同口径）；compose 期视口行列取本帧值。
    auto extractSelection = [ctrl, layout](TerminalInputRouter& input, std::string& out) -> bool {
        return buildSelectionText(*ctrl, input, layout.rows, layout.cols, out);
    };

    // 视口 cell → 应用鼠标上报 cell：回看时映射回屏幕帧行；宽字尾随格回退 lead 列。
    auto reportCellOf = [ctrl, layout](CellPos p) -> CellPos {
        Session* s = ctrl->active();
        if (s == nullptr) return p;
        const int sbn = ctrl->activeScrollbackCountCached();
        const int total = sbn + s->frame.rows;
        const int start = total - layout.rows - s->scrollOffset;
        const int clampRows = std::max(1, s->frame.rows);
        const int fr = std::clamp(start + p.row - sbn, 0, clampRows - 1);
        int fc = std::max(0, p.col);
        if (s->frame.cols > 0 && !s->frame.cells.empty()) {
            fc = mouseReportColumn(
                &s->frame.cells[static_cast<size_t>(fr) * s->frame.cols], s->frame.cols,
                p.col);
        }
        return CellPos{fr, fc};
    };

    // M2 Task 2：选区文本 → 剪贴板（Ctrl+C 与「选即复制」共用同一换算口径）
    auto copySelection = [this, onCopyText, extractSelection]() -> bool {
        std::string sel;
        if (!extractSelection(input_, sel)) return false;
        onCopyText(sel);
        return true;
    };

    // 清屏：向后端发 Ctrl+L（与右键菜单「清屏」同语义），并回底、清选区/角标。
    auto clearScreen = [this, ctrl]() {
        Session* s = ctrl->active();
        if (s == nullptr) return;
        const char formFeed = '\x0c';
        ctrl->writeToActive(reinterpret_cast<const uint8_t*>(&formFeed), 1);
        s->scrollOffset = 0;
        userScrolledUp_ = false;  // bug#642：清屏即回底，不再算回看
        input_.clear();
        dragEdgeDir_ = 0;
        newOutputPending_ = false;
    };

    // 层 2：交互层（IBeam 文本光标，bug243 现象 1；拖选/滚轮/键盘/IME）
            ui.rect("term.input")
                .size(screen.width, bodyH)
                .margin(0.0f, gridTop, 0.0f, 0.0f)
                // IME 锚位（bug363）：挂获焦元素本尊，见上方层 4 前置注释
                .imeRect(imeAnchorX, imeAnchorY, cellW, cellH)
                .color(Color{0, 0, 0, 0.01f})
                // M2 Task 8③：中/右键也要进 onPress/onRelease 才能上报给应用（默认只吃左键）；
                // 本地选区仍在处理函数里只认左键，行为不变。
                .acceptedButtons(eui::PointerButton::Left | eui::PointerButton::Middle |
                                 eui::PointerButton::Right)
                // bug#601：Tab 是终端输入（编码 \t / Shift+Tab 编码 CSI Z），不是焦点
                // 遍历键——tabStop(false) 让框架把裸 Tab 派发给本层 onKeyEvent
                .tabStop(false)
                // M2 Task 8②：指针离开网格 → 撤销链接 Hand 判据（光标回 IBeam）
                .onHover([this](bool hovered) {
                    if (!hovered && (linkHoverHand_ || linkHover_ || !osc8HoverUrl_.empty())) {
                        linkHoverHand_ = false;
                        linkHover_ = false;
                        osc8HoverUrl_.clear();
                        osc8HoverRow_ = -1;
                        osc8HoverCol_ = -1;
                        ::core::platform::requestUiUpdate();
                    }
                })
                .onPress([this, ctrl, toPage, rowOf, colOf, reportCellOf, copySelection,
                          layout, lineTextAtVisibleRow, hyperlinkAtVisibleRow](
                             const eui::PointerEvent& e, const eui::Rect&) {
                    auto [lx, ly] = toPage(e);
                    const CellPos hit{rowOf(ly), colOf(lx)};
                    modShift_ = e.modifiers.shift;
                    hoverRow_ = hit.row;
                    hoverCol_ = hit.col;
                    dragEdgeDir_ = 0;
                    lastEdgeScrollAt_ = std::chrono::steady_clock::time_point{};
                    // M2 Task 8①：Cmd/Ctrl+左键点链接 = 打开（命中即吞事件：不拖选、不报应用）。
                    // 池 BUG-592：OSC 8 命中优先，真实 URL；无 OSC8 回落文本扫描。
                    if (e.modifiers.shortcut() && e.button == eui::PointerButton::Left &&
                        hit.row >= 0 && hit.row < layout.rows) {
                        std::string target;
                        if (!hyperlinkAtVisibleRow(hit.row, hit.col, target, nullptr, nullptr)) {
                            const std::vector<LinkSpan> links =
                                findLinks(lineTextAtVisibleRow(hit.row));
                            if (const LinkSpan* link = linkAtColumn(links, hit.col)) {
                                target = link->target;
                            }
                        }
                        if (!target.empty()) {
                            if (platform::file_open::openPathOrUrl(target).isFail()) {
                                toast_.show("", "无法打开链接：" + target, true);
                            }
                            return;
                        }
                    }
                    // M2 Task 8③：应用请求鼠标上报且未按 Shift → 报按下，不走本地选区。
                    // 有本地选区时的右键是复制手势（见 onContextMenu），不上报，免得
                    // 复制动作漏进 TUI
                    const bool rightClickCopy =
                        e.button == eui::PointerButton::Right && input_.hasSelection();
                    const int reportButton = reportButtonOf(e.button);
                    if (reportButton >= 0 && !rightClickCopy && !e.modifiers.shift &&
                        ctrl->activeMouseReporting()) {
                        const CellPos rc = reportCellOf(hit);
                        ctrl->mouseButtonActive(rc.row, rc.col, reportButton, true);
                        reportedButton_ = reportButton;
                        return;
                    }
                    // 本地选区只认左键（中/右键此前进不来，行为与旧版一致）
                    if (e.button != eui::PointerButton::Left) return;
                    const auto now = std::chrono::steady_clock::now();
                    const double dt =
                        std::chrono::duration<double>(now - lastClickAt_).count();
                    const bool sameCell =
                        hit.row == lastClickPos_.row && hit.col == lastClickPos_.col;
                    clickStreak_ = (sameCell && dt < 0.4)
                                       ? std::min(3, clickStreak_ + 1)
                                       : 1;
                    lastClickAt_ = now;
                    lastClickPos_ = hit;
                    // Shift+点击：有选区时把头部延伸到点击处（终端惯例）
                    if (e.modifiers.shift && input_.hasSelection()) {
                        // Shift+点击：尾部延伸到落点（dragTo 只在拖动中有效，用 selectRange）
                        input_.selectRange(input_.anchor(), hit);
                        (void)copySelection();
                        return;
                    }
                    // 三击整行 / 双击选词（选完即复制，与「选即复制」一致）
                    if (clickStreak_ >= 3) {
                        // 整行 = 终端列宽（frame.cols），不是可视列（窗口窄于 PTY 时
                        // 只选半行）；跨换行续行合并需要后端 wrap 标志，接口未暴露。
                        Session* s3 = ctrl->active();
                        const int lastCol = logicalLineLastColumn(
                            s3 != nullptr ? s3->frame.cols : 0, layout.cols);
                        input_.selectRange({hit.row, 0}, {hit.row, lastCol});
                        (void)copySelection();
                        return;
                    }
                    if (clickStreak_ == 2) {
                        const std::string text = lineTextAtVisibleRow(hit.row);
                        const auto bounds = wordBoundsAt(text, hit.col);
                        input_.selectRange({hit.row, bounds.first},
                                           {hit.row, std::max(bounds.first, bounds.second - 1)});
                        (void)copySelection();
                        return;
                    }
                    input_.press(hit);
                })
                .onMove([this, ctrl, toPage, rowOf, colOf, reportCellOf, layout,
                         lineTextAtVisibleRow, hyperlinkAtVisibleRow](
                            const eui::PointerEvent& e, const eui::Rect&) {
                    auto [lx, ly] = toPage(e);  // Move 已是逻辑，仅补页面原点（bug245）
                    const int row = rowOf(ly);
                    const int col = colOf(lx);
                    modShift_ = e.modifiers.shift;
                    hoverRow_ = row;
                    hoverCol_ = col;
                    // M2 Task 8②：悬停链接 → 下划线；按住快捷修饰键 → Hand 光标。
                    // 池 BUG-592：OSC 8 命中优先（下划线盖整个 run、点击用真实 URL），
                    // 无 OSC8 回落文本扫描（行为不变）。
                    bool hoverLink = false;
                    bool hand = false;
                    std::string osc8Url;
                    int osc8Begin = 0;
                    int osc8End = 0;
                    if (row >= 0 && row < layout.rows) {
                        bool osc8Hit = hyperlinkAtVisibleRow(row, col, osc8Url, &osc8Begin,
                                                             &osc8End);
                        if (!osc8Hit) {
                            const std::vector<LinkSpan> links =
                                findLinks(lineTextAtVisibleRow(row));
                            hoverLink = linkAtColumn(links, col) != nullptr;
                        }
                        hand = (osc8Hit || hoverLink) && e.modifiers.shortcut();
                    }
                    const bool anyHover = hoverLink || !osc8Url.empty();
                    const bool hoverChanged =
                        anyHover != linkHover_ ||
                        (anyHover && (row != hoverLinkRow_ || col != hoverLinkCol_)) ||
                        osc8Url != osc8HoverUrl_;
                    linkHover_ = anyHover;
                    hoverLinkRow_ = anyHover ? row : -1;
                    hoverLinkCol_ = anyHover ? col : -1;
                    osc8HoverUrl_ = osc8Url;
                    osc8HoverRow_ = osc8Url.empty() ? -1 : row;
                    osc8HoverCol_ = osc8Url.empty() ? -1 : col;
                    osc8HoverBegin_ = osc8Url.empty() ? 0 : osc8Begin;
                    osc8HoverEnd_ = osc8Url.empty() ? 0 : osc8End;
                    if (hoverChanged || hand != linkHoverHand_) {
                        linkHoverHand_ = hand;
                        ::core::platform::requestUiUpdate();
                    }
                    // M2 Task 8③：应用请求鼠标（未按 Shift）→ 上行移动（含左键按下态），
                    // 不做本地拖选。返回 false：上报不改本地视觉态，不必为此每帧重绘
                    if (!e.modifiers.shift && ctrl->activeMouseReporting()) {
                        dragEdgeDir_ = 0;
                        const CellPos rc = reportCellOf({row, col});
                        ctrl->mouseMoveActive(rc.row, rc.col,
                                              e.buttons.contains(eui::PointerButton::Left));
                        return false;
                    }
                    if (!input_.pressing()) {
                        dragEdgeDir_ = 0;
                        return false;
                    }
                    dragEdgeDir_ = dragEdgeDirection(row, layout.rows);
                    const int clampedRow = std::clamp(row, 0, std::max(0, layout.rows - 1));
                    input_.dragTo({clampedRow, col});
                    return true;
                })
                .onRelease([this, ctrl, toPage, rowOf, colOf, reportCellOf, copySelection](
                               const eui::PointerEvent& e, const eui::Rect&) {
                    auto [lx, ly] = toPage(e);
                    const int row = rowOf(ly);
                    const int col = colOf(lx);
                    modShift_ = e.modifiers.shift;
                    hoverRow_ = row;
                    hoverCol_ = col;
                    // M2 Task 8③：与 press 配对——按下已上报该键则抬起必上报（即便此刻按了
                    // Shift，否则应用会卡在按下态）；未上报过的键不凭空发 release
                    const int reportButton = reportButtonOf(e.button);
                    if (reportButton >= 0 && reportedButton_ == reportButton) {
                        const CellPos rc = reportCellOf({row, col});
                        ctrl->mouseButtonActive(rc.row, rc.col, reportButton, false);
                        reportedButton_ = -1;
                        dragEdgeDir_ = 0;
                        return;
                    }
                    if (e.button != eui::PointerButton::Left) return;
                    dragEdgeDir_ = 0;
                    lastEdgeScrollAt_ = std::chrono::steady_clock::time_point{};
                    if (!input_.pressing()) return;
                    input_.release({row, col});
                    // M2 Task 2：选即复制（默认开，不加设置项）——拖选结束即写剪贴板
                    if (input_.hasSelection()) (void)copySelection();
                })
                .onContextMenu([this, ctrl](const eui::PointerEvent& ev,
                                            const eui::Rect&) {
                    // 应用请求鼠标（未按 Shift）→ 右键归应用；本地菜单走 Shift+右键
                    // 有本地选区时右键也弹菜单且保留选区，使菜单「复制」项真实可用。
                    if (!input_.hasSelection() && !ev.modifiers.shift &&
                        ctrl->activeMouseReporting()) {
                        return;
                    }
                    const ::core::Router* router = ::core::appRouter();
                    const core::MenuAnchor a = terminalMenuAnchorForPointer(
                        ev.x, ev.y, ev.space != eui::PointerSpace::Logical, ev.scale,
                        router ? router->pageOriginX() : 0.0f,
                        router ? router->pageOriginY() : 0.0f);
                    ctxMenuX_ = a.x;
                    ctxMenuY_ = a.y;
                    ctxMenuOpen_ = true;
                })
                .onScroll([this, ctrl, reportCellOf, maxScrollOffset](const core::ScrollEvent& e) {
                    Session* s = ctrl->active();
                    if (s == nullptr) return;
                    // M2 Task 8③：应用请求鼠标（未按 Shift）→ 滚轮报 4(上)/5(下) 按下+抬起，
                    // 不走本地回看。ScrollEvent 不带修饰键，Shift 位取最近一次键盘/指针事件；
                    // 上报坐标取指针最近所在 cell（滚轮事件本身无坐标）
                    if (!modShift_ && ctrl->activeMouseReporting()) {
                        const int button = e.y > 0.0 ? 4 : (e.y < 0.0 ? 5 : -1);
                        if (button < 0) return;
                        const CellPos rc = reportCellOf({hoverRow_, hoverCol_});
                        ctrl->mouseButtonActive(rc.row, rc.col, button, true);
                        ctrl->mouseButtonActive(rc.row, rc.col, button, false);
                        return;
                    }
                    // 池#364 根因：y 是档位不是像素（滚轮换算/余数/清选区在路由组件内）
                    s->scrollOffset =
                        input_.scrollBy(static_cast<float>(e.y), s->scrollOffset,
                                        maxScrollOffset);
                    // bug#642：滚轮是回看意图的唯一直接来源；滚回底即解除，
                    // 之后新输出重新贴底（不再需要用户手滚）。
                    userScrolledUp_ = s->scrollOffset > 0;
                })
                .onKeyEvent([this, ctrl, onKeyBytes, copySelection, clearScreen, settingsPtr,
                             layout, maxScrollOffset](const eui::KeyEvent& e) {
                    modShift_ = e.modifiers.shift;  // 滚轮路由用（ScrollEvent 不带修饰键）
                    if (!e.isDown()) return false;
                    // P1-2 (#534)：右键菜单打开且画布持焦点时，Esc 必须在此先拦截关闭，
                    // 否则落到 encodeKey 会把 \x1b 误发进终端。
                    if (e.key == eui::InputKey::Escape && (ctxMenuOpen_ || ctxTabMenuOpen_)) {
                        ctxMenuOpen_ = false;
                        ctxTabMenuOpen_ = false;
                        return true;
                    }
                    // bug#644④：搜索条开着时 Esc 收起。焦点可在搜索框或网格任一处，
                    // 两路都必须能关——旧实现只有输入框获焦才收，实际关不掉。
                    if (e.key == eui::InputKey::Escape && search_.open) {
                        closeSearchBar();
                        return true;
                    }
                    // M2 Task 2：字号快捷缩放 Cmd/Ctrl + = / - / 0（0=恢复默认）
                    if (e.modifiers.shortcut() && !e.modifiers.alt) {
                        if (e.key == eui::InputKey::Equal ||
                            e.key == eui::InputKey::NumpadAdd) {
                            if (onFontSize_) onFontSize_(1);
                            return true;
                        }
                        if (e.key == eui::InputKey::Minus ||
                            e.key == eui::InputKey::NumpadSubtract) {
                            if (onFontSize_) onFontSize_(-1);
                            return true;
                        }
                        if (e.key == eui::InputKey::Digit0 ||
                            e.key == eui::InputKey::Numpad0) {
                            if (onFontSize_) onFontSize_(0);
                            return true;
                        }
                    }
                    // 全选：mac Cmd+A；Windows Ctrl+Shift+A（Ctrl+A 是 readline 行首，不劫持）。
                    // 覆盖历史+屏幕：行号相对视口顶故可为负，绘制/复制已按 total 截断。
                    {
                        const bool macConv = !platform::terminalKeyConventions().ctrlCIsCopy;
                        const bool selectAllKey =
                            macConv ? (e.modifiers.super && !e.modifiers.control &&
                                       !e.modifiers.alt && e.key == eui::InputKey::A)
                                    : (e.modifiers.control && e.modifiers.shift &&
                                       !e.modifiers.alt && e.key == eui::InputKey::A);
                        if (selectAllKey) {
                            Session* s = ctrl->active();
                            const int sbNow = ctrl->activeScrollbackCountCached();
                            const int total = s != nullptr ? sbNow + s->frame.rows : 0;
                            const int startLine =
                                s != nullptr
                                    ? viewportStartLine(total, layout.rows, s->scrollOffset)
                                    : 0;
                            input_.selectAll(startLine, total, layout.cols);
                            return true;
                        }
                    }
                    // OSC 133：Cmd+Shift+↑/↓（win=Ctrl+Shift）跳上/下一命令并居中。
                    // 无记录不劫持（方向键原样进 shell）；有记录但该方向无命令则吞掉。
                    {
                        const bool macConv = !platform::terminalKeyConventions().ctrlCIsCopy;
                        const bool jumpMod = macConv ? e.modifiers.super : e.modifiers.control;
                        if (e.modifiers.shift && jumpMod && !e.modifiers.alt &&
                            (e.key == eui::InputKey::Up || e.key == eui::InputKey::Down)) {
                            if (commandRecords_.empty()) return false;
                            jumpToCommand(*ctrl, e.key == eui::InputKey::Up ? -1 : 1,
                                          layout.rows, maxScrollOffset);
                            return true;
                        }
                    }
                    // M2 Task 2：Shift+PageUp/PageDown 回看一页（终端惯例）
                    if (e.modifiers.shift &&
                        (e.key == eui::InputKey::PageUp ||
                         e.key == eui::InputKey::PageDown)) {
                        Session* s = ctrl->active();
                        if (s == nullptr) return false;
                        const int page = std::max(1, layout.rows > 1 ? layout.rows - 1 : layout.rows);
                        const int delta = e.key == eui::InputKey::PageUp ? page : -page;
                        s->scrollOffset = std::clamp(s->scrollOffset + delta, 0,
                                                     maxScrollOffset);
                        userScrolledUp_ = s->scrollOffset > 0;  // bug#642
                        input_.clear();
                        return true;
                    }
                    // 清屏 / 滚到顶·底：mac Cmd+K / Cmd+Home·End；Windows Ctrl+Shift 变体
                    //（Ctrl+K/Home/End 是 shell 编辑键，不劫持）。
                    {
                        const bool macConv = !platform::terminalKeyConventions().ctrlCIsCopy;
                        const auto has = [&](eui::InputKey k) {
                            return macConv ? (e.modifiers.super && !e.modifiers.control &&
                                              !e.modifiers.alt && e.key == k)
                                           : (e.modifiers.control && e.modifiers.shift &&
                                              !e.modifiers.alt && e.key == k);
                        };
                        if (has(eui::InputKey::K)) {
                            clearScreen();
                            return true;
                        }
                        if (has(eui::InputKey::Home) || has(eui::InputKey::End)) {
                            Session* s = ctrl->active();
                            if (s == nullptr) return true;
                            s->scrollOffset = e.key == eui::InputKey::Home
                                                  ? maxScrollOffset
                                                  : 0;
                            userScrolledUp_ = s->scrollOffset > 0;  // bug#642
                            input_.clear();
                            newOutputPending_ = false;
                            return true;
                        }
                    }
                    // M2 Task 2：Cmd/Ctrl+F 开搜索条（页面在模块之前收到键；开着的面板里
                    // 不抢 F——输入框自己有文本编辑语义）
                    if (e.modifiers.shortcut() && !e.modifiers.alt && e.key == eui::InputKey::F) {
                        openSearchBar();
                        return true;
                    }
                    // need#511：⌘T/Ctrl+T 必须先吞，否则 encodeKey 会把它变成 \x14 送给 shell
                    if (e.modifiers.shortcut() && !e.modifiers.alt && e.key == eui::InputKey::T) {
                        (void)startNewSession(*ctrl, *settingsPtr);
                        return true;
                    }
                    // mac 惯例下 Cmd+C 是本页复制主键（Ctrl+C 恒中断）；有选区即复制并吞，
                    // 无选区放行（不编译成中断）。提取失败也吞，不得漏进 shell。
                    if (e.modifiers.super && e.key == eui::InputKey::C &&
                        input_.hasSelection()) {
                        (void)copySelection();
                        return true;
                    }
                    // Ctrl+C 二象性（技术卡 v2 决策 4/§5）：win 惯例且选区非空 → 复制并吞
                    // 事件；无选区/mac 惯例 → keyencoder 语义（\x03 中断）。
                    // P0：有选区但提取失败也必须吞（复制不得落回 \x03 变中断）。
                    if (e.modifiers.control && e.key == eui::InputKey::C) {
                        std::string bytes;
                        if (terminal::encodeCtrlC(platform::terminalKeyConventions(),
                                                  input_.hasSelection(), e.modifiers.shift, bytes)) {
                            (void)copySelection();
                            return true;
                        }
                        if (!bytes.empty()) {
                            onKeyBytes(reinterpret_cast<const uint8_t*>(bytes.data()),
                                       static_cast<int32_t>(bytes.size()));
                            return true;
                        }
                        return false;
                    }
                    // bug#569：粘贴主键在此吞掉（return true、零字节）。EUI pasteText
                    // 通道（queueKeyInput 读剪贴板 → onTextInput）已把粘贴文本单独送达；
                    // 若放行会落进 encodeKey 的 C0 分支把 Ctrl+V 编成 \x16（SYN）误发
                    // 进 PTY——bash 里是 quoted-insert，会吞掉粘贴流的首个 \x1b 造成
                    // 「看似无输入/乱码」。mac 的 Cmd+V 走 super 门禁本就不编键流，
                    // 此闸对 mac 只是吞掉空事件（EUI 粘贴通道行为不变）。
                    if (e.modifiers.shortcut() && !e.modifiers.alt &&
                        e.key == eui::InputKey::V) {
                        return true;
                    }
                    std::string bytes;
                    if (terminal::encodeKey(e.key, e.modifiers, bytes)) {
                        ctrl->writeToActive(reinterpret_cast<const uint8_t*>(bytes.data()),
                                            static_cast<int32_t>(bytes.size()));
                        return true;
                    }
                    return false;
                })
                .onTextInput([this, onTextInput](const eui::TextInputEvent& e) {
                    if (!e.text.empty()) onTextInput(e.text, false);
                    if (!e.pasteText.empty()) (void)requestPaste(e.pasteText);
                })
                // IBeam 必须在全部 on* 绑定之后设置——dsl 的交互绑定会把 cursor 置
                // Hand（dsl.h on* 通道），后设覆盖先设（bug243 现象 1 根修）。
                // M2 Task 8②：悬停链接 + 快捷修饰键时 Hand（linkHoverHand_ 由 onMove 维护）
                .cursor(linkHoverHand_ ? eui::CursorShape::Hand : eui::CursorShape::IBeam);

            // 层 3：选区高亮 rects（primary α0.30 暗 / α0.18 亮；列→像素按 width 折算）。
            // P0：历史/屏幕两段同一映射（与 copySelection 同口径）；历史行无 cell 数组，
            // 按文本显示列折算像素（与 gridCellX/cellSpanOf 的列宽口径一致）。
            if (input_.hasSelection() && act != nullptr && layout.rows > 0) {
                const int top = std::min(input_.anchor().row, input_.head().row);
                const int bottom = std::max(input_.anchor().row, input_.head().row);
                // bug#644②：搜索条开着且查询为空时淡化选区带。原来选区带与搜索命中带
                // 同色同强，「空查询 + 拖选残留」会被读成两条命中行。
                const bool searchOpenEmpty = search_.open && search_.query.empty();
                const float selAlpha = searchOpenEmpty ? (t.isDark ? 0.10f : 0.06f)
                                                       : (t.isDark ? 0.30f : 0.18f);
                const int startLine = viewportStartLine(totalLines, layout.rows, act->scrollOffset);
                for (int r = std::max(top, 0); r <= bottom && r < layout.rows; r++) {
                    const int c0 = (r == top)
                                       ? std::min(input_.anchor().col, input_.head().col)
                                       : 0;
                    const int c1 =
                        (r == bottom)
                            ? std::max(input_.anchor().col, input_.head().col)
                            : std::max(1, layout.cols);
                    if (c1 <= c0) continue;
                    const int global = startLine + r;
                    float x = 0.0f;
                    float w = 0.0f;
                    if (global < sb) {
                        std::string text;
                        if (!controller.activeScrollbackLine(global, text)) continue;
                        const int x0 = textDisplayColumns(sliceTextColumns(text, 0, c0 - 1));
                        const int x1 = textDisplayColumns(sliceTextColumns(text, 0, c1));
                        w = static_cast<float>(std::max(0, x1 - x0)) * cellW;
                        if (w <= 0.0f) continue;
                        x = gridCellX(static_cast<float>(x0) * cellW);
                    } else {
                        const int frameRow = global - sb;
                        if (frameRow < 0 || frameRow >= frame.rows || frame.cells.empty() ||
                            frame.cols <= 0) {
                            continue;
                        }
                        const platform::TerminalCell* row =
                            &frame.cells[static_cast<size_t>(frameRow) * frame.cols];
                        x = gridCellX(cellXOf(row, frame.cols, c0, cellW));
                        w = cellSpanOf(row, frame.cols, c0, c1, cellW);
                    }
                    ui.rect("term.sel." + std::to_string(r))
                        .position(x, gridTop + static_cast<float>(r) * cellH)
                        .size(w, cellH)
                        .color(Color{t.colors.primary.r, t.colors.primary.g, t.colors.primary.b,
                                     selAlpha});
                }
            }

            // 层 3.5：光标（Running 且光标在可视区；块/竖线/下划线 + 闪烁 1100ms 阶跃。
            // 输出活跃窗口内暂停闪烁（恒亮）；块光标下的字符用画布底反色重绘，不被盖没。
            // 光标闪烁不碰 IME 锚位——锚已并入 term.input.imeRect（bug363））
            if (act != nullptr && act->state == SessionState::Running && !frame.cells.empty() &&
                frame.cols > 0 && layout.rows > 0) {
                const int visRow = (sb + frame.cursorRow) -
                                   viewportStartLine(totalLines, layout.rows, act->scrollOffset);
                if (visRow >= 0 && visRow < layout.rows && frame.cursorCol < frame.cols) {
                    const int frameRow = std::min(frame.cursorRow, frame.rows - 1);
                    const platform::TerminalCell* crow =
                        &frame.cells[static_cast<size_t>(frameRow) * frame.cols];
                    const bool phaseOn = (nowMs / kCursorBlinkMs) % 2 == 0;
                    const bool blinkOn = cursorBlinkVisible(phaseOn, nowMs, lastOutputAtMs_);
                    if (blinkOn) {
                        const float curX = gridCellX(
                            cellXOf(crow, frame.cols, frame.cursorCol, cellW));
                        const float curY = gridTop + static_cast<float>(visRow) * cellH;
                        // 独立色板用色板光标实色（render.js PALETTES.cursor）；
                        // FollowApp 保持主题字色 α0.85
                        const Color curColor =
                            indep ? paletteCursor(gridDark)
                                  : Color{t.colors.textPrimary.r, t.colors.textPrimary.g,
                                          t.colors.textPrimary.b, 0.85f};
                        switch (settings.cursorStyle) {
                            case TerminalCursorStyle::Bar:
                                ui.rect("term.cursor")
                                    .position(curX, curY)
                                    .size(std::max(2.0f, cellW * 0.12f), cellH)
                                    .color(curColor);
                                break;
                            case TerminalCursorStyle::Underline: {
                                const float barH = std::max(2.0f, cellH * 0.10f);
                                ui.rect("term.cursor")
                                    .position(curX, curY + cellH - barH)
                                    .size(cellW, barH)
                                    .color(curColor);
                                break;
                            }
                            case TerminalCursorStyle::Block:
                            default: {
                                const int glyphCol = std::min(frame.cursorCol, frame.cols - 1);
                                const int wCells =
                                    std::max(1, std::min(2, static_cast<int>(
                                                               crow[glyphCol].width)));
                                const float curW = static_cast<float>(wCells) * cellW;
                                ui.rect("term.cursor")
                                    .position(curX, curY)
                                    .size(curW, cellH)
                                    .color(curColor);
                                // 反色：块面上重绘字符（空格/空 cell 无需重绘）
                                const std::string glyph = rowSliceText(
                                    crow, frame.cols, glyphCol, glyphCol + 1);
                                if (!glyph.empty() && glyph != " ") {
                                    ui.text("term.cursor.glyph")
                                        .position(curX, curY)
                                        .size(curW, cellH)
                                        .text(glyph)
                                        .fontFamily(settings.fontFamily.empty()
                                                        ? std::string("monospace")
                                                        : settings.fontFamily)
                                        .fontSize(static_cast<float>(settings.fontSize))
                                        .color(gridCanvas)
                                        .verticalAlign(eui::VerticalAlign::Center);
                                }
                                break;
                            }
                        }
                    }
                }
            }

            // （层 4：IME 锚定已并入 term.input 的 .imeRect——bug363：独立锚元素
            // 从不获焦，updateImeCursorRect 只认聚焦元素，等于死线；计算与
            // ImeTrace 段1随迁至 term.input 前，见「层 4 前置」块。）

            // 层 3.6（池#365）：搜索命中行高亮带（当前命中可见时；带色比选区轻一档，
            // 与选区叠加不冲突）。行号 → 可视行换算与选区/光标同口径（startLine 式）。
            if (search_.open && search_.matchLine >= 0 && act != nullptr &&
                layout.rows > 0) {
                const int startLine =
                    viewportStartLine(totalLines, layout.rows, act->scrollOffset);
                const int v = search_.matchLine - startLine;
                if (v >= 0 && v < layout.rows) {
                    ui.rect("term.search.hit")
                        .position(0.0f, gridTop + static_cast<float>(v) * cellH)
                        .size(screen.width, cellH)
                        .color(Color{t.colors.primary.r, t.colors.primary.g,
                                     t.colors.primary.b, t.isDark ? 0.22f : 0.14f})
                        .build();
                }
            }

            // 层 3.7（M2 Task 2）：命中子串高亮——逐可视行找 needle 的列区间画底色块。
            // 历史行无 cell 数组，按显示宽折算列（findMatchColumns 同一口径）。
            if (search_.open && !search_.query.empty() && act != nullptr && layout.rows > 0) {
                const int startLine =
                    viewportStartLine(totalLines, layout.rows, act->scrollOffset);
                std::string lineText;
                for (int r = 0; r < layout.rows; ++r) {
                    const int line = startLine + r;
                    lineText.clear();
                    if (line < sb) {
                        (void)controller.activeScrollbackLine(line, lineText);
                    } else {
                        const int frameRow = line - sb;
                        if (frameRow < 0 || frameRow >= frame.rows || frame.cells.empty()) continue;
                        lineText = rowSliceText(
                            &frame.cells[static_cast<size_t>(frameRow) * frame.cols],
                            frame.cols, 0, frame.cols);
                    }
                    const auto spans = findMatchColumns(lineText, search_.query,
                                                        search_.caseSensitive,
                                                        search_.regexMode);
                    for (size_t k = 0; k < spans.size(); ++k) {
                        const float x = gridCellX(static_cast<float>(spans[k].colBegin) * cellW);
                        const float w =
                            static_cast<float>(spans[k].colEnd - spans[k].colBegin) * cellW;
                        ui.rect("term.search.m" + std::to_string(r) + "_" + std::to_string(k))
                            .position(x, gridTop + static_cast<float>(r) * cellH)
                            .size(w, cellH)
                            .color(Color{t.colors.warning.r, t.colors.warning.g,
                                         t.colors.warning.b, t.isDark ? 0.34f : 0.24f});
                    }
                }
            }

            // 层 3.75（bug#644①）：OSC 8 链接恒态下划线。链接与正文同色同字重时，
            // 可点性完全看不出来（hover 手势/tooltip 没人会去试）。屏内每行按 id 掩码
            // 画 1px 下划线；回滚行无 id（后端只报屏内）。无链接零绘制。
            // shortcut: 每帧每可见行一次 rowHyperlinkIDs（mac 桥读帧快照，≈40 次边界
            // 调用/帧）；要省就等后端出整屏批量接口再换，别在页面里加帧内缓存。
            if (act != nullptr && act->handle && layout.rows > 0) {
                for (int r = 0; r < layout.rows; r++) {
                    const int fr = frameRowAtVisibleRow(r);
                    if (fr < 0 || !act->handle->rowHyperlinkIDs(fr, hyperlinkIdScratch_)) {
                        continue;
                    }
                    const auto runs = hyperlinkRuns(hyperlinkIdScratch_);
                    for (size_t k = 0; k < runs.size(); k++) {
                        const int begin = std::max(0, runs[k].first);
                        const int end = std::min(layout.cols, runs[k].second);
                        if (end <= begin) continue;
                        ui.rect("term.link.band." + std::to_string(r) + "_" +
                                std::to_string(k))
                            .position(gridCellX(static_cast<float>(begin) * cellW),
                                      gridTop + static_cast<float>(r) * cellH + cellH - 1.0f)
                            .size(static_cast<float>(end - begin) * cellW, 1.0f)
                            .color(gridFg);
                    }
                }
            }

            // 层 3.8：悬停链接下划线（1px，链接色）。OSC 8 命中优先，下划线盖整个 run；
            // 无 OSC8 回落文本扫描（命中区按当前帧文本重算——内容变了就自然不画）。
            // OSC8 命中每帧重验：滚动/原地重绘后 URL 或 run 变了立即更新或清除。
            if (!osc8HoverUrl_.empty()) {
                std::string liveUrl;
                int liveBegin = 0;
                int liveEnd = 0;
                if (!hyperlinkAtVisibleRow(osc8HoverRow_, osc8HoverCol_, liveUrl, &liveBegin,
                                          &liveEnd)) {
                    osc8HoverUrl_.clear();
                    osc8HoverRow_ = -1;
                    osc8HoverCol_ = -1;
                    linkHover_ = false;
                    hoverLinkRow_ = -1;
                    hoverLinkCol_ = -1;
                } else {
                    osc8HoverUrl_ = std::move(liveUrl);
                    osc8HoverBegin_ = liveBegin;
                    osc8HoverEnd_ = liveEnd;
                }
            }
            if (!osc8HoverUrl_.empty() && osc8HoverRow_ >= 0 &&
                osc8HoverRow_ < layout.rows && osc8HoverEnd_ > osc8HoverBegin_) {
                const int begin = std::max(0, osc8HoverBegin_);
                const int end = std::min(layout.cols, osc8HoverEnd_);
                if (end > begin) {
                    ui.rect("term.link.underline")
                        .position(gridCellX(static_cast<float>(begin) * cellW),
                                  gridTop + static_cast<float>(osc8HoverRow_) * cellH +
                                      cellH - 1.0f)
                        .size(static_cast<float>(end - begin) * cellW, 1.0f)
                        .color(t.colors.primaryText);
                }
            } else if (linkHover_ && hoverLinkRow_ >= 0 && hoverLinkRow_ < layout.rows &&
                       act != nullptr && layout.rows > 0) {
                const int startLine =
                    viewportStartLine(totalLines, layout.rows, act->scrollOffset);
                const int line = startLine + hoverLinkRow_;
                std::string lineText;
                if (line < sb) {
                    (void)controller.activeScrollbackLine(line, lineText);
                } else {
                    const int frameRow = line - sb;
                    if (frameRow >= 0 && frameRow < frame.rows && !frame.cells.empty() &&
                        frame.cols > 0) {
                        lineText = rowSliceText(
                            &frame.cells[static_cast<size_t>(frameRow) * frame.cols],
                            frame.cols, 0, frame.cols);
                    }
                }
                const auto links = findLinks(lineText);
                if (const LinkSpan* link = linkAtColumn(links, hoverLinkCol_)) {
                    ui.rect("term.link.underline")
                        .position(gridCellX(static_cast<float>(link->colBegin) * cellW),
                                  gridTop + static_cast<float>(hoverLinkRow_) * cellH +
                                      cellH - 1.0f)
                        .size(static_cast<float>(link->colEnd - link->colBegin) * cellW,
                              1.0f)
                        .color(t.colors.primaryText);
                }
            }

            // 层 3.9：OSC 8 悬停提示小卡（链接上方；越界自动翻到下方并夹在网格内）。
            // 无事件处理器 = 不抢指针命中。
            if (!osc8HoverUrl_.empty() && osc8HoverRow_ >= 0 &&
                osc8HoverRow_ < layout.rows) {
                const std::string tip = hyperlinkTooltipText(osc8HoverUrl_);
                const float tipFont = core::theme::scaled(12.0f);
                const float tipW =
                    std::min(screen.width - 8.0f,
                             ui_kit::cachedTextWidth(tip, tipFont, 400.0f) + 16.0f);
                const float tipH = 22.0f;
                const float rowTop = gridTop + static_cast<float>(osc8HoverRow_) * cellH;
                float tipX = gridCellX(static_cast<float>(std::max(0, osc8HoverBegin_)) * cellW);
                float tipY = rowTop - tipH - 4.0f;
                if (tipY < gridTop + 2.0f) tipY = rowTop + cellH + 4.0f;
                tipX = std::clamp(tipX, 4.0f, std::max(4.0f, screen.width - tipW - 4.0f));
                tipY = std::clamp(tipY, gridTop + 2.0f,
                                  std::max(gridTop + 2.0f, screen.height - tipH - 4.0f));
                ui.rect("term.link.tip.bg")
                    .position(tipX, tipY)
                    .size(tipW, tipH)
                    .radius(6.0f)
                    .color(t.colors.surfaceElevated)
                    .border(1.0f, t.colors.borderDefault);
                ui.text("term.link.tip.text")
                    .position(tipX + 8.0f, tipY)
                    .size(std::max(0.0f, tipW - 16.0f), tipH)
                    .text(tip)
                    .fontSize(tipFont)
                    .color(t.colors.textPrimary)
                    .verticalAlign(eui::VerticalAlign::Center);
            }

            // 新输出角标（回看中输出到达）：点击回底。压在网格/选区之上、滚动条之下。
            if (newOutputPending_ && act != nullptr && act->scrollOffset > 0) {
                const float bw = 116.0f;
                const float bh = 30.0f;
                const float bx = std::max(8.0f, screen.width - bw - 24.0f);
                const float by = gridTop + bodyH - bh - 12.0f;
                SessionController* ctrlBadge = &controller;
                ui.rect("term.newoutput.bg")
                    .position(bx, by)
                    .size(bw, bh)
                    .radius(999.0f)
                    .color(t.colors.primary)
                    .onClick([this, ctrlBadge]() {
                        if (Session* s = ctrlBadge->active()) s->scrollOffset = 0;
                        newOutputPending_ = false;
                        userScrolledUp_ = false;  // bug#642：角标点击＝回看结束
                        ::core::platform::requestUiUpdate();
                    });
                ui.text("term.newoutput.label")
                    .position(bx, by)
                    .size(bw, bh)
                    .text("↓ 新输出")
                    .fontSize(core::theme::scaled(12.0f))
                    .color(t.colors.onPrimary)
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .verticalAlign(eui::VerticalAlign::Center);
            }

            // 视觉铃：整网格区轻闪一拍（低频唤醒的下一帧熄灭）。
            if (bellFlashUntilMs_ > nowMs) {
                ui.rect("term.bell.flash")
                    .position(0.0f, gridTop)
                    .size(screen.width, bodyH)
                    .color(Color{t.colors.primary.r, t.colors.primary.g, t.colors.primary.b,
                                 0.08f});
            }

            // 层 4（池#364）：终端域滚动条——回看 affordance。范围裁决：bug188
            // 「滚动条视觉全无」覆盖侧栏/设置面板等既定域，终端网格是回看操作域、
            // 滚动条保留（老板 2026-11-19 报缺）。语义换算：scrollState 偏移=距顶
            // 像素，网格回滚 scrollOffset=距底行数；viewport=可视行×cellH、
            // content=总行×cellH（与网格 start 同口径，含 0 钳制）。压在 term.input
            // 之上（后序即上层）：滚轮命中条区走 scrollState（step=3 行/档，与网格
            // 层同速），命中网格走 term.input onScroll；thumb 拖拽经 onChange 回写
            // 会话回滚偏移。无溢出（总行≤可视行）不建条。
            if (act != nullptr && layout.rows > 0 && totalLines > layout.rows) {
                const float viewportPx = static_cast<float>(layout.rows) * cellH;
                const float contentPx = static_cast<float>(totalLines) * cellH;
                const float maxEui = std::max(0.0f, contentPx - viewportPx);
                const float euiOffset =
                    std::clamp(static_cast<float>(viewportStartLine(
                                   totalLines, layout.rows, act->scrollOffset)) *
                                   cellH,
                               0.0f, maxEui);
                const int maxOff = maxScrollOffset;
                const float barW = core::theme::componentTokens(t).metrics.control.scrollbar;
                SessionController* ctrlBar = &controller;
                components::scroll(ui, "term.grid.scroll")
                    .position(screen.width - barW, gridTop)
                    .size(barW, bodyH)
                    .viewport(viewportPx)
                    .content(contentPx)
                    .offset(euiOffset)
                    .step(cellH * kWheelLinesPerNotch)
                    .theme(core::theme::componentTokens(t))
                    .onChange([ctrlBar, maxEui, cellH, maxOff, this](float v) {
                        Session* s = ctrlBar->active();
                        if (s == nullptr) return;
                        s->scrollOffset = std::clamp(
                            static_cast<int>((maxEui - v) / cellH + 0.5f), 0, maxOff);
                        userScrolledUp_ = s->scrollOffset > 0;  // bug#642：拖 thumb＝回看
                    })
                    .build();

                // OSC 133 失败命令标记：2px 红线钉在对应文档行（装饰层，无指针事件，
                // 不抢 thumb/轨道的拖拽）。
                if (!commandRecords_.empty()) {
                    const int64_t docTotal =
                        documentBaseLine(controller.activeScrollbackTotalPushedCached(), sb) +
                        totalLines;
                    const float markX = screen.width - barW;
                    for (const auto& r : commandRecords_) {
                        if (r.exitStatus == platform::kTerminalCommandNoValue ||
                            r.exitStatus == 0) {
                            continue;
                        }
                        float markY = 0.0f;
                        if (!commandFailMarkY(r.promptRow, docTotal, bodyH, markY)) continue;
                        ui.rect("term.grid.scroll.fail." + std::to_string(r.id))
                            .position(markX, gridTop + markY)
                            .size(barW, 2.0f)
                            .color(t.colors.error);
                    }
                }
            }

            // 层 5：TAB 栏带 44px（全屏保留）
            {
                // 分隔竖线
                ui.rect("term.act.sep")
                    .position(sepX, (kToolbarH - 20.0f) * 0.5f)
                    .size(1.0f, 20.0f)
                    .color(t.colors.borderDefault);

                // 设置（32×32 图标钮；need250 改开页内模态面板——原 navigateTo(Settings)
                // 误接及其全屏复位 workaround 一并拆除）
                ui.rect("term.act.gear.bg")
                    .position(gearX, (kToolbarH - 32.0f) * 0.5f)
                    .size(32.0f, 32.0f)
                    .radius(6.0f)
                    .states(kTransparent, t.colors.hover, t.colors.primarySoftBg)
                    .onClick([this]() { openSettings(); });
                ui.text("term.act.gear.icon")
                    .position(gearX, (kToolbarH - 32.0f) * 0.5f)
                    .size(32.0f, 32.0f)
                    .icon(kFaSliders)
                    .fontSize(core::theme::scaled(16.0f))
                    .color(t.colors.textSecondary)
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .verticalAlign(eui::VerticalAlign::Center);

                // 搜索钮（池#365）：切换终端历史搜索条（同 gear 钮 32×32 圆角三态）
                ui.rect("term.act.search.bg")
                    .position(searchX, (kToolbarH - 32.0f) * 0.5f)
                    .size(32.0f, 32.0f)
                    .radius(6.0f)
                    .states(search_.open ? t.colors.primarySoftBg : kTransparent,
                            t.colors.hover, t.colors.primarySoftBg)
                    .onClick([this]() {
                        if (search_.open) {
                            closeSearchBar();
                        } else {
                            openSearchBar();
                        }
                    });
                ui.text("term.act.search.icon")
                    .position(searchX, (kToolbarH - 32.0f) * 0.5f)
                    .size(32.0f, 32.0f)
                    .icon(kFaSearch)
                    .fontSize(core::theme::scaled(16.0f))
                    .color(search_.open ? t.colors.primaryText : t.colors.textSecondary)
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .verticalAlign(eui::VerticalAlign::Center);

                // 全屏切换钮（纯图标，进/退同槽位同尺寸，只切图标——老板 2026-11-05 裁决）
                ui.rect("term.act.fs.bg")
                    .position(midX, (kToolbarH - 32.0f) * 0.5f)
                    .size(32.0f, 32.0f)
                    .radius(6.0f)
                    .states(kTransparent, t.colors.hover, t.colors.primarySoftBg)
                    .onClick([this]() { toggleFullscreen(); });
                ui.text("term.act.fs.icon")
                    .position(midX, (kToolbarH - 32.0f) * 0.5f)
                    .size(32.0f, 32.0f)
                    .icon(fullscreen_ ? kFaCompress : kFaExpand)
                    .fontSize(core::theme::scaled(16.0f))
                    .color(t.colors.textSecondary)
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .verticalAlign(eui::VerticalAlign::Center);

                // + 新建分体钮（need#452 §4.2）：左段=默认目录直达（0 条=主目录，同现状）；
                // 右段 24 ▾=目录点选弹层（仅列表 ≥1 渲染）；窄窗单钮 32（≥1 条开弹层）。
                // 两态恒锚动作组最右（rightX）——全屏切换钮固定 mid 槽后位置不再互换
                {
                    const float newX = rightX;
                    const std::string bgId = "term.act.new";
                    ui.rect(bgId + ".bg")
                        .position(newX, kTabY)
                        .size(newBtnW, kTabH)
                        .radius(6.0f)
                        .states(t.colors.primary, t.colors.primaryHover, t.colors.primaryPressed)
                        .onClick([this, ctrl, settingsPtr, narrowWindow, hasDirs]() {
                            if (narrowWindow && hasDirs) {
                                dirMenuOpen_ = !dirMenuOpen_;
                                return;
                            }
                            (void)startNewSession(*ctrl, *settingsPtr);  // need#511：与 ⌘T 同闸
                        });
                    if (narrowWindow) {
                        ui.text(bgId + ".icon")
                            .position(newX, kTabY)
                            .size(32.0f, kTabH)
                            .icon(kFaPlus)
                            .fontSize(core::theme::scaled(16.0f))
                            .color(t.colors.onPrimary)
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .verticalAlign(eui::VerticalAlign::Center);
                    } else {
                        ui.text(bgId + ".icon")
                            .position(newX + 12.0f, kTabY)
                            .size(14.0f, kTabH)
                            .icon(kFaPlus)
                            .fontSize(core::theme::scaled(14.0f))
                            .color(t.colors.onPrimary)
                            .verticalAlign(eui::VerticalAlign::Center);
                        ui.text(bgId + ".label")
                            .position(newX + 12.0f + 14.0f + 6.0f, kTabY)
                            .size(newLabelW + 4.0f, kTabH)
                            .text("新建")
                            .fontSize(titleFs)
                            .color(t.colors.onPrimary)
                            .verticalAlign(eui::VerticalAlign::Center);
                    }
                    if (newSplitW > 0.0f) {
                        // 分界线 rgba(255,255,255,0.28)（深浅主题通用，白线压绿底）
                        ui.rect(bgId + ".sep")
                            .position(newX + newMainW - 0.5f, kTabY + 6.0f)
                            .size(1.0f, kTabH - 12.0f)
                            .color(Color{1.0f, 1.0f, 1.0f, 0.28f});
                        ui.text(bgId + ".chevron")
                            .position(newX + newMainW, kTabY)
                            .size(24.0f, kTabH)
                            .icon(kFaChevronDown)
                            .fontSize(core::theme::scaled(10.0f))
                            .color(t.colors.onPrimary)
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .verticalAlign(eui::VerticalAlign::Center);
                        ui.rect(bgId + ".right")
                            .position(newX + newMainW, kTabY)
                            .size(24.0f, kTabH)
                            .color(kTransparent)
                            .onClick([this]() { dirMenuOpen_ = !dirMenuOpen_; });
                    }
                }

                // TAB 区（clip 横滚；空白区滚轮横滚）
                // M2 Task 8（缺陷 A）：拖拽阈值 = 6 逻辑 px（EUI 阈值比较的是物理 px，
                // 故乘 contentScale）。原先默认 2 物理 px（Retina 上仅 1 逻辑 px）让单击的
                // 微小抖动也被判定为拖拽：InteractionState 的 dragMoved 一旦置位就吞掉
                // click（EUI core/input/input_types.h:305），TAB 点击因此失效。
                const float tabDragPx = 6.0f * (screen.scale > 0.0f ? screen.scale : 1.0f);
                if (sessionCount > 0) {
                    ui.rect("term.tabs.scroll")
                        .position(tabAreaX, 0.0f)
                        .size(tabAreaW, kToolbarH)
                        .color(kTransparent)
                        .onScroll([this](const core::ScrollEvent& e) {
                            tabScroll_ += static_cast<float>(e.y) * 24.0f;
                            tabScroll_ = std::max(0.0f, tabScroll_);
                        })
                        .cursor(eui::CursorShape::Arrow);
                }
                ui.stack("term.tabs.clip")
                    .position(tabAreaX, kTabY)
                    .size(tabAreaW, kTabH)
                    .clip()
                    .content([&] {
                        float x = -tabScroll_;
                        // 每帧按会话数重建（关标签后不残留旧项，拖拽判定的 mid 才准）
                        tabX_.assign(static_cast<size_t>(std::max(0, sessionCount)), 0.0f);
                        tabW_.assign(static_cast<size_t>(std::max(0, sessionCount)), 0.0f);
                        for (int i = 0; i < sessionCount; i++) {
                            const Session* s = controller.at(i);
                            const bool isActive = i == controller.activeIndex();
                            const float w = tabWidths_[static_cast<size_t>(i)];
                            if (x + w > 0.0f && x < tabAreaW) {
                                // P1：元素 id 用会话稳定序号（titleNumber 进程内不复用）——
                                // 排序/增删后索引会漂移，id 跟随索引会让 drag 手势落到别的会话。
                                const int titleNumber = s != nullptr ? s->titleNumber : i;
                                const std::string id = "term.tab." + std::to_string(titleNumber);
                                const std::string& title =
                                    tabTitles_[static_cast<size_t>(i)]; // bug248：复用缓存
                                const float titleW = std::min(
                                    ui_kit::cachedTextWidth(title, titleFs, 400) + 2.0f, kTabTitleMaxW);
                                tabX_[static_cast<size_t>(i)] = x;
                                tabW_[static_cast<size_t>(i)] = w;
                                ui.stack(id)
                                    .position(x, 0.0f)
                                    .size(w, kTabH)
                                    .content([&, id, i, titleNumber, w, isActive, title, titleW, s] {
                                        // TAB 底（激活=surface 实色+1px 边+底缘绿条；
                                        // 非激活=透明/hover/press 三态）
                                        ui.rect(id + ".bg")
                                            .size(w, kTabH)
                                            .radius(6.0f)
                                            .border(isActive ? 1.0f : 0.0f,
                                                    isActive ? t.colors.borderDefault
                                                             : kTransparent)
                                            .states(isActive
                                                        ? (t.isDark ? t.colors.surface
                                                                    : t.colors.surface)
                                                        : kTransparent,
                                                    isActive ? (t.isDark ? t.colors.surface
                                                                         : t.colors.surface)
                                                             : t.colors.hover,
                                                    isActive
                                                        ? (t.isDark ? t.colors.surface
                                                                    : t.colors.surface)
                                                        : t.colors.primarySoftBg)
                                            .onHover([this, i](bool h) {
                                                if (h) hoveredTabIndex_ = i;
                                                else if (hoveredTabIndex_ == i) hoveredTabIndex_ = -1;
                                            })
                                            // M2 Task 8（缺陷 A）：排序只在总位移越过阈值后
                                            // 参与判定（阈值同时喂给 EUI 的 click/drag 互斥），
                                            // 且只在落点越过某邻标签中线时换位一次
                                            .dragThreshold(tabDragPx)
                                            .onDrag([this, ctrl, titleNumber, tabDragPx,
                                                     scale = screen.scale](
                                                        const core::dsl::DragEvent& d) {
                                                if (std::fabs(d.totalX) < tabDragPx) return;
                                                // 每次事件按稳定序号重解当前索引——
                                                // 上一次 moveSession 后闭包里的旧索引已失效
                                                const int cur = ctrl->indexOfTitleNumber(titleNumber);
                                                if (cur < 0 ||
                                                    cur >= static_cast<int>(tabX_.size())) {
                                                    return;
                                                }
                                                // d.totalX 是物理 px（EUI 契约），布局坐标是逻辑 px
                                                const float logicalDx =
                                                    static_cast<float>(d.totalX) /
                                                    (scale > 0.0f ? scale : 1.0f);
                                                const float dropX = tabDragStartX_ + logicalDx;
                                                int target = cur;
                                                for (int k = 0; k < static_cast<int>(tabX_.size());
                                                     ++k) {
                                                    const float mid = tabX_[static_cast<size_t>(k)] +
                                                                      tabW_[static_cast<size_t>(k)] * 0.5f;
                                                    if (dropX > mid) target = k;
                                                }
                                                if (target != cur) {
                                                    ctrl->moveSession(cur, target);
                                                    lastTabClickIndex_ = -1; // 换位后序号语义变了
                                                }
                                            })
                                            // M2 Task 8（缺陷 A）：切换会话改由按下即生效
                                            // （TAB 惯例）。onClick 依赖「press/release 同目标 +
                                            // 未发生过位移」，手势链上任一环节抢走都不触发；按下
                                            // 路径不依赖 release，单击切换稳定。双击改名语义不变。
                                            // need#602：中键 = 关闭（浏览器惯例）——按下即关，
                                            // 不进单击/双击改名判定；关闭裁定与关闭钮同一条路
                                            // （onCloseTab_：在跑程序弹确认卡，空提示符直关）。
                                            .acceptedButtons(eui::PointerButton::Left |
                                                             eui::PointerButton::Middle)
                                            .onPress([this, ctrl, i, scale = screen.scale,
                                                      uiPtr = &ui](
                                                         const eui::PointerEvent& ev,
                                                         const eui::Rect&) {
                                                if (ev.button == eui::PointerButton::Middle) {
                                                    if (onCloseTab_) onCloseTab_(i);
                                                    else ctrl->closeSession(i);
                                                    return;
                                                }
                                                tabDragStartX_ =
                                                    static_cast<float>(ev.x) /
                                                    (scale > 0.0f ? scale : 1.0f);
                                                const auto now = std::chrono::steady_clock::now();
                                                const double dt = std::chrono::duration<double>(
                                                                      now - lastTabClickAt_)
                                                                      .count();
                                                const bool dbl =
                                                    lastTabClickIndex_ == i && dt < 0.4;
                                                lastTabClickAt_ = now;
                                                lastTabClickIndex_ = i;
                                                if (dbl) {
                                                    renamingTab_ = i;
                                                    const Session* st = ctrl->at(i);
                                                    renameText_ = st ? st->title : std::string();
                                                    // 改名框下帧才入树：聚焦请求挂起，下次 compose 帧末按 id 消费（池#516）
                                                    uiPtr->requestFocus("term.tab.rename.hit");
                                                    return;
                                                }
                                                ctrl->setActive(i);
                                            })
                                            .onContextMenu([this, i](const eui::PointerEvent& ev,
                                                                     const eui::Rect&) {
                                                ctxTab_ = i;
                                                const ::core::Router* router = ::core::appRouter();
                                                const core::MenuAnchor a =
                                                    terminalMenuAnchorForPointer(
                                                        ev.x, ev.y,
                                                        ev.space != eui::PointerSpace::Logical,
                                                        ev.scale,
                                                        router ? router->pageOriginX() : 0.0f,
                                                        router ? router->pageOriginY() : 0.0f);
                                                ctxTabMenuX_ = a.x;
                                                ctxTabMenuY_ = a.y;
                                                ctxTabMenuOpen_ = true;
                                            });
                                        if (isActive) {
                                            ui.rect(id + ".bar")
                                                .position(0.0f, kTabH - 2.0f)
                                                .size(w, 2.0f)
                                                .radius(1.0f)
                                                .color(t.colors.primary);
                                        }
                                        // 状态点 8×8（绿=运行/空心=待启动/灰=结束/红=失败）
                                        const Color dotColor =
                                            s == nullptr ? t.colors.textTertiary
                                            : s->state == SessionState::Running ? t.colors.primary
                                            : s->state == SessionState::Failed ? t.colors.error
                                            : s->state == SessionState::Exited
                                                ? t.colors.textTertiary
                                                : kTransparent;
                                        ui.rect(id + ".dot")
                                            .position(12.0f, (kTabH - 8.0f) * 0.5f)
                                            .size(8.0f, 8.0f)
                                            .radius(4.0f)
                                            .border(s != nullptr &&
                                                            (s->state == SessionState::Idle ||
                                                             s->state == SessionState::Starting)
                                                        ? 1.0f
                                                        : 0.0f,
                                                    s != nullptr &&
                                                            (s->state == SessionState::Idle ||
                                                             s->state == SessionState::Starting)
                                                        ? t.colors.textTertiary
                                                        : kTransparent)
                                            .color(dotColor);
                                        // 标题（激活 textPrimary / 非激活 textSecondary）
                                        ui.text(id + ".title")
                                            .position(12.0f + 8.0f + 6.0f, 0.0f)
                                            .size(titleW, kTabH)
                                            .text(title)
                                            .fontSize(titleFs)
                                            .overflow(core::TextOverflow::Ellipsis)
                                            .color(isActive ? t.colors.textPrimary
                                                            : t.colors.textSecondary)
                                            .verticalAlign(eui::VerticalAlign::Center);
                                        // M2 Task 6（mac 补齐后）：后台会话响铃提示——
                                        // 非激活标签上挂一枚小圆点，切过去即清。
                                        if (!isActive && s != nullptr && s->bells > 0) {
                                            ui.rect(id + ".bell")
                                                .position(w - 12.0f - 22.0f, (kTabH - 6.0f) * 0.5f)
                                                .size(6.0f, 6.0f)
                                                .radius(3.0f)
                                                .color(t.colors.warning);
                                        }
                                        // 关闭钮视觉 16×16（激活常显/非激活 hover 淡入；
                                        // 红警示 §4.1.3 只看关闭钮自身 hover——P2-5：
                                        // 悬停 TAB 其余区域不得红，红底由 hit 三态自带）
                                        const bool closeVisible =
                                            isActive || hoveredTabIndex_ == i ||
                                            hoveredCloseIndex_ == i;
                                        const bool closeHover = hoveredCloseIndex_ == i;
                                        if (closeVisible) {
                                            ui.text(id + ".close.icon")
                                                .position(w - 12.0f - 16.0f,
                                                          (kTabH - 16.0f) * 0.5f)
                                                .size(16.0f, 16.0f)
                                                .icon(kFaXmark)
                                                .fontSize(core::theme::scaled(10.0f))
                                                .color(closeHover ? t.colors.errorText
                                                                  : t.colors.textTertiary)
                                                .horizontalAlign(eui::HorizontalAlign::Center)
                                                .verticalAlign(eui::VerticalAlign::Center);
                                        }
                                        // 关闭钮独立命中区 20×20（z 序最上，点击不触发切换；
                                        // hover 独立维护，不与 TAB hover 互写）
                                        ui.rect(id + ".close.hit")
                                            .position(w - 12.0f - 16.0f - 2.0f,
                                                      (kTabH - 20.0f) * 0.5f)
                                            .size(20.0f, 20.0f)
                                            .states(kTransparent,
                                                    Color{t.colors.error.r, t.colors.error.g,
                                                          t.colors.error.b, 0.10f},
                                                    Color{t.colors.error.r, t.colors.error.g,
                                                          t.colors.error.b, 0.18f})
                                            .onHover([this, i](bool h) {
                                                if (h) hoveredCloseIndex_ = i;
                                                else if (hoveredCloseIndex_ == i)
                                                    hoveredCloseIndex_ = -1;
                                            })
                                            .onClick([this, ctrl, i]() {
                                                if (onCloseTab_) onCloseTab_(i);
                                                else ctrl->closeSession(i);
                                            });
                                    });
                            }
                            if (renamingTab_ == i) {
                                // 提交单源：Enter 与失焦共用，失焦=提交（池#516 老板定）
                                const auto commitRename = [this, ctrl, i] {
                                    ctrl->setSessionTitle(i, renameText_);
                                    renamingTab_ = -1;
                                };
                                components::input(ui, "term.tab.rename")
                                    .position(x, 0.0f)
                                    .size(w, kTabH)
                                    .value(renameText_)
                                    .placeholder("标签名")
                                    .fontSize(titleFs)
                                    .theme(core::theme::componentTokens(t))
                                    .onChange([this](const std::string& v) { renameText_ = v; })
                                    .onEnter(commitRename)
                                    .onCancel([this]() { renamingTab_ = -1; })
                                    .onFocus([this, i, commitRename](bool f) {
                                        // 回调按帧重建：过期闭包不得二次提交
                                        if (!f && renamingTab_ == i) commitRename();
                                    })
                                    .build();
                            }
                            x += w + kTabGap;
                        }
                    });
            }

            // 层 6：空态（need#511 §4 三变体）；不复用 emptyState——其常量未包 scaled()
            if (sessionCount == 0) {
                const int n = static_cast<int>(settings.startupDirs.size());
                // 行数封 3：130% 最小窗内容高 556，4 行卡高 425 只剩 3.5px 余量（§9）
                const int r = std::min(n, 3);
                const auto S = [](float v) { return core::theme::scaled(v); };
                const float W = S(440), H = S(n == 0 ? 264 : 281 + 36 * r);
                const float cx = (screen.width - W) / 2.0f, cy = gridTop + (bodyH - H) / 2.0f;
                const auto X = [cx](float v) { return cx + core::theme::scaled(v); };
                const auto Y = [cy](float v) { return cy + core::theme::scaled(v); };
                const auto T = [&](const std::string& id, float x, float y, float w, float h,
                                   const std::string& s, float fs, int fw, const eui::Color* c,
                                   eui::HorizontalAlign ha) {
                    ui.text(id).position(X(x), Y(y)).size(S(w), S(h)).text(s).fontSize(S(fs))
                        .fontWeight(fw).color(c != nullptr ? *c : t.colors.textPrimary)
                        .horizontalAlign(ha).verticalAlign(eui::VerticalAlign::Center);
                };
                const auto G = [&](const std::string& id, uint32_t cp, float x, float y,
                                   float w, float h, float fs, const eui::Color& c) {
                    ui.text(id).position(X(x), Y(y)).size(S(w), S(h)).icon(cp).fontSize(S(fs))
                        .color(c).horizontalAlign(eui::HorizontalAlign::Center)
                        .verticalAlign(eui::VerticalAlign::Center);
                };
                const auto R = [&](const std::string& id, float x, float y, float w, float h,
                                   float rad, std::function<void()> cb) {
                    ui.rect(id).position(X(x), Y(y)).size(S(w), S(h)).radius(rad)
                        .states(kTransparent, t.colors.hover, t.colors.primarySoftBg)
                        .onClick(std::move(cb));
                };
                const auto goManage = [this] { dirMenuOpen_ = false; pendingScrollToDirs_ = true; openSettings(); };
                ui_kit::cardPanel(ui, "term.empty.card", cx, cy, W, H, t.sizes.radiusLarge, t);
                ui.rect("term.empty.icon.bg").position(X(200), Y(24)).size(S(40), S(40)).radius(t.sizes.radius).color(t.colors.primarySoftBg);
                G("term.empty.icon", kFaTerminal, 200, 24, 40, 40, 18, t.colors.primary);
                ui.text("term.empty.title").position(X(24), Y(80)).size(S(392), S(22))
                    .text("没有终端会话").fontSize(S(19)).fontWeight(600).color(t.colors.textPrimary)
                    .horizontalAlign(eui::HorizontalAlign::Center).verticalAlign(eui::VerticalAlign::Center);
                ui.text("term.empty.guide").position(X(24), Y(110)).size(S(392), S(18))
                    .text(n == 0 ? "还没有常用目录，新会话将在主目录打开" : "选择常用目录开始，或直接新建会话")
                    .fontSize(S(13)).color(t.colors.textSecondary).horizontalAlign(eui::HorizontalAlign::Center)
                    .verticalAlign(eui::VerticalAlign::Center);
                // 主按钮取代旧「+ 新建会话」文字链：同视口唯一主色块，语义＝工具栏「＋」左段
                ui_kit::button(ui, "term.empty.new", "新建会话", ui_kit::ButtonLevel::Primary,
                               X(140), Y(144), S(160), S(40), t,
                               {.onClick = [this, ctrl, settingsPtr] {
                                   (void)startNewSession(*ctrl, *settingsPtr); }});
                if (n == 0) {  // 变体①：主按钮 + 教育入口，无目录段/页脚
                    T("term.empty.caption", 24, 192, 392, 16,
                      "新会话默认在主目录打开；常用目录可一键切换",
                      12, 400, &t.colors.textTertiary, eui::HorizontalAlign::Center);
                    R("term.empty.addDir.hit", 140, 216, 160, 28, t.sizes.radiusSmall, goManage);
                    T("term.empty.addDir", 140, 216, 160, 28, "添加常用目录…", 13, 400, nullptr,
                      eui::HorizontalAlign::Center);
                } else {
                ui.rect("term.empty.divider").position(X(24), Y(200)).size(S(392), 1).color(t.colors.borderMuted);  // 列表区上缘
                T("term.empty.dirs.title", 24, 213, 120, 16, "常用目录", 12, 600, &t.colors.textSecondary,
                  eui::HorizontalAlign::Left);
                R("term.empty.dirs.manage.hit", 316, 211, 100, 20, t.sizes.radiusSmall, goManage);
                T("term.empty.dirs.manage", 316, 213, 100, 16, "管理常用目录…", 12, 400, nullptr,
                  eui::HorizontalAlign::Right);
                const std::string home = platform::terminal::homeDir();
                const auto measure = [](const std::string& x) { return ui_kit::cachedTextWidth(x, core::theme::scaled(13), 400); };
                for (int i = 0; i < r; i++) {
                    const float ry = 233.0f + 36.0f * static_cast<float>(i);
                    const bool more = n > 3 && i == 2;
                    const std::string id = more ? "term.empty.dirs.more" : "term.empty.dirs.row." + std::to_string(i);
                    const std::string path = more ? "" : settings.startupDirs[i];
                    const bool isDef = !more && startupDirPathEqual(settings.startupDir, path);
                    // 存在性只在实际点击时验：每帧查 FS 会把空态变成 IO 泵
                    R(id, 24, ry, 392, 36, t.sizes.radiusSmall, [this, ctrl, path, more] {
                        if (more) dirMenuOpen_ = true;
                        else if (!workDirUsableForSpawn(path))
                            toast_.show("", "目录不存在或不可进入", ui_kit::ToastLevel::Error);
                        else ctrl->startSessionAsyncAt(path);
                    });
                    G(id + ".icon", more ? kFaEllipsis : kFaFolder, 36, ry, 16, 36, 14, t.colors.textTertiary);
                    const float pw = isDef ? 296.0f : 344.0f;
                    ui.text(id + (more ? ".label" : ".path")).position(X(60), Y(ry)).size(S(pw), S(36))
                        .fontSize(S(13)).color(t.colors.textPrimary).maxWidth(S(pw))
                        .overflow(core::TextOverflow::Ellipsis).verticalAlign(eui::VerticalAlign::Center)
                        .text(more ? "查看全部 " + std::to_string(n) + " 个目录…"
                                   : elidedPathForDisplay(path, home, S(pw), measure));
                    if (!isDef) continue;
                    ui.rect(id + ".badge").position(X(364), Y(ry + 9)).size(S(40), S(18))
                        .radius(t.sizes.radiusPill).color(t.colors.primarySoftBg);
                    T(id + ".badge.label", 364, ry + 9, 40, 18, "默认", 12, 400, &t.colors.primaryText,
                      eui::HorizontalAlign::Center);
                }
                const float fy = 245.0f + 36.0f * static_cast<float>(r);
                R("term.empty.home.hit", 24, fy - 2, 200, 20, t.sizes.radiusSmall, [ctrl] { ctrl->startSessionAsyncAt(""); });
                T("term.empty.home", 24, fy, 200, 16, "在主目录新建", 12, 400, nullptr,
                  eui::HorizontalAlign::Left);
                T("term.empty.shortcut", 216, fy, 200, 16,
                  core::platform_info::shortcutModifierLabel() + "T 新建会话", 12, 400,
                  &t.colors.textTertiary, eui::HorizontalAlign::Right);
                }  // else（变体②：≥1 常用目录）
            }
            // 层 6.5（bug406）：后台建会话骨架——会话已占位、句柄未就绪，先给一行文案；
            // 就绪后状态转 Running 本层自然消失，失败转层 7 覆盖卡。
            if (act != nullptr && act->state == SessionState::Starting) {
                ui.text("term.starting.text")
                    .position(0.0f, gridTop + bodyH * 0.5f - 10.0f)
                    .size(screen.width, 20.0f)
                    .text("正在启动终端…")
                    .fontSize(core::theme::scaled(14.0f))
                    .color(t.colors.textSecondary)
                    .horizontalAlign(eui::HorizontalAlign::Center);
            }

            // 层 7：覆盖卡（激活会话 Exited/Failed，§4.4；语义跟 TAB 走）
            if (act != nullptr &&
                (act->state == SessionState::Exited || act->state == SessionState::Failed)) {
                const bool failed = act->state == SessionState::Failed;
                const int activeIdx = controller.activeIndex();
                const std::string title =
                    failed ? "终端启动失败"
                           : "会话已结束，退出码 " + std::to_string(act->exitCode);
                const std::string detail =
                    failed ? (act->error.empty() ? "未知错误" : act->error)
                           : "输出已保留，可重新开始或新建会话";
                const float cardW = 360.0f, cardH = 148.0f;
                const float cx = (screen.width - cardW) * 0.5f;
                const float cy = gridTop + (bodyH - cardH) * 0.5f;
                ui.rect("term.overlay.scrim")
                    .position(0.0f, gridTop)
                    .size(screen.width, bodyH)
                    .color(Color{0.0f, 0.0f, 0.0f, 0.35f});
                ui_kit::cardPanel(ui, "term.overlay.card", cx, cy, cardW, cardH,
                                  t.sizes.radiusLarge, t);
                ui.column("term.overlay.card.body")
                    .width(cardW)
                    .height(cardH)
                    .padding(cx + t.sizes.spacingLarge, cy + t.sizes.spacingLarge, 0.0f, 0.0f)
                    .content([&] {
                        ui.row("term.overlay.title.row")
                            .size(cardW - 2.0f * t.sizes.spacingLarge, 22.0f)
                            .gap(8.0f)
                            .alignItems(eui::Align::CENTER)
                            .content([&] {
                                ui.text("term.overlay.icon")
                                    .size(16.0f, 22.0f)
                                    .icon(failed ? kFaCircleExclamation : kFaCircleCheck)
                                    .fontSize(16.0f)
                                    .color(failed ? t.colors.error : t.colors.textTertiary);
                                ui.text("term.overlay.title")
                                    .size(cardW - 2.0f * t.sizes.spacingLarge - 24.0f, 22.0f)
                                    .text(title)
                                    .fontSize(15.0f)
                                    .color(t.colors.textPrimary);
                            });
                        ui.text("term.overlay.detail")
                            .size(cardW - 2.0f * t.sizes.spacingLarge,
                                  core::theme::scaled(36.0f))
                            .text(detail)
                            .fontSize(detailFs)
                            .color(t.colors.textSecondary)
                            .overflow(core::TextOverflow::Clip);
                        // 按钮行：主（重新开始/重试）+ 次（关闭标签），§4.4
                        const float btnH = 28.0f;
                        const float retryLabelW =
                            ui_kit::cachedTextWidth(failed ? "重试" : "重新开始",
                                                    core::theme::scaled(13.0f),
                                                    400);
                        const float retryW = retryLabelW + 24.0f;
                        const float closeLabelW =
                            ui_kit::cachedTextWidth("关闭标签", core::theme::scaled(13.0f), 400);
                        const float closeW = closeLabelW + 24.0f;
                        ui.row("term.overlay.btns")
                            .size(cardW - 2.0f * t.sizes.spacingLarge, btnH)
                            .gap(8.0f)
                            .content([&] {
                                ui.stack("term.overlay.retry.unit")
                                    .size(retryW, btnH)
                                    .content([&, retryW, failed] {
                                        ui.rect("term.overlay.retry")
                                            .size(retryW, btnH)
                                            .radius(6.0f)
                                            .states(t.colors.primary, t.colors.primaryHover,
                                                    t.colors.primaryPressed)
                                            .onClick([this, ctrl, activeIdx]() {
                                                input_.reset(); // P3-1：重启=全新输出流
                                                ctrl->restartSession(activeIdx);
                                            });
                                        ui.text("term.overlay.retry.label")
                                            .size(retryW, btnH)
                                            .text(failed ? "重试" : "重新开始")
                                            .fontSize(core::theme::scaled(13.0f))
                                            .color(t.colors.onPrimary)
                                            .horizontalAlign(eui::HorizontalAlign::Center)
                                            .verticalAlign(eui::VerticalAlign::Center);
                                    });
                                ui.stack("term.overlay.close.unit")
                                    .size(closeW, btnH)
                                    .content([&, closeW] {
                                        ui.rect("term.overlay.close")
                                            .size(closeW, btnH)
                                            .radius(6.0f)
                                            .states(t.isDark ? t.colors.hover
                                                             : Color{0.95f, 0.95f, 0.95f, 1.0f},
                                                    t.colors.hover, t.colors.hover)
                                            .onClick([ctrl, activeIdx]() {
                                                ctrl->closeSession(activeIdx);
                                            });
                                        ui.text("term.overlay.close.label")
                                            .size(closeW, btnH)
                                            .text("关闭标签")
                                            .fontSize(core::theme::scaled(13.0f))
                                            .color(t.colors.textPrimary)
                                            .horizontalAlign(eui::HorizontalAlign::Center)
                                            .verticalAlign(eui::VerticalAlign::Center);
                                    });
                            });
                    });
            }

            // 层 8：出帧兜底泵（bug249，2026-11-18 改按需出帧）：平台有输出通知路径
            // （reader 新输出/退出 → requestUiUpdate，只出这一帧）时**不挂**——常驻
            // onFrame 每帧置 composeRequested/animating（runtime_update.h），空闲终端
            // 会持续 60fps 空转（bug249 ② / bug305）。无通知路径的平台（mac 桥本批
            // 未接）保留 1×1 泵兜底。无 Running 会话一律不挂（exit 后零帧）。
            // bug406：anyStarting 只进低频帧档（后台建会话结果由 worker 唤醒送达，
            // 低频帧兜底）；常驻泵档仍只认 Running（不回 bug249 的 60fps 空转）
            bool anyRunning = false;
            bool anyStarting = false;
            for (int i = 0; i < sessionCount; i++) {
                const Session* s = controller.at(i);
                if (s == nullptr) continue;
                if (s->state == SessionState::Running) anyRunning = true;
                else if (s->state == SessionState::Starting) anyStarting = true;
            }
            if (needsFramePump(anyRunning, controller.outputNotifyAvailable())) {
                ui.rect("term.framepump")
                    .position(0.0f, 0.0f)
                    .size(1.0f, 1.0f)
                    .color(kTransparent)
                    .onFrame([](float) {});
            }
            // bug305/306：有通知路径时改挂低频自唤醒（550ms 一帧）——Running 期间才挂，
            // 覆盖「退出巡检（ConPTY 不给 EOF）」与「光标闪烁相位」，退出后置闲零帧。
            // bug406：Starting 也挂低频帧（后台结果收割的兜底；worker 唤醒是主路）。
            idleFrameTick().setActive(needsStartingFrameTick(
                anyStarting, anyRunning, controller.outputNotifyAvailable()));

            // 层 8.5（池#365）：历史搜索条（右上悬浮，盖网格顶不占布局；设置面板
            //（层 9）之后绘制盖其上）。关闭清命中态、保留查询（重开续搜）。
            drawTerminalSearchBar(ui, screen.width, gridTop, t, search_, [this]() {
                closeSearchBar();
            });
            // bug#644④：开条当帧把焦点交给搜索框（帧末统一消费 pendingFocusId）。
            // 否则键入与 Esc 仍落在 shell/网格上，搜索条形同虚设。
            if (focusSearch_ && search_.open) {
                focusSearch_ = false;
                ui.requestFocus("term.search.input.hit");
            }

            // 层 8.7（need#452）：目录点选弹层（§4.3/§5）。0 条不出现；外点/Esc 关闭；
            // 点行即建会话并关闭。面板打开时弹层已强制关闭（compose 开头）。
            if (dirMenuOpen_) {
                const int n = static_cast<int>(settings.startupDirs.size());
                if (n == 0) {
                    dirMenuOpen_ = false;
                } else {
                    const float menuH = dirMenuHeight(n);
                    DirMenuGeometry mg;
                    if (sessionCount == 0) {
                        const int r = std::min(n, 3);
                        const float cardH = core::theme::scaled(281.0f + 36.0f * r);
                        const float cardBottom = gridTop + (bodyH - cardH) * 0.5f + cardH;
                        mg = dirMenuGeometryAbove(screen.width, screen.height,
                                                  screen.width * 0.5f, cardBottom, menuH);
                    } else {
                        mg = dirMenuGeometry(screen.width, screen.height, rightX + newBtnW,
                                             menuH);
                    }
                    // 外点关闭：全屏透明命中层（先于菜单绘制 = 菜单之下、其余层之上）
                    ui.rect("term.dirmenu.scrim")
                        .position(0.0f, 0.0f)
                        .size(screen.width, screen.height)
                        .color(kTransparent)
                        .onClick([this]() { dirMenuOpen_ = false; });
                    ui_kit::cardPanel(ui, "term.dirmenu", mg.x, mg.y, mg.width, menuH,
                                      t.sizes.radiusLarge, t);
                    float ry = mg.y + 6.0f;
                    ui.text("term.dirmenu.title")
                        .position(mg.x + 12.0f, ry)
                        .size(mg.width - 24.0f, 32.0f)
                        .text("选择启动目录")
                        .fontSize(core::theme::scaled(12.0f))
                        .color(t.colors.textSecondary)
                        .verticalAlign(eui::VerticalAlign::Center);
                    ry += 32.0f;
                    const std::string dHome = platform::terminal::homeDir();
                    const std::string dDefault = settings.startupDir;
                    const auto dMeasure = [](const std::string& s) {
                        return ui_kit::cachedTextWidth(s, core::theme::scaled(13.0f), 400);
                    };
                    for (int i = 0; i < n; i++) {
                        const std::string path = settings.startupDirs[static_cast<size_t>(i)];
                        const bool isDef = startupDirPathEqual(dDefault, path);
                        const std::string id = "term.dirmenu.row." + std::to_string(i);
                        ui.rect(id + ".bg")
                            .position(mg.x + 6.0f, ry)
                            .size(mg.width - 12.0f, 36.0f)
                            .radius(6.0f)
                            .states(kTransparent, t.colors.hover, t.colors.primarySoftBg)
                            .onClick([this, ctrl, path]() {
                                // 失效行 → 提示且弹层保持、不建会话（§5 边界）
                                if (!workDirUsableForSpawn(path)) {
                                    toast_.show("", "目录不存在或不可进入",
                                                ui_kit::ToastLevel::Error);
                                    return;
                                }
                                dirMenuOpen_ = false;
                                ctrl->startSessionAsyncAt(path);
                            });
                        ui.text(id + ".icon")
                            .position(mg.x + 12.0f, ry)
                            .size(16.0f, 36.0f)
                            .icon(kFaFolder)
                            .fontSize(core::theme::scaled(14.0f))
                            .color(t.colors.textTertiary)
                            .verticalAlign(eui::VerticalAlign::Center);
                        const float pathW =
                            mg.width - 36.0f - 12.0f - (isDef ? 48.0f : 0.0f);
                        ui.text(id + ".path")
                            .position(mg.x + 36.0f, ry)
                            .size(pathW, 36.0f)
                            .text(elidedPathForDisplay(path, dHome, pathW, dMeasure))
                            .fontSize(core::theme::scaled(13.0f))
                            .color(t.colors.textPrimary)
                            .maxWidth(pathW)
                            .overflow(core::TextOverflow::Ellipsis)
                            .clip()
                            .verticalAlign(eui::VerticalAlign::Center);
                        if (isDef) {
                            const float bx = mg.x + mg.width - 12.0f - 40.0f;
                            const float by = ry + (36.0f - 18.0f) * 0.5f;
                            ui.rect(id + ".badge")
                                .position(bx, by)
                                .size(40.0f, 18.0f)
                                .radius(999.0f)
                                .color(t.colors.primarySoftBg);
                            ui.text(id + ".badge.label")
                                .position(bx, by)
                                .size(40.0f, 18.0f)
                                .text("默认")
                                .fontSize(core::theme::scaled(12.0f))
                                .color(t.colors.primaryText)
                                .horizontalAlign(eui::HorizontalAlign::Center)
                                .verticalAlign(eui::VerticalAlign::Center);
                        }
                        ry += 36.0f;
                    }
                    const auto divider = [&](const std::string& id) {
                        ui.rect(id)
                            .position(mg.x + 12.0f, ry + 4.0f)
                            .size(mg.width - 24.0f, 1.0f)
                            .color(t.colors.borderMuted);
                        ry += 9.0f;
                    };
                    divider("term.dirmenu.sep1");
                    ui.rect("term.dirmenu.home.hit")
                        .position(mg.x + 6.0f, ry)
                        .size(mg.width - 12.0f, 36.0f)
                        .radius(6.0f)
                        .states(kTransparent, t.colors.hover, t.colors.primarySoftBg)
                        .onClick([this, ctrl]() {
                            dirMenuOpen_ = false;
                            ctrl->startSessionAsyncAt("");  // "" = 主目录（既有语义）
                        });
                    ui.text("term.dirmenu.home.icon")
                        .position(mg.x + 12.0f, ry)
                        .size(16.0f, 36.0f)
                        .icon(kFaHouse)
                        .fontSize(core::theme::scaled(14.0f))
                        .color(t.colors.textTertiary)
                        .verticalAlign(eui::VerticalAlign::Center);
                    ui.text("term.dirmenu.home.label")
                        .position(mg.x + 36.0f, ry)
                        .size(mg.width - 48.0f, 36.0f)
                        .text("主目录")
                        .fontSize(core::theme::scaled(13.0f))
                        .color(t.colors.textSecondary)
                        .verticalAlign(eui::VerticalAlign::Center);
                    ry += 36.0f;
                    divider("term.dirmenu.sep2");
                    ui.rect("term.dirmenu.manage.hit")
                        .position(mg.x + 6.0f, ry)
                        .size(mg.width - 12.0f, 36.0f)
                        .radius(6.0f)
                        .states(kTransparent, t.colors.hover, t.colors.primarySoftBg)
                        .onClick([this]() {
                            dirMenuOpen_ = false;
                            pendingScrollToDirs_ = true;
                            openSettings();
                        });
                    ui.text("term.dirmenu.manage.label")
                        .position(mg.x + 12.0f, ry)
                        .size(mg.width - 24.0f, 36.0f)
                        .text("管理常用目录…")
                        .fontSize(core::theme::scaled(13.0f))
                        .color(t.colors.primaryText)
                        .verticalAlign(eui::VerticalAlign::Center);
                    ry += 36.0f;
                }
            }

            // 层 8.55（M2 Task 4，合并 c75bf271 丢失后按 5499e166 恢复）：标签右键菜单——
            // 重命名 / 关闭其他 / 关闭右侧。ctxTab_ 由 TAB 的 onContextMenu 置位。
            if (ctxTabMenuOpen_) {
                components::contextMenu(ui, "term.tabctx")
                    .open(ctxTabMenuOpen_)
                    .screen(screen.width, screen.height)
                    .position(ctxTabMenuX_, ctxTabMenuY_)
                    .autoWidth()
                    .items({"重命名", "关闭其他", "关闭右侧"})
                    .theme(core::theme::componentTokens(t))
                    .onSelect([this, ctrl, uiPtr = &ui](int index) {
                        ctxTabMenuOpen_ = false;
                        const int from = ctxTab_;
                        if (from < 0 || from >= ctrl->count()) return;
                        switch (index) {
                            case 0: {
                                renamingTab_ = from;
                                const Session* st = ctrl->at(from);
                                renameText_ = st ? st->title : std::string();
                                // 同双击入口：改名框下帧才入树，聚焦请求挂起到 compose 帧末消费（池#516）
                                uiPtr->requestFocus("term.tab.rename.hit");
                                break;
                            }
                            case 1:  // 关闭其他
                            case 2: { // 关闭右侧
                                std::vector<int> victims;
                                for (int k = 0; k < ctrl->count(); ++k) {
                                    if (k == from) continue;
                                    if (index == 1 || k > from) victims.push_back(k);
                                }
                                for (auto it = victims.rbegin(); it != victims.rend(); ++it) {
                                    const Session* vs = ctrl->at(*it);
                                    // bug512：判「shell 下有无子进程」，空会话不拦
                                    if (vs != nullptr && stateNeedsCloseConfirm(*vs)) {
                                        requestCloseConfirm(*it); // 首个在跑的交给确认卡
                                        break;
                                    }
                                    ctrl->closeSession(*it);
                                }
                                break;
                            }
                            default:
                                break;
                        }
                    })
                    .onOpenChange([this](bool v) { ctxTabMenuOpen_ = v; })
                    .build();
            }

            // 层 8.6：网格右键菜单（7 项 + 2 分组分隔线；有命令记录时追加命令组）
            if (ctxMenuOpen_) {
                const auto entries = buildTerminalContextMenuEntries(
                    input_.hasSelection(), platform::file_open::openInFileManagerLabel(),
                    !commandRecords_.empty());
                const auto compTokens = core::theme::componentTokens(t);
                const components::ContextMenuStyle menuStyle(compTokens);
                const float inset = 4.0f;
                const float rowH = 32.0f;
                const float sepH = 9.0f;
                const float rowPadX = 12.0f;
                const float iconW = 18.0f;
                const float iconGap = 8.0f;
                const float fontSize = compTokens.metrics.typography.option;
                const float iconSize = compTokens.metrics.typography.label;
                const float lineH = fontSize + compTokens.metrics.typography.lineGapTight;

                float widestLabel = 0.0f;
                float menuH = inset * 2.0f;
                for (const auto& entry : entries) {
                    if (entry.isSeparator) {
                        menuH += sepH;
                    } else {
                        widestLabel = std::max(
                            widestLabel, ui_kit::cachedTextWidth(entry.label, fontSize, 400));
                        menuH += rowH;
                    }
                }
                const float contentW = iconW + iconGap + widestLabel;
                const float desiredW = std::max(184.0f, inset * 2.0f + rowPadX * 2.0f + contentW);
                const float menuW = std::min(desiredW, std::max(0.0f, screen.width - 16.0f));
                const float menuX =
                    std::clamp(ctxMenuX_, 8.0f, std::max(8.0f, screen.width - menuW - 8.0f));
                const float menuY =
                    std::clamp(ctxMenuY_, 8.0f, std::max(8.0f, screen.height - menuH - 8.0f));
                const float pillW = std::max(0.0f, menuW - inset * 2.0f);
                const float pillRadius = std::max(2.0f, menuStyle.radius - 4.0f);
                // 图标+文案整块在药丸内水平居中，同时保持各行图标左缘垂直对齐
                const float contentStartX = inset + std::max(rowPadX, (pillW - contentW) * 0.5f);
                const float labelX = contentStartX + iconW + iconGap;
                const float labelW = std::max(0.0f, menuW - inset - rowPadX - labelX);
                const Color sepColor =
                    Color{menuStyle.border.r, menuStyle.border.g, menuStyle.border.b,
                          menuStyle.border.a * 0.75f};

                auto runAction = [this, ctrl, copySelection, clearScreen, onCopyText, layout,
                                  maxScrollOffset](TerminalCtxAction action) {
                    ctxMenuOpen_ = false;
                    switch (action) {
                        case TerminalCtxAction::Copy:
                            if (input_.hasSelection()) (void)copySelection();
                            break;
                        case TerminalCtxAction::Paste: {
                            const std::string clip = core::window::clipboardText(nullptr);
                            if (!clip.empty()) (void)requestPaste(clip);
                            break;
                        }
                        case TerminalCtxAction::OpenInGit: {
                            const std::string cwd = ctrl->activeWorkingDirectory();
                            if (cwd.empty()) {
                                toast_.show("", "无法获取当前目录",
                                            ui_kit::ToastLevel::Warning);
                            } else if (!app::git_open::openRepo(cwd)) {
                                toast_.show("", "Git 模块未启用，可在设置中开启后重试",
                                            ui_kit::ToastLevel::Warning);
                            }
                            break;
                        }
                        case TerminalCtxAction::OpenInFileManager: {
                            const std::string cwd = ctrl->activeWorkingDirectory();
                            if (cwd.empty() || platform::file_open::openDirectory(cwd).isFail()) {
                                toast_.show("", "无法打开目录：" + cwd, ui_kit::ToastLevel::Error);
                            }
                            break;
                        }
                        case TerminalCtxAction::CopyPath: {
                            const std::string cwd = ctrl->activeWorkingDirectory();
                            if (!cwd.empty()) {
                                onCopyText(cwd);
                                toast_.show("", "已复制当前路径", ui_kit::ToastLevel::Success);
                            }
                            break;
                        }
                        case TerminalCtxAction::Clear:
                            clearScreen();
                            break;
                        case TerminalCtxAction::Search:
                            openSearchBar();
                            break;
                        case TerminalCtxAction::JumpPrevCommand:
                            jumpToCommand(*ctrl, -1, layout.rows, maxScrollOffset);
                            break;
                        case TerminalCtxAction::JumpNextCommand:
                            jumpToCommand(*ctrl, 1, layout.rows, maxScrollOffset);
                            break;
                        case TerminalCtxAction::CopyLastCommandOutput:
                            copyLastCommandOutput(*ctrl);
                            break;
                    }
                };

                ui.stack("term.ctx")
                    .size(screen.width, screen.height)
                    .zIndex(1050)
                    .content([&] {
                        ui.rect("term.ctx.dismiss")
                            .size(screen.width, screen.height)
                            .states(kTransparent, kTransparent, kTransparent)
                            .acceptedButtons(eui::PointerButton::Left |
                                             eui::PointerButton::Middle |
                                             eui::PointerButton::Right)
                            .onPress([this](const eui::PointerEvent&, const eui::Rect&) {
                                ctxMenuOpen_ = false;
                            })
                            .onClick([this] { ctxMenuOpen_ = false; })
                            .onContextMenu([this](const eui::PointerEvent&, const eui::Rect&) {
                                ctxMenuOpen_ = false;
                            })
                            .onScroll([](const core::ScrollEvent&) {})
                            .build();

                        ui.stack("term.ctx.level.0")
                            .position(menuX, menuY)
                            .size(menuW, menuH)
                            .content([&] {
                                ui.rect("term.ctx.level.0.bg")
                                    .size(menuW, menuH)
                                    .color(menuStyle.background)
                                    .radius(menuStyle.radius)
                                    .border(compTokens.metrics.spacing.hairline, menuStyle.border)
                                    .shadow(menuStyle.shadow)
                                    .build();
                                ui.rect("term.ctx.level.0.hit")
                                    .size(menuW, menuH)
                                    .states(kTransparent, kTransparent, kTransparent)
                                    .blockPointer()
                                    .build();

                                float rowY = inset;
                                int itemIdx = 0;
                                int sepIdx = 0;
                                for (const auto& entry : entries) {
                                    if (entry.isSeparator) {
                                        ui.rect("term.ctx.level.0.sep." + std::to_string(sepIdx++))
                                            .position(inset + 6.0f, rowY + (sepH - 1.0f) * 0.5f)
                                            .size(std::max(0.0f, pillW - 12.0f), 1.0f)
                                            .color(sepColor)
                                            .build();
                                        rowY += sepH;
                                        continue;
                                    }
                                    const std::string idxStr = std::to_string(itemIdx++);
                                    const Color fg = entry.disabled ? menuStyle.mutedText
                                                                    : menuStyle.text;
                                    const Color iconFg =
                                        entry.disabled ? menuStyle.mutedText : t.colors.textSecondary;
                                    const TerminalCtxAction actKind = entry.action;
                                    const bool disabled = entry.disabled;
                                    ui.rect("term.ctx.level.0.item." + idxStr)
                                        .position(inset, rowY)
                                        .size(pillW, rowH)
                                        .states(kTransparent,
                                                disabled ? kTransparent : menuStyle.hover,
                                                disabled ? kTransparent : menuStyle.pressed)
                                        .radius(pillRadius)
                                        .instantStates()
                                        .disabled(disabled)
                                        .onClick([runAction, actKind, disabled] {
                                            if (!disabled) runAction(actKind);
                                        })
                                        .build();

                                    ui.text("term.ctx.level.0.icon." + idxStr)
                                        .position(contentStartX, rowY)
                                        .size(iconW, rowH)
                                        .icon(entry.icon)
                                        .fontSize(iconSize)
                                        .lineHeight(iconSize + compTokens.metrics.typography.lineGapTight)
                                        .color(iconFg)
                                        .horizontalAlign(eui::HorizontalAlign::Center)
                                        .verticalAlign(eui::VerticalAlign::Center)
                                        .build();
                                    ui.text("term.ctx.level.0.label." + idxStr)
                                        .position(labelX, rowY)
                                        .size(labelW, rowH)
                                        .text(entry.label)
                                        .fontSize(fontSize)
                                        .lineHeight(lineH)
                                        .color(fg)
                                        .verticalAlign(eui::VerticalAlign::Center)
                                        .build();
                                    rowY += rowH;
                                }
                            })
                            .build();
                    })
                    .build();
            }

            // 层 9.4（M2 Task 3，合并 c75bf271 丢失后按 5499e166 恢复）：会话关闭/退出确认卡
            // （Running 才由模块置位）。无本卡时关标签/退出请求只置位不显形 → 用户看到
            // 「点了没反应」且关不掉，故必须随页面一起呈现。
            if (confirmKind_ != ConfirmKind::None) {
                const float cardW = 380.0f;
                const float cardH = 168.0f;
                const float cx = (screen.width - cardW) * 0.5f;
                const float cy = (screen.height - cardH) * 0.5f;
                ui.rect("term.confirm.scrim")
                    .size(screen.width, screen.height)
                    .color(Color{0.0f, 0.0f, 0.0f, 0.35f});
                ui.stack("term.confirm.card")
                    .position(cx, cy)
                    .size(cardW, cardH)
                    .content([&] {
                        ui.rect("term.confirm.bg")
                            .size(cardW, cardH)
                            .color(ui_kit::cardSurface(t))
                            .radius(t.sizes.radius)
                            .border(1.0f, t.colors.borderDefault)
                            .build();
                        const bool quitAll = confirmKind_ == ConfirmKind::QuitAll;
                        const bool pasteConfirm =
                            confirmKind_ == ConfirmKind::PasteText;
                        ui.text("term.confirm.title")
                            .position(16.0f, 18.0f)
                            .size(cardW - 32.0f, 28.0f)
                            .text(pasteConfirm
                                      ? "粘贴多行文本？"
                                      : (quitAll ? "有终端会话正在运行"
                                                 : "该标签的会话正在运行"))
                            .fontSize(core::theme::scaled(15.0f))
                            .color(t.colors.textPrimary)
                            .build();
                        ui.text("term.confirm.body")
                            .position(16.0f, 50.0f)
                            .size(cardW - 32.0f, 22.0f)
                            .text(pasteConfirm
                                      ? ("将粘贴 " + std::to_string(pendingPasteLines_) +
                                         " 行文本到终端，可能直接执行命令。")
                                      : (quitAll
                                             ? "退出将终止全部会话，正在跑的命令与输出会丢失。"
                                             : "关闭将终止该会话，正在跑的命令与输出会丢失。"))
                            .fontSize(core::theme::scaled(12.5f))
                            .color(t.colors.textSecondary)
                            .build();
                        ui.rect("term.confirm.ok")
                            .position(16.0f, cardH - 52.0f)
                            .size((cardW - 48.0f) * 0.5f, 36.0f)
                            .radius(8.0f)
                            .states(pasteConfirm ? t.colors.primary : t.colors.errorText,
                                    pasteConfirm ? t.colors.primaryHover : t.colors.errorText,
                                    pasteConfirm ? t.colors.primaryPressed
                                                 : t.colors.errorText)
                            .onClick([this]() {
                                const int idx = confirmIndex_;
                                const ConfirmKind kind = confirmKind_;
                                confirmKind_ = ConfirmKind::None;
                                confirmIndex_ = -1;
                                if (kind == ConfirmKind::PasteText) {
                                    std::string text = std::move(pendingPaste_);
                                    pendingPaste_.clear();
                                    pendingPasteLines_ = 0;
                                    if (textSink_ && !text.empty()) textSink_(text, true);
                                } else if (onConfirm_) {
                                    onConfirm_(kind, idx, true);
                                }
                            });
                        ui.text("term.confirm.ok.label")
                            .position(16.0f, cardH - 52.0f)
                            .size((cardW - 48.0f) * 0.5f, 36.0f)
                            .text(pasteConfirm
                                      ? "粘贴"
                                      : (quitAll ? "关闭全部并退出" : "关闭标签"))
                            .fontSize(core::theme::scaled(13.0f))
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .verticalAlign(eui::VerticalAlign::Center)
                            .color(t.colors.onPrimary)
                            .build();
                        ui.rect("term.confirm.cancel")
                            .position(16.0f + (cardW - 48.0f) * 0.5f + 16.0f,
                                      cardH - 52.0f)
                            .size((cardW - 48.0f) * 0.5f, 36.0f)
                            .radius(8.0f)
                            .states(t.colors.hover, t.colors.active, t.colors.hover)
                            .onClick([this]() {
                                confirmKind_ = ConfirmKind::None;
                                confirmIndex_ = -1;
                                pendingPaste_.clear();
                                pendingPasteLines_ = 0;
                                if (onConfirm_) onConfirm_(ConfirmKind::None, -1, false);
                            });
                        ui.text("term.confirm.cancel.label")
                            .position(16.0f + (cardW - 48.0f) * 0.5f + 16.0f,
                                      cardH - 52.0f)
                            .size((cardW - 48.0f) * 0.5f, 36.0f)
                            .text("取消")
                            .fontSize(core::theme::scaled(13.0f))
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .verticalAlign(eui::VerticalAlign::Center)
                            .color(t.colors.textPrimary)
                            .build();
                    });
            }

            // 层 9：终端设置面板（need250 页内模态；设计 §2/§4）。scrim α0.35 盖整页面区
            // 含 TAB 栏；点 scrim 不关（无 onClick = 纯 hit 隔离）；关闭通道 Esc（module
            // 级 onKeyEvent）/ × / 应用。会话照常 poll——字体/配色即时生效透过半透 scrim
            // 可感知（§2.1）。Q-06：提交钮文案「应用」，语义同设置页端口卡。
            if (settingsOpen_) {
                const float cardW = std::min(kPanelW, std::max(320.0f, screen.width - 32.0f));
                const bool narrowPanel = screen.width < 600.0f;
                const float rowH = narrowPanel ? kRowBlockHNarrow : kRowBlockH;
                const float innerW = cardW - 2.0f * kPanelPad;
                const float controlX = kLabelW + kLabelGap;
                const auto ctlY = [&](float ry) {
                    return narrowPanel ? ry + 24.0f : ry + (kRowBlockH - kControlH) * 0.5f;
                };

                // 行画布高：外观 5 行（字体/字号/配色/光标/铃）+ 会话 2 行
                //（默认 shell + 后台完成通知）+ 常用目录管理区。
                const float canvasH =
                    settingsPanelCanvasHeight(rowH, static_cast<int>(
                                                          settings.startupDirs.size()));

                const float titleBlock = kPanelPad + 28.0f + 12.0f;
                const float footerBlock = 12.0f + 1.0f + 12.0f + 32.0f + kPanelPad;
                const float neededH = titleBlock + canvasH + footerBlock;
                const float cardH =
                    std::min(neededH, std::max(240.0f, screen.height - 64.0f));
                const float viewportH =
                    std::max(80.0f, cardH - titleBlock - footerBlock);
                const float cardX = (screen.width - cardW) * 0.5f;
                const float cardY = (screen.height - cardH) * 0.5f;
                const auto ct = core::theme::componentTokens(t);

                // need#452：管理入口跳转——「常用目录」组头贴顶（y 推导与下方内容构建同式）
                if (pendingScrollToDirs_) {
                    pendingScrollToDirs_ = false;
                    const float sessionRowsTop = 12.0f + kGroupHeadH + 8.0f +
                                                 5.0f * (rowH + 8.0f) + 12.0f +
                                                 kGroupHeadH + 8.0f;
                    panelScroll_ = sessionRowsTop + 2.0f * (rowH + 8.0f) + 12.0f;
                }

                // 事件闭包只捕稳对象（模块成员指针 / 值拷贝的 std::function）；compose
                // 栈局部一律不进闭包（EUI 事件在帧间派发，引用捕获悬空）
                TerminalSettings* sp = &settings;
                // 次按钮底色（设计 §9：浅 #F2F2F2/#E5E5E5 · 暗 #353231/#3E3B39）
                const Color doneBg = t.isDark ? Color{0x35 / 255.0f, 0x32 / 255.0f, 0x31 / 255.0f, 1.0f}
                                              : Color{0xF2 / 255.0f, 0xF2 / 255.0f, 0xF2 / 255.0f, 1.0f};
                const Color doneHover =
                    t.isDark ? Color{0x3E / 255.0f, 0x3B / 255.0f, 0x39 / 255.0f, 1.0f}
                             : Color{0xE5 / 255.0f, 0xE5 / 255.0f, 0xE5 / 255.0f, 1.0f};

                ui.rect("term.set.scrim")
                    .position(0.0f, 0.0f)
                    .size(screen.width, screen.height)
                    .color(Color{0.0f, 0.0f, 0.0f, 0.35f});
                ui_kit::cardPanel(ui, "term.set.card", cardX, cardY, cardW, cardH,
                                  t.sizes.radiusLarge, t);

                // 标题行 + × 关闭（24×24，hover 底，fa-xmark）
                ui.text("term.set.title")
                    .position(cardX + kPanelPad, cardY + kPanelPad)
                    .size(cardW - 2.0f * kPanelPad - 32.0f, 28.0f)
                    .text("终端设置")
                    .fontSize(core::theme::scaled(15.0f))
                    .fontWeight(600)
                    .color(t.colors.textPrimary)
                    .verticalAlign(eui::VerticalAlign::Center);
                ui.rect("term.set.close.bg")
                    .position(cardX + cardW - kPanelPad - 24.0f, cardY + kPanelPad + 2.0f)
                    .size(24.0f, 24.0f)
                    .radius(6.0f)
                    .states(kTransparent, t.colors.hover, t.colors.hover)
                    .onClick([this]() {
                        // bug278④：× = 取消通道（module 回滚草稿快照）
                        if (onPanelResult_) onPanelResult_(false);
                        else closeSettings();
                    });
                ui.text("term.set.close.icon")
                    .position(cardX + cardW - kPanelPad - 24.0f, cardY + kPanelPad + 2.0f)
                    .size(24.0f, 24.0f)
                    .icon(kFaXmark)
                    .fontSize(core::theme::scaled(12.0f))
                    .color(t.colors.textSecondary)
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .verticalAlign(eui::VerticalAlign::Center);

                // 行标签基线（横排 label 128 定宽左对齐；窄窗 label 独占行）。
                // bug278③：「对新会话生效」提示整行删除（老板 2026-11-16 令，
                // 覆盖 PRD §4.2④「行内右缘微字」设计——以老板口径为准）。
                auto drawRowBase = [&](eui::Ui& inner, const std::string& id, float y,
                                       const char* label) {
                    const float lw = narrowPanel ? innerW : kLabelW;
                    const float ly = narrowPanel ? y : y + (kRowBlockH - 20.0f) * 0.5f;
                    inner.text(id + ".label")
                        .position(0.0f, ly)
                        .size(lw, 20.0f)
                        .text(label)
                        .fontSize(core::theme::scaled(14.0f))
                        .color(t.colors.textPrimary)
                        .verticalAlign(eui::VerticalAlign::Center);
                };

                // 内容区内滚（滚动条视觉隐藏 §2.2/§8）
                components::scrollView(ui, "term.set.scroll")
                    .position(cardX + kPanelPad, cardY + titleBlock)
                    .size(innerW, viewportH)
                    .gap(0.0f)
                    .step(rowH)
                    .theme(ct)
                    .scrollbarOverlay(true)
                    .scrollbarWidth(0.0f)
                    .offset(panelScroll_)
                    .onChange([this](float v) { panelScroll_ = v; })
                    .contentKey("term.set.rows")
                    .content([&](eui::Ui& inner, float canvasW, float) {
                        inner.stack("term.set.rows.canvas")
                            .size(canvasW, canvasH)
                            .content([&] {
                                const OptionTable& ft = fontOptionTable();
                                const OptionTable& sht = shellOptionTable();
                                float y = 0.0f;

                                inner.text("term.set.g1")
                                    .position(0.0f, y + 12.0f)
                                    .size(innerW, kGroupHeadH)
                                    .text("外观")
                                    .fontSize(core::theme::scaled(12.0f))
                                    .color(t.colors.textSecondary)
                                    .verticalAlign(eui::VerticalAlign::Center);
                                y += 12.0f + kGroupHeadH + 8.0f;

                                // ① 字体（即时：度量链重算 → 全会话 resize）
                                drawRowBase(inner, "term.set.row.font", y, "字体");
                                inner.stack("term.set.row.font.slot")
                                    .position(controlX, ctlY(y))
                                    .size(200.0f, kControlH)
                                    .content([&] {
                                        components::dropdown(inner, "term.set.row.font.dd")
                                            .size(200.0f, kControlH)
                                            .theme(ct)
                                            .items(ft.labels)
                                            .selected(indexOfValue(ft, settings.fontFamily))
                                            .onChange([sp](int idx) {
                                                // 表引用经静态单例访问器在闭包内取
                                                //（compose 局部不进跨帧闭包）
                                                const OptionTable& table = fontOptionTable();
                                                sp->fontFamily =
                                                    table.values[std::clamp(
                                                        idx, 0,
                                                        static_cast<int>(table.values.size()) -
                                                            1)];
                                            })
                                            .build();
                                    });
                                y += rowH + 8.0f;

                                // ② 字号（即时；钳 10–24 由 stepper min/max 承担）
                                drawRowBase(inner, "term.set.row.fsize", y, "字号");
                                inner.stack("term.set.row.fsize.slot")
                                    .position(controlX, ctlY(y))
                                    .size(120.0f, kControlH)
                                    .content([&] {
                                        components::stepper(inner, "term.set.row.fsize.step")
                                            .size(120.0f, kControlH)
                                            .theme(ct)
                                            .min(kFontSizeMin)
                                            .max(kFontSizeMax)
                                            .step(1)
                                            .value(settings.fontSize)
                                            .onChange([sp](long long v) {
                                                sp->fontSize = clampedFontSize(
                                                    static_cast<int>(v));
                                            })
                                            .build();
                                    });
                                y += rowH + 8.0f;

                                // ③ 配色主题：模式 segmented + 色板 dropdown 联动（跟随
                                // 应用时色板置灰=灰字显示当前继承值，§4.2③）
                                drawRowBase(inner, "term.set.row.palette", y, "配色主题");
                                const float palCtlY = ctlY(y);
                                inner.stack("term.set.row.palette.mode.slot")
                                    .position(controlX, palCtlY)
                                    .size(160.0f, kControlH)
                                    .content([&] {
                                        components::segmented(inner, "term.set.row.palette.mode")
                                            .size(160.0f, kControlH)
                                            .theme(ct)
                                            .items(std::vector<std::string>{"跟随应用", "独立"})
                                            .selected(settings.colorMode ==
                                                              TerminalColorMode::Independent
                                                          ? 1
                                                          : 0)
                                            .onChange([sp](int idx) {
                                                sp->colorMode = idx == 1
                                                                    ? TerminalColorMode::Independent
                                                                    : TerminalColorMode::FollowApp;
                                            })
                                            .build();
                                    });
                                if (settings.colorMode == TerminalColorMode::Independent) {
                                    inner.stack("term.set.row.palette.dd.slot")
                                        .position(controlX + 168.0f, palCtlY)
                                        .size(140.0f, kControlH)
                                        .content([&] {
                                            components::dropdown(
                                                inner, "term.set.row.palette.dd")
                                                .size(140.0f, kControlH)
                                                .theme(ct)
                                                .items(std::vector<std::string>{"亮色 ANSI",
                                                                                "暗色 ANSI"})
                                                .selected(settings.colorPalette ==
                                                                  TerminalColorPalette::Dark
                                                              ? 1
                                                              : 0)
                                                .onChange([sp](int idx) {
                                                    sp->colorPalette =
                                                        idx == 1 ? TerminalColorPalette::Dark
                                                                 : TerminalColorPalette::Light;
                                                })
                                                .build();
                                        });
                                } else {
                                    inner.text("term.set.row.palette.inherit")
                                        .position(controlX + 168.0f, palCtlY)
                                        .size(140.0f, kControlH)
                                        .text(settings.colorPalette == TerminalColorPalette::Dark
                                                  ? "暗色 ANSI"
                                                  : "亮色 ANSI")
                                        .fontSize(core::theme::scaled(13.0f))
                                        .color(t.colors.textTertiary)
                                        .verticalAlign(eui::VerticalAlign::Center);
                                }
                                y += rowH + 8.0f;

                                // ④ 光标形态（即时生效：块/竖线/下划线）
                                drawRowBase(inner, "term.set.row.cursor", y, "光标样式");
                                inner.stack("term.set.row.cursor.slot")
                                    .position(controlX, ctlY(y))
                                    .size(220.0f, kControlH)
                                    .content([&] {
                                        components::segmented(inner, "term.set.row.cursor.seg")
                                            .size(220.0f, kControlH)
                                            .theme(ct)
                                            .items(std::vector<std::string>{"块", "竖线",
                                                                            "下划线"})
                                            .selected(settings.cursorStyle ==
                                                              TerminalCursorStyle::Bar
                                                          ? 1
                                                          : settings.cursorStyle ==
                                                                    TerminalCursorStyle::Underline
                                                                ? 2
                                                                : 0)
                                            .onChange([sp](int idx) {
                                                sp->cursorStyle =
                                                    idx == 1 ? TerminalCursorStyle::Bar
                                                    : idx == 2
                                                          ? TerminalCursorStyle::Underline
                                                          : TerminalCursorStyle::Block;
                                            })
                                            .build();
                                    });
                                y += rowH + 8.0f;

                                // ⑤ 铃模式（视觉闪烁 / 系统声音 / 静音）
                                drawRowBase(inner, "term.set.row.bell", y, "铃");
                                inner.stack("term.set.row.bell.slot")
                                    .position(controlX, ctlY(y))
                                    .size(220.0f, kControlH)
                                    .content([&] {
                                        components::segmented(inner, "term.set.row.bell.seg")
                                            .size(220.0f, kControlH)
                                            .theme(ct)
                                            .items(std::vector<std::string>{"视觉", "声音",
                                                                            "静音"})
                                            .selected(settings.bellMode ==
                                                              TerminalBellMode::Sound
                                                          ? 1
                                                          : settings.bellMode ==
                                                                    TerminalBellMode::Muted
                                                                ? 2
                                                                : 0)
                                            .onChange([sp](int idx) {
                                                sp->bellMode =
                                                    idx == 1 ? TerminalBellMode::Sound
                                                    : idx == 2 ? TerminalBellMode::Muted
                                                               : TerminalBellMode::Visual;
                                            })
                                            .build();
                                    });
                                y += rowH + 8.0f;

                                inner.text("term.set.g2")
                                    .position(0.0f, y + 12.0f)
                                    .size(innerW, kGroupHeadH)
                                    .text("会话")
                                    .fontSize(core::theme::scaled(12.0f))
                                    .color(t.colors.textSecondary)
                                    .verticalAlign(eui::VerticalAlign::Center);
                                y += 12.0f + kGroupHeadH + 8.0f;

                                // ④ 默认 shell（仅新会话生效；bug278③ 删提示微字）
                                drawRowBase(inner, "term.set.row.shell", y, "默认 shell");
                                inner.stack("term.set.row.shell.slot")
                                    .position(controlX, ctlY(y))
                                    .size(200.0f, kControlH)
                                    .content([&] {
                                        components::dropdown(inner, "term.set.row.shell.dd")
                                            .size(200.0f, kControlH)
                                            .theme(ct)
                                            .items(sht.labels)
                                            .selected(indexOfValue(sht, settings.shell))
                                            .onChange([sp](int idx) {
                                                const OptionTable& table = shellOptionTable();
                                                sp->shell =
                                                    table.values[std::clamp(
                                                        idx, 0,
                                                        static_cast<int>(table.values.size()) -
                                                            1)];
                                            })
                                            .build();
                                    });
                                y += rowH + 8.0f;

                                // ⑤ 后台完成通知（进程自然退出时发系统通知）
                                drawRowBase(inner, "term.set.row.notify", y,
                                            "后台完成通知");
                                inner.stack("term.set.row.notify.slot")
                                    .position(controlX, ctlY(y))
                                    .size(140.0f, kControlH)
                                    .content([&] {
                                        components::toggleSwitch(
                                            inner, "term.set.row.notify.sw")
                                            .size(140.0f, kControlH)
                                            .theme(ct)
                                            .checked(settings.backgroundNotify)
                                            .onChange([sp](bool v) {
                                                sp->backgroundNotify = v;
                                            })
                                            .build();
                                    });
                                // need#452：启动目录输入行 → 常用目录管理区（§4.1/§4.5/§4.6）
                                y += rowH + 8.0f;
                                const int dirCount =
                                    static_cast<int>(settings.startupDirs.size());
                                float dirsY = y + 12.0f;
                                inner.text("term.set.dirs.head")
                                    .position(0.0f, dirsY)
                                    .size(innerW, kGroupHeadH)
                                    .text("常用目录")
                                    .fontSize(core::theme::scaled(12.0f))
                                    .color(t.colors.textSecondary)
                                    .verticalAlign(eui::VerticalAlign::Center);
                                inner.text("term.set.dirs.count")
                                    .position(0.0f, dirsY)
                                    .size(innerW, kGroupHeadH)
                                    .text(std::to_string(dirCount) + " / " +
                                          std::to_string(kStartupDirsMax))
                                    .fontSize(core::theme::scaled(12.0f))
                                    .color(dirCount >= kStartupDirsMax
                                               ? t.colors.errorText
                                               : t.colors.textTertiary)
                                    .horizontalAlign(eui::HorizontalAlign::Right)
                                    .verticalAlign(eui::VerticalAlign::Center);
                                y = dirsY + kGroupHeadH + 8.0f;
                                const std::string sHome = platform::terminal::homeDir();
                                const auto sMeasure = [](const std::string& s) {
                                    return ui_kit::cachedTextWidth(
                                        s, core::theme::scaled(13.0f), 400);
                                };
                                if (dirCount == 0) {
                                    // 空态两行极简文案 + 就近添加钮（§4.1，块高 86）
                                    inner.text("term.set.dirs.empty.title")
                                        .position(0.0f, y)
                                        .size(innerW, 20.0f)
                                        .text("还没有常用目录")
                                        .fontSize(core::theme::scaled(13.0f))
                                        .color(t.colors.textSecondary)
                                        .verticalAlign(eui::VerticalAlign::Center);
                                    inner.text("term.set.dirs.empty.hint")
                                        .position(0.0f, y + 24.0f)
                                        .size(innerW, 18.0f)
                                        .text("添加后，新建会话时可直接点选启动目录")
                                        .fontSize(core::theme::scaled(12.0f))
                                        .color(t.colors.textTertiary)
                                        .verticalAlign(eui::VerticalAlign::Center);
                                    y += 24.0f + 18.0f + 12.0f;
                                } else {
                                    // shortcut: 窄面板两行式未实现（桌面最小窗 page 792 → 卡宽
                                    // 520，不可达）；升级触发：侧栏折叠使 page < 452 时补 §4.1 两行式
                                    for (int i = 0; i < dirCount; i++) {
                                        const std::string path =
                                            settings.startupDirs[static_cast<size_t>(i)];
                                        const bool isDef =
                                            startupDirPathEqual(settings.startupDir, path);
                                        const std::string id =
                                            "term.set.dir." + std::to_string(i);
                                        const float rowY = y;
                                        inner.rect(id + ".bg")
                                            .position(0.0f, rowY)
                                            .size(innerW, 44.0f)
                                            .radius(6.0f)
                                            .states(kTransparent, t.colors.hover,
                                                    t.colors.hover);
                                        const float delX = innerW - 4.0f - 24.0f;
                                        const float serveW =
                                            ui_kit::cachedTextWidth(
                                                "设为默认", core::theme::scaled(13.0f), 400) +
                                            16.0f;
                                        const float groupW = isDef ? 40.0f : serveW;
                                        const float pathW =
                                            delX - 8.0f - groupW - 12.0f;
                                        inner.text(id + ".path")
                                            .position(12.0f, rowY)
                                            .size(pathW, 44.0f)
                                            .text(elidedPathForDisplay(path, sHome, pathW,
                                                                      sMeasure))
                                            .fontSize(core::theme::scaled(13.0f))
                                            .color(t.colors.textPrimary)
                                            .maxWidth(pathW)
                                            .overflow(core::TextOverflow::Ellipsis)
                                            .clip()
                                            .verticalAlign(eui::VerticalAlign::Center);
                                        if (isDef) {
                                            const float bx = delX - 8.0f - 40.0f;
                                            const float by = rowY + (44.0f - 18.0f) * 0.5f;
                                            inner.rect(id + ".badge")
                                                .position(bx, by)
                                                .size(40.0f, 18.0f)
                                                .radius(999.0f)
                                                .color(t.colors.primarySoftBg);
                                            inner.text(id + ".badge.label")
                                                .position(bx, by)
                                                .size(40.0f, 18.0f)
                                                .text("默认")
                                                .fontSize(core::theme::scaled(12.0f))
                                                .color(t.colors.primaryText)
                                                .horizontalAlign(
                                                    eui::HorizontalAlign::Center)
                                                .verticalAlign(
                                                    eui::VerticalAlign::Center);
                                        } else {
                                            const float bx = delX - 8.0f - serveW;
                                            const float by = rowY + (44.0f - 28.0f) * 0.5f;
                                            inner.rect(id + ".serve")
                                                .position(bx, by)
                                                .size(serveW, 28.0f)
                                                .radius(6.0f)
                                                .states(kTransparent, t.colors.hover,
                                                        t.colors.primarySoftBg)
                                                .onClick([settingsPtr, path]() {
                                                    // 设默认：不重排列表，仅移徽标（§5）
                                                    const StartupDirConvergence conv =
                                                        convergeStartupDirs(
                                                            settingsPtr->startupDirs, path);
                                                    settingsPtr->startupDirs = conv.dirs;
                                                    settingsPtr->startupDir =
                                                        conv.defaultDir;
                                                });
                                            inner.text(id + ".serve.label")
                                                .position(bx, by)
                                                .size(serveW, 28.0f)
                                                .text("设为默认")
                                                .fontSize(core::theme::scaled(13.0f))
                                                .color(t.colors.primaryText)
                                                .horizontalAlign(
                                                    eui::HorizontalAlign::Center)
                                                .verticalAlign(
                                                    eui::VerticalAlign::Center);
                                        }
                                        // 删除 ×：无二次确认（快捷方式非数据，§4.5）
                                        inner.rect(id + ".del")
                                            .position(delX, rowY + 10.0f)
                                            .size(24.0f, 24.0f)
                                            .radius(6.0f)
                                            .states(kTransparent,
                                                    Color{t.colors.error.r, t.colors.error.g,
                                                          t.colors.error.b, 0.10f},
                                                    Color{t.colors.error.r, t.colors.error.g,
                                                          t.colors.error.b, 0.18f})
                                            .onClick([this, settingsPtr, path]() {
                                                auto& dirs = settingsPtr->startupDirs;
                                                int idx = -1;
                                                for (int k = 0;
                                                     k < static_cast<int>(dirs.size()); k++) {
                                                    if (startupDirPathEqual(
                                                            dirs[static_cast<size_t>(k)],
                                                            path)) {
                                                        idx = k;
                                                        break;
                                                    }
                                                }
                                                if (idx < 0) return;
                                                const bool wasDef = startupDirPathEqual(
                                                    settingsPtr->startupDir,
                                                    dirs[static_cast<size_t>(idx)]);
                                                const std::string removedName =
                                                    lastPathSegment(
                                                        dirs[static_cast<size_t>(idx)]);
                                                dirs.erase(dirs.begin() + idx);
                                                if (wasDef) settingsPtr->startupDir.clear();
                                                // converge 承担默认顺延（首项）/清空（删至空）
                                                const StartupDirConvergence conv =
                                                    convergeStartupDirs(
                                                        dirs, settingsPtr->startupDir);
                                                dirs = conv.dirs;
                                                settingsPtr->startupDir = conv.defaultDir;
                                                if (wasDef && !settingsPtr->startupDir.empty())
                                                    toast_.show(
                                                        "",
                                                        "已移除「" + removedName +
                                                            "」，默认改为「" +
                                                            lastPathSegment(
                                                                settingsPtr->startupDir) +
                                                            "」",
                                                        ui_kit::ToastLevel::Info);
                                                else if (wasDef)
                                                    toast_.show(
                                                        "", "已移除，新会话将使用主目录",
                                                        ui_kit::ToastLevel::Info);
                                                else
                                                    toast_.show(
                                                        "",
                                                        "已移除「" + removedName + "」",
                                                        ui_kit::ToastLevel::Info);
                                            });
                                        inner.text(id + ".del.icon")
                                            .position(delX, rowY + 10.0f)
                                            .size(24.0f, 24.0f)
                                            .icon(kFaXmark)
                                            .fontSize(core::theme::scaled(12.0f))
                                            .color(t.colors.textTertiary)
                                            .horizontalAlign(eui::HorizontalAlign::Center)
                                            .verticalAlign(eui::VerticalAlign::Center);
                                        y += 44.0f;
                                        if (i + 1 < dirCount) y += 8.0f;
                                    }
                                    y += 12.0f;
                                }
                                // 添加目录（达 12 禁用：字 textDisabled、无 hover，§4.1）
                                {
                                    const float addW = ui_kit::cachedTextWidth(
                                                            "+ 添加目录",
                                                            core::theme::scaled(13.0f), 400) +
                                                        24.0f;
                                    const bool addDisabled = dirCount >= kStartupDirsMax;
                                    inner.rect("term.set.dirs.add")
                                        .position(0.0f, y)
                                        .size(addW, 32.0f)
                                        .radius(6.0f)
                                        .states(addDisabled ? kTransparent : doneBg,
                                                addDisabled ? kTransparent : doneHover,
                                                addDisabled ? kTransparent : doneHover)
                                        .onClick([this, settingsPtr]() {
                                            auto& dirs = settingsPtr->startupDirs;
                                            if (static_cast<int>(dirs.size()) >=
                                                kStartupDirsMax)
                                                return;
                                            auto picked =
                                                platform::folderpicker::pickerSlot()(
                                                    "选择常用目录",
                                                    settingsPtr->startupDir);
                                            if (picked.isFail()) return;  // 取消=静默（§4.6）
                                            const std::string path = picked.value();
                                            if (!canEnterDirectory(path)) {
                                                toast_.show(
                                                    "", "目录不存在或不可进入",
                                                    ui_kit::ToastLevel::Error);
                                                return;
                                            }
                                            for (const std::string& e : dirs) {
                                                if (startupDirPathEqual(e, path)) {
                                                    toast_.show("", "已在常用目录中",
                                                                ui_kit::ToastLevel::Info);
                                                    return;
                                                }
                                            }
                                            dirs.push_back(path);
                                            if (dirs.size() == 1)
                                                settingsPtr->startupDir = path;  // 首条自动默认
                                            const StartupDirConvergence conv =
                                                convergeStartupDirs(
                                                    dirs, settingsPtr->startupDir);
                                            dirs = conv.dirs;
                                            settingsPtr->startupDir = conv.defaultDir;
                                        });
                                    inner.text("term.set.dirs.add.label")
                                        .position(0.0f, y)
                                        .size(addW, 32.0f)
                                        .text("+ 添加目录")
                                        .fontSize(core::theme::scaled(13.0f))
                                        .color(addDisabled ? t.colors.textDisabled
                                                           : t.colors.textPrimary)
                                        .horizontalAlign(eui::HorizontalAlign::Center)
                                        .verticalAlign(eui::VerticalAlign::Center);
                                }
                                y += 32.0f;
                            });
                    })
                    .build();

                // 底部行（sticky：卡外固定，不随内滚 §6）：分隔线 + 恢复默认 + 应用
                const float footerY = cardY + cardH - kPanelPad - 32.0f;
                ui.rect("term.set.sep")
                    .position(cardX + kPanelPad, footerY - 12.0f - 1.0f)
                    .size(innerW, 1.0f)
                    .color(t.colors.borderMuted);
                const float resetW = ui_kit::cachedTextWidth("恢复默认", core::theme::scaled(13.0f), 400) + 24.0f;
                ui.rect("term.set.reset")
                    .position(cardX + kPanelPad, footerY)
                    .size(resetW, 32.0f)
                    .radius(6.0f)
                    .states(kTransparent, t.colors.hover, t.colors.hover)
                    .onClick([sp]() {
                        *sp = TerminalSettings{};
                    });
                ui.text("term.set.reset.label")
                    .position(cardX + kPanelPad, footerY)
                    .size(resetW, 32.0f)
                    .text("恢复默认")
                    .fontSize(core::theme::scaled(13.0f))
                    .color(t.colors.textSecondary)
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .verticalAlign(eui::VerticalAlign::Center);
                const float doneW = ui_kit::cachedTextWidth("应用", core::theme::scaled(14.0f), 400) + 40.0f;
                ui.rect("term.set.done")
                    .position(cardX + cardW - kPanelPad - doneW, footerY)
                    .size(doneW, 32.0f)
                    .radius(6.0f)
                    .states(doneBg, doneHover, doneHover)
                    .onClick([this]() {
                        // Q-06：应用 = 提交通道（module 落库+新会话参数生效；与设置页端口卡同名语义）
                        if (onPanelResult_) onPanelResult_(true);
                        else closeSettings();
                    });
                ui.text("term.set.done.label")
                    .position(cardX + cardW - kPanelPad - doneW, footerY)
                    .size(doneW, 32.0f)
                    .text("应用")
                    .fontSize(core::theme::scaled(14.0f))
                    .color(t.colors.textPrimary)
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .verticalAlign(eui::VerticalAlign::Center);
            }

            // need#452：单实例 toast（删除/添加/失效反馈），显隐由状态位控制
            ui_kit::drawToast(ui, screen, "term.toast", toast_,
                              core::theme::componentTokensWeChat(t));
        });

    // TermPerf UI 侧 5s 汇总（bug248 临时诊断）
    {
        const auto composeT1 = std::chrono::steady_clock::now();
        const double ms =
            std::chrono::duration<double, std::milli>(composeT1 - composeT0).count();
        pf.composeMs += ms;
        pf.composeMaxMs = std::max(pf.composeMaxMs, ms);
        pf.frames++;
        if (!pf.hasLog) {
            pf.lastLog = composeT1;
            pf.hasLog = true;
        } else if (composeT1 - pf.lastLog >= std::chrono::seconds(5)) {
            char line[256];
            const double avgGap = pf.frames > 1 ? pf.gapMs / static_cast<double>(pf.frames - 1)
                                                : 0.0;
            std::snprintf(line, sizeof(line),
                          "TermPerf: composeMs=%.1f maxComposeMs=%.1f frames=%d "
                          "pollMs=%.1f maxPollMs=%.1f frameGapMs=%.1f/%.1f",
                          pf.composeMs, pf.composeMaxMs, pf.frames, pf.pollMs, pf.pollMaxMs,
                          avgGap, pf.gapMaxMs);
            LOG_INFO(line);
            pf.composeMs = 0.0;
            pf.pollMs = 0.0;
            pf.gapMs = 0.0;
            pf.composeMaxMs = 0.0;
            pf.pollMaxMs = 0.0;
            pf.gapMaxMs = 0.0;
            pf.frames = 0;
            pf.lastLog = composeT1;
        }
    }

    lastViewRows_ = layout.rows;
    lastViewCols_ = layout.cols;
    if (act != nullptr) {
        lastFrameRowsSeen_ = frame.rows;
        lastFrameColsSeen_ = frame.cols;
    } else {
        lastFrameRowsSeen_ = 0;
        lastFrameColsSeen_ = 0;
    }
    // Cmd+C 兜底路径：module 级 onKeyEvent 捕 super+C → TerminalPage::selectionText（见 module_terminal.cpp）
    return layout;
}

} // namespace terminal
