// src/platform/terminal/swift_bridge.cpp — SwiftBridgeSession 实现。
// 唯一 include 生成头的 TU；容量常量与 Swift BridgeLimits 镜像同值（POC P2-A 契约）。
#include "swift_bridge.h"

#include "CortaBridge-Swift.h"

#include <utility>

#include "core/logging.h"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include <unistd.h>

namespace platform {

namespace {
// need513 回退开关：false = 完全不注入提示符 overlay（行为回到 2026-11-29 之前）。
// 本卡不做 UI 开关（老板只要结果），需要撤时改这里一处重编即可。
constexpr bool kTrimPromptHostname = true;

constexpr const char* kOverlayDirPrefix = "devdesk-zsh-prompt-";

// 单引号包裹（含内嵌单引号），与 platform::terminal 的 mac 脚本转义同一规则。
std::string zshQuote(const std::string& text) {
    std::string out = "'";
    for (const char c : text) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += '\'';
    return out;
}
// 与 Swift BridgeLimits（640 列 × 240 行）镜像同值（bug508）；改一侧必须同改另一侧。
constexpr int32_t kMaxCols = 640;
constexpr int32_t kMaxRows = 240;
constexpr int32_t kCellCapacity = kMaxCols * kMaxRows;
// Corta ImagePlacementTable 上限 256 placements；镜像缓冲留一倍余量（超限桥返回 -1）。
constexpr size_t kMaxImagePlacements = 512;
// Corta CommandRecordStore.defaultCapacity（未传 commandHistoryLimit 时的会话容量）；
// 镜像缓冲同值，两侧镜像常量见 Swift CommandRecordStore.defaultCapacity。
constexpr size_t kMaxCommandRecords = 512;

// SGR 鼠标编码（xterm ?1006）：`ESC [ < Cb ; Cx ; Cy {M|m}`，坐标 **1 基**。
// final='m' 表示松开，'M' 表示按下/移动/滚轮（与 X10 的「松开永远 Cb=3」不同）。
std::string encodeSgrMouse(int32_t code, int row, int col, bool releaseFinal) {
    std::string out;
    out.reserve(24);
    out += '\x1b';
    out += "[<";
    out += std::to_string(code);
    out += ';';
    out += std::to_string(col + 1);  // Cx 在前、Cy 在后（xterm 线序）
    out += ';';
    out += std::to_string(row + 1);
    out += releaseFinal ? 'm' : 'M';
    return out;
}

// swift::String → std::string（C++ interop 无隐式转换：按 UTF-8 view 逐字节取）。
std::string swiftStringToStd(const swift::String& s) {
    const auto utf8 = s.getUtf8();
    std::string out;
    out.reserve(static_cast<size_t>(utf8.getCount()));
    auto idx = utf8.getStartIndex();
    for (swift::Int n = 0, count = utf8.getCount(); n < count; ++n) {
        out.push_back(static_cast<char>(utf8[idx]));
        idx = utf8.indexAfter(idx);
    }
    return out;
}

// 契约按钮号（terminal_backend.h:77）→ SGR Cb 低位：0/1/2 = 左/中/右；4/5 = 滚轮 64/65。
// -1 = 未定义的按钮号（调用方丢弃）。
int32_t sgrButtonCode(int button) {
    switch (button) {
        case 0: return 0;   // 左
        case 1: return 1;   // 中
        case 2: return 2;   // 右
        case 4: return 64;  // 上滚
        case 5: return 65;  // 下滚
        default: return -1;
    }
}
} // namespace

GridSize clampGridSize(int32_t rows, int32_t cols) {
    GridSize out{rows, cols, false};
    if (out.rows > kMaxRows) {
        out.rows = kMaxRows;
        out.clamped = true;
    }
    if (out.cols > kMaxCols) {
        out.cols = kMaxCols;
        out.clamped = true;
    }
    if (out.rows < 1) out.rows = 1;
    if (out.cols < 1) out.cols = 1;
    return out;
}

struct SwiftBridgeSession::Impl {
    // Swift 互操作对象不可默认构造（Optional/类默认 ctor 私有），经移动赋值持有
    explicit Impl(swift::Optional<CortaBridge::CortaBridgeSession> s) : session(std::move(s)) {}
    swift::Optional<CortaBridge::CortaBridgeSession> session;
    std::vector<CortaBridge::BridgeCell> cells =
        std::vector<CortaBridge::BridgeCell>(kCellCapacity, CortaBridge::BridgeCell::init());
    CortaBridge::BridgeCellMeta meta = CortaBridge::BridgeCellMeta::init();
    // 回滚单行读取复用缓冲（固定 640 列上限，与 Swift BridgeLimits.maxCols 同值）
    std::vector<CortaBridge::BridgeCell> rowCells =
        std::vector<CortaBridge::BridgeCell>(kMaxCols, CortaBridge::BridgeCell::init());
    // 内联图片放置表缓冲（核心上限 256 placements；512 留余量）与字节复制缓冲。
    std::vector<CortaBridge::BridgeImagePlacement> placementBuf;
    std::vector<uint8_t> imageBuf;
    // 命令记录镜像缓冲（Corta 默认容量 512，见 kMaxCommandRecords）。
    std::vector<CortaBridge::BridgeCommandRecord> commandRecordBuf;
    // OSC 8 单行 id 镜像缓冲（固定 640 列上限，与 Swift BridgeLimits.maxCols 同值）
    std::vector<uint16_t> linkIDBuf = std::vector<uint16_t>(kMaxCols, 0);
    bool resizeWarned = false;
    // 鼠标上报的按下配对与移动去重。SGR Cb 只有单按钮位（多键同时按下无编码），
    // 故按按钮逐个配对；release 只对「上报过的按下」发，避免应用卡在按下态。
    bool mousePressed[3] = {false, false, false};
    int32_t lastMouseButton = -1;  // 最近按下未松的 0 基按钮号，-1=无
    int32_t lastMotionRow = -1;
    int32_t lastMotionCol = -1;
};

SwiftBridgeSession::SwiftBridgeSession() = default;
SwiftBridgeSession::~SwiftBridgeSession() {
    if (impl_ && !impl_->session.isNone()) {
        impl_->session.getSome().stop();
    }
}

std::string resolveSpawnWorkDir(const std::string& workDir) {
    if (!workDir.empty()) return workDir;
    const char* home = std::getenv("HOME");
    return home ? std::string(home) : std::string();
}

namespace {

// 会话内抹 `%n@%m` 的 zsh 片段（overlay .zshrc 尾部）。三处细节都是实测踩出来的：
// 1. 只抹精确的 `%n@%m` / `%n@%M`：老板报的默认形态（zsh 内置默认 PROMPT、
//    oh-my-zsh robbyrussell/agnoster 都是 `%n@%m`）；其余主题（纯 `%m`、纯目录）不动。
// 2. 前导空格收掉：`%n@%m %1~` 抹完留 ` %1~`，不收就是提示符顶格缩进一格。
// 3. precmd 钩子必挂：多数主题在 precmd 里重算 PROMPT（git 分支段），只抹一次会在
//    下一条命令后复原。钩子幂等（每次 precmd 都对当前 PROMPT 重抹），函数名带
//    __devdesk_ 前缀，避免与用户函数撞。
constexpr const char* kTrimSnippet =
    "\n"
    "__devdesk_trim_prompt_hostname() {\n"
    "  emulate -L zsh\n"
    "  local p=${PROMPT//'%n@%m'/}\n"
    "  p=${p//'%n@%M'/}\n"
    "  while [[ $p == ' '* ]]; do p=${p# }; done\n"
    "  PROMPT=$p\n"
    "}\n"
    "__devdesk_trim_prompt_hostname\n"
    "autoload -Uz add-zsh-hook 2>/dev/null && add-zsh-hook precmd __devdesk_trim_prompt_hostname\n";

// 用户 rc 转发段。路径在写入时以 zsh 单引号烘焙成常量，overlay 文件不依赖任何 env
//（$HOME 可能被用户 rc 改写，源文件的绝对路径必须固定）。
std::string forwardUserRc(const std::string& realZdotDir, const char* fileName) {
    const std::string path = realZdotDir + "/" + fileName;
    return "[[ -f " + zshQuote(path) + " ]] && source " + zshQuote(path) + "\n";
}

} // namespace

std::string zshPromptOverlayDir() {
    const char* tmp = std::getenv("TMPDIR");
    std::string base = (tmp && tmp[0] == '/') ? tmp : "/tmp";
    if (!base.empty() && base.back() == '/') base.pop_back();
    // 进程级固定目录：会话反复 spawn 不累积临时目录（进程退出后由系统清 TMPDIR）。
    return base + "/" + kOverlayDirPrefix + std::to_string(::getpid());
}

ZshPromptOverlay planZshPromptOverlay(const std::string& executable,
                                      const std::string& realZdotDir,
                                      const std::string& overlayDir) {
    ZshPromptOverlay plan;
    if (!kTrimPromptHostname) return plan;           // 回退开关关 → 空方案
    if (realZdotDir.empty() || overlayDir.empty()) return plan;
    // 只对 zsh 做：Windows pwsh 的提示符是另一套语法（prompt 函数 + ANSI），
    // 本卡不改；bash/sh 的提示符来自 PS1 且各自读的 rc 不同，一并不动。
    const std::string base = std::filesystem::path(executable).filename().string();
    if (base != "zsh") return plan;

    plan.zdotDir = overlayDir;

    // .zshenv：登录 shell 与每个子 zsh 都会读，转发用户 .zshenv 即可（不碰 PROMPT）。
    // 转发后再把 ZDOTDIR 钉回 overlay：极少数用户 .zshenv 会自设 ZDOTDIR，一旦生效
    // zsh 就会去读真 .zshrc 而跳过本 overlay（抹 hostname 整段失效）。
    // ZDOTDIR 的最终复原放在 .zshrc 开头（那时 overlay .zshrc 已定位完毕）。
    plan.zshenv = forwardUserRc(realZdotDir, ".zshenv") +
                  "export ZDOTDIR=" + zshQuote(overlayDir) + "\n";

    // .zshrc 分四段，顺序都是实测踩出来的：
    // 1. ZDOTDIR 先复原成用户真值——用户 rc 里常读 $ZDOTDIR 推导插件/历史路径，
    //    让它看到临时 overlay 会出怪问题；此时 .zshrc 已定位完，改回不影响加载。
    // 2. 修 HISTFILE：zsh 启动时按 ZDOTDIR 派生默认历史路径，overlay 是临时的，
    //    直接沿用会让会话历史写进临时目录并在退出后丢掉（实测确认）。只在用户
    //    没自定义 HISTFILE（或它被指到 overlay）时才改，不覆盖用户设置。
    // 3. 转发用户 .zshrc：颜色 / git 分支 / alias 等配置全保留。
    // 4. 抹 @hostname + 挂 precmd 钩子（必须在最后：用户 rc 会设 PROMPT）。
    plan.zshrc =
        "export ZDOTDIR=" + zshQuote(realZdotDir) + "\n"
        "if [[ -z ${HISTFILE:-} || ${HISTFILE} == " + zshQuote(overlayDir) + "* ]]; then\n"
        "  HISTFILE=" + zshQuote(realZdotDir + "/.zsh_history") + "\n"
        "fi\n" +
        forwardUserRc(realZdotDir, ".zshrc") + kTrimSnippet;
    return plan;
}

ZshPromptOverlay resolveZshPromptOverlay(const std::string& executable) {
    const char* zdot = std::getenv("ZDOTDIR");
    std::string real = (zdot && zdot[0] == '/') ? std::string(zdot) : std::string();
    if (real.empty()) {
        const char* home = std::getenv("HOME");
        if (home && home[0] == '/') real = home;
    }
    ZshPromptOverlay plan = planZshPromptOverlay(executable, real, zshPromptOverlayDir());
    if (plan.zdotDir.empty()) return plan;
    // 写盘失败 → 降级为空方案（提示符维持原样，绝不阻塞 spawn）。
    return applyZshPromptOverlay(plan) ? plan : ZshPromptOverlay{};
}

bool applyZshPromptOverlay(const ZshPromptOverlay& overlay) {
    if (overlay.zdotDir.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(overlay.zdotDir, ec);
    if (ec) return false;
    const auto writeOne = [&](const char* name, const std::string& body) {
        std::ofstream f(std::filesystem::path(overlay.zdotDir) / name,
                        std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f << body;
        f.flush();
        return static_cast<bool>(f);
    };
    return writeOne(".zshenv", overlay.zshenv) && writeOne(".zshrc", overlay.zshrc);
}

std::unique_ptr<SwiftBridgeSession> SwiftBridgeSession::spawn(
    const std::string& shell, int rows, int cols, const std::string& workDir) {
    auto s = std::unique_ptr<SwiftBridgeSession>(new SwiftBridgeSession());
    const std::string dir = resolveSpawnWorkDir(workDir);
    // need328：目录进 Swift Optional——空（连 $HOME 都缺失）传 none → 上游默认 cwd 兜底
    using OptString = swift::Optional<swift::String>;
    const OptString dirArg =
        dir.empty() ? OptString::none() : OptString::some(swift::String(dir));
    // bug508：尺寸先钳制到镜像上限，避免 spawn 出超过快照容量的网格（否则整帧丢弃=白屏）
    const GridSize grid = clampGridSize(rows, cols);
    if (grid.clamped) {
        LOG_WARN("Terminal bridge: spawn 尺寸超快照上限，已钳制到 " +
                 std::to_string(grid.cols) + "x" + std::to_string(grid.rows));
    }
    // need513：zsh 提示符去 @hostname——ZDOTDIR 指临时 overlay（overlay 里 source 用户
    // rc 再抹 `%n@%m`）。非 zsh / 开关关 / 写盘失败 → 空方案 = 原样 spawn。
    const ZshPromptOverlay overlay = resolveZshPromptOverlay(shell);
    const OptString zdotArg = overlay.zdotDir.empty()
                                  ? OptString::none()
                                  : OptString::some(swift::String(overlay.zdotDir));
    s->impl_ = std::make_unique<Impl>(CortaBridge::CortaBridgeSession::spawnInteractive(
        shell, grid.rows, grid.cols, dirArg, zdotArg));
    if (s->impl_->session.isNone()) return nullptr;
    return s;
}

bool SwiftBridgeSession::lastSpawnError(uint8_t* out, int32_t capacity) {
    return CortaBridge::CortaBridgeSession::lastSpawnError(out, capacity);
}

bool SwiftBridgeSession::write(const uint8_t* bytes, int32_t count, bool paste) {
    if (impl_->session.isNone()) return false;
    if (paste) impl_->session.getSome().writePaste(bytes, count);
    else impl_->session.getSome().write(bytes, count);
    return true;
}

void SwiftBridgeSession::resize(int32_t rows, int32_t cols) {
    if (impl_->session.isNone()) return;
    // bug508：窗口拖到超过镜像上限时钳制并只告警一次（会话内布尔防刷屏）
    const GridSize grid = clampGridSize(rows, cols);
    if (grid.clamped && !impl_->resizeWarned) {
        impl_->resizeWarned = true;
        LOG_WARN("Terminal bridge: resize 尺寸超快照上限，已钳制到 " +
                 std::to_string(grid.cols) + "x" + std::to_string(grid.rows));
    }
    impl_->session.getSome().resize(grid.rows, grid.cols);
}

bool SwiftBridgeSession::readSnapshot(TerminalReadSnapshot& out) {
    if (impl_->session.isNone()) return false;
    int32_t sbCount = 0;
    int64_t pushed = 0;
    if (!impl_->session.getSome().readSnapshot(&impl_->meta, impl_->cells.data(), kCellCapacity,
                                               &sbCount, &pushed)) {
        LOG_WARN("Terminal bridge: 快照超出镜像容量（rows*cols > 153600），帧跳过");
        return false;
    }
    out.frame.rows = impl_->meta.getRows();
    out.frame.cols = impl_->meta.getCols();
    out.frame.cursorRow = impl_->meta.getCursorRow();
    out.frame.cursorCol = impl_->meta.getCursorCol();
    out.frame.cells.resize(static_cast<size_t>(out.frame.rows) *
                           static_cast<size_t>(out.frame.cols));
    for (size_t i = 0; i < out.frame.cells.size(); i++) {
        const CortaBridge::BridgeCell& c = impl_->cells[i];
        // 宽字右侧占位格归一成 cp=0 spacer（与 snapshotCells/libvterm 同契约）
        uint32_t cp = c.getCp();
        const uint8_t w = c.getWidth();
        if (w == 0 && cp != 0) cp = 0;
        out.frame.cells[i] = TerminalCell{cp, c.getFg(), c.getBg(), c.getAttrs(), w};
    }
    out.scrollbackCount = sbCount;
    out.totalPushed = static_cast<uint64_t>(pushed);
    // bug#667：动态默认色随帧读回（当前生效值 + 子进程 OSC 10/11 改写标志）。
    // takeFrameState 的 bell 边沿由桥内转存，takeBell 补发（见 CortaBridge.swift）。
    const CortaBridge::BridgeDynamicColors dyn = impl_->session.getSome().takeDynamicColors();
    out.frame.dynFg = dyn.getFg();
    out.frame.dynBg = dyn.getBg();
    out.frame.dynFgOverridden = static_cast<uint8_t>(dyn.getFgOverridden());
    out.frame.dynBgOverridden = static_cast<uint8_t>(dyn.getBgOverridden());
    return true;
}

bool SwiftBridgeSession::snapshotCells(int32_t* rows, int32_t* cols, int32_t* cursorRow,
                                       int32_t* cursorCol, std::vector<TerminalCell>& out) {
    TerminalReadSnapshot snap;
    if (!readSnapshot(snap)) return false;
    *rows = snap.frame.rows;
    *cols = snap.frame.cols;
    *cursorRow = snap.frame.cursorRow;
    *cursorCol = snap.frame.cursorCol;
    out = std::move(snap.frame.cells);
    return true;
}

bool SwiftBridgeSession::exited(int32_t* exitCode) const {
    if (impl_->session.isNone()) return false;
    CortaBridge::BridgeStatus st = impl_->session.getSome().status();
    if (st.getPhase() != 1) return false;
    *exitCode = st.getExitCode();
    return true;
}

// bug512：关闭确认要「shell 之下有没有后代进程」，先要 shell 自身 pid。Corta 的
// PTY.processIdentifier 就是被 spawn 的 shell（POSIX_SPAWN_SETSID，同时是会话/组 id）。
std::int64_t SwiftBridgeSession::childPid() const {
    if (!impl_ || impl_->session.isNone()) return -1;
    return impl_->session.getSome().childPid();
}

bool SwiftBridgeSession::takeBell() {
    if (!impl_ || impl_->session.isNone()) return false;
    return impl_->session.getSome().takeBell();
}

bool SwiftBridgeSession::takeClipboardWrite(std::string& out) {
    if (!impl_ || impl_->session.isNone()) return false;
    // Corta 的 OSC 串上限 Parser.maxStringLength=4096，解码后文本必然 < 4096；8K 缓冲留余量。
    // （平台中立上限 kOsc52MaxBytes 由 VtermCore 侧对 win/libvterm 生效，此处受核心更严的
    //  4096 约束。）超限理论上不发生，返回 false 即本条丢弃、不阻塞后续。
    char buf[8192];
    if (!impl_->session.getSome().takeClipboardWrite(
            reinterpret_cast<uint8_t*>(buf), sizeof buf)) {
        return false;
    }
    out.assign(buf, ::strlen(buf));
    return true;
}

std::string SwiftBridgeSession::currentWorkingDirectory() const {
    if (!impl_ || impl_->session.isNone()) return {};
    char buf[4096];
    if (!impl_->session.getSome().currentWorkingDirectory(
            reinterpret_cast<uint8_t*>(buf), sizeof buf)) {
        return {};
    }
    return std::string(buf, ::strlen(buf));
}

int32_t SwiftBridgeSession::pendingGeneration() const {
    if (impl_->session.isNone()) return 0;
    return impl_->session.getSome().pendingGeneration();
}

void SwiftBridgeSession::setDefaultColors(uint32_t fgRGBA, uint32_t bgRGBA, bool isDark) {
    if (impl_->session.isNone()) return;
    impl_->session.getSome().seedDefaultColors(fgRGBA, bgRGBA, isDark);
}

int32_t SwiftBridgeSession::scrollbackCount() {
    if (impl_->session.isNone()) return 0;
    return impl_->session.getSome().scrollbackCount();
}

bool SwiftBridgeSession::scrollbackLineText(int32_t index, std::string& out) {
    if (impl_->session.isNone()) return false;
    char buf[4096];
    if (!impl_->session.getSome().scrollbackLineText(index, reinterpret_cast<uint8_t*>(buf),
                                                     sizeof buf)) {
        LOG_WARN("Terminal bridge: 回滚行读取失败（越界或超 4K 缓冲）");
        return false;
    }
    out.assign(buf);
    return true;
}

bool SwiftBridgeSession::scrollbackRowCells(int32_t index, std::vector<TerminalCell>& out) {
    if (impl_->session.isNone()) return false;
    const int32_t n = impl_->session.getSome().scrollbackRowCells(
        index, impl_->rowCells.data(), kMaxCols);
    if (n < 0) return false;
    out.resize(static_cast<size_t>(n));
    for (size_t i = 0; i < out.size(); i++) {
        const CortaBridge::BridgeCell& c = impl_->rowCells[i];
        uint32_t cp = c.getCp();
        const uint8_t w = c.getWidth();
        if (w == 0 && cp != 0) cp = 0;  // 宽字占位归一，与 snapshotCells 同契约
        out[i] = TerminalCell{cp, c.getFg(), c.getBg(), c.getAttrs(), w};
    }
    return true;
}

uint64_t SwiftBridgeSession::scrollbackTotalPushed() {
    if (impl_->session.isNone()) return 0;
    return static_cast<uint64_t>(impl_->session.getSome().scrollbackTotalPushed());
}

void SwiftBridgeSession::imagePlacements(std::vector<TerminalImagePlacement>& out) {
    out.clear();
    if (!impl_ || impl_->session.isNone()) return;
    impl_->placementBuf.assign(kMaxImagePlacements,
                               CortaBridge::BridgeImagePlacement::init());
    const int32_t n = impl_->session.getSome().imagePlacements(
        impl_->placementBuf.data(), static_cast<int32_t>(impl_->placementBuf.size()));
    if (n <= 0) return;  // 0 = 无图；-1 = 超缓冲（核心上限 256 下不发生）
    out.resize(static_cast<size_t>(n));
    for (int32_t i = 0; i < n; ++i) {
        const CortaBridge::BridgeImagePlacement& p = impl_->placementBuf[i];
        TerminalImagePlacement& o = out[static_cast<size_t>(i)];
        o.imageID = p.getImageID();
        o.placementID = p.getPlacementID();
        o.row = p.getRow();
        o.column = p.getColumn();
        o.columns = p.getColumns();
        o.rows = p.getRows();
        o.baseScrollbackTotal = static_cast<uint64_t>(p.getBaseScrollbackTotal());
        o.zIndex = p.getZIndex();
        o.pixelWidth = p.getPixelWidth();
        o.pixelHeight = p.getPixelHeight();
        o.generation = static_cast<uint64_t>(p.getGeneration());
    }
}

void SwiftBridgeSession::commandRecords(std::vector<TerminalCommandRecord>& out) {
    out.clear();
    if (!impl_ || impl_->session.isNone()) return;
    if (impl_->commandRecordBuf.size() != kMaxCommandRecords) {
        impl_->commandRecordBuf.resize(kMaxCommandRecords,
                                       CortaBridge::BridgeCommandRecord::init());
    }
    const int32_t n = impl_->session.getSome().commandRecords(
        impl_->commandRecordBuf.data(), static_cast<int32_t>(impl_->commandRecordBuf.size()));
    if (n <= 0) return;  // 0 = 无记录；-1 = 超缓冲（容量镜像 512，不发生）
    out.resize(static_cast<size_t>(n));
    for (int32_t i = 0; i < n; ++i) {
        const CortaBridge::BridgeCommandRecord& r =
            impl_->commandRecordBuf[static_cast<size_t>(i)];
        TerminalCommandRecord& o = out[static_cast<size_t>(i)];
        o.id = r.getId();
        o.promptRow = r.getPromptRow();
        o.outputStartRow = r.getOutputStartRow();
        o.endRow = r.getEndRow();
        o.exitStatus = r.getExitStatus();
    }
}

bool SwiftBridgeSession::imageBytes(uint32_t imageID, std::vector<uint8_t>& out) {
    out.clear();
    if (!impl_ || impl_->session.isNone()) return false;
    const int32_t need = impl_->session.getSome().imageByteCount(imageID);
    if (need <= 0) return false;
    impl_->imageBuf.resize(static_cast<size_t>(need));
    const int32_t got = impl_->session.getSome().imageBytes(
        imageID, impl_->imageBuf.data(), need);
    if (got != need) return false;
    out.assign(impl_->imageBuf.begin(), impl_->imageBuf.begin() + got);
    return true;
}

bool SwiftBridgeSession::hyperlinkAt(int32_t frameRow, int32_t column, std::string& url) {
    url.clear();
    if (!impl_ || impl_->session.isNone()) return false;
    const auto found = impl_->session.getSome().hyperlinkURL(frameRow, column);
    if (found.isNone()) return false;
    url = swiftStringToStd(found.getSome());
    return !url.empty();
}

bool SwiftBridgeSession::rowHyperlinkIDs(int32_t frameRow, std::vector<uint16_t>& out) {
    out.clear();
    if (!impl_ || impl_->session.isNone()) return false;
    const int32_t n = impl_->session.getSome().rowHyperlinkIDs(
        frameRow, impl_->linkIDBuf.data(), static_cast<int32_t>(impl_->linkIDBuf.size()));
    if (n <= 0) return false;
    out.assign(impl_->linkIDBuf.begin(), impl_->linkIDBuf.begin() + n);
    return true;
}

bool SwiftBridgeSession::selectionText(int rowStart, int colStart, int rowEnd, int colEnd,
                                       std::string& out) {
    if (impl_->session.isNone()) return false;
    // 动态缓冲：固定 8K 会在整屏×多行选区下静默失败。两次查长之间若输出到达，长度会变
    //（同代际走桥缓存的同一快照，正常情况下第二次必命中），重试一次；仍失败 = 选区在
    // 拷贝期间持续被改写，本条丢弃并留日志。
    for (int attempt = 0; attempt < 2; ++attempt) {
        const int32_t need = impl_->session.getSome().selectionTextSize(
            rowStart, colStart, rowEnd, colEnd);
        std::string buf(static_cast<size_t>(need) + 1, '\0');
        if (impl_->session.getSome().selectionText(
                rowStart, colStart, rowEnd, colEnd,
                reinterpret_cast<uint8_t*>(buf.data()),
                static_cast<int32_t>(buf.size()))) {
            out.assign(buf.data(), static_cast<size_t>(need));
            return true;
        }
    }
    LOG_WARN("Terminal bridge: 选区文本拷贝失败（选区在查长与拷贝之间被改写）");
    return false;
}

// ---- 鼠标上报 ----
// 读 Corta 状态决定「报不报」，事件本身按 SGR 规则编码后走 write 通道（PTY 输入）。
// 非 SGR 编码（X10/UTF8）本桥不产出：Corta 的复合模式在 SGR 未开时即 off。

int32_t SwiftBridgeSession::mouseTrackingMode() {
    if (impl_->session.isNone()) return 0;
    return impl_->session.getSome().mouseTrackingMode();
}

bool SwiftBridgeSession::sgrMouseEncodingEnabled() {
    if (impl_->session.isNone()) return false;
    return impl_->session.getSome().sgrMouseEncodingEnabled();
}

bool SwiftBridgeSession::mouseReporting() { return mouseTrackingMode() != 0; }

bool SwiftBridgeSession::altscreen() {
    if (impl_->session.isNone()) return false;
    return impl_->session.getSome().altscreenActive();
}

bool SwiftBridgeSession::focusReporting() const {
    if (impl_->session.isNone()) return false;
    return impl_->session.getSome().focusReporting();
}

int32_t SwiftBridgeSession::keyboardProtocolFlags() const {
    if (impl_->session.isNone()) return 0;
    return impl_->session.getSome().keyboardProtocolFlags();
}

int32_t SwiftBridgeSession::cursorShape() const {
    if (impl_->session.isNone()) return -1;
    return impl_->session.getSome().cursorShape();
}

bool SwiftBridgeSession::syncedOutputActive() const {
    if (impl_->session.isNone()) return false;
    return impl_->session.getSome().syncedOutputActive();
}

std::string SwiftBridgeSession::title() const {
    if (impl_->session.isNone()) return {};
    char buf[4096];
    if (!impl_->session.getSome().title(reinterpret_cast<uint8_t*>(buf), sizeof buf)) return {};
    return std::string(buf, ::strlen(buf));
}

void SwiftBridgeSession::mouseMove(int row, int col, bool buttonDown) {
    if (impl_->session.isNone()) return;
    const int32_t mode = mouseTrackingMode();
    if (mode == 0) return;
    if (mode == 1000) return;  // normal：只报按键，移动一条不发
    // 拖动态：优先用 mouseButton 记下的按钮；没有则看页面给的 buttonDown（按下事件可能
    // 因 Shift 覆盖/首帧时序没上报）。1003=anyEvent 允许「无按键」位（Cb 低位 3）。
    int32_t held = impl_->lastMouseButton;
    if (held < 0) {
        if (buttonDown) held = 0;
        else if (mode == 1003) held = 3;
        else return;  // 1002=buttonEvent：未按住不报
    }
    // 同格去重（指针在一个 cell 内抖动不刷 PTY；与 Corta TerminalView 同口径）
    if (row == impl_->lastMotionRow && col == impl_->lastMotionCol) return;
    impl_->lastMotionRow = row;
    impl_->lastMotionCol = col;
    // 移动位 bit5（+32）：Cb = 32 + 按钮号（无按键=35=3|32）
    const std::string bytes = encodeSgrMouse(held | 32, row, col, false);
    write(reinterpret_cast<const uint8_t*>(bytes.data()), static_cast<int32_t>(bytes.size()),
          false);
}

void SwiftBridgeSession::mouseButton(int row, int col, int button, bool pressed) {
    if (impl_->session.isNone()) return;
    if (mouseTrackingMode() == 0) return;
    const int32_t code = sgrButtonCode(button);
    if (code < 0) return;
    if (code >= 64) {
        // 滚轮：只有按下形态，释放不上报（xterm 语义；页面按「按下+抬起」成对调用，
        // 与 libvterm 一致丢弃抬起）。
        if (!pressed) return;
        impl_->lastMotionRow = row;
        impl_->lastMotionCol = col;
        const std::string bytes = encodeSgrMouse(code, row, col, false);
        write(reinterpret_cast<const uint8_t*>(bytes.data()),
              static_cast<int32_t>(bytes.size()), false);
        return;
    }
    const size_t idx = static_cast<size_t>(button);
    if (pressed) {
        impl_->mousePressed[idx] = true;
        impl_->lastMouseButton = button;
    } else {
        // 未上报过的按下不凭空发 release（页面契约：配对才发）
        if (!impl_->mousePressed[idx]) return;
        impl_->mousePressed[idx] = false;
        if (impl_->lastMouseButton == button) {
            impl_->lastMouseButton = -1;
            for (size_t i = 0; i < 3; i++) {
                if (impl_->mousePressed[i]) {
                    impl_->lastMouseButton = static_cast<int32_t>(i);
                    break;
                }
            }
        }
    }
    impl_->lastMotionRow = row;
    impl_->lastMotionCol = col;
    // 按下 'M' / 松开 'm'，Cb 都是被操作按钮本身（SGR 与 X10 的关键差别）
    const std::string bytes = encodeSgrMouse(code, row, col, !pressed);
    write(reinterpret_cast<const uint8_t*>(bytes.data()), static_cast<int32_t>(bytes.size()),
          false);
}

bool SwiftBridgeSession::copyToClipboard(const uint8_t* bytes, int32_t count) {
    if (bytes == nullptr || count <= 0) return false;
    return CortaBridge::CortaBridgeSession::copyToClipboard(bytes, count);
}

void SwiftBridgeSession::stop() {
    if (impl_->session.isNone()) return;
    impl_->session.getSome().stop();
}

} // namespace platform
