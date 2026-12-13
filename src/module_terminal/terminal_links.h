// M2 Task 7：终端行内链接识别（URL / 绝对路径）。纯函数，可 doctest 直测。
// 列口径与 terminal_text_util 一致（ASCII 1 列、CJK/emoji 2 列）；目标为原文字节串。
#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace terminal {

enum class LinkKind { Url, Path };

struct LinkSpan {
    int colBegin = 0;      // 起始列（含）
    int colEnd = 0;        // 结束列（不含）
    std::string target;    // 打开目标（URL 原样 / 路径原样，不做解码/剥引号）
    LinkKind kind = LinkKind::Url;
    int line = 0;          // path:line(:col) 命中的行号（0 = 无）
    int column = 0;        // path:line:col 命中的列号（0 = 无）
};

// 扫描一行文本中所有链接（升序、互不重叠）。识别规则：
//  - URL：http:// 或 https:// 开头（大小写不敏感）；遇空白/引号/< > | ` 截止；
//    尾部连续剥掉 .,;:!?)]} 与中文标点 ，。；：！？）】
//  - 路径：'/' 开头（'//' 与 '/*' 除外）、'~/' 开头、盘符 'X:\' 或 'X:/' 开头；
//    同上截止与剥尾；实体长度 > 1 且含路径分隔符（'/' 或 '\'）
//  - path:line(:col)：上述路径或含 '/' 的相对路径 + ':' 数字 + 可选 ':' 数字；
//    target 只留路径（打开契约不变），line/column 记录定位；colEnd 覆盖整段
//  - 路径候选紧贴在 ASCII 词字符后不识别（'a/b' 这类相对路径不算链接）
std::vector<LinkSpan> findLinks(const std::string& lineText);

// 该列是否落在某个链接内（无则 nullptr）；区间为 [colBegin, colEnd)
const LinkSpan* linkAtColumn(const std::vector<LinkSpan>& links, int col);

// OSC 8 显式超链接：行内 id 数组中与 col 同一非零 id 的连续区间 [begin,end)。
// col 越界 / ids[col]==0 → {0,0}（无链接）。跨行不合并（调用方按屏上行传入）。
std::pair<int, int> hyperlinkRunBounds(const std::vector<uint16_t>& ids, int col);

// 整行 id 数组 → 全部非零 run（升序、互不重叠、左闭右开）。供恒态下划线一次画完
// 一行（bug#644①）；0 段跳过，相邻同 id 合并。
std::vector<std::pair<int, int>> hyperlinkRuns(const std::vector<uint16_t>& ids);

// 悬停提示文本：超 maxChars 个 UTF-8 码点即截断并追加 "…"（不切断多字节序列）。
std::string hyperlinkTooltipText(const std::string& url, std::size_t maxChars = 60);

} // namespace terminal
