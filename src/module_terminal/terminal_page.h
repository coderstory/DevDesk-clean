// 页面构图 v2（need241）：单根 stack 绝对坐标——容器卡实色卡面（need#664 去玻璃半透，
// 不再用 glassFill）+ TAB 栏带 44 + 网格区两段式 + 多会话 TAB 栏（状态点/关闭钮独立
// 命中）+ 右动作组（分隔线/设置/全屏或退出胶囊/+新建）+ 逐 run 网格 + 选区/IME/光标
//（真实 cell 度量）+ 覆盖卡 + 空态。
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <eui/dsl_base.h>

#include "terminal_dir_menu.h"
#include "terminal_fullscreen_bridge.h"
#include "terminal_grid_widget.h"
#include "terminal_input_router.h"
#include "terminal_metrics.h"
#include "terminal_search.h"
#include "terminal_session_controller.h"
#include "terminal_settings.h"
#include "ui_kit/toast.h"

namespace core::render {
struct ImageFrame;
class ImageStream;
}  // namespace core::render

namespace terminal {

// 视口顶行（全局行号）唯一公式：totalLines - viewRows - scrollOffset（scrollOffset=距底行数）。
int viewportStartLine(int totalLines, int viewRows, int scrollOffset);

// 文档坐标基线：累计推入 >= 回滚行数时 base = pushed - sb，否则 0（历史裁旧不可感知）。
int64_t documentBaseLine(uint64_t totalPushed, int scrollbackCount);

// 视口顶的文档绝对行：base + 视口顶全局行；base = totalPushed - scrollbackCount。
// 后端未填 totalPushed（恒 0）或值 < count 时 base=0（不产出负文档行）。
int64_t documentTopLine(uint64_t totalPushed, int scrollbackCount, int totalLines,
                        int viewRows, int scrollOffset);

// 可视行区间 → 全局历史行段 [historyBegin, historyEnd) + 屏幕帧行段 [screenBegin, screenEnd)。
// 截到 [0, scrollbackCount+frameRows) 内；整段越界 → valid=false（不产出半截文本）。
struct SelectionLineMap {
    int historyBegin = 0;
    int historyEnd = 0;
    int screenBegin = 0;
    int screenEnd = 0;
    bool valid = false;
};
SelectionLineMap mapSelectionLines(int topRow, int bottomRow, int startLine,
                                   int scrollbackCount, int frameRows);

// 搜索命中行随输出增长的锚定：与 pollAll 的 scrollOffset 锚定同口径——视口贴底
//（offset=0，顶行随增长下移）时命中行同量下移；回看中（offset>0，pollAll 已补
// offset、顶行不动）时命中行不动。结果按 totalLines 由调用方钳制。
int rebaseSearchMatchLine(int matchLine, int scrollbackGrowth, int scrollOffset);

// UTF-8 文本按终端显示列裁 [colBegin, colEnd]（含；宽字 2 列，与 textDisplayColumns 同口径）。
std::string sliceTextColumns(const std::string& text, int colBegin, int colEnd);

// 光标闪烁：最近输出活跃窗口内恒亮（暂停闪烁），否则按相位。
constexpr int kCursorOutputPauseMs = 500;
bool cursorBlinkVisible(bool phaseOn, uint64_t nowMs, uint64_t lastOutputMs);

// 鼠标上报列归一：点击落在宽字尾随格（width=0）时回退到 lead 列；越界钳制。
int mouseReportColumn(const platform::TerminalCell* row, int cols, int col);

// 三击整行末列：整行 = 终端列宽（frame.cols），无帧时回退可视列。
int logicalLineLastColumn(int frameCols, int visibleCols);

// 拖选越界方向：-1 上缘 / +1 下缘 / 0 界内；边缘自动滚动一步后的偏移。
int dragEdgeDirection(int row, int viewRows);
int edgeScrollOffset(int scrollOffset, int maxOffset, int edgeDir);

// 回滚上界精确公式：sb + frame.rows - viewRows（不可为负）。窗口高于内容时为 0，
// 不得再用 sb（否则回看可越过最后一行/空屏）。
int maxScrollOffsetFor(int scrollbackCount, int frameRows, int viewRows);

// bug#642 贴底承诺：输出追加时视口回底。用户主动上滚（回看中）→ 保持 scrollOffset；
// 否则强制 0（距底行数）。任何非用户来源把偏移顶离 0 都被这一条拉回，长短输出同一路。
int scrollOffsetOnOutput(int scrollOffset, bool userScrolledUp);

// 内联图片放置 → 网格视口矩形（网格局部逻辑像素）。文档行 = base + row；屏上行 =
// 文档行 − documentTop（documentTop=documentTopLine()）。尺寸优先 columns/rows，
// 缺省用像素宽高除以 backingScale（窗口 DPI 比 = 物理/逻辑，缺省 1；<=0 按 1）。
// visible=false = 完全在视口外或尺寸不可知；clip* 为与
// [0,viewCols*cellW]×[0,viewRows*cellH] 的交集，绘制用整图矩形 x/y/w/h（可为负/超出）
// 套容器 scissor。
struct ImagePlacementRect {
    bool visible = false;
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    float clipX = 0.0f;
    float clipY = 0.0f;
    float clipW = 0.0f;
    float clipH = 0.0f;
};
ImagePlacementRect imagePlacementRect(const platform::TerminalImagePlacement& p,
                                      int64_t documentTop, int viewRows, int viewCols,
                                      float cellW, float cellH, float backingScale = 1.0f);

// 内联图片魔数 → 缓存文件扩展名：PNG / JPEG / GIF（静、动图）；nullptr = 非文件格式
// （raw RGB/RGBA 字节没有魔数，按长度判定，走 rawImageToFrame 的像素流）。
const char* imageExtensionForMagic(const std::vector<uint8_t>& bytes);

// 原始像素字节（RGB8 长度 w*h*3 或 RGBA8 长度 w*h*4；raw 协议不带格式字段，只能按
// 长度判）→ RGBA8 ImageFrame（像素流喂图元用）。尺寸非法/长度不匹配 → false。
bool rawImageToFrame(const std::vector<uint8_t>& bytes, int pixelWidth, int pixelHeight,
                     core::render::ImageFrame& out);

// 危险多行粘贴判定：≥3 行（含换行计数）需确认。
bool pasteNeedsConfirm(const std::string& text);

// 「复制上一条命令输出」的行区间（文档绝对行，含端）。outputStartRow 无值（shell 只发
// A/D）→ promptRow+1（与上游同口径）；endRow / fallbackEndRow 是**排他端**（输出结束后
// 的下一行），结果 end = 排他端 − 1。
struct CommandRowRange {
    int64_t begin = 0;
    int64_t end = 0;
    bool valid = false;
};
CommandRowRange commandOutputRowRange(const platform::TerminalCommandRecord& record,
                                      int64_t fallbackEndRowExclusive);

// 命令跳转的目标滚动偏移（距底行数）。currentDocLine = 当前视口中心文档行
//（documentTopLine() + viewRows/2），direction = -1 上一条 / +1 下一条；
// totalDocLines = 文档总行数（documentBaseLine() + totalLines）。目标 promptRow 居中，
// 钳 [0, maxOffset]；返回 -1 = 无目标（无记录 / 该方向没有命令）。
int jumpCommandOffset(const std::vector<platform::TerminalCommandRecord>& records,
                      int64_t currentDocLine, int direction, int64_t totalDocLines,
                      int viewRows, int maxOffset);

// 失败命令在滚动条上的标记 y（滚动条内 0..trackH-2）。行不在 [0,totalDocLines) → false。
bool commandFailMarkY(int64_t docRow, int64_t totalDocLines, float trackH, float& outY);

// bug#667：子进程 OSC 10/11 改写动态默认色的消费解算（纯函数）。overridden 侧换
// 子进程值（frame.dynFg/dynBg，0xRRGGBB → Color），未改写侧保持宿主色板口径——
// 「答出的就是画出的」。bgOverridden 供画布底 rect 的绘制判定（跟随档改写也画）。
struct DynGridColors {
    core::Color fg;
    core::Color bg;
    bool bgOverridden = false;
};
DynGridColors resolveGridDynColors(const platform::TerminalFrame& frame, core::Color fg,
                                   core::Color bg);

class TerminalPage {
public:
    // 装配整页。onKeyBytes=键编码产物；onTextInput=IME 提交/粘贴；onCopyText=选区文本
    //（Ctrl/Cmd+C 复制时回调，module 接剪贴板）。settings=面板草稿态单一数据源
    //（module 持有；bug278④ + Q-06：编辑期只更草稿，落库/生效只在「应用」→
    // setPanelResultHandler(commit=true)；×/Esc 回滚打开时刻快照）。设置钮 = 页内模态
    // 面板（openSettings），不再外跳导航。
    GridLayout compose(eui::Ui& ui, const eui::Screen& screen, SessionController& controller,
                       const std::function<void(const uint8_t*, int32_t)>& onKeyBytes,
                       const std::function<void(const std::string&, bool paste)>& onTextInput,
                       const std::function<void(const std::string&)>& onCopyText,
                       TerminalSettings& settings);

    // 设置面板开合（齿轮钮 / Esc / × / 应用 三通道关闭；点 scrim 不关，设计 §2.1）
    void openSettings() { settingsOpen_ = true; panelScroll_ = 0.0f; }
    void closeSettings() { settingsOpen_ = false; }
    bool settingsOpen() const { return settingsOpen_; }

    // need#452：目录点选弹层开合（Esc/外点关闭；点行即建会话并关闭）
    bool dirMenuOpen() const { return dirMenuOpen_; }
    void closeDirMenu() { dirMenuOpen_ = false; }

    // bug#644④：历史搜索条开合（Esc 关闭；模块级兜底与页内键路共用同一收口）
    bool searchOpen() const { return search_.open; }
    void closeSearchBar();
    // 开条并把焦点交给输入框（⌘F / 工具栏钮 / 右键「搜索」三通道共用；单测亦走此口——
    // 空查询开条正是 #644② 的淡化场景）。不接管焦点的话键入与 Esc 仍落在 shell/网格上，
    // 搜索条形同虚设。
    void openSearchBar() {
        search_.open = true;
        focusSearch_ = true;
    }

    // need#511：⌘T / 空态主按钮共用的新建闸（目录失效 → toast + 弹层，不建会话）。
    bool startNewSession(SessionController& controller, const TerminalSettings& settings);

    // bug278④/Q-06：面板结果通道——应用=true（提交：落库+新会话参数生效）、×=false
    //（丢弃：回滚打开时刻快照）。未接线时回落旧行为（仅关闭）；装配方注入见
    // module_terminal.cpp。openSettings 同步清 panelScroll_：复开不得残留上次
    // 内滚偏移（bug278①布局异常候选之一）。
    void setPanelResultHandler(std::function<void(bool commit)> h) {
        onPanelResult_ = std::move(h);
    }

    // 多行粘贴请求：≥3 行走确认卡；否则立即经 compose 注入的文本通道送达后端。
    // 返回 false = 页面尚未装配文本通道（module 级 Ctrl+V 兜底直接写 PTY）。
    bool requestPaste(const std::string& text);

    // M2 Task 3：会话关闭/退出确认（kind + 会话序号；ok=false 表示取消）
    enum class ConfirmKind { None, QuitAll, CloseOne, PasteText };
    using ConfirmHandler = std::function<void(ConfirmKind, int, bool)>;
    void setConfirmHandler(ConfirmHandler h) { onConfirm_ = std::move(h); }
    void requestQuitConfirm();
    void requestCloseConfirm(int index);
    bool confirmOpen() const { return confirmKind_ != ConfirmKind::None; }
    void cancelConfirm();
    // 关标签请求转交模块裁定（Running 才弹确认）
    void setCloseTabHandler(std::function<void(int)> h) { onCloseTab_ = std::move(h); }

    // M2 Task 2：字号快捷缩放通道（delta = +1/-1；0 = 恢复默认）。模块侧落库+下发网页。
    void setFontSizeHandler(std::function<void(int)> h) { onFontSize_ = std::move(h); }

    // bug248：量化 resize 去抖 100ms——拖拽窗口时 layout 每帧变化，原实现每帧直接
    // resizeActive（ResizePseudoConsole + CancelIoEx 打断在飞 ReadFile），放大输入
    // 输出抖动；合并为 pending 静默 ≥100ms 后一次应用（首会话冷启动同样延迟 100ms，
    // 无感：ConPTY 侧另有 firstOutput 门控）。
    bool wantsResize() const {
        if (pendingRows_ <= 0) return false;
        const auto elapsed = std::chrono::steady_clock::now() - pendingSince_;
        return std::chrono::duration<float>(elapsed).count() >= 0.100f;
    }
    int pendingRows() const { return pendingRows_; }
    int pendingCols() const { return pendingCols_; }
    void clearPendingResize() {
        pendingRows_ = 0;
        pendingCols_ = 0;
        pendingTimer_ = false;
    }

    // 全屏态（env 注入口 DEVDESK_TERMINAL_FULLSCREEN=1 初始化；同槽图标钮切换）。
    bool fullscreen() const { return fullscreen_; }
    // bug252 根修（clue92 终裁：全屏 = 侧栏 0 宽全隐）：翻转的**当帧**打桥置位
    // g_sidebarFsHidden。原先桥在 module compose 尾部（drawSidebar 已按旧宽画完、
    // 页面已按旧 pageW 布局之后）才触发 → 过渡帧 =「侧栏旧宽 + 页已全屏」不一致态
    //（qa v2-04 截图侧栏仍完整可见即抓到该帧），侧栏比页面晚一帧折叠。toggle 即时
    // 打桥后，同一次 compose 里 drawSidebar/pageW 与页面同读同态，一帧对齐。
    // 未装配 handler（单测/无头 compose）时桥为默认桩静默丢弃，安全。
    void toggleFullscreen() {
        fullscreen_ = !fullscreen_;
        app::terminal_fullscreen::setCollapsed(fullscreen_);
    }
    // 右键菜单开合态（P1-2 #534：供模块级 Esc 兜底关闭，防 \x1b 误发进终端）
    bool ctxMenuOpen() const { return ctxMenuOpen_; }
    void closeCtxMenu() { ctxMenuOpen_ = false; }
    bool ctxTabMenuOpen() const { return ctxTabMenuOpen_; }
    void closeCtxTabMenu() { ctxTabMenuOpen_ = false; }

    // 拖选范围（module Cmd+C 经 controller.activeSelectionText 提取）
    bool hasSelection() const { return input_.hasSelection(); }
    int selARow() const { return input_.anchor().row; }
    int selACol() const { return input_.anchor().col; }
    int selHRow() const { return input_.head().row; }
    int selHCol() const { return input_.head().col; }

    // 当前选区文本（可视行→历史/屏幕两段映射；历史走 scrollback、屏幕走后端选区）。
    // 无选区/越界/任一段提取失败 → false。module 级 Cmd+C 兜底与页面内复制同口径。
    bool selectionText(const SessionController& controller, std::string& out) const;

private:
    TerminalCellMetrics metrics_{};  // 每帧刷新（(fontFamily,fontSize) 复合键缓存）
    TerminalGridWidget grid_;
    int pendingRows_ = 0;
    int pendingCols_ = 0;
    std::chrono::steady_clock::time_point pendingSince_{}; // bug248：resize 去抖计时
    bool pendingTimer_ = false;
    std::vector<std::string> tabTitles_; // bug248：TAB 标题缓存（count 或改名代数变化才重建）
    int lastTitleRevision_ = -1;         // need#490：改名失效信号
    bool fullscreen_ = false;
    bool fullscreenInit_ = false;
    bool settingsOpen_ = false;      // need250 设置面板开合
    float panelScroll_ = 0.0f;       // 面板内容区滚动偏移（超高内滚）
    bool pendingScrollToDirs_ = false; // need#452：管理入口跳转——下帧滚到「常用目录」组头
    bool dirMenuOpen_ = false;       // need#452 目录点选弹层
    ui_kit::ToastState toast_;       // need#452 删除/添加/失效反馈（单实例，既有能力）
    std::function<void(bool)> onPanelResult_;  // bug278④ 面板结果通道（应用/×）
    std::function<void(int)> onFontSize_;      // M2：Cmd/Ctrl +/−/0 字号通道
    ConfirmKind confirmKind_ = ConfirmKind::None;
    int confirmIndex_ = -1;
    ConfirmHandler onConfirm_;
    std::function<void(int)> onCloseTab_;
    int lastActiveIndex_ = -2;       // 会话切换侦测（清选区/滚动余量）
    // 池#365：终端历史搜索态（成员级存活——搜索条闭包跨帧引用）
    TerminalSearchState search_;
    int lastSearchSb_ = -1;          // 上次扫描时的 scrollback 行数（命中行增长重基准锚）
    // 内联图片缓存：key = s<会话号>_i<imageID>_g<store 代际>，值 = 缓存文件路径；
    // 空字符串 = 该 key 已在 imageStreams_ 走像素流，或格式不支持（跳过不再反复取字节）。
    std::unordered_map<std::string, std::string> imageCachePaths_;
    // raw RGB/RGBA 图无文件源，改由像素流喂图元：key 与 imageCachePaths_ 同口径，
    // 首次 compose 建流并 submit 一帧（静态图只 submit 一次，EUI 消费后保留纹理）。
    // shortcut: 流生命周期跟 imageCachePaths_ 走（切会话/close 时全清）；单会话内
    // 图片 store 代际新增的旧流不单独回收，靠 Corta 单会话图片数上限封顶。
    std::unordered_map<std::string, std::shared_ptr<core::render::ImageStream>> imageStreams_;
    // 首次构图整目录清一次：标题号与 store 代际每次进程启动都从头计，上次运行的
    // 同名文件会被「已存在不重写」复用成旧图（首帧全清）。
    bool imageCacheSwept_ = false;
    // 会话关闭/切换清旧文件：保留 keepTitle（-1 = 全清）的文件，其余删掉。
    void clearImageCacheExcept(int keepTitle);
    // OSC 133 命令跳转/复制（键盘与右键菜单共用；成员 commandRecords_ 由 compose 刷新）。
    void jumpToCommand(SessionController& controller, int direction, int viewRows,
                       int maxOffset);
    void copyLastCommandOutput(SessionController& controller);
    // 最近一帧的命令记录（active 会话；空 = 无 shell 集成/该后端不支持）。
    std::vector<platform::TerminalCommandRecord> commandRecords_;
    std::function<void(const std::string&)> copySink_;  // 每帧由 compose 注入
    // 拖选/滚轮输入路由（M2 Task 1：从 compose 抽出的纯状态机）
    TerminalInputRouter input_;
    // 文档锚定：上帧视口顶文档行 + 会话身份（titleNumber 进程内唯一不复用，pushed 单调性
    // 判重启；仅用于检出切会话/重启，判别后不再参与平移，切会话与重启都重建基线）
    int64_t lastDocTop_ = 0;
    bool hasDocTop_ = false;
    int lastDocTitleNumber_ = -1;
    uint64_t lastDocTotalPushed_ = 0;
    int lastViewRows_ = 0;  // 上帧可视行数（选区两段映射换算；module Cmd+C 复用）
    int lastViewCols_ = 0;  // 上帧可视列数（同上）
    // M2 Task 8：链接悬停 + 鼠标上报路由态
    bool linkHoverHand_ = false;   // 悬停命中链接且按住快捷修饰键（光标 Hand 判据，跨帧）
    bool linkHover_ = false;       // 悬停命中链接（下划线判据，跨帧）
    int hoverLinkRow_ = -1;        // 悬停命中的可视行/列（下划线绘制重算用）
    int hoverLinkCol_ = -1;
    // 池 BUG-592：OSC 8 显式超链接悬停态（优先于文本扫描；空 url = 未命中）
    std::string osc8HoverUrl_;
    int osc8HoverRow_ = -1;
    int osc8HoverCol_ = -1;
    int osc8HoverBegin_ = 0;       // 悬停命中 run 的列区间 [begin,end)
    int osc8HoverEnd_ = 0;
    std::vector<uint16_t> hyperlinkIdScratch_;  // 行 id 读取复用缓冲
    // 选区文本签名：TUI 原地重绘（文档顶不动但内容变）时旧行列失效 → 清选区
    uint64_t lastSelSig_ = 0;
    bool hasSelSig_ = false;
    int lastSelTop_ = 0;     // 上帧选中可见行区间（区间自身变了 = 用户改选区，不清）
    int lastSelBottom_ = 0;
    bool modShift_ = false;        // 最近一次键盘/指针事件的 Shift 位（ScrollEvent 不带修饰键）
    int reportedButton_ = -1;      // 已上报给应用的按下键（左0/中1/右2；-1=无），保证 release 配对
    int hoverRow_ = 0;             // 最近指针所在 cell（滚轮上报没有坐标，取最近值）
    int hoverCol_ = 0;
    // M2 Task 2：多击判定（双击选词/三击选行）+ 右键菜单状态
    std::chrono::steady_clock::time_point lastClickAt_{};
    CellPos lastClickPos_{};
    int clickStreak_ = 0;
    float tabDragStartX_ = 0.0f; // 标签拖拽起点（按下帧逻辑 x）
    // M2 Task 4：标签改名/右键/拖拽排序
    std::vector<float> tabWidths_;   // 每帧 TAB 宽（top 布局 + 可视图循环共用，避免逐帧分配）
    std::vector<float> tabX_;
    std::vector<float> tabW_;
    std::chrono::steady_clock::time_point lastTabClickAt_{};
    int lastTabClickIndex_ = -1;
    int renamingTab_ = -1;
    std::string renameText_;
    // 2026-12 终端体验批：光标/铃/粘贴/新输出
    std::function<void(const std::string&, bool)> textSink_;  // 每帧由 compose 注入
    std::string pendingPaste_;
    int pendingPasteLines_ = 0;
    uint64_t lastOutputSig_ = 0;
    int lastOutputTitle_ = -1;
    uint64_t lastOutputAtMs_ = 0;
    bool newOutputPending_ = false;
    // bug#642：用户主动上滚意图（滚轮/翻页/Home/命令跳转置位，回底清除）。输出追加时
    // 只有它拦得住强制回底——scrollOffset>0 不再单独代表「用户想看历史」。
    bool userScrolledUp_ = false;
    // bug#644④：搜索条打开时把焦点交给输入框（否则键流仍进 shell，Esc 关不掉它）。
    bool focusSearch_ = false;
    int dragEdgeDir_ = 0;
    std::chrono::steady_clock::time_point lastEdgeScrollAt_{};
    uint64_t bellFlashUntilMs_ = 0;
    int lastFrameRowsSeen_ = 0;  // reflow 侦测（与 controller 同口径：按行/列变化）
    int lastFrameColsSeen_ = 0;
    struct SessionWatch {
        bool seen = false;
        int state = 0;
        uint32_t bells = 0;
    };
    std::unordered_map<int, SessionWatch> watched_;
    int ctxTab_ = -1;
    bool ctxTabMenuOpen_ = false;
    float ctxTabMenuX_ = 0.0f;
    float ctxTabMenuY_ = 0.0f;
    bool ctxMenuOpen_ = false;
    float ctxMenuX_ = 0.0f;
    float ctxMenuY_ = 0.0f;
    // TAB 栏交互态
    float tabScroll_ = 0.0f;         // TAB 区横滚偏移（溢出时 >0；栏视口态，切会话保位）
    int hoveredTabIndex_ = -1;       // 非激活 TAB hover（关闭钮淡入）
    int hoveredCloseIndex_ = -1;     // 关闭钮自身 hover（红警示面，P2-5）
    int lastTabCount_ = 0;           // TAB 数变化侦测（关 TAB 清 hover 记忆，P3-6）
};

} // namespace terminal
