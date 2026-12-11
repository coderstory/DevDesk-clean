// 终端文本 → 列坐标的小工具（M2 Task 2 双击选词用）。纯函数、可单测。
// 列口径唯一权威（findMatchColumns / findLinks 同口径，不得各自复制宽度表）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace terminal {

// 码点显示列宽：ASCII / 2 字节族 1 列；框线 U+2500–259F（框线 + 块元素）、
// 盲文 U+2800–28FF（TUI spinner/logo）、箭头 U+2190–21FF、私用区（Powerline/Nerd Font）
// 确定单宽；变体选择符 U+FE00–FE0F 与零宽格式符 U+200B–200F 为 0 列；
// 其余 3/4 字节族（CJK/emoji）2 列。保守集合——只收确定项，不动 CJK/emoji 宽度模糊区。
int cellWidthOfCodepoint(uint32_t cp);

// text[i] 起一个字符的字节长度与显示列宽（非法/截断首字节按剩余字节、宽度按解码结果）。
void utf8CharAt(const std::string& text, size_t i, int& byteLen, int& width);

// 字符是否算「词」内：字母/数字/下划线/非 ASCII（CJK 等）
bool isWordByte(unsigned char c);

// 第 col 列所在词的列区间 [begin, end)；空白/标点处返回 [col, col+1) 单列。
std::pair<int, int> wordBoundsAt(const std::string& text, int col);

// 文本总显示列宽
int textDisplayColumns(const std::string& text);

// bug#599：两段标题去掉「状态符类」码点后是否相同。跳过 emoji/符号面（U+1F000–1FFFF、
// U+2190–21FF 箭头、U+2300–23FF、U+2580–27BF 块/几何/杂项符号/Dingbats、U+2800–28FF
// 盲文——CLI 进度符的主流字形）与变体选择符（U+FE00–FE0F）。零宽连接符 / 方向符
// （U+200B–200F）是文字的一部分（阿拉伯 / 印度系文字靠它分词），不跳。
// CLI 状态符轮换（如 Claude Code 的 ✳/✢ 切换）不算标题变化。有意取舍：只翻符号、
// 不改文字的状态翻转（✓ 3 passed → ✗ 3 passed）同样不刷新标签——轮换抖动比迟到的
// 标记更伤；要表达状态变化就改文字。
bool titleTextEqual(const std::string& a, const std::string& b);

} // namespace terminal
