#pragma once

#include "core/render/render_types.h"
#include "core/render/text_types.h"

#include <memory>
#include <cstdint>
#include <string>
#include <vector>

namespace core {

class TextPrimitive {
public:
    struct Glyph {
        float advance = 0.0f;
        float xOffset = 0.0f;
        float yOffset = 0.0f;
        float width = 0.0f;
        float height = 0.0f;
        float u0 = 0.0f;
        float v0 = 0.0f;
        float u1 = 0.0f;
        float v1 = 0.0f;
        bool colored = false;
    };

    struct ShapedGlyph {
        std::uint64_t key = 0;
        unsigned int codepoint = 0;
        int byteStart = 0;
        int byteEnd = 0;
        float advance = 0.0f;
        float xOffset = 0.0f;
        float yOffset = 0.0f;
    };

    struct TextMetrics {
        float width = 0.0f;
        std::vector<int> byteIndices;
        std::vector<float> caretX;
    };

    // 字体行度量（主 face 像素档；等宽终端 cell 行高等场景用）。
    struct FontLineMetrics {
        float ascent = 0.0f;
        float descent = 0.0f; // ≤0（基线向下为负，natural line height = ascent - descent + lineGap）
        float lineGap = 0.0f;
    };

    TextPrimitive();
    TextPrimitive(float x, float y);
    ~TextPrimitive();

    TextPrimitive(const TextPrimitive&) = delete;
    TextPrimitive& operator=(const TextPrimitive&) = delete;
    TextPrimitive(TextPrimitive&&) noexcept;
    TextPrimitive& operator=(TextPrimitive&&) noexcept;

    bool initialize();
    void destroy();

    void setPosition(float x, float y);
    void setText(const std::string& text);
    void setFontFamily(const std::string& fontFamily);
    void setFontSize(float fontSize);
    void setFontWeight(int fontWeight);
    void setColor(const Color& color);
    void setMaxWidth(float maxWidth);
    void setWrap(bool wrap);
    /// 单行溢出行为。Ellipsis 只在 wrap == false 且 maxWidth > 0 时生效。
    void setOverflow(TextOverflow overflow);
    /// 多行上限（0 = 不限）：仅 wrap == true 时生效；超出部分整行丢弃，不画省略号。
    void setMaxLines(int maxLines);
    void setHorizontalAlign(HorizontalAlign align);
    void setVerticalAlign(VerticalAlign align);
    void setLineHeight(float lineHeight);
    /// 字距（px，可负）：每个字形 advance 之后都加、含末字形。
    void setLetterSpacing(float letterSpacing);
    void setStyle(const TextStyle& style);
    /// 颜色 runs：只重建顶点色，不动 layout（颜色不影响 shaping/advance）。
    /// 期望已归一化（normalizeTextRuns）；runtime 侧在内容变化时已归一化。
    void setRuns(const std::vector<TextRun>& runs);
    void setVisualScale(float originX, float originY, float scale);
    void setTransform(const Transform& transform, const Rect& frame);
    void setTransformMatrix(const TransformMatrix& matrix);

    const TextStyle& style() const;
    Vec2 position() const;
    Vec2 measuredSize();
    static float measureTextWidth(const std::string& text,
                                  const std::string& fontFamily = {},
                                  float fontSize = 16.0f,
                                  int fontWeight = 400);
    static TextMetrics measureTextMetrics(const std::string& text,
                                          const std::string& fontFamily = {},
                                          float fontSize = 16.0f,
                                          int fontWeight = 400);
    /// 带 letterSpacing 的重载（每字形 advance 后加、含末字形）：测宽 = 原宽 + 字形数×letterSpacing，与布局同口径。
    static TextMetrics measureTextMetrics(const std::string& text,
                                          const std::string& fontFamily,
                                          float fontSize,
                                          int fontWeight,
                                          float letterSpacing);
    static float measureTextWidth(const std::string& text,
                                  const std::string& fontFamily,
                                  float fontSize,
                                  int fontWeight,
                                  float letterSpacing);
    /** @brief 按样式测量文本宽高；换行、overflow 和 maxLines 使用共用排版规则。 */
    static Vec2 measureTextSize(const TextStyle& style);
    // 字体栈主 face 的像素档行度量（FreeType face metrics，按 fontSize 缩放）。
    // 字体缺失/加载失败返回全 0。DevDesk 终端 cell 行高来源（need241 度量改造）。
    static FontLineMetrics measureFontLineMetrics(const std::string& fontFamily,
                                                  float fontSize,
                                                  int fontWeight = 400);
    // Changes when the default font configuration changes; metric caches may key on it.
    /** @brief 取得默认字体配置版本，可用于应用测量缓存键。 */
    static std::uint64_t fontConfigurationRevision();
    /** @brief 指定全局默认文本与图标字体，更新字体配置版本并清除测量缓存。 */
    static void setDefaultFontFiles(const std::string& textFontFile, const std::string& iconFontFile);
    // 等宽族（monospace/Mono/Cascadia/SF Mono/Menlo/Monaco）解析覆盖入口：设定后
    // monospace 分支优先解析该文件；未设或文件缺失时落系统等宽解析。
    static void setDefaultMonospaceFontFile(const std::string& monospaceFontFile);
    // 正文字体 bold 变体 override（need:132 字体统一线）：fontWeight≥600 且本项
    // 已设时 default-family 主面用 bold 文件，否则用 regular override；两者均未
    // 设时完全回落系统 weight 解析。
    static void setDefaultBoldUiFontFile(const std::string& boldUiFontFile);

    // Resolve the actual font file path used for the given family + weight.
    // Returns the absolute path of the TTF/OTF/TTC file that would be opened
    // by FreeType when rendering text with these style values. Useful for
    // introspection, debugging, and tests that need to verify font selection.
    // Returns an empty string when no suitable font file is found.
    static std::string resolveFontPath(const std::string& fontFamily, int fontWeight = 400);
    // Platform-specific UI font path for the requested weight (300/400/700/800).
    // Picks an explicit weight file when the system ships one (Segoe UI Bold,
    // SFNS-Bold, NotoSans-Bold, ...); falls back to the variable / regular
    // font when no weight-specific variant exists. Returns empty string when
    // no UI font is found at all.
    static std::string resolveSystemUiFontPathForWeight(int fontWeight = 400);
    // need:266：系统已装字体族名枚举（去重、稳定排序），供字体下拉等消费方填充；
    // 返回的名字可安全传回 resolveFontPath（按族名解析到真实字体文件）。
    // 无枚举能力的平台返回空 vector。
    static std::vector<std::string> systemFontFamilies();

    /** @brief 准备字形 atlas 与顶点；在窗口的渲染上下文中调用。 */
    void prepare();
    /** @brief 在当前窗口渲染上下文绘制；窗口宽高使用 framebuffer 像素。 */
    void render(int windowWidth, int windowHeight);

    /// 测试/诊断用：prepare() 之后的原始顶点缓冲。
    /// 顶点格式 x,y,u,v,colored[,r,g,b,a]，每顶点 float 数由当前顶点格式决定。
    const std::vector<float>& debugVertices() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace core
