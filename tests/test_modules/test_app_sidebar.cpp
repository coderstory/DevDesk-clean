// 侧边栏单测：sidebarCollapsed 持久化 / setSidebarCollapsed 内存态+落盘 / 无头 compose 几何 /
// 页面区原点写入 Router / 注册表变化的当帧反映。
// 跨文件前提：
//   - 配置落在 app_config 表，生产代码经 core::appDatabase() 取连接；TestEnv 必须 registerAppDb，
//     否则 store.save() 因「库未就绪」如实失败。
//   - app::setSidebarCollapsed 是进程级全局态，改动会跨用例存活，用例尾部必须复位。
//   - app::compose 只建树不排版；读任何 frame 之前必须自己调 ui.layout()，否则 frame 全是 0。
#include "doctest.h"
#include "test_support.h"

#include "app_sidebar.h"
#include "app_sidebar_internal.h"  // captionHitDecision 纯决策缝（logo 稳态让位客户区）
#include "home_anim_bridge.h"      // 本体可见性门控用例隔离首页源
#include "terminal_fullscreen_bridge.h"  // 全屏 0 宽用例：桥 handler 注入（形态同生产装配）
#include "settings_config.h"

#include "core/module_interface.h"
#include "core/router.h"
#include "core/theme.h"  // 顶部留白断言直接比 spacingXXLarge token
#include "core/window_effect_state.h"  // 侧栏底 alpha 按窗口效果档位（UAT2 B 批）

#include <eui/dsl_text.h>

#include <cmath>
#include <fstream>
#include <thread>  // need172 粒子生命期（480ms）壁钟快进
#include "frame_env.h"   // screen1600 / composePage（无头帧驱动共用）

namespace {

// 桩模块：compose 记录拿到的 Screen（内容区宽度跟随断言用）
class RecordingModule : public ::core::Module {
public:
    RecordingModule(::core::PageId page, std::string name)
        : page_(page), name_(std::move(name)) {}
    ::core::PageId pageId() const override { return page_; }
    std::string displayName() const override { return name_; }
    std::string iconGlyph() const override { return eui::utf8(0xF015); }
    void compose(eui::Ui& ui, const eui::Screen& screen) override {
        lastScreenWidth = screen.width;
        lastScreenHeight = screen.height;
        ui.text("stub." + name_).text(name_).size(120.0f, 20.0f).build();
    }

    static float lastScreenWidth;
    static float lastScreenHeight;

private:
    ::core::PageId page_;
    std::string name_;
};

float RecordingModule::lastScreenWidth = 0.0f;
float RecordingModule::lastScreenHeight = 0.0f;
// 每个用例独立的临时配置文件，统一走 test_support::tempConfigFile 工厂
constexpr const char* kCfgPrefix = "devdesk_test_sidebar_";

// 手改过的配置文本按顶层键分发成 app_config 表的各行。
// 返回 bool：doctest 断言宏自带 `return false`，void 会编译不过（-Wreturn-mismatch = -Werror）。
bool writeRawConfig(const std::string& json) {
    return test_support::seedConfigJsonRows(
        ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(),
        json);
}

// 桩 Router（Home = 当前页，compose 落到 RecordingModule）
::core::Router makeStubRouter(RecordingModule& home, RecordingModule& md) {
    ::core::Router router;
    router.registerModule(&home);
    router.registerModule(&md);
    return router;
}

bool floatEq(float a, float b) { return std::fabs(a - b) < 0.01f; }

// 子树按 id 搜节点：Element 本身没有 find()（只有 Ui::find 走全局索引），判
// 「某节点在不在某子树内」只能递归 children。
bool subtreeHasId(const ::core::dsl::Element* node, const std::string& id) {
    if (node == nullptr) return false;
    if (node->id == id) return true;
    for (const auto& child : node->children) {
        if (subtreeHasId(child.get(), id)) return true;
    }
    return false;
}

// 动态背景（UAT6 主窗活体流质）测试共用的装配：桩 Router + 可见态钉住。
// headless 下平台可见查询按「可见」降级（EnumWindows 无命中），用例按钉住值
// 锁语义，不随测试运行平台漂移。
struct FluidComposeFixture {
    RecordingModule home{::core::PageId::Home, "首页"};
    RecordingModule md{::core::PageId::Markdown, "笔记"};
    ::core::Router router;
    test_support::ScopedAppRouter scoped;
    eui::Screen screen;
    eui::Ui ui;
    int frames = 0;

    FluidComposeFixture()
        : router(makeStubRouter(home, md)), scoped(&router) {
        screen.width = 1600.0f;
        screen.height = 1000.0f;
    }

    void frame() {
        ui.begin("fluid" + std::to_string(frames++));
        app::compose(ui, screen);
        ui.end();
        // compose 只建树不排版（本文件头部前提）：读任何 frame 前必须 layout
        ui.layout(screen.width, screen.height);
    }
};

} // namespace

// macOS：内容区延伸进标题栏（FSCV）后，系统标题栏那一条（红绿灯）浮在窗口左上角，
// 内容需让出它 —— 否则压住侧栏品牌块。Windows 走自绘标题栏，自带 40px 占位。
#ifdef __APPLE__
constexpr float kExpectedBodyTop = 30.0f;
#else
constexpr float kExpectedBodyTop = 0.0f;
#endif

// 标题条元素树按平台分叉（need:140 e950c297）：macOS 钮由 EUI NSView 覆盖层渲染
// 与交互（customWindowChromeButtonsNative()=true），DSL 只画品牌文本；Windows =
// 既有 DSL 栈 + 右缘两钮。文件级 constexpr——REGISTER_TEST 宏参数内禁 #ifdef
//（-Wembedded-directive），测试体内走运行时分支。
#ifdef __APPLE__
constexpr bool kNativeTitlebarButtons = true;
#else
constexpr bool kNativeTitlebarButtons = false;
#endif

REGISTER_TEST(sidebar_config_default_and_roundtrip,
              "sidebar: sidebarCollapsed 默认 false + 存取往返", {
    test_support::TestEnv cfgDbEnv("devdesk_test_sidebar_", "sbcfg1", /*registerAppDb=*/true);
    const std::filesystem::path file = test_support::tempConfigFile(kCfgPrefix, "roundtrip");
    std::error_code ec;
    std::filesystem::remove(file, ec);

    const module::settings::SettingsStore store(::core::appDatabase());
    DOCTEST_CHECK_FALSE(store.load().sidebarCollapsed);
    module::settings::SettingsConfig cfg = store.load();
    cfg.sidebarCollapsed = true;
    DOCTEST_CHECK(store.save(cfg).isOk());
    DOCTEST_CHECK(store.load().sidebarCollapsed);
    cfg = store.load();
    cfg.sidebarCollapsed = false;
    DOCTEST_CHECK(store.save(cfg).isOk());
    DOCTEST_CHECK_FALSE(store.load().sidebarCollapsed);
    return true;
})

REGISTER_TEST(sidebar_config_legacy_missing_key,
              "sidebar: 老配置无 sidebarCollapsed 键 → 默认展开", {
    test_support::TestEnv cfgDbEnv("devdesk_test_sidebar_", "sbcfg2", /*registerAppDb=*/true);
    const std::filesystem::path file = test_support::tempConfigFile(kCfgPrefix, "legacy");
    DOCTEST_REQUIRE(writeRawConfig(R"({"theme": "light"})"));
    const module::settings::SettingsStore store(::core::appDatabase());
    DOCTEST_CHECK_FALSE(store.load().sidebarCollapsed);
    DOCTEST_REQUIRE(writeRawConfig(
        R"({"theme": "light", "sidebarCollapsed": true})"));
    DOCTEST_CHECK(store.load().sidebarCollapsed);
    return true;
})

REGISTER_TEST(sidebar_toggle_persists,
              "sidebar: setSidebarCollapsed 翻内存态并落盘（保留其他字段）", {
    test_support::TestEnv cfgDbEnv("devdesk_test_sidebar_", "sbcfg3", /*registerAppDb=*/true);
    const std::filesystem::path file = test_support::tempConfigFile(kCfgPrefix, "toggle");
    std::error_code ec;
    std::filesystem::remove(file, ec);

    // 预置一份带主题的配置，折叠切换后主题必须原样保留
    module::settings::SettingsStore store(::core::appDatabase());
    module::settings::SettingsConfig base;
    base.darkTheme = false;
    DOCTEST_CHECK(store.save(base).isOk());

    app::setSidebarCollapsed(true, true);
    DOCTEST_CHECK(app::sidebarCollapsed());
    {
        const auto cfg = store.load();
        DOCTEST_CHECK(cfg.sidebarCollapsed);
        DOCTEST_CHECK_FALSE(cfg.darkTheme);
    }

    app::setSidebarCollapsed(false, true);
    DOCTEST_CHECK_FALSE(app::sidebarCollapsed());
    DOCTEST_CHECK_FALSE(store.load().sidebarCollapsed);

    // 落盘路径为空 = 只改内存；这是启动恢复路径（配置尚未就绪时）
    app::setSidebarCollapsed(true);
    DOCTEST_CHECK(app::sidebarCollapsed());
    DOCTEST_CHECK_FALSE(store.load().sidebarCollapsed);
    // 复位：sidebarCollapsed 是进程级全局态，不还原会污染后续用例
    app::setSidebarCollapsed(false);
    return true;
})

// ── 动态背景（UAT6 主窗活体流质）──
// 锁三层：① 开关开+窗可见 → 4 层晕 + 每层 2 卫星 + onFrame 帧泵在树（正圆手法
// 与强度保守上限）；② 相位钟只在泵回调推进（dt 钳 0.1s，模态循环/休眠不跳变）；
// 「不挂泵不推进」的不可见侧见 fluid_background_gate_zero_cost。
// 晕层浓度上限（need#578 滑杆化：上限 = 滑杆满格 170% → 0.19×1.7；平台固定值
// 系数 kPlatformHaloBoost 退役，浓度全平台由滑杆值驱动 [80,170]% 默认 120%）。
constexpr float kFluidHaloAlphaCap = 0.323f;
REGISTER_TEST(fluid_background_compose_elements,
              "fluid: 开关开+窗可见 → 14 晕+卫星+帧泵在树；相位只在泵回调推进", {
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "fluidon", true);
    app::resetFluidBackgroundForTests();       // 隔离前序用例的进程级镜像
    app::setFluidWindowVisibleMode(true);      // 钉可见（语义与平台查询解耦）
    app::setFluidBackgroundEnabled(true);

    FluidComposeFixture fx;
    fx.frame();

    // 14 层晕 + 每层 3 卫星（B5 2026-11-02：kHalos 7→14，卫星总数 42）
    const int kHalos = 14;
    for (int j = 0; j < kHalos; ++j) {
        const auto* halo = fx.ui.find("app.fluid.halo." + std::to_string(j));
        DOCTEST_REQUIRE_MESSAGE(halo != nullptr, "缺晕 halo." + std::to_string(j));
        // 正圆（splash 墨染同款手法）：宽=高=2r、radius=r
        DOCTEST_CHECK(floatEq(halo->frame.width, halo->frame.height));
        DOCTEST_CHECK(floatEq(halo->radius, halo->frame.width * 0.5f));
        // kMaxAlpha 0.19（重构前 0.11 叠上半透卡面后透不出色，玻璃感失效）；
        // need578 滑杆 [80,170]% 默认 120%：halo0（j=0 无衰减）默认锚逐值钉
        // 0.19×1.2 = 0.228（off 档 haloBoost=1.0）；上限断言只防过浓（满格 170%）
        if (j == 0) {
            DOCTEST_CHECK(floatEq(halo->opacity, 0.228f));
        }
        DOCTEST_CHECK(halo->opacity <= kFluidHaloAlphaCap + 0.001f);
        // bug#263：流质是常动内容（壁钟相位帧帧漂移，签名永不重复）——retained
        // 陈旧复用窗会把可见刷新钉死在 compose/reuseFrames（10 帧窗 × 16fps pump
        // ≈1.6Hz = 老板所见「一秒一帧」）；且 EUI 语义下 reuse>0 必伴随陈旧窗
        //（rebuildAge<reuseFrames 沿用旧纹理），故常动内容必须 ==0（直绘逐帧推进，
        // bug#194 验收基线）。卫星同参，抽 j=0/b=0 代表锁一致。
        DOCTEST_CHECK(halo->retainedLayerReuseFrames == 0);
        for (int b = 0; b < 3; ++b) {
            const auto* sat = fx.ui.find("app.fluid.sat." + std::to_string(j) +
                                         "." + std::to_string(b));
            DOCTEST_CHECK(sat != nullptr);
            if (j == 0 && b == 0 && sat != nullptr) {
                DOCTEST_CHECK(sat->retainedLayerReuseFrames == 0);
            }
        }
    }
    // 数量判据：恰好 14 晕，第 15 个不存在
    DOCTEST_CHECK(fx.ui.find("app.fluid.halo." + std::to_string(kHalos)) == nullptr);
    // bug#194：树内帧泵元素退役——20Hz 出帧由自持泵线程负责（app_sidebar.cpp
    // FluidPump），树内不再有 app.fluid.anim.driver；可见门控即泵激活。
    DOCTEST_CHECK(fx.ui.find("app.fluid.anim.driver") == nullptr);
    DOCTEST_CHECK(app::fluidPumpActiveForTests());

    // 相位钟由壁钟驱动（H13 fix 不变）：泵只决定何时出帧，相位不依赖帧回调
    DOCTEST_CHECK(app::fluidPhaseSeconds() > 0.0f);

    app::resetFluidBackgroundForTests();  // 复位：进程级状态不还原会污染后续用例
    return true;
})

// 浓度滑杆驱动晕层 alpha（need#578）：写运行时镜像（setFluidBackgroundIntensity
// = 设置页 apply 回调的同一入口）→ 下一帧 halo0 峰值随乘数逐值变——钉
//「cfg → 镜像 → alpha 链」最后一环（kPlatformHaloBoost 退役后乘数全归滑杆）。
// 防的事故：alpha 链乘数漏改/回退成固定值（滑杆拖了晕层不变色）。
REGISTER_TEST(fluid_background_intensity_drives_alpha,
              "fluid: 浓度镜像 → halo alpha 逐值（170% 满格 0.323 / 80% 下限 0.152）", {
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "fluidint", true);
    app::resetFluidBackgroundForTests();
    app::setFluidWindowVisibleMode(true);
    app::setFluidBackgroundEnabled(true);

    app::setFluidBackgroundIntensity(170);   // 满格
    FluidComposeFixture fx;
    fx.frame();
    DOCTEST_REQUIRE_FIND(haloMax, fx.ui.find("app.fluid.halo.0"));
    DOCTEST_CHECK(floatEq(haloMax->opacity, 0.323f));  // 0.19 × 1.7

    app::setFluidBackgroundIntensity(80);    // 下限
    fx.frame();
    DOCTEST_REQUIRE_FIND(haloLow, fx.ui.find("app.fluid.halo.0"));
    DOCTEST_CHECK(floatEq(haloLow->opacity, 0.152f));  // 0.19 × 0.8（仍 > 旧 0.11 基线）

    app::resetFluidBackgroundForTests();  // 复位：进程级镜像不拖尾污染后续用例
    return true;
})

// 铁律门控（用户拍板：最小化/藏托盘时帧泵必须停）：不可见帧零元素零泵零推进，
// 恢复可见元素与泵回归（相位从冻结处继续）；开关关 = 同款零成本。
// 平台层的零成本第一道由 EUI 主循环保证（glfw_app_main hiddenToTray/iconified
// 两分支不跑主窗 update/compose/render），本用例锁第二道：即便 compose 被调用
//（测试直泵路径），门控也不建元素不挂泵。
REGISTER_TEST(fluid_background_gate_zero_cost,
              "fluid: 窗不可见/开关关 → 零元素零泵零推进；恢复可见继续（铁律）", {
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "fluidgate", true);
    app::resetFluidBackgroundForTests();
    app::setFluidBackgroundEnabled(true);

    FluidComposeFixture fx;

    // 不可见（最小化/藏托盘语义钉住）：整树不建（含泵）
    app::setFluidWindowVisibleMode(false);
    fx.frame();
    DOCTEST_CHECK(fx.ui.find("app.fluid.halo.0") == nullptr);
    DOCTEST_CHECK(fx.ui.find("app.fluid.sat.0.0") == nullptr);
    DOCTEST_CHECK(fx.ui.find("app.fluid.anim.driver") == nullptr);
    DOCTEST_CHECK(!app::fluidPumpActiveForTests());  // bug#194：不可见泵挂起

    // 恢复可见：元素与帧泵回归；不可见期间相位零推进（从冻结处继续）
    const float phaseFrozen = app::fluidPhaseSeconds();
    app::setFluidWindowVisibleMode(true);
    fx.frame();
    DOCTEST_CHECK(fx.ui.find("app.fluid.halo.0") != nullptr);
    DOCTEST_CHECK(app::fluidPumpActiveForTests());  // bug#194：恢复可见泵回归
    DOCTEST_CHECK(floatEq(app::fluidPhaseSeconds(), phaseFrozen));

    // 开关关：同样零成本（背景恢复静态 = 流质整体不画）
    app::setFluidBackgroundEnabled(false);
    fx.frame();
    DOCTEST_CHECK(fx.ui.find("app.fluid.halo.0") == nullptr);
    DOCTEST_CHECK(fx.ui.find("app.fluid.anim.driver") == nullptr);
    DOCTEST_CHECK(!app::fluidPumpActiveForTests());  // bug#194：开关关泵挂起

    app::resetFluidBackgroundForTests();
    return true;
})

REGISTER_TEST(fluid_background_body_hidden_gate,
              "fluid: 本体被藏（logo 坍缩/过渡期）→ 双源全关；可见后按意图恢复", {
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "fluidbody", true);
    app::resetFluidBackgroundForTests();
    app::resetFluidPumpSourcesForTests();
    home_anim::resetForTests();
    home_anim::setEnabled(false);  // 隔离首页源，只观察本体可见性这一维
    app::setFluidWindowVisibleMode(true);  // 原生可见，只有本体被藏这一项翻转
    app::setFluidBackgroundEnabled(true);
    app::setAnimBodyHiddenProbe([] { return true; });

    FluidComposeFixture fx;
    fx.frame();
    // 原生窗口可见但本体被藏：两源都不挂，且零元素
    DOCTEST_CHECK(fx.ui.find("app.fluid.halo.0") == nullptr);
    DOCTEST_CHECK(app::fluidPumpIdleForTests());
    DOCTEST_CHECK_FALSE(app::fluidPumpActiveForTests());
    DOCTEST_CHECK_FALSE(app::fluidPumpHomeSourceForTests());

    // 本体可见：按恢复时刻的播放意图重估（流质开关开 → 泵回归）
    app::setAnimBodyHiddenProbe([] { return false; });
    fx.frame();
    DOCTEST_CHECK(fx.ui.find("app.fluid.halo.0") != nullptr);
    DOCTEST_CHECK(app::fluidPumpActiveForTests());

    // 本体可见但意图关：不挂泵（意图与可见性两维独立）
    app::setFluidBackgroundEnabled(false);
    fx.frame();
    DOCTEST_CHECK_FALSE(app::fluidPumpActiveForTests());
    DOCTEST_CHECK(app::fluidPumpIdleForTests());

    app::setAnimBodyHiddenProbe({});
    app::resetFluidPumpSourcesForTests();
    app::resetFluidBackgroundForTests();
    home_anim::resetForTests();
    return true;
})

// need#558：回厂漏清泵门控两原子态（bodyHidden / visibilityForced）会把上一
// 用例的档位漏给后续用例。本用例先让真帧写入两态，再断言回厂清干净。
REGISTER_TEST(fluid_background_reset_clears_pump_gates,
              "fluid: resetFluidBackgroundForTests 回厂泵门控两态（不留跨用例）", {
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "fluidreset", true);
    app::resetFluidBackgroundForTests();
    app::resetFluidPumpSourcesForTests();
    home_anim::resetForTests();
    home_anim::setEnabled(false);                 // 隔离首页源
    app::setFluidWindowVisibleMode(true);         // 测试强制可见性档位
    app::setFluidBackgroundEnabled(true);
    app::setAnimBodyHiddenProbe([] { return true; });  // 本体被藏

    FluidComposeFixture fx;
    fx.frame();
    // 前提成立：两态确已被真帧写入（断言非空转）
    DOCTEST_CHECK_TRUE(app::fluidPumpBodyHiddenForTests());
    DOCTEST_CHECK_TRUE(app::fluidPumpVisibilityForcedForTests());

    // 回厂必须清干净——漏清即跨用例污染
    app::resetFluidBackgroundForTests();
    DOCTEST_CHECK_FALSE(app::fluidPumpBodyHiddenForTests());
    DOCTEST_CHECK_FALSE(app::fluidPumpVisibilityForcedForTests());
    DOCTEST_CHECK(app::fluidPumpIdleForTests());

    app::setAnimBodyHiddenProbe({});
    app::resetFluidPumpSourcesForTests();
    app::resetFluidBackgroundForTests();
    home_anim::resetForTests();
    return true;
})

REGISTER_TEST(sidebar_collapsed_compose,
              "sidebar: 折叠态 72px、label 隐藏、图标居中、tooltip、内容区 +136", {
    // UAT3 D-R3-1：compose 几何断言必须确定性，不随测试运行平台漂移——本文件
    // 既有用例一律钉「系统标题栏路径」（customTitlebarActive=false = macOS 实际
    // 运行态、几何与旧版一致）；自绘标题栏路径由 sidebar_custom_titlebar_compose 钉 true 专测。
    app::setCustomTitlebarMode(false);
    app::setSidebarCollapsed(true);  // 空落盘路径：不能动真实用户配置
    RecordingModule home(::core::PageId::Home, "首页");
    RecordingModule md(::core::PageId::Markdown, "笔记");
    ::core::Router router = makeStubRouter(home, md);
    test_support::ScopedAppRouter scoped(&router);

    eui::Screen screen;
    screen.width = 1600.0f;
    // 窗口高 = 侧栏局部高 1000 + 系统标题栏让位：compose 入口在 macOS 扣掉
    // kSystemTitleBarInset，不加回来侧栏局部高只有 970，底钮 y 全线偏 30
    //（同 60ca9baa 嘴窗用例的补偿口径，池128 同根因）。
    screen.height = 1000.0f + kExpectedBodyTop;
    eui::Ui ui;
    ui.begin("sidebar_collapsed");
    app::compose(ui, screen);
    ui.end();

    // 侧边栏宽 72；分隔线落在 x=71（宽 1，贴右边）
    DOCTEST_CHECK_FIND(sidebar, ui.find("app.sidebar"));
    DOCTEST_CHECK(floatEq(sidebar->width.value, 72.0f));
    DOCTEST_CHECK(floatEq(ui.find("app.sidebar.divider")->x, 71.0f));

    // brand 折叠 = 只显示居中几何 logo（图标批 2026-10-20 起 fa-laptop-code 字形退役，
    // 换 ui_kit::drawDevDeskLogo 矢量瓦，几何契约同 assets/icon.ico）。行 box 是
    // (0, 40, 72, 56)；bug165 宽×高自适应 + 折叠上限 48：W=1600→宽档 56、H=1000
    // 正常档不设限 → min=56 → 折叠钳 48——.mark 行内居中：(72-48)/2=12、(56-48)/2=4
    DOCTEST_CHECK_FIND(collapsedBrand, ui.find("app.sidebar.brand"));
    DOCTEST_CHECK_FIND(collapsedMark, ui.find("app.sidebar.brand.mark"));
    DOCTEST_CHECK(floatEq(collapsedMark->x, 12.0f));  // (72-48)/2
    DOCTEST_CHECK(floatEq(collapsedMark->y, 4.0f));   // (56-48)/2
    DOCTEST_CHECK(floatEq(collapsedMark->width.value, 48.0f));

    // 顶部留白 = spacingLarge×2(32)，与页面主区上 padding 同档（S4.2 弹性）；折叠/展开两态必须同值，
    // 否则切换时 logo 会纵向跳
    DOCTEST_CHECK(floatEq(collapsedBrand->y, 32.0f));
    DOCTEST_CHECK_FIND(firstHit, ui.find("app.sidebar.item.Home.hit"));
    // §11：导航行进滚动画布，builder y = 画布坐标（= 旧侧栏 y − navStart 116）；
    // 首行贴视口顶（offset=0）→ 画布 y=0，侧栏坐标仍 32+56+28=116
    DOCTEST_CHECK(floatEq(firstHit->y, 0.0f));

    // 折叠态不渲染 label（模块名无可视文本承载）
    DOCTEST_CHECK(ui.find("app.sidebar.item.Home.label") == nullptr);
    DOCTEST_CHECK(ui.find("app.sidebar.item.Markdown.label") == nullptr);
    // bug369（路线 B：删文档臆造描述，不实现 tooltip）：折叠态确无 tooltip 节点。
    // 此断言钉住「文档 = 实现」的一致性——将来真做 tooltip，这里先红，迫使同步改文档。
    DOCTEST_CHECK(ui.find("app.sidebar.item.Home.tip") == nullptr);

    // 图标在 72 内水平居中：(72 - 28) / 2
    DOCTEST_CHECK_FIND(icon, ui.find("app.sidebar.item.Home.icon"));
    DOCTEST_CHECK(floatEq(icon->x, 22.0f));

    // 折叠开关（2026-12-02 老板令 bug582：折叠态回 need562 前原值——need562 两态
    // 都放大是改宽了）：正常档直径 32 正圆（radius=16）、常态 1px 圆框描边、
    // 50.6 预留区内垂直居中后上提 4px：toggleY = H−50.6+9.3−4 = 954.7；折叠态
    // 水平居中：(72−32)/2=20。热区 = 绘制区外扩 4px：40×40
    DOCTEST_CHECK_FIND(toggle, ui.find("app.sidebar.toggle"));
    DOCTEST_CHECK(floatEq(toggle->x, 20.0f));
    DOCTEST_CHECK(floatEq(toggle->y, 954.7f));  // 1000 − 50.6 + 9.3 − 4
    DOCTEST_CHECK(floatEq(toggle->width.value, 32.0f));
    DOCTEST_CHECK(floatEq(toggle->height.value, 32.0f));
    DOCTEST_CHECK(floatEq(toggle->radius, 16.0f));
    DOCTEST_CHECK(floatEq(toggle->border.width, 1.0f));
    DOCTEST_CHECK(floatEq(toggle->border.color.r,
                          ::core::theme::current().colors.borderDefault.r));
    DOCTEST_REQUIRE_FIND(hot, ui.find("app.sidebar.toggle.hot"));
    DOCTEST_CHECK(floatEq(hot->x, 16.0f));  // 20 − 4
    DOCTEST_CHECK(floatEq(hot->y, 950.7f));  // 954.7 − 4
    DOCTEST_CHECK(floatEq(hot->width.value, 40.0f));  // 32 + 8
    DOCTEST_CHECK(floatEq(hot->height.value, 40.0f));  // 32 + 8
    DOCTEST_CHECK(hot->onClick != nullptr);  // 点击回调在热区（视觉缩小不损命中）

    // 模块内容区宽度跟随侧边栏实际占宽
    DOCTEST_CHECK(floatEq(app::pageContentWidth(1600.0f), 1528.0f));
    DOCTEST_CHECK(floatEq(RecordingModule::lastScreenWidth, 1528.0f));
    // 窗口高已加 kExpectedBodyTop → compose 扣掉让位后页面区高恰为 1000
    DOCTEST_CHECK(floatEq(RecordingModule::lastScreenHeight, 1000.0f));

    app::setSidebarCollapsed(false);  // 复位进程级全局态
    app::setCustomTitlebarMode(std::nullopt);  // 复位：跟平台走
    return true;
})

REGISTER_TEST(sidebar_fold_reserves_toggle_zone,
              "sidebar: 溢出滚到底最后一行完整可见且不进按钮预留区（141 缝 §11.6 转义）", {
    // 141 回归缝（need186 §11.6 机制转义）：旧「越线整行不画」藏行退役，改由
    // 滚动区 viewport 裁剪保障「行永不绘制进按钮预留区」，被裁行滚动触达。
    // 矮窗（body 410，极紧档起点 96.68/行高 36/行距 2）+ 8 个平铺项：
    //   contentH = 7×(36+2)−2 = 264；viewportH = 410−53.0−96.68 = 260.32 → 溢出
    //   3.68px（bug582 展开区 61.7→53.0 视口放宽 8.7，420 时溢出转负——降 10
    //   保持本用例的溢出前提），maxOffset = 3.68；滚到底
    //   最后一行（Mcp，画布 y 228..264）完整可见，可见行底 =
    //   96.68+264−3.68 = 357.0 ≤ toggle 上缘 410−53.0+9.1−4 = 362.1（不进按钮区）。
    // 下文全部 y 是**侧栏局部坐标**（compose 内部口径）。macOS 系统标题栏让位
    // 30px 在 compose 入口扣掉（kSystemTitleBarInset），窗口高要把它加回去
    //（60caabaa 双机同步口径）。
    app::setCustomTitlebarMode(false);
    app::resetSidebarGlobals();  // 折叠/分组展开/滚动 offset 回厂，不依赖前序用例
    RecordingModule home(::core::PageId::Home, "首页");
    RecordingModule md(::core::PageId::Markdown, "笔记");
    RecordingModule todo(::core::PageId::Todo, "待办");
    RecordingModule schedule(::core::PageId::Schedule, "日程");
    RecordingModule proxy(::core::PageId::ClaudeProxy, "代理");
    RecordingModule wallpaper(::core::PageId::Wallpaper, "壁纸");
    RecordingModule mcp(::core::PageId::Mcp, "MCP");
    ::core::Router router;
    router.registerModule(&home);
    router.registerModule(&md);
    router.registerModule(&todo);
    router.registerModule(&schedule);
    router.registerModule(&proxy);
    router.registerModule(&wallpaper);
    router.registerModule(&mcp);
    test_support::ScopedAppRouter scoped(&router);

    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 410.0f + kExpectedBodyTop;
    // 滚到底：offset 预置超界值 → compose 按 [0, contentH−viewportH] clamp（§11.2）
    app::setNavScrollOffsetForTests(9999.0f);
    eui::Ui ui;
    ui.begin("sidebar_fold");
    app::compose(ui, screen);
    ui.end();
    // compose 只建树不排版：读任何 frame 前必须 layout（本文件头部前提）
    ui.layout(screen.width, screen.height);

    const float contentH = 7.0f * 38.0f - 2.0f;   // 264
    const float viewportH = 410.0f - 53.0f - 96.68f;  // 260.32（展开态导航起点 96.68）

    // 藏行退役：7 行全部在树，滚动触达
    DOCTEST_REQUIRE_FIND(mcpHit, ui.find("app.sidebar.item.Mcp.hit"));
    DOCTEST_CHECK(floatEq(mcpHit->y, 228.0f));  // 画布坐标 6×38（行全保留）

    // offset clamp 收敛：9999 → 2.38 = contentH − viewportH（§11.6 建议②）
    DOCTEST_REQUIRE_FIND(nav, ui.find("app.sidebar.nav"));
    DOCTEST_CHECK(floatEq(nav->scrollOffset, 3.68f));
    DOCTEST_CHECK(floatEq(nav->scrollMaxOffset, contentH - viewportH));

    // viewport 下界锚 = H − kToggleZoneH（守卫公式转义，§11.2）。
    // 注意坐标口径：builder y 是侧栏局部坐标，frame 是窗口绝对坐标（差
    // kExpectedBodyTop）——相对算术一律用 builder 值
    DOCTEST_CHECK(floatEq(nav->y, 96.68f));  // navStart（极紧档，展开态 logo 64.68）
    DOCTEST_CHECK(floatEq(nav->frame.height, viewportH));  // 260.32

    // 滚到底最后一行完整可见（画布 y 228..264，视口内 224.32..260.32 ⊆ [0,260.32]）
    DOCTEST_CHECK(mcpHit->y + 36.0f - nav->scrollOffset <= viewportH + 0.01f);
    DOCTEST_CHECK(mcpHit->y - nav->scrollOffset >= -0.01f);
    // 行永不进按钮预留区：滚到底可见内容底 ≤ toggle 上缘（141 结论保留，机制换
    // viewport）。视口裁剪下的有效判据 = 内容底 − offset：
    // 96.68+264−3.68=357.0 ≤ 钮上缘 362.1
    DOCTEST_REQUIRE_FIND(toggle, ui.find("app.sidebar.toggle"));
    DOCTEST_CHECK(floatEq(toggle->y, 362.1f));  // H−53.0+9.1−4（极紧档展开，钮 34.8）
    DOCTEST_CHECK(nav->y + contentH - nav->scrollOffset <= toggle->y + 0.01f);

    app::setNavScrollOffsetForTests(0.0f);  // offset 复位（进程级态）
    app::setCustomTitlebarMode(std::nullopt);  // 复位：跟平台走
    return true;
})

REGISTER_TEST(sidebar_expanded_compose,
              "sidebar: 展开态 200px、brand 只留居中 logo、内容区 -200", {
    app::setCustomTitlebarMode(false);
    app::setSidebarCollapsed(false);
    RecordingModule home(::core::PageId::Home, "首页");
    RecordingModule md(::core::PageId::Markdown, "笔记");
    ::core::Router router = makeStubRouter(home, md);
    test_support::ScopedAppRouter scoped(&router);

    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f + kExpectedBodyTop;  // 侧栏局部高 1000（macOS 让位补偿）
    eui::Ui ui;
    ui.begin("sidebar_expanded");
    app::compose(ui, screen);
    ui.end();

    DOCTEST_CHECK_FIND(sidebar, ui.find("app.sidebar"));
    DOCTEST_CHECK(floatEq(sidebar->width.value, 200.0f));

    // UAT3 #9 + 图标批 2026-10-20：brand 行展开态 = 折叠态同款居中几何 logo
    //（.mark 矢量瓦，同 ui_kit::drawDevDeskLogo 契约），「DevDesk」文本改由自绘
    // 标题栏承载（app.titlebar.brand）。
    // need562：logo 64.68（槽位 38.5%）；品牌块加高 80.68（=64.68+16）、
    // topPad −4=28——(200−64.68)/2=67.66、(80.68−64.68)/2=8
    DOCTEST_CHECK_FIND(brand, ui.find("app.sidebar.brand"));
    DOCTEST_CHECK(floatEq(brand->y, 28.0f));
    DOCTEST_CHECK_FIND(mark, ui.find("app.sidebar.brand.mark"));
    DOCTEST_CHECK(floatEq(mark->x, 67.66f));  // (200-64.68)/2，行内水平居中
    DOCTEST_CHECK(floatEq(mark->y, 8.0f));   // (80.68-64.68)/2，行内垂直居中
    DOCTEST_CHECK(floatEq(mark->width.value, 64.68f));
    DOCTEST_CHECK(ui.find("app.sidebar.brand.logo") == nullptr);  // 旧展开态 logo 子元素已并
    // 导航起点 28+80.68+24=132.68（logo≥56 块加高 + topPad/gap −4 补偿链）；§11 行 y 为
    // 画布坐标（−navStart），首行贴视口顶
    DOCTEST_CHECK(floatEq(ui.find("app.sidebar.item.Home.hit")->y, 0.0f));
    DOCTEST_CHECK_FIND(label, ui.find("app.sidebar.item.Home.label"));
    DOCTEST_CHECK(label->text == "首页");
    DOCTEST_CHECK_FIND(icon, ui.find("app.sidebar.item.Home.icon"));
    DOCTEST_CHECK(floatEq(icon->x, 28.0f));  // padX 16 + inset 12

    DOCTEST_CHECK(ui.find("app.sidebar.item.Home.tip") == nullptr);
    // §10.2 正常档展开（bug582 2026-12-02 老板令：钮 38.4、区 57.0）：
    // toggleY = 1000−57+9.3−4 = 948.3；水平 padX+8=24
    DOCTEST_CHECK(floatEq(ui.find("app.sidebar.toggle")->x, 24.0f));
    DOCTEST_CHECK(floatEq(ui.find("app.sidebar.toggle")->y, 948.3f));
    DOCTEST_CHECK(floatEq(app::pageContentWidth(1600.0f), 1400.0f));
    DOCTEST_CHECK(floatEq(RecordingModule::lastScreenWidth, 1400.0f));

    app::setCustomTitlebarMode(std::nullopt);  // 复位：跟平台走
    return true;
})

// 顶部留白只能作用于侧边栏**自己子树内部**。改留白位置的三种典型错误：
//   ① 把整页往下推 / 动窗口内容几何 —— ① 组断言立刻红（自绘标题栏路径的占位
//      属例外：那条路径由 sidebar_custom_titlebar_compose 专测，本用例钉 false）
//   ② 让侧边栏容器或分隔线不铺满整高 —— ② 组断言立刻红
//   ③ 给侧边栏加局部不透明底后忘了覆盖顶部留白区，露出"半透档透出桌面"的带
//      —— 侧边栏当前**没有**自己的底（底色 = 主窗口 clearColor）才天然免疫，
//      今后加底时必须连带处理留白区
REGISTER_TEST(sidebar_top_padding_stays_inside_sidebar,
              "sidebar: 顶部留白只在侧边栏内部（页面几何不变 + 无透明带）", {
    app::setCustomTitlebarMode(false);
    app::setSidebarCollapsed(false);
    RecordingModule home(::core::PageId::Home, "首页");
    RecordingModule md(::core::PageId::Markdown, "笔记");
    ::core::Router router = makeStubRouter(home, md);
    test_support::ScopedAppRouter scoped(&router);

    eui::Screen screen = test_support::screen1600();
    eui::Ui ui;
    ui.begin("sidebar_top_padding");
    app::compose(ui, screen);
    ui.end();
    ui.layout(screen.width, screen.height);  // 上面几条要读 frame，必须显式排版

    const auto* sidebar = ui.find("app.sidebar");
    const auto* page = ui.find("app.page");
    const auto* brand = ui.find("app.sidebar.brand");
    const auto* divider = ui.find("app.sidebar.divider");
    DOCTEST_REQUIRE(sidebar != nullptr);
    DOCTEST_REQUIRE(page != nullptr);
    DOCTEST_REQUIRE(brand != nullptr);
    DOCTEST_REQUIRE(divider != nullptr);

    // ① 主内容区几何：页面 y 被推下去、或窗口内容高被 titlebar 吃掉，这里立刻红
    DOCTEST_CHECK(floatEq(page->frame.x, 200.0f));
    DOCTEST_CHECK(floatEq(page->frame.y, kExpectedBodyTop));
    DOCTEST_CHECK(floatEq(page->frame.width, 1400.0f));
    DOCTEST_CHECK(floatEq(page->frame.height, 1000.0f - kExpectedBodyTop));
    // 模块拿到的页面 Screen 高仍是整窗高（不因侧边栏留白缩水）
    DOCTEST_CHECK(floatEq(RecordingModule::lastScreenWidth, 1400.0f));
    DOCTEST_CHECK(floatEq(RecordingModule::lastScreenHeight,
                          1000.0f - kExpectedBodyTop));

    // ② 侧边栏容器 / 分隔线从 y=0 起、铺满整高（留白区仍属侧边栏区域）
    DOCTEST_CHECK(floatEq(sidebar->frame.y, kExpectedBodyTop));
    DOCTEST_CHECK(floatEq(sidebar->frame.height, 1000.0f - kExpectedBodyTop));
    DOCTEST_CHECK(floatEq(divider->frame.y, kExpectedBodyTop));
    DOCTEST_CHECK(floatEq(divider->frame.height, 1000.0f - kExpectedBodyTop));

    // 留白值 = 正常档 topPad 32 −4 = 28（need171 分档常量 + bug165 logo≥56 块加
    // 高补偿；W=1600 → logo 56），且落在容器内部（0 ≤ brand.y < 首个导航项 y）
    DOCTEST_CHECK(floatEq(brand->frame.y, 28.0f + kExpectedBodyTop));
    DOCTEST_CHECK(brand->frame.y >= sidebar->frame.y);

    app::setCustomTitlebarMode(std::nullopt);  // 复位：跟平台走
    return true;
})

REGISTER_TEST(sidebar_compose_writes_page_origin,
              "sidebar: compose 每帧写入页面区原点 x（展开 200 / 折叠 72）", {
    app::setCustomTitlebarMode(false);
    RecordingModule home(::core::PageId::Home, "首页");
    RecordingModule md(::core::PageId::Markdown, "笔记");
    ::core::Router router = makeStubRouter(home, md);
    test_support::ScopedAppRouter scoped(&router);

    eui::Screen screen = test_support::screen1600();

    // 原点 = 侧边栏占宽；模块把窗口坐标换算成页面坐标时减本值。
    // compose 不写入 → 右键菜单整体右移一个侧边栏宽，跑进右侧详情区。
    app::setSidebarCollapsed(false);
    {
        eui::Ui ui;
        ui.begin("page_origin_expanded");
        app::compose(ui, screen);
        ui.end();
    }
    DOCTEST_CHECK(floatEq(router.pageOriginX(), 200.0f));

    // 折叠态原点随侧边栏收窄
    app::setSidebarCollapsed(true);
    {
        eui::Ui ui;
        ui.begin("page_origin_collapsed");
        app::compose(ui, screen);
        ui.end();
    }
    DOCTEST_CHECK(floatEq(router.pageOriginX(), 72.0f));

    // 未接入 app 布局的 Router：默认 0 = 模块侧换算无偏移
    ::core::Router fresh;
    DOCTEST_CHECK(floatEq(fresh.pageOriginX(), 0.0f));

    app::setSidebarCollapsed(false);  // 复位进程级全局态
    app::setCustomTitlebarMode(std::nullopt);  // 复位：跟平台走
    return true;
})

// 侧栏注册表响应族：①注册/反注册后 compose 当帧反映（活门控）；②乱序注册仍按表序
// 排位（Wallpaper y=88 / Home 0 / Markdown 44）。两例共用同一 sidebar compose 壳
//（RecordingModule + 真 Router + ScopedAppRouter）→ 合并到一例，逐步骤判据保留。
// 反重构：②的乱序形态不能省——①的注册序恰好等于表序，若 registerModule 退回 push_back
// 追加语义，①测不出（唯一区别在②）。
REGISTER_TEST(sidebar_registration_order_family,
              "sidebar: 注册表响应族——反注册当帧消失/再注册回位 + 乱序注册仍表序（Wallpaper 回末位）", {
    app::setCustomTitlebarMode(false);
    app::setSidebarCollapsed(false);
    eui::Screen screen = test_support::screen1600();

    // ① 活门控：home/md/wallpaper 按表序注册 → 反注册 → 再注册，每步当帧生效
    {
        RecordingModule home(::core::PageId::Home, "首页");
        RecordingModule md(::core::PageId::Markdown, "笔记");
        RecordingModule wallpaper(::core::PageId::Wallpaper, "壁纸");
        ::core::Router router;
        router.registerModule(&home);
        router.registerModule(&md);
        router.registerModule(&wallpaper);
        test_support::ScopedAppRouter scoped(&router);

        // 基础 id（"app.sidebar.item." + pageIdToString(page)）自身不构成元素，
        // 直接 find 必为空；元素本体是 .hit/.icon/.label 三个。
        // 注册态：Wallpaper 排在 Home/Markdown 之后，y = 116 + 2×(40+4)
        {
            eui::Ui ui;
            ui.begin("live_toggle_on");
            app::compose(ui, screen);
            ui.end();
            DOCTEST_REQUIRE_FIND(wallpaperHit, ui.find("app.sidebar.item.Wallpaper.hit"));
            DOCTEST_CHECK(floatEq(wallpaperHit->y, 88.0f));  // 画布坐标 2×44（侧栏 116+88=204）
            DOCTEST_REQUIRE_FIND(wallpaperLabel, ui.find("app.sidebar.item.Wallpaper.label"));
            DOCTEST_CHECK(wallpaperLabel->text == "壁纸");
        }

        // 反注册 → 三件套全部消失，其余条目 y 原样
        router.unregisterModule(&wallpaper);
        {
            eui::Ui ui;
            ui.begin("live_toggle_off");
            app::compose(ui, screen);
            ui.end();
            DOCTEST_CHECK(ui.find("app.sidebar.item.Wallpaper.hit") == nullptr);
            DOCTEST_CHECK(ui.find("app.sidebar.item.Wallpaper.icon") == nullptr);
            DOCTEST_CHECK(ui.find("app.sidebar.item.Wallpaper.label") == nullptr);
            const auto* homeHit = ui.find("app.sidebar.item.Home.hit");
            const auto* mdHit = ui.find("app.sidebar.item.Markdown.hit");
            DOCTEST_REQUIRE(homeHit != nullptr);
            DOCTEST_REQUIRE(mdHit != nullptr);
            DOCTEST_CHECK(floatEq(homeHit->y, 0.0f));
            DOCTEST_CHECK(floatEq(mdHit->y, 44.0f));
        }

        // 再注册 → 条目回来，y 仍是 88（表序把它排在末位）
        router.registerModule(&wallpaper);
        {
            eui::Ui ui;
            ui.begin("live_toggle_re_on");
            app::compose(ui, screen);
            ui.end();
            DOCTEST_REQUIRE_FIND(wallpaperHit, ui.find("app.sidebar.item.Wallpaper.hit"));
            DOCTEST_CHECK(floatEq(wallpaperHit->y, 88.0f));
            const auto* homeHit = ui.find("app.sidebar.item.Home.hit");
            const auto* mdHit = ui.find("app.sidebar.item.Markdown.hit");
            DOCTEST_REQUIRE(homeHit != nullptr);
            DOCTEST_REQUIRE(mdHit != nullptr);
            DOCTEST_CHECK(floatEq(homeHit->y, 0.0f));
            DOCTEST_CHECK(floatEq(mdHit->y, 44.0f));
        }
    }

    // ② 表序 vs 注册序：Wallpaper 先注册也不许停在第 1 位（push_back 追加语义会红）
    {
        RecordingModule wallpaper(::core::PageId::Wallpaper, "壁纸");
        RecordingModule home(::core::PageId::Home, "首页");
        RecordingModule md(::core::PageId::Markdown, "笔记");
        ::core::Router router;
        test_support::ScopedAppRouter scoped(&router);

        // 只注册 Wallpaper → 它是唯一条目，画布 y=0（侧栏 116）
        router.registerModule(&wallpaper);
        {
            eui::Ui ui;
            ui.begin("re_register_wallpaper_only");
            app::compose(ui, screen);
            ui.end();
            DOCTEST_REQUIRE_FIND(wallpaperHit, ui.find("app.sidebar.item.Wallpaper.hit"));
            DOCTEST_CHECK(floatEq(wallpaperHit->y, 0.0f));
        }

        // 再注册 Home、Markdown → 插到 Wallpaper 前面，Wallpaper 挤到 y=88
        router.registerModule(&home);
        router.registerModule(&md);
        {
            eui::Ui ui;
            ui.begin("re_register_after_backfill");
            app::compose(ui, screen);
            ui.end();
            const auto* homeHit = ui.find("app.sidebar.item.Home.hit");
            const auto* mdHit = ui.find("app.sidebar.item.Markdown.hit");
            const auto* wallpaperHit = ui.find("app.sidebar.item.Wallpaper.hit");
            DOCTEST_REQUIRE(homeHit != nullptr);
            DOCTEST_REQUIRE(mdHit != nullptr);
            DOCTEST_REQUIRE(wallpaperHit != nullptr);
            DOCTEST_CHECK(floatEq(homeHit->y, 0.0f));
            DOCTEST_CHECK(floatEq(mdHit->y, 44.0f));
            DOCTEST_CHECK(floatEq(wallpaperHit->y, 88.0f));
        }

        // unregister → 再 register：y 仍 88（表序位由 pageId 决定，不受反复开关影响）
        router.unregisterModule(&wallpaper);
        router.registerModule(&wallpaper);
        {
            eui::Ui ui;
            ui.begin("re_register_off_on");
            app::compose(ui, screen);
            ui.end();
            DOCTEST_REQUIRE_FIND(wallpaperHit, ui.find("app.sidebar.item.Wallpaper.hit"));
            DOCTEST_CHECK(floatEq(wallpaperHit->y, 88.0f));
            DOCTEST_REQUIRE_FIND(homeHit, ui.find("app.sidebar.item.Home.hit"));
            DOCTEST_CHECK(floatEq(homeHit->y, 0.0f));
        }
    }

    app::setSidebarCollapsed(false);  // 还原，不污染后续用例
    app::setCustomTitlebarMode(std::nullopt);  // 复位：跟平台走
    return true;
})

// W3 导航壳整改：侧栏底色 + work/system 分组 + 组间 divider + active SelectionBar。
// 钉 §4.8 几何契约：work 组在前、system 组在后、组间 divider 在两组之间（仅当两组都非空）。
// 钉 §4.3 active 态视觉：SelectionBar 三件套（.sel.bg/.sel.accent/.sel.text）渲染在 active 项。
REGISTER_TEST(sidebar_w3_grouping_and_selectionbar,
              "sidebar: W3 分组(work/system) + 组间 divider + active SelectionBar (sec 4.8 + 4.3)", {
    app::setCustomTitlebarMode(false);
    app::setSidebarCollapsed(false);
    RecordingModule home(::core::PageId::Home, "首页");
    RecordingModule settings(::core::PageId::Settings, "设置");
    RecordingModule about(::core::PageId::About, "关于");
    ::core::Router router;
    router.registerModule(&home);
    router.registerModule(&settings);
    router.registerModule(&about);
    test_support::ScopedAppRouter scoped(&router);
    router.navigateTo(::core::PageId::Home);  // 让 Home = active，验证 SelectionBar 渲染

    eui::Screen screen = test_support::screen1600();
    eui::Ui ui;
    ui.begin("sidebar_w3_grouping");
    app::compose(ui, screen);
    ui.end();

    // 侧栏底色块存在（§4.8 D-12 E1：sidebarBg 微绿灰）
    DOCTEST_CHECK(ui.find("app.sidebar.bg") != nullptr);

    // UAT2 B 批：底色 tint 的 alpha 随窗口效果档位（core::window_effect_state 单值，
    // 写口 = settings applyWindowVisuals）——off 实色 1.0 / translucent 0.5 /
    // frosted 0.15 透 backdrop；RGB 恒 sidebarBg。档位本用例内显式设定
    // （进程级单值，与执行顺序无关），尾档复位 off 不污染后续用例。
    // 不用 lambda 收 color：DOCTEST_* 宏展开含裸 return（进值返回 lambda 编译炸），
    // 且 Element 指针系 Ui 内部树节点、Ui 出作用域即悬垂——三个显式块各自持 Ui。
    {
        const auto& t = ::core::theme::current();
        // off 档：实色 1.0，RGB 恒 sidebarBg（dark 档 #0F1F18，light 档 #F0FDF7）
        core::window_effect_state::setCurrent("off");
        {
            eui::Ui fx;
            fx.begin("sidebar_w3_fx_off");
            app::compose(fx, screen);
            fx.end();
            DOCTEST_REQUIRE_FIND(bg, fx.find("app.sidebar.bg"));
            DOCTEST_CHECK(std::abs(bg->color.a - 1.0f) < 1e-3f);
            DOCTEST_CHECK(std::abs(bg->color.r - t.colors.sidebarBg.r) < 1e-3f);
            DOCTEST_CHECK(std::abs(bg->color.g - t.colors.sidebarBg.g) < 1e-3f);
            DOCTEST_CHECK(std::abs(bg->color.b - t.colors.sidebarBg.b) < 1e-3f);
        }
        // frosted 档：0.15 透 DWM backdrop（UAT6 起请求 Mica）
        core::window_effect_state::setCurrent("frosted");
        {
            eui::Ui fx;
            fx.begin("sidebar_w3_fx_frosted");
            app::compose(fx, screen);
            fx.end();
            DOCTEST_REQUIRE_FIND(bg, fx.find("app.sidebar.bg"));
            DOCTEST_CHECK(std::abs(bg->color.a - 0.15f) < 1e-3f);
        }
        // translucent 档：0.72 半透（UAT6 调值，见 window_effect_state.h）
        core::window_effect_state::setCurrent("translucent");
        {
            eui::Ui fx;
            fx.begin("sidebar_w3_fx_translucent");
            app::compose(fx, screen);
            fx.end();
            DOCTEST_REQUIRE_FIND(bg, fx.find("app.sidebar.bg"));
            DOCTEST_CHECK(std::abs(bg->color.a - 0.72f) < 1e-3f);
        }
        core::window_effect_state::setCurrent("off");  // 尾档复位
    }

    // Home（work 组、active）首行贴视口顶（画布 y=0，侧栏坐标 116）；
    // active 项应有 SelectionBar 三件套（§4.3）
    DOCTEST_REQUIRE_FIND(homeHit, ui.find("app.sidebar.item.Home.hit"));
    DOCTEST_CHECK(floatEq(homeHit->y, 0.0f));
    DOCTEST_CHECK(ui.find("app.sidebar.item.Home.sel.bg") != nullptr);
    DOCTEST_CHECK(ui.find("app.sidebar.item.Home.sel.accent") != nullptr);
    DOCTEST_CHECK(ui.find("app.sidebar.item.Home.sel.text") != nullptr);

    // active 态几何：胶囊圆角 + 3×18 竖条垂直居中，且竖条在胶囊外侧的栏边留白里
    //（原型 .nav-item.active::before 同位）。贴着胶囊左缘通高那版读作「表格行高亮」。
    {
        const auto& t = ::core::theme::current();
        const auto* selBg = ui.find("app.sidebar.item.Home.sel.bg");
        const auto* selAccent = ui.find("app.sidebar.item.Home.sel.accent");
        DOCTEST_REQUIRE(selBg != nullptr);
        DOCTEST_REQUIRE(selAccent != nullptr);
        DOCTEST_CHECK(floatEq(selBg->radius, t.sizes.radiusSmall));
        // shape 的尺寸在 width/height（SizeValue），frame 只对走过布局的文字生效
        DOCTEST_CHECK(floatEq(selAccent->width.value, 3.0f));
        DOCTEST_CHECK(floatEq(selAccent->height.value, 18.0f));
        // 垂直居中：(40 − 18) / 2 = 11
        DOCTEST_CHECK(floatEq(selAccent->y - selBg->y, 11.0f));
        // 竖条退到留白区：比胶囊左缘再左 10px
        DOCTEST_CHECK(floatEq(selAccent->x - selBg->x, -10.0f));
        // active 图标/标签统一 primaryText（primary 作 16px 图标 2.38:1，非文本对比也过不了 3:1）
        const auto* icon = ui.find("app.sidebar.item.Home.icon");
        const auto* label = ui.find("app.sidebar.item.Home.label");
        DOCTEST_REQUIRE(icon != nullptr);
        DOCTEST_REQUIRE(label != nullptr);
        // text 的颜色在 textColor（Element::color 只给 rect/image 用）
        DOCTEST_CHECK(floatEq(icon->textColor.g, t.colors.primaryText.g));
        DOCTEST_CHECK(floatEq(label->textColor.r, t.colors.primaryText.r));
        DOCTEST_CHECK(floatEq(label->textColor.g, t.colors.primaryText.g));
    }

    // bug368 方案 C（设计 §3.1/§5.2）：系统组移出滚动流，锚底独立成块。
    // 本用例 screen.height 未补 kExpectedBodyTop，侧栏局部高 = 1000 − 30(mac) = 970：
    // footerTop = 970 − 56(toggleZone) − 109(footerZone) = 805；分隔线 footerTop+8；
    // 设置行 footerTop+17、关于行 +44；全部以 nav 视口底（= footerTop）为锚做相对断言。
    // 本用例未调 ui.layout → 读 builder 几何（y/height.value），frame 全是 0
    DOCTEST_REQUIRE_FIND(w3Nav, ui.find("app.sidebar.nav"));
    const float footerTop = w3Nav->y + w3Nav->height.value;

    DOCTEST_REQUIRE_FIND(groupdiv, ui.find("app.sidebar.groupdiv"));
    DOCTEST_CHECK(floatEq(groupdiv->y, footerTop + 8.0f));
    DOCTEST_CHECK(floatEq(groupdiv->x, 16.0f));
    DOCTEST_CHECK(floatEq(groupdiv->width.value, 168.0f));  // 200 − 32
    DOCTEST_CHECK(floatEq(groupdiv->height.value, 1.0f));

    // Settings / About 不再在滚动画布坐标系里，而是侧栏局部坐标（锚底块）
    DOCTEST_REQUIRE_FIND(settingsHit, ui.find("app.sidebar.item.Settings.hit"));
    DOCTEST_CHECK(floatEq(settingsHit->y, footerTop + 17.0f));

    DOCTEST_REQUIRE_FIND(aboutHit, ui.find("app.sidebar.item.About.hit"));
    DOCTEST_CHECK(floatEq(aboutHit->y, footerTop + 61.0f));  // 17 + 40 + 4
    // 关于行底不侵入折叠钮预留区（底呼吸 8 + 让位 4）
    DOCTEST_REQUIRE_FIND(w3Toggle, ui.find("app.sidebar.toggle"));
    DOCTEST_CHECK(aboutHit->y + 40.0f <= w3Toggle->y - 4.0f + 0.01f);

    // 系统组任一行都不在滚动区视口内
    DOCTEST_CHECK(settingsHit->y >= footerTop);

    // Settings/About 是 inactive，不应有 SelectionBar（W3：active 才叠 SelectionBar）
    DOCTEST_CHECK(ui.find("app.sidebar.item.Settings.sel.bg") == nullptr);
    DOCTEST_CHECK(ui.find("app.sidebar.item.About.sel.bg") == nullptr);

    // 标签文本逐字断言（纪律：分组不换标签字面；test_app_sidebar.cpp:232/:371 文本断言不动）
    DOCTEST_CHECK(ui.find("app.sidebar.item.Settings.label")->text == "设置");
    DOCTEST_CHECK(ui.find("app.sidebar.item.About.label")->text == "关于");
    DOCTEST_CHECK(ui.find("app.sidebar.item.Home.label")->text == "首页");

    app::setSidebarCollapsed(false);  // 还原，不污染后续用例
    app::setCustomTitlebarMode(std::nullopt);  // 复位：跟平台走
    return true;
})

// W3：work-only 组无 divider（现有 Home+Markdown 测试隐式覆盖，但显式断言 groupdiv 不存在更稳）
REGISTER_TEST(sidebar_w3_no_divider_when_only_work,
              "sidebar: W3 仅 work 组时无 groupdiv（sec 4.8 分组仅两组都非空才画）", {
    app::setCustomTitlebarMode(false);
    app::setSidebarCollapsed(false);
    RecordingModule home(::core::PageId::Home, "首页");
    RecordingModule md(::core::PageId::Markdown, "笔记");
    ::core::Router router = makeStubRouter(home, md);
    test_support::ScopedAppRouter scoped(&router);

    eui::Screen screen = test_support::screen1600();
    eui::Ui ui;
    ui.begin("sidebar_w3_no_divider");
    app::compose(ui, screen);
    ui.end();

    // 无 system 组项 → 不应画 groupdiv
    DOCTEST_CHECK(ui.find("app.sidebar.groupdiv") == nullptr);
    // Markdown 画布 y=44（不被 divider 推走；侧栏坐标 44+116=160 不变）
    DOCTEST_CHECK(floatEq(ui.find("app.sidebar.item.Markdown.hit")->y, 44.0f));

    app::setSidebarCollapsed(false);
    app::setCustomTitlebarMode(std::nullopt);  // 复位：跟平台走
    return true;
})

// UAT3 D-R3-1 自绘标题栏（钉 customTitlebarActive=true = Windows 自绘壳运行态）：
// 标题条 40px 占位、根布局与页面内容同起点下移（防标题条盖内容/留缝）、品牌文本由
// 标题栏承载、两钮热区几何、命中回调逐条。系统标题栏路径（false）由上方既有用例钉住。
REGISTER_TEST(sidebar_custom_titlebar_compose,
              "sidebar: 自绘标题栏占位 40px + 标题条元素 + 命中回调 + 页面下移", {
    app::setCustomTitlebarMode(true);   // 钉自绘壳路径
    app::setSidebarCollapsed(false);
    RecordingModule home(::core::PageId::Home, "首页");
    RecordingModule md(::core::PageId::Markdown, "笔记");
    ::core::Router router = makeStubRouter(home, md);
    test_support::ScopedAppRouter scoped(&router);

    eui::Screen screen = test_support::screen1600();
    eui::Ui ui;
    ui.begin("sidebar_titlebar");
    app::compose(ui, screen);
    ui.end();
    ui.layout(screen.width, screen.height);  // frame 断言前必须显式排版

    // 标题条高 40 两端同值。元素树按平台分叉（need:140 e950c297 四轮修正）：
    // macOS = EUI NSView 覆盖层渲染钮与交互（customWindowChromeButtonsNative()=
    // true），DSL 只画品牌文本——app.titlebar 栈与钮热区 rect 不入树；
    // Windows = 既有 DSL 栈（全宽 × 40、贴 (0,0)）+ 右缘两钮（F-09 门禁零改动）
    DOCTEST_CHECK(floatEq(app::titlebarHeight(), 40.0f));
    DOCTEST_CHECK(ui.find("app.titlebar.logo") == nullptr);
    DOCTEST_CHECK(ui.find("app.titlebar.brand")->text == "DevDesk");
    DOCTEST_CHECK(floatEq(ui.find("app.titlebar.brand")->x, 16.0f));
    if constexpr (kNativeTitlebarButtons) {
        DOCTEST_CHECK(ui.find("app.titlebar") == nullptr);
        DOCTEST_CHECK(ui.find("app.titlebar.close.hit") == nullptr);
        DOCTEST_CHECK(ui.find("app.titlebar.minimize.hit") == nullptr);
    } else {
        DOCTEST_REQUIRE_FIND(bar, ui.find("app.titlebar"));
        DOCTEST_CHECK(floatEq(bar->width.value, 1600.0f));
        DOCTEST_CHECK(floatEq(bar->height.value, 40.0f));
        DOCTEST_CHECK(floatEq(bar->frame.x, 0.0f));
        DOCTEST_CHECK(floatEq(bar->frame.y, 0.0f));
        // 右：两钮从右往左 关闭 / 最小化（每钮 46 宽，wechat 风格；UAT4 最大化钮
        // 移除，只留双击路径）
        DOCTEST_CHECK(ui.find("app.titlebar.close.hit") != nullptr);
        DOCTEST_CHECK(ui.find("app.titlebar.maximize.hit") == nullptr);
        DOCTEST_CHECK(ui.find("app.titlebar.minimize.hit") != nullptr);
        DOCTEST_CHECK(floatEq(ui.find("app.titlebar.close.hit")->x, 1600.0f - 46.0f));
        DOCTEST_CHECK(floatEq(ui.find("app.titlebar.minimize.hit")->x, 1600.0f - 92.0f));
    }

    // 根布局下移 40：侧栏与页面同起点（页顶对齐侧栏顶）、页面 Screen 高 960
    const auto* sidebar = ui.find("app.sidebar");
    const auto* page = ui.find("app.page");
    DOCTEST_REQUIRE(sidebar != nullptr);
    DOCTEST_REQUIRE(page != nullptr);
    DOCTEST_CHECK(floatEq(sidebar->frame.y, 40.0f));
    DOCTEST_CHECK(floatEq(page->frame.y, 40.0f));
    DOCTEST_CHECK(floatEq(page->frame.height, 960.0f));
    DOCTEST_CHECK(floatEq(RecordingModule::lastScreenHeight, 960.0f));

    // 命中回调（窗口客户区逻辑坐标）：标题条左区拖拽；两钮热区（右缘 2×46）不
    // 拖拽；标题条下方与越界点不拖拽。边缘八向 resize 由 EUI-NEO 层自理，不经本
    // 回调。UAT4 钮区收窄后边界值随动：1508 = 1600-2×46
    DOCTEST_CHECK(app::titlebarCaptionHit({100.0f, 20.0f, 1600.0f, 1000.0f, false}));
    DOCTEST_CHECK(app::titlebarCaptionHit({1507.0f, 20.0f, 1600.0f, 1000.0f, false}));
    DOCTEST_CHECK(!app::titlebarCaptionHit({1508.0f, 20.0f, 1600.0f, 1000.0f, false}));
    DOCTEST_CHECK(!app::titlebarCaptionHit({1555.0f, 20.0f, 1600.0f, 1000.0f, false}));
    DOCTEST_CHECK(!app::titlebarCaptionHit({100.0f, 41.0f, 1600.0f, 1000.0f, false}));
    DOCTEST_CHECK(!app::titlebarCaptionHit({100.0f, -1.0f, 1600.0f, 1000.0f, false}));
    DOCTEST_CHECK(!app::titlebarCaptionHit({1601.0f, 20.0f, 1600.0f, 1000.0f, false}));

    // 系统标题栏路径（false）：无标题条元素、回调恒 false（几何由
    // sidebar_top_padding_stays_inside_sidebar 等既有用例钉，此处不重复断言）
    app::setCustomTitlebarMode(false);
    {
        eui::Ui plain;
        plain.begin("sidebar_titlebar_off");
        app::compose(plain, screen);
        plain.end();
        DOCTEST_CHECK(plain.find("app.titlebar") == nullptr);
    }
    DOCTEST_CHECK(!app::titlebarCaptionHit({100.0f, 20.0f, 1600.0f, 1000.0f, false}));

    app::setCustomTitlebarMode(std::nullopt);  // 复位：跟平台走
    app::setSidebarCollapsed(false);
    return true;
})

REGISTER_TEST(sidebar_caption_hit_logo_steady_yields_client, "caption 命中：logo 稳态任意点让位客户区（HTCAPTION 模态循环吞快速第二击）", {
    // chrome 开 + logo 稳态：原拖拽区 / logo 小窗 / 最大化一律 false
    DOCTEST_CHECK_FALSE(app::internal::captionHitDecision(true, true, {100.0f, 20.0f, 1600.0f, 1000.0f, false}));
    DOCTEST_CHECK_FALSE(app::internal::captionHitDecision(true, true, {36.0f, 36.0f, 72.0f, 72.0f, false}));
    DOCTEST_CHECK_FALSE(app::internal::captionHitDecision(true, true, {100.0f, 20.0f, 1600.0f, 1000.0f, true}));
    // 非 logo：几何口径不变（拖拽区 true / 钮热区 false / 标题条下 false）
    DOCTEST_CHECK(app::internal::captionHitDecision(true, false, {100.0f, 20.0f, 1600.0f, 1000.0f, false}));
    DOCTEST_CHECK_FALSE(app::internal::captionHitDecision(true, false, {1555.0f, 20.0f, 1600.0f, 1000.0f, false}));
    DOCTEST_CHECK_FALSE(app::internal::captionHitDecision(true, false, {100.0f, 41.0f, 1600.0f, 1000.0f, false}));
    // chrome 关：恒 false
    return !app::internal::captionHitDecision(false, false, {100.0f, 20.0f, 1600.0f, 1000.0f, false});
})

// need171（2026-11-03 设计文档 §2.2）：侧栏可用高驱动的离散三档间距——
// 正常档 H≥712（topPad 32/brandNavGap 28/行高 40/行距 4）、紧凑档 680≤H<712
//（16/16/40/4）、极紧档 H<680（12/12/36/2）。本文件用例钉 customTitlebarActive
//= false，**但 macOS 仍会扣系统标题栏让位 kSystemTitleBarInset**——窗口高必须
// 按「目标侧栏局部高 + kExpectedBodyTop」给，否则档位整体下落一档（池128 根因）。
// 导航起点连锁：正常档 W=1600 → bug165 宽档 56 → 块高 72、topPad/gap −4 → 起点 124；
// 紧凑 88 / 极紧 80。
REGISTER_TEST(sidebar_height_adaptive_tiers,
              "sidebar: 高度三档间距（H=1000 正常/H=700 紧凑/H=660 极紧）", {
    app::setCustomTitlebarMode(false);
    app::setSidebarCollapsed(false);
    RecordingModule home(::core::PageId::Home, "首页");
    RecordingModule md(::core::PageId::Markdown, "笔记");
    ::core::Router router = makeStubRouter(home, md);
    test_support::ScopedAppRouter scoped(&router);

    // 正常档：logo 64.68（槽位 38.5%，need562）→ 块高 80.68、topPad/gap −4 →
    // 起点 28+80.68+24=132.68；步进 44；钮 38.4/区 57.0（§10.2；bug582 展开态
    // 48 再缩 20%，2026-12-02 老板令）
    {
        eui::Ui ui;
        ui.begin("tier_normal");
        eui::Screen screen;
        screen.width = 1600.0f;
        screen.height = 1000.0f + kExpectedBodyTop;  // 侧栏局部高 1000
        app::compose(ui, screen);
        ui.end();
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.brand")->y, 28.0f));  // 32−4 块加高补偿
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.brand.mark")->width.value, 64.68f));  // 槽位 38.5%
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.item.Home.hit")->y, 0.0f));
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.item.Markdown.hit")->y, 44.0f));
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.toggle")->y, 948.3f));  // H−57+9.3−4
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.toggle")->width.value, 38.4f));
    }
    // 紧凑档：topPad/brandNavGap 16 → logo 64.68（槽位宽主导）→ 块加高 80.68、
    // topPad/gap −4=12 → 起点 12+80.68+12=104.68；步进仍 44；钮 34.8/区 53.0（bug582）
    {
        eui::Ui ui;
        ui.begin("tier_compact");
        eui::Screen screen;
        screen.width = 1600.0f;
        screen.height = 700.0f + kExpectedBodyTop;  // 侧栏局部高 700（紧凑档）
        app::compose(ui, screen);
        ui.end();
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.brand")->y, 12.0f));  // 16−4 块加高补偿
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.brand.mark")->width.value, 64.68f));
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.item.Home.hit")->y, 0.0f));
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.item.Markdown.hit")->y, 44.0f));
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.toggle")->y, 652.1f));  // H−53+9.1−4
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.toggle")->width.value, 34.8f));
    }
    // 极紧档：12/12/行高 36/行距 2 → 起点 96.68（8+80.68+8）、步进 38；
    // logo 64.68、钮 34.8/区 53.0（bug582）
    {
        eui::Ui ui;
        ui.begin("tier_tight");
        eui::Screen screen;
        screen.width = 1600.0f;
        screen.height = 660.0f + kExpectedBodyTop;  // 侧栏局部高 660（极紧档）
        app::compose(ui, screen);
        ui.end();
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.brand")->y, 8.0f));  // 12−4 块加高补偿
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.brand.mark")->width.value, 64.68f));
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.item.Home.hit")->y, 0.0f));
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.item.Markdown.hit")->y, 38.0f));
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.toggle")->y, 612.1f));  // H−53+9.1−4
        DOCTEST_CHECK(floatEq(ui.find("app.sidebar.toggle")->width.value, 34.8f));
    }
    app::setSidebarCollapsed(false);  // 复位进程级全局态
    app::setCustomTitlebarMode(std::nullopt);  // 复位：跟平台走
    return true;
})

// 展开态品牌 logo = 槽位可用空间的 38.5%（纯函数直测）：宽/高取小、下限 40 生效、
// 极小或为负的可用高不越界。折叠带（72px）不走本函数（恒 48）。
REGISTER_TEST(sidebar_expanded_logo_size_pure,
              "sidebar: 展开态 logo 边长纯函数 = max(40, 0.385×min(槽宽, 槽高))", {
    // 200 宽侧栏：槽位宽 = 200 − 2×padX(16) = 168，高充裕 → 宽主导（0.385×168）
    DOCTEST_CHECK(floatEq(app::expandedLogoSize(168.0f, 600.0f), 64.68f));
    // 高主导：槽位高 < 槽位宽（0.385×100=38.5 不足下限 → 兜底 40）
    DOCTEST_CHECK(floatEq(app::expandedLogoSize(168.0f, 100.0f), 40.0f));
    DOCTEST_CHECK(floatEq(app::expandedLogoSize(100.0f, 100.0f), 40.0f));
    // 下限：可用高趋零 / 为负（极矮窗预算透支）恒 40
    DOCTEST_CHECK(floatEq(app::expandedLogoSize(168.0f, 40.0f), 40.0f));
    DOCTEST_CHECK(floatEq(app::expandedLogoSize(168.0f, 0.0f), 40.0f));
    DOCTEST_CHECK(floatEq(app::expandedLogoSize(10.0f, -50.0f), 40.0f));
    DOCTEST_CHECK(app::expandedLogoSize(0.0f, 0.0f) >= 40.0f);
    return true;
})

// 展开态 logo 落位：与窗口宽无关（侧栏宽固定 → 槽位宽主导，恒 64.68）；极矮窗随
// 槽位高收缩且不侵入开关预留区；品牌块与导航不重叠；折叠态不变（48 / 块高 56 /
// topPad 32）。
REGISTER_TEST(sidebar_expanded_logo_slot_ratio,
              "sidebar: 展开态 logo = 槽位 38.5%（64.68）/ 矮窗收缩 / 折叠态 48 不变", {
    app::setCustomTitlebarMode(false);
    app::setSidebarCollapsed(false);
    RecordingModule home(::core::PageId::Home, "首页");
    RecordingModule md(::core::PageId::Markdown, "笔记");
    ::core::Router router = makeStubRouter(home, md);
    test_support::ScopedAppRouter scoped(&router);

    struct Case {
        float w;
        float h;
        float expLogo;
    };
    // 极紧档槽位高 = H − 12 − 12 − 53 − 4×36 − 16 = H − 237（bug582 展开区 53.0）
    // → 360/300 时 123 / 63
    const Case cases[] = {
        {1000.0f, 1000.0f, 64.68f},  // 正常档窄窗
        {2000.0f, 1000.0f, 64.68f},  // 正常档宽窗：不再随窗宽分档
        {1600.0f, 700.0f, 64.68f},   // 紧凑档
        {1600.0f, 600.0f, 64.68f},   // 极紧档（最小窗高 640 扣标题条）
        {1600.0f, 360.0f, 47.355f},  // 极矮：高主导 0.385×123
        {1600.0f, 300.0f, 40.0f},    // 极矮：高主导 0.385×63=24.3 不足下限、兜底 40
    };
    for (const Case& c : cases) {
        app::setSidebarCollapsed(false);
        eui::Screen screen;
        screen.width = c.w;
        screen.height = c.h + kExpectedBodyTop;
        eui::Ui ui;
        ui.begin("sidebar_expanded_logo_slot_ratio");
        app::compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);
        const auto* mark = ui.find("app.sidebar.brand.mark");
        const auto* brand = ui.find("app.sidebar.brand");
        const auto* nav = ui.find("app.sidebar.nav");
        const auto* toggle = ui.find("app.sidebar.toggle");
        DOCTEST_REQUIRE(mark != nullptr);
        DOCTEST_REQUIRE(brand != nullptr);
        DOCTEST_REQUIRE(nav != nullptr);
        DOCTEST_REQUIRE(toggle != nullptr);
        // 正方 + 行内居中
        DOCTEST_CHECK(floatEq(mark->width.value, c.expLogo));
        DOCTEST_CHECK(floatEq(mark->height.value, c.expLogo));
        DOCTEST_CHECK(floatEq(mark->x, (200.0f - c.expLogo) * 0.5f));
        // 导航起点 = 品牌块下缘 + 间距（不重叠）；导航视口不进开关预留区
        DOCTEST_CHECK(nav->frame.y >= brand->frame.y + brand->frame.height - 0.01f);
        DOCTEST_CHECK(nav->frame.y + nav->frame.height <= toggle->frame.y + 0.01f);
        // 窗高 ≥ 最小窗高时导航视口保住 4 行（行高 40 / 极紧档 36）
        if (c.h >= 600.0f) {
            DOCTEST_CHECK(nav->frame.height >=
                          4.0f * (c.h < 680.0f ? 36.0f : 40.0f) - 0.01f);
        }
    }

    // 折叠态不变：恒 48、块高 56、topPad 32、72 带内居中
    app::setSidebarCollapsed(true);
    eui::Screen screen;
    screen.width = 1800.0f;
    screen.height = 1000.0f + kExpectedBodyTop;
    eui::Ui ui;
    ui.begin("sidebar_expanded_logo_slot_ratio_folded");
    app::compose(ui, screen);
    ui.end();
    ui.layout(screen.width, screen.height);
    const auto* mark = ui.find("app.sidebar.brand.mark");
    const auto* brand = ui.find("app.sidebar.brand");
    DOCTEST_REQUIRE(mark != nullptr);
    DOCTEST_REQUIRE(brand != nullptr);
    DOCTEST_CHECK(floatEq(mark->width.value, 48.0f));
    DOCTEST_CHECK(floatEq(mark->height.value, 48.0f));
    DOCTEST_CHECK(floatEq(mark->x, (72.0f - 48.0f) * 0.5f));
    DOCTEST_CHECK(floatEq(brand->height.value, 56.0f));
    DOCTEST_CHECK(floatEq(brand->y, 32.0f));

    app::setSidebarCollapsed(false);  // 复位进程级全局态
    app::setCustomTitlebarMode(std::nullopt);  // 复位：跟平台走
    return true;
})

// need172 v3/v3.1（设计文档 §3/§5 + §12 老板 2026-11-05 两条反馈）：收缩按钮悬浮
// 样式（阴影/focus/果冻加强）+ 弥散绿粒子（1600ms/InQuad 平缓衰减/包络钳制）。
// hover/press/focus 驱动走热区（app.sidebar.toggle.hot）onHoverChanged/onPress/
// onRelease/onFocusChanged 回调手调（无头无指针，与真指针共用同一接线）。判据：
// 常态 1px borderDefault 圆框 scale 1、零粒子零泵、极淡贴地阴影（bug146 dd0f28db
// 三轮③）；hover → primaryHover
// 描边/primary 图标/primarySoftBg 底/scale 1.09 + 阴影 blur8/offsetY2 + 12 颗正圆
// 粒子（直径 4~6、opacity≤0.75 前浓后隐、中心钳包络 [3,W−3]×[foldLimit,H−3]）+
// 生命泵；生命 1600ms+延迟 ≤1760ms 自止（迸发一次不循环）；移出再进 → 重触发；
// 按压 scale 0.90 + primary 描边 + 阴影收起；focus 1.5px primary 环；折叠态粒子降档
// 仍在包络内；码点 fontSize=钮径 50%（dd0f28db）。
REGISTER_TEST(sidebar_toggle_button_states_and_particles,
              "sidebar: 收缩按钮 hover/按压/focus 态 + 粒子 v3 迸发/包络/自止/重触发", {
    app::setCustomTitlebarMode(false);
    app::resetSidebarGlobals();  // 按钮 hover/粒子态回厂（不依赖前序用例）
    RecordingModule home(::core::PageId::Home, "首页");
    RecordingModule md(::core::PageId::Markdown, "笔记");
    ::core::Router router = makeStubRouter(home, md);
    test_support::ScopedAppRouter scoped(&router);

    eui::Screen screen;
    screen.width = 1600.0f;
    // 侧栏局部高 1000（macOS 让位补偿，池128）：不加则 availH=970，粒子包络
    // foldLimit=970−57−4=909.0，与断言按 1000 算的 939.0 不符
    screen.height = 1000.0f + kExpectedBodyTop;
    const auto& colors = ::core::theme::current().colors;
    eui::Ui ui;

    // F1 常态：零粒子零泵、1px borderDefault 圆框、scale 1、透明底、码点 19.2
    ui.begin("toggle_idle");
    app::compose(ui, screen);
    ui.end();
    DOCTEST_REQUIRE_FIND(idle, ui.find("app.sidebar.toggle"));
    DOCTEST_CHECK(ui.find("app.sidebar.toggle.particle.0") == nullptr);
    DOCTEST_CHECK(ui.find("app.sidebar.toggle.particle.driver") == nullptr);
    DOCTEST_CHECK(floatEq(idle->border.width, 1.0f));
    DOCTEST_CHECK(floatEq(idle->border.color.r, colors.borderDefault.r));
    DOCTEST_CHECK(floatEq(idle->transform.scale.x, 1.0f));
    DOCTEST_CHECK(idle->color.a < 1e-3f);  // 常态透明底
    // bug146 dd0f28db 三轮③：常态也要有极淡贴地阴影（blur4/offsetY1/8%）
    DOCTEST_CHECK(idle->shadow.enabled);
    DOCTEST_CHECK(floatEq(idle->shadow.blur, 4.0f));
    DOCTEST_CHECK(floatEq(idle->shadow.offset.y, 1.0f));
    DOCTEST_REQUIRE_FIND(idleIcon, ui.find("app.sidebar.toggle.icon"));
    DOCTEST_CHECK(floatEq(idleIcon->fontSize, 19.2f));  // 码点=钮径 50%（38.4×0.5；2026-12-02 老板令：展开态 48 再缩 20%）
    DOCTEST_REQUIRE_FIND(idleHot, ui.find("app.sidebar.toggle.hot"));
    DOCTEST_CHECK(idleHot->onHoverChanged != nullptr);  // 交互回调在热区

    // hover 进入沿（热区）→ F2：hover 目标值 + 粒子起爆 + 生命泵。
    // 每颗 hash 延迟 0~80ms，先泵 120ms 确保全数起爆再计数（确定性判据）
    idleHot->onHoverChanged(true);
    ui.begin("toggle_hover");
    app::compose(ui, screen);
    ui.end();
    DOCTEST_REQUIRE_FIND(hov, ui.find("app.sidebar.toggle"));
    DOCTEST_CHECK(floatEq(hov->border.color.r, colors.primaryHover.r));
    DOCTEST_CHECK(floatEq(hov->transform.scale.x, 1.09f));  // v3.1 果冻加强
    DOCTEST_CHECK(hov->shadow.enabled);  // v3：hover 阴影浮起
    DOCTEST_CHECK(floatEq(hov->shadow.blur, 8.0f));
    DOCTEST_CHECK(floatEq(hov->shadow.offset.y, 2.0f));
    DOCTEST_REQUIRE_FIND(hovIcon, ui.find("app.sidebar.toggle.icon"));
    DOCTEST_CHECK(floatEq(hovIcon->textColor.r, colors.primary.r));
    DOCTEST_CHECK(floatEq(hov->color.g, colors.primarySoftBg.g));  // 绿底
    DOCTEST_REQUIRE(ui.find("app.sidebar.toggle.particle.driver") != nullptr);
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    ui.begin("toggle_hover_full");
    app::compose(ui, screen);
    ui.end();
    int particleCount = 0;
    for (int i = 0; i < 12; ++i) {
        const auto* p =
            ui.find("app.sidebar.toggle.particle." + std::to_string(i));
        DOCTEST_REQUIRE_MESSAGE(p != nullptr,
                                "缺粒子 " + std::to_string(i));
        ++particleCount;
        DOCTEST_CHECK(floatEq(p->width.value, p->height.value));  // 正圆
        DOCTEST_CHECK(p->width.value >= 4.0f * 0.7f - 0.01f);   // 直径 4~6（末端缩 0.7）
        DOCTEST_CHECK(p->width.value <= 6.0f + 0.01f);
        DOCTEST_CHECK(floatEq(p->radius, p->width.value * 0.5f));
        DOCTEST_CHECK(p->opacity <= 0.75f + 1e-3f);
        DOCTEST_CHECK(p->opacity > 0.0f);
        // v3 包络（§5.1）：中心钳 [3, W−3]×[foldLimit, H−3]（W=200、正常档展开
        // foldLimit=1000−57−4=939.0，bug582 展开区 57.0）——上不入导航区、
        // 左不越侧栏缘、下不出底
        const float pcx = p->x + p->width.value * 0.5f;
        const float pcy = p->y + p->height.value * 0.5f;
        DOCTEST_CHECK(pcx >= 3.0f - 0.01f);
        DOCTEST_CHECK(pcx <= 217.0f + 0.01f);
        DOCTEST_CHECK(pcy >= 939.0f - 0.01f);
        DOCTEST_CHECK(pcy <= 997.0f + 0.01f);
    }
    DOCTEST_CHECK(particleCount == 12);

    // 按压 → F3：scale 0.90 + primary 描边 + 阴影消失（贴回桌面）
    DOCTEST_REQUIRE_FIND(hotNow, ui.find("app.sidebar.toggle.hot"));
    hotNow->onPress(core::PointerEvent{}, core::Rect{});
    ui.begin("toggle_pressed");
    app::compose(ui, screen);
    ui.end();
    DOCTEST_REQUIRE_FIND(pressed, ui.find("app.sidebar.toggle"));
    DOCTEST_CHECK(floatEq(pressed->transform.scale.x, 0.90f));  // v3.1 果冻加强
    DOCTEST_CHECK(floatEq(pressed->border.color.r, colors.primary.r));
    // bug146 dd0f28db 三轮③：阴影三态 = 常态淡 / hover 加深 / pressed 收起——
    // pressed 分支优先于 hover，按压贴回桌面阴影关
    DOCTEST_CHECK(pressed->shadow.enabled == false);

    // 松开 → F4：回 hover 视觉；粒子不受按压影响（迸发一次未被重置）。
    // 松手回弹走 280ms 强 OutBack：目标从 0.90 回 1.09 时标准超调 ~10% 行程
    //（峰值 ~1.11 再回落），此处只断言终值目标，超调属 transition 曲线行为
    DOCTEST_REQUIRE_FIND(hotReleased, ui.find("app.sidebar.toggle.hot"));
    hotReleased->onRelease(core::PointerEvent{}, core::Rect{});
    ui.begin("toggle_released");
    app::compose(ui, screen);
    ui.end();
    DOCTEST_REQUIRE_FIND(released, ui.find("app.sidebar.toggle"));
    DOCTEST_CHECK(floatEq(released->transform.scale.x, 1.09f));
    DOCTEST_CHECK(ui.find("app.sidebar.toggle.particle.0") != nullptr);

    // hover 停留：生命内（~1.1s）粒子仍在（v3.1 生命 1600ms——旧 800ms 版此处
    // 已灭，此处即「太短暂」修复的回归判据）
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    ui.begin("toggle_hold_midlife");
    app::compose(ui, screen);
    ui.end();
    DOCTEST_CHECK(ui.find("app.sidebar.toggle.particle.0") != nullptr);
    DOCTEST_REQUIRE_FIND(stillHover, ui.find("app.sidebar.toggle"));
    DOCTEST_CHECK(floatEq(stillHover->transform.scale.x, 1.09f));  // hover 视觉保持

    // 超过粒子生命（1600ms+延迟 80ms ≤1760ms）→ F5：粒子自止消失、零泵
    //（不循环判据；hover 仍保持 true——若每帧重触发这里会重现粒子）
    std::this_thread::sleep_for(std::chrono::milliseconds(900));
    ui.begin("toggle_hold_after_life");
    app::compose(ui, screen);
    ui.end();
    DOCTEST_CHECK(ui.find("app.sidebar.toggle.particle.0") == nullptr);
    DOCTEST_CHECK(ui.find("app.sidebar.toggle.particle.driver") == nullptr);

    // 移出再进（false→true 沿）→ F6：粒子重新触发
    DOCTEST_REQUIRE_FIND(hotRe, ui.find("app.sidebar.toggle.hot"));
    hotRe->onHoverChanged(false);
    hotRe->onHoverChanged(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    ui.begin("toggle_re_enter");
    app::compose(ui, screen);
    ui.end();
    DOCTEST_CHECK(ui.find("app.sidebar.toggle.particle.0") != nullptr);
    DOCTEST_CHECK(ui.find("app.sidebar.toggle.particle.driver") != nullptr);

    // focus 态（v3 §3，§9-5）：热区 onFocusChanged → 1.5px primary 描边环；
    // 不染色底、不变图标色、不缩放（focus 单独成立时其余同常态）。先移出 hover
    // 再聚焦，断言 focus 单独态视觉
    DOCTEST_REQUIRE_FIND(hotFocus, ui.find("app.sidebar.toggle.hot"));
    DOCTEST_CHECK(hotFocus->onFocusChanged != nullptr);  // v3 焦点接线在热区
    hotFocus->onHoverChanged(false);
    hotFocus->onFocusChanged(true);
    ui.begin("toggle_focused");
    app::compose(ui, screen);
    ui.end();
    DOCTEST_REQUIRE_FIND(focused, ui.find("app.sidebar.toggle"));
    DOCTEST_CHECK(floatEq(focused->border.width, 1.5f));
    DOCTEST_CHECK(floatEq(focused->border.color.r, colors.primary.r));
    DOCTEST_CHECK(floatEq(focused->transform.scale.x, 1.0f));
    DOCTEST_CHECK(focused->color.a < 1e-3f);  // 不染色底
    // 失焦必须用**当前帧**热区（bug137）：Ui::begin() 每帧 roots_.clear() +
    // index_.clear()（EUI-NEO core/dsl.h:1430-1440）销毁上一帧整棵树，上文的
    // hotFocus 指针在 focused compose 后已悬垂——跨帧调悬垂元素回调即
    // std::bad_function_call。同用例其余回调点均「当帧取当帧调」，此处曾漏。
    DOCTEST_REQUIRE_FIND(hotUnfocus, ui.find("app.sidebar.toggle.hot"));
    hotUnfocus->onFocusChanged(false);
    ui.begin("toggle_unfocused");
    app::compose(ui, screen);
    ui.end();
    DOCTEST_CHECK(floatEq(ui.find("app.sidebar.toggle")->border.width, 1.0f));
    DOCTEST_CHECK(floatEq(ui.find("app.sidebar.toggle")->border.color.r,
                          colors.borderDefault.r));

    // 折叠态 hover（v3 §5：弥散降档 10~16px + 包络兜底）：粒子存在且中心仍在
    // 包络内（W=72 → x∈[3,69]；正常档折叠 foldLimit=1000−50.6−4=945.4，bug582
    // 折叠区回原 50.6）
    app::setSidebarCollapsed(true);
    DOCTEST_REQUIRE_FIND(hotFold, ui.find("app.sidebar.toggle.hot"));
    hotFold->onHoverChanged(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    ui.begin("toggle_collapsed_hover");
    app::compose(ui, screen);
    ui.end();
    int foldedParticles = 0;
    for (int i = 0; i < 12; ++i) {
        const auto* fp =
            ui.find("app.sidebar.toggle.particle." + std::to_string(i));
        if (fp == nullptr) continue;
        ++foldedParticles;
        const float fcx = fp->x + fp->width.value * 0.5f;
        const float fcy = fp->y + fp->height.value * 0.5f;
        DOCTEST_CHECK(fcx >= 3.0f - 0.01f);
        DOCTEST_CHECK(fcx <= 69.0f + 0.01f);   // W=72 −3
        DOCTEST_CHECK(fcy >= 945.4f - 0.01f);
        DOCTEST_CHECK(fcy <= 997.0f + 0.01f);
    }
    DOCTEST_CHECK(foldedParticles > 0);  // 折叠态粒子链整体工作（clue79③ 计数口径）

    // 复位：hover/focus/粒子/折叠/进程级态不还原会污染后续用例
    const auto* lastHot = ui.find("app.sidebar.toggle.hot");
    if (lastHot != nullptr && lastHot->onHoverChanged) lastHot->onHoverChanged(false);
    app::resetSidebarGlobals();  // 含折叠态/hover/focus/粒子起点回厂
    app::setCustomTitlebarMode(std::nullopt);
    return true;
})

// need186 §11.6 建议断言：①最小窗 H=680（紧凑档）收起态零滚动条（§11.7-13 前半）；
// ②H<585（极紧收起态）溢出且 offset 下界 = contentH − viewportH；④分组展开滚动条
// 出现、收起后即时消失（contentKey 重测）。
REGISTER_TEST(sidebar_nav_scroll_overflow_matrix,
              "sidebar: 滚动溢出矩阵——680 收起零滚/展开滚/收起即隐/560 offset 下界", {
    app::setCustomTitlebarMode(false);
    app::resetSidebarGlobals();  // 分组展开/滚动 offset 回厂
    // 默认 10 平铺注册（+ Settings + About 系统组，无分组）
    RecordingModule home(::core::PageId::Home, "首页");
    RecordingModule md(::core::PageId::Markdown, "笔记");
    RecordingModule todo(::core::PageId::Todo, "待办");
    RecordingModule schedule(::core::PageId::Schedule, "日程");
    RecordingModule proxy(::core::PageId::ClaudeProxy, "代理");
    RecordingModule wallpaper(::core::PageId::Wallpaper, "壁纸");
    RecordingModule mcp(::core::PageId::Mcp, "MCP");
    RecordingModule gitMod(::core::PageId::Git, "Git");
    RecordingModule terminal(::core::PageId::Terminal, "终端");
    RecordingModule settings(::core::PageId::Settings, "设置");
    RecordingModule about(::core::PageId::About, "关于");
    ::core::Router router;
    router.registerModule(&home);
    router.registerModule(&md);
    router.registerModule(&todo);
    router.registerModule(&schedule);
    router.registerModule(&proxy);
    router.registerModule(&wallpaper);
    router.registerModule(&wallpaper);
    router.registerModule(&mcp);
    router.registerModule(&gitMod);
    router.registerModule(&terminal);
    router.registerModule(&settings);
    router.registerModule(&about);
    test_support::ScopedAppRouter scoped(&router);

    // ① H=680 紧凑档：logo 64.68 → 块加高、起点 104.68；bug368 方案 C 后
    //   视口 = footerTop − navStart = (680−53−109) − 104.68 = 413.32 > 工作区
    //    contentH 392（注册行数派生同下）——bug582 展开区 53.0 视口放宽 8.7，
    //    680 档零滚动；滚动溢出面由 ② 560 档单独锁
    constexpr int kWorkRows = 9;   // 去重后的工作模块行数（导航域，不含系统组）
    {
        eui::Ui ui;
        ui.begin("scroll_680_collapsed");
        eui::Screen screen;
        screen.width = 1600.0f;
        screen.height = 680.0f + kExpectedBodyTop;  // 侧栏局部高 680（紧凑档）
        app::compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);
        DOCTEST_REQUIRE_FIND(nav, ui.find("app.sidebar.nav"));
        DOCTEST_CHECK(floatEq(nav->y, 104.68f));  // navStart（紧凑档，展开态 logo 64.68）
        DOCTEST_CHECK(floatEq(nav->frame.height, 413.32f));  // 518 − 104.68
        DOCTEST_CHECK(floatEq(nav->scrollMaxOffset, 0.0f));  // 视口 413.32 ≥ 392 不溢出
    }
    // ② H=560 极紧收起态：工作区 contentH = 9×36+8×2 = 340（行数派生同上），
    //   footerZoneH 99 → viewportH = (560−53−99) − 96.68 = 311.32 → 溢出 28.68；
    //   offset 预置超界值 → clamp 到 28.68（§11.2；预置帧跳过自动滚入保持该值）
    app::setNavScrollOffsetForTests(9999.0f);
    {
        eui::Ui ui;
        ui.begin("scroll_560_overflow");
        eui::Screen screen;
        screen.width = 1600.0f;
        screen.height = 560.0f + kExpectedBodyTop;  // 侧栏局部高 560（极紧档）
        app::compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);
        DOCTEST_REQUIRE_FIND(nav, ui.find("app.sidebar.nav"));
        DOCTEST_CHECK(floatEq(nav->y, 96.68f));  // navStart（极紧档）
        DOCTEST_CHECK(floatEq(nav->frame.height, 311.32f));  // footerTop 408 − 96.68
        // bug188：滚动条零宽（视觉全无），滚动能力保留（offset/maxOffset 下方断言）
        const auto* sb = ui.find("app.sidebar.nav.scroll");
        const auto* thumb = ui.find("app.sidebar.nav.scroll.thumb");
        DOCTEST_REQUIRE(sb != nullptr);
        DOCTEST_REQUIRE(thumb != nullptr);
        DOCTEST_CHECK(floatEq(sb->frame.width, 0.0f));
        DOCTEST_CHECK(floatEq(thumb->frame.width, 0.0f));
        const float contentHTight =
            static_cast<float>(kWorkRows * 36 + (kWorkRows - 1) * 2);
        DOCTEST_CHECK(floatEq(nav->scrollMaxOffset, contentHTight - 311.32f));
        DOCTEST_CHECK(floatEq(nav->scrollOffset, contentHTight - 311.32f));  // clamp 收敛
        // 滚到底最后一条工作行（Terminal，画布 y 304..340）完整可见
        DOCTEST_REQUIRE_FIND(lastWorkHit, ui.find("app.sidebar.item.Terminal.hit"));
        DOCTEST_CHECK(floatEq(lastWorkHit->y + 36.0f, contentHTight));  // 内容底=末行底
        // 设置/关于在锚底块里，不随滚动、不被视口裁剪
        DOCTEST_REQUIRE_FIND(aboutHit, ui.find("app.sidebar.item.About.hit"));
        DOCTEST_CHECK(aboutHit->y >= nav->y + nav->frame.height);
    }
    app::setNavScrollOffsetForTests(0.0f);  // offset 复位（进程级态）
    app::setCustomTitlebarMode(std::nullopt);  // 复位：跟平台走
    return true;
})

// 复审 P2-1（bug252 / clue92 老板终裁）：全屏 0 宽此前只有产品代码（app_sidebar.cpp
// `sidebarWidth()<=0` 整树早退）无自动化断言。终端页 toggleFullscreen 当帧打桥
//（terminal_page.h → terminal_fullscreen_bridge → main.cpp:656 装配的 handler →
// setSidebarHiddenForFullscreen 打旗标）→ 0 宽 + 侧栏整树不建——被否的 72px 折叠
// 残留形态「半截 logo」正是靠这条早退挡住的。桥默认桩 = 未装配静默丢弃，用例内
// 自行装配（lambda 形态同 main.cpp assembleTerminalBridgeNow），尾部拆桩 + 回厂。
REGISTER_TEST(sidebar_fullscreen_hidden_zero_width,
              "sidebar: 全屏旗标 → 0 宽 + 侧栏整树不建（品牌不画）；退出恢复 200", {
    app::setCustomTitlebarMode(false);
    app::resetSidebarGlobals();
    RecordingModule home(::core::PageId::Home, "首页");
    RecordingModule md(::core::PageId::Markdown, "笔记");
    ::core::Router router = makeStubRouter(home, md);
    test_support::ScopedAppRouter scoped(&router);

    app::terminal_fullscreen::setHandler(
        +[](bool collapsed) { app::setSidebarHiddenForFullscreen(collapsed); });

    // 进全屏：桥当帧打旗标 → 0 宽
    app::terminal_fullscreen::setCollapsed(true);
    DOCTEST_CHECK(floatEq(app::sidebarWidth(), 0.0f));

    // 当帧 compose：整棵侧栏子树早退（容器/品牌行/矢量瓦三层全不建）
    eui::Screen screen = test_support::screen1600();
    eui::Ui ui;
    ui.begin("sidebar_fs_hidden");
    app::compose(ui, screen);
    ui.end();
    DOCTEST_CHECK(ui.find("app.sidebar") == nullptr);
    DOCTEST_CHECK(ui.find("app.sidebar.brand") == nullptr);
    DOCTEST_CHECK(ui.find("app.sidebar.brand.mark") == nullptr);
    DOCTEST_CHECK(ui.find("app.sidebar.brand.logo") == nullptr);
    // 终端页内容区随之全宽（页宽 = windowWidth − sidebarWidth()）
    DOCTEST_CHECK(floatEq(app::pageContentWidth(1600.0f), 1600.0f));

    // 退出全屏：旗标清 + 进屏前快照（展开）恢复 → 200
    app::terminal_fullscreen::setCollapsed(false);
    DOCTEST_CHECK(floatEq(app::sidebarWidth(), 200.0f));

    // 复位（测试隔离）：桥拆回默认桩 + 进程级旗标/折叠态回厂
    app::terminal_fullscreen::setHandler(nullptr);
    app::resetSidebarGlobals();
    app::setCustomTitlebarMode(std::nullopt);  // 复位：跟平台走
    return true;
})

// bug368 方案 C（设计 docs/design/2026-11-21-sidebar-clipping-fix.md §3.1/§5.2）：
// 系统组（设置/关于）锚底成独立块——不在滚动区节点树内，且任何窗口高下常驻可见。
REGISTER_TEST(sidebar_system_group_anchored_bottom,
              "sidebar: 系统组锚底——设置/关于不入滚动画布、恒在视口之下且不越折叠钮", {
    app::setCustomTitlebarMode(false);
    app::resetSidebarGlobals();
    RecordingModule home(::core::PageId::Home, "首页");
    RecordingModule md(::core::PageId::Markdown, "笔记");
    RecordingModule mcp(::core::PageId::Mcp, "MCP");
    RecordingModule settings(::core::PageId::Settings, "设置");
    RecordingModule about(::core::PageId::About, "关于");
    ::core::Router router;
    router.registerModule(&home);
    router.registerModule(&md);
    router.registerModule(&mcp);
    router.registerModule(&settings);
    router.registerModule(&about);
    test_support::ScopedAppRouter scoped(&router);

    // 三档各验一次：正常 801 / 紧凑 700 / 极紧 660（设计 §11 验证清单 #1）
    const float kHeights[3] = {801.0f, 700.0f, 660.0f};
    for (float h : kHeights) {
        app::resetSidebarGlobals();  // 每档从干净态起（当前页 Home = 顶部）
        eui::Screen screen;
        screen.width = 1600.0f;
        screen.height = h + kExpectedBodyTop;
        eui::Ui ui;
        ui.begin("sidebar_anchored_" + std::to_string(static_cast<int>(h)));
        app::compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);

        const auto* nav = ui.find("app.sidebar.nav");
        const auto* navCanvas = ui.find("app.sidebar.nav.canvas");
        const auto* settingsHit = ui.find("app.sidebar.item.Settings.hit");
        const auto* aboutHit = ui.find("app.sidebar.item.About.hit");
        const auto* groupdiv = ui.find("app.sidebar.groupdiv");
        const auto* toggle = ui.find("app.sidebar.toggle");
        DOCTEST_REQUIRE(nav != nullptr);
        DOCTEST_REQUIRE(navCanvas != nullptr);
        DOCTEST_REQUIRE(settingsHit != nullptr);
        DOCTEST_REQUIRE(aboutHit != nullptr);
        DOCTEST_REQUIRE(groupdiv != nullptr);
        DOCTEST_REQUIRE(toggle != nullptr);

        // ① 系统行不在滚动画布子树内（锚底块画在 sidebar 上、不经 scrollView content）
        DOCTEST_CHECK(
            !subtreeHasId(navCanvas, "app.sidebar.item.Settings.hit"));
        DOCTEST_CHECK(!subtreeHasId(navCanvas, "app.sidebar.item.About.hit"));

        // ② 系统行整体在导航视口之下（不参与滚动，永不进裁剪域）
        DOCTEST_CHECK(settingsHit->y >= nav->y + nav->frame.height);
        DOCTEST_CHECK(aboutHit->y > settingsHit->y);

        // ③ 任何窗口高下设置/关于都完整可见：关于行底不碰折叠钮预留区上缘
        DOCTEST_CHECK(aboutHit->y + 40.0f <= toggle->y + 0.01f);

        // ④ 分隔线在导航视口底与设置行之间，行宽 = 行 hit 宽（收起态 168）
        DOCTEST_CHECK(groupdiv->y >= nav->y + nav->frame.height);
        DOCTEST_CHECK(groupdiv->y < settingsHit->y);
        DOCTEST_CHECK(floatEq(groupdiv->x, settingsHit->x));
        DOCTEST_CHECK(floatEq(groupdiv->width.value, settingsHit->width.value));
    }

    // ⑤ 折叠态 72（设计 §5.4）：垂直几何完全不变（footerZone 仍 109），行 hit
    //    x=16/w=40、分隔线 x=16/w=40、图标居中——系统组同样锚底
    app::resetSidebarGlobals();
    app::setSidebarCollapsed(true);
    {
        eui::Screen screen;
        screen.width = 1600.0f;
        screen.height = 801.0f + kExpectedBodyTop;
        eui::Ui ui;
        ui.begin("sidebar_anchored_collapsed");
        app::compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);

        const auto* nav = ui.find("app.sidebar.nav");
        const auto* settingsHit = ui.find("app.sidebar.item.Settings.hit");
        const auto* aboutHit = ui.find("app.sidebar.item.About.hit");
        const auto* groupdiv = ui.find("app.sidebar.groupdiv");
        const auto* toggle = ui.find("app.sidebar.toggle");
        DOCTEST_REQUIRE(nav != nullptr);
        DOCTEST_REQUIRE(settingsHit != nullptr);
        DOCTEST_REQUIRE(aboutHit != nullptr);
        DOCTEST_REQUIRE(groupdiv != nullptr);
        DOCTEST_REQUIRE(toggle != nullptr);

        // 折叠 72：行 hit x=16 w=40（与展开态同左缘、窄 40）；图标水平居中
        DOCTEST_CHECK(floatEq(settingsHit->x, 16.0f));
        DOCTEST_CHECK(floatEq(settingsHit->width.value, 40.0f));
        DOCTEST_CHECK(floatEq(groupdiv->x, 16.0f));
        DOCTEST_CHECK(floatEq(groupdiv->width.value, 40.0f));
        DOCTEST_REQUIRE_FIND(setIcon, ui.find("app.sidebar.item.Settings.icon"));
        DOCTEST_CHECK(floatEq(setIcon->x, 22.0f));  // (72 − 28) / 2
        // 折叠态不画 label
        DOCTEST_CHECK(ui.find("app.sidebar.item.Settings.label") == nullptr);

        // 垂直锚定与展开态同公式：footerTop = 801 − 50.6 − 109 = 641.4（bug582
        // 折叠区回原 50.6）
        const float footerTop = nav->y + nav->frame.height;
        DOCTEST_CHECK(floatEq(footerTop, 641.4f));
        DOCTEST_CHECK(floatEq(settingsHit->y, footerTop + 17.0f));
        DOCTEST_CHECK(floatEq(aboutHit->y, footerTop + 61.0f));
        DOCTEST_CHECK(aboutHit->y + 40.0f <= toggle->y + 0.01f);
        // chevron 折叠态落 28..44（设计 §5.4）
        DOCTEST_REQUIRE_FIND(downHit, ui.find("app.sidebar.chevron.down.hit"));
        DOCTEST_CHECK(floatEq(downHit->x, 28.0f));
        DOCTEST_CHECK(floatEq(downHit->width.value, 16.0f));
    }

    app::resetSidebarGlobals();
    app::setCustomTitlebarMode(std::nullopt);  // 复位：跟平台走
    return true;
})

// bug368 方案 C（设计 §3.2 B2）：chevron 可见性跟随 offset——顶态上箭头隐藏、
// 有下溢出时下箭头显示；滚到底后两者互换；maxOffset=0 时双隐藏。

// bug368 方案 C（设计 §3.2「自动滚入」）：路由切到视口外的行时自动滚入（上下各
// 4px 缓冲、无动画、clamp）；路由不动时用户手动滚走不被拉回。
REGISTER_TEST(sidebar_nav_auto_scroll_into_view,
              "sidebar: 当前项自动滚入——深链末项滚入视口、同页保持用户 offset", {
    app::setCustomTitlebarMode(false);
    app::resetSidebarGlobals();
    RecordingModule home(::core::PageId::Home, "首页");
    RecordingModule md(::core::PageId::Markdown, "笔记");
    RecordingModule git(::core::PageId::Git, "Git");
    RecordingModule todo(::core::PageId::Todo, "待办");
    RecordingModule schedule(::core::PageId::Schedule, "定时");
    RecordingModule proxy(::core::PageId::ClaudeProxy, "Claude");
    RecordingModule wallpaper(::core::PageId::Wallpaper, "壁纸");
    RecordingModule mcp(::core::PageId::Mcp, "MCP");
    RecordingModule terminal(::core::PageId::Terminal, "终端");
    RecordingModule settings(::core::PageId::Settings, "设置");
    RecordingModule about(::core::PageId::About, "关于");
    ::core::Router router;
    router.registerModule(&home);
    router.registerModule(&md);
    router.registerModule(&git);
    router.registerModule(&todo);
    router.registerModule(&schedule);
    router.registerModule(&proxy);
    router.registerModule(&wallpaper);
    router.registerModule(&wallpaper);
    router.registerModule(&mcp);
    router.registerModule(&terminal);
    router.registerModule(&settings);
    router.registerModule(&about);
    test_support::ScopedAppRouter scoped(&router);

    // 矮窗（560 极紧档）造溢出：9 行工作区内容 9×38−2 = 340，
    // footerZoneH 99 → 视口 = (560−53−99) − 96.68 = 311.32 → maxOffset = 28.68
    //（600 档视口 351.32 ≥ 340 仍不溢出，保持 560 维持本用例的溢出前提）
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 560.0f + kExpectedBodyTop;

    // ① 当前页 = 终端（第 9 行，画布 y 304..340）→ 自动滚入到底：
    //   rowBottom 340 + 4 − 视口 311.32 = 32.68 → clamp 到 maxOffset 28.68
    router.navigateTo(::core::PageId::Terminal);
    {
        eui::Ui ui;
        ui.begin("sidebar_autoscroll_deep");
        app::compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);
        DOCTEST_REQUIRE_FIND(nav, ui.find("app.sidebar.nav"));
        DOCTEST_CHECK(nav->scrollMaxOffset > 0.0f);
        DOCTEST_CHECK(nav->scrollOffset > 0.0f);  // 首帧即滚入，无闪烁
        DOCTEST_CHECK(floatEq(nav->scrollOffset, nav->scrollMaxOffset));
        // 末项完整入视口（±4px 缓冲被 clamp 吞掉不越界）
        DOCTEST_REQUIRE_FIND(termHit, ui.find("app.sidebar.item.Terminal.hit"));
        DOCTEST_CHECK(termHit->y + 36.0f -
                          nav->scrollOffset <= nav->frame.height + 0.01f);
    }

    // ② 同页、用户手动滚到顶 → 不被拉回（几何签名未变）
    app::setNavScrollOffsetForTests(0.0f);  // 预置帧跳过自动滚入
    {
        eui::Ui ui;
        ui.begin("sidebar_autoscroll_manual");
        app::compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);
        DOCTEST_REQUIRE_FIND(nav, ui.find("app.sidebar.nav"));
        DOCTEST_CHECK(floatEq(nav->scrollOffset, 0.0f));
    }
    {
        eui::Ui ui;
        ui.begin("sidebar_autoscroll_manual2");
        app::compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);
        DOCTEST_REQUIRE_FIND(nav, ui.find("app.sidebar.nav"));
        DOCTEST_CHECK(floatEq(nav->scrollOffset, 0.0f));  // 下一帧仍不被拉回
    }

    // ③ 回首页（第 1 行）→ 路由切换触发滚回顶部（rowTop 0 − 4 < offset → 置 0 后 clamp）
    router.navigateTo(::core::PageId::Home);
    {
        eui::Ui ui;
        ui.begin("sidebar_autoscroll_back_top");
        app::compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);
        DOCTEST_REQUIRE_FIND(nav, ui.find("app.sidebar.nav"));
        DOCTEST_CHECK(floatEq(nav->scrollOffset, 0.0f));
    }

    app::resetSidebarGlobals();
    app::setCustomTitlebarMode(std::nullopt);  // 复位：跟平台走
    return true;
})

// bug#649 复核缝：侧栏底部系统组「设置/关于」必须完整落在实窗内且可点击。
// 几何口径：frame = 窗口绝对坐标（含 bodyTop），判据 = frame 底 ≤ 实窗高。
// 复核结论（2026-12-12）：走查报障的 1200×1000 dump 是 ui_driver 伪影——driver
// 按请求高 1000 compose，而 probe::makeWindow 传 FrameInsets{} 把窗体钳到工作区
// 801（833−32 呼吸边距），截图 2400×1602 px = 1200×801 点即此错位；真 app
// compose 恒随 framebuffer，且底部组底 = availH − toggleZoneH（锚底），任何实窗
// 高下都不越出侧栏。本用例把「≥最小窗底部组在窗内且可点击」钉成回归缝。
REGISTER_TEST(app_sidebar_short_window_visible,
              "sidebar: 底部设置/关于在实窗内且可点击（1000x640 / 1200x1000 / 1200x801）", {
    app::setCustomTitlebarMode(false);
    RecordingModule home(::core::PageId::Home, "首页");
    RecordingModule md(::core::PageId::Markdown, "笔记");
    RecordingModule mcp(::core::PageId::Mcp, "MCP");
    RecordingModule settings(::core::PageId::Settings, "设置");
    RecordingModule about(::core::PageId::About, "关于");
    ::core::Router router;
    router.registerModule(&home);
    router.registerModule(&md);
    router.registerModule(&mcp);
    router.registerModule(&settings);
    router.registerModule(&about);
    test_support::ScopedAppRouter scoped(&router);

    // 三档实窗：最小窗 1000×640 / 正常 1200×1000 / 走查错位档的实表面 1200×801。
    // compose 树高 = 实窗高（真 app 口径），故 frame 判据即「落实窗内」。
    const struct {
        float width;
        float windowH;
    } kGeom[] = {{1000.0f, 640.0f}, {1200.0f, 1000.0f}, {1200.0f, 801.0f}};
    for (const auto& geom : kGeom) {
        app::resetSidebarGlobals();
        eui::Screen screen;
        screen.width = geom.width;
        screen.height = geom.windowH + kExpectedBodyTop;  // 侧栏局部高 = 实窗高
        eui::Ui ui;
        ui.begin("sidebar_short_window_" +
                 std::to_string(static_cast<int>(geom.windowH)));
        app::compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);

        const auto* settingsHit = ui.find("app.sidebar.item.Settings.hit");
        const auto* aboutHit = ui.find("app.sidebar.item.About.hit");
        DOCTEST_REQUIRE(settingsHit != nullptr);
        DOCTEST_REQUIRE(aboutHit != nullptr);
        // 可点击：命中区存在且挂了 onClick（frame 被裁不影响命中区声明，故单测
        // 用 onClick 判「可点击态」；「像素可见」由下方 frame 判据钉）
        DOCTEST_CHECK(settingsHit->onClick != nullptr);
        DOCTEST_CHECK(aboutHit->onClick != nullptr);
        // 完整落实窗内（frame = 窗口绝对坐标，含标题栏让位）
        DOCTEST_CHECK(settingsHit->y >= 0.0f);
        DOCTEST_CHECK(settingsHit->y + settingsHit->frame.height <=
                      geom.windowH + 0.01f);
        DOCTEST_CHECK(aboutHit->y >= 0.0f);
        DOCTEST_CHECK(aboutHit->y + aboutHit->frame.height <=
                      geom.windowH + 0.01f);
        // 锚底不变量：底部组底 = availH − toggleZoneH，恒在侧栏内
        const auto* sidebar = ui.find("app.sidebar");
        DOCTEST_REQUIRE(sidebar != nullptr);
        DOCTEST_CHECK(aboutHit->y + aboutHit->frame.height <=
                      sidebar->frame.y + sidebar->frame.height + 0.01f);
    }

    app::resetSidebarGlobals();
    app::setCustomTitlebarMode(std::nullopt);  // 复位：跟平台走
    return true;
})
