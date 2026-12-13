#include "terminal_links.h"

#include <cstring>

#include "terminal_text_util.h"

namespace terminal {

namespace {

// —— 截止与剥尾 ——

bool isAsciiSpace(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

// 链接实体到此截止：空白与常见包裹/分隔符
bool isStopByte(char c) {
    return isAsciiSpace(c) || c == '"' || c == '\'' || c == '<' || c == '>' || c == '|' ||
           c == '`';
}

bool isTrailingAsciiPunct(char c) {
    return c == '.' || c == ',' || c == ';' || c == ':' || c == '!' || c == '?';
}

bool isCloser(char c) { return c == ')' || c == ']' || c == '}'; }

// 尾字符 closer 在 [begin,end) 内的闭括号多于开括号 → 是句读包裹而非实体自身的括号
bool unbalancedCloser(const std::string& text, size_t begin, size_t end, char closer) {
    const char opener = closer == ')' ? '(' : (closer == ']' ? '[' : '{');
    int opens = 0;
    int closes = 0;
    for (size_t k = begin; k < end; ++k) {
        if (text[k] == opener) ++opens;
        else if (text[k] == closer) ++closes;
    }
    return closes > opens;
}

// 尾部要连续剥掉的全角标点（各 3 字节 UTF-8）：，。；：！？）】
const char* const kTrailingCjkPunct[] = {
    "\xEF\xBC\x8C", // ，
    "\xE3\x80\x82", // 。
    "\xEF\xBC\x9B", // ；
    "\xEF\xBC\x9A", // ：
    "\xEF\xBC\x81", // ！
    "\xEF\xBC\x9F", // ？
    "\xEF\xBC\x89", // ）
    "\xE3\x80\x91", // 】
};

size_t stripTrailingPunct(const std::string& text, size_t begin, size_t end, LinkKind kind) {
    while (end > begin) {
        const char last = text[end - 1];
        // 括号按配平剥离：实体自身成对的括号（Wikipedia 式 URL 等）保留
        if (isCloser(last)) {
            if (!unbalancedCloser(text, begin, end, last)) break;
            --end;
            continue;
        }
        // 路径可以点结尾（目录名含点），URL 尾点按句读剥
        if (last == '.' && kind == LinkKind::Path) break;
        if (isTrailingAsciiPunct(last)) {
            --end;
            continue;
        }
        bool stripped = false;
        if (end - begin >= 3) {
            for (const char* punct : kTrailingCjkPunct) {
                if (std::memcmp(text.data() + end - 3, punct, 3) == 0) {
                    end -= 3;
                    stripped = true;
                    break;
                }
            }
        }
        if (!stripped) break;
    }
    return end;
}

size_t scanEntityEnd(const std::string& text, size_t begin, LinkKind kind) {
    size_t end = begin;
    while (end < text.size() && !isStopByte(text[end])) ++end;
    return stripTrailingPunct(text, begin, end, kind);
}

// —— 前缀判定 ——

bool isAsciiWordByte(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

// 左侧紧邻 ASCII 词字节 → 候选是更长单词的一部分（如相对路径 a/b），不识别
bool embeddedInWord(const std::string& text, size_t at) {
    return at > 0 && isAsciiWordByte(text[at - 1]);
}

bool isAsciiLetter(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

bool startsWithNoCase(const std::string& text, size_t at, const char* prefix) {
    for (size_t i = 0; prefix[i] != '\0'; ++i) {
        if (at + i >= text.size()) return false;
        char a = text[at + i];
        char b = prefix[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

bool containsPathSeparator(const std::string& text, size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
        if (text[i] == '/' || text[i] == '\\') return true;
    }
    return false;
}

bool isAsciiDigit(char c) { return c >= '0' && c <= '9'; }

// [begin,end) 全为数字且不超 int 上界 → 写入 out
bool parseNumber(const std::string& text, size_t begin, size_t end, int& out) {
    if (begin >= end) return false;
    long long value = 0;
    for (size_t i = begin; i < end; ++i) {
        if (!isAsciiDigit(text[i])) return false;
        value = value * 10 + (text[i] - '0');
        if (value > 2147483647LL) return false;
    }
    out = static_cast<int>(value);
    return true;
}

// path:line(:col) 的尾部解析：成功时 pathEnd 指向路径末（不含 ':'），line/column 取值。
// 单数字形式 path:12 / 双数字 path:12:5；两数字要求第一段前有 ':'，避免把路径里
// 以数字结尾的片段（如 a1:12）误当 line:col。
bool parsePathLineSuffix(const std::string& text, size_t begin, size_t end, size_t& pathEnd,
                         int& line, int& column) {
    if (end <= begin) return false;
    size_t d2begin = end;
    while (d2begin > begin && isAsciiDigit(text[d2begin - 1])) --d2begin;
    if (d2begin == end || d2begin == begin || text[d2begin - 1] != ':') return false;
    int second = 0;
    if (!parseNumber(text, d2begin, end, second)) return false;
    const size_t colon = d2begin - 1;

    size_t d1begin = colon;
    while (d1begin > begin && isAsciiDigit(text[d1begin - 1])) --d1begin;
    if (d1begin < colon && d1begin > begin && text[d1begin - 1] == ':') {
        int first = 0;
        if (parseNumber(text, d1begin, colon, first)) {
            pathEnd = d1begin - 1;
            line = first;
            column = second;
            return pathEnd > begin;
        }
    }
    pathEnd = colon;
    line = second;
    column = 0;
    return pathEnd > begin;
}

} // namespace

std::vector<LinkSpan> findLinks(const std::string& lineText) {
    std::vector<LinkSpan> links;
    // 列随字节游标单次前缀推进（begin/colEnd 就地累加，不再每条链接 substr 全扫）
    size_t i = 0;
    int col = 0;
    while (i < lineText.size()) {
        LinkKind kind = LinkKind::Url;
        size_t schemeLen = 0;
        bool matched = false;

        if (startsWithNoCase(lineText, i, "https://")) {
            matched = true;
            schemeLen = 8;
        } else if (startsWithNoCase(lineText, i, "http://")) {
            matched = true;
            schemeLen = 7;
        }

        if (!matched) {
            const char c0 = lineText[i];
            const char c1 = (i + 1 < lineText.size()) ? lineText[i + 1] : '\0';
            const char c2 = (i + 2 < lineText.size()) ? lineText[i + 2] : '\0';
            const bool wordBefore = embeddedInWord(lineText, i);
            bool isPath = false;
            if (c0 == '~' && c1 == '/') {
                isPath = !wordBefore;
            } else if (isAsciiLetter(c0) && c1 == ':' && (c2 == '\\' || c2 == '/')) {
                isPath = !wordBefore;
            } else if (c0 == '/' && i + 1 < lineText.size() && c1 != '/' && c1 != '*' &&
                       (i == 0 || (lineText[i - 1] != '/' && lineText[i - 1] != '*'))) {
                // '//' 注释与 '/*' 块注释开头不算路径
                isPath = !wordBefore;
            }
            if (isPath) {
                kind = LinkKind::Path;
                matched = true;
            }
            // 含 '/' 的相对路径 + :line(:col)：只有带定位后缀才识别（a/b 本身不算）
            if (!matched && !wordBefore) {
                const size_t probeEnd = scanEntityEnd(lineText, i, LinkKind::Url);
                size_t pathEnd = 0;
                int lineNo = 0;
                int colNo = 0;
                if (probeEnd > i + 1 &&
                    parsePathLineSuffix(lineText, i, probeEnd, pathEnd, lineNo, colNo) &&
                    containsPathSeparator(lineText, i, pathEnd)) {
                    kind = LinkKind::Path;
                    matched = true;
                }
            }
        }

        if (!matched) {
            int len = 0;
            int w = 0;
            utf8CharAt(lineText, i, len, w);
            col += w;
            i += static_cast<size_t>(len);
            continue;
        }

        const size_t begin = i;
        size_t end = scanEntityEnd(lineText, begin, kind);
        // path:line(:col)：target 只留路径（打开契约不变），区间覆盖整段定位符。
        size_t targetEnd = end;
        int lineNo = 0;
        int colNo = 0;
        if (kind == LinkKind::Path) {
            if (!parsePathLineSuffix(lineText, begin, end, targetEnd, lineNo, colNo)) {
                // 尾巴带句读（如 "file:12:"）：剥掉后重试，链接区间也止于定位号
                const size_t trimmed = stripTrailingPunct(lineText, begin, end, LinkKind::Url);
                if (trimmed != end && trimmed > begin &&
                    parsePathLineSuffix(lineText, begin, trimmed, targetEnd, lineNo, colNo)) {
                    end = trimmed;
                } else {
                    targetEnd = end;
                    lineNo = 0;
                    colNo = 0;
                }
            }
        }
        // [begin,end) 的列宽一次前向累加；每字节只被累加一次（i 跳到 end）
        int colEnd = col;
        for (size_t k = begin; k < end;) {
            int len = 0;
            int w = 0;
            utf8CharAt(lineText, k, len, w);
            colEnd += w;
            k += static_cast<size_t>(len);
        }
        bool valid = false;
        if (kind == LinkKind::Url) {
            valid = end > begin + schemeLen; // scheme 之后至少一个字节实体
        } else {
            valid = targetEnd > begin + 1 &&
                    containsPathSeparator(lineText, begin, targetEnd);
        }
        if (valid && colEnd > col) {
            LinkSpan span;
            span.colBegin = col;
            span.colEnd = colEnd;
            span.target = lineText.substr(begin, targetEnd - begin);
            span.kind = kind;
            span.line = lineNo;
            span.column = colNo;
            links.push_back(std::move(span));
        }
        if (end > i) {
            i = end;
            col = colEnd;
        } else {
            int len = 0;
            int w = 0;
            utf8CharAt(lineText, i, len, w);
            col += w;
            i += static_cast<size_t>(len);
        }
    }
    return links;
}

const LinkSpan* linkAtColumn(const std::vector<LinkSpan>& links, int col) {
    for (const auto& span : links) {
        if (col >= span.colBegin && col < span.colEnd) return &span;
    }
    return nullptr;
}

std::pair<int, int> hyperlinkRunBounds(const std::vector<uint16_t>& ids, int col) {
    if (col < 0 || col >= static_cast<int>(ids.size()) || ids[static_cast<size_t>(col)] == 0) {
        return {0, 0};
    }
    const uint16_t id = ids[static_cast<size_t>(col)];
    int begin = col;
    int end = col + 1;
    while (begin > 0 && ids[static_cast<size_t>(begin - 1)] == id) --begin;
    while (end < static_cast<int>(ids.size()) && ids[static_cast<size_t>(end)] == id) ++end;
    return {begin, end};
}

std::vector<std::pair<int, int>> hyperlinkRuns(const std::vector<uint16_t>& ids) {
    std::vector<std::pair<int, int>> runs;
    const int n = static_cast<int>(ids.size());
    int i = 0;
    while (i < n) {
        const uint16_t id = ids[static_cast<size_t>(i)];
        int j = i + 1;
        while (j < n && ids[static_cast<size_t>(j)] == id) ++j;
        if (id != 0) runs.emplace_back(i, j);
        i = j;
    }
    return runs;
}

std::string hyperlinkTooltipText(const std::string& url, std::size_t maxChars) {
    std::size_t bytes = 0;
    std::size_t chars = 0;
    while (bytes < url.size() && chars < maxChars) {
        const unsigned char c = static_cast<unsigned char>(url[bytes]);
        std::size_t len = 1;
        if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        if (bytes + len > url.size()) len = 1;  // 尾部残缺字节按单字节吞掉，不越界
        bytes += len;
        ++chars;
    }
    if (bytes >= url.size()) return url;
    return url.substr(0, bytes) + "…";
}

} // namespace terminal
