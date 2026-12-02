// 颜色值以 S1 令牌总表为权威；本文件 dark()/light() 两套令牌表。
// 变更时两处同改，以 hex 值为对照。
#include "theme.h"

#include <algorithm>
#include <limits>
#include <utility>

#include <eui/types.h>

namespace core::theme {

namespace {
    Tokens darkTokens() {
        Tokens t;
        t.isDark = true;
        auto& c = t.colors;
        c.background = eui::Color("#1A1816");
        c.surface = eui::Color("#232120");
        c.surfaceElevated = eui::Color("#2C2A28");
        c.hover = eui::Color("#353231");
        c.active = eui::Color("#3E3B39");
        c.primary = eui::Color("#36D399");
        c.primaryHover = eui::Color("#2EC48F");
        c.primaryPressed = eui::Color("#23B07F");
        c.primarySoftBg = eui::Color("#0D3326");
        c.primaryText = eui::Color("#36D399");
        c.accentText = eui::Color("#36D399");  // 深底 9.22:1，与 primary 同值
        c.onPrimary = eui::Color("#FFFFFF");
        c.onAccent = eui::Color("#06251A");  // on #36D399 = 8.4:1（need261 P1-1）
        c.textPrimary = eui::Color("#FAF9F5");
        c.textSecondary = eui::Color("#C9C5BD");
        c.textTertiary = eui::Color("#9A948A");
        c.textDisabled = eui::Color("#908A82");  // 5.18:1 on #1A1816（旧 #6B6660 仅 3.11:1）
        c.borderDefault = eui::Color("#3A3735");
        c.borderMuted = eui::Color("#2A2826");
        c.success = eui::Color("#34D399");
        c.warning = eui::Color("#FBBF24");
        c.error = eui::Color("#F87171");
        c.errorText = eui::Color("#F87171");  // 深底 6.40:1，与 error 同值
        c.errorActionHover = eui::Color("#EF4444");   // need583 §4.6 危险钮 hover
        c.errorActionPressed = eui::Color("#DC2626"); // need583 §4.6 危险钮按下
        c.successText = eui::Color("#34D399");  // 深底 7.99:1，与 success 同值
        c.warningText = eui::Color("#FBBF24");  // 深底 8.60:1，与 warning 同值
        // macOS 自绘标题栏钮推导档（设计 2026-11-06 §5 状态表：深主题列）
        c.titlebarCloseHover = eui::Color("#EF4444");
        c.titlebarClosePressed = eui::Color("#DC2626");
        c.titlebarMinimizeHover = eui::Color("#F59E0B");
        c.titlebarMinimizePressed = eui::Color("#D97706");
        c.info = eui::Color("#60A5FA");
        c.sidebarBg = eui::Color("#0F1F18");
        c.purple = eui::Color("#A18FC8");
        c.pink = eui::Color("#DE8FB4");
        c.blue = eui::Color("#12B7F5");

        auto& s = t.sizes;
        s.spacing = 8.0f;
        s.spacingSmall = 4.0f;
        s.spacingLarge = 16.0f;
        s.spacingXLarge = 24.0f;
        s.spacingXXLarge = 40.0f;
        s.radius = 10.0f;
        s.radiusSmall = 6.0f;
        s.radiusLarge = 14.0f;
        s.radiusOverlay = 16.0f;
        s.radiusPill = 999.0f;
        s.fontSizeSmall = 12.0f;
        s.fontSizeBody = 14.0f;
        s.fontSizeLarge = 19.0f;
        s.fontSizeTitle = 24.0f;
        s.fontSizePage = 24.0f;
        s.fontSizeDisplay = 48.0f;
        s.fontSizeStat = 30.0f;
        s.spacingPage = 20.0f;
        s.fontSizeWeChat = 16.0f;
        return t;
    }

    Tokens lightTokens() {
        Tokens t;
        t.isDark = false;
        auto& c = t.colors;
        // 微信绿白（2026-11-01 UI 重构）：底色/侧栏/交互态统一到绿族，主色换微信标准绿。
        c.background = eui::Color("#F5FAF7");
        c.surface = eui::Color("#FFFFFF");
        c.surfaceElevated = eui::Color("#FFFFFF");
        c.hover = eui::Color("#EEF6F1");
        c.active = eui::Color("#E2F0E8");
        c.primary = eui::Color("#07C160");
        c.primaryHover = eui::Color("#06AD56");
        c.primaryPressed = eui::Color("#059048");
        c.primarySoftBg = eui::Color("#E8F8EE");
        c.primaryText = eui::Color("#157A4E");  // need356：#157E4E G 道加深 4——Win 加深档 primarySoftBg 对 4.42<4.5 回退；现 bg/psbg = 5.07/4.86(mac)、4.83/4.63(win)
        c.accentText = eui::Color("#0C7A58");   // need356：#0C7E58 G 道加深 4——Win 加深档 primarySoftBg 对 4.41<4.5 回退；现 bg/psbg = 5.05/4.85(mac)、4.81/4.62(win)
        c.onPrimary = eui::Color("#FFFFFF");
        c.onAccent = eui::Color("#06251A");  // on #07C160 = 6.8:1（need261 P1-1）
        c.textPrimary = eui::Color("#1F2937");
        c.textSecondary = eui::Color("#4B5563");
        c.textTertiary = eui::Color("#6B6D80");  // need356：#6B7280 G 道加深 5——Win 加深档 background 对 4.38<4.5 回退；现 bg/surf/psbg = 4.83/5.09/4.63(mac)、4.60/4.85/4.42(win)
        c.textDisabled = eui::Color("#6B6D80");  // 随 textTertiary 同值同移（旧 #9CA3AF 仅 2.54:1 on #FFF）
        c.borderDefault = eui::Color("#E5E7EB");
        c.borderMuted = eui::Color("#F3F4F6");
        c.success = eui::Color("#10B981");
        c.warning = eui::Color("#F59E0B");
        c.error = eui::Color("#EF4444");
        c.errorText = eui::Color("#B91C1C");  // 深红档：on 白 6.47 / on #FAFAF9 6.19 / on 10% 红粉底 5.46（#EF4444 本身压粉底仅 3.18）
        c.errorActionHover = eui::Color("#DC2626");   // need583 §4.6 危险钮 hover
        c.errorActionPressed = eui::Color("#B91C1C"); // need583 §4.6 危险钮按下
        c.successText = eui::Color("#157E4E");  // 深绿档：on 白 5.28 / on #FAFAF9 5.06（#10B981 本身压白底仅 2.30）
        c.warningText = eui::Color("#B45309");  // 深橙档：on 白 4.71 / on #FAFAF9 4.52（#F59E0B 本身压白底仅 1.97）
        // macOS 自绘标题栏钮推导档（设计 2026-11-06 §5 状态表：浅主题列；
        // titlebarClosePressed = errorText 同值 #B91C1C）
        c.titlebarCloseHover = eui::Color("#DC2626");
        c.titlebarClosePressed = eui::Color("#B91C1C");
        c.titlebarMinimizeHover = eui::Color("#D97706");
        c.titlebarMinimizePressed = eui::Color("#B45309");
        c.info = eui::Color("#3B82F6");
        c.sidebarBg = eui::Color("#EBF6EF");  // 比 background 深半档，保分区可见
        c.purple = eui::Color("#71639B");
        c.pink = eui::Color("#C05E86");
        c.blue = eui::Color("#12B7F5");

        auto& s = t.sizes;
        s.spacing = 8.0f;
        s.spacingSmall = 4.0f;
        s.spacingLarge = 16.0f;
        s.spacingXLarge = 24.0f;
        s.spacingXXLarge = 40.0f;
        s.radius = 10.0f;
        s.radiusSmall = 6.0f;
        s.radiusLarge = 14.0f;
        s.radiusOverlay = 16.0f;
        s.radiusPill = 999.0f;
        s.fontSizeSmall = 12.0f;
        s.fontSizeBody = 14.0f;
        s.fontSizeLarge = 19.0f;
        s.fontSizeTitle = 24.0f;
        s.fontSizePage = 24.0f;
        s.fontSizeDisplay = 48.0f;
        s.fontSizeStat = 30.0f;
        s.spacingPage = 20.0f;
        s.fontSizeWeChat = 16.0f;
        return t;
    }

    Tokens g_current = darkTokens();

    Accent g_accent = Accent::Clay;

    void applyAccentPrimary(Tokens& t, Accent a) {
        if (a == Accent::Clay) return;
        auto& c = t.colors;
        if (t.isDark) {
            switch (a) {
            case Accent::Purple:
                c.primary = eui::Color("#A18FC8");
                c.primaryHover = eui::Color("#A998CC");
                c.primaryPressed = eui::Color("#8E7EB0");
                c.primarySoftBg = eui::Color("#322E34");
                c.primaryText = eui::Color("#A18FC8");
                c.onPrimary = eui::Color("#FFFFFF");
                break;
            case Accent::Pink:
                c.primary = eui::Color("#DE8FB4");
                c.primaryHover = eui::Color("#E198BA");
                c.primaryPressed = eui::Color("#C37E9E");
                c.primarySoftBg = eui::Color("#392E32");
                c.primaryText = eui::Color("#DE8FB4");
                c.onPrimary = eui::Color("#FFFFFF");
                break;
            case Accent::Blue:
                c.primary = eui::Color("#12B7F5");
                c.primaryHover = eui::Color("#25BDF6");
                c.primaryPressed = eui::Color("#10A1D8");
                c.primarySoftBg = eui::Color("#213035");
                c.primaryText = eui::Color("#12B7F5");
                c.onPrimary = eui::Color("#1A1816");
                break;
            case Accent::Clay:
                break;
            }
        } else {
            switch (a) {
            case Accent::Purple:
                c.primary = eui::Color("#71639B");
                c.primaryHover = eui::Color("#7C6FA3");
                c.primaryPressed = eui::Color("#635788");
                c.primarySoftBg = eui::Color("#E5E1E2");
                c.primaryText = eui::Color("#5A4F7C");
                c.onPrimary = eui::Color("#FFFFFF");
                break;
            case Accent::Pink:
                c.primary = eui::Color("#B4567C");
                c.primaryHover = eui::Color("#BA6486");
                c.primaryPressed = eui::Color("#9E4C6D");
                c.primarySoftBg = eui::Color("#EDDFDF");
                c.primaryText = eui::Color("#904563");
                c.onPrimary = eui::Color("#FFFFFF");
                break;
            case Accent::Blue:
                c.primary = eui::Color("#12B7F5");
                c.primaryHover = eui::Color("#25BDF6");
                c.primaryPressed = eui::Color("#10A1D8");
                c.primarySoftBg = eui::Color("#DEECED");
                c.primaryText = eui::Color("#0B6E93");
                c.onPrimary = eui::Color("#1A1816");
                break;
            case Accent::Clay:
                break;
            }
        }
        // accentText 随 accent 走 primaryText 档（浅色各 accent 档均 ≥4.5:1 on #FAFAF9）
        c.accentText = c.primaryText;
        // onAccent 的深墨档只对微信绿成立（绿底亮度高）；非 Clay accent 主色
        // 回到各自 onPrimary（白字/深字已达标）
        c.onAccent = c.onPrimary;
    }

    // 全局字号缩放（默认 1.0）；setDark/setLight 重建 token 后统一施加
    float g_fontScale = 1.0f;

    // H19 窗口逻辑高（app::compose 每帧喂入）；默认超大 = 不封顶（首帧 compose 前）
    float g_windowHeight = 1.0e6f;

    // 2026-10-25 用户拍板废止窗高封顶（字体偏小，可读性优先）；如需恢复 revert 此处。
    // 旧档：≤660 逻辑高 → 0.85（640 最小窗防拥挤/裁切），>660 → 不封顶
    float windowScaleCap(float) {
        return std::numeric_limits<float>::max();
    }

    // 只缩放字号，间距/圆角不动（字号是可读性需求，布局度量保持稳定）。
    // H19：施加的是生效档 fontScale()（用户档 ∩ 窗高封顶），不是裸用户档
    void applyFontScale(Tokens& t) {
        const float s = fontScale();
        auto& sz = t.sizes;
        sz.fontSizeSmall *= s;
        sz.fontSizeBody *= s;
        sz.fontSizeLarge *= s;
        sz.fontSizeTitle *= s;
        sz.fontSizePage *= s;
        sz.fontSizeDisplay *= s;
        sz.fontSizeStat *= s;
        // 2026-11-01：fontSizeWeChat 此前漏在缩放列表外 —— 侧边栏菜单文本
        // （首页/Markdown/Todo/MCP 等 8 处）用这个 token，改字号设置后纹丝不动。
        sz.fontSizeWeChat *= s;
    }

    // need356：Windows 笔记本屏幕偏淡 → 全部颜色 token 统一加深（RGB 乘因子、
    // alpha 不动）。posix 档因子恒 1.0 = 零变化（mac 不动，老板令仅 Windows 生效）。
    // 落点集中本函数：setDark/setLight/rebuild 三条 token 重建路径统一在末段施加；
    // 调档只改 theme_deepen_win.cpp 一处常量。
    void applyColorDeepen(Tokens& t) {
        const float f = colorDeepenFactor();
        if (f >= 1.0f) return;
        auto& c = t.colors;
        const auto d = [f](eui::Color v) {
            return eui::Color(v.r * f, v.g * f, v.b * f, v.a);
        };
        c.background = d(c.background);
        c.surface = d(c.surface);
        c.surfaceElevated = d(c.surfaceElevated);
        c.hover = d(c.hover);
        c.active = d(c.active);
        c.primary = d(c.primary);
        c.primaryHover = d(c.primaryHover);
        c.primaryPressed = d(c.primaryPressed);
        c.primarySoftBg = d(c.primarySoftBg);
        c.primaryText = d(c.primaryText);
        c.accentText = d(c.accentText);
        c.onPrimary = d(c.onPrimary);
        c.onAccent = d(c.onAccent);
        c.textPrimary = d(c.textPrimary);
        c.textSecondary = d(c.textSecondary);
        c.textTertiary = d(c.textTertiary);
        c.textDisabled = d(c.textDisabled);
        c.borderDefault = d(c.borderDefault);
        c.borderMuted = d(c.borderMuted);
        c.success = d(c.success);
        c.warning = d(c.warning);
        c.error = d(c.error);
        c.errorText = d(c.errorText);
        c.errorActionHover = d(c.errorActionHover);
        c.errorActionPressed = d(c.errorActionPressed);
        c.successText = d(c.successText);
        c.warningText = d(c.warningText);
        c.titlebarCloseHover = d(c.titlebarCloseHover);
        c.titlebarClosePressed = d(c.titlebarClosePressed);
        c.titlebarMinimizeHover = d(c.titlebarMinimizeHover);
        c.titlebarMinimizePressed = d(c.titlebarMinimizePressed);
        c.info = d(c.info);
        c.sidebarBg = d(c.sidebarBg);
        c.purple = d(c.purple);
        c.pink = d(c.pink);
        c.blue = d(c.blue);
    }

    // 按当前 isDark + g_fontScale 重建全局 token（单一来源，避免缩放叠加；
    // 末段统一加深 need356）
    void rebuild() {
        g_current = g_current.isDark ? darkTokens() : lightTokens();
        applyAccentPrimary(g_current, g_accent);
        applyFontScale(g_current);
        applyColorDeepen(g_current);
    }

    ChangeHandler g_changeHandler;

    void notifyThemeChanged(bool isDark) {
        if (g_changeHandler) {
            g_changeHandler(isDark);
        }
    }
}

void setChangeHandler(ChangeHandler handler) {
    g_changeHandler = std::move(handler);
}

const Tokens& current() { return g_current; }

void setDark() {
    g_current = darkTokens();
    applyAccentPrimary(g_current, g_accent);
    applyFontScale(g_current);
    applyColorDeepen(g_current);
    notifyThemeChanged(true);
}

void setLight() {
    g_current = lightTokens();
    applyAccentPrimary(g_current, g_accent);
    applyFontScale(g_current);
    applyColorDeepen(g_current);
    notifyThemeChanged(false);
}

void setFontScale(float scale) {
    // 钳制到 [0.5, 2.0]：低于 0.5 文字不可读，高于 2.0 布局必然破裂
    g_fontScale = scale < 0.5f ? 0.5f : (scale > 2.0f ? 2.0f : scale);
    rebuild();
    // 与 setDark/setLight/setAccent 同权广播：字号档也是主题状态变更。此前是唯一
    // 不通知的 mutator（UAT6「字号设置无效，起码没实时生效」排查结论之一）——
    // 下游联动（标题栏/窗口效果回查等）不该对档位变化无感，重算/重渲染也不再
    // 依赖输入路径顺带触发的 composeRequested。
    notifyThemeChanged(g_current.isDark);
}

float fontScale() {
    // 生效档 = 用户手动档 ∩ 窗高封顶；封顶已废止（cap 恒 +inf）→ 恒等于用户手动档
    return std::min(g_fontScale, windowScaleCap(g_windowHeight));
}

void setWindowHeight(float logicalHeight) {
    // 非正/非有限忽略（compose 的 screen 恒有效，这里只防脏数据）
    if (!(logicalHeight > 0.0f)) return;
    const float before = fontScale();
    g_windowHeight = logicalHeight;
    if (fontScale() != before) {
        // 封顶档跨越才重建 + 广播：同档内 resize 零开销；广播与 setFontScale 同权 →
        // 下游重渲染。H3 已确认 compose 随 screen 参数即时重跑，本次重建让该帧起
        // token 即新档，无需额外 resize 回调。
        rebuild();
        notifyThemeChanged(g_current.isDark);
    }
}

namespace {
    // 编辑器字号全局通道；默认 15 = fontSizeBody token 基准
    float g_editorFontSize = 15.0f;
}

void setEditorFontSize(float px) {
    g_editorFontSize = px < 10.0f ? 10.0f : (px > 32.0f ? 32.0f : px);
}

float editorFontSize() { return g_editorFontSize; }

std::string currentThemeName() {
    return g_current.isDark ? "Dark" : "Light";
}

void setAccent(Accent a) {
    if (g_accent == a) return;
    g_accent = a;
    rebuild();
    notifyThemeChanged(g_current.isDark);
}

Accent accent() { return g_accent; }

} // namespace core::theme