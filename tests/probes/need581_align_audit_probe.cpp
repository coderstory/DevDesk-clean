// need581_align_audit_probe.cpp — need#581 全 UI 对齐审计（真窗口 + 盒/墨迹双通道）
//
// 交付物：逐页「行级组合元素」垂直中心偏差清单（机器可读 align-data.txt + 每页 PNG），
// 供 docs/research/2026-12-02-ui-alignment-audit.md 逐条对源码锚点归类。本探针只测量
// 不判红（审计仪，非门禁）：偏差条数不进退出码；窗口/捕获等基建失败才非零退出。
//
// 测量口径（与静态 grep 的本质差异——量的是用户看到的）：
//   盒中心   = element.frame.y + height/2（布局盒几何中心，逻辑 px，帧外快照）
//   墨迹中心 = readFrame 像素里元素框内「非底色」行带的垂直中心（字形/控件实墨）
// 双通道缺一不可：盒等高但 verticalAlign 口径打架、FA 字形 metrics 基线偏移，盒中心
// 恒 0 差、只有墨迹通道量得出；反之墨迹对齐但盒歪（视觉不可见）不误报。
//
// 配对规则：同父容器直接子元素两两配对，要求
//   y 带重叠 >= 55%·min(h)（同一行）且 x 重叠 <= 45%·min(w)（非 z 叠放）。
// 参与配对元素＝叶子原子（Text/Image/Svg/有墨或细条 Rect）+ 小型组合控件
// （有子元素且 h<=88、w<=380：switch/胶囊/按钮/内联两行块）；更大容器不直接参与
// （其内部行由下一层父子关系覆盖）。文本取首行带中心为主（伴件常对首行），
// 多行文本另记整体墨迹中心——两个数都落盘，口径分歧场景归类时人工裁定。
//
// 墨迹基线 = 元素框内缩 3px 一圈的中位数色（抗字形压边与 1px 边框）；墨迹像素
// = RGB L1 距离 > 32；行带 = 连续墨行（行内墨 >= max(2px, 宽/60)），空档 >= 4 行
// 分带。墨迹显著性 = 总墨 >= max(24px, 面积 2.5%)，不足视为噪声/隐形不参与
// （v1 实证：1px 竖线污染能把空区域测成「墨迹」）。可见性 = 祖先 opacity 连乘
// >= 0.05（v1 实证：关闭态弹窗子元素各自 opacity 1、父级 0，不连乘会把隐形
// 弹窗行当可见行测出 15px 幻影偏差）。渐变底元素跳过墨迹（基线采样失真）。
//
// 视口外（滚动下方被裁剪、无墨）配对只做盒级比较并标 noin=1（视觉未验），
// 每页限量 --max-noin（缺省 40）防爆量。
//
// 数据行格式（| 分隔，元素描述内部用 ; 分隔）：
//   DEV|page=<slug>|parent=<id>|A=<id>;k=<T*I>;fs=<字号>;box=<x,y,w,h>;vc=<首行墨心>;
//       vco=<整体墨心>;bands=<带数>;ink=<0/1>|B=<同>|boxDiff=<d>|vcDiff=<d>|
//       vcOverallDiff=<d>|noin=<0/1>|hint=<tag+tag>
//   hint tag：icon-mix（含 FA 图标）/ same-size-text（同字号双文本）/ control（含
//   组合控件）/ multi（含多行文本）/ glyph（盒齐墨歪）/ box（盒就歪）/ noin
//
// 运行：cd build/tests && ./need581_align_audit_probe --out <目录> [--size WxH]
//       [--threshold 2.0] [--max-noin 40] [--only <slug>]
// 默认全 11 页 + settings 5 个 tab；MCP 页依赖 devdesk_module_mcp 链接
// （tests/CMakeLists.txt mcp 白名单分支）。
#include "probes/probe_harness.h"

#include <eui/detail/dsl_app_impl.h>  // app::requestShow/requestUpdate 内联实现
#include "app_registry.h"             // kModuleRegistry（11 行真模块 + 工厂）
#include "test_support.h"             // MdHeadlessEnv / ScopedAppRouter

#include "core/module_interface.h"
#include "core/router.h"
#include "module_settings/settings_ui_logic.h"  // kSettingTabCount（分 tab 审计）

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// app:: 层桩（同 schedule_ui_probe / mcp_card_343_probe：本探针逐模块直 compose，
// app::compose 不参与；dsl_app_impl.h 引用 dslAppConfig 必须就地给）
namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const DslAppConfig config =
        DslAppConfig{}.title("devdesk_need581_align_audit_probe");
    return config;
}
void compose(eui::Ui&, const eui::Screen&) {}
// 链接桩：settings 滑杆写 fluid 浓度的桥符号（声明 app_sidebar.h:72，定义在
// app_fluid.cpp——默认探针链接集不含该 TU，need#578 在飞引入 settings_module.cpp
// 的调用后默认分支全体探针缺此符号）。本探针不测浓度写链路，no-op 满足链接；
// 该符号的正规接线（桥源进默认分支或设置侧改路由）归 need#578 收口。
void setFluidBackgroundIntensity(int percent) { (void)percent; }
}  // namespace app

namespace {

// 输出文件名 slug（下标与 kModuleRegistry 表序一一对应；static_assert 钉长度）
constexpr const char* kSlugs[] = {
    "home",     "markdown", "git",           "todo",     "schedule",
    "claude_proxy", "wallpaper", "mcp",
    "terminal", "settings", "about",
};
static_assert(sizeof(kSlugs) / sizeof(kSlugs[0]) ==
                  sizeof(::app::registry::kModuleRegistry) /
                      sizeof(::app::registry::kModuleRegistry[0]),
              "kSlugs 与 kModuleRegistry 行数不一致（表序漂移）");

// ---------- 元素快照（值拷贝：Element* 跨 compose 失效，全量落值再分析） ----------

struct Snap {
    std::string id;
    std::string parentId;
    core::dsl::ElementKind kind = core::dsl::ElementKind::Stack;
    bool isIcon = false;      // fontFamily == "Icon"（FA 字形）
    bool isText = false;      // Text 叶子（含图标字形）
    bool emptyText = false;   // 空串文本（无字形，不参与）
    bool hasChildren = false;
    bool gradientBg = false;  // 渐变底：墨迹基线采样失真，跳过墨迹
    float fontSize = 0.0f;
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
    float boxCenter = 0.0f;
    float opacity = 1.0f;     // 累积有效不透明度（沿祖先连乘——关闭态弹窗父级
                               // opacity 0、子元素各自 1，不连乘会把隐形弹窗当可见）
};

void walkSnap(const core::dsl::Element* e, const std::string& parentId,
              float inheritedOpacity, std::vector<Snap>& out) {
    if (e == nullptr) return;
    Snap s;
    s.id = e->id;
    s.parentId = parentId;
    s.kind = e->kind;
    s.isIcon = e->fontFamily == "Icon";
    s.isText = e->kind == core::dsl::ElementKind::Text;
    s.emptyText = s.isText && e->text.empty();
    s.hasChildren = !e->children.empty();
    s.gradientBg = e->gradient.enabled;
    s.fontSize = e->fontSize;
    s.x = e->frame.x;
    s.y = e->frame.y;
    s.w = e->frame.width;
    s.h = e->frame.height;
    s.boxCenter = s.y + s.h * 0.5f;
    s.opacity = inheritedOpacity * e->opacity;
    out.push_back(std::move(s));
    for (const auto& c : e->children) {
        walkSnap(c.get(), e->id, s.opacity, out);
    }
}

// ---------- 墨迹测量（readFrame 的 top-down RGBA，第 0 行 = 图顶） ----------

struct Ink {
    bool ok = false;           // 墨迹可测（框内可见内容与底色可区分）
    float overall = 0.0f;      // 整体墨迹中心（逻辑 y）
    std::vector<float> bands;  // 行带中心（逻辑 y，自上而下）
};

int medianOf(std::vector<int>& v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

Ink measureInk(const Snap& s, const std::vector<unsigned char>& rgba,
               int pw, int ph, float pxScale) {
    Ink ink;
    if (s.gradientBg) return ink;
    if (rgba.empty() || pw <= 0 || ph <= 0 || pxScale <= 0.0f) return ink;
    int x0 = static_cast<int>(std::lround(static_cast<double>(s.x) * pxScale));
    int y0 = static_cast<int>(std::lround(static_cast<double>(s.y) * pxScale));
    int x1 = static_cast<int>(
        std::lround(static_cast<double>(s.x + s.w) * pxScale));
    int y1 = static_cast<int>(
        std::lround(static_cast<double>(s.y + s.h) * pxScale));
    x0 = std::max(0, x0);
    y0 = std::max(0, y0);
    x1 = std::min(pw, x1);
    y1 = std::min(ph, y1);
    if (x1 - x0 < 3 || y1 - y0 < 3) return ink;
    // 环基线：框内缩 3px 一圈的中位数色（抗字形压边与 1px 边框，单点采样实测会假红）
    std::vector<int> rs, gs, bs;
    auto push = [&](int xx, int yy) {
        const std::size_t at =
            (static_cast<std::size_t>(yy) * pw + xx) * 4u;
        rs.push_back(rgba[at]);
        gs.push_back(rgba[at + 1]);
        bs.push_back(rgba[at + 2]);
    };
    for (int xx = x0 + 3; xx <= x1 - 4; ++xx) {
        push(xx, y0 + 3);
        push(xx, y1 - 4);
    }
    for (int yy = y0 + 5; yy <= y1 - 6; ++yy) {
        push(x0 + 3, yy);
        push(x1 - 4, yy);
    }
    if (rs.size() < 8) return ink;
    const int br = medianOf(rs);
    const int bg = medianOf(gs);
    const int bb = medianOf(bs);
    const int rows = y1 - y0;
    const int cols = x1 - x0;
    std::vector<int> rowInk(static_cast<std::size_t>(rows), 0);
    std::vector<int> colInk(static_cast<std::size_t>(cols), 0);
    int firstRow = -1;
    int lastRow = -1;
    long totalInk = 0;
    for (int ry = 0; ry < rows; ++ry) {
        const unsigned char* line = rgba.data() +
            (static_cast<std::size_t>(y0 + ry) * pw + x0) * 4u;
        int cnt = 0;
        for (int xx = 0; xx < cols; ++xx) {
            const int r = line[xx * 4];
            const int g = line[xx * 4 + 1];
            const int b = line[xx * 4 + 2];
            if (std::abs(r - br) + std::abs(g - bg) + std::abs(b - bb) > 32) {
                ++cnt;
                ++colInk[static_cast<std::size_t>(xx)];
            }
        }
        rowInk[static_cast<std::size_t>(ry)] = cnt;
        totalInk += cnt;
        if (cnt > 0) {
            if (firstRow < 0) firstRow = ry;
            lastRow = ry;
        }
    }
    // 行带阈值按「墨迹列跨度」而非盒宽取（v4 实证：1072px 宽盒内 ~100px 短文本
    // 被盒宽/60=24 的行阈值切碎成 2 带，首带中心假偏 2.6px）。先找列跨度再回填
    // 行阈值，字形行（列跨度内 ~30% 墨）与 1px 竖线污染（跨度外全空）都能区分
    int inkColStart = -1;
    int inkColEnd = -1;
    for (int cx = 0; cx < cols; ++cx) {
        if (colInk[static_cast<std::size_t>(cx)] >= 2) {
            if (inkColStart < 0) inkColStart = cx;
            inkColEnd = cx;
        }
    }
    const int inkCols = inkColEnd - inkColStart + 1;
    const int rowThresh = std::max(2, inkCols / 60);
    if (rowThresh > 2) {
        firstRow = -1;
        lastRow = -1;
        for (int ry = 0; ry < rows; ++ry) {
            if (rowInk[static_cast<std::size_t>(ry)] >= rowThresh) {
                if (firstRow < 0) firstRow = ry;
                lastRow = ry;
            }
        }
    }
    // 墨迹显著性：峰值行墨 < 5px 或总墨 < 24px 视为噪声/隐形（v1 实证 1px 竖线
    // 污染；v3 实证按盒面积 2.5% 门槛会误杀宽盒短文本——行宽 1400px 的状态行
    // 只有百余墨点）。峰值行判据区分两者：字形行有 >=5px 墨，1px 竖线污染
    // 每行恒 1px；阈值行缺失（firstRow<0）同样判不可测
    int peakRow = 0;
    for (int ry = 0; ry < rows; ++ry) {
        peakRow = std::max(peakRow, rowInk[static_cast<std::size_t>(ry)]);
    }
    if (peakRow < 5 || totalInk < 24 || firstRow < 0) return ink;
    ink.ok = true;
    const float inv = 1.0f / pxScale;
    const auto rowToLogical = [&](int row) {
        return static_cast<float>(y0 + row) * inv;
    };
    ink.overall =
        (rowToLogical(firstRow) + rowToLogical(lastRow + 1)) * 0.5f;
    // 行带：连续墨行（行墨 >= rowThresh），空档 >= 4 行分带，带高 >= 3 行
    //（带高 >=3 过滤 1-2px 边缘伪墨：v5 实证——元素盒 y 与父级实底 rect 上缘
    // 重合时，按钮上缘 AA 线落进元素盒首行，把整体墨心拉偏 4.4px 的幻影偏差）
    std::vector<std::pair<int, int>> spans;
    int runStart = -1;
    int lastInk = -1;
    int gap = 0;
    for (int ry = 0; ry < rows; ++ry) {
        if (rowInk[static_cast<std::size_t>(ry)] >= rowThresh) {
            if (runStart < 0) runStart = ry;
            lastInk = ry;
            gap = 0;
        } else if (runStart >= 0) {
            if (++gap >= 4) {
                spans.emplace_back(runStart, lastInk);
                runStart = -1;
                lastInk = -1;
                gap = 0;
            }
        }
    }
    if (runStart >= 0) spans.emplace_back(runStart, lastInk);
    // 整体墨心改由有效行带并集决定（非 any-ink 行）：单行/双行边缘伪墨不再
    // 拉偏 extent；无有效带 = 不可测
    int bandMin = -1;
    int bandMax = -1;
    for (const auto& sp : spans) {
        if (sp.second - sp.first + 1 < 3) continue;  // 1-2 行噪声带丢弃
        ink.bands.push_back(
            (rowToLogical(sp.first) + rowToLogical(sp.second + 1)) * 0.5f);
        if (bandMin < 0) bandMin = sp.first;
        bandMax = sp.second;
    }
    if (ink.bands.empty()) {
        ink.ok = false;
        return ink;
    }
    ink.overall =
        (rowToLogical(bandMin) + rowToLogical(bandMax + 1)) * 0.5f;
    return ink;
}

// ---------- 视觉中心（有值 = 可进入配对比较） ----------

struct Visual {
    bool valid = false;
    float first = 0.0f;     // 首行带中心（文本）/整体墨迹中心（图标、控件）
    float overall = 0.0f;   // 整体墨迹中心（多行口径分歧场景第二个数）
    int bands = 1;
    bool inkBased = false;  // false = 无墨退盒级（视口外/被裁剪/细条，视觉未验）
};

// 细条/小点叶子（分隔线/色块/状态点，min 边 < 10px）：框太小环采样退化测不了
// 墨迹，盒中心即视觉中心（实心圆点/分隔线填充整盒）；透明 hit 层不会做这么小
bool thinLeaf(const Snap& s) {
    return !s.hasChildren && (s.w < 10.0f || s.h < 10.0f);
}

Visual visualCenter(const Snap& s, const Ink& ink) {
    Visual v;
    if (!s.hasChildren) {
        if (s.isText || s.kind == core::dsl::ElementKind::Image ||
            s.kind == core::dsl::ElementKind::Svg) {
            if (ink.ok) {
                v.valid = true;
                v.inkBased = true;
                v.first = s.isText ? ink.bands.front() : ink.overall;
                v.overall = ink.overall;
                v.bands = static_cast<int>(ink.bands.size());
            } else if (s.isText) {
                // 文本无墨（视口外/同色不可见）：盒级兜底，标视觉未验
                v.valid = true;
                v.inkBased = false;
                v.first = s.boxCenter;
                v.overall = s.boxCenter;
            }
            // Image/Svg 无墨（透明图/视口外）不参与
            return v;
        }
        // Rect/Polygon/Stack 叶子：有墨才有视觉（实心色块）；细条退盒级；
        // 其余无墨 = 透明 hit 层，不参与
        if (ink.ok) {
            v.valid = true;
            v.inkBased = true;
            v.first = ink.overall;
            v.overall = ink.overall;
            v.bands = static_cast<int>(ink.bands.size());
        } else if (thinLeaf(s)) {
            v.valid = true;
            v.inkBased = false;
            v.first = s.boxCenter;
            v.overall = s.boxCenter;
        }
        return v;
    }
    // 组合控件：量的是用户看到的（胶囊文本/开关滑块/内联行联合墨迹）
    if (ink.ok) {
        v.valid = true;
        v.inkBased = true;
        v.first = ink.bands.empty() ? ink.overall : ink.bands.front();
        v.overall = ink.overall;
        v.bands = static_cast<int>(ink.bands.size());
    }
    return v;
}

// ---------- 配对资格 ----------

bool pairable(const Snap& s) {
    if (s.opacity < 0.05f) return false;
    if (s.w < 1.0f || s.h < 1.0f) return false;
    if (s.emptyText) return false;
    if (s.hasChildren) {
        // 小型组合控件（switch/胶囊/按钮/内联两行块）；更大容器交由其子层覆盖
        return s.h <= 88.0f && s.w <= 380.0f;
    }
    return true;  // 各类叶子都参与；无墨 Rect/Stack 在视觉中心阶段被剔除
}

char kindChar(core::dsl::ElementKind k) {
    switch (k) {
        case core::dsl::ElementKind::Row: return 'W';
        case core::dsl::ElementKind::Column: return 'C';
        case core::dsl::ElementKind::Stack: return 'S';
        case core::dsl::ElementKind::Flow: return 'F';
        case core::dsl::ElementKind::Rect: return 'R';
        case core::dsl::ElementKind::Polygon: return 'P';
        case core::dsl::ElementKind::Text: return 'T';
        case core::dsl::ElementKind::Image: return 'M';
        case core::dsl::ElementKind::Svg: return 'V';
        case core::dsl::ElementKind::Shadertoy: return 'D';
    }
    return '?';
}

std::string describe(const Snap& s, const Visual& v) {
    std::string d = s.id;
    d += ";k=";
    d += kindChar(s.kind);
    if (s.isIcon) d += "*";
    d += ";fs=";
    d += std::to_string(static_cast<int>(s.fontSize));
    d += ";box=";
    d += std::to_string(static_cast<int>(s.x)) + "," +
         std::to_string(static_cast<int>(s.y)) + "," +
         std::to_string(static_cast<int>(s.w)) + "," +
         std::to_string(static_cast<int>(s.h));
    d += ";vc=";
    d += v.valid ? std::to_string(v.first) : std::string("-");
    d += ";vco=";
    d += v.valid ? std::to_string(v.overall) : std::string("-");
    d += ";bands=";
    d += std::to_string(v.bands);
    d += ";ink=";
    d += v.inkBased ? "1" : "0";
    return d;
}

std::string buildHint(const Snap& a, const Snap& b, const Visual& va,
                      const Visual& vb, float boxDiff, float vcDiff,
                      bool noin) {
    std::string h;
    auto add = [&](const char* tag) {
        if (!h.empty()) h += "+";
        h += tag;
    };
    if (a.isIcon || b.isIcon) add("icon-mix");
    if (a.isText && b.isText && !a.isIcon && !b.isIcon &&
        std::abs(a.fontSize - b.fontSize) <= 0.5f) {
        add("same-size-text");
    }
    if (a.hasChildren || b.hasChildren) add("control");
    if (va.bands > 1 || vb.bands > 1) add("multi");
    if (noin) {
        add("noin");
    } else if (boxDiff <= 2.0f && vcDiff > 2.0f) {
        add("glyph");  // 盒齐墨歪：FA 字形 metrics / verticalAlign 口径
    } else if (boxDiff > 2.0f) {
        add("box");
    }
    return h;
}

struct PageResult {
    int elements = 0;
    int pairs = 0;
    int emitted = 0;
    int noink = 0;
};

PageResult auditPage(const std::string& slug, eui::Ui* ui,
                     const std::vector<unsigned char>& rgba, int pw, int ph,
                     float pxScale, float threshold, int maxNoink,
                     std::ostream& dataOut) {
    PageResult r;
    std::vector<Snap> snaps;
    if (ui != nullptr) {
        for (const auto& root : ui->roots()) {
            walkSnap(root.get(), std::string(), 1.0f, snaps);
        }
    }
    r.elements = static_cast<int>(snaps.size());
    // 墨迹按需缓存（同页内 id 唯一）
    std::map<std::string, Ink> inks;
    auto inkOf = [&](const Snap& s) -> const Ink& {
        auto it = inks.find(s.id);
        if (it != inks.end()) return it->second;
        return inks.emplace(s.id, measureInk(s, rgba, pw, ph, pxScale))
            .first->second;
    };
    // 按父分组配对
    std::map<std::string, std::vector<const Snap*>> byParent;
    for (const Snap& s : snaps) {
        if (pairable(s)) byParent[s.parentId].push_back(&s);
    }
    int noinkEmitted = 0;
    for (const auto& [parentId, kids] : byParent) {
        if (kids.size() < 2) continue;
        for (std::size_t i = 0; i < kids.size(); ++i) {
            for (std::size_t j = i + 1; j < kids.size(); ++j) {
                const Snap& a = *kids[i];
                const Snap& b = *kids[j];
                // 同一行：y 带重叠 >= 55%·min(h)
                const float yOv = std::max(
                    0.0f, std::min(a.y + a.h, b.y + b.h) - std::max(a.y, b.y));
                if (yOv < 0.55f * std::min(a.h, b.h)) continue;
                // 非 z 叠放：x 重叠 <= 45%·min(w)
                const float xOv =
                    std::max(0.0f, std::min(a.x + a.w, b.x + b.w) -
                                       std::max(a.x, b.x));
                if (xOv > 0.45f * std::min(a.w, b.w)) continue;
                ++r.pairs;
                const Visual va = visualCenter(a, inkOf(a));
                const Visual vb = visualCenter(b, inkOf(b));
                if (!va.valid || !vb.valid) continue;
                const float boxDiff = std::abs(a.boxCenter - b.boxCenter);
                const float vcDiff = std::abs(va.first - vb.first);
                const float vcOverallDiff =
                    std::abs(va.overall - vb.overall);
                const bool noin = !(va.inkBased && vb.inkBased);
                bool emit = false;
                if (!noin) {
                    emit = vcDiff > threshold || vcOverallDiff > threshold;
                } else if (boxDiff > threshold && noinkEmitted < maxNoink) {
                    emit = true;  // 盒级未验对（视口外），限量防爆量
                }
                if (!emit) continue;
                if (noin) ++noinkEmitted;
                ++r.emitted;
                if (noin) ++r.noink;
                dataOut << "DEV|page=" << slug << "|parent=" << parentId
                        << "|A=" << describe(a, va) << "|B=" << describe(b, vb)
                        << "|boxDiff=" << boxDiff << "|vcDiff=" << vcDiff
                        << "|vcOverallDiff=" << vcOverallDiff
                        << "|noin=" << (noin ? 1 : 0) << "|hint="
                        << buildHint(a, b, va, vb, boxDiff, vcDiff, noin)
                        << "\n";
            }
        }
    }
    dataOut << "PAGE|slug=" << slug << "|elements=" << r.elements
            << "|pairs=" << r.pairs << "|emitted=" << r.emitted
            << "|noink=" << r.noink << "\n";
    dataOut.flush();
    return r;
}

}  // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    std::string outDir = "need581-align";
    float threshold = 2.0f;
    int maxNoink = 40;
    std::string only;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--out" && i + 1 < argc) {
            outDir = argv[++i];
        } else if (arg == "--threshold" && i + 1 < argc) {
            threshold = std::stof(argv[++i]);
        } else if (arg == "--max-noin" && i + 1 < argc) {
            maxNoink = std::atoi(argv[++i]);
        } else if (arg == "--only" && i + 1 < argc) {
            only = argv[++i];
        }
    }

    if (!probe::initializeWindowBackend()) return 1;
    auto window =
        probe::makeWindow("need581_align_audit", args.windowW, args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        return 2;
    }

    // 数据隔离（探针空状态，不触真实用户数据）：空笔记目录 + 空库 + 关 git 自动提交
    test_support::MdHeadlessEnv mdEnv("need581_", "align", "align.db");

    // 11 行真模块：实例来自 kModuleRegistry 表内工厂（mcp 页靠 CMake mcp 白名单
    // 链接 devdesk_module_mcp；空工厂行照 uat62 保位跳过）
    ::core::Router router;
    std::vector<std::unique_ptr<::core::Module>> mods;
    for (const auto& e : ::app::registry::kModuleRegistry) {
        std::unique_ptr<::core::Module> m(e.factory());
        if (m != nullptr) router.registerModule(m.get());
        mods.push_back(std::move(m));
    }
    test_support::ScopedAppRouter scopedRouter(&router);
    router.startAll();

    core::dsl::Runtime runtime;
    runtime.initialize(window);
    app::requestUpdate();
    app::requestShow();

    int exitCode = 0;
    int totalEmitted = 0;
    {
        // FrameCapture 作用域：渲染后端须先于 destroyWindow 销毁（析构序契约）
        probe::FrameCapture capture(window);
        if (!capture.ok()) {
            std::cerr << "need581_align_audit: FrameCapture 建失败: "
                      << capture.error() << "\n";
            exitCode = 3;
        } else {
            std::error_code ec;
            std::filesystem::create_directories(outDir, ec);
            if (ec) {
                std::cerr << "need581_align_audit: 建输出目录失败 " << outDir
                          << ": " << ec.message() << "\n";
                exitCode = 4;
            } else {
                std::ofstream dataOut(outDir + "/align-data.txt",
                                      std::ios::binary | std::ios::trunc);
                dataOut << "# need581 align audit|size=" << args.windowW << "x"
                        << args.windowH << "|threshold=" << threshold
                        << "|scale=" << capture.scale() << "\n";
                const float w = static_cast<float>(args.windowW);
                const float h = static_cast<float>(args.windowH);
                const float pxScale = capture.scale();
                const int kSettleMin = 24;
                const int kSettleMax = 240;
                const int kCaptureRenderPasses = 17;  // retained 层稳帧门槛（bug185）

                // 稳帧 compose：最少 24 帧 + 追到动画归零（封顶 240 帧 = 4s 虚拟时）
                auto settleCompose = [&](const std::string& pageKey,
                                         ::core::Module* mod) -> eui::Ui* {
                    eui::Ui* ui = nullptr;
                    for (int f = 0; f < kSettleMax; ++f) {
                        probe::composeModuleFrame(
                            runtime, window, pageKey, w, h,
                            [&](eui::Ui& u, const eui::Screen& screen) {
                                ui = &u;
                                mod->compose(u, screen);
                            });
                        if (f + 1 >= kSettleMin && !runtime.isAnimating()) {
                            break;
                        }
                    }
                    return ui;
                };
                auto captureAndAudit = [&](const std::string& slug,
                                           eui::Ui* ui) {
                    std::vector<unsigned char> rgba;
                    int pw = 0;
                    int ph = 0;
                    if (!capture.readFrame(runtime, rgba, pw, ph,
                                            kCaptureRenderPasses)) {
                        std::cerr << "need581_align_audit: " << slug
                                  << " readFrame 失败\n";
                        return;
                    }
                    const std::string png = outDir + "/" + slug + ".png";
                    if (!probe::writeRgbaToPng(png, rgba.data(), pw, ph)) {
                        std::cerr << "need581_align_audit: " << slug
                                  << " PNG 落盘失败（数据行继续）\n";
                    }
                    const PageResult pr =
                        auditPage(slug, ui, rgba, pw, ph, pxScale, threshold,
                                  maxNoink, dataOut);
                    totalEmitted += pr.emitted;
                    std::cout << "PAGE " << slug << " elems=" << pr.elements
                              << " pairs=" << pr.pairs
                              << " emitted=" << pr.emitted
                              << " noink=" << pr.noink << "\n";
                };

                // 主循环：全 11 页逐页审计
                for (std::size_t i = 0;
                     i < std::size(::app::registry::kModuleRegistry); ++i) {
                    if (mods[i] == nullptr) continue;
                    const std::string slug = kSlugs[i];
                    if (!only.empty() && only != slug) continue;
                    eui::Ui* ui =
                        settleCompose("n581_" + slug, mods[i].get());
                    captureAndAudit(slug, ui);
                }

                // settings 分 tab（B6/F-69-4 同款）：真命中点击切换后逐 tab 审计
                const bool wantTabs =
                    only.empty() || only == "settings" ||
                    only.rfind("settings-tab", 0) == 0;
                if (wantTabs) {
                    std::size_t settingsIdx =
                        std::size(::app::registry::kModuleRegistry);
                    for (std::size_t i = 0;
                         i < std::size(::app::registry::kModuleRegistry);
                         ++i) {
                        if (std::string(kSlugs[i]) == "settings") settingsIdx = i;
                    }
                    if (settingsIdx <
                            std::size(::app::registry::kModuleRegistry) &&
                        mods[settingsIdx] != nullptr) {
                        ::core::Module* mod = mods[settingsIdx].get();
                        for (int tab = 0;
                             tab < module::settings::kSettingTabCount; ++tab) {
                            const std::string slug =
                                "settings-tab" + std::to_string(tab);
                            if (!only.empty() && only != slug) continue;
                            eui::Ui* ui =
                                settleCompose("n581_settings", mod);
                            const core::dsl::Element* hit =
                                ui != nullptr
                                    ? ui->find("settings.tabs." +
                                               std::to_string(tab) + ".hit")
                                    : nullptr;
                            if (hit == nullptr) {
                                std::cerr << "need581_align_audit: "
                                             "settings.tabs."
                                          << tab
                                          << ".hit 缺失（tab 栏结构变化？）\n";
                                continue;
                            }
                            probe::click(window, runtime,
                                         hit->frame.x +
                                             hit->frame.width * 0.5f,
                                         hit->frame.y +
                                             hit->frame.height * 0.5f);
                            eui::Ui* uiAfter =
                                settleCompose("n581_settings", mod);
                            captureAndAudit(slug, uiAfter);
                        }
                    }
                }
            }
        }
    }  // FrameCapture 作用域结束（渲染后端先于窗口销毁）

    router.stopAll();
    runtime.shutdown(false);
    core::releaseInputQueue(window);
    core::window::destroyWindow(window);
    probe::terminateWindowBackend();

    if (exitCode != 0) {
        std::cerr << "need581_align_audit: FAIL（基建失败）\n";
        return exitCode;
    }
    std::cout << "need581_align_audit: PASS（审计仪不判红；共记录 " << totalEmitted
              << " 条 >" << threshold << "px 偏差行，数据见 " << outDir
              << "/align-data.txt）\n";
    return 0;
}
