// settings 模块的「不碰 Ui、不碰 DB」纯件与共享常量（档位表 / 几何常量 / 下拉持有者
// 取值语义 / 各纯函数）。常量在本头单一定义：卡片高度与下拉 openUp 几何同源，
// 两处各写一份会让「卡片变高」与「弹层方向判定」脱钩。
#pragma once

#include "settings_config.h"

#include <core/theme.h>
#include <ui_kit/wtab.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace module::settings {

// 设置页页头高：UAT5 全局顶部收紧后共享常量 ui_kit::kHeaderH 已收至 40（标题行盒
// 34 + 6 呼吸空隙），与设置页专用档同值——kSettingsHeaderH 已删除并入共享源，不再双源。

// 字号缩放档位（%）
// UAT6.2 无级调节后本表不再驱动 UI（字号行改 ui_kit::slider 连续取值）；
// 数组保留仅供历史档位/文案参考与既有单测锚定。
inline constexpr int kFontPresets[] = {85, 100, 115, 130};
inline constexpr int kFontPresetCount = 4;
inline constexpr const char* kFontPresetLabels[] = {
    "小 85%", "标准 100%", "大 115%", "特大 130%"};

// 滑杆归一化值 → 字号百分比：1% 分辨率取整后钳制进 [kMin, kMax]（slider
// onChange 的连续值一律经本函数量化，cfg.fontScalePercent 仍是 int 百分比）。
inline int fontScalePercentFromRatio(float ratio) {
    const int percent = kMinFontScalePercent +
                        static_cast<int>(std::lround(ratio * static_cast<float>(
                                                   kMaxFontScalePercent - kMinFontScalePercent)));
    return std::clamp(percent, kMinFontScalePercent, kMaxFontScalePercent);
}

// 滑杆归一化值 → 窗口不透明度百分比（1% 分辨率取整后钳进 [minPercent, 100]；
// 照 fontScalePercentFromRatio 口径。滑杆值域随当前档变（半透 88 起 / 磨砂
// 30 起——下限 = 对比度护栏锚），min 由调用方按档给）。
inline int windowOpacityPercentFromRatio(float ratio, int minPercent) {
    const int percent = minPercent +
                        static_cast<int>(std::lround(
                            ratio * static_cast<float>(
                                        kMaxWindowOpacityPercent - minPercent)));
    return std::clamp(percent, minPercent, kMaxWindowOpacityPercent);
}

// 滑杆归一化值 → 动态背景浓度百分比（need#578；1% 分辨率取整后钳进 [80,170]，
// 照 windowOpacityPercentFromRatio 口径——拖动逐帧回调量化落 cfg）。
inline int fluidIntensityPercentFromRatio(float ratio) {
    const int percent =
        kMinFluidBackgroundIntensityPercent +
        static_cast<int>(std::lround(ratio * static_cast<float>(
            kMaxFluidBackgroundIntensityPercent -
            kMinFluidBackgroundIntensityPercent)));
    return std::clamp(percent, kMinFluidBackgroundIntensityPercent,
                      kMaxFluidBackgroundIntensityPercent);
}

// 日志保留档位（天；0 = 永久）
inline constexpr int kRetentionPresets[] = {0, 30, 365};
inline constexpr int kRetentionPresetCount = 3;

// 窗口效果档位（与 settings_config 的三档字符串一一对应）
inline constexpr const char* kWindowEffectPresets[] = {
    kWindowEffectOff, kWindowEffectTranslucent, kWindowEffectFrosted};
inline constexpr int kWindowEffectPresetCount = 3;
inline constexpr const char* kWindowEffectPresetLabels[] = {
    "关闭（默认）", "半透", "磨砂（Mica）"};

// 主题模式三档（与 settings_config 的 kThemeMode* 一一对应）
inline constexpr const char* kThemeModePresets[] = {kThemeModeAuto,
                                                    kThemeModeLight,
                                                    kThemeModeDark};
inline constexpr int kThemeModePresetCount = 3;
inline constexpr const char* kThemeModePresetLabels[] = {"跟随系统", "浅色",
                                                         "深色"};


// 编辑器字号档位（px；15 = fontSizeBody token 基准）
inline constexpr int kEditorFontPresets[] = {13, 15, 17, 20};
inline constexpr int kEditorFontPresetCount = 4;

// 日志级别四档（与 settings_config 的 kLogLevel* 一一对应；裸大写词对齐 levelToString）
inline constexpr const char* kLogLevelPresets[] = {
    kLogLevelDebug, kLogLevelInfo, kLogLevelWarn, kLogLevelError};
inline constexpr int kLogLevelPresetCount = 4;
inline constexpr const char* kLogLevelPresetLabels[] = {
    "DEBUG（详尽）", "INFO（默认）", "WARN", "ERROR"};

// bug189（2026-11-04 老板拍板移除）：原第 5 个 tab「项目卡」= 需-11 内部测试功能
//（存测试库地址，GitHub 同步整表跳过），老板不认识=无用候选。UI 入口移除；
// project_card_store/表保留（MCP project_info 工具仍在用，删除数据另行拍板）。
inline constexpr const char* kSettingTabLabels[] = {"通用", "模块", "日志", "同步",
                                                    "网页终端"};
inline constexpr int kSettingTabCount = 5;
inline constexpr int kTabGeneral = 0;
inline constexpr int kTabModules = 1;
inline constexpr int kTabLog = 2;
inline constexpr int kTabSync = 3;
// need#490 W6：网页访问独立专区 tab（并入通用 tab 会破最小窗零滚动预算）。
inline constexpr int kTabWebAccess = 4;
// tab 的模块门控（nullptr = 恒显示）：网页终端 ← 终端开关，同步 ← Markdown 开关。
inline const char* settingTabGate(int tab) {
    if (tab == kTabWebAccess) return kModuleIdTerminal;
    if (tab == kTabSync) return kModuleIdMarkdown;
    return nullptr;
}
// 门控模块未启用 → 整 tab 不建；下标不压缩（settingsTab_ 与卡注册表按
// kSettingTabLabels 下标寻址，缺位 tab 只是不画）。
inline bool settingTabVisible(int tab, const SettingsConfig& cfg) {
    const char* gate = settingTabGate(tab);
    return gate == nullptr || moduleEnabled(cfg, gate);
}
// 选中页落在被隐藏的 tab 上时回落到通用页，不留「无高亮 tab 却渲染其卡区」。
inline int resolveSettingTab(int selected, const SettingsConfig& cfg) {
    return settingTabVisible(selected, cfg) ? selected : kTabGeneral;
}
// 提醒弹窗卡唯一行属 schedule：schedule 关才整卡不建（gate 列只容单键）。
inline bool reminderCardVisible(const SettingsConfig& cfg) {
    return moduleEnabled(cfg, kModuleIdSchedule);
}
// kTabProjectCards（需-11 第 5 tab）已于 2026-11-04 bug189 移除 UI 入口（见上）。
// 2026-11-01 统一：tab 栏高跟 ui_kit::kWtabHeight（全站页面级 tab 单一高度）
inline constexpr float kSettingsTabHeight = ui_kit::kWtabHeight;  // tab 栏高
inline constexpr int kLogTailMaxLines = 100;        // 日志查看 tail 行数上限（need154：只留最近 100 条）
inline constexpr long kLogTailReadWindow = 256 * 1024;  // tail 只读末尾 256KB

// 卡片高度（唯一来源：注册表卡高与卡内几何同源）
// 内边距四周 ≥16px，改动须同时满足「内容底沿 + 16」；这些是 100% 档基准，注册表运行期取 roundFs(常量)，卡高与行盒同缩放才不挤出尾行。
// 历史：UAT6 动态背景开关落位外观卡标题带右贴（settings.card.appearance.fluid，
// 非卡内新行）——该开关已迁 editor 卡，本条留作先例出处。
// need321（老板裁决①，D-00-1）：字号滑条与窗口效果之间加「主题」三档行，
// 卡高 184→226（内容起始 68 + 3×36 行盒 + 2×6 行距 + 6 + 预留提示行 16 + 16 下边距）。
// need560：+1 不透明度滑杆行（30 行盒 + 6 行距，占位原预留提示行槽——提示行
// UAT3 #10 起恒空渲染，若复活须重算卡高）→ 226→240（68 + 3×36 + 2×6 + 6 + 30 +
// 16 下边距）。
// need578：两卡随通用卡 +1 浓度滑杆行统一 240→263（键数/预算注释见下）。
// 263 的由来：100% 档通用卡内容底 = 68 + 5×30 + 4×6 = 242 → 最小需高 258；
// 85% 档行底 round(68×.85) + 5×round(30×.85) + 4×round(6×.85) = 58+130+20 = 208
// → 卡高需 ≥ 224 守「下边距 ≥16」契约，round(263×.85)=224 恰好压线（取 262 会被
// 取整吃成 223 差 1px）。130% 档 315+16 ≤ 342 富余。
// 零滚动预算（need578 后重算，取舍已报）：1000×640 页区 600 → cardsH =
// 600 − 140 − 20 − 16 = 424（生产公式 settings_module cardsH 同式）；正常态
// （0 代理警告）= 263 + 16 + 108 = 387 ≤ 424 且 ≤ 零滚动用例的更严杆 388，不滚；
// 最坏 2 警告态 = 263 + 16 + 164 = 443 > 424 → 最小窗出现滚动（need#578 接受的
// 取舍：警告是代理故障态、滚 19px；need560 前的 420 = 424 恰满时代不再回得去——
// 滑杆行是用户拍板的功能位，卡内已无呼吸位可吃）。
inline constexpr float kAppearanceCardHeight = 279.0f;  // 外观卡（通用 | 半宽配对左列；三行 FormRow + 不透明度滑杆行；need578 与通用卡配对统一，内容 240 顶锚、卡底 23 呼吸位）
// 编辑器字号卡（通用 | 半宽配对右列；卡内行见 drawEditorFontCard）：
// need506 增行3（首页动画）→ 222；need568 与外观卡统一 240（配对行高恒取两卡
// max，统一值消除配对底缘参差）；need575 行4（防休眠）吃卡底呼吸位（行底 206 +
// 16 ≤ 240）；need578 +1 动态背景浓度滑杆行（行3，紧跟动态背景开关）→ 行底
// 242 + 16 = 258 ≤ 263，85% 档见 kAppearanceCardHeight 注释压线式。
inline constexpr float kEditorFontCardHeight = 279.0f;
// need:31 多显示器卡（模块 tab 全宽）：标题 + 接管开关行 + 判定方式行 + 任务栏
// 模式行 + 副屏按钮模式行 + 提示/确认行（固定高 256，100% 档）。
inline constexpr float kShowDesktopCardHeight = 256.0f;
// 模块插拔卡（模块 | 全宽卡内开关格，UAT4 按用户拍板撑满）：schedule 加入后
// 开关格恒 7（markdown/todo/定时/claude/agent/memory/release）→ 4 行；
// 2026-10-27 用户真机拍板：壁纸开关收进本卡作末格（第 8 格，废除独立全宽壁纸卡），
// supported 平台末行右列加一格（8 格满 4 行）；不支持平台整格不建，仍 7 格 4 行。
// 卡高两档已收敛同值：7 格（无壁纸格）= 4 行 → 310；8 格（含壁纸格）= 4 行 → 310
//（68 + 56×3 + 36 + 38）。85% 档 264 / 130% 档 403。
inline constexpr float kModulesCardHeight = 310.0f;
inline constexpr float kModulesCardHeightWallpaper = 310.0f;
// 模块插拔卡几何见下方 roundFs 之后的 modules* 派生函数（B6/F-69-3）。
// 提醒弹窗卡（模块 tab，与记事本关联卡半宽配对）：#532 仅留「调度全屏弹窗」
// 单开关行——标题带 y16 盒22 + 说明带 y40 盒16 + 开关行 y64 盒28（行底 92）+
// 下边距 16 = 108（与 kDatabaseBackupCardHeight 同构）。
// 模块 tab 零滚动预算：240（10/11 格 4 列 3 行）+ 16 + max(提醒 108, 记事本 80/108)
// = 364 ≤ 可用 424（mac 2 行引导 140 → 396、Win 按钮引导 152 → 408，均 ≤ 424）。
inline constexpr float kReminderCardHeight = 108.0f;
// 窄窗（<640 内容宽）单列堆叠档：说明改 2 行（行高 18、盒 36），开关行下移 16 →
// 行 y80 盒28（行底 108）+ 下边距 16 = 124（窄档描述不许单行省略断在语义关键处）。
inline constexpr float kReminderCardHeightNarrow = 124.0f;
// 设置页半宽配对卡窄窗断点：**内容宽** <640（≈ 窗宽 912：侧栏 208 + 页内距 64）
// 起两卡改单列上下堆叠（各占 100% 宽、行距 16），模块网格同档降 2 列
//（review 260 P2-2 / P3-2：820 窗内容宽 548 堆叠，1000 窗内容宽 728 并排）。
inline constexpr float kHalfPairStackBreakpoint = 640.0f;
inline bool settingsCardsNarrow(float contentW) {
    return contentW < kHalfPairStackBreakpoint;
}
inline constexpr float kLogSettingsCardHeight = 144.0f; // 日志卡（日志；两下拉同排双列，hint 并一行下移后行底 126，+16 → 144；85% 档 122 / 130% 档 187）
// 数据库备份卡（日志 tab，need455；单开关行）：标题 16-38 / 说明 40-56 / 行 64-92 + 16 下边距
inline constexpr float kDatabaseBackupCardHeight = 108.0f;
// GitHub Sync 卡（同步，UAT5 方案 A 三段式 + UAT6 开关行 + H28 间距令牌恢复）：
// 卡高由最坏行序决定——H28 后（100% 档，设计系统 v1.0 令牌 4/8/12/16）：
// 头部（上留白 16 + 标题 20 + 4 + 摘要 16 + 8 + 启用行 24 + 8 + 自动推送行 24
// = 120；折叠链接并入摘要行不另占行）+ 分段 12+1+12 + 配置组（URL 行 36+8 +
// 分支|Token 行 36 = 80）+ 分段 25 + 操作行 36 + 8 + 条件信息行 5×16+4×4
//（分支提示/public/本地 git/未同步/删跳过五条全显最坏组合，仅行间无行尾距）+
// 下边距 16 → 100% 档内容需高 406。开关尺寸 44×24 是字面值不随字号缩放
//（行盒随 roundFs，85% 档行盒 20 < 开关 24，由 max(行盒/文本/开关) 记账兜住）。
//
// 最小窗零滚动（用户铁律，UAT6 起）：S4.2 后 1000×640 的页面高 = 600（标题条
// 40，app_sidebar.cpp bodyTop），卡区可用高 cardsH = 600 − cardsTopY 144
//（32+40+16+40+16）− bottomHint 20 − spacingLarge 16 = 420（settings_module.cpp
// cardsH 同式实算）。卡高 > 420 同步 tab 即出滚动条，故常量取可用高**恰好值**
// 420：100% 档 roundFs(420)=420 ≤ 420 不滚（内容需高 406 有 14 富余）、85% 档
// 357 ≤ 423 不滚（需高约 351 有 6 富余）、115%/130% 档（483/546）超可用高滚动
//——大字号档设计内（与通用/日志 tab 同口径）。UAT6 收口曾压到 362（间距 6/5/
// 2/1/8），H28 按设计系统 v1.0 间距令牌恢复（来源见 github_sync_card.cpp 行
// 几何常量注释）。卡高恒定不按启用态折叠（UAT4 口径）：未启用态全字段显示，
// 只差表单可交互性。
inline constexpr float kGithubSyncCardHeight = 420.0f; // H28: 362→420（S4.2 后最小窗可用高恰好值）

// 行盒 / 间距随生效字号派生：行盒 = round(基准 × fontScale)，系数恒包住最坏 CJK 墨迹；字号本体仍走 fs()（不取整）。
inline float roundFs(float base) {
    return std::round(base * ::core::theme::fontScale());
}

// ── 模块插拔卡几何（B6/F-69-3 起内容派生；kModulesCardHeight 仅 100% 档参考锚）──
// 放大档固定两列会把每格文案挤成省略号、固定格高会与放大后的字撞车：
// >1.15 档两列降单列，格高/卡高/行距一律按 roundFs 基准派生。
inline bool modulesCardSingleColumn() {
    return ::core::theme::fontScale() > 1.15f;
}
// 列数派生：>1.15 档降单列；窄窗(<960)固定 2 列；其余档 >8 格走 5 列（9 格
// 2 行 = 164px，保模块 tab 含快捷键卡零滚动）、>6 格走 4 列（7/8 格 2 行 = 164px），
// ≤6 格回两列。
inline int modulesCardCols(int cells, bool narrow = false) {
    if (modulesCardSingleColumn()) return 1;
    if (narrow) return 2;
    if (cells > 8) return 5;
    return cells > 6 ? 4 : 2;
}
inline int modulesCardRows(int cells, bool narrow = false) {
    const int cols = modulesCardCols(cells, narrow);
    return (cells + cols - 1) / cols;
}
// 常规可插拔模块格数（与 settings_ui_cards.cpp kToggleable 行数由 static_assert 互锁）
constexpr int kModuleToggleBaseCount = 8;
inline int kModuleToggleCellCount(bool wallpaperSupported) {
    return kModuleToggleBaseCount + (wallpaperSupported ? 1 : 0);
}
// 网格顶 y = 说明底 56 + 8 距（与提醒/记事本/备份卡首行同 64 刻度）
inline float modulesGridTopY() { return roundFs(64.0f); }   // 100% = 64
inline float modulesNameH() { return roundFs(18.0f); }      // 100% = 18
inline float modulesRowDescDy() { return modulesNameH() + roundFs(2.0f); }
inline float modulesRowDescH(bool narrow = false) {
    return roundFs(narrow ? 36.0f : 16.0f);   // 窄窗 2 行（行高 18×2）
}
inline float modulesRowPitch(bool narrow = false) {
    return roundFs(narrow ? 72.0f : 48.0f);   // 常规 = 36 内容 + 12 行距；窄窗 = 56 + 16
}
// 100% 档：7/8 格 4 列 2 行、9 格 5 列 2 行 = 64 + 48 + (18+2+16) + 16 = 164（卡底统一 16 刻度）；
// 模块 tab 零滚动预算：164 + 8 + 108（提醒|记事本）+ 8 + 130（快捷键）= 418 ≤ 424。
inline float modulesCardHeightFor(int cells, bool narrow = false) {
    const float cellH = modulesNameH() + roundFs(2.0f) +
                        modulesRowDescH(narrow);
    return modulesGridTopY() +
           static_cast<float>(modulesCardRows(cells, narrow) - 1) *
               modulesRowPitch(narrow) +
           cellH + roundFs(16.0f);
}

// 模块 tab 半宽配对行高（提醒弹窗卡 + 记事本文件关联卡；运行期缩放值，与
// cardHeight 同口径）。bug#524 老板裁决：两卡顶边对齐且等高，矮卡底部自然
// 留白不做垂直居中；窄窗单列堆叠与提醒卡不建（落单）不走本函数，各回自身高。
inline float reminderNotepadPairHeight(float notepadAssocScaledH) {
    return std::max(roundFs(kReminderCardHeight), notepadAssocScaledH);
}

// 下拉贴近窗体底边向下展开可能被裁剪，用同一套几何预判、出界则置 openUp 向上；弹层三项必须与 EUI-NEO dropdown 实际渲染一致（主题覆写 metrics 时需同步）。
// E 批布局统一：label+control 行一律 ui_kit::formRow（label 定宽 110、行高 = logFieldHeight 36、
// hint 作控件区内行内尾注）；行 y 走 roundFs 派生（85% 档字面值会溢出卡外），水平几何由 formRow 给。
inline float logFieldHeight() { return roundFs(36.0f); }  // 两个下拉同高（100% = 36，行高单一来源）
inline float logRow1LabelY() { return roundFs(68.0f); }   // 行 y（100% = 68，内容起始统一口径；UAT3 双列后保留/级别两行同排共用本锚）
// 迁 FormRow 后行高即控件高（垂直居中差恒 0），行 y 与控件 y 合一：
inline float logDropdownOffsetY() { return logRow1LabelY(); }  // 100% = 68
// 编辑器字号卡 FormRow 行 y：与日志卡同口径的内容起始锚（100% = 68）。
inline float editorFontRowY() { return roundFs(68.0f); }  // 100% = 68
// 行内 hint 迁「控件行下方第二行」的行 y（UAT3 多列分栏：窄列行内尾注放不下）。
// 编辑器字号卡与日志卡同口径：hint 顶 = 控件行 y + 行高 + 行距（100% = 68+36+6 = 110）。
inline float hintRowBelowY(float rowY) {
    return rowY + logFieldHeight() + roundFs(6.0f);
}
// ── 开机自启动行（编辑器字号卡内第二段，UAT6；几何与卡高同源推导见
// kEditorFontCardHeight 注释）──
// 行盒高：roundFs(30)（85% 档 26 仍包住 44×24 字面开关——开关是字面值不随字号缩放）
inline float autostartRowHeight() { return roundFs(30.0f); }
// 开关尺寸（§4.4 微信开关口径，与模块插拔卡/同步卡同款字面值）
inline constexpr float kAutostartSwitchW = 44.0f;
inline constexpr float kAutostartSwitchH = 24.0f;
inline constexpr float kDropdownPopupGap = 8.0f;       // 字段底边与弹层间距（spacing.compact）
inline constexpr float kDropdownItemHeight = 34.0f;    // 单个菜单项高（control.menuItem）
inline constexpr float kDropdownPopupPadding = 12.0f;  // 弹层上下 padding（spacing.small × 2）
inline constexpr float kWindowBottomMargin = 16.0f;    // 窗口底边安全留白，越界 = 有裁剪风险

// 估算口径：ASCII 0.62em / 全角 1.0em（偏保守，宁可早截）。
inline constexpr float kAsciiWidthEm = 0.62f;
inline constexpr float kFullWidthEm = 1.0f;

// 下拉「谁打开着」的单一持有者：一个索引代替 7 个 bool（打开任一项自动关掉先前那个，-1 = 全关）；新增下拉在 Dropdown 加一项即可。
enum class Dropdown {
    Theme,
    Font,
    Effect,
    Retention,
    LogLevel,
    EditorFont,
    TaskbarMode,  // need:31 多显示器任务栏模式下拉
    TaskbarGlom,  // need:31 多显示器副屏按钮模式下拉
};

inline bool isDropdownOpen(int openIndex, Dropdown d) {
    return openIndex == static_cast<int>(d);
}

// 组件 onOpenChange 通道的等价语义：v=true → 独占打开（自动关掉先前那个）；v=false →
// 只有当前打开的是自己才关（避免迟到回调误关别人）。返回新的持有者索引。
inline int applyDropdownOpen(int openIndex, Dropdown d, bool v) {
    if (v) {
        return static_cast<int>(d);
    }
    return isDropdownOpen(openIndex, d) ? -1 : openIndex;
}

int nearestIndex(int value, const int* presets, int count);

// 非 token 的硬编码字号跟随全局缩放（token 字号已在 theme 层缩放，勿再包一层）。
float fs(float base);

// 代理卡带几何（need155 重设计 2026-11-08，drawProxyCard 与 proxyCardHeightFor 单一
// 来源；设计 docs/design/2026-11-07-设置通用代理卡重设计.md §2.3/§5）：三带布局——
// 带1 标题+状态胶囊（y=16、行盒 28）→ 带2 配置行（带距 12、FormRow 行高
// = logFieldHeight 36）→ 条件带3 警告染底容器（带距 10、内边距 6、行高 16、条距 2）。
// 接管行撤除（D7）：接管状态并入带1 胶囊，路径/机制说明收 tooltip。
inline float proxyBand1Y() { return roundFs(16.0f); }             // 100% = 16
inline float proxyBand1H() { return roundFs(28.0f); }             // 100% = 28
inline float proxyBand2Y() {                                      // 100% = 56
    return proxyBand1Y() + proxyBand1H() + roundFs(12.0f);
}
inline float proxyWarnBandY() {                                   // 100% = 102
    return proxyBand2Y() + logFieldHeight() + roundFs(10.0f);
}
inline float proxyWarnRowHeight() { return roundFs(16.0f); }      // 100% = 16
inline float proxyWarnRowGap() { return roundFs(2.0f); }          // 100% = 2
// 警告染底容器高 = 内边距 6×2 + n×行高 + (n−1)×条距（n ≤ 2，截断在调用方）。
inline float proxyWarnContainerH(std::size_t warnLines) {
    const float n = static_cast<float>(warnLines);
    return roundFs(6.0f) * 2.0f + n * proxyWarnRowHeight() +
           (warnLines > 1 ? (n - 1.0f) * proxyWarnRowGap() : 0.0f);
}
// 卡高（100% 档 0/1/2 条警告 = 108/146/164）= 内容底沿 + 下边距（下限 16，85% 档
// roundFs(16)=14 不满足下边距 ≥16，同 MCP 卡口径抬底）。
inline float proxyCardHeightFor(std::size_t warnLines) {
    const float bottom =
        warnLines > 0
            ? proxyWarnBandY() + proxyWarnContainerH(warnLines)
            : proxyBand2Y() + logFieldHeight();
    return bottom + std::max(16.0f, roundFs(16.0f));
}

// MCP 配置卡行几何（drawMcpCard 与 mcpCardHeightFor 单一来源）：端口行 = FormRow
//（行高 = logFieldHeight），状态行 / 命令行依次从行盒底派生，卡高不写死——85% 档
// roundFs(16)=14 不满足下边距 ≥16，须 std::max 抬底。旧「desc 槽」口径（40+16+12=68）
// 随 #153 删说明文本退役为死区，D-12 回收：端口行 = 标题带底 38 + 12 = 50。
inline float mcpPortRowY() {
    return roundFs(16.0f) + roundFs(22.0f) + roundFs(12.0f);      // 100% = 50
}
inline float mcpStatusRowHeight() { return roundFs(18.0f); }      // 100% = 18
inline float mcpCommandRowY() {
    return mcpPortRowY() + logFieldHeight() + mcpStatusRowHeight() +
           roundFs(6.0f);
}                                                                 // 100% = 110
inline float mcpCommandRowHeight() { return roundFs(16.0f); }     // 100% = 16
inline float mcpCardHeightFor() {                                 // 100% = 142
    // 下边距下限 16：85% 档 roundFs(16) = 14，不能直接 roundFs(16)
    return mcpCommandRowY() + mcpCommandRowHeight() +
           std::max(16.0f, roundFs(16.0f));
}

// 下拉弹层向下展开是否越出窗体底边（越界 → 调用方置 openUp 向上）；cardTopY = 卡顶页面绝对 y，fieldOffsetY/fieldHeight = 字段卡内 y 与高。
bool dropdownPopupOverflows(float cardTopY, float fieldOffsetY,
                            float fieldHeight, int itemCount, float screenH);

// 日志保留档文案：0 = 永久保留，其余 "<n> 天"
std::string retentionLabel(int days);

// 文本宽度估算（保守、不依赖字体度量）：ASCII 计 kAsciiWidthEm、其余计 kFullWidthEm。
float estimatedTextWidth(const std::string& text, float fontSize);

// 单行文案适配：放不进则从左截断补 '…'（含省略号后仍不超宽）；只改显示串不改取值。
std::string fitControlLabel(const std::string& text, float availableWidth,
                            float fontSize);

// 日志行级别解析（纯函数）：从 "[timestamp] [LEVEL] ..." 格式提取第二个方括号内的级别 token，映射到 core::log::Level。levelToString 对 INFO/WARN 末尾补空格对齐宽度，token 需 trim 后再匹配。解析不出返回 nullopt。
inline std::optional<core::log::Level> logLineLevel(const std::string& line) {
    size_t first = line.find('[');
    if (first == std::string::npos) return std::nullopt;
    size_t second = line.find('[', first + 1);
    if (second == std::string::npos) return std::nullopt;
    size_t close = line.find(']', second + 1);
    if (close == std::string::npos) return std::nullopt;

    std::string token = line.substr(second + 1, close - second - 1);
    // levelToString 对 INFO/WARN 末尾补空格对齐宽度，需 trim 以防不匹配
    while (!token.empty() && token.back() == ' ') token.pop_back();
    while (!token.empty() && token.front() == ' ') token.erase(token.begin());

    if (token == "TRACE") return core::log::Level::Trace;
    if (token == "DEBUG") return core::log::Level::Debug;
    if (token == "INFO")  return core::log::Level::Info;
    if (token == "WARN")  return core::log::Level::Warn;
    if (token == "ERROR") return core::log::Level::Error;
    if (token == "FATAL") return core::log::Level::Fatal;
    return std::nullopt;
}

// 日志 tail 按最低级别过滤（纯函数）：只保留级别 ≥ minLevel 的行。解析不出级别的行保留不吞（fail-open）——日志视图吞内容比显示杂行危害大；空行与格式异常行因此一律通过。
inline std::vector<std::string> filterLogTailByLevel(
    const std::vector<std::string>& lines, core::log::Level minLevel) {
    std::vector<std::string> out;
    out.reserve(lines.size());
    for (const auto& line : lines) {
        auto lvl = logLineLevel(line);
        if (!lvl || static_cast<int>(*lvl) >= static_cast<int>(minLevel)) {
            out.push_back(line);
        }
    }
    return out;
}

} // namespace module::settings
