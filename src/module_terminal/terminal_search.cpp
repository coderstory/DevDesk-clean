// 池#365：终端历史搜索实现。纯逻辑（collectMatchLines / scrollOffsetToCenter）
// 与搜索条 UI（drawTerminalSearchBar）同居本 TU；屏上行拼串复用
// terminal_grid_widget 的 rowSliceText（同口径：cell 序列 → UTF-8）。
#include "terminal_search.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <regex>

#include "terminal_grid_widget.h"
#include "terminal_text_util.h"
#include "ui_kit/card.h"

#include "core/component_theme.h"

#include <components/input.h>

namespace terminal {

namespace {

// ASCII 大小写折算（locale 无关；非 ASCII 原样保留按位比较）
char asciiLower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool containsCaseInsensitive(const std::string& haystack, const std::string& needle) {
    if (needle.empty() || haystack.size() < needle.size()) return false;
    const size_t n = haystack.size() - needle.size();
    for (size_t i = 0; i <= n; ++i) {
        bool hit = true;
        for (size_t k = 0; k < needle.size(); ++k) {
            if (asciiLower(haystack[i + k]) != asciiLower(needle[k])) {
                hit = false;
                break;
            }
        }
        if (hit) return true;
    }
    return false;
}

std::regex_constants::syntax_option_type regexFlags(bool caseSensitive) {
    return caseSensitive
               ? std::regex_constants::ECMAScript
               : (std::regex_constants::ECMAScript | std::regex_constants::icase);
}

// regex 按 wchar 单元匹配：UTF-8 多字节字符不能被 "." 拆开（字节级 regex 会
// 命中半个字形，CJK 高亮错位）。unitStart 记每个 wchar 单元的字节起点，命中区间
// 靠它换回字节偏移；Windows wchar_t 为 UTF-16，增补平面拆代理对（两单元同起点）。
bool toWide(const std::string& text, std::wstring& out,
            std::vector<size_t>* unitStart) {
    out.clear();
    if (unitStart) unitStart->clear();
    for (size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        int len = 0;
        uint32_t cp = 0;
        if (c < 0x80) {
            len = 1;
            cp = c;
        } else if ((c & 0xE0) == 0xC0) {
            len = 2;
            cp = c & 0x1F;
        } else if ((c & 0xF0) == 0xE0) {
            len = 3;
            cp = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            len = 4;
            cp = c & 0x07;
        } else {
            return false;
        }
        if (i + static_cast<size_t>(len) > text.size()) return false;
        for (int k = 1; k < len; ++k) {
            const unsigned char cc = static_cast<unsigned char>(text[i + k]);
            if ((cc & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        const auto emit = [&](wchar_t unit) {
            if (unitStart) unitStart->push_back(i);
            out.push_back(unit);
        };
        if (sizeof(wchar_t) == 2 && cp > 0xFFFF) {
            const uint32_t v = cp - 0x10000;
            emit(static_cast<wchar_t>(0xD800 + (v >> 10)));
            emit(static_cast<wchar_t>(0xDC00 + (v & 0x3FF)));
        } else {
            emit(static_cast<wchar_t>(cp));
        }
        i += static_cast<size_t>(len);
    }
    return true;
}

} // namespace

namespace {

// 嵌套量词启发式：量词（* + ? {）作用于「自身含量词的组」→ 视为不可用。
// 这是保守判据不是完整 ReDoS 分析：`(a+)+` / `(\w+\s?)*` 会被拦，
// `(a+)?` 这类安全组合也一并拒绝（宁可回退子串，不赌 GUI 线程卡死）。
// 正确跳过转义、字符类与 `(?:` / `(?<name>` 等组前缀；未闭合结构交给下方编译探测。
bool hasNestedQuantifier(const std::string& p) {
    bool escaped = false;
    bool inClass = false;
    bool justOpened = false;      // 上一个非转义字符是 '('，用于识别 '(?'
    bool lastAtomNested = false;  // 紧邻原子（字符/转义/组）内部已含量词
    std::vector<bool> levelHasQuant(1, false); // 每层组内是否出现过量词
    for (char c : p) {
        if (escaped) {
            escaped = false;
            lastAtomNested = false;
            justOpened = false;
            continue;
        }
        if (inClass) {
            if (c == '\\') escaped = true;
            else if (c == ']') inClass = false;
            continue;
        }
        switch (c) {
        case '\\':
            escaped = true;
            lastAtomNested = false;
            justOpened = false;
            break;
        case '[':
            inClass = true;
            lastAtomNested = false;
            justOpened = false;
            break;
        case '(':
            levelHasQuant.push_back(false);
            lastAtomNested = false;
            justOpened = true;
            break;
        case ')': {
            const bool inner = levelHasQuant.size() > 1 ? levelHasQuant.back() : false;
            if (levelHasQuant.size() > 1) levelHasQuant.pop_back();
            lastAtomNested = inner;
            if (inner && !levelHasQuant.empty()) levelHasQuant.back() = true;
            justOpened = false;
            break;
        }
        case '*':
        case '+':
        case '{':
            if (lastAtomNested) return true;
            levelHasQuant.back() = true;
            lastAtomNested = false;
            justOpened = false;
            break;
        case '?':
            if (justOpened) { // '(?:' / '(?=' / '(?!' / '(?<...' 的组语法，不是量词
                justOpened = false;
                lastAtomNested = false;
            } else {
                if (lastAtomNested) return true;
                levelHasQuant.back() = true;
                lastAtomNested = false;
            }
            break;
        case '|':
        case '^':
        case '$':
        default:
            lastAtomNested = false;
            justOpened = false;
            break;
        }
    }
    return false;
}

} // namespace

bool searchPatternUsable(const std::string& pattern, bool regexMode) {
    if (!regexMode) return true;
    if (pattern.size() > kSearchPatternMaxBytes) return false;
    if (hasNestedQuantifier(pattern)) return false;
    std::wstring wide;
    if (!toWide(pattern, wide, nullptr)) return false;
    try {
        std::wregex probe(wide);
        return true;
    } catch (const std::regex_error&) {
        return false;
    }
}

namespace {

// 每行每帧重编 wregex 是热点：按 (pattern, caseSensitive) 缓存编译结果，MRU 上限 8。
// 不可用模式也缓存 nullptr，命中路径不再做 UTF-8→wide 转换或编译。
// shortcut: 固定 8 条 MRU，UI 搜索查询几乎总在当前一条；多查询轮换超出即重编，无需升级。
constexpr size_t kRegexCacheMax = 8;

struct CachedRegex {
    std::string pattern;
    bool caseSensitive = false;
    std::shared_ptr<const std::wregex> re; // nullptr = 该模式不可用
};

std::mutex g_regexCacheMutex;
std::vector<CachedRegex> g_regexCache; // MRU 在前

std::shared_ptr<const std::wregex> regexForPattern(const std::string& pattern,
                                                   bool caseSensitive) {
    {
        std::lock_guard<std::mutex> lock(g_regexCacheMutex);
        for (size_t i = 0; i < g_regexCache.size(); ++i) {
            if (g_regexCache[i].caseSensitive == caseSensitive &&
                g_regexCache[i].pattern == pattern) {
                CachedRegex hit = std::move(g_regexCache[i]);
                g_regexCache.erase(g_regexCache.begin() + static_cast<long>(i));
                g_regexCache.insert(g_regexCache.begin(), std::move(hit));
                return g_regexCache.front().re;
            }
        }
    }
    std::shared_ptr<const std::wregex> re;
    std::wstring wide;
    if (searchPatternUsable(pattern, true) && toWide(pattern, wide, nullptr)) {
        try {
            re = std::make_shared<const std::wregex>(wide, regexFlags(caseSensitive));
        } catch (const std::regex_error&) {
            re = nullptr;
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_regexCacheMutex);
        if (g_regexCache.size() >= kRegexCacheMax) g_regexCache.pop_back();
        g_regexCache.insert(g_regexCache.begin(), {pattern, caseSensitive, re});
    }
    return re;
}

} // namespace

std::vector<MatchSpan> findMatchColumns(const std::string& text, const std::string& needle,
                                        bool caseSensitive, bool regexMode) {
    std::vector<MatchSpan> out;
    // 不能按字节长度预剪：正则模式可能比文本长（"(ab)+" 匹配 "ab"），子串路径自己会筛。
    if (needle.empty() || text.empty()) return out;

    // 每个字节偏移对应的终端列与前缀宽（命中起点/终点换算用）
    std::vector<int> colAtByte(text.size() + 1, 0);
    int col = 0;
    for (size_t i = 0; i < text.size();) {
        colAtByte[i] = col;
        int len = 0;
        int w = 0;
        utf8CharAt(text, i, len, w);
        // 该字符的多字节余位共享同一列（命中落在字符内部时不产生错位）
        for (size_t k = 1; static_cast<size_t>(len) > k && i + k < text.size(); ++k)
            colAtByte[i + k] = col;
        col += w;
        i += static_cast<size_t>(len);
    }
    colAtByte[text.size()] = col;

    // 正则：模式/单行超限、护栏拒绝或编译失败 → 落回下方子串路径（不抛异常）
    if (regexMode && text.size() <= kSearchLineMaxBytes) {
        const std::shared_ptr<const std::wregex> re = regexForPattern(needle, caseSensitive);
        if (re) {
            std::wstring wideText;
            std::vector<size_t> unitStart;
            if (toWide(text, wideText, &unitStart)) {
                try {
                    for (std::wsregex_iterator it(wideText.begin(), wideText.end(), *re), end;
                         it != end; ++it) {
                        const std::wsmatch& m = *it;
                        // 非重叠契约不变；零长命中不产生高亮段
                        if (m.length() == 0) continue;
                        const size_t wBegin = static_cast<size_t>(m.position());
                        const size_t wEnd = wBegin + static_cast<size_t>(m.length());
                        const size_t beginByte = unitStart[wBegin];
                        const size_t endByte =
                            wEnd < unitStart.size() ? unitStart[wEnd] : text.size();
                        const int colBegin = colAtByte[beginByte];
                        const int colEnd = colAtByte[endByte];
                        if (colEnd > colBegin) out.push_back({colBegin, colEnd});
                    }
                    return out;
                } catch (const std::regex_error&) {
                    out.clear(); // 意外匹配失败：按子串继续
                }
            }
        }
    }

    // 子串：区分大小写直接用原文；否则等长小写副本做匹配（偏移与原文一致）
    std::string lowered;
    std::string needleLower;
    const std::string* haystack = &text;
    const std::string* pattern = &needle;
    if (!caseSensitive) {
        lowered = text;
        for (char& c : lowered) c = asciiLower(c);
        needleLower = needle;
        for (char& c : needleLower) c = asciiLower(c);
        haystack = &lowered;
        pattern = &needleLower;
    }

    size_t from = 0;
    while (from + pattern->size() <= haystack->size()) {
        const size_t pos = haystack->find(*pattern, from);
        if (pos == std::string::npos) break;
        const size_t endByte = pos + pattern->size();
        const int colBegin = colAtByte[pos];
        const int colEnd = colAtByte[endByte];
        if (colEnd > colBegin) out.push_back({colBegin, colEnd});
        from = pos + pattern->size(); // 契约：互不重叠（"aaaa" 搜 "aa" → 0..2 / 2..4）
    }
    return out;
}

std::vector<int> collectMatchLines(
    const std::string& needle, int totalLines, int scrollbackCount,
    const std::function<bool(int, std::string&)>& scrollbackLine,
    const platform::TerminalFrame& frame, bool caseSensitive, bool regexMode) {
    std::vector<int> out;
    if (needle.empty() || totalLines <= 0) return out;
    // 正则在循环外编译一次；编译失败/超长 → 全程子串
    const bool useRegex = regexMode && searchPatternUsable(needle, true);
    std::wregex re;
    bool regexReady = false;
    if (useRegex) {
        std::wstring wideNeedle;
        if (toWide(needle, wideNeedle, nullptr)) {
            try {
                re = std::wregex(wideNeedle, regexFlags(caseSensitive));
                regexReady = true;
            } catch (const std::regex_error&) {
                // usable 已保证可编译；兜底退回子串
            }
        }
    }
    std::string text;
    std::wstring wideText;
    for (int line = 0; line < totalLines; ++line) {
        text.clear();
        if (line < scrollbackCount) {
            // 历史行：老→新序，取不到（裁剪/压缩）按空串——不中断整表扫描
            if (scrollbackLine) {
                (void)scrollbackLine(line, text);
            }
        } else if (!frame.cells.empty() && frame.cols > 0) {
            const int row = line - scrollbackCount;
            if (row < 0 || row >= frame.rows) continue;
            text = rowSliceText(
                &frame.cells[static_cast<size_t>(row) * frame.cols],
                frame.cols, 0, frame.cols);
        }
        bool hit = false;
        if (regexReady && text.size() <= kSearchLineMaxBytes &&
            toWide(text, wideText, nullptr)) {
            try {
                // 与高亮同口径：只有零长命中的行不算命中（`^` 不匹配任何行），
                // 存在非零长命中即算（`^foo` 仍命中）。
                for (std::wsregex_iterator it(wideText.begin(), wideText.end(), re), end;
                     it != end; ++it) {
                    if (it->length() != 0) {
                        hit = true;
                        break;
                    }
                }
            } catch (const std::regex_error&) {
                hit = caseSensitive ? text.find(needle) != std::string::npos
                                    : containsCaseInsensitive(text, needle);
            }
        } else {
            hit = caseSensitive ? text.find(needle) != std::string::npos
                                : containsCaseInsensitive(text, needle);
        }
        if (hit) out.push_back(line);
    }
    return out;
}

int scrollOffsetToCenter(int matchLine, int totalLines, int viewRows, int maxOffset) {
    if (viewRows <= 0 || maxOffset < 0) return 0;
    // 目标顶行 = 命中行上移半个视口（钳到内容顶）；偏移口径与网格换算同式：
    // startLine = max(0, totalLines - viewRows - scrollOffset)
    const int topLine = std::max(0, matchLine - viewRows / 2);
    return std::clamp(totalLines - viewRows - topLine, 0, maxOffset);
}

void drawTerminalSearchBar(eui::Ui& ui, float pageW, float gridTop,
                           const core::theme::Tokens& t,
                           TerminalSearchState& st,
                           const std::function<void()>& onClose) {
    if (!st.open) return;
    constexpr float kBarH = 36.0f;
    constexpr float kInputW = 200.0f;
    constexpr float kCountW = 72.0f;
    constexpr float kStepW = 26.0f;
    constexpr float kToggleW = 24.0f;
    constexpr float kCloseW = 28.0f;
    constexpr float kPad = 8.0f;
    const float stepX0 = kPad + kInputW + kPad;
    const float caseX = stepX0 + 2.0f * kStepW + 4.0f;
    const float regexX = caseX + kToggleW + 2.0f;
    const float countX = regexX + kToggleW + 4.0f;
    const float barW = countX + kCountW + kCloseW + kPad;
    const float x = std::max(12.0f, pageW - barW - 12.0f);
    const float y = gridTop + 8.0f;

    // 查询/开关变更 → 命中态作废（下次 Enter 从视口顶行重扫）
    const auto invalidate = [&st]() {
        st.matchLine = -1;
        st.matchOrdinal = 0;
        st.matchCount = 0;
        st.searched = false;
        st.pendingStep = false;
        st.regexFallback = false;
    };

    ui.stack("term.search.bar")
        .position(x, y)
        .size(barW, kBarH)
        .content([&] {
            ui.rect("term.search.bar.bg")
                .size(barW, kBarH)
                .color(ui_kit::cardSurface(t))
                .radius(t.sizes.radius)
                .border(1.0f, t.colors.borderDefault)
                .build();
            components::input(ui, "term.search.input")
                .position(kPad, (kBarH - 28.0f) * 0.5f)
                .size(kInputW, 28.0f)
                .value(st.query)
                .placeholder("搜索终端内容，Enter/↑↓ 切换")
                .fontSize(core::theme::scaled(13.0f))
                .theme(core::theme::componentTokens(t))
                .onChange([&st, invalidate](const std::string& v) {
                    st.query = v;
                    invalidate();
                })
                .onEnter([&st] { st.pendingStep = true; })
                .onCancel(onClose)
                .build();
            // 命中计数：未搜过留空；无匹配/第几处。右对齐省字面拼接宽度重算。
            std::string count;
            if (st.regexFallback) {
                count = "回退子串";
            } else if (st.searched && !st.query.empty()) {
                count = st.matchCount > 0
                    ? std::to_string(st.matchOrdinal) + "/" +
                          std::to_string(st.matchCount)
                    : std::string("无匹配");
            }
            // ↑/↓ 步进钮（M2 Task 2）：↑ = 上一处、↓ = 下一处；Enter 恒下一处
            ui.rect("term.search.prev.bg")
                .position(stepX0, (kBarH - 24.0f) * 0.5f)
                .size(24.0f, 24.0f)
                .radius(6.0f)
                .states(core::Color{0.0f, 0.0f, 0.0f, 0.0f}, t.colors.hover,
                        t.colors.primarySoftBg)
                .onClick([&st] {
                    st.stepDirection = -1;
                    st.pendingStep = true;
                })
                .build();
            ui.text("term.search.prev.icon")
                .position(stepX0, (kBarH - 24.0f) * 0.5f)
                .size(24.0f, 24.0f)
                .text("↑")
                .fontSize(core::theme::scaled(13.0f))
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .color(t.colors.textSecondary)
                .build();
            ui.rect("term.search.next.bg")
                .position(stepX0 + kStepW, (kBarH - 24.0f) * 0.5f)
                .size(24.0f, 24.0f)
                .radius(6.0f)
                .states(core::Color{0.0f, 0.0f, 0.0f, 0.0f}, t.colors.hover,
                        t.colors.primarySoftBg)
                .onClick([&st] {
                    st.stepDirection = 1;
                    st.pendingStep = true;
                })
                .build();
            ui.text("term.search.next.icon")
                .position(stepX0 + kStepW, (kBarH - 24.0f) * 0.5f)
                .size(24.0f, 24.0f)
                .text("↓")
                .fontSize(core::theme::scaled(13.0f))
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .color(t.colors.textSecondary)
                .build();
            // 大小写 / 正则开关：点击翻转状态并作废命中态（纯状态，Enter 才重扫）
            ui.rect("term.search.case.bg")
                .position(caseX, (kBarH - 24.0f) * 0.5f)
                .size(kToggleW, 24.0f)
                .radius(6.0f)
                .states(st.caseSensitive ? t.colors.primarySoftBg
                                         : core::Color{0.0f, 0.0f, 0.0f, 0.0f},
                        t.colors.hover, t.colors.primarySoftBg)
                .onClick([&st, invalidate] {
                    st.caseSensitive = !st.caseSensitive;
                    invalidate();
                })
                .build();
            ui.text("term.search.case.icon")
                .position(caseX, (kBarH - 24.0f) * 0.5f)
                .size(kToggleW, 24.0f)
                .text("Aa")
                .fontSize(core::theme::scaled(12.0f))
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .color(st.caseSensitive ? t.colors.primaryText : t.colors.textTertiary)
                .build();
            ui.rect("term.search.regex.bg")
                .position(regexX, (kBarH - 24.0f) * 0.5f)
                .size(kToggleW, 24.0f)
                .radius(6.0f)
                .states(st.regexMode ? t.colors.primarySoftBg
                                     : core::Color{0.0f, 0.0f, 0.0f, 0.0f},
                        t.colors.hover, t.colors.primarySoftBg)
                .onClick([&st, invalidate] {
                    st.regexMode = !st.regexMode;
                    invalidate();
                })
                .build();
            ui.text("term.search.regex.icon")
                .position(regexX, (kBarH - 24.0f) * 0.5f)
                .size(kToggleW, 24.0f)
                .text(".*")
                .fontSize(core::theme::scaled(12.0f))
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .color(st.regexMode ? t.colors.primaryText : t.colors.textTertiary)
                .build();
            ui.text("term.search.count")
                .position(countX, 0.0f)
                .size(kCountW, kBarH)
                .text(count)
                .fontSize(core::theme::scaled(12.0f))
                .lineHeight(kBarH)
                .horizontalAlign(eui::HorizontalAlign::Right)
                .verticalAlign(eui::VerticalAlign::Center)
                .color(st.regexFallback
                           ? t.colors.warningText
                           : (st.searched && st.matchCount == 0 && !st.query.empty()
                                  ? t.colors.errorText
                                  : t.colors.textTertiary))
                .build();
            // 关闭钮（Esc 同效，走 input onCancel）
            ui.rect("term.search.close.bg")
                .position(countX + kCountW, (kBarH - kCloseW) * 0.5f)
                .size(kCloseW, kCloseW)
                .radius(6.0f)
                .states(core::Color{0.0f, 0.0f, 0.0f, 0.0f}, t.colors.hover,
                        t.colors.primarySoftBg)
                .onClick(onClose)
                .build();
            ui.text("term.search.close.icon")
                .position(countX + kCountW, (kBarH - kCloseW) * 0.5f)
                .size(kCloseW, kCloseW)
                .icon(0xF00D)  // fa-xmark
                .fontSize(core::theme::scaled(13.0f))
                .lineHeight(kCloseW)
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .color(t.colors.textTertiary)
                .build();
        })
        .build();
}

} // namespace terminal
