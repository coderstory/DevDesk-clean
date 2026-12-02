// 设计 token（温暖专业配色）
#pragma once

#include <eui/types.h>

#include <functional>
#include <string>

namespace core::theme {

// 主题深浅切换回调：core 层不可调 EUI-NEO 运行时行为，标题栏联动由 main.cpp 启动时注入；
// setDark/setLight 每次切换都通知（幂等重放也通知）
using ChangeHandler = std::function<void(bool isDark)>;
void setChangeHandler(ChangeHandler handler);

// 颜色 token（Dark Mode）
struct ColorTokens {
    eui::Color background;
    eui::Color surface;
    eui::Color surfaceElevated;
    eui::Color hover;
    eui::Color active;
    eui::Color primary;
    eui::Color primaryHover;
    eui::Color primaryPressed;
    eui::Color primarySoftBg;
    // 主色作文字色的专用 token：#D97757 直接当 11-13px 小字在浅底上仅 2.96:1，低于 WCAG AA 4.5:1；
    // 深色档 = primary，浅色档 = 深一档 clay。链接/chip 文字用本 token；图标/边框/背景继续用 primary
    eui::Color primaryText;
    // Ghost/Text 级按钮（透明底 + 主题色字）的专用字色：primary 浅色 #36D399 on #FAFAF9
    // 仅 1.84:1 禁作字色，故与作图标/边框用的 primary 分槽；两主题均须对
    // background/primarySoftBg ≥ WCAG AA 4.5:1
    eui::Color accentText;
    // 主色背景上的前景色（主按钮文字/ACTIVE 徽标；两主题均为白）
    eui::Color onPrimary;
    // 绿系主色底上的深墨前景（need261 review P1-1/P3-1）：微信绿水彩亮度高，
    // onPrimary 白在上仅 1.78:1（深底薄荷 #36D399）/ 2.38:1（浅底 #07C160），
    // 低于 AA；深墨 #06251A 分别 8.4:1 / 6.8:1。仅用于饱和度高的绿主按钮文字，
    // onPrimary 继续服务 Clay 等深主色档（白字达标）。
    eui::Color onAccent;
    eui::Color textPrimary;
    eui::Color textSecondary;
    eui::Color textTertiary;
    eui::Color textDisabled;
    eui::Color borderDefault;
    eui::Color borderMuted;
    eui::Color success;
    eui::Color warning;
    eui::Color error;
    // error 作文字色的专用 token：浅色 #EF4444 压 10% 红粉底（校验失败态/错误横幅）
    // 仅 3.18:1，低于 WCAG AA 4.5:1。浅色档 = 深红；深色档 = error 同值。
    // 错误文字用本 token；红底/边框/圆点/图标继续用 error
    eui::Color errorText;
    // 危险动作钮三态（need583 设计 §4.6）：底色 = error 本槽，本两槽为 hover/按下
    // 加深档——浅 #DC2626/#B91C1C、深 #EF4444/#DC2626。红底白字按钮专用，
    // 错误文字继续用 errorText
    eui::Color errorActionHover;
    eui::Color errorActionPressed;
    // success / warning 作文字色的专用 token（同 errorText 模式，need260/261 批）：
    // 浅色 #10B981/#F59E0B 作 12px 小字压白底仅 ~2.3:1，低于 WCAG AA 4.5:1。
    // 浅色档 = 加深（#157E4E 5.1:1 / #B45309 4.52:1）；深色档 = success/warning 同值。
    // 状态字/引导文案/徽章文字用本 token；圆点/软底/图标继续用 success/warning
    eui::Color successText;
    eui::Color warningText;
    // macOS 自绘标题栏钮（need:140 路线 B，设计文档 2026-11-06 §5 状态表落库；
    // 推导档不许在业务代码裸写，全部走槽位）：关闭钮 hover/pressed 加深档、
    // 最小化钮 hover/pressed 加深档。全屏钮三态 = 既有 primary/primaryHover/
    // primaryPressed；描边色 = 各钮 hover 档；失焦灰 = textDisabled；符号色 =
    // onPrimary（关闭白叉）或底色挖空（最小化/全屏）。这些组合在 app_sidebar
    // 注入 EUI 覆盖层（EUI 层零硬编码色）
    eui::Color titlebarCloseHover;
    eui::Color titlebarClosePressed;
    eui::Color titlebarMinimizeHover;
    eui::Color titlebarMinimizePressed;
    eui::Color info;
    eui::Color sidebarBg;       // #EBF6EF 侧栏淡绿底（比 background 深半档）
    // 与现有功能色同族的去饱和强调色（区别于 blue 的品牌色档位，浅色档达图形 AA）
    eui::Color purple;
    eui::Color pink;
    // 腾讯 QQ 经典蓝（用户点名），识别度优先于家族去饱和纪律；
    // 对浅色底约 2.1:1（低于图形 AA 3.0），与 primary（2.96:1）同属品牌色档位——
    // 只作图标/标签/边框/装饰强调，禁止作小字正文色。
    // 同 primaryText 模式：将来需要文字用法另设 blueText 档，勿直接拿本值当文字色。
    eui::Color blue;
};

// 尺寸 token（唯一权威定义）
struct SizeTokens {
    float spacing;             // 8.0f
    float spacingSmall;        // 4.0f
    float spacingLarge;        // 16.0f
    float spacingXLarge;       // 24.0f
    float spacingXXLarge;      // 40.0f
    float radius;              // 10.0f 按钮/行卡/输入框
    float radiusSmall;         // 6.0f
    float radiusLarge;         // 14.0f 内容卡片
    float radiusOverlay;       // 16.0f 首页大卡片圆角（S1 圆角 16px 档）
    float radiusPill;          // 999.0f
    float fontSizeSmall;       // 12.0f
    float fontSizeBody;        // 14.0f
    float fontSizeLarge;       // 19.0f 卡片标题
    float fontSizeTitle;       // 24.0f
    float fontSizePage;        // 24.0f
    float fontSizeDisplay;     // 48.0f
    float fontSizeStat;          // 30.0f 首页数据数字（2026-11-01 重构 28→30）
    float spacingPage;            // 20.0f 页面外 padding（2026-11-01 重构 12→20，12 贴边太紧）
    float fontSizeWeChat;         // 16.0f 微信风格正文字号（D-12 §2.4：16/18 档，18 复用既有 fontSizeLarge）
};

struct Tokens {
    ColorTokens colors;
    SizeTokens sizes;
    bool isDark;
};

// 当前主题（默认深色）
const Tokens& current();

void setDark();
void setLight();

// need356：Windows 屏幕素质补偿因子（平台拆分实现：theme_deepen_win.cpp=加深档、
// theme_deepen_posix.cpp=恒 1.0，mac 复用 posix 不动）。token 重建时全部颜色
// RGB 统一乘该因子（alpha 不动）；调档只改 theme_deepen_win.cpp 一处常量。
float colorDeepenFactor();

// 全局字号缩放（1.0 = 原始尺寸）：作用于 SizeTokens 全部 fontSize* 字段；
// 硬编码字面量不在 token 重建范围内，须经 scaled() 包裹才随档位缩放
void setFontScale(float scale);
float fontScale();

// 字面量字号的缩放通道：100% 档恒等（历史视觉零变化），非 100% 档随字号缩放全局生效。
// 令牌（t.sizes.fontSize*）在 token 重建时已乘 fontScale，勿再包一层（会双乘）
inline float scaled(float px) { return px * fontScale(); }

// 字号与行高成对缩放（scaled() 的兄弟，非第二入口——两者共用 fontScale()）。
// 存在理由：EUI 的 text 按 lineHeight 排行盒、超出即裁，只缩字号不缩行盒 = 文字被裁。
// ⚠️ 硬契约：baseFont / baseLineHeight 必须都是**未缩放的字面量基准**：
//   ✅ scaledText(12.0f, 20.0f)
//   ❌ scaledText(t.sizes.fontSizeBody, 20.0f)   ← 双乘（令牌已乘过 fontScale）
struct ScaledText {
    float fontSize;
    float lineHeight;
};

inline ScaledText scaledText(float baseFont, float baseLineHeight) {
    const float s = fontScale();
    return {baseFont * s, baseLineHeight * s};
}

// 窗高驱动字号封顶已废止（2026-10-25 用户拍板，可读性优先）：windowScaleCap 恒不封顶，
// fontScale() = 用户手动档；setWindowHeight 保留信号通道（app::compose 每帧喂入）。
// 如需恢复 revert theme.cpp windowScaleCap
void setWindowHeight(float logicalHeight);

// Markdown 编辑器字号（px）：「core 存值、app/settings 写、消费方读」全局通道
//（markdown 不可 include module_settings）。默认 15.0f，set 钳制 [10, 32]
void setEditorFontSize(float px);
float editorFontSize();

std::string currentThemeName();

enum class Accent { Clay, Purple, Pink, Blue };
void setAccent(Accent a);
Accent accent();

} // namespace core::theme