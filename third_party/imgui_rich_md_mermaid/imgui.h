// third_party/imgui_rich_md_mermaid/imgui.h
// Dear ImGui 兼容 shim（DevDesk need559）：mermaid_model.h 唯一 ImGui 依赖缝。
// 本头把 vendored mermaid 后端（mermaid_parse/layout/draw.cpp）需要的 ImGui 子集
// 重定义为「记录式」接口——Draw 阶段的 ImDrawList 调用落成 ImDrawCmd 命令流，
// 由宿主（src/module_markdown/md_mermaid_render.cpp）重放为 EUI-NEO DSL 元素；
// 不链接真 ImGui、不做任何像素输出。配色/字体/测宽全部由宿主注入（fail-fast：
// 测宽回调未注册即 abort，禁等宽近似兜底）。
// 线程契约：全部状态为 UI 线程单例（同 MdPreviewCodeCache 口径），后台线程禁用。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

using ImU32 = std::uint32_t;

struct ImVec2 {
    float x = 0.0f, y = 0.0f;
    ImVec2() = default;
    ImVec2(float _x, float _y) : x(_x), y(_y) {}
};

struct ImVec4 {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f;
    ImVec4() = default;
    ImVec4(float _x, float _y, float _z, float _w) : x(_x), y(_y), z(_z), w(_w) {}
};

// 仅作指针槽使用（Diagram::layoutFont / AddText 的 font 形参）：DevDesk 无多字体
// 概念，layout 缓存键用 fontSize 而非字体指针（vendor 原生 Cache 才键字体指针）。
struct ImFont {
    int placeholder_ = 0;
};

// 走 1.92.8+ 的 AddRect/AddPolyline 参数序（mermaid_draw.cpp 条件编译分支）
#define IMGUI_VERSION_NUM 19276

// ImU32 打包位序（RGBA，同真 ImGui 小端默认）
#define IM_COL32_R_SHIFT 0
#define IM_COL32_G_SHIFT 8
#define IM_COL32_B_SHIFT 16
#define IM_COL32_A_SHIFT 24

enum ImDrawFlags_ {
    ImDrawFlags_None = 0,
    ImDrawFlags_Closed = 1 << 3,
};

enum ImGuiCol_ {
    ImGuiCol_Text,
    ImGuiCol_TextDisabled,
    ImGuiCol_WindowBg,
    ImGuiCol_FrameBg,
    ImGuiCol_FrameBgHovered,
    ImGuiCol_COUNT
};

// 一条已记录的绘制命令。坐标 = 记录时 GetCursorScreenPos() 相对的图局部坐标
//（宿主记录会话恒以 (0,0) 起录）；col 为已解析 RGBA（ImU32 打包）。
struct ImDrawCmd {
    enum Kind {
        Line,          // a→b，thickness
        RectFilled,    // a=min b=max，rounding
        RectStroke,    // a=min b=max，rounding，thickness
        CircleFilled,  // a=center，r，segments
        CircleStroke,  // a=center，r，segments，thickness
        EllipseFilled, // a=center，b=半径(x,y)，rot，segments
        EllipseStroke, // a=center，b=半径(x,y)，rot，segments，thickness
        TriangleFilled,  // a b c
        TriangleStroke,  // a b c，thickness
        PolyFilled,    // pts（封闭）
        PolyStroke,    // pts（封闭描边），thickness
        PolylineOpen,  // pts（开放折线），thickness
        Text           // a=pos，text，fontSize，lineHeight
    } kind = Line;
    ImVec2 a, b, c;
    float rounding = 0.0f;
    float thickness = 1.0f;
    float rot = 0.0f;
    int segments = 0;
    ImU32 col = 0;
    std::vector<ImVec2> pts;
    float fontSize = 14.0f;
    float lineHeight = 20.0f;
    std::string text;
};

// 记录式 ImDrawList：所有 Add* 仅入命令流，零渲染副作用。
class ImDrawList {
public:
    void AddLine(const ImVec2& a, const ImVec2& b, ImU32 col, float thickness = 1.0f);
    // 1.92.8+ 参数序（rounding 后 thickness；旧序的 flags 形参不存在）
    void AddRect(const ImVec2& p0, const ImVec2& p1, ImU32 col, float rounding = 0.0f,
                 float thickness = 1.0f);
    void AddRectFilled(const ImVec2& p0, const ImVec2& p1, ImU32 col,
                       float rounding = 0.0f);
    void AddCircle(const ImVec2& center, float radius, ImU32 col, int segments = 0,
                   float thickness = 1.0f);
    void AddCircleFilled(const ImVec2& center, float radius, ImU32 col,
                         int segments = 0);
    void AddEllipse(const ImVec2& center, const ImVec2& radius, ImU32 col,
                    float rot = 0.0f, int segments = 0, float thickness = 1.0f);
    void AddEllipseFilled(const ImVec2& center, const ImVec2& radius, ImU32 col,
                          float rot = 0.0f, int segments = 0);
    void AddTriangle(const ImVec2& a, const ImVec2& b, const ImVec2& c, ImU32 col,
                     float thickness = 1.0f);
    void AddTriangleFilled(const ImVec2& a, const ImVec2& b, const ImVec2& c,
                           ImU32 col);
    // 同一个 filled 通道：宿主重放按点序三角剖分，凸凹语义差异由宿主兜住
    void AddConvexPolyFilled(const ImVec2* points, int count, ImU32 col);
    void AddConcavePolyFilled(const ImVec2* points, int count, ImU32 col);
    // 1.92.8+ 参数序（thickness 在 flags 前）
    void AddPolyline(const ImVec2* points, int count, ImU32 col, float thickness,
                     ImDrawFlags_ flags = ImDrawFlags_None);
    void AddText(const ImVec2& pos, ImU32 col, const char* text_begin,
                 const char* text_end = nullptr);
    // 5 参版（font 形参被忽略——单一字体度量，记录时取当前字号）
    void AddText(ImFont* font, float font_size, const ImVec2& pos, ImU32 col,
                 const char* text_begin, const char* text_end = nullptr);

    const std::vector<ImDrawCmd>& commands() const { return cmds_; }
    std::vector<ImDrawCmd> take() { return std::move(cmds_); }
    void clear() { cmds_.clear(); }
    size_t size() const { return cmds_.size(); }

private:
    std::vector<ImDrawCmd> cmds_;
};

namespace ImGui {

// ── 宿主注入面（UI 线程；全部在 parse/layout/draw 前设置） ──────────────────
struct ShimFont {
    float fontSize = 14.0f;   // CalcTextSize/AddText 用
    float lineHeight = 20.0f; // GetTextLineHeight / 多行文本步进
    std::string fontFamily;   // 测宽与渲染同族（空 = 默认 UI 字体）
};
void ShimSetFont(const ShimFont& font);
const ShimFont& ShimFontState();

// 真实文本测宽（EUI-NEO FreeType shaping，CJK 精确）。未注册即调用 → abort
//（fail-fast：等宽近似糊弄是禁项，见 need559 任务书）。
using ShimMeasureFn = float (*)(const char* begin, const char* end,
                                const ShimFont& font);
void ShimSetMeasure(ShimMeasureFn fn);

// ImGuiCol_* → 主题色（宿主从 core::theme tokens 注入；RGBA 0-1）
void ShimSetStyleColor(ImGuiCol_ idx, const ImVec4& color);

// 绘制会话：Begin 后 GetWindowDrawList 返回 recorder、GetCursorScreenPos 返回
// cursor（此后 Dummy 推进它——命令坐标恒为起录点相对）。
void ShimBeginDraw(ImDrawList* recorder, const ImVec2& cursor);
void ShimEndDraw();

// ── vendored 代码消费的 ImGui API 子集 ──────────────────────────────────────
ImFont* GetFont();
float GetFontSize();
float GetTextLineHeight();
ImVec2 CalcTextSize(const char* text_begin, const char* text_end = nullptr);
ImU32 GetColorU32(ImGuiCol_ idx, float alpha_mul = 1.0f);
ImVec4 GetStyleColorVec4(ImGuiCol_ idx);
ImU32 ColorConvertFloat4ToU32(const ImVec4& in);
ImVec4 ColorConvertU32ToFloat4(ImU32 in);
ImDrawList* GetWindowDrawList();
ImVec2 GetCursorScreenPos();
void Dummy(const ImVec2& size);  // 记录 no-op：块高由 DevDesk 几何表掌管
int GetFrameCount();

} // namespace ImGui

// vendor mermaid_model.h 声明、原定义在（未 vendor 的）rich_md_mermaid.cpp 的两个
// 共享函数——shim 侧接管：无 markdown 斜体上下文，Italic 恒空、按常规字体测量。
namespace RichMd::Mermaid {
struct ClassLine;
ImFont* ItalicFont();
ImVec2 ClassLineSize(const ClassLine& line);
} // namespace RichMd::Mermaid
