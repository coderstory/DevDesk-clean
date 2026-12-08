// splash 源码契约测试（W2a，D-11 反转后新增）。
//
// 防的事故：splash 回归极光波 shadertoy 渐变（§8 禁项 #4：大面积渐变背景）；
// 以及 splash 重新引入硬编码色字面量（W0.5 清单 W-W1~W-W3 + #15-#17）。
//
// UAT6 动态印染新增两层：①曲线行为断言——墨染时长/前沿半径/浓度包络是 splash.h
// 内联纯函数，无头直调钉曲线（时长档、单调性、终态收敛）；②接线源码断言——
// splash.cpp 只许经 inkProgress 驱动墨染、挂 md.tree.anim.driver 同款 onFrame
// 帧泵、洗染色走 wechat 令牌（禁 color(wc.primary) 回退由既有负向契约钉）。
//
// 为什么读源文件而不是跑渲染：splash 需 GL 上下文 + 2.3s 时序，无头单测活不过；
// test_main.cpp 的 fixture 恒 setSplashDisabledForTests(true) 让 drawSplashIfNeeded
// 短路返 false，跑不出 splash 路径。时序/真渲染由 probe（screenshot_probe）覆盖；
// 本文件只钉源码契约——这是唯一能在无头套件里钉住"不回归极光波 / 不回归硬编码色"的层。
#include "doctest.h"

#include <ui_kit/splash.h>  // 墨染曲线纯函数（kInkDurationSec / inkFrontFraction / inkWashAlpha）

#include <fstream>

namespace {

// 读源文件全文为字符串；失败返回空串（调用方用 DOCTEST_CHECK(!src.empty()) 接住）。
// 根定位走 test_temp::repoRoot()（doctest.h）：__FILE__ 相对形态 + ctest 的
// build/tests cwd 下，裸 __FILE__ 上溯三级会指向不存在的路径 → 全组空串假红。
std::string readSourceFile(const std::string& relPath) {
    namespace fs = std::filesystem;
    const fs::path sourceRoot = test_temp::repoRoot();
    const fs::path target = sourceRoot / relPath;
    std::ifstream in(target, std::ios::binary);
    if (!in.is_open()) return std::string{};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

// 源码契约：一源文件 × (必须含 / 必须不含) 两组字面量，表驱动。每个字面量仍是
// 一条独立断言（循环内逐条判），运行时断言执行次数与拆例时逐条相等。
struct SourceContract {
    const char* file;
    std::vector<const char*> mustHave;
    std::vector<const char*> mustNotHave;
};

} // namespace

REGISTER_TEST(splash_api_signature, "splash.h: API 签名保 drawSplashIfNeeded + setSplashDisabledForTests", {
    // 防：splash.h 接口签名被改（main.cpp 等调用方不动；API 变会断调用方编译）。
    // D-11 反转只重写 splash.cpp 实现，header 声明恒定。
    const std::string src = readSourceFile("src/ui_kit/splash.h");
    DOCTEST_CHECK(!src.empty());
    DOCTEST_CHECK(contains(src,
                   "bool drawSplashIfNeeded(eui::Ui& ui, const eui::Screen& screen);"));
    DOCTEST_CHECK(contains(src, "void setSplashDisabledForTests(bool disabled)"));
    return true;
})

REGISTER_TEST(splash_source_contracts,
              "splash: 源码契约族——wechat 令牌 / 无 shadertoy 回归 / 无硬编码色字面量 / 淡入交叉淡化接线 / 墨染接线", {
    // 每行防的事故见行内注释；整族共 27 条字面量判据（原 5 例逐条保留）。
    const SourceContract contracts[] = {
        // ① 底色 + 进度条 + 文字走 wechat 令牌（D-11 WeChat-minimal + H 批绿色印染）。
        // H 批（UAT2）：底色 background → sidebarBg（用户「绿色印染」诉求）；图标/进度条
        // 填充 primary → primaryPressed（#07C160 在微绿底 #E8F0EC 上仅 2.06:1，纯白底
        // 上限 2.39:1，浅底到不了图形 AA 3:1；#059A4C 3.16:1 ≥ 3:1）；轨道保持 surface。
        // 负向契约匹配代码级调用形态，不匹配注释里的令牌名叙述。
        {"src/ui_kit/splash.cpp",
         {"sidebarBg",          // 全屏底色（H 批绿色印染）
          "primaryPressed",     // 进度条填充 + logo 图标（AA 对比档）
          "textPrimary",        // logo 文字
          "textSecondary",      // 副标题文字
          "surface"},           // 进度条轨道
         {"color(wc.background)",   // 防底色回 background 灰（用户诉求回退）
          "color(wc.primary)"}},    // 防图标/填充回 primary #07C160（破图形 AA）
        // ② 不回归极光波 shadertoy（§8 禁项 #4 + D-11 反转）。用 "shadertoy(" 带左括号
        // 而非裸名——后者会误命中本测试允许的描述性注释；代码级调用才该被拦。
        {"src/ui_kit/splash.cpp",
         {},
         {"shadertoy(",           // EUI-NEO DSL 调用点
          "ShaderToyGraph",       // 图类型字段
          "ShaderToyError",       // 错误回调参数类型
          "splash.frag",          // shader 资产路径串
          ".frag",                // 任意 frag 资产引用
          "onCompileError",       // 编译错误回调
          ".gradient("}},         // 进度条改实色填充，禁渐变 API
        // ③ 不含硬编码色字面量（W0.5 全量 6 处）：3 处白（logo 文字/副标题/轨道，
        // 含 0.10 透明轨道变体）+ 3 处非白（#15 深蓝兜底 / #16 渐变蓝端点 / #17 渐变绿端点）。
        {"src/ui_kit/splash.cpp",
         {},
         {"Color{1.0f, 1.0f, 1.0f",             // W-W1/W-W2/W-W3
          "Color{1.0f, 1.0f, 1.0f, 0.10f}",     // 透明轨道变体
          "Color{0.02f, 0.10f, 0.20f",          // #15 深蓝兜底底色
          "Color{0.04f, 0.42f, 1.0f",           // #16 渐变蓝端点
          "Color{0.13f, 0.69f, 0.44f"}},        // #17 渐变绿端点
        // ④ 淡入 + 交叉淡化接线（#196）：头文件暴露 splashCrossfadeActive /
        // drawSplashOverlay 两件套，实现侧有淡入常量与盖顶元素命名域，compose 尾部
        // 接 drawSplashOverlay 盖顶（交叉淡化期主界面照画、splash 递减叠顶）。
        {"src/ui_kit/splash.h",
         {"bool splashCrossfadeActive();",
          "void drawSplashOverlay(eui::Ui& ui, const eui::Screen& screen);"},
         {}},
        {"src/ui_kit/splash.cpp",
         {"kFadeInSec",          // 淡入补齐（0.2s smoothstep）
          "splash.overlay",       // 盖顶阶段元素命名域
          "requestUpdate"},       // 交叉淡化期每帧驱动重绘
         {}},
        {"src/app_sidebar.cpp",
         {"ui_kit::drawSplashOverlay(ui, screen)"},   // compose 尾部盖顶
         {}},
        // ⑤ 墨染接线：防「曲线在但没接上」——inkProgress 真驱动半径/浓度，帧泵在途
        // 挂载、收敛剪除，洗染色走 primaryPressed 令牌（有机晕染噪声卫星也在令牌体系内）。
        {"src/ui_kit/splash.cpp",
         {"kInkDurationSec",                   // 进度源：elapsed 归一化驱动
          "inkFrontFraction(inkProgress)",      // 曲线经 splash.h 内联函数接线
          "inkWashAlpha(inkProgress)",
          "if (inkProgress < 1.0f)",            // 帧泵在途挂载 + 收敛剪除
          "splash.ink.anim.driver",
          ".onFrame(",
          "splash.ink.ring.",                   // 墨染元素与洗染色令牌
          "splash.ink.blob."},
         {}},
    };
    for (const auto& c : contracts) {
        const std::string src = readSourceFile(c.file);
        DOCTEST_CHECK_MESSAGE(!src.empty(), std::string(c.file) + " 读取失败");
        for (const char* needle : c.mustHave) {
            DOCTEST_CHECK_MESSAGE(contains(src, needle),
                                  std::string(c.file) + " 缺必需字面量: " + needle);
        }
        for (const char* needle : c.mustNotHave) {
            DOCTEST_CHECK_MESSAGE(!contains(src, needle),
                                  std::string(c.file) + " 含禁项字面量: " + needle);
        }
    }
    return true;
})

// ==================== UAT6 动态印染（墨染径向扩散）====================

// 墨染曲线行为断言：直调 splash.h 内联纯函数（测试缝同 header inline 先例，
// 不拉 splash.cpp.o）。防：时长档漂出用户 1~1.5s、前沿半径非单调/不达满圆、
// 浓度包络不归零（终态残留墨染 ≠ 静态底色，W 批底色断言会被动态层遮蔽）
REGISTER_TEST(splash_ink_curve, "splash.h: 墨染曲线（时长 1.2s / 半径 easeOut 单调达满 / 浓度稀释归零）", {
    // #196（2026-11-07 裁决）：splash 期间零加载工作（clue 139：模块 onStart 全部
    // 先于 splash 完成），纯常量延时压到体验最小档——总长 1.2s，墨染=总长全程播完
    //（旧 2.184s 被 1.68s 淡出截断从未播完，与日志文案一起退役）。
    DOCTEST_CHECK_EQ(ui_kit::kInkDurationSec, 1.2f);
    // 前沿半径：0 → 0、单调升、1 → 1（铺满全屏，最远角也吃到墨）
    DOCTEST_CHECK_EQ(ui_kit::inkFrontFraction(0.0f), 0.0f);
    DOCTEST_CHECK(ui_kit::inkFrontFraction(0.0f) < ui_kit::inkFrontFraction(0.25f));
    DOCTEST_CHECK(ui_kit::inkFrontFraction(0.25f) < ui_kit::inkFrontFraction(0.5f));
    DOCTEST_CHECK(ui_kit::inkFrontFraction(0.5f) < ui_kit::inkFrontFraction(0.75f));
    DOCTEST_CHECK_EQ(ui_kit::inkFrontFraction(1.0f), 1.0f);
    // easeOut 自检：前半程过 87.5%（1 − 0.5³ = 0.875）——先急速铺开再缓收
    DOCTEST_CHECK(ui_kit::inkFrontFraction(0.5f) > 0.874f);
    // 非法入参钳制（负值/超界与端点同值，不产生倒退或外抛）
    DOCTEST_CHECK_EQ(ui_kit::inkFrontFraction(-0.5f), 0.0f);
    DOCTEST_CHECK_EQ(ui_kit::inkFrontFraction(1.5f), 1.0f);
    // 浓度包络：随扩散单调摊薄、终点归零（终态=纯静态底色）、入参钳制
    DOCTEST_CHECK(ui_kit::inkWashAlpha(0.0f) > ui_kit::inkWashAlpha(0.25f));
    DOCTEST_CHECK(ui_kit::inkWashAlpha(0.25f) > ui_kit::inkWashAlpha(0.5f));
    DOCTEST_CHECK_EQ(ui_kit::inkWashAlpha(1.0f), 0.0f);
    DOCTEST_CHECK_EQ(ui_kit::inkWashAlpha(1.5f), 0.0f);
    DOCTEST_CHECK_EQ(ui_kit::inkWashAlpha(-1.0f), 1.0f);
    return true;
})
