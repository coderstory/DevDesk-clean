// 终端会话平台中立接口（技术卡 §5.2）。概念面 {spawn, read=poll, write, resize, terminate}
// 对齐 ConPTY（win-terminal #16）；平台中立数据模型取「cell 网格 + 事件」而非裸字节——
// 两端终端核（Corta Grid / 未来 libvterm screen）产出形状一致。
// 键盘→VT 字节编码在 module 层（terminal_keyencoder），不在此接口。
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/result.h"

namespace platform {

// ---- OSC 52 剪贴板策略（need#490，平台中立单源）----
// 读方向（程序索取系统剪贴板）默认**关闭**：剪贴板常含密码/令牌，放开等于任何能向终端
// 输出的程序（含 ssh 远端、tmux 会话）都能静默取走本机秘密。业界通行做法是拒绝；本卡
// 只实现写方向（程序 → 系统剪贴板）。两端解析层的 query 回调均不接/恒拒（libvterm 侧
// 注册 nullptr；Corta 侧核心自带 SECURITY §6 拒绝），平台层也无剪贴板读取能力——即便把
// 本开关改成 true 也不会泄漏；真要开须新增读取能力并另行安全评审。
constexpr bool kAllowOsc52Read = false;
// 写方向 base64 解码后的字节上限（防 base64 炸弹）。100KB 覆盖 tmux/vim 常规复制。
// 注：仅 Windows/libvterm 生效；mac 受 Corta Parser.maxStringLength=4096 限制约 4KB。
constexpr std::size_t kOsc52MaxBytes = 100 * 1024;

struct TerminalSize {
    int rows = 0;
    int cols = 0;
};

// 布局同桥接 BridgeCell（POC 镜像契约）。fg/bg 为核心 Color.rawValue 透传（kind 位+payload），
// ANSI/默认色到主题色的映射在 module 层 widget 做。
struct TerminalCell {
    uint32_t cp = 0;
    uint32_t fg = 0;
    uint32_t bg = 0;
    uint16_t attrs = 0;
    uint8_t width = 1;
};

// fg/bg 的默认色 kind（Corta Color.rawValue：kind 高 8 位 + payload 低 24 位，0=默认）。
// vterm_core 编码与 module 层「真空白行」比对共用同一常量（bug#603），复制魔数即漂移。
constexpr uint32_t kColorKindDefault = 0u << 24;

// poll() 的产物：可视网格平铺快照。exited=true 时 cells 无效（终端内容仍在，最后一帧已返回过）。
struct TerminalFrame {
    int rows = 0;
    int cols = 0;
    int cursorRow = 0;
    int cursorCol = 0;
    std::vector<TerminalCell> cells;
    // bug#667：OSC 10/11 动态默认色（0xRRGGBB，宿主播种后的当前生效值）+ 子进程
    // 改写标志。mac 桥随 readSnapshot 填；Windows libvterm 无 OSC 10/11 → 恒 0/
    // 未改写（渲染保持宿主色板口径）。消费见 terminal 页 resolveGridDynColors。
    uint32_t dynFg = 0;
    uint32_t dynBg = 0;
    uint8_t dynFgOverridden = 0;
    uint8_t dynBgOverridden = 0;
};

// OSC 133 命令记录可选字段的无值哨兵（outputStartRow / endRow / exitStatus 共用）。
// endRow = 哨兵即命令仍在运行；exitStatus = 哨兵即无状态（didFail 判据见页面）。
constexpr int32_t kTerminalCommandNoValue = -0x7fffffff - 1;

// shell 集成命令记录（mac=Corta 解析 OSC 133；Windows libvterm 无 OSC133 → 空表）。
// 行号 = 文档绝对行（回滚与当前屏同一坐标系；裁旧/reflow 由引擎重映射）。
struct TerminalCommandRecord {
    int32_t id = 0;
    int32_t promptRow = 0;
    int32_t outputStartRow = kTerminalCommandNoValue;
    int32_t endRow = kTerminalCommandNoValue;
    int32_t exitStatus = kTerminalCommandNoValue;
};

// 一帧的一致性读取包（bug：frame 与回滚计数分两次取，接缝处会跨 generation 混源——
// 大输出时上滚视口整块跳行/重复）。同一后端锁/同一快照内一次取齐。
struct TerminalReadSnapshot {
    TerminalFrame frame;
    int scrollbackCount = 0;
    uint64_t totalPushed = 0;
};

// 当前屏一张内联图片（Kitty graphics / iTerm2 OSC 1337）的放置。row 相对
// baseScrollbackTotal（文档行 = base + row）；columns/rows=0 = 缺省，用像素尺寸
// 按 cell 换算。generation = 该 imageID 的 store 代际（缓存键一部分，避免重传同 id
// 复用旧文件）。只读导出，不改解析/像素语义。
struct TerminalImagePlacement {
    uint32_t imageID = 0;
    uint32_t placementID = 0;
    int32_t row = 0;
    int32_t column = 0;
    int32_t columns = 0;
    int32_t rows = 0;
    uint64_t baseScrollbackTotal = 0;
    int32_t zIndex = 0;
    int32_t pixelWidth = 0;
    int32_t pixelHeight = 0;
    uint64_t generation = 0;
};

class TerminalSessionHandle {
public:
    virtual ~TerminalSessionHandle() = default;
    // paste=true 走 bracketed paste 语义（核心 write(paste:closing:)）
    virtual core::Result<void> write(const uint8_t* bytes, int32_t count, bool paste) = 0;
    virtual core::Result<void> resize(const TerminalSize& size) = 0;
    virtual void terminate() = 0;
    // 子进程已退出时返回 true 并填 exitCode（1=正常退出码；信号=128+sig 约定在桥接层折算）
    virtual bool exited(int32_t* exitCode) = 0;
    // read 第一形态：非阻塞拉当前可视网格快照（主线程调）；exited 后仍返回末帧
    //（win=转译层网格保留、mac=核心快照保留——「会话已结束」态展示依赖此契约）
    virtual TerminalFrame poll() = 0;
    // 一致性读取：frame + 回滚行数 + 累计推入必须来自同一 generation / 同一把锁。
    // 默认实现 = 三次分离调用（旧后端兜底；无法保证跨调用一致，controller 只在
    // 后端未覆写时走此路）。两端真后端均覆写为原子读。
    virtual bool readSnapshot(TerminalReadSnapshot& out) {
        out.frame = poll();
        out.scrollbackCount = scrollbackCount();
        out.totalPushed = scrollbackTotalPushed();
        return true;
    }
    // 输出批次单调计数（渲染循环保养判断；macOS=子进程输出即增，Windows=libvterm
    // damage 聚合计数）
    virtual int pendingGeneration() = 0;
    virtual int scrollbackCount() = 0;
    // shell 自身（PTY 子进程）的 pid；-1 = 该平台拿不到（bug512：关闭确认据此查
    // 「shell 之下有没有后代进程」，-1 在进程查询侧按 fail-open 处理）。
    // 契约：仅 Running 期间有意义——退出后 pid 可能被复用。
    virtual std::int64_t childPid() const { return -1; }
    // 读回滚行 UTF-8 文本（0=最旧已推入行）；false=越界/溢出
    virtual bool scrollbackLine(int index, std::string& out) = 0;
    // 回滚第 index 行全部 cell（0=最旧，与 scrollbackLine 同一行号空间）：历史行按屏幕
    // 同一转译管线出样式。默认实现 = 该后端不支持（现有假后端不受影响）。
    virtual bool scrollbackCells(int index, std::vector<TerminalCell>& out) {
        (void)index;
        (void)out;
        return false;
    }
    // 会话生命周期内累计推入回滚的总行数（单调；上限裁旧不回退）。历史选区文档锚点
    // base = scrollbackTotalPushed() - scrollbackCount()。默认 0 = 后端未接。
    virtual std::uint64_t scrollbackTotalPushed() const { return 0; }
    // 当前屏内联图片放置表（只读）。mac 桥与 readSnapshot 从同一代际快照导出；
    // 默认空 = 该后端无内联图片能力（Windows libvterm 没有图片通道）。
    virtual void imagePlacements(std::vector<TerminalImagePlacement>& out) { out.clear(); }
    // OSC 133 命令记录（旧→新）。默认空 = 该后端无命令记录能力（Windows libvterm）。
    virtual void commandRecords(std::vector<TerminalCommandRecord>& out) { out.clear(); }
    // 图片原始编码字节（PNG/JPEG/raw RGB）。false = 无此图/该后端无图片能力。
    virtual bool imageBytes(uint32_t imageID, std::vector<uint8_t>& out) {
        (void)imageID;
        out.clear();
        return false;
    }
    // 回滚上限（need250 设置面板）：改上限即裁掉最旧行。默认空实现 = 后端维持自身
    // 固定上限（mac 侧 Corta Scrollback.limit 是 let，会话内不可改——终端设置回滚项
    // mac 侧不生效，改上限须会话重建）。
    virtual void setScrollbackLimit(int lines) { (void)lines; }
    // bug#667：播种 OSC 10/11 动态默认色（fg/bg=0xRRGGBB）——核心对子进程的颜色
    // 查询答实际值（「答出的就是画出的」）。页面按色板/主题算好送来，值变化才重播。
    // 默认空实现 = 该后端无 OSC 10/11 能力（Windows libvterm，缺口记 bug#667 台账）。
    virtual void setDefaultColors(uint32_t fgRGBA, uint32_t bgRGBA, bool isDark) {
        (void)fgRGBA;
        (void)bgRGBA;
        (void)isDark;
    }
    // 选区矩形→文本（所见即所得，核心 Selection.text；行列=当前视口系）
    virtual bool selectionText(int rowStart, int colStart, int rowEnd, int colEnd,
                               std::string& out) = 0;
    // OSC 8 显式超链接（frameRow = 屏幕帧 0 基行）。hyperlinkAt：命中 cell 的真实 URL，
    // false=无链接/越界/后端不支持。rowHyperlinkIDs：整行 id（0=无链接），false=越界/
    // 不支持（out 恒清空）。默认空实现 = Windows libvterm 无 OSC8。
    virtual bool hyperlinkAt(int frameRow, int column, std::string& url) {
        (void)frameRow;
        (void)column;
        url.clear();
        return false;
    }
    virtual bool rowHyperlinkIDs(int frameRow, std::vector<uint16_t>& out) {
        (void)frameRow;
        out.clear();
        return false;
    }
    // 按需出帧唤醒（bug249/bug305）：后端在**非 UI 线程**产出新输出或子进程退出后
    // 调一次通知，宿主主循环据此只出这一帧——替代常驻 onFrame 泵（空闲零出帧）。
    // 默认空实现 = 该平台暂无通知路径（页面保留常驻泵兜底）。
    // M2 Task 6：OSC 0/2 标题与 bell（默认空实现 = 该平台后端未接）
    virtual std::string title() const { return {}; }
    // 当前工作目录（OSC 7 / 平台内核查询；空 = 尚未上报或平台未接，调用方回落启动目录）
    virtual std::string workingDirectory() const { return {}; }
    virtual uint32_t bellCount() const { return 0; }
    // OSC 52 写方向排空（need#490）：程序发起的剪贴板写入已由后端排好队，一次取一条
    // （false=队列空）。页面/控制器取走后调 clipboardCopyText 落系统剪贴板。
    // 默认空实现 = 该后端未接（不产生写入）。
    virtual bool takeClipboardWrite(std::string& out) { (void)out; return false; }
    // 自上次调用以来新增的 bell 次数（edge 语义；页面据此在标签上提示）。默认 0。
    virtual uint32_t takeBells() { return 0; }
    virtual void setOutputNotify(std::function<void()> notify) { (void)notify; }
    virtual bool supportsOutputNotify() const { return false; }
    // 鼠标上报（0 基行列）：页面把指针事件交给后端，后端翻译成 VT 序列写入子进程。
    // 默认空实现/假 = 该平台后端无鼠标上报能力；页面以 mouseReporting() 做门控
    // （false 即不接指针事件）。当前两端都已实现：Windows=libvterm 内置编码，
    // mac=Corta 桥自拼 SGR（仅 ?1006，X10/UTF8 不支持；opencode/vim/tmux 均用 SGR）。
    // button：0=左 1=中 2=右 4=上滚 5=下滚；pressed 按下/松开各一次。
    virtual void mouseMove(int row, int col, bool buttonDown) {
        (void)row;
        (void)col;
        (void)buttonDown;
    }
    virtual void mouseButton(int row, int col, int button, bool pressed) {
        (void)row;
        (void)col;
        (void)button;
        (void)pressed;
    }
    // 应用已请求鼠标上报（DECSET 1000/1002/1003 任一；SGR 1006 编码由两端内核处理）
    virtual bool mouseReporting() const { return false; }
    // 备屏（全屏 TUI）中——页面据此决定滚轮走应用还是走本地回滚
    virtual bool altscreen() const { return false; }
    // DECSET 1004 焦点事件上报（应用收 CSI I / CSI O）
    virtual bool focusReporting() const { return false; }
    // kitty 键盘协议栈顶 flags（CSI ? u 查询值）；0=传统编码。两端只实现
    // disambiguate(1) / reportEventTypes(2) 两位，其余位在推进时被 intersect 掉。
    virtual int keyboardProtocolFlags() const { return 0; }
    // DECSCUSR 光标形状：0/1=块、3/4=下划线、5/6=竖线（奇偶=闪烁/静止）；-1=未指定
    virtual int cursorShape() const { return -1; }
    // DECSET 2026 同步输出（只报状态，渲染层不改）
    virtual bool syncedOutputActive() const { return false; }
};

// 平台后端。macOS=Swift/Corta 桥；Windows=ConPTY 桥（available() 动态探测 1809+，
// need:127 真实现）。
class TerminalBackend {
public:
    virtual ~TerminalBackend() = default;
    // shell 传空 = 后端默认解析链；非空 = 设置面板选名（win=pwsh/powershell/cmd/wsl、
    // mac=zsh/bash/sh，后端各自映射/直用）。workDir 空 = 用户主目录语义（win 解析
    // %USERPROFILE%；mac 本批忽略沿用默认）；非空由调用方保证存在（无效回退在
    // SessionController，need250 设计 §4.2⑤）。
    virtual core::Result<std::unique_ptr<TerminalSessionHandle>> spawn(
        const std::string& shell, const TerminalSize& size, const std::string& workDir = "") = 0;
    virtual bool available() const = 0;
    virtual const char* unavailableReason() const = 0;
};

// macOS 后端单例（terminal_backend_mac.cpp；Windows 占位走 terminal_backend_win.cpp，
// 两 TU 各自提供同名工厂与剪贴板函数，CMake 按平台选源）
TerminalBackend* terminalBackendMac();

// 选区文本写系统剪贴板（mac=NSPasteboard 经桥接；win=Win32 clipboard）
bool clipboardCopyText(const uint8_t* bytes, int32_t count);

// 键位惯例（技术卡 v2 决策 4/§5）：复制/粘贴主键的平台差异缝。
// mac 常量=现行为原样（Cmd+C 走 module 兜底、Cmd+V 走 pasteText，无二象性）；
// win=Ctrl+C 二象性（有选区复制/无选区 \x03，分派纯函数见 terminal_keyencoder
// encodeCtrlC）+ Ctrl+V 粘贴（EUI pasteText 链路天然承载，page 不拦截）。
struct TerminalKeyConventions {
    bool ctrlCIsCopy;  // true=Win 惯例：Ctrl+C 在有选区时复制
    bool ctrlVIsPaste; // true=Win 惯例：Ctrl+V 为粘贴主键
};
TerminalKeyConventions terminalKeyConventions();

} // namespace platform
