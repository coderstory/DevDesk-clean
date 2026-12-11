// 池#365：终端历史搜索（最小版）——搜索条 + 全局行号空间匹配 + 命中行居中跳转。
// 行号口径与网格一致（terminal_grid_widget.cpp compose）：全局行 ∈ [0, sb+rows)，
// idx < scrollbackCount = 历史行（老→新），≥ = 屏上行；跳转写 Session.scrollOffset
//（复用池#364 滚动链路，0=贴底、正=向上回滚）。
#pragma once

#include <functional>
#include <string>
#include <vector>

#include <eui/dsl_base.h>

#include "core/theme.h"
#include "platform/terminal/terminal_backend.h"

namespace terminal {

// 页面持有的搜索瞬态。回调闭包跨帧存留——st 必须是页面成员级存活对象。
struct TerminalSearchState {
    bool open = false;
    std::string query;
    int matchLine = -1;       // 当前命中的全局行号（-1 = 无）
    int matchOrdinal = 0;     // 第几处（1 基，供计数位显示）
    int matchCount = 0;       // 总命中数
    bool searched = false;    // 是否执行过一次步进（区分「未搜」与「无匹配」显示）
    // Enter 步进请求：onEnter 只置位，下一帧 compose 消费——扫描用当帧现值
    //（scrollback 增长后 compose 期捕获的 totalLines 已过期，P3-2 同款坑）。
    bool pendingStep = false;
    int stepDirection = 1;    // +1 下一处 / -1 上一处（搜索条 ↑↓ 钮或 Shift+Enter）
    bool caseSensitive = false; // 区分大小写开关（纯状态，默认不区分）
    bool regexMode = false;     // 正则开关；非法/超长模式退回子串
    bool regexFallback = false; // 最近一次搜索已退回子串（搜索条提示）
};

// 正则输入护栏：模式 ≤128 字节、可编译、且非「嵌套量词」（`(a+)+` / `(\w+\s?)*`
// 这类量词套含量词组的模式按不可用处理 → 匹配退回子串）。
constexpr size_t kSearchPatternMaxBytes = 128;
constexpr size_t kSearchLineMaxBytes = 8 * 1024; // 正则单行文本上限（超限退回子串）
bool searchPatternUsable(const std::string& pattern, bool regexMode);

// 一行文本里所有命中位置的「列区间」（终端格坐标，宽字按显示宽 2 计）。
// 用于子串高亮：返回 [colBegin, colEnd) 升序、互不重叠的段。
// caseSensitive=false 时 ASCII 大小写折半；regexMode=true 走 std::wregex（UTF-8 按字符，"." 不拆多字节；模式/单行
// 超限、护栏拒绝或编译失败退回子串），regex 零长命中跳过高亮。编译结果按模式缓存（上限 8）。
struct MatchSpan {
    int colBegin;
    int colEnd;
};
std::vector<MatchSpan> findMatchColumns(const std::string& text, const std::string& needle,
                                        bool caseSensitive = false,
                                        bool regexMode = false);

// 收集全部命中行（升序）。大小写不敏感（ASCII 折算，避免 locale 依赖）。
// needle 空 / totalLines ≤ 0 → 空。scrollbackLine 取不到的行按空串参与匹配。
// 正则分支与高亮同口径：只有零长命中的行不算命中（`^` 不命中任何行），`^foo` 仍命中。
std::vector<int> collectMatchLines(
    const std::string& needle, int totalLines, int scrollbackCount,
    const std::function<bool(int, std::string&)>& scrollbackLine,
    const platform::TerminalFrame& frame, bool caseSensitive = false,
    bool regexMode = false);

// 命中行滚到视口垂直居中 → 回滚偏移；钳 [0, maxOffset]（maxOffset=scrollbackCount）。
int scrollOffsetToCenter(int matchLine, int totalLines, int viewRows, int maxOffset);

// 右上悬浮搜索条（st.open 才建；输入 + 命中计数 + 关闭钮）。
// onChange 改查询并作废命中态；onEnter 置 pendingStep；onCancel(Esc)=onClose。
void drawTerminalSearchBar(eui::Ui& ui, float pageW, float gridTop,
                           const core::theme::Tokens& t,
                           TerminalSearchState& st,
                           const std::function<void()>& onClose);

} // namespace terminal
