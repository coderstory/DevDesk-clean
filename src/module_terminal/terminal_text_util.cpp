#include "terminal_text_util.h"

#include <cstdint>
#include <cstring>
#include <vector>

namespace terminal {

namespace {
// UTF-8 首字节 → 该字符字节数（非法序列按 1 处理）
int utf8LeadLen(unsigned char lead) {
    if (lead < 0x80) return 1;
    if ((lead & 0xE0) == 0xC0) return 2;
    if ((lead & 0xF0) == 0xE0) return 3;
    if ((lead & 0xF8) == 0xF0) return 4;
    return 1;
}

} // namespace

int cellWidthOfCodepoint(uint32_t cp) {
    if (cp < 0x80) return 1;
    if (cp >= 0x2500 && cp <= 0x259F) return 1; // 框线 / 块元素
    if (cp >= 0x2800 && cp <= 0x28FF) return 1; // 盲文（Claude/opencode spinner、logo）
    if (cp >= 0x2190 && cp <= 0x21FF) return 1; // 箭头（TUI 提示符/流程）
    if (cp >= 0xE000 && cp <= 0xF8FF) return 1; // 私用区（Powerline / Nerd Font 图标）
    if (cp >= 0xFE00 && cp <= 0xFE0F) return 0; // 变体选择符：零宽
    if (cp >= 0x200B && cp <= 0x200F) return 0; // 零宽/方向格式符：零宽
    if (cp < 0x800) return 1;                   // 2 字节族
    return 2;                                   // CJK / emoji 等宽字
}

void utf8CharAt(const std::string& text, size_t i, int& byteLen, int& width) {
    if (i >= text.size()) {
        byteLen = 0;
        width = 0;
        return;
    }
    const unsigned char lead = static_cast<unsigned char>(text[i]);
    int len = utf8LeadLen(lead);
    if (static_cast<size_t>(len) > text.size() - i) len = static_cast<int>(text.size() - i);
    uint32_t cp = lead;
    if (len > 1) {
        cp = lead & (0xFFu >> (len + 1));
        for (int k = 1; k < len; ++k)
            cp = (cp << 6) | (static_cast<unsigned char>(text[i + static_cast<size_t>(k)]) & 0x3Fu);
    }
    byteLen = len;
    width = cellWidthOfCodepoint(cp);
}

bool isWordByte(unsigned char c) {
    if (c >= 0x80) return true; // CJK 等在 UTF-8 中为高位字节，按词处理
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           c == '_';
}

int textDisplayColumns(const std::string& text) {
    int col = 0;
    for (size_t i = 0; i < text.size();) {
        int len = 0;
        int w = 0;
        utf8CharAt(text, i, len, w);
        col += w;
        i += static_cast<size_t>(len);
    }
    return col;
}

std::pair<int, int> wordBoundsAt(const std::string& text, int col) {
    if (col < 0) return {0, 0};
    // 逐字符扫，记录每个字符的 [起列, 止列) 与是否词内
    struct Ch {
        int begin;
        int end;
        bool word;
    };
    std::vector<Ch> chars;
    for (size_t i = 0; i < text.size();) {
        const unsigned char lead = static_cast<unsigned char>(text[i]);
        int len = 0;
        int w = 0;
        utf8CharAt(text, i, len, w);
        const int begin = chars.empty() ? 0 : chars.back().end;
        chars.push_back({begin, begin + w, isWordByte(lead)});
        i += static_cast<size_t>(len);
    }
    if (chars.empty()) return {col, col + 1};
    // 定位列所在字符（宽字第二列也命中同一字符）
    size_t at = 0;
    bool found = false;
    for (size_t k = 0; k < chars.size(); ++k) {
        if (col >= chars[k].begin && col < chars[k].end) {
            at = k;
            found = true;
            break;
        }
    }
    if (!found) return {col, col + 1};
    if (!chars[at].word) return {chars[at].begin, chars[at].end};
    size_t lo = at;
    while (lo > 0 && chars[lo - 1].word) --lo;
    size_t hi = at;
    while (hi + 1 < chars.size() && chars[hi + 1].word) ++hi;
    return {chars[lo].begin, chars[hi].end};
}

namespace {
bool isTitleGlyphCp(uint32_t cp) {
    return (cp >= 0x1F000 && cp <= 0x1FFFF) || (cp >= 0x2190 && cp <= 0x21FF) ||
           (cp >= 0x2300 && cp <= 0x23FF) || (cp >= 0x2580 && cp <= 0x27BF) ||
           (cp >= 0x2800 && cp <= 0x28FF) || (cp >= 0x2B00 && cp <= 0x2BFF) ||
           (cp >= 0xFE00 && cp <= 0xFE0F);
}

// 下一个「算文字」字符的字节区间（跳过状态符；非法/截断序列按单字节原样参与比较）
const char* nextTitleTextChar(const char* p, const char* end, int& len) {
    while (p < end) {
        const int n = utf8LeadLen(static_cast<unsigned char>(*p));
        const int take = (static_cast<size_t>(n) <= static_cast<size_t>(end - p))
                             ? n
                             : static_cast<int>(end - p);
        uint32_t cp = static_cast<unsigned char>(*p);
        if (take > 1) {
            cp &= 0xFFu >> (take + 1);
            for (int k = 1; k < take; ++k)
                cp = (cp << 6) | (static_cast<unsigned char>(p[k]) & 0x3Fu);
        }
        if (!isTitleGlyphCp(cp)) {
            len = take;
            return p;
        }
        p += take;
    }
    len = 0;
    return end;
}
} // namespace

bool titleTextEqual(const std::string& a, const std::string& b) {
    const char* pa = a.data();
    const char* pb = b.data();
    const char* ea = pa + a.size();
    const char* eb = pb + b.size();
    while (true) {
        int la = 0;
        int lb = 0;
        pa = nextTitleTextChar(pa, ea, la);
        pb = nextTitleTextChar(pb, eb, lb);
        if (la != lb) return false;
        if (la == 0) return true; // 两边同时到尾
        if (std::memcmp(pa, pb, static_cast<size_t>(la)) != 0) return false;
        pa += la;
        pb += lb;
    }
}

} // namespace terminal
