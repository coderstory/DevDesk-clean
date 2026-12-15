// Swift/CortaBridge interop 封装（macOS 专用，无 posix 兜底族）。
// 隐藏生成头与 Swift 类型：对外只出 std C++ 面。边界按 clue #24 实测限制全部走 void*。
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "terminal_backend.h"

namespace platform {

// need328：spawn 目录解析唯一入口——非空直传；空 → $HOME（与 win 侧 %USERPROFILE%
// 语义对齐，均不依赖进程 cwd）。自由函数供单测直测传参链。
std::string resolveSpawnWorkDir(const std::string& workDir);

// bug508：网格尺寸钳制结果（rows/cols 已限幅；clamped=true 表示发生过钳制）
struct GridSize {
    int32_t rows;
    int32_t cols;
    bool clamped;
};

// 钳制到快照镜像上限（640 列 × 240 行，与 Swift BridgeLimits 镜像同值）。纯函数可单测。
GridSize clampGridSize(int32_t rows, int32_t cols);

// need513：zsh 提示符去 @hostname 的会话内注入（老板 2026-11-29 令，只做 mac zsh）。
// 做法（ZDOTDIR overlay，实测可行故不退回「spawn 后向 pty 写命令」方案）：spawn 时把
// 子进程 ZDOTDIR 指向临时目录，该目录 .zshenv/.zshrc 依次 source 用户真 rc（配置全保留：
// 颜色 / git 分支 / alias）再只做一件事——把 PROMPT 里的 `%n@%m` 段抹掉并挂 precmd
// 钩子（防主题每次 precmd 重设回带 hostname 的形态）。不碰 ~/.zshrc、不影响 iTerm /
// 系统终端（它们的 ZDOTDIR 来自用户自己的 env）。
// 回退开关 kTrimPromptHostname 在 swift_bridge.cpp（false = 完全不注入 overlay）。
// Windows / pwsh 不覆盖：提示符是另一套语法，本卡不改（返回空方案）。
struct ZshPromptOverlay {
    // 非空 = 要注入：spawn 的子进程环境加 ZDOTDIR=<此目录>。
    std::string zdotDir;
    // 落盘正文（绝对路径已按 zsh 单引号规则烘焙进去，overlay 文件不依赖任何 env）。
    std::string zshenv;
    std::string zshrc;
};

// 纯函数（可单测，不落盘）：按可执行路径拼 overlay 方案。realZdotDir = 用户真配置根
//（$ZDOTDIR 优先，否则 $HOME）。非 zsh（basename != "zsh"）或任一入参为空 → 空方案。
ZshPromptOverlay planZshPromptOverlay(const std::string& executable,
                                      const std::string& realZdotDir,
                                      const std::string& overlayDir);

// 本进程的 overlay 目录（$TMPDIR/devdesk-zsh-prompt-<pid>；进程级复用，不随会话累积）。
std::string zshPromptOverlayDir();

// spawn 实际用的方案（唯一入口：读 env 取 $HOME/$ZDOTDIR/$TMPDIR 后调 planZshPromptOverlay，
// 并落盘 overlay 文件）。测试断言 spawn 参数即断言它；写盘失败时返回空方案
//（降级为原提示符，不阻塞 spawn）。
ZshPromptOverlay resolveZshPromptOverlay(const std::string& executable);

// 落盘 overlay 两个文件（.zshenv / .zshrc）。false = 写失败。
bool applyZshPromptOverlay(const ZshPromptOverlay& overlay);

// 一个 Swift 会话的 C++ 侧持有者。所有方法主线程调用（技术卡 §5.3）。
class SwiftBridgeSession {
public:
    // spawn 失败返回 nullptr（corta-exec 缺失/非存在 shell/PTY 失败）
    // workDir 语义（need328）：空 → $HOME、非空原值（解析唯一入口 resolveSpawnWorkDir）
    static std::unique_ptr<SwiftBridgeSession> spawn(
        const std::string& shell, int rows, int cols, const std::string& workDir);
    // 最近一次 spawn 的核心错误描述（UTF-8 写出；false=无记录/容量不足）
    static bool lastSpawnError(uint8_t* out, int32_t capacity);
    ~SwiftBridgeSession();
    SwiftBridgeSession(const SwiftBridgeSession&) = delete;
    SwiftBridgeSession& operator=(const SwiftBridgeSession&) = delete;

    bool write(const uint8_t* bytes, int32_t count, bool paste);
    void resize(int32_t rows, int32_t cols);
    // 快照平铺缓冲。返回 false=网格超容量（不部分拷贝）。out 按 rows*cols 重排。
    bool snapshotCells(int32_t* rows, int32_t* cols, int32_t* cursorRow,
                       int32_t* cursorCol, std::vector<TerminalCell>& out);
    // 一帧一致性读取：frame cells + 回滚行数 + 累计推入全取自桥内同一个
    // snapshotForRead()（同一 generation），禁止与 live 快照混用。
    bool readSnapshot(TerminalReadSnapshot& out);
    // exited=true 时 exitCode 有效
    bool exited(int32_t* exitCode) const;
    // shell 自身 pid（bug512：关闭确认查「shell 之下有无后代进程」）；stop 后返回 -1
    std::int64_t childPid() const;
    // bell 边沿（Corta takeBell：一次一真）。M2 Task 6 补齐 mac 侧。
    bool takeBell();
    // OSC 52 写方向排空（need#490）：核心已解 base64 + 消毒并排队，一次取一条
    // （false=队列空）。读方向由核心拒绝（SECURITY §6），无读取入口。
    bool takeClipboardWrite(std::string& out);
    // 当前工作目录（Corta OSC 7 优先，无上报时回落内核前台 cwd；空 = 不可用）
    std::string currentWorkingDirectory() const;
    int32_t pendingGeneration() const;
    // bug#667：播种 OSC 10/11 动态默认色（fg/bg=0xRRGGBB；核心对查询答实际值，
    // 读回消费见 TerminalFrame 的 dyn 字段）。主线程调；spawn 后/色板变化沿推。
    void setDefaultColors(uint32_t fgRGBA, uint32_t bgRGBA, bool isDark);
    int32_t scrollbackCount();
    bool scrollbackLineText(int32_t index, std::string& out);
    // 回滚行全部 cell（0=最旧，与 scrollbackLineText 同行号空间）。固定 640 列上限；
    // false=越界/超限/不可用。与 snapshotCells 同一 BridgeCell 编码（含宽字占位规范化）。
    bool scrollbackRowCells(int32_t index, std::vector<TerminalCell>& out);
    // 会话生命周期内累计推入回滚的行数（单调，Corta grid.scrollback.totalPushed）
    uint64_t scrollbackTotalPushed();
    // 当前屏内联图片放置表（只读；与 readSnapshot 同一 snapshotForRead() 代际，
    // zIndex 升序、同 z 传输序）。桥不可用/无图填空。
    void imagePlacements(std::vector<TerminalImagePlacement>& out);
    // OSC 133 命令记录（旧→新；行号=文档绝对行）。桥不可用/无记录填空。
    void commandRecords(std::vector<TerminalCommandRecord>& out);
    // 图片原始编码字节（PNG/JPEG/raw）。false = 无此图/桥不可用。
    bool imageBytes(uint32_t imageID, std::vector<uint8_t>& out);
    // OSC 8 显式超链接：frameRow 屏上 0 基。url false=无链接/越界/桥不可用；
    // rowHyperlinkIDs 恒清空 out 后填整行 id（0=无链接），false=越界/桥不可用。
    bool hyperlinkAt(int32_t frameRow, int32_t column, std::string& url);
    bool rowHyperlinkIDs(int32_t frameRow, std::vector<uint16_t>& out);
    bool selectionText(int rowStart, int colStart, int rowEnd, int colEnd, std::string& out);

    // 鼠标上报（0 基行列，页面契约见 terminal_backend.h:74-92）。
    // Corta 只读状态给出「应用是否要鼠标」与「是否 SGR 编码」，没有事件注入 API，
    // 因此事件在 C++ 侧按 SGR（?1006）规则编码后复用 write 通道写入 PTY。
    // 非 SGR 编码（X10 / UTF8）不产出：SGR 未开时 Corta 复合值即 off，等价于不上报。
    int32_t mouseTrackingMode();  // 0=off 1000=normal 1002=buttonEvent 1003=anyEvent
    bool sgrMouseEncodingEnabled();
    bool mouseReporting();
    bool altscreen();
    // DECSET 1004 / 2026 与 kitty 键盘协议栈顶 flags / DECSCUSR 形状（Corta 状态镜像）
    bool focusReporting() const;
    int32_t keyboardProtocolFlags() const;
    int32_t cursorShape() const;
    bool syncedOutputActive() const;
    // OSC 0/2 标题（Corta windowTitle；空 = 未设置/不可用）
    std::string title() const;
    // button：0=左 1=中 2=右 4=上滚 5=下滚；pressed 按下/松开各一次
    //（滚轮只发按下形态，松开被吞——见实现注释）。
    void mouseMove(int row, int col, bool buttonDown);
    void mouseButton(int row, int col, int button, bool pressed);
    // 系统剪贴板写入（NSPasteboard；会话无关静态面）
    static bool copyToClipboard(const uint8_t* bytes, int32_t count);
    void stop();

private:
    SwiftBridgeSession();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace platform
