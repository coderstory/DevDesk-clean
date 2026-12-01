// third_party/imgui_rich_md_mermaid/imgui_shim.cpp
// Dear ImGui 兼容 shim 实现（imgui.h 契约）：命令记录 + 宿主注入状态。
// 纯 C++17、零 EUI-NEO 依赖（vendor 层纯净性）；真实测宽/配色由宿主注入。
#include "imgui.h"
#include "mermaid_model.h"

#include <cassert>
#include <cstring>

namespace ImGui {

namespace {

struct ShimState {
    ShimFont font;
    ShimMeasureFn measure = nullptr;          // 必注册（未注册即 abort，禁近似兜底）
    ImVec4 styleColors[ImGuiCol_COUNT] = {};
    ImDrawList* activeDrawList = nullptr;     // ShimBeginDraw/ShimEndDraw 之间有效
    ImVec2 cursor{0.0f, 0.0f};                // Dummy 推进；命令坐标相对起录点
    ImFont dummyFont;                         // GetFont 单例槽
};

ShimState& shim() {
    static ShimState state;
    return state;
}

} // namespace

void ShimSetFont(const ShimFont& font) { shim().font = font; }
const ShimFont& ShimFontState() { return shim().font; }

void ShimSetMeasure(ShimMeasureFn fn) { shim().measure = fn; }

void ShimSetStyleColor(ImGuiCol_ idx, const ImVec4& color) {
    if (idx >= 0 && idx < ImGuiCol_COUNT) shim().styleColors[idx] = color;
}

void ShimBeginDraw(ImDrawList* recorder, const ImVec2& cursor) {
    shim().activeDrawList = recorder;
    shim().cursor = cursor;
}

void ShimEndDraw() { shim().activeDrawList = nullptr; }

ImFont* GetFont() { return &shim().dummyFont; }
float GetFontSize() { return shim().font.fontSize; }
float GetTextLineHeight() { return shim().font.lineHeight; }

ImVec2 CalcTextSize(const char* text_begin, const char* text_end) {
    // 契约：单行高度 = lineHeight（与 GetTextLineHeight 同步）；多行 = 行数 × lineHeight
    //（vendor CenteredText 按两者做居中/步进，不同步会错位）。宽度走宿主真实测宽。
    if (text_begin == nullptr) return ImVec2(0.0f, 0.0f);
    const size_t len = text_end ? static_cast<size_t>(text_end - text_begin)
                                : std::strlen(text_begin);
    int lines = 1;
    float maxWidth = 0.0f;
    const char* lineStart = text_begin;
    const char* lineEnd = text_begin;
    while (true) {
        if (lineEnd == text_end || *lineEnd == '\0' || *lineEnd == '\n') {
            const float w =
                shim().measure ? shim().measure(lineStart, lineEnd, shim().font) : 0.0f;
            if (w > maxWidth) maxWidth = w;
            if (lineEnd == text_end || *lineEnd == '\0') break;
            ++lines;
            lineStart = lineEnd + 1;
        }
        ++lineEnd;
    }
    return ImVec2(maxWidth, static_cast<float>(lines) * shim().font.lineHeight);
}

ImU32 GetColorU32(ImGuiCol_ idx, float alpha_mul) {
    const ImVec4& c = shim().styleColors[idx];
    return ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, c.w * alpha_mul));
}

ImVec4 GetStyleColorVec4(ImGuiCol_ idx) { return shim().styleColors[idx]; }

ImU32 ColorConvertFloat4ToU32(const ImVec4& in) {
    const auto clamp01 = [](float v) {
        return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    };
    ImU32 out = 0;
    out |= static_cast<ImU32>(clamp01(in.x) * 255.0f + 0.5f) << IM_COL32_R_SHIFT;
    out |= static_cast<ImU32>(clamp01(in.y) * 255.0f + 0.5f) << IM_COL32_G_SHIFT;
    out |= static_cast<ImU32>(clamp01(in.z) * 255.0f + 0.5f) << IM_COL32_B_SHIFT;
    out |= static_cast<ImU32>(clamp01(in.w) * 255.0f + 0.5f) << IM_COL32_A_SHIFT;
    return out;
}

ImVec4 ColorConvertU32ToFloat4(ImU32 in) {
    const auto to01 = [](ImU32 v) { return static_cast<float>(v) / 255.0f; };
    return ImVec4(to01((in >> IM_COL32_R_SHIFT) & 0xFF),
                  to01((in >> IM_COL32_G_SHIFT) & 0xFF),
                  to01((in >> IM_COL32_B_SHIFT) & 0xFF),
                  to01((in >> IM_COL32_A_SHIFT) & 0xFF));
}

ImDrawList* GetWindowDrawList() {
    assert(shim().activeDrawList != nullptr && "ImGui::GetWindowDrawList outside ShimBeginDraw");
    return shim().activeDrawList;
}

ImVec2 GetCursorScreenPos() { return shim().cursor; }

void Dummy(const ImVec2& size) { shim().cursor.x += size.x; shim().cursor.y += size.y; }

int GetFrameCount() { return 0; }

} // namespace ImGui

// ── ImDrawList：记录式实现（imgui.h 契约） ──────────────────────────────────

void ImDrawList::AddLine(const ImVec2& a, const ImVec2& b, ImU32 col,
                         float thickness) {
    ImDrawCmd c;
    c.kind = ImDrawCmd::Line;
    c.a = a;
    c.b = b;
    c.col = col;
    c.thickness = thickness;
    cmds_.push_back(std::move(c));
}

void ImDrawList::AddRect(const ImVec2& p0, const ImVec2& p1, ImU32 col,
                         float rounding, float thickness) {
    ImDrawCmd c;
    c.kind = ImDrawCmd::RectStroke;
    c.a = p0;
    c.b = p1;
    c.col = col;
    c.rounding = rounding;
    c.thickness = thickness;
    cmds_.push_back(std::move(c));
}

void ImDrawList::AddRectFilled(const ImVec2& p0, const ImVec2& p1, ImU32 col,
                               float rounding) {
    ImDrawCmd c;
    c.kind = ImDrawCmd::RectFilled;
    c.a = p0;
    c.b = p1;
    c.col = col;
    c.rounding = rounding;
    cmds_.push_back(std::move(c));
}

void ImDrawList::AddCircle(const ImVec2& center, float radius, ImU32 col,
                           int segments, float thickness) {
    ImDrawCmd c;
    c.kind = ImDrawCmd::CircleStroke;
    c.a = center;
    c.b.x = radius;
    c.col = col;
    c.segments = segments;
    c.thickness = thickness;
    cmds_.push_back(std::move(c));
}

void ImDrawList::AddCircleFilled(const ImVec2& center, float radius, ImU32 col,
                                 int segments) {
    ImDrawCmd c;
    c.kind = ImDrawCmd::CircleFilled;
    c.a = center;
    c.b.x = radius;
    c.col = col;
    c.segments = segments;
    cmds_.push_back(std::move(c));
}

void ImDrawList::AddEllipse(const ImVec2& center, const ImVec2& radius, ImU32 col,
                            float rot, int segments, float thickness) {
    ImDrawCmd c;
    c.kind = ImDrawCmd::EllipseStroke;
    c.a = center;
    c.b = radius;
    c.col = col;
    c.rot = rot;
    c.segments = segments;
    c.thickness = thickness;
    cmds_.push_back(std::move(c));
}

void ImDrawList::AddEllipseFilled(const ImVec2& center, const ImVec2& radius,
                                  ImU32 col, float rot, int segments) {
    ImDrawCmd c;
    c.kind = ImDrawCmd::EllipseFilled;
    c.a = center;
    c.b = radius;
    c.col = col;
    c.rot = rot;
    c.segments = segments;
    cmds_.push_back(std::move(c));
}

void ImDrawList::AddTriangle(const ImVec2& a, const ImVec2& b, const ImVec2& c,
                             ImU32 col, float thickness) {
    ImDrawCmd cmd;
    cmd.kind = ImDrawCmd::TriangleStroke;
    cmd.a = a;
    cmd.b = b;
    cmd.c = c;
    cmd.col = col;
    cmd.thickness = thickness;
    cmds_.push_back(std::move(cmd));
}

void ImDrawList::AddTriangleFilled(const ImVec2& a, const ImVec2& b, const ImVec2& c,
                                   ImU32 col) {
    ImDrawCmd cmd;
    cmd.kind = ImDrawCmd::TriangleFilled;
    cmd.a = a;
    cmd.b = b;
    cmd.c = c;
    cmd.col = col;
    cmds_.push_back(std::move(cmd));
}

void ImDrawList::AddConvexPolyFilled(const ImVec2* points, int count, ImU32 col) {
    if (points == nullptr || count <= 0) return;
    ImDrawCmd c;
    c.kind = ImDrawCmd::PolyFilled;
    c.col = col;
    c.pts.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) c.pts.push_back(points[i]);
    cmds_.push_back(std::move(c));
}

void ImDrawList::AddConcavePolyFilled(const ImVec2* points, int count, ImU32 col) {
    // 凸/凹在重放侧同走填充多边形（EUI-NEO 三角剖分不区分凹凸），入命令流保语义
    AddConvexPolyFilled(points, count, col);
}

void ImDrawList::AddPolyline(const ImVec2* points, int count, ImU32 col,
                             float thickness, ImDrawFlags_ flags) {
    if (points == nullptr || count <= 0) return;
    ImDrawCmd c;
    c.kind = (flags & ImDrawFlags_Closed) ? ImDrawCmd::PolyStroke
                                          : ImDrawCmd::PolylineOpen;
    c.col = col;
    c.thickness = thickness;
    c.pts.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) c.pts.push_back(points[i]);
    cmds_.push_back(std::move(c));
}

void ImDrawList::AddText(const ImVec2& pos, ImU32 col, const char* text_begin,
                         const char* text_end) {
    if (text_begin == nullptr) return;
    const size_t len = text_end ? static_cast<size_t>(text_end - text_begin)
                                : std::strlen(text_begin);
    if (len == 0) return;
    ImDrawCmd c;
    c.kind = ImDrawCmd::Text;
    c.a = pos;
    c.col = col;
    c.text.assign(text_begin, len);
    c.fontSize = ImGui::ShimFontState().fontSize;
    c.lineHeight = ImGui::ShimFontState().lineHeight;
    cmds_.push_back(std::move(c));
}

void ImDrawList::AddText(ImFont* font, float font_size, const ImVec2& pos, ImU32 col,
                         const char* text_begin, const char* text_end) {
    // font 形参仅承接签名（vendor 斜体路径）；度量按记录时当前字体，见 imgui.h
    (void)font;
    (void)font_size;
    AddText(pos, col, text_begin, text_end);
}

namespace RichMd::Mermaid {

// 原实现取 markdown 上下文的斜体字体（rich_md_mermaid.cpp，未 vendor）。
// DevDesk 集成无斜体槽：恒 nullptr（AddText 的 font 形参本就被 shim 忽略）。
ImFont* ItalicFont() { return nullptr; }

ImVec2 ClassLineSize(const ClassLine& line) {
    return ImGui::CalcTextSize(line.text.c_str());
}

} // namespace RichMd::Mermaid
