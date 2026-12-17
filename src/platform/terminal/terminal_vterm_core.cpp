// 转译层实现（契约与线程模型见 terminal_vterm_core.h）。
// libvterm 调用面全部收在本 TU；头文件零 vterm.h 泄漏（pimpl）。
#include "terminal_vterm_core.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <mutex>
#include <vector>

#include <vterm.h>

namespace platform {

// C 回调桥（定义在文件尾匿名 ns；user=VtermCore::Impl*）。前置声明供 Impl::init
// 的函数指针表取址——声明与定义必须在同一匿名 ns（同 TU 内嵌于 platform）。
namespace {
int damageCbTramp(VTermRect rect, void* user);
int movecursorScreenTramp(VTermPos pos, VTermPos old, int visible, void* user);
int settermpropTramp(VTermProp prop, VTermValue* val, void* user);
int bellScreenTramp(void* user);
int screenResizeTramp(int rows, int cols, void* user);
int pushlineTramp(int cols, const VTermScreenCell* cells, void* user);
int poplineTramp(int cols, VTermScreenCell* cells, void* user);
int selectionSetTramp(VTermSelectionMask mask, VTermStringFragment frag, void* user);
int oscFallbackTramp(int command, VTermStringFragment frag, void* user);
void outputTramp(const char* s, size_t len, void* user);
} // namespace

namespace {

// OSC 52 写方向安全红线（need#490）：读方向必须默认关闭——若把 kAllowOsc52Read 改成
// true，本断言挡住构建，强制走「新增 platform 剪贴板读取能力 + 安全评审」的正路。
static_assert(!kAllowOsc52Read, "OSC 52 读方向必须默认关闭（剪贴板可能含密码）");

// 待写队列深度上限（镜像 Corta Performer.maximumPendingClipboardCopies=8）：超限丢最旧，
// 防一次性灌入大量写入撑爆内存。
constexpr std::size_t kMaxPendingClipboard = 8;

// 剪贴板文本消毒：去掉 C0 控制符与 DEL（保留 \t \n \r）。剪贴板会流向其他程序，ESC 等
// 控制字节可能关闭别家的 bracketed paste（Corta SECURITY §2.5 同口径）。
// ⚠ 不删 0x80–0x9F：UTF-8 续字节落该区间，按字节删会截断多字节字符。
std::string sanitiseClipboardText(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (const char ch : in) {
        const unsigned char b = static_cast<unsigned char>(ch);
        if (b == '\t' || b == '\n' || b == '\r') {
            out.push_back(ch);
            continue;
        }
        if (b < 0x20 || b == 0x7F) continue;
        out.push_back(ch);
    }
    return out;
}

// Corta Color.rawValue kind（Color.swift：kind 高 8 位 + payload 低 24 位）。
// kColorKindDefault 提至 terminal_backend.h（跨层比对契约，bug#603）。
constexpr uint32_t kColorKindIndexed = 1u << 24;
constexpr uint32_t kColorKindRgb = 2u << 24;

// Corta CellAttributes.rawValue 位面（CellAttributes.swift）
constexpr uint16_t kAttrBold = 1 << 0;
constexpr uint16_t kAttrItalic = 1 << 2;
constexpr uint16_t kAttrUnderline = 1 << 3;
constexpr uint16_t kAttrBlink = 1 << 4;
constexpr uint16_t kAttrReverse = 1 << 5;
constexpr uint16_t kAttrInvisible = 1 << 6;
constexpr uint16_t kAttrStrikethrough = 1 << 7;
constexpr uint16_t kAttrDoubleUnderline = 1 << 10;
constexpr uint16_t kAttrCurlyUnderline = 1 << 11;

// 规范化：libvterm 内置默认 pen 是 RGB(240,240,240)（pen.c:162，非 default tag）——
// 等于 state 默认色的 pen 翻译成 default kind 0，widget 侧主题化契约才成立。
// 比色必须剥掉 DEFAULT_FG/BG 标记位：state 默认色带标记、SGR 显式写出的同值 RGB
// 不带，vterm_color_is_equal 首行按 type 全等比较会直接判不等 → 显式写出「等于当前
// 默认」的颜色漏判成 rgb kind，widget 不走主题字色（bug#667 播种后尤为明显）。
uint32_t translateColor(const VTermColor& c, const VTermColor& def) {
    if (VTERM_COLOR_IS_DEFAULT_FG(&c) || VTERM_COLOR_IS_DEFAULT_BG(&c))
        return kColorKindDefault;
    VTermColor bare = c;
    VTermColor bareDef = def;
    bare.type = uint8_t(bare.type & ~VTERM_COLOR_DEFAULT_MASK);
    bareDef.type = uint8_t(bareDef.type & ~VTERM_COLOR_DEFAULT_MASK);
    if (vterm_color_is_equal(&bare, &bareDef)) return kColorKindDefault;
    if (VTERM_COLOR_IS_INDEXED(&c)) return kColorKindIndexed | c.indexed.idx;
    if (VTERM_COLOR_IS_RGB(&c))
        return kColorKindRgb | (uint32_t(c.rgb.red) << 16) | (uint32_t(c.rgb.green) << 8) |
               uint32_t(c.rgb.blue);
    return kColorKindDefault;
}

uint16_t translateAttrs(const VTermScreenCellAttrs& a) {
    uint16_t v = 0;
    if (a.bold) v |= kAttrBold;
    if (a.italic) v |= kAttrItalic;
    if (a.blink) v |= kAttrBlink;
    if (a.reverse) v |= kAttrReverse;
    if (a.conceal) v |= kAttrInvisible;
    if (a.strike) v |= kAttrStrikethrough;
    switch (a.underline) {
        case VTERM_UNDERLINE_SINGLE: v |= kAttrUnderline; break;
        case VTERM_UNDERLINE_DOUBLE: v |= kAttrUnderline | kAttrDoubleUnderline; break;
        case VTERM_UNDERLINE_CURLY: v |= kAttrUnderline | kAttrCurlyUnderline; break;
        default: break;
    }
    return v;
}

void appendCodepointUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(char(cp));
    } else if (cp < 0x800) {
        out.push_back(char(0xC0 | (cp >> 6)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(char(0xE0 | (cp >> 12)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(char(0xF0 | (cp >> 18)));
        out.push_back(char(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    }
}

// ---- bug#667 OSC 10/11 动态默认色 ----
// 色 spec 解析与应答格式与 Corta（mac 侧）逐项对齐：Performer+Query.swift
// parseColorSpecification / colorReport。拒 rgbi: 与 CIELab: 等色彩管理空间——
// 错转换出黑底黑字不可读，拒绝则保持既有可读色。

// n 位十六进制通道 → 8 位（四舍五入到最近，与 Corta scaleToByte 同式）
uint8_t scaleChannelToByte(uint32_t value, int hexDigits) {
    const uint32_t maximum = (1u << (4 * hexDigits)) - 1u;
    if (maximum == 0) return 0;
    return static_cast<uint8_t>((value * 255u + maximum / 2u) / maximum);
}

bool parseHex(const std::string& s, uint32_t& out) {
    if (s.empty()) return false;
    uint32_t v = 0;
    for (char ch : s) {
        uint32_t d;
        if (ch >= '0' && ch <= '9') d = uint32_t(ch - '0');
        else if (ch >= 'a' && ch <= 'f') d = uint32_t(ch - 'a') + 10u;
        else if (ch >= 'A' && ch <= 'F') d = uint32_t(ch - 'A') + 10u;
        else return false;
        v = (v << 4) | d;
    }
    out = v;
    return true;
}

// `#RGB`…`#RRRRGGGGBBBB`（位数须为 3 的倍数、每通道 ≤4 位）与 `rgb:R/G/B`（1–4 位）
bool parseColorSpec(const std::string& spec, uint32_t& rgbOut) {
    uint8_t ch[3] = {0, 0, 0};
    if (!spec.empty() && spec[0] == '#') {
        const std::string digits = spec.substr(1);
        if (digits.empty() || digits.size() % 3 != 0) return false;
        const size_t width = digits.size() / 3;
        if (width > 4) return false;
        for (int i = 0; i < 3; ++i) {
            uint32_t v = 0;
            if (!parseHex(digits.substr(size_t(i) * width, width), v)) return false;
            ch[i] = scaleChannelToByte(v, int(width));
        }
    } else if (spec.rfind("rgb:", 0) == 0) {
        const std::string body = spec.substr(4);
        size_t start = 0;
        for (int i = 0; i < 3; ++i) {
            const size_t slash = body.find('/', start);
            if (i < 2 && slash == std::string::npos) return false;
            const std::string part =
                (i == 2) ? body.substr(start) : body.substr(start, slash - start);
            if (part.empty() || part.size() > 4) return false;
            uint32_t v = 0;
            if (!parseHex(part, v)) return false;
            ch[i] = scaleChannelToByte(v, int(part.size()));
            if (i < 2) start = slash + 1;
        }
        if (body.find('/', start) != std::string::npos) return false;  // 多余分量
    } else {
        return false;
    }
    rgbOut = (uint32_t(ch[0]) << 16) | (uint32_t(ch[1]) << 8) | uint32_t(ch[2]);
    return true;
}

// xterm 应答体：每 8 位通道翻倍成 16 位（`rgb:fafa/fcfc/fbfb`）
std::string colorReportBody(uint32_t rgb) {
    static const char kHex[] = "0123456789abcdef";
    std::string out = "rgb:";
    for (int i = 2; i >= 0; --i) {
        const uint32_t byte = (rgb >> (8 * i)) & 0xffu;
        const char hi = kHex[(byte >> 4) & 0xfu];
        const char lo = kHex[byte & 0xfu];
        out += hi; out += lo; out += hi; out += lo;
        if (i > 0) out += '/';
    }
    return out;
}

VTermColor colorOfRgb(uint32_t rgb) {
    VTermColor c;
    vterm_color_rgb(&c, uint8_t((rgb >> 16) & 0xffu), uint8_t((rgb >> 8) & 0xffu),
                    uint8_t(rgb & 0xffu));
    return c;
}

uint32_t rgbOfColor(const VTermColor& c) {
    return (uint32_t(c.rgb.red) << 16) | (uint32_t(c.rgb.green) << 8) | uint32_t(c.rgb.blue);
}

} // namespace

struct VtermCore::Impl {
    static constexpr size_t kScrollbackMax = 10000; // 行上限，超限丢最旧（FIFO）

    std::mutex mutex;
    VTerm* vt = nullptr;
    VTermScreen* screen = nullptr;
    VTermState* state = nullptr;
    int rows = 0;
    int cols = 0;
    std::vector<TerminalCell> cells;      // rows*cols 平铺，自有缓冲（single-writer）
    int cursorRow = 0;
    int cursorCol = 0;
    int generation = 0;
    bool altscreen = false;
    // M2 Task 6：OSC 0/2 标题 + bell（feed 锁内写，UI 线程锁内读）
    std::string title;
    uint32_t bellCount = 0;
    std::function<void()> bellHandler;
    bool bracketedPaste = false;
    // 鼠标上报模式位（DECSET 1000/1002/1003 各自的开关；任一置位=上报）
    static constexpr unsigned kMouseClick = 1u << 0;  // 1000
    static constexpr unsigned kMouseDrag = 1u << 1;   // 1002
    static constexpr unsigned kMouseMove = 1u << 2;   // 1003
    unsigned mouseModes = 0;
    bool focusMode = false;    // DECSET 1004 焦点事件上报
    bool syncOutput = false;   // DECSET 2026 同步输出
    int cursorShapeValue = -1; // DECSCUSR（-1=未指定）
    // kitty 键盘协议栈（CSI > u 压栈 / < 弹栈 / = 设值）；只存 supported 两位
    std::vector<unsigned char> keyboardStack{0};
    std::string* currentReply = nullptr;  // feed 期间非空（单 writer 线程内）
    // damage 合并矩形（end 端排他；dirty 才有效）
    bool dirty = false;
    VTermRect pending{0, 0, 0, 0};
    std::deque<std::vector<VTermScreenCell>> scrollback;
    size_t scrollbackLimit = kScrollbackMax;  // need250：设置面板可改（改小即裁最旧）
    // 累计真推入行数（历史选区文档锚点 base = totalPushed - scrollback.size()）。
    // popline 把行搬回屏幕、setScrollbackLimit 裁旧都不回退——只增不减，否则锚点漂移。
    uint64_t totalPushed = 0;
    // bracketed paste 字节级跟踪残留（≤7 字节候选前缀）
    std::string bpTail;
    // 鼠标/私有模式字节级跟踪残留（未走完的 `ESC [ ? …` 候选序列，上限 64 字节）
    std::string mouseTail;
    // kitty 协议序列（`ESC [ > / < / = … u`）与 DECSCUSR（`ESC [ … SP q`）残留
    std::string keyTail;
    std::string cursorTail;
    // ---- OSC 52 写方向（need#490）----
    // libvterm 自行 base64 解码后按片回调 selectionSetImpl；这里累积分片、超限整条丢弃，
    // 末端 sanitize 后入队（UI 线程 takeClipboardWrite 取走落系统剪贴板）。
    std::string clipAccum;                // 当前 OSC 52 已解码字节累积
    bool clipOverflow = false;            // 本序列已超 kOsc52MaxBytes → 整条作废
    std::deque<std::string> pendingClipboardWrites;  // 待 UI 取走的文本（FIFO）
    // libvterm 解码缓冲（每 state 独有；多会话并发须各自一份，不能 static）
    char selectionBuf[4096] = {};
    // OSC 7 当前工作目录上报（分片累积，上限 4096 字节防超长序列）
    std::string workingDir;
    std::string osc7Accum;
    bool osc7Overflow = false;
    // ---- bug#667 OSC 10/11 动态默认色 ----
    // 宿主播种值（页面按色板/主题算好送来）与子进程改写标志分开存：播种不覆盖
    // 已被子进程改写的分量，OSC 110/111 复位回落播种值（不是 libvterm 内建默认）。
    uint32_t seedFg = 0;
    uint32_t seedBg = 0;
    bool seeded = false;
    bool seedIsDark = false;
    bool fgOverridden = false;
    bool bgOverridden = false;
    // 分片累积（与 OSC 7 同款：上限防超长序列，末片才解析）
    std::string dynAccum;
    int dynCommand = 0;
    bool dynOverflow = false;

    ~Impl() {
        if (vt) vterm_free(vt);
    }

    void init(int r, int c) {
        rows = r;
        cols = c;
        vt = vterm_new(rows, cols);
        vterm_set_utf8(vt, 1);
        state = vterm_obtain_state(vt);
        screen = vterm_obtain_screen(vt);
        // 官方顺序（pangoterm 同款）：hard reset 必须在 obtain_screen **之后**——
        // reset 的 setpenattr 会转发初始化 screen 侧 pen（默认 fg=RGB(240,240,240)），
        // screen 未建时该转发丢失 → ScreenCell pen 停在脏内存（fg=RGB(0,0,0) 实证）；
        // 且 G0/G1 编码表也只在 reset 初始化（state.c:2141），漏 reset 则首喂 ASCII 崩
        vterm_state_reset(state, 1);
        vterm_state_get_default_colors(state, &defaultFg, &defaultBg);
        // ⚠ 不注册 VTermStateCallbacks：obtain_screen 时 screen 层已把内部回调表挂进
        // state（screen.c:903，含 putglyph→screen 转发），而 vterm_state_set_callbacks
        // 是**整表替换**——再挂自定义表会覆盖转发链，glyph 不进网格、damage 恒零
        // （实证：damageCbTramp 零命中、cells 全零）。宿主回调面 = VTermScreenCallbacks
        //（damage/movecursor/settermprop/resize/sb_*）——见下方 screenCbs。
        static const VTermScreenCallbacks screenCbs = {
            /* damage      */ damageCbTramp,
            /* moverect    */ nullptr,
            /* movecursor  */ movecursorScreenTramp,
            /* settermprop */ settermpropTramp,
            /* bell        */ bellScreenTramp,
            /* resize      */ screenResizeTramp,
            /* sb_pushline */ pushlineTramp,
            /* sb_popline  */ poplineTramp,
            /* sb_clear    */ nullptr,
            /* sb_pushline4*/ nullptr,
        };
        vterm_screen_set_callbacks(screen, &screenCbs, this);
        vterm_screen_enable_reflow(screen, true);
        vterm_screen_enable_altscreen(screen, 1);
        vterm_screen_set_damage_merge(screen, VTERM_DAMAGE_SCROLL);
        vterm_output_set_callback(vt, outputTramp, this);
        // OSC 52 写方向（need#490）：注册 selection set 回调；query 恒 nullptr = 读方向
        // 永不回话（libvterm 仅当 query 非空才应答）。解码缓冲用本 Impl 自有成员——
        // 多会话（win 多标签）各自一份，不可 static（会跨会话串数据/竞态）。
        static const VTermSelectionCallbacks selCbs = {
            /* set   */ selectionSetTramp,
            /* query */ nullptr,  // kAllowOsc52Read=false：读方向拒绝
        };
        vterm_state_set_selection_callbacks(state, &selCbs, this, selectionBuf,
                                            sizeof selectionBuf);
        // OSC 7 当前目录：libvterm 不内建解析 OSC 7，挂 unrecognised fallbacks 的 osc 通道
        static const VTermStateFallbacks fallbacks = {
            /* control */ nullptr,
            /* csi     */ nullptr,
            /* osc     */ oscFallbackTramp,
            /* dcs     */ nullptr,
            /* apc     */ nullptr,
            /* pm      */ nullptr,
            /* sos     */ nullptr,
        };
        vterm_screen_set_unrecognised_fallbacks(screen, &fallbacks, this);
        cells.assign(size_t(rows) * cols, TerminalCell{});
    }

    // ---- 网格转译（全部在持锁 feed/resize 栈内）----

    TerminalCell translateCell(const VTermScreenCell& sc) const {
        TerminalCell t;
        // 宽字占位：libvterm 对 width>1 glyph 的右侧格写 chars[0]=(uint32_t)-1
        // （screen.c:197），get_cell 读回该格 width=1（screen.c cell 默认值）——
        // 规范化为 cp=0 spacer（Corta BridgeCell 契约）且 width=0（零宽占位）：
        // 计宽侧按 width 累加列前缀，占位再记 1 格会让每个 CJK 后整行右移 1 格
        const bool spacer = sc.chars[0] == 0xFFFFFFFFu;
        t.cp = spacer ? 0u : sc.chars[0]; // 首 scalar；组合序列 chars[1..] 降级
        t.width = spacer ? uint8_t(0) : (sc.width == 2 ? uint8_t(2) : uint8_t(1));
        t.attrs = translateAttrs(sc.attrs);
        t.fg = translateColor(sc.fg, defaultFg);
        t.bg = translateColor(sc.bg, defaultBg);
        return t;
    }

    void unionPending(const VTermRect& r) {
        VTermRect clamped = r;
        if (clamped.start_row < 0) clamped.start_row = 0;
        if (clamped.start_col < 0) clamped.start_col = 0;
        if (clamped.end_row > rows) clamped.end_row = rows;
        if (clamped.end_col > cols) clamped.end_col = cols;
        if (clamped.start_row >= clamped.end_row || clamped.start_col >= clamped.end_col)
            return;
        if (!dirty) {
            pending = clamped;
            dirty = true;
            return;
        }
        if (clamped.start_row < pending.start_row) pending.start_row = clamped.start_row;
        if (clamped.start_col < pending.start_col) pending.start_col = clamped.start_col;
        if (clamped.end_row > pending.end_row) pending.end_row = clamped.end_row;
        if (clamped.end_col > pending.end_col) pending.end_col = clamped.end_col;
    }

    void flushDamageLocked() {
        if (!dirty) return;
        for (int r = pending.start_row; r < pending.end_row; ++r) {
            for (int c = pending.start_col; c < pending.end_col; ++c) {
                VTermScreenCell sc;
                VTermPos pos;
                pos.row = r;
                pos.col = c;
                vterm_screen_get_cell(screen, pos, &sc);
                cells[size_t(r) * cols + c] = translateCell(sc);
            }
        }
        dirty = false;
    }

    void syncFullLocked() {
        VTermRect all;
        all.start_row = 0;
        all.end_row = rows;
        all.start_col = 0;
        all.end_col = cols;
        unionPending(all);
        flushDamageLocked();
    }

    // ---- feed 侧 bracketed paste 跟踪 ----
    // shortcut: ~25 行字节级平行扫描（仅识别标准形 CSI ?2004 h/l）；升级触发=
    // libvterm 暴露 VTERM_PROP_PASTE 时整体删除（0.3.3 该模式存私有
    // state->mode.bracketpaste，state.c:861，不走 unrecognised fallback）。
    void trackBracketed(const uint8_t* b, int32_t n) {
        static const char kSeq[] = "\x1b[?2004";
        bpTail.append(reinterpret_cast<const char*>(b), size_t(n));
        size_t pos = 0;
        while (pos + sizeof(kSeq) /*含 \0，即 8；全序列=7 前缀+fin*/ <= bpTail.size()) {
            if (bpTail.compare(pos, sizeof(kSeq) - 1, kSeq, sizeof(kSeq) - 1) == 0 &&
                pos + sizeof(kSeq) - 1 < bpTail.size()) {
                const char fin = bpTail[pos + sizeof(kSeq) - 1];
                if (fin == 'h' || fin == 'l') {
                    bracketedPaste = fin == 'h';
                    pos += sizeof(kSeq); // 越过整个 8 字节序列
                    continue;
                }
            }
            ++pos;
        }
        if (pos > 0) bpTail.erase(0, pos);
        if (bpTail.size() > sizeof(kSeq) - 1) bpTail.erase(0, bpTail.size() - (sizeof(kSeq) - 1));
    }

    // ---- feed 侧鼠标上报模式跟踪 ----
    // shortcut: 与 trackBracketed 同构的字节级平行扫描，只认 `ESC [ ? <参数;…> h|l`。
    // 不改 libvterm 的依据：模式落在私有 VTermState（state->mouse_flags /
    // state->mouse_protocol，state.c:2252 / 840），vterm.h 无任何 getter；
    // 1006（SGR 编码）**不必**跟踪——编码由库内按 mouse_protocol 决定（mouse.c:39-42），
    // 页面只需要「应用是否要求上报」这一个布尔。
    // 多参合并形 `?1000;1006h` 也认（部分 TUI 如此发送）；终结符跨 chunk 时残留
    // 到 mouseTail 等下一批（与 bpTail 同法）。
    void trackMouse(const uint8_t* b, int32_t n) {
        mouseTail.append(reinterpret_cast<const char*>(b), size_t(n));
        const size_t size = mouseTail.size();
        size_t pos = 0;
        while (pos + 3 <= size) {
            if (mouseTail.compare(pos, 3, "\x1b[?", 3) != 0) {
                ++pos;
                continue;
            }
            size_t p = pos + 3;  // 参数段：数字与 ';'，直到终结符
            while (p < size &&
                   ((mouseTail[p] >= '0' && mouseTail[p] <= '9') || mouseTail[p] == ';'))
                ++p;
            if (p >= size) break;  // 终结符未到齐：整个候选留 tail
            const char fin = mouseTail[p];
            if (fin == 'h' || fin == 'l') {
                applyPrivateModeParams(pos + 3, p, fin == 'h');
                pos = p + 1;
                continue;
            }
            ++pos;  // 其它 CSI：只跳过前缀，逐字节继续找（不吞未知长序列）
        }
        if (pos > 0) mouseTail.erase(0, pos);
        if (mouseTail.size() > 64) mouseTail.erase(0, mouseTail.size() - 64);
    }

    // 参数段 [begin,end) 逐个数字判 1000/1002/1003（鼠标）/1004（焦点）/2026（同步输出）。
    // 数字长度封顶防溢出。
    void applyPrivateModeParams(size_t begin, size_t end, bool on) {
        int num = 0;
        int digits = 0;
        for (size_t i = begin; i <= end; ++i) {
            const char ch = i < end ? mouseTail[i] : ';';
            if (ch >= '0' && ch <= '9') {
                if (digits < 5) num = num * 10 + (ch - '0');
                ++digits;
                continue;
            }
            const unsigned bit = num == 1000 ? kMouseClick
                                 : num == 1002 ? kMouseDrag
                                 : num == 1003 ? kMouseMove
                                               : 0u;
            if (bit != 0) {
                if (on)
                    mouseModes |= bit;
                else
                    mouseModes &= ~bit;
            } else if (num == 1004) {
                focusMode = on;
            } else if (num == 2026) {
                syncOutput = on;
            }
            num = 0;
            digits = 0;
        }
    }

    // ---- feed 侧私有 CSI 非 '?' 序列跟踪（kitty 键盘协议 / DECSCUSR）----
    // shortcut: libvterm 0.3.3 不解析这两族（kitty `CSI >…u` 无 getter，DECSCUSR 无
    // 状态导出），只能字节级平行扫描；升级触发 = libvterm 暴露对应 getter 时整体删除。
    void trackKeyboardProtocol(const uint8_t* b, int32_t n) {
        keyTail.append(reinterpret_cast<const char*>(b), size_t(n));
        const size_t size = keyTail.size();
        size_t pos = 0;
        while (pos + 3 <= size) {
            const char mid = keyTail[pos + 2];
            if (keyTail.compare(pos, 2, "\x1b[") != 0 ||
                (mid != '>' && mid != '<' && mid != '=')) {
                ++pos;
                continue;
            }
            size_t p = pos + 3;
            while (p < size && ((keyTail[p] >= '0' && keyTail[p] <= '9') || keyTail[p] == ';'))
                ++p;
            if (p >= size) break;  // 终结符未到齐：整个候选留 tail
            if (keyTail[p] != 'u') {
                ++pos;  // 其它序列：跳过前缀逐字节继续
                continue;
            }
            int v[2] = {0, 0};
            int idx = 0;
            int digits = 0;
            for (size_t i = pos + 3; i <= p; ++i) {
                const char ch = i < p ? keyTail[i] : ';';
                if (ch >= '0' && ch <= '9') {
                    if (idx < 2 && digits < 5) v[idx] = v[idx] * 10 + (ch - '0');
                    ++digits;
                    continue;
                }
                if (idx < 2) ++idx;
                digits = 0;
            }
            // supported 位与 Corta KeyboardEnhancementFlags.supported 同值
            const unsigned char flags = static_cast<unsigned char>(v[0] & 0x3);
            if (mid == '>') {
                keyboardStack.push_back(flags);
                if (keyboardStack.size() > 32) keyboardStack.erase(keyboardStack.begin());
            } else if (mid == '<') {
                const int count = v[0] > 0 ? v[0] : 1;
                const int pop = std::min(count, int(keyboardStack.size()) - 1);
                keyboardStack.resize(keyboardStack.size() - static_cast<size_t>(pop));
            } else {
                const int mode = v[1] == 0 ? 1 : v[1];
                unsigned char& top = keyboardStack.back();
                if (mode == 2) top = static_cast<unsigned char>(top | flags);
                else if (mode == 3) top = static_cast<unsigned char>(top & ~flags);
                else top = flags;
            }
            pos = p + 1;
        }
        if (pos > 0) keyTail.erase(0, pos);
        if (keyTail.size() > 64) keyTail.erase(0, keyTail.size() - 64);
    }

    // DECSCUSR：`CSI Ps SP q`（无参=0）。只认 0..6，其它值忽略。
    void trackCursorShape(const uint8_t* b, int32_t n) {
        cursorTail.append(reinterpret_cast<const char*>(b), size_t(n));
        const size_t size = cursorTail.size();
        size_t pos = 0;
        while (pos + 2 <= size) {
            if (cursorTail.compare(pos, 2, "\x1b[") != 0) {
                ++pos;
                continue;
            }
            size_t p = pos + 2;
            while (p < size && cursorTail[p] >= '0' && cursorTail[p] <= '9') ++p;
            if (p >= size) break;  // 等参数/终结符
            if (cursorTail[p] != ' ') {
                ++pos;
                continue;
            }
            if (p + 1 >= size) break;  // 空格到了、q 未到
            if (cursorTail[p + 1] != 'q') {
                ++pos;
                continue;
            }
            int value = 0;
            int digits = 0;
            for (size_t i = pos + 2; i < p; ++i) {
                if (digits < 2) value = value * 10 + (cursorTail[i] - '0');
                ++digits;
            }
            if (digits == 0) value = 0;
            if (value >= 0 && value <= 6) cursorShapeValue = value;
            pos = p + 2;
        }
        if (pos > 0) cursorTail.erase(0, pos);
        if (cursorTail.size() > 32) cursorTail.erase(0, cursorTail.size() - 32);
    }

    // ---- libvterm 回调（静态自由函数见文件尾桥接块）----

    VTermColor defaultFg;   // state 默认 pen 色（init 缓存，translateColor 规范化用）
    VTermColor defaultBg;

    // 把 libvterm state 默认 pen + 本层规范化基线缓存一起换掉，然后全量重转译。
    // 缓存必须同步：translateColor 拿它判「显式色是否等于默认」——只换 state 不换
    // 缓存，等于新默认的显式色不归 kind 0（widget 不走主题字色），等于旧默认的
    // 显式色反被误吞成默认（真彩丢失）。
    void applyDefaultsLocked(uint32_t fgRGB, uint32_t bgRGB) {
        VTermColor fg = colorOfRgb(fgRGB);
        VTermColor bg = colorOfRgb(bgRGB);
        vterm_state_set_default_colors(state, &fg, &bg);
        vterm_state_get_default_colors(state, &defaultFg, &defaultBg);
        syncFullLocked();
        generation++;
    }

    // 宿主播种（UI 线程锁内）：已被子进程 OSC 10/11 改写的分量保持子进程值。
    void seedDefaultsLocked(uint32_t fgRGB, uint32_t bgRGB, bool isDark) {
        seedFg = fgRGB;
        seedBg = bgRGB;
        seedIsDark = isDark;
        seeded = true;
        applyDefaultsLocked(fgOverridden ? rgbOfColor(defaultFg) : fgRGB,
                            bgOverridden ? rgbOfColor(defaultBg) : bgRGB);
    }

    // 当前生效默认色（查询应答与 frame.dyn* 同源）
    uint32_t effectiveFg() const { return rgbOfColor(defaultFg); }
    uint32_t effectiveBg() const { return rgbOfColor(defaultBg); }

    // OSC 10/11 查询应答 / 设值 / 110-111 复位（末片解析后调用）。
    void handleDynamicColor(int command, const std::string& payload) {
        if (command == 110 || command == 111) {
            // 复位回落宿主播种值；未播种则回落 libvterm 内建默认（240 灰 / 黑）
            if (command == 110) {
                fgOverridden = false;
                applyDefaultsLocked(seeded ? seedFg : 0xF0F0F0u, effectiveBg());
            } else {
                bgOverridden = false;
                applyDefaultsLocked(effectiveFg(), seeded ? seedBg : 0x000000u);
            }
            return;
        }
        const bool isFg = (command == 10);
        if (payload == "?") {
            // xterm 口径：ESC ] <code> ; rgb:RRRR/GGGG/BBBB + ST 终结
            std::string reply = "\x1b]" + std::to_string(command) + ";" +
                                colorReportBody(isFg ? effectiveFg() : effectiveBg()) +
                                "\x1b\\";
            outputCbImpl(reply.data(), reply.size());
            return;
        }
        uint32_t rgb = 0;
        if (!parseColorSpec(payload, rgb)) return;  // 非法 spec 不改色
        if (isFg) {
            fgOverridden = true;
            applyDefaultsLocked(rgb, effectiveBg());
        } else {
            bgOverridden = true;
            applyDefaultsLocked(effectiveFg(), rgb);
        }
    }

    void damageCbImpl(VTermRect rect) {
        unionPending(rect);
        generation++;
    }

    void movecursorCbImpl(VTermPos pos, VTermPos old, int visible) {
        (void)old;
        (void)visible;
        cursorRow = pos.row;
        cursorCol = pos.col;
    }

    void screenResizeCbImpl(int r, int c) {
        rows = r;
        cols = c;
        cells.assign(size_t(rows) * cols, TerminalCell{});
        generation++;
    }

    void settermpropCbImpl(VTermProp prop, VTermValue* val) {
        if (prop == VTERM_PROP_ALTSCREEN && val) altscreen = val->boolean != 0;
        // M2 Task 6：OSC 0/2 → 窗口标题（libvterm 已解析并转字符串）
        if (prop == VTERM_PROP_TITLE && val && val->string.str != nullptr) {
            title.assign(val->string.str, val->string.len);
        }
    }

    void bellCbImpl() {
        ++bellCount;
        if (bellHandler) bellHandler();
    }

    int pushlineCbImpl(int c, const VTermScreenCell* lineCells) {
        scrollback.emplace_back(lineCells, lineCells + c);
        ++totalPushed;
        // need250：上限可由设置面板动态收窄（setScrollbackLimit 写 scrollbackLimit）
        if (scrollback.size() > scrollbackLimit) scrollback.pop_front();
        generation++;
        return 1;
    }

    int poplineCbImpl(int c, VTermScreenCell* lineCells) {
        if (scrollback.empty()) return 0;
        std::vector<VTermScreenCell> line = std::move(scrollback.front());
        scrollback.pop_front();
        const int take = int(line.size()) < c ? int(line.size()) : c;
        for (int i = 0; i < c; ++i) {
            if (i < take) {
                lineCells[i] = line[size_t(i)];
            } else {
                // padding：空白 + state 默认色（与 erase 填充同源）
                memset(&lineCells[i], 0, sizeof(VTermScreenCell));
                lineCells[i].width = 1;
                VTermColor dfg;
                VTermColor dbg;
                vterm_state_get_default_colors(state, &dfg, &dbg);
                lineCells[i].fg = dfg;
                lineCells[i].bg = dbg;
            }
        }
        return 1;
    }

    void outputCbImpl(const char* s, size_t len) {
        if (currentReply) currentReply->append(s, len);
    }

    // OSC 52 写方向分片回调（libvterm selection set）。libvterm 已解 base64：frag.str 为
    // 解码后字节、initial=序列首片、final=序列末片。分片累积，超 kOsc52MaxBytes 整条作废
    //（防炸弹）；末片 sanitize 后入队。空 payload 不入队（不允许程序清空剪贴板）。
    void selectionCbImpl(VTermStringFragment frag) {
        if (frag.initial) {
            clipAccum.clear();
            clipOverflow = false;
        }
        if (frag.str != nullptr && frag.len > 0) {
            if (!clipOverflow &&
                clipAccum.size() + frag.len > kOsc52MaxBytes) {
                clipOverflow = true;
                clipAccum.clear();
            }
            if (!clipOverflow) clipAccum.append(frag.str, frag.len);
        }
        if (!frag.final) return;
        const bool overflowed = clipOverflow;
        clipOverflow = false;
        if (overflowed) {
            clipAccum.clear();
            return;
        }
        if (clipAccum.empty()) return;
        std::string text = sanitiseClipboardText(clipAccum);
        clipAccum.clear();
        if (text.empty()) return;
        if (pendingClipboardWrites.size() >= kMaxPendingClipboard)
            pendingClipboardWrites.pop_front();
        pendingClipboardWrites.push_back(std::move(text));
    }

    int oscFallbackImpl(int command, VTermStringFragment frag) {
        // bug#667：OSC 10/11（查询/设值）与 110/111（复位）——libvterm 不内建解析，
        // 走与 OSC 7 同一条 unrecognised 通道。不接 = TUI 问背景色得不到回答，
        // 按假定深色背景挑配色，亮色画布上浅灰字不可读（用户 2026-12-17 实测）。
        if (command == 10 || command == 11 || command == 110 || command == 111) {
            constexpr std::size_t kOscDynMaxBytes = 256;  // 色 spec 极短，超限即作废
            if (frag.initial) {
                dynAccum.clear();
                dynCommand = command;
                dynOverflow = false;
            }
            if (!dynOverflow && frag.str != nullptr && frag.len > 0) {
                if (dynAccum.size() + frag.len > kOscDynMaxBytes) {
                    dynOverflow = true;
                    dynAccum.clear();
                } else {
                    dynAccum.append(frag.str, frag.len);
                }
            }
            if (frag.final) {
                // 110/111 无 payload 也要执行（复位）；10/11 空 payload 无意义
                if (!dynOverflow && (command >= 110 || !dynAccum.empty()))
                    handleDynamicColor(command, dynAccum);
                dynAccum.clear();
                dynOverflow = false;
            }
            return 1;
        }
        if (command != 7) return 0;
        constexpr std::size_t kOsc7MaxBytes = 4096;
        if (frag.initial) {
            osc7Accum.clear();
            osc7Overflow = false;
        }
        if (!osc7Overflow && frag.str != nullptr && frag.len > 0) {
            if (osc7Accum.size() + frag.len > kOsc7MaxBytes) {
                osc7Overflow = true;
                osc7Accum.clear();
            } else {
                osc7Accum.append(frag.str, frag.len);
            }
        }
        if (frag.final) {
            if (!osc7Overflow && !osc7Accum.empty()) {
                std::string parsed = parseOsc7WorkingDirectory(osc7Accum);
                if (!parsed.empty()) workingDir = std::move(parsed);
            }
            osc7Accum.clear();
            osc7Overflow = false;
        }
        return 1;
    }
};

// ---- C 回调桥（libvterm 函数指针表只认 C 签名）----

namespace {
int damageCbTramp(VTermRect rect, void* user) {
    static_cast<VtermCore::Impl*>(user)->damageCbImpl(rect);
    return 1;
}
int movecursorScreenTramp(VTermPos pos, VTermPos old, int visible, void* user) {
    static_cast<VtermCore::Impl*>(user)->movecursorCbImpl(pos, old, visible);
    return 1;
}
int bellScreenTramp(void* user) {
    static_cast<VtermCore::Impl*>(user)->bellCbImpl();
    return 1;
}

int settermpropTramp(VTermProp prop, VTermValue* val, void* user) {
    static_cast<VtermCore::Impl*>(user)->settermpropCbImpl(prop, val);
    return 1;
}
int screenResizeTramp(int rows, int cols, void* user) {
    static_cast<VtermCore::Impl*>(user)->screenResizeCbImpl(rows, cols);
    return 1;
}
int pushlineTramp(int cols, const VTermScreenCell* cells, void* user) {
    return static_cast<VtermCore::Impl*>(user)->pushlineCbImpl(cols, cells);
}
int poplineTramp(int cols, VTermScreenCell* cells, void* user) {
    return static_cast<VtermCore::Impl*>(user)->poplineCbImpl(cols, cells);
}
int selectionSetTramp(VTermSelectionMask mask, VTermStringFragment frag, void* user) {
    (void)mask;
    static_cast<VtermCore::Impl*>(user)->selectionCbImpl(frag);
    return 1;
}
int oscFallbackTramp(int command, VTermStringFragment frag, void* user) {
    return static_cast<VtermCore::Impl*>(user)->oscFallbackImpl(command, frag);
}
void outputTramp(const char* s, size_t len, void* user) {
    static_cast<VtermCore::Impl*>(user)->outputCbImpl(s, len);
}
} // namespace

// Impl 内引用的桥接符号（静态表成员初始化需要地址）
// 注意：上表以文件局部静态构造，Impl::init 中的 static 表与此同址。

VtermCore::VtermCore(int rows, int cols) : impl_(new Impl) {
    impl_->init(rows, cols);
}

VtermCore::~VtermCore() = default;

void VtermCore::feed(const uint8_t* bytes, int32_t count, std::string* replyOut) {
    if (count <= 0) return;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->currentReply = replyOut;
    vterm_input_write(impl_->vt, reinterpret_cast<const char*>(bytes), size_t(count));
    vterm_screen_flush_damage(impl_->screen);   // 幂等：merge 模式下冲出合并 damage
    impl_->flushDamageLocked();
    impl_->trackBracketed(bytes, count);
    impl_->trackMouse(bytes, count);
    impl_->trackKeyboardProtocol(bytes, count);
    impl_->trackCursorShape(bytes, count);
    impl_->currentReply = nullptr;
}

void VtermCore::resize(int rows, int cols) {
    if (rows <= 0 || cols <= 0) return;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    vterm_set_size(impl_->vt, rows, cols);
    vterm_screen_flush_damage(impl_->screen);
    impl_->flushDamageLocked();
    if (impl_->dirty || impl_->rows != rows || impl_->cols != cols) impl_->syncFullLocked();
}

bool VtermCore::snapshotAll(TerminalReadSnapshot& out) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    out.frame.rows = impl_->rows;
    out.frame.cols = impl_->cols;
    out.frame.cursorRow = impl_->cursorRow;
    out.frame.cursorCol = impl_->cursorCol;
    out.frame.cells = impl_->cells;
    // bug#667：动态默认色随帧读回（与查询应答同源 effective*）
    out.frame.dynFg = impl_->effectiveFg();
    out.frame.dynBg = impl_->effectiveBg();
    out.frame.dynFgOverridden = impl_->fgOverridden ? 1 : 0;
    out.frame.dynBgOverridden = impl_->bgOverridden ? 1 : 0;
    out.scrollbackCount = int(impl_->scrollback.size());
    out.totalPushed = impl_->totalPushed;
    return true;
}

TerminalFrame VtermCore::snapshot() const {
    TerminalReadSnapshot snap;
    snapshotAll(snap);
    return std::move(snap.frame);
}

int VtermCore::pendingGeneration() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->generation;
}

int VtermCore::scrollbackCount() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return int(impl_->scrollback.size());
}

// need250：改回滚上限；超限裁最旧（UI 线程锁内，与 snapshot/scrollback 读同锁）
void VtermCore::setScrollbackLimit(size_t lines) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->scrollbackLimit = std::max<size_t>(lines, 1);
    while (impl_->scrollback.size() > impl_->scrollbackLimit) impl_->scrollback.pop_front();
}

// bug#667：宿主播种动态默认色（UI 线程锁内，与 feed/snapshot 同锁）
void VtermCore::setDefaultColors(uint32_t fgRGB, uint32_t bgRGB, bool isDark) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->seedDefaultsLocked(fgRGB, bgRGB, isDark);
}

bool VtermCore::scrollbackLine(int index, std::string& out) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (index < 0 || size_t(index) >= impl_->scrollback.size()) return false;
    out.clear();
    for (const VTermScreenCell& sc : impl_->scrollback[size_t(index)]) {
        // 跳过空白 cell 与宽字占位 cell（chars[0]=(uint32_t)-1，screen.c:197，对齐网格侧）
        if (sc.chars[0] != 0 && sc.chars[0] != 0xFFFFFFFFu)
            appendCodepointUtf8(out, sc.chars[0]);
    }
    return true;
}

bool VtermCore::scrollbackCells(int index, std::vector<TerminalCell>& out) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (index < 0 || size_t(index) >= impl_->scrollback.size()) return false;
    const std::vector<VTermScreenCell>& line = impl_->scrollback[size_t(index)];
    out.resize(line.size());
    for (size_t i = 0; i < line.size(); ++i) out[i] = impl_->translateCell(line[i]);
    return true;
}

uint64_t VtermCore::scrollbackTotalPushed() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->totalPushed;
}

bool VtermCore::selectionText(int rowStart, int colStart, int rowEnd, int colEnd,
                              std::string& out) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    // 反向拖选规范化（P1-3①）：锚/头两端的行列取 min/max——首行取左列、末行取右列
    //（与 page 层 3 高亮 c0/c1 同口径），调用方无需自行排序
    const int top = std::min(rowStart, rowEnd);
    const int bottom = std::max(rowStart, rowEnd);
    const int colL = std::min(colStart, colEnd);
    const int colR = std::max(colStart, colEnd);
    if (top < 0 || colL < 0 || bottom >= impl_->rows || colL >= impl_->cols ||
        colR >= impl_->cols)
        return false;
    out.clear();
    for (int r = top; r <= bottom; ++r) {
        const int c0 = r == top ? colL : 0;
        const int c1 = r == bottom ? colR : impl_->cols - 1;
        std::string line;
        for (int c = c0; c <= c1; ++c) {
            const TerminalCell& cell = impl_->cells[size_t(r) * impl_->cols + c];
            if (cell.cp == 0) {
                if (cell.width == 0)
                    continue; // P1-2：宽字占位格（CJK spacer）不入文本——选区与屏幕一致
                line.push_back(' ');
            } else {
                appendCodepointUtf8(line, cell.cp);
            }
        }
        // 行尾 trim（所见即所得口径：尾空白不进剪贴板）
        while (!line.empty() && line.back() == ' ') line.pop_back();
        if (r > top) out.push_back('\n'); // 行间换行：纯行界判定（空白行保留为空行）
        out += line;
    }
    return true;
}

std::string VtermCore::title() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->title;
}

std::string VtermCore::workingDirectory() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->workingDir;
}

std::string parseOsc7WorkingDirectory(const std::string& payload,
                                      const std::string& localHost) {
    // 仅认 file://<host>/<path> URI（scheme 大小写不敏感）
    if (payload.size() < 8) return {};
    auto asciiLower = [](unsigned char c) -> char {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : static_cast<char>(c);
    };
    const char kScheme[] = "file://";
    for (size_t i = 0; i < 7; ++i) {
        if (asciiLower(static_cast<unsigned char>(payload[i])) != kScheme[i]) return {};
    }
    const size_t pathStart = payload.find('/', 7);
    if (pathStart == std::string::npos) return {};

    // P2 (#534)：校验 OSC 7 host 必须属于本机（空 host / localhost / 本机主机名），
    // 防止 SSH 远端会话上报的 file://remote-host/... 被误当成可在本机打开的目录。
    // 全等或一方为另一方 + ".local"（本机 FQDN 与短名两形态互认）——短名前缀比对
    // 过宽：dev.corp.x 与 dev.local 会被互判本机，正是要防的远端误判。
    const std::string host = payload.substr(7, pathStart - 7);
    if (!host.empty()) {
        auto toLowerStr = [&](const std::string& s) {
            std::string out;
            out.reserve(s.size());
            for (unsigned char c : s) out.push_back(asciiLower(c));
            return out;
        };
        const std::string hostLower = toLowerStr(host);
        const std::string localLower = toLowerStr(localHost);
        const bool isLocal =
            hostLower == "localhost" ||
            (!localLower.empty() &&
             (hostLower == localLower ||
              hostLower == localLower + ".local" ||
              localLower == hostLower + ".local"));
        if (!isLocal) return {};
    }

    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    std::string decoded;
    decoded.reserve(payload.size() - pathStart);
    for (size_t i = pathStart; i < payload.size(); ++i) {
        const char ch = payload[i];
        if (ch == '\0' || ch == '\r' || ch == '\n') return {};
        if (ch == '%' && i + 2 < payload.size()) {
            const int hi = hexVal(payload[i + 1]);
            const int lo = hexVal(payload[i + 2]);
            if (hi >= 0 && lo >= 0) {
                const unsigned char byte = static_cast<unsigned char>((hi << 4) | lo);
                if (byte == 0 || byte == '\r' || byte == '\n') return {};
                decoded.push_back(static_cast<char>(byte));
                i += 2;
                continue;
            }
        }
        decoded.push_back(ch);
    }
    if (decoded.empty()) return {};
    auto isAlpha = [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    };
    // Windows URI 形 /C:/Users/... → 剥前导斜杠变为 C:/Users/...
    if (decoded.size() >= 3 && decoded[0] == '/' && isAlpha(decoded[1]) && decoded[2] == ':') {
        decoded.erase(0, 1);
    }
    // 去掉多余尾斜杠（保留 "/" 与 Windows 盘符根 "C:/"）
    while (decoded.size() > 1 && decoded.back() == '/') {
        if (decoded.size() == 3 && isAlpha(decoded[0]) && decoded[1] == ':') break;
        decoded.pop_back();
    }
    return decoded;
}

std::string parseOsc7WorkingDirectory(const std::string& payload) {
    return parseOsc7WorkingDirectory(payload, localHostName());
}

uint32_t VtermCore::bellCount() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->bellCount;
}

void VtermCore::setBellHandler(std::function<void()> handler) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->bellHandler = std::move(handler);
}

// OSC 52 写方向排空（UI 线程锁内取一条；与 feed 写队列同锁）
bool VtermCore::takeClipboardWrite(std::string& out) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->pendingClipboardWrites.empty()) return false;
    out = std::move(impl_->pendingClipboardWrites.front());
    impl_->pendingClipboardWrites.pop_front();
    return true;
}

bool VtermCore::bracketedPasteEnabled() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->bracketedPaste;
}

// 鼠标事件入口：锁内直调 libvterm，上报字节经 output 回调（currentReply）取走。
// 坐标 0 基直接透传：libvterm 鼠标输入就是 0 基（mouse.c:39 SGR 编码 `col + 1`、
// X10 编码 `col + 0x21`），而 CUP 那类「1 基」只存在于 VT 字节流解析侧，与本事无关。
void VtermCore::mouseMove(int row, int col, bool buttonDown, std::string* replyOut) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    // 越界贴边（拖出窗口/取整误差）：libvterm 除 X10 外不夹取，越界值会原样进 SGR，
    // 子进程拿到不存在的行列无从判断。
    row = std::clamp(row, 0, impl_->rows - 1);
    col = std::clamp(col, 0, impl_->cols - 1);
    // buttonDown 仅页面侧契约（指针是否按住）：拖动判定由 libvterm 自己的按钮位
    //（state->mouse_buttons，mouse.c:97-118）驱动，以 mouseButton 通知为准，不重复传。
    (void)buttonDown;
    impl_->currentReply = replyOut;
    vterm_mouse_move(impl_->vt, row, col, VTERM_MOD_NONE);
    vterm_screen_flush_damage(impl_->screen);  // 鼠标不改网格；与 feed 同序（幂等）
    impl_->flushDamageLocked();
    impl_->currentReply = nullptr;
}

void VtermCore::mouseButton(int row, int col, int button, bool pressed,
                            std::string* replyOut) {
    // 滚轮是瞬时事件：只报按下（xterm 同语义；libvterm 4/5 的 pressed=false 也会编码，
    // 会和 mac 桥/xterm 产生 `Mm` 双发差异）——抬轮直接忽略。
    if (button >= 4 && !pressed) return;
    // 契约按钮号 → libvterm（mouse.c:73-84 只认 1..8）：
    // 0/1/2 = 左/中/右 → 1/2/3；4/5 = 上/下滚原样（libvterm 4=上 5=下）
    int libButton = 0;
    switch (button) {
        case 0: libButton = 1; break;
        case 1: libButton = 2; break;
        case 2: libButton = 3; break;
        case 4: libButton = 4; break;
        case 5: libButton = 5; break;
        default: return;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->currentReply = replyOut;
    // 先落指针位置：按下/松开上报读的是 state->mouse_col/row（mouse.c:86），
    // 页面可能不先发 move 直发 click（首帧位置否则停在 0,0）。1003 下该 move
    // 自身会先报一条移动——指针实际确实动了，等于应用本来也会收到的那条。
    vterm_mouse_move(impl_->vt, std::clamp(row, 0, impl_->rows - 1),
                     std::clamp(col, 0, impl_->cols - 1), VTERM_MOD_NONE);
    vterm_mouse_button(impl_->vt, libButton, pressed, VTERM_MOD_NONE);
    vterm_screen_flush_damage(impl_->screen);
    impl_->flushDamageLocked();
    impl_->currentReply = nullptr;
}

bool VtermCore::mouseReporting() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->mouseModes != 0;
}

bool VtermCore::altscreen() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->altscreen;
}

bool VtermCore::focusReporting() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->focusMode;
}

int VtermCore::keyboardProtocolFlags() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return int(impl_->keyboardStack.back());
}

int VtermCore::cursorShape() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->cursorShapeValue;
}

bool VtermCore::syncedOutputActive() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->syncOutput;
}

} // namespace platform
