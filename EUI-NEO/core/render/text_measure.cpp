// text_measure —— 测量：TextMetrics/caret 停靠点/TextSizeCache/measure* 静态成员。
// TU 分工见 core/render/text_internal.h 头注。逐字平移自拆分前的 text.cpp。

#include "core/render/text_internal.h"
#include "core/render/text_kinsoku.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>

namespace core {

namespace {

constexpr std::size_t kTextSizeCacheCapacity = 1024;

struct TextSizeCacheKey {
    std::string text;
    std::string fontFamily;
    float fontSize = 0.0f;
    float maxWidth = 0.0f;
    float lineHeight = 0.0f;
    int fontWeight = 0;
    bool wrap = false;
    /// overflow 必须进 key：Ellipsis 会改变测量宽度，漏了就命中旧条目拿到错尺寸。
    /// 与本字段的构造、operator==、hash 三处必须同步。
    TextOverflow overflow = TextOverflow::Clip;
    /// letterSpacing 同理必须进 key：它改变测宽，漏了同样会命中旧条目拿到错尺寸。
    float letterSpacing = 0.0f;
    /// maxLines 改变测量行数与高度，同样进 key。
    int maxLines = 0;

    bool operator==(const TextSizeCacheKey& other) const {
        return text == other.text &&
               fontFamily == other.fontFamily &&
               fontSize == other.fontSize &&
               maxWidth == other.maxWidth &&
               lineHeight == other.lineHeight &&
               fontWeight == other.fontWeight &&
               wrap == other.wrap &&
               overflow == other.overflow &&
               letterSpacing == other.letterSpacing &&
               maxLines == other.maxLines;
    }
};

struct TextSizeCacheKeyHash {
    std::size_t operator()(const TextSizeCacheKey& key) const {
        std::size_t value = std::hash<std::string>{}(key.text);
        const auto combine = [&](std::size_t part) {
            value ^= part + 0x9e3779b9u + (value << 6u) + (value >> 2u);
        };
        combine(std::hash<std::string>{}(key.fontFamily));
        combine(std::hash<float>{}(key.fontSize));
        combine(std::hash<float>{}(key.maxWidth));
        combine(std::hash<float>{}(key.lineHeight));
        combine(std::hash<int>{}(key.fontWeight));
        combine(std::hash<bool>{}(key.wrap));
        combine(std::hash<int>{}(static_cast<int>(key.overflow)));
        combine(std::hash<float>{}(key.letterSpacing));
        combine(std::hash<int>{}(key.maxLines));
        return value;
    }
};

struct TextSizeCacheEntry {
    Vec2 size;
    std::uint64_t lastUsed = 0;
};

struct TextSizeCache {
    std::unordered_map<TextSizeCacheKey, TextSizeCacheEntry, TextSizeCacheKeyHash> entries;
    std::uint64_t accessTick = 0;
};

TextSizeCache& sharedTextSizeCache() {
    static TextSizeCache cache;
    return cache;
}

TextPrimitive::TextMetrics makeTextMetrics(const std::string& text,
                                           const std::vector<TextPrimitive::ShapedGlyph>& shaped) {
    TextPrimitive::TextMetrics metrics;
    metrics.byteIndices.reserve(shaped.size() + 1);
    metrics.caretX.reserve(shaped.size() + 1);
    auto addStop = [&](int byteIndex, float x) {
        byteIndex = std::clamp(byteIndex, 0, static_cast<int>(text.size()));
        if (!metrics.byteIndices.empty() && metrics.byteIndices.back() == byteIndex) {
            metrics.caretX.back() = x;
            return;
        }
        metrics.byteIndices.push_back(byteIndex);
        metrics.caretX.push_back(x);
    };

    addStop(0, 0.0f);

    float cursorX = 0.0f;
    for (const TextPrimitive::ShapedGlyph& glyph : shaped) {
        const float startX = cursorX;
        cursorX += glyph.advance;
        addStop(glyph.byteStart, startX);
        addStop(glyph.byteEnd, cursorX);
    }

    metrics.width = cursorX;
    addStop(static_cast<int>(text.size()), metrics.width);
    return metrics;
}

} // namespace

namespace text_detail {

void clearSharedFontStackCache() {
    ++defaultFontConfigurationRevision();
    FontStackCache& cache = sharedFontStackCache();
    cache.entries.clear();
    cache.accessTick = 0;

    TextSizeCache& sizeCache = sharedTextSizeCache();
    sizeCache.entries.clear();
    sizeCache.accessTick = 0;
}

} // namespace text_detail

float TextPrimitive::Impl::measureTextWidth(const std::string& text,
                                      const std::string& fontFamily,
                                      float fontSize,
                                      int fontWeight) {
    return measureTextMetrics(text, fontFamily, fontSize, fontWeight).width;
}

TextPrimitive::FontLineMetrics TextPrimitive::measureFontLineMetrics(const std::string& fontFamily,
                                                                     float fontSize,
                                                                     int fontWeight) {
    FontLineMetrics out;
    const float size = std::max(1.0f, fontSize);
    const std::string fontPath = Impl::resolveFontPath(fontFamily, fontWeight);
    if (fontPath.empty()) {
        return out;
    }
    auto holder = text_detail::loadSharedFontStack(fontPath, size, fontWeight);
    if (!holder || holder->faces.empty()) {
        return out;
    }
    const text_detail::FontFace& face = holder->faces.front();
    out.ascent = face.ascent;
    out.descent = face.descent;
    out.lineGap = face.lineGap;
    return out;
}

TextPrimitive::TextMetrics TextPrimitive::Impl::measureTextMetrics(const std::string& text,
                                                             const std::string& fontFamily,
                                                             float fontSize,
                                                             int fontWeight) {
    TextMetrics empty;
    empty.byteIndices = {0};
    empty.caretX = {0.0f};
    if (text.empty()) {
        return empty;
    }

    const float size = std::max(1.0f, fontSize);
    const std::string fontPath = resolveFontPath(fontFamily, fontWeight);
    auto holder = text_detail::loadSharedFontStack(fontPath, size, fontWeight);
    if (!holder || holder->faces.empty()) {
        return empty;
    }

    return makeTextMetrics(text, text_detail::shapeTextWithFontStack(*holder, text, size));
}

// 字距口径：每个字形 advance 之后都加、含末字形 ⇒ caretX 第 j 站 = 前 j 个字形累加，
// 与 Impl::shapeText 把 spacing 并入 advance 后的布局逐字一致（终端网格对齐，bug516）。
TextPrimitive::TextMetrics TextPrimitive::measureTextMetrics(const std::string& text,
                                                             const std::string& fontFamily,
                                                             float fontSize,
                                                             int fontWeight,
                                                             float letterSpacing) {
    TextMetrics metrics = Impl::measureTextMetrics(text, fontFamily, fontSize, fontWeight);
    for (std::size_t stop = 0; stop < metrics.caretX.size(); ++stop) {
        metrics.caretX[stop] += static_cast<float>(stop) * letterSpacing;
    }
    if (!metrics.caretX.empty()) {
        metrics.width += static_cast<float>(metrics.caretX.size() - 1) * letterSpacing;
    }
    return metrics;
}

float TextPrimitive::measureTextWidth(const std::string& text,
                                      const std::string& fontFamily,
                                      float fontSize,
                                      int fontWeight,
                                      float letterSpacing) {
    return measureTextMetrics(text, fontFamily, fontSize, fontWeight, letterSpacing).width;
}

Vec2 TextPrimitive::Impl::measureTextSize(const TextStyle& style) {
    TextSizeCache& cache = sharedTextSizeCache();
    // Ellipsis 下即使 wrap == false，maxWidth 也参与测量（Clip 保持旧语义）。
    const bool ellipsisActive = style.overflow == TextOverflow::Ellipsis && !style.wrap && style.maxWidth > 0.0f;
    TextSizeCacheKey cacheKey{
        style.text,
        style.fontFamily,
        style.fontSize,
        (style.wrap || ellipsisActive) ? style.maxWidth : 0.0f,
        style.lineHeight,
        style.fontWeight,
        style.wrap,
        style.overflow,
        style.letterSpacing,
        style.wrap ? style.maxLines : 0
    };
    const auto cached = cache.entries.find(cacheKey);
    if (cached != cache.entries.end()) {
        cached->second.lastUsed = ++cache.accessTick;
        return cached->second.size;
    }

    const float lineHeight = style.lineHeight > 0.0f ? style.lineHeight : style.fontSize * 1.2f;
    const bool constrainWidth = style.wrap || ellipsisActive;
    const float maxWidth = constrainWidth && style.maxWidth > 0.0f ? style.maxWidth : 0.0f;
    float measuredWidth = 0.0f;
    int lineCount = 0;
    // 与 rebuildLayout 同口径：wrap + maxLines>0 达上限即截断，高度封顶 maxLines 行
    // 已知局限：末行省略号回缩宽度未计入 measuredWidth（只影响无显式 size 的自适应文本，
    // 现有调用均显式 size）。
    bool hitMaxLines = false;

    size_t paragraphStart = 0;
    while (paragraphStart <= style.text.size()) {
        const size_t newline = style.text.find('\n', paragraphStart);
        const size_t paragraphEnd = newline == std::string::npos ? style.text.size() : newline;
        std::string paragraph = style.text.substr(paragraphStart, paragraphEnd - paragraphStart);
        if (!paragraph.empty() && paragraph.back() == '\r') {
            paragraph.pop_back();
        }

        const TextMetrics metrics = TextPrimitive::measureTextMetrics(
            paragraph, style.fontFamily, style.fontSize, style.fontWeight, style.letterSpacing);
        float lineWidth = 0.0f;
        ++lineCount;
        const std::size_t glyphCount = metrics.caretX.empty() ? 0u : metrics.caretX.size() - 1u;
        // 恰好等于 maxWidth 不加省略号。与 rebuildLayout 共用 ellipsisKeepCount，
        // 且 caretX 就是 shaped glyph 的逐字 advance 累加，因此测量宽度与渲染
        // 宽度逐位一致。
        if (ellipsisActive && !metrics.caretX.empty() && metrics.caretX.back() > maxWidth) {
            const float ellipsisWidth = TextPrimitive::measureTextWidth(
                text_detail::kEllipsisText, style.fontFamily, style.fontSize, style.fontWeight, style.letterSpacing);
            const std::size_t keep = text_detail::ellipsisKeepCount(
                glyphCount, maxWidth, ellipsisWidth,
                [&](std::size_t index) { return metrics.caretX[index + 1] - metrics.caretX[index]; });
            lineWidth = metrics.caretX[keep] + ellipsisWidth;
        } else {
            // need324 CJK 行首禁则：与 rebuildLayout 同判定同钳制（上方注释的
            // 「测量宽度与渲染宽度逐位一致」契约）。本迭代放置第 index-1 个字形，
            // 其起始字节 = byteIndices[index-1]——即断行后下一行的行首字符。
            int linePullCount = 0;
            for (size_t index = 1; index < metrics.caretX.size(); ++index) {
                const float advance = metrics.caretX[index] - metrics.caretX[index - 1];
                if (maxWidth > 0.0f && lineWidth > 0.0f && lineWidth + advance > maxWidth) {
                    const unsigned int nextCp = text_detail::decodeUtf8At(
                        paragraph, static_cast<std::size_t>(metrics.byteIndices[index - 1]));
                    if (linePullCount < 2 && text_detail::isProhibitedLineStart(nextCp)) {
                        ++linePullCount;
                    } else {
                        if (style.wrap && style.maxLines > 0 && lineCount >= style.maxLines) {
                            measuredWidth = std::max(measuredWidth, lineWidth);
                            hitMaxLines = true;
                            break;
                        }
                        measuredWidth = std::max(measuredWidth, lineWidth);
                        lineWidth = 0.0f;
                        ++lineCount;
                        linePullCount = 0;
                    }
                }
                lineWidth += advance;
            }
        }
        if (hitMaxLines) {
            break;
        }
        measuredWidth = std::max(measuredWidth, lineWidth);

        if (newline == std::string::npos) {
            break;
        }
        if (style.wrap && style.maxLines > 0 && lineCount >= style.maxLines) {
            break;
        }
        paragraphStart = newline + 1;
    }

    const Vec2 measuredSize{measuredWidth, static_cast<float>(lineCount) * lineHeight};
    if (cache.entries.size() >= kTextSizeCacheCapacity) {
        const auto oldest = std::min_element(cache.entries.begin(), cache.entries.end(),
                                             [](const auto& left, const auto& right) {
                                                 return left.second.lastUsed < right.second.lastUsed;
                                             });
        if (oldest != cache.entries.end()) {
            cache.entries.erase(oldest);
        }
    }
    cache.entries.emplace(std::move(cacheKey), TextSizeCacheEntry{measuredSize, ++cache.accessTick});
    return measuredSize;
}

} // namespace core
