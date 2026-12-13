// 关于页独立模块（S3.8 UAT6.2 整改）。
// 标题左对齐 + 描述列表（标签/值层级）+ 信息分组，纯只读展示：无复制、无外链。
// 玻璃体系已退役（S6.1）。
// 平台/架构由 CMake 配置期注入宏，本文件只消费。
#include "core/component_theme.h"
#include "core/logging.h"
#include "core/module_interface.h"
#include "core/theme.h"

#include <eui/dsl_layout.h>
#include <eui/dsl_shapes.h>
#include <eui/dsl_text.h>

#include <components/scrollview.h>
#include <ui_kit/card.h>

#include <core/paths.h>
#include <platform/file_open.h>

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

// 编译期信息宏回退（CMake 注入缺失时的手工编译兜底）
#ifndef DEVDESK_VERSION
#define DEVDESK_VERSION "dev"
#endif
#ifndef DEVDESK_BUILD_TYPE
#define DEVDESK_BUILD_TYPE "?"
#endif
#ifndef DEVDESK_EUI_NEO_REV
#define DEVDESK_EUI_NEO_REV "unknown"
#endif
#ifndef DEVDESK_GIT_REV
#define DEVDESK_GIT_REV "unknown"
#endif
#ifndef DEVDESK_COMPILER
#define DEVDESK_COMPILER "unknown"
#endif
#ifndef DEVDESK_PLATFORM
#define DEVDESK_PLATFORM "unknown"
#endif
#ifndef DEVDESK_ARCH
#define DEVDESK_ARCH "unknown"
#endif
// UAT6 构建行扩展（根 CMakeLists 注入；手工编译兜底同上）
#ifndef DEVDESK_BUILD_HOST
#define DEVDESK_BUILD_HOST "unknown"
#endif
#ifndef DEVDESK_BUILD_SYSTEM
#define DEVDESK_BUILD_SYSTEM "unknown"
#endif

namespace module::about {

// 纯数字解析（前导空格忽略——__DATE__ 日域 <10 为 " 3" 形；非数字/空 → false）。
// 不用 std::stoi：异常路径与本仓库「不抛异常」约定相悖，且这里只需十进制全数字。
namespace {
bool parseAllDigits(std::string s, int& out) {
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    if (s.empty()) return false;
    int v = 0;
    for (const char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
    }
    out = v;
    return true;
}

}

// ---- 构建行纯函数（UAT6）：外部链接供 devdesk_tests 经 extern 声明单测；
// 不建头文件（本批冻结清单只开 about_module.cpp / 根 CMakeLists / 对应测试）----

// __DATE__/__TIME__ → 标准格式「年-月-日 时:分:秒」。两编译器（MSVC/GCC）的
// __DATE__ 均为 "Mmm dd yyyy"（日 <10 时日域双空格填充，如 "Oct  3 2026"）、
// __TIME__ 均为 "hh:mm:ss"。解析失败不造数据：原样返回 `date + " " + time`。
std::string formatBuildStamp(const std::string& date, const std::string& time);

// CMake 原料（根 CMakeLists 注入的 "CMAKE_SYSTEM_NAME CMAKE_SYSTEM_VERSION"，
// 如 "Windows 10.0.26200" / "Darwin 24.5.0"）→ 用户口径系统标签：
// Windows build 号（版本第三段）≥22000 → "Windows 11"、<22000 → "Windows 10"
//（缺版本号则只留系统名）；Darwin → "macOS <市场版本>"（内核号另起一行，
// 见 darwinKernelVersion）；其余系统原样。
std::string normalizeBuildSystemLabel(const std::string& raw);

// Darwin 内核版本（CMAKE_SYSTEM_VERSION）→ macOS 市场版本主版本号：
// 表驱动（Darwin 25 起 Apple 改用「同值命名」，25→26 起 +1 失效）。
// 解析不出主版本号返回 0（调用方只展示系统名）。
int darwinMajorToMacOs(const std::string& kernel);

// Darwin 内核版本号（"24.5.0"）；非 Darwin 或解析失败返回空串。
std::string darwinKernelVersion(const std::string& raw);

std::string formatBuildStamp(const std::string& date, const std::string& time) {
    // 格式前提：11 字符 "Mmm dd yyyy"（日域双空格填充）+ 8 字符 "hh:mm:ss"。
    // 解析失败不造数据：原样返回 `date + " " + time`。
    if (date.size() != 11 || time.size() != 8) {
        return date + " " + time;
    }
    // 时间 "hh:mm:ss"：分隔位 ':'、其余全数字（编译期宏恒满足；防手传错形）
    bool timeOk = time[2] == ':' && time[5] == ':';
    for (size_t i = 0; i < time.size(); ++i) {
        if (i == 2 || i == 5) continue;
        if (time[i] < '0' || time[i] > '9') timeOk = false;
    }
    if (!timeOk) return date + " " + time;
    static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr",
                                          "May", "Jun", "Jul", "Aug",
                                          "Sep", "Oct", "Nov", "Dec"};
    int month = 0;
    for (int i = 0; i < 12; ++i) {
        if (date.compare(0, 3, kMonths[i]) == 0) {
            month = i + 1;
            break;
        }
    }
    if (month == 0) return date + " " + time;
    int day = 0;
    int year = 0;
    if (!parseAllDigits(date.substr(4, 2), day) ||
        !parseAllDigits(date.substr(7, 4), year) || day < 1 || day > 31 ||
        year < 1970 || year > 2999) {
        return date + " " + time;
    }
    auto pad2 = [](int v) {
        return (v < 10 ? std::string("0") : std::string()) + std::to_string(v);
    };
    return std::to_string(year) + "-" + pad2(month) + "-" + pad2(day) + " " + time;
}

std::string normalizeBuildSystemLabel(const std::string& raw) {
    const size_t space = raw.find(' ');
    const std::string name =
        space == std::string::npos ? raw : raw.substr(0, space);
    const std::string ver =
        space == std::string::npos ? std::string() : raw.substr(space + 1);
    if (name == "Windows") {
        // ver 形如 "10.0.26200"（major.minor.build）；build ≥22000 = Windows 11。
        const size_t dot1 = ver.find('.');
        const size_t dot2 =
            dot1 == std::string::npos ? std::string::npos : ver.find('.', dot1 + 1);
        if (dot1 != std::string::npos && dot2 != std::string::npos) {
            int build = 0;
            if (parseAllDigits(ver.substr(dot2 + 1), build)) {
                if (build >= 22000) return "Windows 11";
                if (build > 0) return "Windows 10";
            }
        }
        return ver.empty() ? "Windows" : "Windows " + ver;
    }
    if (name == "Darwin") {
        // 市场版本换算：Darwin 24.5.0 → macOS 15（附内核号另起一行，见 compose）
        const int macos = darwinMajorToMacOs(ver);
        return macos > 0 ? "macOS " + std::to_string(macos) : "macOS";
    }
    return raw;
}

int darwinMajorToMacOs(const std::string& kernel) {
    const size_t dot = kernel.find('.');
    const std::string major =
        dot == std::string::npos ? kernel : kernel.substr(0, dot);
    int v = 0;
    if (!parseAllDigits(major, v) || v < 10) return 0;
    // 10.x = 10.15 旧口径（无市场版本号）；Darwin 25 起 Apple 同值命名
    //（25=macOS 26、26=27、27=27），20-24 走「+1」年代档。
    if (v >= 25) return v == 25 ? 26 : v;
    if (v >= 20) return v - 9;
    return 0;
}

std::string darwinKernelVersion(const std::string& raw) {
    const size_t space = raw.find(' ');
    const std::string name =
        space == std::string::npos ? raw : raw.substr(0, space);
    if (name != "Darwin") return std::string();
    const std::string ver =
        space == std::string::npos ? std::string() : raw.substr(space + 1);
    return ver.empty() ? std::string() : "Darwin " + ver;
}

namespace {

// 版本信息行（本模块自给，不在 settings 内维护第二份）。
std::string aboutVersionLine() {
    return std::string("v") + DEVDESK_VERSION + " · " + DEVDESK_BUILD_TYPE;
}

// 构建行（UAT6 标准格式）：`年-月-日 时:分:秒@设备名@系统`
//（如 `2026-10-21 09:32:11@E-YUNFEI-PC@Windows 11`）。
std::string aboutBuildLine() {
    return formatBuildStamp(__DATE__, __TIME__) + "@" + DEVDESK_BUILD_HOST +
           "@" + normalizeBuildSystemLabel(DEVDESK_BUILD_SYSTEM);
}

std::string aboutEuiNeoLine() {
    // EUI-NEO 仓内 vendor 目录：与 DevDesk 同一检出。rev 与「Git commit」并排时
    // 长度必须一致（走短 7 位）——同值异长会被读成两个不同版本（池 #647）。
    const std::string rev = std::string(DEVDESK_EUI_NEO_REV);
    return "rev " + (rev.size() > 7 ? rev.substr(0, 7) : rev);
}

std::string aboutPlatformLine() {
    // 用户口径系统标签：Windows build≥22000 → "Windows 11"、Darwin → "macOS 15"
    //（内核号另起一行，避免同页两个版本号含义混淆，池 #646③）；其余系统原样。
    return normalizeBuildSystemLabel(DEVDESK_BUILD_SYSTEM) + " · " +
           DEVDESK_ARCH;
}

// Darwin 内核号行（池 #646③）：与平台行同组另起一行，避免「两个版本号」混淆；
// 非 Darwin / 解析失败返回空串（compose 不建行）。
std::string aboutKernelLine() {
    return darwinKernelVersion(DEVDESK_BUILD_SYSTEM);
}

std::string aboutCppLine() {
    if (__cplusplus >= 202002L) return "C++20";
    if (__cplusplus >= 201703L) return "C++17";
    if (__cplusplus >= 201402L) return "C++14";
    return "C++11";
}

// 信息行：左标签 + 右内容。action 非空 = 该行带一个文字按钮（可交互）。
struct AboutRow {
    const char* label;
    std::string value;
    std::string action;       // 空 = 纯文本行
    std::string actionLabel;  // 文字按钮文案（"打开"）
};



} // namespace

// 行内文字按钮动作（本模块唯一交互面）：目前只有「打开第三方声明」。
void openAboutRowAction(const std::string& action);

// 第三方声明文件解析：随包落在 exe 旁（Windows 安装目录 / macOS
// Contents/MacOS）；源码树构建期回落仓库根。缺失返回空 path（调用方只记日志）。
std::filesystem::path thirdPartyNoticesPath();


class AboutModule : public ::core::Module {
public:
    ::core::PageId pageId() const override { return ::core::PageId::About; }
    std::string displayName() const override { return "关于"; }
    std::string shortName() const override { return "关于"; }
    std::string iconGlyph() const override { return eui::utf8(0xF05A); }

    void compose(eui::Ui& ui, const eui::Screen& screen) override {
        const auto& t = core::theme::current();

        // F3 关于页卡片化（设计文档 2026-11-03 §14 / 池131）。
        // 拍板更替说明：本页 2026-10-25 批J 曾拍板「彻底去卡片化」（平铺无卡），
        // 2026-11-03 按新裁决翻回容器卡，本段几何以新拍板为准。
        // B6/F-69-2：行高/组距随字号派生——行盒不缩会让放大档「组标题压首行」
        //（实测 150% 档「构建信息」与「构建时间」叠字）。
        const float kGroupHdrH = core::theme::scaled(24.0f);  // 分组标题行高
        const float kGroupGap = core::theme::scaled(24.0f);   // 组间间距（1px 分隔线居中）
        const float kRowH = core::theme::scaled(32.0f);       // 行高（S3.8#1）
        const float kFooterH = core::theme::scaled(20.0f);
        const float kTitleH = core::theme::scaled(32.0f);     // 页标题行高
        const float kLabelW = core::theme::scaled(100.0f);  // 标签列宽随字号档缩放（池 #647③）
        constexpr float kCardMaxW = 880.0f;    // 卡宽上限（2026-11-06 老板：760→880）
        constexpr float kCardPad = 16.0f;      // 卡内边距（基线卡片内边距档）
        // need357（老板「关于里的卡片内容，增加一点左边距」）：卡内容在 kCardPad
        // 之外再左缩进 8px（仅左缘；标题/滚动区/行内容统一右移，右缘不动）。
        constexpr float kContentLeftInset = 8.0f;
        // 2026-11-06 老板：卡再大一点 + 下移一点。kCardY 24→48（下移 24）；
        // 宽上限 760→880（更大）。
        constexpr float kCardY = 48.0f;

        // 信息行结构：按分组组织
        struct InfoGroup {
            const char* header;
            std::vector<AboutRow> rows;
        };
        // S3.8#3: 三组——版本信息 / 构建信息 / 许可
        InfoGroup groups[] = {
            {"版本信息", {
                {"版本", aboutVersionLine()},
                {"Git commit", DEVDESK_GIT_REV},
                {"EUI-NEO", aboutEuiNeoLine()},
            }},
            {"构建信息", {
                {"构建时间", aboutBuildLine()},
                {"编译器", DEVDESK_COMPILER},
                {"平台", aboutPlatformLine()},
                {"内核", aboutKernelLine()},
                {"C++ 标准", aboutCppLine()},
            }},
            {"许可与致谢", {
                // 与仓库根 LICENSE 一致（GPL v2）。此处曾误写 MIT License。
                {"开源协议", "GPLv2"},
                // 池 #646①：第三方组件告示随包分发，应用内此前无处可看；
                // 本行给唯一入口（点击打开文件，路径解析见 thirdPartyNoticesPath）。
                {"第三方声明", "随包分发的第三方组件与许可", "openNotices",
                 "打开"},
            }},
        };

        // 卡几何（§14）：卡宽 min(880, screenW−64)；卡 x 同轴公式 → 卡心=页心=页脚心。
        // 卡高 = 内容高 + 上下内边距 16×2，钳制不撞页脚——最小窗 640×640：
        // footerY=588、卡底 48+528=576，余 12；放大档内容超出 → 钳高后卡内滚动。
        const float pagePad = t.sizes.spacingLarge * 2.0f;  // 32
        const float availW = std::max(0.0f, screen.width - pagePad * 2.0f);
        const float cardW = std::min(kCardMaxW, availW);
        const float cardX = pagePad + (availW - cardW) * 0.5f;
        const float footerY = screen.height - pagePad - kFooterH;

        // 内容高（行盒派生公式保留）：标题+间距+三组（组头+N×行，组间 24）。
        // 100% 档 Darwin = 32+24+(24+96)+24+(24+192)+24+(24+64) = 528 → 卡高 560；
        // 非 Darwin 无内核行 = 496 → 卡高 528。
        float contentH = kTitleH + kGroupGap;
        for (const auto& g : groups) {
            for (const auto& row : g.rows) {
                if (!row.value.empty() || !row.action.empty()) {
                    contentH += kRowH;
                }
            }
            contentH += kGroupHdrH;
        }
        contentH += kGroupGap * static_cast<float>(std::size(groups) - 1);
        const float cardH = std::min(contentH + kCardPad * 2.0f,
                                     std::max(0.0f, footerY - kCardY - 24.0f));
        const float innerW =
            std::max(0.0f, cardW - kCardPad * 2.0f - kContentLeftInset);
        const float valueX = kLabelW + 16.0f;
        // 行内「打开」文字按钮（仅第三方声明行）——值列宽须先扣掉它
        const float actionW = core::theme::scaled(44.0f);
        const float contentTop = kCardY + kCardPad + kTitleH + kGroupGap;
        const float viewportH =
            std::max(0.0f, kCardY + cardH - kCardPad - contentTop);

        // 卡底板（2026-11-06 老板：补半透效果）：cardSurface 基础上降 alpha
        // （浅色 0.78），让背景透出一点、与窗材质联动；仍保留
        // radiusLarge + 1px borderDefault + 全站统一轻阴影（cardPanelColored 单源）。
        // 2026-11-18 池127 D-10：深色 0.72→0.98 对齐 glassFill 提档（流体色块在
        // 0.72 下穿卡残差 +22/255 肉眼直接可见；半透语言保留在浅色侧）。
        eui::Color aboutSurface = ui_kit::cardSurface(t);
        aboutSurface.a = t.isDark ? 0.98f : 0.78f;
        ui_kit::cardPanelColored(ui, "about.card", cardX, kCardY, cardW, cardH,
                                 t.sizes.radiusLarge, t, aboutSurface);

        // 页标题（卡内 y=卡Y+16 → 标题整体由 0 下移至 40；与 agent.title 同款：
        // fontSizeTitle 24/600（need219 §2.1 两档制，原 700 越档）、32 行高）
        ui.text("about.title")
            .position(cardX + kCardPad + kContentLeftInset, kCardY + kCardPad)
            .size(innerW, kTitleH)
            .text("关于")
            .fontSize(t.sizes.fontSizeTitle)
            .lineHeight(kTitleH)
            .fontWeight(600)
            .color(t.colors.textPrimary)
            .build();

        // 组内容：卡内滚动区（100% 档恰好装满不出滚动条；放大档钳高内滚，
        // 滚动条 overlay 悬浮、不出卡边）。分组标题/行/分隔线坐标相对滚动区
        // 原点，ID 保持 about.info.*。
        // 值列宽（含「打开」按钮占位）——滚动区 content lambda 里按 w 现推同款值
        components::scrollView(ui, "about.info.scroll")
            .position(cardX + kCardPad + kContentLeftInset, contentTop)
            .size(innerW, viewportH)
            .gap(0.0f)
            .step(kRowH)
            .theme(core::theme::componentTokensWeChat(t))
            .scrollbarOverlay(true)
            .contentKey("about.info")
            .content([&](eui::Ui& inner, float w, float) {
                // 行=流式子件（stack/裸 text），行内子件绝对定位 + ignoreLayout——
                // 池133 习语：column 对未 ignoreLayout 子元素会静默忽略 position()，
                // 裸 position 文本会被流式布局竖着堆（label/value 叠行的根源）。
                for (size_t gi = 0; gi < std::size(groups); ++gi) {
                    const auto& g = groups[gi];
                    if (gi > 0) {
                        // 组间 1px 分隔线（居中于 24 间距）：gap 占位 stack + 段内 1px 线
                        inner.stack("about.info.gap." + std::to_string(gi))
                            .size(w, kGroupGap)
                            .content([&] {
                                inner.rect("about.info.divider." +
                                           std::to_string(gi))
                                    .position(0.0f, kGroupGap * 0.5f - 0.5f)
                                    .ignoreLayout()
                                    .size(w, 1.0f)
                                    .color(t.colors.borderDefault)
                                    .build();
                            })
                            .build();
                    }
                    // 分组标题：16px/600 textPrimary（流式子件，不写 position）
                    // 2026-11-06 老板「大字下面留点空隙」：文字行高让出 8px（文字仍
                    // 顶对齐、底部留白），组标题区总高仍 kGroupHdrH 保持行盒契约
                    inner.text("about.info.group." + std::string(g.header))
                        .size(w, kGroupHdrH)
                        .text(g.header)
                        .fontSize(t.sizes.fontSizeWeChat)  // 16px
                        .lineHeight(kGroupHdrH - 8.0f)
                        .fontWeight(600)
                        .color(t.colors.textPrimary)
                        .build();

                    for (size_t i = 0; i < g.rows.size(); ++i) {
                        // 空值行不建（内核号仅 Darwin 有；Windows/Linux 页不多出一行）
                        if (g.rows[i].value.empty() && g.rows[i].action.empty()) {
                            continue;
                        }
                        // 行 stack（流式占位）+ 行内 label/value 绝对定位。
                        // ID 必须含组维度 gi：框架按 ID 去重、后建覆盖先建，仅用行下标会跨组互覆丢行
                        const std::string sid =
                            std::to_string(gi) + "." + std::to_string(i);
                        inner.stack("about.info.row." + sid)
                            .size(w, kRowH)
                            .content([&] {
                                // 左标签：12px 三级字，右对齐，随字号缩放的列宽
                                // bug157：label(12px)/value(14px) 同 lineHeight 顶对齐时
                                // 墨迹基线随字号下沉不同 → value 偏低；两列统一按墨迹盒
                                // 在同一 kRowH 行盒内垂直居中（EUI text_layout
                                // VerticalAlign::Center），保证同一水平线。
                                inner.text("about.info.label." + sid)
                                    .position(0.0f, 0.0f)
                                    .ignoreLayout()
                                    .size(kLabelW, kRowH)
                                    .text(g.rows[i].label)
                                    .fontSize(t.sizes.fontSizeSmall)  // 12px
                                    .lineHeight(kRowH)
                                    .verticalAlign(eui::VerticalAlign::Center)
                                    .color(t.colors.textTertiary)
                                    .horizontalAlign(eui::HorizontalAlign::Right)
                                    .build();

                                // 右内容：14px/600，统一 textPrimary（只读）
                                // B6/F-69-2：值列必须闭包——放大档（实测 ≥130%）构建时间行超出
                                // 值列，EUI text 默认不裁会画到卡外被硬切。
                                inner.text("about.info.value." + sid)
                                    .position(valueX, 0.0f)
                                    .ignoreLayout()
                                    .size(std::max(0.0f, w - valueX - actionW), kRowH)
                                    .text(g.rows[i].value)
                                    .fontSize(t.sizes.fontSizeBody)  // 14px
                                    .lineHeight(kRowH)
                                    .verticalAlign(eui::VerticalAlign::Center)
                                    .fontWeight(600)
                                    .maxWidth(std::max(0.0f, w - valueX - actionW))
                                    .overflow(core::TextOverflow::Ellipsis)
                                    .clip()
                                    .color(t.colors.textPrimary)
                                    .build();

                                // 行内文字按钮（仅第三方声明行有）：全卡唯一交互面
                                if (!g.rows[i].action.empty()) {
                                    inner.text("about.info.action." + sid)
                                        .position(valueX + std::max(0.0f, w - valueX - actionW), 0.0f)
                                        .ignoreLayout()
                                        .size(actionW, kRowH)
                                        .text(g.rows[i].actionLabel)
                                        .fontSize(t.sizes.fontSizeSmall)
                                        .lineHeight(kRowH)
                                        .verticalAlign(eui::VerticalAlign::Center)
                                        .color(t.colors.primaryText)
                                        .onClick([act = g.rows[i].action] {
                                            openAboutRowAction(act);
                                        })
                                        .build();
                                }
                            })
                            .build();
                    }
                }
            })
            .build();

        // 版权声明（页脚与卡天然同轴：卡心=页脚心=页面中线）。年份随构建期
        // 日期派生（池 #647④）——硬编码 2026 会在跨年失真。
        std::string copyrightYear;
        {
            int y = 0;
            if (__DATE__ && parseAllDigits(std::string(__DATE__).substr(7, 4), y)) {
                copyrightYear = std::to_string(y);
            } else {
                copyrightYear = "2026";  // 解析失败兜底（编译期宏恒可解析）
            }
        }
        ui.text("about.footer")
            .position(cardX, footerY)
            .size(cardW, kFooterH)
            .text("© " + copyrightYear + " DevDesk")
            .fontSize(core::theme::scaled(12.0f))
            .lineHeight(kFooterH)
            .color(t.colors.textTertiary)
            .horizontalAlign(eui::HorizontalAlign::Center)
            .build();
    }
};

void openAboutRowAction(const std::string& action) {
    if (action != "openNotices") return;  // 未知动作不猜、不静默
    const auto path = thirdPartyNoticesPath();
    if (path.empty()) {
        LOG_WARN("About: THIRD-PARTY-NOTICES.md 未找到（exe 旁与仓库根都没有）");
        return;
    }
    if (::platform::file_open::openPathOrUrl(path.string()).isFail()) {
        LOG_WARN("About: 打开第三方声明失败: " + path.string());
    }
}

std::filesystem::path thirdPartyNoticesPath() {
    namespace fs = std::filesystem;
    const fs::path exeDir = ::core::paths::executableDir();
    if (!exeDir.empty()) {
        std::error_code ec;
        const fs::path beside = exeDir / "THIRD-PARTY-NOTICES.md";
        if (fs::is_regular_file(beside, ec)) return beside;
    }
    // 源码树构建期回落：可执行在 build/，告示在仓库根
    const fs::path root = fs::path(__FILE__).parent_path().parent_path().parent_path();
    const fs::path inTree = root / "THIRD-PARTY-NOTICES.md";
    std::error_code ec2;
    return fs::is_regular_file(inTree, ec2) ? inTree : fs::path();
}

} // namespace module::about

extern "C" ::core::Module* create_about_module() {
    return new module::about::AboutModule();
}
