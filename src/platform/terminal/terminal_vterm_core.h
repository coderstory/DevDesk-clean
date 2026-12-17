// libvterm → TerminalFrame 转译层（need:127 Phase 1，技术卡 v2 §1/§3.3）。
// 平台中立：mac 只被 devdesk_tests 链接（录制 VT 字节流 doctest 直测），
// WIN32 被 ConPTY 后端（terminal_backend_win.cpp）链接；不进 mac app 链接面（F-06）。
// 线程模型（single-writer，技术卡 §3.1）：feed()/resize() 由会话读线程独占；
// 快照/回滚/选区读由 UI 主线程锁内拷贝**自有缓冲**（锁内零 libvterm 调用——
// 网格变更全留 feed 线程，v1「Grid 留核心线程」同构）。
// 编码契约（技术卡 v2 P3-2）：TerminalCell.fg/bg = Corta 核心 Color.rawValue 复刻
// ——kind 高 8 位（default=0 / indexed=1 / rgb=2）+ payload 低 24 位（indexed=idx、
// rgb=r<<16|g<<8|b，见 third_party/Corta .../Color.swift）；attrs = CellAttributes
// .rawValue 位面复刻（bold=bit0 italic=bit2 underline=bit3 blink=bit4 reverse=bit5
// invisible=bit6 strikethrough=bit7 doubleUnderline=bit10 curlyUnderline=bit11）。
// widget 侧 ANSI/默认色→主题色映射零改动。
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <cstdint>
#include <functional>
#include <string>

#include "terminal_backend.h"

namespace platform {

class VtermCore {
public:
    VtermCore(int rows, int cols);
    ~VtermCore();
    VtermCore(const VtermCore&) = delete;
    VtermCore& operator=(const VtermCore&) = delete;

    // 会话读线程独占：喂 VT 字节流。libvterm 产出的应答字节（DSR/DA/焦点/鼠标
    // 上报等）追加到 *replyOut（可空=丢弃）；内部同步 flush damage → 转译网格。
    void feed(const uint8_t* bytes, int32_t count, std::string* replyOut);

    // 经 vterm_set_size（reflow 由 screen 层处理）；完成后按 damage 重转译。
    void resize(int rows, int cols);

    // UI 线程：锁内拷自有缓冲（零 libvterm 调用）。
    TerminalFrame snapshot() const;
    // 同一把锁内一次取 frame + 回滚行数 + 累计推入（接缝一致性，见 TerminalReadSnapshot）
    bool snapshotAll(TerminalReadSnapshot& out) const;
    int pendingGeneration() const;

    // 回滚 ring（0=最旧；差一语义对齐 corta #22 实测口径：尾部空行推送差一非缺陷）。
    int scrollbackCount() const;
    bool scrollbackLine(int index, std::string& out) const;
    // 回滚行全部 cell（与 snapshot 同一 translateCell 编码/宽度口径）
    bool scrollbackCells(int index, std::vector<TerminalCell>& out) const;
    // 累计真推入行数（单调；popline 恢复与 setScrollbackLimit 裁旧都不回退）
    uint64_t scrollbackTotalPushed() const;
    // need250：动态上限（默认 10000 不变；改小即裁最旧行，UI 线程锁内）。
    void setScrollbackLimit(size_t lines);

    // bug#667：宿主播种动态默认色（fg/bg=0xRRGGBB，isDark 仅记录主题档）。
    // 三件事一起做：① 换 libvterm state 默认 pen ② 刷新 translateColor 的规范化
    // 基线缓存（不刷新则「等于新默认的显式色」不归 kind 0、「等于旧默认的显式色」
    // 反被误吞）③ 全量重转译既有网格。子进程已 OSC 10/11 改写的分量不被播种覆盖
    //（见 .cpp seedDefaultsLocked）。UI 线程调用，锁内。
    void setDefaultColors(uint32_t fgRGB, uint32_t bgRGB, bool isDark);

    // 选区矩形→UTF-8 文本（所见即所得；行列=当前视口系，双端闭区间）。反向拖选由
    // 本函数内部取 min/max 规范化（P1-3①），调用方无需预排序；已接线：page Ctrl+C
    // 复制与 module 级 Cmd+C 兜底两条消费链。
    bool selectionText(int rowStart, int colStart, int rowEnd, int colEnd,
                       std::string& out) const;

    // OSC 0/2 窗口标题（libvterm VTERM_PROP_TITLE；空 = 未设置）。UI 线程读，锁内拷贝。
    std::string title() const;
    // OSC 7 上报的当前工作目录（空 = 尚未收到有效 OSC 7）。UI 线程读，锁内拷贝。
    std::string workingDirectory() const;
    // bell（\a）计数（单调递增；宿主据此提示）。M2 Task 6。
    uint32_t bellCount() const;
    // bell 回调（feed 线程内同步调用；实现方不得反向调用本类避免重入死锁）
    void setBellHandler(std::function<void()> handler);

    // OSC 52 写方向排空（UI 线程锁内取）：程序发起的剪贴板写入按到达顺序排队，
    // 一次取一条（false=队列空）。超限/空/被 sanitize 成空的 payload 不入队。
    // 读方向与所有应答一律拒绝（见 kAllowOsc52Read）；不入队也不回话。
    bool takeClipboardWrite(std::string& out);

    // bracketed paste 模式（DECSET 2004 跟踪，feed 内平行小状态机——libvterm
    // 0.3.3 把该模式存在私有 state->mode.bracketpaste（state.c:861）不外露，
    // 详见 .cpp 内 shortcut 注释）。
    bool bracketedPasteEnabled() const;

    // ---- 鼠标上报（DECSET 1000/1002/1003 跟踪 + libvterm SGR 编码）----
    // 行列一律 0 基（与 TerminalFrame 系一致；libvterm 输入侧同口径，见 .cpp 内换算注）。
    // 指针移动：buttonDown = 指针是否按住（拖动判定由 libvterm 自己的按钮位决定）。
    // 上报字节（SGR 鼠标序列）走与键盘/DSR 应答同一条 output 通道 → *replyOut
    //（可空 = 丢弃；后端/测试按需取走再写回 pty）。
    void mouseMove(int row, int col, bool buttonDown, std::string* replyOut = nullptr);
    // 按键：button 0=左 1=中 2=右（+1 映射 libvterm 1/2/3）、4=上滚 5=下滚（原样）；
    // pressed 按下/松开各一次；越界按钮号丢弃。
    void mouseButton(int row, int col, int button, bool pressed,
                     std::string* replyOut = nullptr);
    // 应用已请求鼠标上报（DECSET 1000/1002/1003 任一开启；页面据此决定是否接指针事件）
    bool mouseReporting() const;
    // 当前是否备屏（VTERM_PROP_ALTSCREEN 镜像）
    bool altscreen() const;
    // DECSET 1004 焦点事件上报（与鼠标模式同一字节级跟踪通道）
    bool focusReporting() const;
    // kitty 键盘协议栈顶 flags（CSI > / < / = … u 的字节级跟踪，栈深封顶 32）。
    // 0=传统编码；只保留 disambiguate(1) / reportEventTypes(2)，与 Corta 一致。
    int keyboardProtocolFlags() const;
    // DECSCUSR 光标形状（CSI Ps SP q）：0/1 块、3/4 下划线、5/6 竖线；-1=未指定
    int cursorShape() const;
    // DECSET 2026 同步输出（只报状态）
    bool syncedOutputActive() const;

    // pimpl 状态体（定义收在 .cpp；public 嵌套因 C 回调桥需 cast 访问）
    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

// 返回当前本机主机名（平台差异按 local_hostname_{win,posix}.cpp 拆分）。
std::string localHostName();

// 解析 OSC 7 payload（file://<host>/<percent-encoded-path>）为本地路径；
// 仅接受空 host、localhost 或与 localHost 同主机名的 URI，远端/无效返回空串。
std::string parseOsc7WorkingDirectory(const std::string& payload,
                                      const std::string& localHost);
std::string parseOsc7WorkingDirectory(const std::string& payload);

} // namespace platform
