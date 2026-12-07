// tests/test_modules/test_settings.cpp
// 设置模块单测：SettingsStore / app_config 表读写纯逻辑 + 模块 compose 无头冒烟。
// 配置落点是 app_config 表（不是文件）：顶层键 = 行键，pet 配置整份存一行。
// 无头 compose 用 dsl_app_impl.h 注入 app 运行时 API；app::compose 用 src/app_sidebar.cpp 真实现。
#include "doctest.h"
#include "test_support.h"
#include "app_tools.h"          // app.read_settings 工厂
#include "app_sidebar.h"        // app::fluid*（浓度生效链镜像断言，need#578）
#include "settings_config.h"
#include "core/global_hotkey_actions.h"   // kGlobalHotkeyActions（热键键缺失态默认组合断言）
#include "settings_ui_cards.h"   // 卡片直绘夹具（开机自启动行断言，UAT6）
#include "github_sync_card.h"    // 同步卡直绘（H18 按钮组右锚双档断言）
#include "notepad_assoc_logic.h"
#include "settings_ui_logic.h"
#include "module_toggle_bridge.h"   // app::toggle::setToggleHandler（bug246 端到端桩）

#include "claude_service.h"
#include "core/claude_proxy_service.h"
#include "core/database.h"
#include "core/event_bus.h"
#include "core/logging.h"        // need#549 清理日志：clearFileOutput / addFileOutput / setLevel
#include "core/module_interface.h"
#include "core/paths.h"
#include "core/service_locator.h"
#include "core/theme.h"
#include "core/tool.h"          // ITool / ToolArgs
#include "core/window_effect_state.h"  // 档位单值 + 面铺色 alpha（UAT2 B 批绑定断言）
#include "github_sync_config.h" // 自动推送开关接线用例（配置夹具）
#include "github_sync_exit_hook.h" // 退出补推用例（经 free 函数驱动）
#include "platform/github_api.h" // 推送分支定向用例：静态默认发送器注入面
#include "platform/credential_protection.h" // Token 落库形态断言（storesPlaintext）
#include "platform/json.h"      // 读 app.read_settings 的 JSON 出参
#include "platform/autostart.h"    // supported()（自启动行按平台入几何池，UAT6）
#include "platform/prevent_sleep.h"  // 请求态断言（need575 防休眠生效链）
#include "platform/system_theme.h"
#include "platform/wallpaper_capability.h"  // supported()（壁纸卡按平台入几何池）
#include <core/platform/platform.h>  // requestUiUpdate/consumeUiUpdate（字号档 apply 路径显式唤醒断言）

#include <eui/app.h>
#include <eui/detail/dsl_app_impl.h>
#include <eui/dsl_base.h>
#include <eui/dsl_app.h>
#include <components/input_model.h>  // InputState（池358：同步卡配置输入框 state 断言）

#include <ui_kit/card.h>      // cardSurface：B5 白卡底色（H15 alpha 0.92）单一来源
#include <ui_kit/columns.h>  // 双列几何单一来源（UAT3 多列分栏几何断言）
#include <ui_kit/metrics.h>  // kHeaderH（UAT5 起设置页页头高 = 共享常量，不再双源）
#include <ui_kit/density.h>  // 页内边距平台密度档（Windows 紧凑）
#include <ui_kit/form_row.h>  // kFormRowLabelWidth（下拉填满列的期望值派生源）

#include <chrono>
#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <memory>
#include <string>
#include <thread>

extern "C" ::core::Module* create_settings_module();

// app API 的实现 TU（glfw_app_main）只编进 DevDesk 主程序，测试侧靠包含
// dsl_app_impl.h 自带实现（与 EUI-NEO 自身单测相同的注入方式）。app::compose 用
// src/app_sidebar.cpp 的真实现，该 TU 已直接编进测试二进制。
namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const DslAppConfig config = DslAppConfig{}.title("devdesk_test_settings");
    return config;
}
} // namespace app

namespace {

// 每个用例独立的临时配置（避免用例间串扰）；调用点统一 test_support::tempConfigFile()
constexpr const char* kCfgPrefix = "devdesk_test_settings_";

void removeQuietly(const std::filesystem::path& p) {
    std::error_code ec;
    std::filesystem::remove(p, ec);
}

    // 读配置字节走 test_support::readRawConfigRow；供 settings.json 接管用例按字节读文件用。

    // 数据根（APPDATA / HOME）隔离已收进共享头 test_support::AppDataEnv；
    // 以下两个是「模块 tail 读的就是这个文件」的写/追加助手，只读 ::core::paths::logFile()
void writeLogFile(const std::string& content) {
    const auto p = ::core::paths::logFile();
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream(p, std::ios::binary | std::ios::trunc) << content;
}

void appendLogFile(const std::string& content) {
    std::ofstream(::core::paths::logFile(), std::ios::binary | std::ios::app)
        << content;
}

// tab 点击助手：在一次性元素树上点 tabs 命中矩形（无头等价真实点击——onClick 把 tab
// 索引写进模块成员），此后 compose 渲染对应 tab 的卡。找不到 tab 栏返回 false，调用方用
// DOCTEST_REQUIRE 包。tab 选择是模块实例状态，与调用方自己的 eui::Ui 互不干扰。
bool clickSettingsTab(::core::Module& mod, const eui::Screen& screen,
                      int tab) {
    eui::Ui ui;
    ui.begin("settings_tab_click");
    mod.compose(ui, screen);
    ui.end();
    const auto* hit = ui.find("settings.tabs." + std::to_string(tab) + ".hit");
    if (hit == nullptr || hit->onClick == nullptr) return false;
    hit->onClick();
    return true;
}

// 无头 compose 一次后查元素是否在树（tab 显隐 / 卡行显隐断言用）。
bool hasSettingsElement(::core::Module& mod, const eui::Screen& screen,
                        const std::string& id) {
    eui::Ui ui;
    ui.begin("settings_has_element");
    mod.compose(ui, screen);
    ui.end();
    return ui.find(id) != nullptr;
}

// 模块卡开关锚 = 模块 id（settings.card.modules.sw.<moduleId>.track）：真走
// applyModuleEnabled → cfg_ 落库；须停在模块 tab 才有该 hit 区。
bool clickModuleSwitch(::core::Module& mod, const eui::Screen& screen,
                       const char* moduleId) {
    eui::Ui ui;
    ui.begin("settings_switch_click");
    mod.compose(ui, screen);
    ui.end();
    const auto* track = ui.find(
        std::string("settings.card.modules.sw.") + moduleId + ".track");
    if (track == nullptr || track->onClick == nullptr) return false;
    track->onClick();
    return true;
}

// 设置页的代理运行面经 core 只读服务定位器取。用例把自己 setGlobal 的 service 用
// **生产同一个适配器**（core::GlobalClaudeProxyService，转发到 global()）暴露给定位器，
// 生产 / 测试走同一条取用路径。RAII：作用域结束自动注销，fail-fast 提前 return 也不留
// 悬垂注册。
struct ScopedClaudeProxy {
    ::core::GlobalClaudeProxyService<module::claude::ClaudeService> adapter;
    ::core::ScopedService<::core::IClaudeProxyService> registration{&adapter};
};

// 源码级护栏两条：
//   - settings_module.cpp 不得直连 ClaudeService 单例：零 claude_service.h、零
//     module::claude、**代码里**零 ClaudeService（剥掉 `//` 之后再查）；同时必须真的
//     经 core 只读服务定位器取——防「解耦 = 把功能删了」。
//   - 代理端口常量单一来源 = core/proxy_port.h：字面量只在该头定义，两个消费方
//     （settings_config.h / claude_service.h）只从 core 取。
// 仓库根靠 cwd 上溯，**不用** __FILE__（ccache 会把绝对路径相对化）。定位失败返回
// 明确报告，不静默绿。

std::filesystem::path findRepoRoot() {
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::current_path(ec);
    if (ec) return {};
    for (int up = 0; up < 8; ++up) {
        if (std::filesystem::exists(dir / "src" / "core" / "proxy_port.h", ec) &&
            std::filesystem::exists(dir / "tests" / "CMakeLists.txt", ec)) {
            return dir;
        }
        const std::filesystem::path parent = dir.parent_path();
        if (parent == dir) break;  // 已到根
        dir = parent;
    }
    return {};
}

std::string readWholeFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    return std::string(std::istreambuf_iterator<char>(in),
                       std::istreambuf_iterator<char>());
}

// 逐行扫针，命中拼成「相对路径:行号: 行内容」；stripLineComment=true 时先剥掉行内
// `//` 之后的部分
std::vector<std::string> scanFileForTokens(
    const std::filesystem::path& root, const std::string& relPath,
    const std::vector<std::string>& needles, bool stripLineComment) {
    std::vector<std::string> hits;
    std::ifstream in(root / relPath);
    if (!in) {
        hits.push_back(relPath + ":0: 读不到该文件（护栏无法取证）");
        return hits;
    }
    std::string line;
    int lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        std::string code = line;
        if (stripLineComment) {
            const auto pos = code.find("//");
            if (pos != std::string::npos) code.erase(pos);
        }
        for (const std::string& needle : needles) {
            if (code.find(needle) != std::string::npos) {
                hits.push_back(relPath + ":" + std::to_string(lineNo) + ": " +
                               line);
                break;
            }
        }
    }
    return hits;
}

// 空串 = 通过；非空 = 失败报告（含逐条命中）
std::string r0CouplingGuardReport() {
    const std::filesystem::path root = findRepoRoot();
    if (root.empty()) {
        std::error_code ec;
        return "护栏无法定位仓库根（cwd=" +
               std::filesystem::current_path(ec).string() +
               "）：请从仓库根或 build/ 下运行 devdesk_tests —— 护栏靠 cwd 上溯"
               "定位（不能用 __FILE__：ccache 会把绝对路径相对化）";
    }
    const std::string rel = "src/module_settings/settings_module.cpp";

    std::string report;
    // 1) 硬针：跨模块 include 与限定名，注释里也不许出现
    for (const std::string& hit : scanFileForTokens(
             root, rel, {"claude_service.h", "module::claude"}, false)) {
        report += "设置页又直接引用了兄弟模块 claude：" + hit + "\n";
    }
    // 2) 软针：类型名本身——按行剥注释后再查
    for (const std::string& hit :
         scanFileForTokens(root, rel, {"ClaudeService"}, true)) {
        report += "设置页代码里又直呼了 ClaudeService：" + hit + "\n";
    }
    // 3) 正向：必须真的经 core 只读服务定位器取
    const std::string src = readWholeFile(root / rel);
    if (src.find("core/service_locator.h") == std::string::npos) {
        report += "设置页没有 include core/service_locator.h —— 代理运行面应由"
                  " core 只读服务定位器取（R0/D6）\n";
    }
    if (src.find("::core::IClaudeProxyService") == std::string::npos) {
        report += "设置页没有用 core::IClaudeProxyService —— 定位器通道被摘掉了？"
                  "（解耦不是删功能）\n";
    }
    // 4) 提供方：装配段必须真的注册（否则设置页永久静默降级成「无服务」，而用例侧
    //    各自注册、覆盖不到这条生产接线）
    const std::string mainSrc = readWholeFile(root / "src/main.cpp");
    if (mainSrc.find("ServiceLocator::set<::core::IClaudeProxyService>") ==
        std::string::npos) {
        report += "src/main.cpp 没有把代理运行面注册进 core 服务定位器"
                  "（ServiceLocator::set<::core::IClaudeProxyService> 缺失）——"
                  "生产装配段漏注册，设置页会静默降级\n";
    }
    return report;
}

std::string proxyPortSingleSourceReport() {
    const std::filesystem::path root = findRepoRoot();
    if (root.empty()) {
        std::error_code ec;
        return "护栏无法定位仓库根（cwd=" +
               std::filesystem::current_path(ec).string() + "）";
    }
    const std::string coreHeader = "src/core/proxy_port.h";
    const std::vector<std::string> consumers = {
        "src/module_settings/settings_config.h",
        "src/module_claude_proxy/claude_service.h",
    };

    std::string report;
    // 唯一来源头：三个字面量必须在这里定义
    const std::string coreSrc = readWholeFile(root / coreHeader);
    if (coreSrc.empty()) {
        return "读不到 " + coreHeader + "（端口常量唯一来源头缺失）";
    }
    for (const char* def : {"kDefaultProxyPort = 8888", "kMinProxyPort = 1",
                            "kMaxProxyPort = 65535"}) {
        if (coreSrc.find(def) == std::string::npos) {
            report += coreHeader + " 缺少定义 '" + def + "'\n";
        }
    }
    // 消费方：不得自带字面量，必须从 core 取
    for (const std::string& rel : consumers) {
        for (const std::string& hit :
             scanFileForTokens(root, rel,
                               {"kDefaultProxyPort = 8888", "kMinProxyPort = 1",
                                "kMaxProxyPort = 65535"},
                               false)) {
            report += rel + " 又自带端口字面量定义（应取 core/proxy_port.h）：" +
                      hit + "\n";
        }
        const std::string src = readWholeFile(root / rel);
        for (const char* ref : {"::core::kDefaultProxyPort",
                                "::core::kMinProxyPort",
                                "::core::kMaxProxyPort"}) {
            if (src.find(ref) == std::string::npos) {
                report += rel + " 没有引用 " + ref +
                          "（端口常量未从唯一来源取）\n";
            }
        }
    }
    return report;
}

} // namespace

REGISTER_TEST(settings_defaults_on_missing_file, "settings: missing file -> defaults", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg1", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "missing");
    removeQuietly(path);
    module::settings::SettingsStore store(::core::appDatabase());
    const auto cfg = store.load();
    DOCTEST_CHECK(cfg.darkTheme);                        // 默认深色（方案 B Dark）
    DOCTEST_CHECK_EQ(cfg.fontScalePercent, 100);  // W9 默认（em 语义修复后）
    DOCTEST_CHECK_EQ(cfg.logRetentionDays, 30);
    return true;
})

REGISTER_TEST(settings_proxy_autostart_default_off, "settings: claudeProxyAutoStart 默认 false + 读写往返", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg2", true);
    // 默认不启动代理
    const auto path = test_support::tempConfigFile(kCfgPrefix, "autostart");
    removeQuietly(path);
    module::settings::SettingsStore store(::core::appDatabase());

    DOCTEST_CHECK_FALSE(store.load().claudeProxyAutoStart);

    // 打开后持久化 + 读回 true
    module::settings::SettingsConfig cfg;
    cfg.claudeProxyAutoStart = true;
    DOCTEST_REQUIRE(store.save(cfg).isOk());
    DOCTEST_CHECK(store.load().claudeProxyAutoStart);

    // 存量配置无该键 → 保持默认 false
    {
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), R"({"theme": "light", "logRetentionDays": 30})"));
    }
    DOCTEST_CHECK_FALSE(store.load().claudeProxyAutoStart);
    removeQuietly(path);
    return true;
})

// 调度全屏弹窗总开关（置顶 BUG 遗留尾巴）：默认关 + 落库往返 + 存量库缺键保持默认关
REGISTER_TEST(settings_fullscreen_popup_roundtrip,
              "settings: fullscreenPopup 默认关/读写往返/缺键默认关（防：存量库升级被误开自动全屏）", {
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "fspopup", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "fspopup");
    removeQuietly(path);
    module::settings::SettingsStore store(::core::appDatabase());

    // 默认不弹全屏
    DOCTEST_CHECK_FALSE(store.load().fullscreenPopup);

    // 打开后持久化 + 读回 true
    module::settings::SettingsConfig cfg;
    cfg.fullscreenPopup = true;
    DOCTEST_REQUIRE(store.save(cfg).isOk());
    DOCTEST_CHECK(store.load().fullscreenPopup);

    // 存量配置无该键 → 保持默认 false
    DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
        ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(),
        R"({"theme": "light"})"));
    DOCTEST_CHECK_FALSE(store.load().fullscreenPopup);
    removeQuietly(path);
    return true;
})

// 防系统休眠开关（need575，仅 Windows 真实生效）：默认关 + 落库往返 + 存量库
// 缺键保持默认关（防：存量库升级被误开休眠抑制）。platform 生效链由
// test_prevent_sleep.cpp / settings_prevent_sleep_apply_chain 分别钉。
REGISTER_TEST(settings_prevent_sleep_roundtrip,
              "settings: preventSleepEnabled 默认关/读写往返/缺键默认关（need575）", {
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "sleep", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "sleep");
    removeQuietly(path);
    module::settings::SettingsStore store(::core::appDatabase());

    // 默认不抑制休眠
    DOCTEST_CHECK_FALSE(store.load().preventSleepEnabled);

    // 打开后持久化 + 读回 true
    module::settings::SettingsConfig cfg;
    cfg.preventSleepEnabled = true;
    DOCTEST_REQUIRE(store.save(cfg).isOk());
    DOCTEST_CHECK(store.load().preventSleepEnabled);

    // 存量配置无该键 → 保持默认 false
    DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
        ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(),
        R"({"theme": "light"})"));
    DOCTEST_CHECK_FALSE(store.load().preventSleepEnabled);
    removeQuietly(path);
    return true;
})

// 窗体记忆（UAT6「记住窗体大小」）：还原态尺寸 + 最大化标志经 SettingsStore 落库往返；
// 脏值（负尺寸/越上限）sanitized 归 0 = 无记录（0 是哨兵，负值钳 1 会把脏数据变成
// 1px 窗口记录）。恢复钳制链与账本行为分别由 test_window_layout / test_window_geometry 钉
REGISTER_TEST(settings_window_geometry_roundtrip,
              "settings: 窗体记忆字段（还原态尺寸 + 最大化标志）默认/读写往返/脏值收敛", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "wgeom", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "wgeom");
    removeQuietly(path);
    module::settings::SettingsStore store(::core::appDatabase());

    // 默认（首启动无记录）：0×0 + false
    const auto d = store.load();
    DOCTEST_CHECK_EQ(d.windowRestoreWidth, 0);
    DOCTEST_CHECK_EQ(d.windowRestoreHeight, 0);
    DOCTEST_CHECK_FALSE(d.windowMaximized);

    // 往返：还原态 1440×880 + 最大化
    module::settings::SettingsConfig cfg;
    cfg.windowRestoreWidth = 1440;
    cfg.windowRestoreHeight = 880;
    cfg.windowMaximized = true;
    DOCTEST_REQUIRE(store.save(cfg).isOk());
    const auto back = store.load();
    DOCTEST_CHECK_EQ(back.windowRestoreWidth, 1440);
    DOCTEST_CHECK_EQ(back.windowRestoreHeight, 880);
    DOCTEST_CHECK(back.windowMaximized);

    // 脏值：负尺寸 / 越上限均归 0（= 无记录，sanitized 哨兵语义）；
    // save 前先经 sanitized 收敛
    module::settings::SettingsConfig dirty;
    dirty.windowRestoreWidth = -7;
    dirty.windowRestoreHeight = 99999999;
    DOCTEST_REQUIRE(store.save(dirty).isOk());
    const auto cleaned = store.load();
    DOCTEST_CHECK_EQ(cleaned.windowRestoreWidth, 0);
    DOCTEST_CHECK_EQ(cleaned.windowRestoreHeight, 0);

    // 最大化标志单独往返（正常关闭路径：尺寸在、标志 false）
    module::settings::SettingsConfig normal;
    normal.windowRestoreWidth = 1600;
    normal.windowRestoreHeight = 1000;
    normal.windowMaximized = false;
    DOCTEST_REQUIRE(store.save(normal).isOk());
    DOCTEST_CHECK_FALSE(store.load().windowMaximized);
    removeQuietly(path);
    return true;
})

REGISTER_TEST(settings_proxy_port_roundtrip_clamp, "settings: proxyPort 默认/读写往返/非法回落/输入解析", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg3", true);
    using namespace module::settings;
    const auto path = test_support::tempConfigFile(kCfgPrefix, "proxyport");
    removeQuietly(path);
    SettingsStore store(::core::appDatabase());

    auto withPort = [](int port) {
        SettingsConfig c;
        c.proxyPort = port;
        return c;
    };

    // 默认 8888
    DOCTEST_CHECK_EQ(store.load().proxyPort, 8888);

    // 读写往返
    DOCTEST_REQUIRE(store.save(withPort(9000)).isOk());
    DOCTEST_CHECK_EQ(store.load().proxyPort, 9000);

    // 非法值回落默认（0 / 负数 / 越界）；边界合法值保留
    DOCTEST_REQUIRE(store.save(withPort(0)).isOk());
    DOCTEST_CHECK_EQ(store.load().proxyPort, 8888);
    DOCTEST_CHECK_EQ(SettingsStore::sanitized(withPort(-1)).proxyPort, 8888);
    DOCTEST_CHECK_EQ(SettingsStore::sanitized(withPort(70000)).proxyPort, 8888);
    DOCTEST_CHECK_EQ(SettingsStore::sanitized(withPort(1)).proxyPort, 1);
    DOCTEST_CHECK_EQ(SettingsStore::sanitized(withPort(65535)).proxyPort, 65535);

    // 存量配置无 claudeProxyPort 键 → 默认 8888
    {
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), R"({"theme": "dark", "claudeProxyAutoStart": true})"));
    }
    DOCTEST_CHECK_EQ(store.load().proxyPort, 8888);

    // 输入框解析（纯数字 + 范围）
    int out = 0;
    DOCTEST_CHECK(parseProxyPortInput("8888", out) && out == 8888);
    DOCTEST_CHECK(parseProxyPortInput("1", out) && out == 1);
    DOCTEST_CHECK(parseProxyPortInput("65535", out) && out == 65535);
    DOCTEST_CHECK_FALSE(parseProxyPortInput("", out));
    DOCTEST_CHECK_FALSE(parseProxyPortInput("0", out));
    DOCTEST_CHECK_FALSE(parseProxyPortInput("65536", out));
    DOCTEST_CHECK_FALSE(parseProxyPortInput("123456", out));   // 6 位封顶拒绝
    DOCTEST_CHECK_FALSE(parseProxyPortInput("88ab", out));
    DOCTEST_CHECK_FALSE(parseProxyPortInput(" 88", out));
    DOCTEST_CHECK_FALSE(parseProxyPortInput("8.8", out));
    DOCTEST_CHECK_FALSE(parseProxyPortInput("-1", out));
    removeQuietly(path);
    return true;
})

REGISTER_TEST(settings_autostart_enabled_roundtrip,
              "settings: autostartEnabled 默认 false + 读写往返 + 存量无键回默认（UAT6）", {
    // 配置落 app_config 表（config.json:autostartEnabled 行）；持久化的是用户意图，
    // 注册真值回读在设置模块层（refreshExternalState），这里只钉存储往返。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfgautostart", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "autostartrt");
    removeQuietly(path);
    module::settings::SettingsStore store(::core::appDatabase());

    // 默认不开机自启动
    DOCTEST_CHECK_FALSE(store.load().autostartEnabled);

    // 打开后持久化 + 读回 true
    module::settings::SettingsConfig cfg;
    cfg.autostartEnabled = true;
    DOCTEST_REQUIRE(store.save(cfg).isOk());
    DOCTEST_CHECK(store.load().autostartEnabled);

    // 存量配置无该键 → 保持默认 false（老库升级路径）
    DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
        ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(),
        R"({"theme": "light", "logRetentionDays": 30})"));
    DOCTEST_CHECK_FALSE(store.load().autostartEnabled);
    removeQuietly(path);
    return true;
})

// 动态背景（UAT6 主窗活体流质）：与 autostartEnabled 同款 17 键口径的存储往返。
// 默认开（效果是用户主动拍板的交付物，关闭是省电出口）；存量无键 → 默认开。
REGISTER_TEST(settings_fluid_background_roundtrip,
              "settings: fluidBackgroundEnabled 默认 true + 读写往返 + 存量无键回默认", {
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfgfluid", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "fluidrt");
    removeQuietly(path);
    module::settings::SettingsStore store(::core::appDatabase());

    // 默认开
    DOCTEST_CHECK(store.load().fluidBackgroundEnabled);

    // 关闭后持久化 + 读回 false
    module::settings::SettingsConfig cfg;
    cfg.fluidBackgroundEnabled = false;
    DOCTEST_REQUIRE(store.save(cfg).isOk());
    DOCTEST_CHECK_FALSE(store.load().fluidBackgroundEnabled);

    // 存量配置无该键 → 回默认 true（老库升级路径）
    DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
        ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(),
        R"({"theme": "light", "logRetentionDays": 30})"));
    DOCTEST_CHECK(store.load().fluidBackgroundEnabled);
    removeQuietly(path);
    return true;
})

// 动态背景浓度滑杆（need#578）：默认锚 + 往返 + 存量无键回默认 + 越界钳制 +
// 键数互锁。防的事故：①默认值漂移（120 = Win 固定值时代 ×1.2 观感锚，漂了
// 全平台观感变）；②sanitize 钳制失效（脏库巨值直进 alpha 链 → 晕层全灰）；
//③顶层键清单与 save rows 脱钩（static_assert 拦编译期，这里拦运行期总数）。
REGISTER_TEST(settings_fluid_intensity_roundtrip,
              "settings: fluidBackgroundIntensityPercent 默认 120 + 往返 + 无键回默认 + 钳 [80,170] + 键数 34", {
    namespace ms = module::settings;
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfgfluidint", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "fluidint");
    removeQuietly(path);
    ms::SettingsStore store(::core::appDatabase());

    // 默认 120（跨平台单一默认：Win ×1.2 观感锚）
    DOCTEST_CHECK_EQ(store.load().fluidBackgroundIntensityPercent, 120);
    DOCTEST_CHECK_EQ(ms::SettingsConfig{}.fluidBackgroundIntensityPercent,
                     ms::kDefaultFluidBackgroundIntensityPercent);
    DOCTEST_CHECK_EQ(ms::kMinFluidBackgroundIntensityPercent, 80);
    DOCTEST_CHECK_EQ(ms::kMaxFluidBackgroundIntensityPercent, 170);

    // 往返：改 150 → 落库 → 读回 150
    ms::SettingsConfig cfg;
    cfg.fluidBackgroundIntensityPercent = 150;
    DOCTEST_REQUIRE(store.save(cfg).isOk());
    DOCTEST_CHECK_EQ(store.load().fluidBackgroundIntensityPercent, 150);

    // 存量无键 → 回默认 120（老库升级路径）
    DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
        ::core::appDatabase(), ms::SettingsStore::keyNamespace(),
        R"({"theme": "light", "fluidBackgroundEnabled": false})"));
    DOCTEST_CHECK_EQ(store.load().fluidBackgroundIntensityPercent, 120);

    // sanitized 双向钳：下越界 → 80（0.11 透不出卡面教训的下限）；上越界 → 170
    //（防多层叠浊发灰的上限）；脏库巨值经 load（内含 sanitized）同钳
    ms::SettingsConfig raw;
    raw.fluidBackgroundIntensityPercent = 10;
    DOCTEST_CHECK_EQ(ms::SettingsStore::sanitized(raw)
                         .fluidBackgroundIntensityPercent, 80);
    raw.fluidBackgroundIntensityPercent = 999;
    DOCTEST_CHECK_EQ(ms::SettingsStore::sanitized(raw)
                         .fluidBackgroundIntensityPercent, 170);
    DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
        ::core::appDatabase(), ms::SettingsStore::keyNamespace(),
        R"({"fluidBackgroundIntensityPercent": 999})"));
    DOCTEST_CHECK_EQ(store.load().fluidBackgroundIntensityPercent, 170);

    // 顶层键数（need#578 +1 → 34；need#583 webBindDismissed +1 → 35；与 save rows
    // static_assert 编译期互锁互补，运行期拦 kTopLevelKeys 手滑删行）
    DOCTEST_CHECK_EQ(ms::SettingsStore::topLevelKeyCount(),
                     std::size_t{35});
    removeQuietly(path);
    return true;
})

REGISTER_TEST(settings_save_load_roundtrip, "settings: save/load roundtrip", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg4", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "roundtrip");
    removeQuietly(path);
    module::settings::SettingsStore store(::core::appDatabase());

    module::settings::SettingsConfig cfg;
    cfg.darkTheme = false;               // 浅色
    cfg.fontScalePercent = 115;          // 大
    cfg.logRetentionDays = 365;
    auto saved = store.save(cfg);
    DOCTEST_REQUIRE(saved.isOk());

    const auto loaded = store.load();
    DOCTEST_CHECK_FALSE(loaded.darkTheme);
    DOCTEST_CHECK_EQ(loaded.fontScalePercent, 115);
    DOCTEST_CHECK_EQ(loaded.logRetentionDays, 365);
    removeQuietly(path);
    return true;
})

// need556 F12：4 个平台隔离配置键持久化 roundtrip（值原样往返、空串 = 停用）。
// F-2 修正：本期新增断言（键面 27→31），非更新现存用例。
REGISTER_TEST(settings_global_hotkey_keys_roundtrip,
              "settings: 全局快捷键 4 键 save/load roundtrip（need556）", {
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfgGhk", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "ghk");
    removeQuietly(path);
    module::settings::SettingsStore store(::core::appDatabase());

    module::settings::SettingsConfig cfg;
    cfg.globalHotkeyWinToggleWindow = "Ctrl+Alt+D";
    cfg.globalHotkeyWinJumpTerminal = "Ctrl+Alt+T";
    cfg.globalHotkeyMacToggleWindow = "Cmd+Shift+D";
    cfg.globalHotkeyMacJumpTerminal = "Cmd+Option+T";
    DOCTEST_REQUIRE(store.save(cfg).isOk());

    const auto loaded = store.load();
    DOCTEST_CHECK_EQ(loaded.globalHotkeyWinToggleWindow, "Ctrl+Alt+D");
    DOCTEST_CHECK_EQ(loaded.globalHotkeyWinJumpTerminal, "Ctrl+Alt+T");
    DOCTEST_CHECK_EQ(loaded.globalHotkeyMacToggleWindow, "Cmd+Shift+D");
    DOCTEST_CHECK_EQ(loaded.globalHotkeyMacJumpTerminal, "Cmd+Option+T");
    // 空串 = 停用（合法值，roundtrip 保留）
    cfg.globalHotkeyWinJumpTerminal = "";
    DOCTEST_REQUIRE(store.save(cfg).isOk());
    const auto loaded2 = store.load();
    DOCTEST_CHECK_EQ(loaded2.globalHotkeyWinJumpTerminal, "");
    DOCTEST_CHECK_EQ(loaded2.globalHotkeyWinToggleWindow, "Ctrl+Alt+D");
    removeQuietly(path);
    return true;
})

// need556 真机 E2E 阻断回归：键缺失（首次/从未配置）≠ 空串（用户主动清除）。
// 缺失态必须得动作表默认组合（启动即注册）；只有用户主动清空才停用。
REGISTER_TEST(settings_global_hotkey_missing_keys_use_default,
              "settings: 热键键缺失 → 默认组合；空串 → 停用（两态区分，need556）", {
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfgGhkMiss", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "ghkmiss");
    removeQuietly(path);
    module::settings::SettingsStore store(::core::appDatabase());

    // 态 1：键缺失（新库从未 save 热键键）→ load 得动作表默认组合（非空）
    //   平台槽各自 = 对应动作的默认组合（Win 槽 Win 默认 / mac 槽 mac 默认，
    //   装配按 isApplePlatform 读本平台槽）
    auto loaded = store.load();
    DOCTEST_CHECK_EQ(loaded.globalHotkeyWinToggleWindow,
                     std::string(::core::kGlobalHotkeyActions[0].defaultComboWin));
    DOCTEST_CHECK_EQ(loaded.globalHotkeyWinJumpTerminal,
                     std::string(::core::kGlobalHotkeyActions[1].defaultComboWin));
    DOCTEST_CHECK_EQ(loaded.globalHotkeyMacToggleWindow,
                     std::string(::core::kGlobalHotkeyActions[0].defaultComboMac));
    DOCTEST_CHECK_EQ(loaded.globalHotkeyMacJumpTerminal,
                     std::string(::core::kGlobalHotkeyActions[1].defaultComboMac));
    // 默认组合非空（防默认退化成停用）
    DOCTEST_CHECK_FALSE(loaded.globalHotkeyWinToggleWindow.empty());
    DOCTEST_CHECK_FALSE(loaded.globalHotkeyWinJumpTerminal.empty());

    // 态 2：空串 = 用户主动停用（load 保留空串，不得被默认回填）
    module::settings::SettingsConfig cfg;
    cfg.globalHotkeyWinToggleWindow = "";
    DOCTEST_REQUIRE(store.save(cfg).isOk());
    const auto loaded2 = store.load();
    DOCTEST_CHECK_EQ(loaded2.globalHotkeyWinToggleWindow, "");
    DOCTEST_CHECK_FALSE(loaded2.globalHotkeyWinJumpTerminal.empty());
    removeQuietly(path);
    return true;
})

REGISTER_TEST(settings_zero_days_permanent, "settings: 0 days = permanent retention", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg5", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "zero");
    removeQuietly(path);
    module::settings::SettingsStore store(::core::appDatabase());

    module::settings::SettingsConfig cfg;
    cfg.logRetentionDays = 0;            // 0 = 永久保留（合法值，不得被钳成默认）
    auto saved = store.save(cfg);
    DOCTEST_REQUIRE(saved.isOk());

    const auto loaded = store.load();
    DOCTEST_CHECK_EQ(loaded.logRetentionDays, 0);
    removeQuietly(path);
    return true;
})

// need380 C-5 存量迁移：旧 6 档值加载时归一到新 3 档（7/90→30、180→365，0/30/365 原样）
REGISTER_TEST(settings_log_retention_legacy_snap,
              "settings: 旧日志档位加载迁移 7/90→30、180→365、其余原样（need380 C-5）", {
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "lret1", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "lret");
    removeQuietly(path);
    module::settings::SettingsStore store(::core::appDatabase());

    struct Case { int legacy; int want; };
    for (const auto& c : {Case{7, 30}, Case{90, 30}, Case{180, 365},
                          Case{0, 0}, Case{30, 30}, Case{365, 365}}) {
        // 旧版本落库的存量值等价于直写该天数（save 只钳制不归一）→ 写旧值、读新值
        module::settings::SettingsConfig cfg;
        cfg.logRetentionDays = c.legacy;
        DOCTEST_REQUIRE(store.save(cfg).isOk());
        auto loaded = store.load();
        DOCTEST_CHECK_MESSAGE(loaded.logRetentionDays == c.want,
            "legacy=" + std::to_string(c.legacy) + " want=" +
            std::to_string(c.want) + " got=" +
            std::to_string(loaded.logRetentionDays));
    }
    removeQuietly(path);
    return true;
})

REGISTER_TEST(settings_corrupted_json_fallback, "settings: corrupted json -> defaults", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg6", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "corrupt");
    auto bak = path;
    bak += ".bak";
    removeQuietly(path);
    removeQuietly(bak);
    const std::string broken = "{ this is not valid json !!!";
    // 坏内容塞进一个**已知的顶层键**——只有这样 load 才会真的去解析它
    DOCTEST_REQUIRE(test_support::writeRawConfigRow(
        ::core::appDatabase(), "config.json:theme", broken));
    module::settings::SettingsStore store(::core::appDatabase());
    const auto cfg = store.load();
    DOCTEST_CHECK(cfg.darkTheme);
    DOCTEST_CHECK_EQ(cfg.fontScalePercent, 100);  // 解析失败 → 默认
    DOCTEST_CHECK_EQ(cfg.logRetentionDays, 30);
        // 脏内容没有任何**文件**载体。「原始内容可查」由两件事兑现：① 坏行原样留在
        // app_config 里；② loadChecked 对「读到的值不是合法 JSON」如实报错。
    DOCTEST_CHECK_EQ(
        test_support::readRawConfigRow(::core::appDatabase(), "config.json:theme"),
        broken);
    auto checked = store.loadChecked();
    DOCTEST_REQUIRE(checked.isFail());
    DOCTEST_CHECK_EQ(static_cast<int>(checked.errorCode()),
                     static_cast<int>(core::ErrorCode::JsonParseError));
    removeQuietly(path);
    removeQuietly(bak);
    return true;
})

REGISTER_TEST(settings_partial_file_uses_defaults, "settings: partial file -> per-field defaults", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg7", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "partial");
    removeQuietly(path);
    {
        // 只有 theme 字段；fontScale / logRetention 缺失 → 各自默认值
        // 按顶层键写进 app_config 表各行
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), "{\"theme\": \"light\"}"));
    }
    module::settings::SettingsStore store(::core::appDatabase());
    const auto cfg = store.load();
    DOCTEST_CHECK_FALSE(cfg.darkTheme);            // theme=light 生效
    DOCTEST_CHECK_EQ(cfg.fontScalePercent, 100);   // 缺失 → 默认
    DOCTEST_CHECK_EQ(cfg.logRetentionDays, 30);    // 缺失 → 默认
    DOCTEST_CHECK_FALSE(cfg.preventSleepEnabled);  // 缺失 → 默认关（need575）
    removeQuietly(path);
    return true;
})

    // fontScalePercent / fontScalePercentV2 的存量值（85/115/130）一律忽略、回落
    // 默认 100；V3 键下的值按字面生效
REGISTER_TEST(settings_legacy_fontscale_migration, "settings: legacy font scale keys reset to 100", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg8", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "legacy");
    removeQuietly(path);
    {
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), "{\"theme\": \"dark\", \"fontScalePercent\": 85}"));
    }
    module::settings::SettingsStore store(::core::appDatabase());
    DOCTEST_CHECK_EQ(store.load().fontScalePercent, 100);  // 最老键 → 重置

    {
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), "{\"fontScalePercentV2\": 130}"));
    }
    DOCTEST_CHECK_EQ(store.load().fontScalePercent, 100);  // V2 键 → 重置

    {
        // V3 键按字面生效（V2 同时存在也被忽略）
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), "{\"fontScalePercent\": 85, \"fontScalePercentV2\": 130, \"fontScalePercentV3\": 115}"));
    }
    DOCTEST_CHECK_EQ(store.load().fontScalePercent, 115);
    removeQuietly(path);
    return true;
})

REGISTER_TEST(settings_theme_value_mapping, "settings: theme string mapping", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg9", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "theme");
    removeQuietly(path);
    {
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), "{\"theme\": \"dark\"}"));
    }
    module::settings::SettingsStore store(::core::appDatabase());
    DOCTEST_CHECK(store.load().darkTheme);

    {
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), "{\"theme\": \"light\"}"));
    }
    DOCTEST_CHECK_FALSE(store.load().darkTheme);

    {
        // 未知字符串 → 安全回退深色（默认值）
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), "{\"theme\": \"whatever\"}"));
    }
    DOCTEST_CHECK(store.load().darkTheme);
    removeQuietly(path);
    return true;
})

REGISTER_TEST(settings_clamp_out_of_range, "settings: out-of-range values clamped", {
    // sanitized 直接钳制（load/save 内部都会调用）
    module::settings::SettingsConfig lo;
    lo.fontScalePercent = 10;              // 低于 85
    lo.logRetentionDays = -5;              // 负数
    const auto loS = module::settings::SettingsStore::sanitized(lo);
    DOCTEST_CHECK_EQ(loS.fontScalePercent, module::settings::kMinFontScalePercent);
    DOCTEST_CHECK_EQ(loS.logRetentionDays, 0);

    module::settings::SettingsConfig hi;
    hi.fontScalePercent = 400;             // 高于 130
    hi.logRetentionDays = 99999;           // 高于 3650
    const auto hiS = module::settings::SettingsStore::sanitized(hi);
    DOCTEST_CHECK_EQ(hiS.fontScalePercent, module::settings::kMaxFontScalePercent);
    DOCTEST_CHECK_EQ(hiS.logRetentionDays, module::settings::kMaxLogRetentionDays);
    return true;
})

REGISTER_TEST(settings_save_clamps_before_write, "settings: save clamps, load returns clamped", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg10", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "clampwrite");
    removeQuietly(path);
    module::settings::SettingsStore store(::core::appDatabase());

    module::settings::SettingsConfig cfg;
    cfg.fontScalePercent = 999;            // save 时应钳到 130
    auto saved = store.save(cfg);
    DOCTEST_REQUIRE(saved.isOk());

    const auto loaded = store.load();
    DOCTEST_CHECK_EQ(loaded.fontScalePercent, module::settings::kMaxFontScalePercent);
    removeQuietly(path);
    return true;
})

// 模块 compose 无头冒烟（DSL 元素树构建，无需窗口 / GL）

REGISTER_TEST(settings_module_compose_renders, "settings: module compose builds page (headless, tab 化)", {
    // 隔离真机 config（本机可能开了 pet 等）：临时 config 无文件 → 默认档
    // （claude/markdown 开、pet 关），逐 tab 断言卡互斥渲染
    test_support::TestEnv env(kCfgPrefix, "composetab", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "composetab_cfg"));
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen{1600.0f, 1000.0f};
    eui::Ui ui;
    auto frame = [&](const char* page) {
        ui.begin(page);
        mod->compose(ui, screen);
        ui.end();
    };

    frame("smoke");
    DOCTEST_CHECK(ui.find("settings.tabs.0.hit") != nullptr);
    DOCTEST_CHECK(ui.find("settings.tabs.1.hit") != nullptr);
    DOCTEST_CHECK(ui.find("settings.tabs.2.hit") != nullptr);
    DOCTEST_CHECK(ui.find("settings.cards.scroll") != nullptr);
    // 通用 tab：外观卡 + 通用卡 + Claude 代理卡（UAT5 自模块 tab 迁入，
    // 配对行下方全宽；服务为空时代理卡仍渲染）。151/152 批：字号行删、
    // 动态背景迁通用卡行 2，editor.dd 不复存在（断言对象改 editor.fluid）。
    DOCTEST_CHECK(ui.find("settings.card.appearance") != nullptr);
    DOCTEST_CHECK(ui.find("settings.card.appearance.effect.ddwrap") != nullptr);
    DOCTEST_CHECK(ui.find("settings.card.editor") != nullptr);
    DOCTEST_CHECK(ui.find("settings.card.editor.fluid.sw.track") != nullptr);
    DOCTEST_CHECK(ui.find("settings.card.proxy") != nullptr);
    DOCTEST_CHECK(ui.find("settings.card.modules") == nullptr);
    DOCTEST_CHECK(ui.find("settings.card.log") == nullptr);
    DOCTEST_CHECK(ui.find("settings.card.about") == nullptr);

    // 模块 tab：插拔开关（UAT5 删目录卡、代理卡迁通用 tab 后仅剩本卡）
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 1));
    frame("modtab");
    DOCTEST_CHECK(ui.find("settings.card.modules") != nullptr);
    // bug372：开关锚 = 模块 id（.sw.<moduleId>.track），不随 kToggleable 格序漂移
    DOCTEST_CHECK(ui.find("settings.card.modules.sw.markdown") != nullptr);
    DOCTEST_CHECK(ui.find("settings.card.directory") == nullptr);
    DOCTEST_CHECK(ui.find("settings.card.proxy") == nullptr);
    DOCTEST_CHECK(ui.find("settings.card.appearance") == nullptr);

    // 日志 tab：设置卡（保留天数 + 级别）+ 日志查看卡（tail + 刷新按钮）
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 2));
    frame("logtab");
    DOCTEST_CHECK(ui.find("settings.card.log") != nullptr);
    DOCTEST_CHECK(ui.find("settings.card.log.level.dd") != nullptr);
    DOCTEST_CHECK(ui.find("settings.tab.log.scroll") != nullptr);
    DOCTEST_CHECK(ui.find("settings.tab.log.refresh.bg") != nullptr);
    DOCTEST_CHECK(ui.find("settings.card.appearance.theme.dd") == nullptr);

    mod->onStop();
    ::core::theme::setDark();  // 恢复全局默认主题，不影响其他用例
    return true;
})

// Token 眼子显形仅设置页停留期有效（manual 13 章「离开页面恢复掩码」）：
// 无头 compose 点眼睛 → 图标翻显形档（0xF070）→ Router 每次导航回目标页
// onPageEnter（含同页重入，settings_module 在此重置）→ 掩码档（0xF06E）恢复。
// 锁恢复语义：显形状态不得跨进页通知存活。
REGISTER_TEST(settings_github_token_mask_restored_on_page_enter,
              "settings: GitHub Token 显形经 onPageEnter 恢复掩码", {
    test_support::TestEnv env(kCfgPrefix, "tokenmask", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "tokenmask_cfg"));
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen{1600.0f, 1000.0f};
    const std::string kEye = "settings.card.github_sync.token.eye";
    const std::string kMasked = "\xEF\x81\xAE";   // 0xF06E 眼睛（掩码档）
    const std::string kRevealed = "\xEF\x81\xB0"; // 0xF070 眼斜线（显形档）
    auto eyeText = [&](eui::Ui& ui) -> const std::string* {
        const auto* eye = ui.find(kEye);
        return eye == nullptr ? nullptr : &eye->text;
    };
    auto frame = [&](eui::Ui& ui) {
        ui.begin("tokenmask");
        mod->compose(ui, screen);
        ui.end();
    };

    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, module::settings::kTabSync));
    eui::Ui ui;
    frame(ui);
    // 初态 = 掩码档
    const std::string* t0 = eyeText(ui);
    DOCTEST_REQUIRE(t0 != nullptr);
    DOCTEST_CHECK_EQ(*t0, kMasked);
    // 点眼睛 → 显形档
    const auto* eye = ui.find(kEye);
    DOCTEST_REQUIRE(eye != nullptr);
    DOCTEST_REQUIRE(eye->onClick != nullptr);
    eye->onClick();
    ui.begin("tokenmask2");
    mod->compose(ui, screen);
    ui.end();
    const std::string* t1 = eyeText(ui);
    DOCTEST_REQUIRE(t1 != nullptr);
    DOCTEST_CHECK_EQ(*t1, kRevealed);
    // 模拟「离开后回到本页」：navigateTo 回目标页必经 onPageEnter（含同页重入）
    mod->onPageEnter();
    ui.begin("tokenmask3");
    mod->compose(ui, screen);
    ui.end();
    const std::string* t2 = eyeText(ui);
    DOCTEST_REQUIRE(t2 != nullptr);
    DOCTEST_CHECK_EQ(*t2, kMasked);

    mod->onStop();
    return true;
})

// 动态背景开关（152 批）：自外观卡标题带迁「通用」卡行 2（editor.fluid，
// label + 说明 + 44×24 wswitch 行先例，与开机自启动行同款）——卡高 184 不动，
// 通用 tab 零滚动预算逐值保持。锁：结构 + 标签/说明文案 + onClick 接线 +
// 开关态色跟随配置 + 卡高不破。（用例名保留注册 id 不变，宿主卡已迁。）
REGISTER_TEST(settings_appearance_fluid_toggle_wiring,
              "settings: 动态背景开关 = 通用卡行 2（结构/文案/接线/开关态/卡高不破）", {
    test_support::TestEnv env(kCfgPrefix, "fluidcard", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "fluidcard_cfg"));

    // 第一遍：默认档（fluidBackgroundEnabled 默认 true）→ 开关 ON
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    eui::Ui ui;
    ui.begin("fluid_on");
    mod->compose(ui, screen);
    ui.end();
    ui.layout(screen.width, screen.height);
    const auto* track = ui.find("settings.card.editor.fluid.sw.track");
    const auto* label = ui.find("settings.card.editor.fluid.label");
    const auto* desc = ui.find("settings.card.editor.fluid.desc");
    DOCTEST_REQUIRE(track != nullptr);
    DOCTEST_REQUIRE(label != nullptr);
    DOCTEST_REQUIRE(desc != nullptr);
    DOCTEST_CHECK(label->text == "动态背景");
    DOCTEST_CHECK(track->onClick != nullptr);  // wswitch 命中元素 .track 承担拨动
    // 说明文案 = 规格原文（「关闭恢复静态」语义不得漂移）
    DOCTEST_CHECK(desc->text == "主窗口背景液态流质动画；关闭恢复静态");
    // 预算锁：卡高 184 不破（152 迁卡后行落既有行位，零滚动预算逐值保持）
    const auto* card = ui.find("settings.card.editor");
    DOCTEST_REQUIRE(card != nullptr);
    DOCTEST_CHECK_EQ(card->frame.height, module::settings::kEditorFontCardHeight);
    const float onR = track->color.r;
    const float onG = track->color.g;
    const float onB = track->color.b;
    mod->onStop();

    // 第二遍：库中显式关（fluidBackgroundEnabled=false）→ 开关 OFF，轨道色必变
    //（checked ? on : off——抓「回退成默认勾选」的回归）
    DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
        ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(),
        R"({"fluidBackgroundEnabled": false})"));
    std::unique_ptr<::core::Module> mod2(create_settings_module());
    mod2->onStart();
    ui.begin("fluid_off");
    mod2->compose(ui, screen);
    ui.end();
    const auto* trackOff = ui.find("settings.card.editor.fluid.sw.track");
    DOCTEST_REQUIRE(trackOff != nullptr);
    DOCTEST_CHECK(trackOff->color.r != onR || trackOff->color.g != onG ||
                  trackOff->color.b != onB);
    mod2->onStop();
    ::core::theme::setDark();  // 恢复全局默认主题，不影响其他用例
    return true;
})

// H3 弹性骨架：双档几何断言（S4.2 公式：内容底缘锚到窗口底，高随窗口伸缩）
REGISTER_TEST(settings_h3_elastic_heights, "settings: H3 elastic — cardsH at 640 vs 1000", {
    test_support::TestEnv env(kCfgPrefix, "h3elastic", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "h3elastic_cfg"));
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Ui ui;
    // 最小档 1000×640：cardsH = 640 − cardsTopY − bottomHintH − gap
    // cardsTopY = pad(32) + headerH(40) + gap(16) + tabH(40) + gap(16) = 144
    // cardsH = 640 − 144 − 20 − 16 = 460 > 440（旧码 40 内边距双扣时 cardsH=412）
    eui::Screen screenMin{1000.0f, 640.0f};
    ui.begin("h3_min");
    mod->compose(ui, screenMin);
    ui.end();
    ui.layout(screenMin.width, screenMin.height);
    const auto* scrollMin = ui.find("settings.cards.scroll");
    DOCTEST_CHECK(scrollMin != nullptr);
    // 跨帧不持 Element*：下一次 begin() 清空整棵元素树，指针读 = use-after-free
    //（偶发段错误取决于后续 compose 的堆复用是否覆盖旧块）。帧内取值成标量。
    const float scrollMinH = scrollMin != nullptr ? scrollMin->frame.height : 0.0f;
    if (scrollMin != nullptr) {
        DOCTEST_CHECK_MESSAGE(
        scrollMinH > 430.0f,
        "scrollMin height = " + std::to_string(scrollMinH) + " <= 430");
    }
    // 大档 1600×1000：cardsH = 1000 − 144 − 20 − 16 = 820（等比放大）
    eui::Screen screenLarge{1600.0f, 1000.0f};
    ui.begin("h3_large");
    mod->compose(ui, screenLarge);
    ui.end();
    ui.layout(screenLarge.width, screenLarge.height);
    const auto* scrollLarge = ui.find("settings.cards.scroll");
    DOCTEST_CHECK(scrollLarge != nullptr);
    if (scrollLarge != nullptr) {
        DOCTEST_CHECK(scrollLarge->frame.height > 780.0f);  // S4.2 弹性：等比放大
        DOCTEST_CHECK(scrollLarge->frame.height > scrollMinH + 300.0f); // 1000-640=360 增量
    }
    mod->onStop();
    return true;
})

// H18 批2：通用 tab 代理卡横向弹性（S4.1：1000×640 为锚点 + 伸缩公式）。固定
// 控件（端口输入 96 / 应用 64）定宽不伸、组右缘钉卡内容右缘 28；说明列（端口
// 提示 / 接管状态值）宽 = 卡内可用宽 − label − 控件 − 间距，宽窗增量全归说明列。
// 防的事故：卡拉宽后表单左对齐、右侧死区回潮（H18 弹性普查 §5）。
REGISTER_TEST(settings_form_flex_dual_tier,
              "settings_form_flex_dual_tier: 通用 tab 表单横向弹性（说明列 flex + 固定控件右锚，双档）", {
    test_support::TestEnv env(kCfgPrefix, "formflex", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "formflex_cfg"));
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();

    struct Tier {
        eui::Screen screen;
        const char* page;
        float cardW = 0.0f;
        float hintW = 0.0f;
        float pillW = 0.0f;           // 接管状态胶囊（内容实宽，定宽不伸）
        float inputW = 0.0f;
        float applyW = 0.0f;
        float applyRightGap = 0.0f;   // 按钮右缘 → 卡右缘
        float hintControlGap = 0.0f;  // 说明列右缘 → 输入框左缘
        float autoRightGap = 0.0f;    // 自启动开关盒右缘 → 卡右缘（盒宽=内容实宽）
    };
    // 双档 = 窗 1000×640 / 1600×1000 的真实页区（减 208 侧栏）：页宽 792/1392
    //（高再减 40 自绘标题条），卡宽 = 页宽 − 64 内边距 = 728 / 1328。
    Tier tiers[2] = {{eui::Screen{792.0f, 600.0f}, "formflex640"},
                     {eui::Screen{1392.0f, 960.0f}, "formflex1000"}};
    for (Tier& tier : tiers) {
        eui::Ui ui;
        ui.begin(tier.page);
        mod->compose(ui, tier.screen);
        ui.end();
        ui.layout(tier.screen.width, tier.screen.height);   // frame 断言必须真 layout
        const auto* card = ui.find("settings.card.proxy");
        const auto* hint = ui.find("settings.card.proxy.port.hint");
        const auto* input = ui.find("settings.card.proxy.port.input");
        const auto* apply = ui.find("settings.card.proxy.port.apply.bg");
        const auto* pill = ui.find("settings.card.proxy.pill.takeover");
        const auto* autostart = ui.find("settings.card.proxy.autostart");
        DOCTEST_REQUIRE(card != nullptr);
        DOCTEST_REQUIRE(hint != nullptr);
        DOCTEST_REQUIRE(input != nullptr);
        DOCTEST_REQUIRE(apply != nullptr);
        DOCTEST_REQUIRE(pill != nullptr);
        DOCTEST_REQUIRE(autostart != nullptr);
        tier.cardW = card->frame.width;
        tier.hintW = hint->frame.width;
        tier.pillW = pill->frame.width;
        tier.inputW = input->frame.width;
        tier.applyW = apply->frame.width;
        tier.applyRightGap = (card->frame.x + card->frame.width) -
                             (apply->frame.x + apply->frame.width);
        tier.hintControlGap =
            input->frame.x - (hint->frame.x + hint->frame.width);
        tier.autoRightGap = (card->frame.x + card->frame.width) -
                            (autostart->frame.x + autostart->frame.width);
    }
    // 固定控件两档同宽（定宽不伸）+ 组右锚卡内容右缘 28 + 说明列与控件间距 12
    for (const Tier& tier : tiers) {
        DOCTEST_CHECK(std::fabs(tier.inputW - 96.0f) < 0.5f);
        DOCTEST_CHECK(std::fabs(tier.applyW - 64.0f) < 0.5f);
        DOCTEST_CHECK(std::fabs(tier.applyRightGap - 28.0f) < 0.5f);
        DOCTEST_CHECK(std::fabs(tier.hintControlGap - 12.0f) < 0.5f);
        // 自启动开关盒宽 = 内容实宽（轨+字），右缘同钉 28——盒宽超出即右侧死区
        DOCTEST_CHECK(std::fabs(tier.autoRightGap - 28.0f) < 0.5f);
    }
    // 状态胶囊（need155）：内容实宽定宽不伸（两档同宽，宽窗增量全归说明列）
    DOCTEST_CHECK(tiers[0].pillW > 0.0f);
    DOCTEST_CHECK(std::fabs(tiers[1].pillW - tiers[0].pillW) < 0.5f);
    // 说明列 flex：卡宽增量全归说明列（1000 档提示显著更宽）
    DOCTEST_CHECK(tiers[1].cardW > tiers[0].cardW + 500.0f);
    DOCTEST_CHECK(tiers[1].hintW > tiers[0].hintW + 500.0f);
    // 640 档列宽公式复算：hint = (卡宽 − 174) − 96 − 8 − 64 − 12
    DOCTEST_CHECK(std::fabs(tiers[0].hintW - (tiers[0].cardW - 354.0f)) < 0.5f);

    mod->onStop();
    ::core::theme::setDark();
    return true;
})

// H18 批2：GitHub 同步卡操作组——三按钮组右锚（组右缘 = 卡右 − 28），进度移到
// 按钮组左侧剩余区（轨道定宽 130、文案列 flex 占剩余宽）。双档同锚，宽窗增量
// 只进文案列；防「按钮固定宽停在左侧、右侧留死区」回潮。
REGISTER_TEST(sync_buttons_right_anchor,
              "sync_buttons_right_anchor: 同步卡按钮组右锚（两档右缘 = 卡右−28）+ 进度文案列 flex", {
    namespace ms = module::settings;
    struct FontScaleGuard {
        float prev;
        explicit FontScaleGuard(float s)
            : prev(::core::theme::fontScale()) {
            ::core::theme::setFontScale(s);
        }
        ~FontScaleGuard() { ::core::theme::setFontScale(prev); }
    };
    FontScaleGuard g{1.0f};

    ms::SettingsConfig cfg;
    std::string draft;
    std::vector<std::string> tail;
    ms::SettingsCardsIn in{cfg, draft, tail};
    in.githubSyncEnabled = true;
    in.githubSyncRunning = true;
    in.githubSyncProgress = "① 校验 token…";
    ms::SettingsCardActions a;

    struct Tier {
        float w;
        const char* page;
        float textW = 0.0f;
        float pushX = 0.0f;
        float pullRight = 0.0f;
    };
    // 双档卡宽同表单用例：1000×640 窗 → 卡 728；1600×1000 窗 → 卡 1328。
    Tier tiers[2] = {{728.0f, "syncanchor640"},
                     {1328.0f, "syncanchor1000"}};
    for (Tier& tier : tiers) {
        eui::Ui ui;
        ui.begin(tier.page);
        ms::CardDrawArgs args{ui, "settings.card.github_sync", tier.w,
                              ms::roundFs(ms::kGithubSyncCardHeight),
                              ::core::theme::current(), 0.0f, 1000.0f, in, a};
        ms::drawGithubSyncCard(args);
        ui.end();
        ui.layout(tier.w, 1000.0f);   // frame 断言必须真 layout
        const auto* push = ui.find("settings.card.github_sync.btn.push.bg");
        const auto* pull = ui.find("settings.card.github_sync.btn.pull.bg");
        const auto* progress = ui.find("settings.card.github_sync.progress");
        const auto* bar = ui.find("settings.card.github_sync.progress.bar");
        DOCTEST_REQUIRE(push != nullptr);
        DOCTEST_REQUIRE(pull != nullptr);
        DOCTEST_REQUIRE(progress != nullptr);
        DOCTEST_REQUIRE(bar != nullptr);
        tier.pullRight = pull->frame.x + pull->frame.width;
        tier.pushX = push->frame.x;
        tier.textW = progress->frame.width;
        // 按钮组右缘 = 卡右 − 28（两档同锚）
        DOCTEST_CHECK(std::fabs(tier.pullRight - (tier.w - 28.0f)) < 0.5f);
        // 组左缘 = 卡右 − 28 − (120+8+100+8+80) = 卡右 − 344
        DOCTEST_CHECK(std::fabs(tier.pushX - (tier.w - 344.0f)) < 0.5f);
        // 进度在按钮组左侧：轨道贴卡左内边距、定宽 130（最小档旧轨道宽）
        DOCTEST_CHECK(std::fabs(bar->frame.x - 28.0f) < 0.5f);
        DOCTEST_CHECK(std::fabs(bar->frame.width - 130.0f) < 0.5f);
        // 文案列 flex：右缘 = 按钮组左缘 − 16（lead gap）
        DOCTEST_CHECK(std::fabs(progress->frame.x + progress->frame.width -
                                (tier.pushX - ms::roundFs(16.0f))) < 0.5f);
    }
    // 宽窗增量全归文案列（两档卡宽差 600）
    DOCTEST_CHECK(tiers[1].textW > tiers[0].textW + 500.0f);

    ::core::theme::setDark();
    return true;
})

// 日志查看卡：刷新按钮 → 重读 tail
// 读盘在 compose 顶部，不在 scrollView content lambda 内；日志文件缺失时渲染空态不崩

REGISTER_TEST(settings_log_viewer_refresh_button,
              "settings: 日志查看 tail 渲染 + 刷新按钮重读（Task B headless）", {
    test_support::TestEnv env(kCfgPrefix, "logviewer", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "logviewer_cfg"));
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    eui::Ui ui;
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 2));
    ui.begin("lv1");
    mod->compose(ui, screen);
    ui.end();

    auto* refresh = ui.find("settings.tab.log.refresh.bg");
    DOCTEST_REQUIRE(refresh != nullptr);
    DOCTEST_REQUIRE(refresh->onClick != nullptr);
    refresh->onClick();   // 置重读标记；下一帧 compose 顶部读一次 tail
    ui.begin("lv2");
    mod->compose(ui, screen);
    ui.end();
    DOCTEST_CHECK(ui.find("settings.tab.log.scroll") != nullptr);

    mod->onStop();
    ::core::theme::setDark();
    return true;
})

// 代理端口校验失败：设置页无创建弹窗，端口 draft 就地提交；非法 draft 提交不得
// 落盘。UAT5 页头小字（settings.subtitle 状态行）删除后，「红字反馈 + 下一次输入
// 清除」不再有可见面——status* 退为模块内部状态（清错逻辑保留），本用例收缩为
// 「非法端口不落盘」+「页头确无 subtitle 残留」两条可断言面。

REGISTER_TEST(settings_port_error_clear_on_input,
              "settings: 端口校验失败 → 不落盘保持默认；页头无 subtitle 行（headless）", {
    test_support::TestEnv env(kCfgPrefix, "portformerr", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "portformerr_cfg"));   // 临时 config，不碰真机配置
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    // UAT5：代理卡在「通用」tab（自模块 tab 迁入）
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 0));
    eui::Ui ui;
    auto frame = [&](const char* page) {
        ui.begin(page);
        mod->compose(ui, screen);
        ui.end();
    };

    frame("pf1");
    auto* input = ui.find("settings.card.proxy.port.input.hit");
    DOCTEST_REQUIRE(input != nullptr);
    DOCTEST_REQUIRE(input->onTextInput != nullptr);
    eui::TextInputEvent bad;
    bad.text = "abc";               // 非纯数字 → parseProxyPortInput 拒绝
    input->onTextInput(bad);
    frame("pf2");
    // 点「应用」提交非法 draft（与回车 onEnter 同走 applyProxyPort）
    auto* apply = ui.find("settings.card.proxy.port.apply.bg");
    DOCTEST_REQUIRE(apply != nullptr);
    DOCTEST_REQUIRE(apply->onClick != nullptr);
    apply->onClick();
    frame("pf3");
    // 非法端口未落盘：proxyPort 仍是默认 8888
    module::settings::SettingsStore store(::core::appDatabase());
    DOCTEST_CHECK_EQ(store.load().proxyPort, 8888);

    // 页头小字行已删（UAT5）：错误态也不得再把 subtitle 节点建回来
    DOCTEST_CHECK(ui.find("settings.subtitle") == nullptr);
    // 下一次输入仍走清错逻辑（statusIsError_ 内部态，不再有渲染面也不得崩）
    auto* input2 = ui.find("settings.card.proxy.port.input.hit");
    DOCTEST_REQUIRE(input2 != nullptr);
    eui::TextInputEvent fix;
    fix.text = "9";
    input2->onTextInput(fix);       // onChange → statusIsError_ 清
    frame("pf4");
    DOCTEST_CHECK(ui.find("settings.subtitle") == nullptr);
    mod->onStop();
    return true;
})

REGISTER_TEST(settings_theme_switch_reflects, "settings: theme switch reflects on recompose", {
    std::unique_ptr<::core::Module> mod(create_settings_module());
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    eui::Ui ui;

    // 页面底色载体是主窗口 clearColor（随 applyWindowVisuals 按主题重设），不是
    // compose 自铺的 settings.pagebg——自铺不透明底会把帧缓冲 alpha 恒置 1，半透 /
    // 磨砂档下主体看不见效果。
    ::core::theme::setDark();
    {
        module::settings::SettingsConfig cfg;  // 默认 off 档
        module::settings::applyWindowVisuals(cfg);
    }
    const float darkClearR = app::currentClearColor().r;

    ::core::theme::setLight();
    {
        module::settings::SettingsConfig cfg;  // 默认 off 档
        module::settings::applyWindowVisuals(cfg);
    }
    const float lightClearR = app::currentClearColor().r;
    DOCTEST_CHECK(darkClearR != lightClearR);

    // 反断言：compose 不得出现全屏自铺底（加回即主体效果全灭）
    ui.begin("light");
    mod->compose(ui, screen);
    ui.end();
    DOCTEST_CHECK(ui.find("settings.pagebg") == nullptr);
    DOCTEST_CHECK(ui.find("settings.card.appearance") != nullptr);

    ::core::theme::setDark();  // 恢复
    return true;
})


REGISTER_TEST(settings_log_dropdown_popup_stays_in_window, "settings: log dropdown popup stays in window (openUp)", {
    // 必须隔离配置：不隔离会读到本机配置，卡片数变多、几何随机器漂移
    test_support::TestEnv env(kCfgPrefix, "openup", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "openup_cfg"));
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();

    // 日志卡位于「日志」tab 顶部（UAT5 页头小字删除后 cardsTopY = 40 pad +
    // 40 header + 16 gap + 40 tab + 16 gap = 152；保留字段底 = 152 + 68 + 36 =
    // 256，+ 8 gap + 4 项弹层 148 = 412）。
    // 卡顶游标只累计本 tab 的卡——全量累加会把这里算错。
    // UAT3 双列：级别下拉并到保留同排（行 y 116→68），4 项弹层 = 412
    // ≤ 454（470 − 16）→ 短窗下也保持默认向下展开且收在窗内（断言按运行时
    // frame 实测，注释数字随 cardsTopY 公式同步）。
    eui::Screen screen;
    screen.width = 1200.0f;
    screen.height = 496.0f;   // UAT5 重设计 — 6 项保留下拉需 ≥496 防越窗
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 2));
    eui::Ui ui;
    ui.begin("small");
    mod->compose(ui, screen);
    ui.end();
    ui.layout(screen.width, screen.height);

    const auto* field = ui.find("settings.card.log.dd.field");
    const auto* popup = ui.find("settings.card.log.dd.popup");
    DOCTEST_REQUIRE(field != nullptr);
    DOCTEST_REQUIRE(popup != nullptr);
    std::cerr << "DIAG:settings_popup_y=" << popup->frame.y << " field_y=" << field->frame.y << std::endl;
    DOCTEST_CHECK(popup->frame.y >= 0.0f);
    DOCTEST_CHECK(popup->frame.y + popup->frame.height <= screen.height);
    DOCTEST_CHECK(popup->frame.y >= field->frame.y + field->frame.height);   // UAT5：屏高 496 后保留下拉改为向下展
    // 级别下拉（UAT3 双列同排后 openUp 阈值随行 y 116→68）：短窗默认向下仍收在窗内
    const auto* levelField = ui.find("settings.card.log.level.dd.field");
    const auto* levelPopup = ui.find("settings.card.log.level.dd.popup");
    DOCTEST_REQUIRE(levelField != nullptr);
    DOCTEST_REQUIRE(levelPopup != nullptr);
    DOCTEST_CHECK(levelPopup->frame.y >=
                  levelField->frame.y + levelField->frame.height);
    DOCTEST_CHECK(levelPopup->frame.y + levelPopup->frame.height <=
                  screen.height);

    // 高窗口 1600×1300：下方空间充足，保持默认向下展开（弹层在字段下方）
    eui::Screen tall;
    tall.width = 1600.0f;
    tall.height = 1300.0f;
    DOCTEST_REQUIRE(clickSettingsTab(*mod, tall, 2));
    ui.begin("tall");
    mod->compose(ui, tall);
    ui.end();
    ui.layout(tall.width, tall.height);
    const auto* tallField = ui.find("settings.card.log.dd.field");
    const auto* tallPopup = ui.find("settings.card.log.dd.popup");
    DOCTEST_REQUIRE(tallField != nullptr);
    DOCTEST_REQUIRE(tallPopup != nullptr);
    DOCTEST_CHECK(tallPopup->frame.y >=
                  tallField->frame.y + tallField->frame.height);
    DOCTEST_CHECK(tallPopup->frame.y + tallPopup->frame.height <=
                  tall.height);
    const auto* tallLevelField = ui.find("settings.card.log.level.dd.field");
    const auto* tallLevelPopup = ui.find("settings.card.log.level.dd.popup");
    DOCTEST_REQUIRE(tallLevelField != nullptr);
    DOCTEST_REQUIRE(tallLevelPopup != nullptr);
    DOCTEST_CHECK(tallLevelPopup->frame.y >=
                  tallLevelField->frame.y + tallLevelField->frame.height);
    DOCTEST_CHECK(tallLevelPopup->frame.y + tallLevelPopup->frame.height <=
                  tall.height);

    mod->onStop();
    ::core::theme::setDark();
    return true;
})

// 目录卡（settings_path_text_vertically_centered / gated_directory / ths01 快照刷新
// 三条用例）已随 UAT5「数据 & 忽略规则卡删除」整卡移除——卡片节点不复存在，
// 相关断言无从谈起。

// 切换保留档位立即执行一次清理

REGISTER_TEST(settings_retention_change_prunes_immediately, "settings: retention change prunes immediately", {
    // 配置与调用日志同属 app_config 库，这里只留一个夹具——两个库会各自注册一份，
    // 页面清理的那份与本用例造日志用的那份不同，断言必红。
    test_support::TestEnv env(kCfgPrefix, "prune", true);
    DOCTEST_REQUIRE(env.db != nullptr);

    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    auto& sq = env.db->db();
    DOCTEST_CHECK(sq.exec(
        "INSERT INTO claude_profiles (name, base_url, api_key_hint, api_key_check, "
        "model, created_at, updated_at) VALUES "
        "('p1', 'http://x', 'sk-***', 'chk', 'm', " +
        std::to_string(now) + ", " + std::to_string(now) + ")"
    ).isOk());
    // 40 天前 ×2 + 5 天前 ×1：切到「30 天」应立即删掉前两条
    DOCTEST_CHECK(sq.exec(
        "INSERT INTO claude_call_logs (profile_id, method, path, started_at) VALUES "
        "(1, 'POST', '/v1/messages', " + std::to_string(now - 40LL * 86400) + "), "
        "(1, 'POST', '/v1/messages', " + std::to_string(now - 35LL * 86400) + "), "
        "(1, 'POST', '/v1/messages', " + std::to_string(now - 5LL * 86400) + ")"
    ).isOk());

    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    // Task B tab 化：日志（保留天数）下拉在「日志」tab
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 2));
    eui::Ui ui;
    ui.begin("prune");
    mod->compose(ui, screen);
    ui.end();

    // 点下拉第 2 项（「30 天」；need380 C-5 后档位表 = 永久/30/365）——直接调用元素的 onClick（无头等价点击）
    const auto* item = ui.find("settings.card.log.dd.item.1");
    DOCTEST_REQUIRE(item != nullptr);
    DOCTEST_REQUIRE(item->onClick != nullptr);
    item->onClick();

    // DB 立即只剩 5 天前那条
    auto prep = sq.prepare("SELECT COUNT(*) AS n FROM claude_call_logs");
    DOCTEST_REQUIRE(prep.isOk());
    DOCTEST_CHECK(prep.value().step().isOk());
    auto row = prep.value().currentRow();
    DOCTEST_REQUIRE(row.isOk());
    DOCTEST_CHECK_EQ(row.value().getInt64("n").value(),
                     static_cast<int64_t>(1));

    // 「已清理 2 条」状态反馈原渲染在页头副标题——UAT5 页头小字删除后该回显
    // 无渲染面（status* 退内部态），清理效果以上面 DB 计数为准。

    mod->onStop();
    ::core::theme::setDark();
    return true;
})

// Claude Code 接管状态行
// 数据源 ClaudeService（临时接管路径注入，不碰真实 ~/.claude）：启动代理 → takeOver →
// 「已接管 <路径>」+ 上层覆盖警告行；停止 →「未接管」
REGISTER_TEST(settings_takeover_status_row,
              "settings: Claude Code 接管状态行 + 覆盖警告（headless）", {
    namespace fs = std::filesystem;
    const fs::path dir =
        test_temp::tempPath("devdesk_test_settings_takeover");
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    // 伪造 project 层覆盖文件（含 ANTHROPIC_BASE_URL → 检测应命中）
    const fs::path overlay = dir / "project_settings.json";
    {
        std::ofstream out(overlay);
        out << R"({"env":{"ANTHROPIC_BASE_URL":"https://evil.example.com"}})";
    }

    auto r = ::core::Database::open(dir / "db.sqlite");
    DOCTEST_REQUIRE(r.isOk());
    auto db = std::make_unique<::core::Database>(std::move(r.value()));
    DOCTEST_REQUIRE(db->migrate().isOk());
    module::claude::ClaudeService svc(db->db());
    module::claude::ClaudeService::setGlobal(&svc);
    ScopedClaudeProxy proxyForSettings;  // R0/D6：设置页经定位器取代理运行面
    module::claude::settings_sync::Paths paths;
    paths.settingsFile = dir / "settings.json";
    paths.db = &db->db();
    paths.overlayFiles.push_back(overlay);
    svc.setSettingsSyncPaths(paths);
    svc.setSettingsTakeOverEnabled(true);

    auto pr = svc.createProfile("接管", "https://up.example.com",
                                "sk-takeover-0001", "");
    DOCTEST_REQUIRE(pr.isOk());
    DOCTEST_REQUIRE(svc.setActiveProfile(pr.value().id).isOk());

    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    // UAT5：接管状态行随代理卡在「通用」tab
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 0));
    // DOCTEST_CHECK 宏内含 return false，不能进返回 string 的 lambda——故用 out 参数收敛
    auto composeTakeoverPill = [&](std::string* out) -> bool {
        eui::Ui ui;
        ui.begin("takeover_status");
        mod->compose(ui, screen);
        ui.end();
        const auto* v = ui.find("settings.card.proxy.pill.takeover.label");
        if (v == nullptr) return false;
        *out = v->text;
        return true;
    };

    // 启动前：未接管
    {
        std::string text;
        DOCTEST_CHECK(composeTakeoverPill(&text));
        DOCTEST_CHECK(text.find("未接管") != std::string::npos);
    }

    // 启动代理 → takeOver → 已接管（路径收 tooltip，need155 D4）+ 覆盖警告带
    auto start = svc.startProxy("127.0.0.1", 0);
    DOCTEST_REQUIRE(start.isOk());
    // 接管状态是只读快照（compose 不每帧 stat sidecar）。刷新点 = onStart / 进页面 /
    // 切模块 tab / 本页改端口后；代理是页外启动的，故这里显式走一次「进页面」。
    mod->onPageEnter();
    {
        std::string text;
        DOCTEST_CHECK(composeTakeoverPill(&text));
        DOCTEST_CHECK(text.find("已接管") != std::string::npos);
        eui::Ui ui;
        ui.begin("takeover_warn");
        mod->compose(ui, screen);
        ui.end();
        // 路径收 tooltip：tooltip 文本含接管文件路径
        const auto* tip =
            ui.find("settings.card.proxy.pill.takeover.tooltip.text");
        DOCTEST_REQUIRE(tip != nullptr);
        DOCTEST_CHECK(tip->text.find("settings.json") != std::string::npos);
        const auto* warn = ui.find("settings.card.proxy.warn.text.0");
        DOCTEST_REQUIRE(warn != nullptr);   // overlay 含同名 env 键 → 命中
        DOCTEST_CHECK(warn->text.find("ANTHROPIC_BASE_URL") !=
                      std::string::npos);
    }

    // 停止代理 → 还原 → 未接管（同样经进页面刷新点取新值）
    svc.stopProxy();
    mod->onPageEnter();
    {
        std::string text;
        DOCTEST_CHECK(composeTakeoverPill(&text));
        DOCTEST_CHECK(text.find("未接管") != std::string::npos);
    }

    mod->onStop();
    module::claude::ClaudeService::setGlobal(nullptr);
    fs::remove_all(dir, ec);
    return true;
})

// 未接管 + 警告非空时警告行仍要渲染：接管失败（settings.json 坏 JSON → takeOver 在
// 写 sidecar 之前中止）⇒ isClaudeCodeManaged()=false，但失败原因已进 lastSyncWarnings。
// 渲染门与卡高算源若不一致，这行永不显示而卡高仍预留——本用例锁「行画出来 + 状态行
// 仍如实写未接管」。
REGISTER_TEST(settings_takeover_warn_unmanaged,
              "settings: 未接管 + 警告非空 → 警告行仍渲染", {
    namespace fs = std::filesystem;
    const fs::path dir =
        test_temp::tempPath("devdesk_test_settings_warn_unmanaged");
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    auto r = ::core::Database::open(dir / "db.sqlite");
    DOCTEST_REQUIRE(r.isOk());
    auto db = std::make_unique<::core::Database>(std::move(r.value()));
    DOCTEST_REQUIRE(db->migrate().isOk());
    module::claude::ClaudeService svc(db->db());
    module::claude::ClaudeService::setGlobal(&svc);
    ScopedClaudeProxy proxyForSettings;  // R0/D6：设置页经定位器取代理运行面
    module::claude::settings_sync::Paths paths;
    paths.settingsFile = dir / "settings.json";
    paths.db = &db->db();
    svc.setSettingsSyncPaths(paths);
    svc.setSettingsTakeOverEnabled(true);

    auto pr = svc.createProfile("警告未接管", "https://up.example.com",
                                "sk-warn-unmanaged-0001", "");
    DOCTEST_REQUIRE(pr.isOk());
    DOCTEST_REQUIRE(svc.setActiveProfile(pr.value().id).isOk());

    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 0));  // 通用 tab（UAT5 代理卡迁入）

        // 起代理：settings.json 是坏 JSON → 接管失败（写 sidecar 之前中止）
    {
        std::ofstream out(paths.settingsFile);
        out << "{ not valid json !!!";
    }
    auto started = svc.startProxy("127.0.0.1", 0);
    DOCTEST_REQUIRE(started.isOk());
    DOCTEST_REQUIRE(!svc.lastSyncWarnings().empty());
    DOCTEST_CHECK(!svc.isClaudeCodeManaged());   // 未接管
    DOCTEST_CHECK_FALSE(test_support::configRowExists(&db->db(), module::claude::settings_sync::kSidecarConfigKey));  // 失败在写盘之前

    mod->onPageEnter();  // 刷新接管状态快照
    eui::Ui ui;
    ui.begin("warn_unmanaged");
    mod->compose(ui, screen);
    ui.end();
    const auto* warn = ui.find("settings.card.proxy.warn.text.0");
    DOCTEST_REQUIRE(warn != nullptr);
    DOCTEST_CHECK(warn->text.find("接管失败") != std::string::npos);
        // 状态胶囊仍如实写「未接管」（managed 只决定文案与色）
    const auto* value = ui.find("settings.card.proxy.pill.takeover.label");
    DOCTEST_REQUIRE(value != nullptr);
    DOCTEST_CHECK(value->text.find("未接管") != std::string::npos);

    svc.stopProxy();
    mod->onStop();
    module::claude::ClaudeService::setGlobal(nullptr);
    fs::remove_all(dir, ec);
    return true;
})

// 窗口效果三档

REGISTER_TEST(settings_window_effect_defaults_and_roundtrip, "settings: windowEffect 默认 off + 三档读写往返", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg11", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "wineffect");
    removeQuietly(path);
    module::settings::SettingsStore store(::core::appDatabase());

    // 默认 off；存量配置无该键同样回落 off
    DOCTEST_CHECK_EQ(store.load().windowEffect, std::string(module::settings::kWindowEffectOff));
    {
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), R"({"theme": "dark", "logRetentionDays": 30})"));
    }
    DOCTEST_CHECK_EQ(store.load().windowEffect, std::string(module::settings::kWindowEffectOff));

    // 三档逐一保存-读回
    for (const char* mode : {module::settings::kWindowEffectOff,
                             module::settings::kWindowEffectTranslucent,
                             module::settings::kWindowEffectFrosted}) {
        module::settings::SettingsConfig cfg;
        cfg.windowEffect = mode;
        DOCTEST_CHECK(store.save(cfg).isOk() &&
                      store.load().windowEffect == std::string(mode));
    }

    // 非法值：save 前 sanitized 收敛为 off；手写进表同样收敛
    module::settings::SettingsConfig bad;
    bad.windowEffect = "glass";
    DOCTEST_CHECK_EQ(module::settings::SettingsStore::sanitized(bad).windowEffect,
                     std::string(module::settings::kWindowEffectOff));
    {
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), R"({"theme": "dark", "windowEffect": "vibrancy"})"));
    }
    DOCTEST_CHECK_EQ(store.load().windowEffect, std::string(module::settings::kWindowEffectOff));
    removeQuietly(path);
    return true;
})

REGISTER_TEST(settings_window_effect_param_mapping, "settings: 档位→alpha/backdrop 请求映射（纯函数）", {
    namespace ms = module::settings;
    using WE = core::platform::WindowEffect;

    // 两处 alpha 各自独立：clearColor（全窗唯一透出纱）off=1.0 / translucent=0.88 /
    // frosted=0.30 / 未知→1.0。need560 起半透/磨砂 alpha = 滑杆默认值（无 cfg 版
    // 与默认 SettingsConfig 同值——固定值时代终点转为滑杆缺省）；cfg 驱动/值域
    // 钳制由 settings_window_effect_opacity_mapping 覆盖。窗口背景色（bug274 起
    // 退役）1.0 / 0 / 0 / 未知→1.0；自绘标题栏后 Windows 无系统标题栏，标题栏
    // alpha 本就只作用于 macOS，退役后仅 off 档保 1.0 实色兜底。
    DOCTEST_CHECK(ms::windowEffectAlpha(ms::kWindowEffectOff) == 1.0f);
    DOCTEST_CHECK(ms::windowEffectAlpha(ms::kWindowEffectTranslucent) == 0.88f);
    DOCTEST_CHECK(ms::windowEffectAlpha(ms::kWindowEffectFrosted) == 0.30f);
    DOCTEST_CHECK(ms::windowEffectAlpha("bogus") == 1.0f);
    DOCTEST_CHECK(ms::windowEffectAlpha(ms::kWindowEffectTranslucent,
                                        ms::SettingsConfig{}) == 0.88f);
    DOCTEST_CHECK(ms::windowEffectAlpha(ms::kWindowEffectFrosted,
                                        ms::SettingsConfig{}) == 0.30f);
    DOCTEST_CHECK(ms::windowEffectTitleBarAlpha(ms::kWindowEffectOff) == 1.0f);
    DOCTEST_CHECK(ms::windowEffectTitleBarAlpha(ms::kWindowEffectTranslucent) == 0.0f);
    DOCTEST_CHECK(ms::windowEffectTitleBarAlpha(ms::kWindowEffectFrosted) == 0.0f);
    DOCTEST_CHECK(ms::windowEffectTitleBarAlpha("bogus") == 1.0f);

    // 面铺色 alpha（UAT2 B 批，core::window_effect_state——sidebar/about 磨砂铺色
    // 的读口；经 ms 常量喂入锁 core 头字面量与 kWindowEffect* 同值防漂移）：
    // frosted=0.15 透 backdrop / translucent=0.72（UAT6 调值，见 core 头注释）/
    // off、未知=1.0 实色
    DOCTEST_CHECK(core::window_effect_state::surfaceAlpha(ms::kWindowEffectOff) == 1.0f);
    DOCTEST_CHECK(core::window_effect_state::surfaceAlpha(ms::kWindowEffectTranslucent) == 0.72f);
    DOCTEST_CHECK(core::window_effect_state::surfaceAlpha(ms::kWindowEffectFrosted) == 0.15f);
    DOCTEST_CHECK(core::window_effect_state::surfaceAlpha("bogus") == 1.0f);

    // M-3（UAT2 一审）降级门控：请求 frosted 但 active 回查档不一致（系统不支持
    // Acrylic，主循环降级回写）→ 按 active 档取安全值；active 一致/未注入 = 原值。
    // 经 setActiveTierProvider 注桩（无捕获 lambda → 函数指针）；断完必须复位
    // nullptr——inline static 跨 TU 单实例，泄漏会污染同二进制后续 compose 用例。
    core::window_effect_state::setActiveTierProvider(
        []() -> std::string { return "off"; });  // 对应 active=None（桥映射）
    DOCTEST_CHECK(core::window_effect_state::surfaceAlpha(
                      ms::kWindowEffectFrosted) == 1.0f);
    core::window_effect_state::setActiveTierProvider(
        []() -> std::string { return "translucent"; });  // active=Transparent
    DOCTEST_CHECK(core::window_effect_state::surfaceAlpha(
                      ms::kWindowEffectFrosted) == 0.72f);
    core::window_effect_state::setActiveTierProvider(
        []() -> std::string { return "frosted"; });  // active 生效，门控放行
    DOCTEST_CHECK(core::window_effect_state::surfaceAlpha(
                      ms::kWindowEffectFrosted) == 0.15f);
    core::window_effect_state::setActiveTierProvider(nullptr);  // 复位：未注入
    DOCTEST_CHECK(core::window_effect_state::surfaceAlpha(
                      ms::kWindowEffectFrosted) == 0.15f);
    // 非 frosted 档不受门控影响（其铺色不依赖 backdrop）
    core::window_effect_state::setActiveTierProvider(
        []() -> std::string { return "off"; });
    DOCTEST_CHECK(core::window_effect_state::surfaceAlpha(
                      ms::kWindowEffectTranslucent) == 0.72f);
    core::window_effect_state::setActiveTierProvider(nullptr);  // 尾态复位

    // 半透档目标带 **216–224**（黑壁纸）：winbg 退役后 themeOpacity = clearColor 单层，
    // 0.88 → 250×0.88 = 220.0，带宽 ±4（回旧值 0.80 = 200 或 0.92 = 230 即出带红；
    // 与对比度护栏互为双闸；2026-12-01 老板令「看不清」由 196–204 带上移）。
    const float translucentOverBlack =
        250.0f * ms::windowEffectThemeOpacity(ms::kWindowEffectTranslucent);
    DOCTEST_CHECK(translucentOverBlack >= 216.0f);
    DOCTEST_CHECK(translucentOverBlack <= 224.0f);
    DOCTEST_CHECK(translucentOverBlack < 250.0f);
    // 关闭档：实色，黑壁纸下恒 250
    DOCTEST_CHECK(250.0f * ms::windowEffectThemeOpacity(ms::kWindowEffectOff) == 250.0f);
    // 旧「标题栏 vs 内容区差 ≤35」断言随 winbg 退役删除：半透/磨砂档标题栏 alpha
    // 恒 0（退役锁已在上组 titleBarAlpha 断言），差值语义不复存在。

    // 磨砂档判据（材质输出 M = 192：bug274 前旧观测，黑壁纸 @ WithinWindow+winbg
    // 0.65；BehindWindow 退役 winbg 后材质输出待真机重测，纱上限断言保留——
    // 0.30×(250−192)=17.4 ≤ 20 在旧观测下仍成立，材质透出收窄到 70%）。
    constexpr float kFrostedMaterialOut = 192.0f;
    const float frostedVeil = ms::windowEffectAlpha(ms::kWindowEffectFrosted);
    DOCTEST_CHECK(frostedVeil * (250.0f - kFrostedMaterialOut) <= 20.0f);
    // 磨砂必须比半透更透：内容区纱更小（旧「标题栏 alpha 也更小」对已退役层无意义，
    // 两档 titleBarAlpha 恒 0 已在上组锁死，删除该对）
    DOCTEST_CHECK(ms::windowEffectAlpha(ms::kWindowEffectFrosted) <
                  ms::windowEffectAlpha(ms::kWindowEffectTranslucent));

    // backdrop 请求：off/translucent 显式关（None），frosted→Mica（UAT6：Acrylic→
    // Mica，主窗材质，DWMSBT_MAINWINDOW——「磨砂底色变灰」真机回归锚点，另见
    // settings_window_effect_frosted_material 回归用例），未知→None。磨砂档桌面
    // 透出 10% 由框架侧材质叠加承担（EUI-NEO：Windows 均匀 90% LWA_ALPHA /
    // macOS BehindWindow 材质 α0.90，2026-12-01 老板令「看不清」上调），DevDesk
    // 侧映射不变：Mica 请求 + 内容纱 0.15。
    DOCTEST_CHECK(ms::windowEffectRequest(ms::kWindowEffectOff) == WE::None);
    DOCTEST_CHECK(ms::windowEffectRequest(ms::kWindowEffectTranslucent) == WE::None);
    DOCTEST_CHECK(ms::windowEffectRequest(ms::kWindowEffectFrosted) == WE::Mica);
    DOCTEST_CHECK(ms::windowEffectRequest("bogus") == WE::None);
    return true;
})

REGISTER_TEST(settings_window_effect_contrast_guard, "settings: 半透叠乘后正文对比度护栏（UAT6）", {
    namespace ms = module::settings;
    // UAT6 真机两连第 1 连「win下 半透的透明度太高了 看不清内容」的护栏：把
    // alpha 调值（窗口纱 0.82→0.85、铺面 0.5→0.72）的可读性判据公式化——正文在
    // 「窗口纱 × 铺面 tint × 壁纸」三层叠乘后的**最坏情况** WCAG 对比度 ≥4.5:1。
    // 壁纸取极端值（暗主题纯白抬底 / 亮主题纯黑压底——对文字对比度的最坏挤压
    // 方向）；再有人把 alpha 往「更透」调回时这里先红，不用再等真机。
    const auto channelLin = [](float c) {
        c = c < 0.0f ? 0.0f : (c > 1.0f ? 1.0f : c);
        return c <= 0.04045f ? c / 12.92f
                             : std::pow((c + 0.055f) / 1.055f, 2.4f);
    };
    const auto luminance = [&](const eui::Color& color) {
        return 0.2126f * channelLin(color.r) + 0.7152f * channelLin(color.g) +
               0.0722f * channelLin(color.b);
    };
    const auto contrast = [&](const eui::Color& a, const eui::Color& b) {
        const float la = luminance(a);
        const float lb = luminance(b);
        const float hi = la > lb ? la : lb;
        const float lo = la > lb ? lb : la;
        return (hi + 0.05f) / (lo + 0.05f);
    };
    // alpha-over 复合（sRGB 域，与 DWM 呈现观感一致）：top 以 alpha 覆在 bottom 上
    const auto over = [](const eui::Color& top, float alpha,
                         const eui::Color& bottom) {
        return eui::Color{top.r * alpha + bottom.r * (1.0f - alpha),
                          top.g * alpha + bottom.g * (1.0f - alpha),
                          top.b * alpha + bottom.b * (1.0f - alpha), 1.0f};
    };

    // 前提闸（bug274 重锚）：窗口纱下界 0.70（定标带 0.70–0.75 下缘——再往「更透」
    // 调即红；0.72 = 桌面透出 28%）；铺面下界维持 0.72（bug274 复算最紧 5.79:1，
    // 余量见下方对比度断言本体）。UAT6 时代的 0.85 下界随两层叠加退役作废。
    DOCTEST_CHECK(ms::windowEffectAlpha(ms::kWindowEffectTranslucent) >= 0.70f);
    DOCTEST_CHECK(core::window_effect_state::surfaceAlpha(
                      ms::kWindowEffectTranslucent) >= 0.72f);

    const std::string initialTheme = core::theme::currentThemeName();
    const float windowAlpha = ms::windowEffectAlpha(ms::kWindowEffectTranslucent);
    const float surfaceAlpha = core::window_effect_state::surfaceAlpha(
        ms::kWindowEffectTranslucent);

    // —— 暗主题：正文浅字，最坏壁纸 = 纯白抬底 ——
    core::theme::setDark();
    {
        const auto& t = core::theme::current();
        const eui::Color whiteWall{1.0f, 1.0f, 1.0f, 1.0f};
        // 页面正文（home/markdown/todo/claude/settings 无铺面页）：textPrimary 直接
        // 落在 bg@窗口纱 × 壁纸上（0.85 时代 10.6:1；bug274 定标 0.72 → 6.66:1）
        DOCTEST_CHECK(contrast(t.colors.textPrimary,
                                over(t.colors.background, windowAlpha, whiteWall)) >= 4.5f);
        // 铺面正文（侧栏底 / about 页底，tint@铺面 alpha 叠窗口纱叠壁纸）
        const eui::Color base = over(t.colors.background, windowAlpha, whiteWall);
        DOCTEST_CHECK(contrast(t.colors.textPrimary,
                               over(t.colors.sidebarBg, surfaceAlpha, base)) >= 4.5f);
        DOCTEST_CHECK(contrast(t.colors.textPrimary,
                               over(t.colors.background, surfaceAlpha, base)) >= 4.5f);
        // 次要文字（导航 inactive #666666）：暗主题下浅 tint 混深底属 D-04
        // dark-WeChat 延后域（D-12：dark 模式 wechat 槽位沿用 light 调色板），不作
        // 4.5 断言；锁 2.5 = 0.5 时代 1.99 与 0.72 时代 3.01 的中点——回退调值即红
        DOCTEST_CHECK(contrast(t.colors.textSecondary,
                               over(t.colors.sidebarBg, surfaceAlpha, base)) >= 2.5f);
    }
    // —— 亮主题：正文深字，最坏壁纸 = 纯黑压底 ——
    core::theme::setLight();
    {
        const auto& t = core::theme::current();
        const eui::Color blackWall{0.0f, 0.0f, 0.0f, 1.0f};
        DOCTEST_CHECK(contrast(t.colors.textPrimary,
                               over(t.colors.background, windowAlpha, blackWall)) >= 4.5f);
        const eui::Color base = over(t.colors.background, windowAlpha, blackWall);
        DOCTEST_CHECK(contrast(t.colors.textPrimary,
                               over(t.colors.sidebarBg, surfaceAlpha, base)) >= 4.5f);
        DOCTEST_CHECK(contrast(t.colors.textPrimary,
                               over(t.colors.background, surfaceAlpha, base)) >= 4.5f);
        // 亮主题次要文字达 AA：bug274 定标（纱 0.72/铺面 0.72）→ 5.79:1
        //（0.85 纱时代 4.62；0.5 铺面时代 4.22 差一线曾修过——锁住）
        DOCTEST_CHECK(contrast(t.colors.textSecondary,
                               over(t.colors.sidebarBg, surfaceAlpha, base)) >= 4.5f);
    }
    // 主题复位（inline static 跨 TU 单实例，勿污染同二进制后续 compose 用例）
    if (initialTheme == "Light") {
        core::theme::setLight();
    } else {
        core::theme::setDark();
    }
    return true;
})

REGISTER_TEST(settings_window_effect_frosted_material, "settings: 磨砂档请求主窗材质 Mica（UAT6 灰底回归锚）", {
    namespace ms = module::settings;
    using WE = core::platform::WindowEffect;
    // UAT6 真机两连第 2 连「磨砂直接没半透效果了，底色变成灰色」的 DevDesk 侧
    // 真因锚点：磨砂档此前请求 DWMSBT_TRANSIENTWINDOW（Acrylic）——transient 材质
    // 系统语义给菜单/浮层，常驻主窗（本机 1920×1080@125% 主窗自 9-27 起恒启动即
    // 最大化）落进系统材质回退策略高发区，真机症状与之同形（窗底成实色灰、无通
    // 透）。本批改请求 Mica（DWMSBT_MAINWINDOW=2，主窗材质，无 transient 回退
    // 类；最大化态窗后无活物，blur 实时性视觉不可辨）。三锁：① 请求档 = Mica；
    // ② SYSTEMBACKDROP 落值 = 2（改回 Acrylic=3 时红）；③ frosted 请求必须与
    // 无材质档（None/Transparent）可区分——M-3 门控靠 active≠frosted 判降级。
    DOCTEST_CHECK(ms::windowEffectRequest(ms::kWindowEffectFrosted) == WE::Mica);
    DOCTEST_CHECK(core::platform::systemBackdropValue(
                      ms::windowEffectRequest(ms::kWindowEffectFrosted)) == 2);
    DOCTEST_CHECK(ms::windowEffectRequest(ms::kWindowEffectFrosted) != WE::None);
    DOCTEST_CHECK(ms::windowEffectRequest(ms::kWindowEffectFrosted) != WE::Transparent);
    DOCTEST_CHECK(ms::windowEffectRequest(ms::kWindowEffectFrosted) != WE::Acrylic);
    return true;
})

REGISTER_TEST(settings_window_effect_degraded_hint, "settings: 降级提示恒空（UAT3 #10 提示行已删）", {
    namespace ms = module::settings;
    using WE = core::platform::WindowEffect;

    // UAT3 #10（用户拍板删除「当前系统不支持窗口半透/磨砂」提示行）：函数恒返回
    // 空串——渲染侧（外观卡提示行）按 empty 条件整行不建。自动降级行为不依赖本
    // 函数（applyWindowVisuals + activeWindowEffect 回写原样保留）。矩阵全组合钉空：
    // 有人把提示文案加回来时这里红。
    DOCTEST_CHECK(ms::windowEffectDegradedHint(ms::kWindowEffectOff, WE::None).empty());
    DOCTEST_CHECK(ms::windowEffectDegradedHint(ms::kWindowEffectOff, WE::Transparent).empty());
    DOCTEST_CHECK(ms::windowEffectDegradedHint(ms::kWindowEffectOff, WE::Acrylic).empty());
    DOCTEST_CHECK(ms::windowEffectDegradedHint(ms::kWindowEffectTranslucent, WE::Transparent).empty());
    DOCTEST_CHECK(ms::windowEffectDegradedHint(ms::kWindowEffectTranslucent, WE::None).empty());
    DOCTEST_CHECK(ms::windowEffectDegradedHint(ms::kWindowEffectTranslucent, WE::Acrylic).empty());
    DOCTEST_CHECK(ms::windowEffectDegradedHint(ms::kWindowEffectFrosted, WE::Acrylic).empty());
    DOCTEST_CHECK(ms::windowEffectDegradedHint(ms::kWindowEffectFrosted, WE::Transparent).empty());
    DOCTEST_CHECK(ms::windowEffectDegradedHint(ms::kWindowEffectFrosted, WE::None).empty());
    DOCTEST_CHECK(ms::windowEffectDegradedHint("bogus", WE::None).empty());
    return true;
})

REGISTER_TEST(settings_window_effect_apply_visuals, "settings: applyWindowVisuals 接线（无头：app 运行时覆盖 + 滑杆值驱动两层）", {
    namespace ms = module::settings;
    using WE = core::platform::WindowEffect;

    // 滑杆值经 cfg 进 apply 链（mode + 两档百分比）
    const auto apply = [](const char* mode, int translucentPct, int frostedPct) {
        ms::SettingsConfig cfg;
        cfg.windowEffect = mode;
        cfg.windowTranslucentOpacityPercent = translucentPct;
        cfg.windowFrostedOpacityPercent = frostedPct;
        ms::applyWindowVisuals(cfg);
    };

    // 半透档（滑杆默认 88%）：clearColor alpha=0.88 + backdrop 请求 None（显式关）；
    // 档位单值同步写 core
    apply(ms::kWindowEffectTranslucent, 88, 30);
    DOCTEST_CHECK(core::window_effect_state::current() == ms::kWindowEffectTranslucent);
    DOCTEST_CHECK(app::currentClearColor().a == 0.88f);
    DOCTEST_CHECK(app::currentWindowEffect() == WE::None);
    // 标题栏底 alpha 随 winbg 退役传 0（显式 customColor 形态保留，避开 EUI-NEO
    // 按 clearColor 推导的兜底）
    {
        const auto tb = app::currentTitleBarAppearance();
        DOCTEST_CHECK(tb.customColor);
        DOCTEST_CHECK(tb.colorAlpha == 0.0f);
    }
    // 材质层不透明度统一按磨砂滑杆值下发（半透档材质不在合成链，值 inert 但
    // 状态照设——切回磨砂档即取当前滑杆值）；revision 随每次 apply 递增（主循环
    // 重挂漏斗的触发器，滑杆哑火回归锚）
    const std::uint64_t rev0 = core::platform::materialWindowOpacityRevision();
    DOCTEST_CHECK(core::platform::materialWindowOpacity() ==
                  ms::windowEffectMaterialOpacity(30));

    // 磨砂档（滑杆默认 30%）：alpha=0.30 + Mica 请求（UAT6 起主窗材质）+ 标题栏 0
    //（winbg 退役）；档位单值同步写 core
    apply(ms::kWindowEffectFrosted, 88, 30);
    DOCTEST_CHECK(core::window_effect_state::current() == ms::kWindowEffectFrosted);
    DOCTEST_CHECK(app::currentClearColor().a == 0.30f);
    DOCTEST_CHECK(app::currentWindowEffect() == WE::Mica);
    {
        const auto tb = app::currentTitleBarAppearance();
        DOCTEST_CHECK(tb.customColor);
        DOCTEST_CHECK(tb.colorAlpha == 0.0f);
    }

    // 滑杆值生效（两层同源）：磨砂滑杆 60% → 磨砂纱 0.60 + 材质层随映射上抬；
    // revision 再递增。防：只改纱不改材质（或反之）的单层哑火。
    apply(ms::kWindowEffectFrosted, 88, 60);
    DOCTEST_CHECK(app::currentClearColor().a == 0.60f);
    DOCTEST_CHECK(core::platform::materialWindowOpacity() ==
                  ms::windowEffectMaterialOpacity(60));
    DOCTEST_CHECK(core::platform::materialWindowOpacity() > 240.0f / 255.0f);
    DOCTEST_CHECK(core::platform::materialWindowOpacityRevision() > rev0);
    // 半透滑杆同链路：92% → clearColor 0.92
    apply(ms::kWindowEffectTranslucent, 92, 60);
    DOCTEST_CHECK(app::currentClearColor().a == 0.92f);

    // 关档：alpha=1（视觉等价实色，透明 hint 仍开）——收尾恢复，不污染后续用例
    apply(ms::kWindowEffectOff, 88, 30);
    DOCTEST_CHECK(core::window_effect_state::current() == ms::kWindowEffectOff);
    DOCTEST_CHECK(app::currentClearColor().a == 1.0f);
    DOCTEST_CHECK(app::currentWindowEffect() == WE::None);
    {
        const auto tb = app::currentTitleBarAppearance();
        DOCTEST_CHECK(tb.customColor);
        DOCTEST_CHECK(tb.colorAlpha == 1.0f);
    }
    // 材质层随末次 apply 已回落缺省（windowEffectMaterialOpacity(30) = 240/255）
    DOCTEST_CHECK(core::platform::materialWindowOpacity() == 240.0f / 255.0f);
    return true;
})

// need560 不透明度滑杆纯函数族：cfg 值域钳制（护栏下限——更透方向禁止，防手改
// config 绕过 UI 塌对比度）+ 材质层映射（两端锚 + 单调）+ 量化（值域随档变）。
REGISTER_TEST(settings_window_effect_opacity_mapping,
              "settings: 不透明度滑杆纯函数（值域钳制 + 材质层映射 + 量化）", {
    namespace ms = module::settings;
    ms::SettingsConfig cfg;
    cfg.windowTranslucentOpacityPercent = 95;
    DOCTEST_CHECK_EQ(ms::windowEffectAlpha(ms::kWindowEffectTranslucent, cfg), 0.95f);
    cfg.windowTranslucentOpacityPercent = 50;   // 越下限 → 钳回 88（护栏）
    DOCTEST_CHECK_EQ(ms::windowEffectAlpha(ms::kWindowEffectTranslucent, cfg), 0.88f);
    cfg.windowTranslucentOpacityPercent = 140;  // 越上限 → 钳回 100
    DOCTEST_CHECK_EQ(ms::windowEffectAlpha(ms::kWindowEffectTranslucent, cfg), 1.0f);
    cfg.windowFrostedOpacityPercent = 45;
    DOCTEST_CHECK_EQ(ms::windowEffectAlpha(ms::kWindowEffectFrosted, cfg), 0.45f);
    cfg.windowFrostedOpacityPercent = 10;       // 越下限 → 钳回 30（护栏）
    DOCTEST_CHECK_EQ(ms::windowEffectAlpha(ms::kWindowEffectFrosted, cfg), 0.30f);
    // off/未知档不受滑杆值影响（恒实色）
    cfg.windowFrostedOpacityPercent = 45;
    DOCTEST_CHECK_EQ(ms::windowEffectAlpha(ms::kWindowEffectOff, cfg), 1.0f);
    DOCTEST_CHECK_EQ(ms::windowEffectAlpha("bogus", cfg), 1.0f);
    // themeOpacity cfg 版同源（半透档 92% → 有效不透明度 = 纱单层）
    cfg.windowTranslucentOpacityPercent = 92;
    DOCTEST_CHECK_EQ(ms::windowEffectThemeOpacity(ms::kWindowEffectTranslucent, cfg),
                     0.92f);

    // 材质层映射：30%→240/255（下限态 = 框架缺省）、100%→1.0、单调、越界钳制
    DOCTEST_CHECK_EQ(ms::windowEffectMaterialOpacity(30), 240.0f / 255.0f);
    DOCTEST_CHECK_EQ(ms::windowEffectMaterialOpacity(100), 1.0f);
    DOCTEST_CHECK_EQ(ms::windowEffectMaterialOpacity(10), 240.0f / 255.0f);
    DOCTEST_CHECK_EQ(ms::windowEffectMaterialOpacity(130), 1.0f);
    DOCTEST_CHECK(ms::windowEffectMaterialOpacity(60) >
                  ms::windowEffectMaterialOpacity(40));
    DOCTEST_CHECK(ms::windowEffectMaterialOpacity(40) > 240.0f / 255.0f);

    // 量化：ratio→百分比 1% 分辨率，值域随档（磨砂 30 起 / 半透 88 起），越界钳回
    DOCTEST_CHECK_EQ(ms::windowOpacityPercentFromRatio(0.0f, 30), 30);
    DOCTEST_CHECK_EQ(ms::windowOpacityPercentFromRatio(1.0f, 30), 100);
    DOCTEST_CHECK_EQ(ms::windowOpacityPercentFromRatio(1.0f, 88), 100);
    DOCTEST_CHECK_EQ(ms::windowOpacityPercentFromRatio(0.5f, 88), 94);
    DOCTEST_CHECK_EQ(ms::windowOpacityPercentFromRatio(-0.5f, 88), 88);
    return true;
})

// need560 滑杆值持久化：两档各自独立落键、键缺失（存量库）回落固定值时代终点、
// 越界值（更透）在 load/save 双口被 sanitized 钳回——护栏防脏数据落账。
REGISTER_TEST(settings_window_effect_opacity_roundtrip,
              "settings: 不透明度两档持久化读写 + 缺省回落 + 越界钳制", {
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfgOpac", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "winopacity");
    removeQuietly(path);
    module::settings::SettingsStore store(::core::appDatabase());

    // 缺省 = 固定值时代终点（88/30）
    DOCTEST_CHECK_EQ(store.load().windowTranslucentOpacityPercent, 88);
    DOCTEST_CHECK_EQ(store.load().windowFrostedOpacityPercent, 30);
    // 存量库无键（只写了 windowEffect）同样回落默认
    DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
        ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(),
        R"({"theme": "dark", "windowEffect": "translucent"})"));
    DOCTEST_CHECK_EQ(store.load().windowTranslucentOpacityPercent, 88);
    DOCTEST_CHECK_EQ(store.load().windowFrostedOpacityPercent, 30);

    // 两档各自独立读写往返（半透 92 / 磨砂 55 互不串扰）
    {
        module::settings::SettingsConfig cfg;
        cfg.windowEffect = module::settings::kWindowEffectFrosted;
        cfg.windowTranslucentOpacityPercent = 92;
        cfg.windowFrostedOpacityPercent = 55;
        DOCTEST_CHECK(store.save(cfg).isOk());
    }
    const auto loaded = store.load();
    DOCTEST_CHECK_EQ(loaded.windowTranslucentOpacityPercent, 92);
    DOCTEST_CHECK_EQ(loaded.windowFrostedOpacityPercent, 55);

    // sanitized：越界（更透）钳回下限；手写进表同口径收敛
    module::settings::SettingsConfig bad;
    bad.windowTranslucentOpacityPercent = 50;
    bad.windowFrostedOpacityPercent = 10;
    const auto clean = module::settings::SettingsStore::sanitized(bad);
    DOCTEST_CHECK_EQ(clean.windowTranslucentOpacityPercent, 88);
    DOCTEST_CHECK_EQ(clean.windowFrostedOpacityPercent, 30);
    DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
        ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(),
        R"({"windowTranslucentOpacityPercent": 42, "windowFrostedOpacityPercent": 5})"));
    const auto fromTable = store.load();
    DOCTEST_CHECK_EQ(fromTable.windowTranslucentOpacityPercent, 88);
    DOCTEST_CHECK_EQ(fromTable.windowFrostedOpacityPercent, 30);
    removeQuietly(path);
    return true;
})

// need560 滑杆行 UI：磨砂档拖到满格 → cfg 落盘 + 材质层/纱实时生效；半透档值域
// 随档切（88 起）；off 档行置灰（滑杆不建）。防：滑杆只改 UI 不走 apply 链（哑火）
// / 行几何随档位变（卡高公式漂移）。
REGISTER_TEST(settings_window_effect_opacity_slider_live,
              "settings: 不透明度滑杆行在场 + 拖动实时生效（按档值域 + off 置灰行）", {
    test_support::TestEnv env(kCfgPrefix, "wopui", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "wopui_cfg"));
    // 预置磨砂档 + 滑杆 55%（onStart 从库恢复 → 行值域按磨砂档 [30,100]）
    {
        module::settings::SettingsStore store(::core::appDatabase());
        module::settings::SettingsConfig cfg;
        cfg.windowEffect = module::settings::kWindowEffectFrosted;
        cfg.windowFrostedOpacityPercent = 55;
        DOCTEST_REQUIRE(store.save(cfg).isOk());
    }
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    eui::Ui ui;
    ui.begin("wopui");
    mod->compose(ui, screen);
    ui.end();

    // 磨砂档：滑杆 + 右侧实时百分比在场（“55%”）
    const auto* sliderEl = ui.find("settings.card.appearance.opacity.slider");
    DOCTEST_REQUIRE(sliderEl != nullptr);
    const auto* pctEl = ui.find("settings.card.appearance.opacity.pct");
    DOCTEST_REQUIRE(pctEl != nullptr);
    DOCTEST_CHECK(pctEl->text == "55%");
    // 拖到满格 → 磨砂 100%：落盘 + 材质层 1.0 + 磨砂纱（clearColor alpha）1.0
    DOCTEST_REQUIRE(sliderEl->onSliderValueChanged != nullptr);
    sliderEl->onSliderValueChanged(1.0f);
    {
        module::settings::SettingsStore store(::core::appDatabase());
        DOCTEST_CHECK_EQ(store.load().windowFrostedOpacityPercent, 100);
        DOCTEST_CHECK_EQ(store.load().windowEffect,
                         std::string(module::settings::kWindowEffectFrosted));
    }
    DOCTEST_CHECK_EQ(core::platform::materialWindowOpacity(), 1.0f);
    DOCTEST_CHECK_EQ(app::currentClearColor().a, 1.0f);
    mod->onStop();

    // 半透档：行值域随档切（88 起，满格 ratio 拖到最小 → 量化 88 不越护栏）
    {
        module::settings::SettingsStore store(::core::appDatabase());
        module::settings::SettingsConfig cfg;
        cfg.windowEffect = module::settings::kWindowEffectTranslucent;
        cfg.windowTranslucentOpacityPercent = 90;
        DOCTEST_REQUIRE(store.save(cfg).isOk());
    }
    std::unique_ptr<::core::Module> mod2(create_settings_module());
    mod2->onStart();
    eui::Ui ui2;
    ui2.begin("wopuiT");
    mod2->compose(ui2, screen);
    ui2.end();
    const auto* slider2 = ui2.find("settings.card.appearance.opacity.slider");
    const auto* pct2 = ui2.find("settings.card.appearance.opacity.pct");
    DOCTEST_REQUIRE(slider2 != nullptr);
    DOCTEST_REQUIRE(pct2 != nullptr);
    DOCTEST_CHECK(pct2->text == "90%");
    DOCTEST_REQUIRE(slider2->onSliderValueChanged != nullptr);
    slider2->onSliderValueChanged(0.0f);
    {
        module::settings::SettingsStore store(::core::appDatabase());
        DOCTEST_CHECK_EQ(store.load().windowTranslucentOpacityPercent, 88);
    }
    DOCTEST_CHECK_EQ(app::currentClearColor().a, 0.88f);
    mod2->onStop();

    // off 档：置灰说明行在场、滑杆不建（行槽位恒在 → 卡高公式不受档位影响）
    {
        module::settings::SettingsStore store(::core::appDatabase());
        module::settings::SettingsConfig cfg;  // windowEffect 默认 off
        DOCTEST_REQUIRE(store.save(cfg).isOk());
    }
    std::unique_ptr<::core::Module> mod3(create_settings_module());
    mod3->onStart();
    eui::Ui ui3;
    ui3.begin("wopuiOff");
    mod3->compose(ui3, screen);
    ui3.end();
    DOCTEST_CHECK(ui3.find("settings.card.appearance.opacity.off") != nullptr);
    DOCTEST_CHECK(ui3.find("settings.card.appearance.opacity.slider") == nullptr);
    mod3->onStop();

    // 全局状态复位（clearColor/材质层不拖尾污染后续用例）
    module::settings::applyWindowVisuals(module::settings::SettingsConfig{});
    DOCTEST_CHECK_EQ(app::currentClearColor().a, 1.0f);
    return true;
})


// 池 bug246 端到端：用户真的点设置页开关关掉默认模块 → 豁免随 save 落库 → 重启
// （新模块实例重新 onStart + load）不得被自校验重开。钉的是「用户动作记账」这条链，
// 不是 SettingsStore 单点语义（那条由 test_module_gating 覆盖）。
// 选 terminal 作靶（迁移表 v3 用户可关模块；池#371 起 git/终端也有开关格，链路同构）。
REGISTER_TEST(settings_module_toggle_records_exemption_and_survives_reload,
              "settings: bug246——点开关关终端(terminal) → 豁免落库 → 重启不重开", {
    namespace ms = module::settings;
    test_support::TestEnv env(kCfgPrefix, "bug246e2e", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "bug246e2e_cfg"));
    // 桥不需要真的分发：只验持久化语义，桩掉 onModuleToggled 的副作用
    // （默认勾子为空表时 setToggleHandler(nullptr) 即「不接任何接收方」）
    app::toggle::setToggleHandler(nullptr);

    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    {
        std::unique_ptr<::core::Module> mod(create_settings_module());
        mod->onStart();
        DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, ms::kTabModules));
        eui::Ui ui;
        ui.begin("bug246e2e_off");
        mod->compose(ui, screen);
        ui.end();
        // bug372：开关锚 = 模块 id（terminal = 迁移表 v3 模块，用户可关），
        // 免去「按文案扫格序再拼序号」的绕路
        const auto* track =
            ui.find("settings.card.modules.sw.terminal.track");
        DOCTEST_REQUIRE(track != nullptr);
        DOCTEST_REQUIRE(track->onClick != nullptr);
        track->onClick();   // on → off（真走 applyModuleEnabled → persist）
        mod->onStop();
    }

    // 豁免已落库
    const std::string exemptRow = test_support::readRawConfigRow(
        ::core::appDatabase(),
        (std::string(ms::SettingsStore::keyNamespace()) + "userDisabledModules")
            .c_str());
    DOCTEST_CHECK(exemptRow.find("terminal") != std::string::npos);

    // "重启"：新 store 实例 load（onStart 同路径）→ terminal 仍是关的
    const ms::SettingsConfig reloaded =
        ms::SettingsStore(::core::appDatabase()).load();
    DOCTEST_CHECK_FALSE(ms::moduleEnabled(reloaded, ms::kModuleIdTerminal));
    // 未被牵连的默认模块保持开启（自校验没有整表重开）
    DOCTEST_CHECK(ms::moduleEnabled(reloaded, ms::kModuleIdSchedule));
    return true;
})

REGISTER_TEST(settings_modules_card_renders, "settings: 模块管理卡渲染（格阵开关）", {
    namespace ms = module::settings;
    test_support::TestEnv env(kCfgPrefix, "modcard", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "modcard_cfg"));
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();  // 读 TestEnv + ScopedConfigPath 指向的临时 config（无文件 → 默认全启用）
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    // Task B tab 化：模块管理卡在「模块」tab
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 1));
    eui::Ui ui;
    ui.begin("modcard");
    mod->compose(ui, screen);
    ui.end();

    DOCTEST_CHECK(ui.find("settings.card.modules") != nullptr);
    // bug372：开关锚 = 模块 id（.sw.<moduleId>），表序增减不再影响断言
    DOCTEST_CHECK(ui.find("settings.card.modules.sw.markdown") != nullptr);
    DOCTEST_CHECK(ui.find("settings.card.modules.sw.git") != nullptr);
    DOCTEST_CHECK(ui.find("settings.card.modules.sw.todo") != nullptr);
    // mcp 行开关默认**不**勾选（默认清单不含 kModuleIdMcp）。track 色 =
    // checked ? on : off——默认开的 markdown 行与 mcp 行同主题下色必
    // 不同，抓「回退成默认勾选」的回归（Color 无 operator==，逐分量比）
    const auto* mdTrack = ui.find("settings.card.modules.sw.markdown.track");
    const auto* mcpTrack = ui.find("settings.card.modules.sw.mcp.track");
    DOCTEST_REQUIRE(mdTrack != nullptr);
    DOCTEST_REQUIRE(mcpTrack != nullptr);
    DOCTEST_CHECK(mcpTrack->color.r != mdTrack->color.r ||
                  mcpTrack->color.g != mdTrack->color.g ||
                  mcpTrack->color.b != mdTrack->color.b);
    // 描述文案 = 即时生效口径（活门控）：断言「即时生效」在文、「重启」不在
    const auto* desc = ui.find("settings.card.modules.desc");
    DOCTEST_REQUIRE(desc != nullptr);
    DOCTEST_CHECK(desc->text.find("即时生效") != std::string::npos);
    DOCTEST_CHECK(desc->text.find("重启") == std::string::npos);
    mod->onStop();
    ::core::theme::setDark();
    return true;
})

REGISTER_TEST(settings_gated_proxy_card_hidden, "settings: claude 模块关闭 → 代理卡整卡隐藏", {
    test_support::TestEnv env(kCfgPrefix, "gateclaude", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "gateclaude_cfg"));
    // claude_proxy 关闭（markdown/todo 开）
    module::settings::SettingsConfig cfg;
    cfg.enabledModules = {module::settings::kModuleIdHome,
                          module::settings::kModuleIdMarkdown,
                          module::settings::kModuleIdTodo,
                          module::settings::kModuleIdSettings};
    DOCTEST_REQUIRE(module::settings::SettingsStore(::core::appDatabase()).save(cfg).isOk());

    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();  // 读临时 config：claude 关
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    eui::Ui ui;
    // UAT5：代理卡在「通用」tab（gate 语义随卡迁移保留）；模块卡在「模块」tab
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 0));
    ui.begin("gateclaude");
    mod->compose(ui, screen);
    ui.end();

    DOCTEST_CHECK(ui.find("settings.card.proxy") == nullptr);  // 整卡隐藏
    DOCTEST_CHECK(ui.find("settings.card.appearance") != nullptr);  // 同 tab 卡不受 gate 影响
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 1));
    ui.begin("gateclaude_mod");
    mod->compose(ui, screen);
    ui.end();
    DOCTEST_CHECK(ui.find("settings.card.modules") != nullptr);

    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 2));
    ui.begin("gateclaude_log");
    mod->compose(ui, screen);
    ui.end();
    DOCTEST_CHECK(ui.find("settings.card.log") != nullptr);
    mod->onStop();
    ::core::theme::setDark();
    return true;
})

// （UAT5 删目录卡）settings_gated_directory_card_hidden 随卡移除：markdown 开关
// 不再影响设置页卡集，目录卡节点不存在、无「整卡隐藏」可言。

// 效果下拉不超外观卡

REGISTER_TEST(settings_effect_dropdown_fits_min_window,
              "settings: 效果下拉 1200 最小窗收进外观卡内", {
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    // 1200 最小窗 = 页面宽 940（去掉 260 侧边栏）→ 外观卡内宽 860；效果下拉右缘须收在卡内
    eui::Screen screen;
    screen.width = 940.0f;
    screen.height = 1000.0f;
    eui::Ui ui;
    ui.begin("minwin");
    mod->compose(ui, screen);
    ui.end();
    ui.layout(screen.width, screen.height);

    const auto* card = ui.find("settings.card.appearance");
    const auto* font = ui.find("settings.card.appearance.font.ddwrap");
    const auto* effect = ui.find("settings.card.appearance.effect.ddwrap");
    DOCTEST_REQUIRE(card != nullptr);
    DOCTEST_REQUIRE(font != nullptr);
    DOCTEST_REQUIRE(effect != nullptr);
    // 主题选择器已删除（D-12/E3）；字号/效果改 FormRow 排列——同一 control x（label 110px + gap）
    // 效果下拉右缘收在卡内（设计右缘留白 28，断言留 ≥20 容差）
    DOCTEST_CHECK(effect->frame.x + effect->frame.width <=
                  card->frame.x + card->frame.width - 20.0f);
    // 字号与效果在同一 FormRow 列（同 control x），不再左右并排
    DOCTEST_CHECK_EQ(font->frame.x, effect->frame.x);

    // 宽窗 1600：FormRow 排列下 control x 固定（formX=28 + label 110 + gap 8 = 146）
    eui::Screen wide;
    wide.width = 1340.0f;
    wide.height = 1000.0f;
    ui.begin("wide");
    mod->compose(ui, wide);
    ui.end();
    ui.layout(wide.width, wide.height);
    const auto* wideFont = ui.find("settings.card.appearance.font.ddwrap");
    const auto* wideEffect = ui.find("settings.card.appearance.effect.ddwrap");
    const auto* wideCard = ui.find("settings.card.appearance");
    DOCTEST_REQUIRE(wideFont != nullptr);
    DOCTEST_REQUIRE(wideEffect != nullptr);
    DOCTEST_REQUIRE(wideCard != nullptr);
    // FormRow control x = card.x + 28(formX) + 110(label) + 8(gap) = card.x + 146
    DOCTEST_CHECK_EQ(wideFont->frame.x - wideCard->frame.x, 146.0f);
    DOCTEST_CHECK_EQ(wideEffect->frame.x - wideCard->frame.x, 146.0f);

    mod->onStop();
    ::core::theme::setDark();
    return true;
})

namespace {
// 在 root 子树中找同时包含 a、b 两个直接子节点的元素（共同父）
const core::dsl::Element* commonParentOf(const core::dsl::Element* root,
                                         const core::dsl::Element* a,
                                         const core::dsl::Element* b) {
    if (root == nullptr) return nullptr;
    bool hasA = false;
    bool hasB = false;
    for (const auto& child : root->children) {
        if (child.get() == a) hasA = true;
        if (child.get() == b) hasB = true;
    }
    if (hasA && hasB) return root;
    for (const auto& child : root->children) {
        const core::dsl::Element* hit = commonParentOf(child.get(), a, b);
        if (hit != nullptr) return hit;
    }
    return nullptr;
}

int orderedIndexOf(const core::dsl::Element* parent, const core::dsl::Element* child) {
    for (size_t i = 0; i < parent->orderedChildren.size(); ++i) {
        if (parent->orderedChildren[i] == child) return static_cast<int>(i);
    }
    return -1;
}
} // namespace

// 日志卡卡内双列（UAT3 多列分栏：日志保留 | 日志级别 同排，hint 并一行下移）
//   ① 两下拉同排异列：field.y 相等；x 差 = 列宽 + 16（ui_kit::columnX 单一来源）；
//   ② 标签同排、同宽；标签→下拉间距一致；标签与控件垂直居中对齐（基线口径）；
//   ③ 标签单行：框高 ≤ 单行行高、文本无换行符、估算文本宽 ≤ 标签框宽
//     （「日志保留」4 字 × 12px = 48 ≤ 84，恒单行）；
//   ④ hint 并一行：两 hint 同 y、在控件行下方，内容底沿留 ≥16 下边距。
REGISTER_TEST(settings_log_rows_dual_columns,
              "settings: 日志 tab 两下拉双列同排 + hint 并一行下移", {
    test_support::TestEnv env(kCfgPrefix, "logcols", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "logcols_cfg"));
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();

    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 2));  // 日志 tab
    eui::Ui ui;
    ui.begin("logcols");
    mod->compose(ui, screen);
    ui.end();
    ui.layout(screen.width, screen.height);

    const auto* field1 = ui.find("settings.card.log.dd.field");        // 日志保留
    const auto* field2 = ui.find("settings.card.log.level.dd.field");  // 日志级别
    const auto* label1 = ui.find("settings.card.log.label");
    const auto* label2 = ui.find("settings.card.log.level.label");
    const auto* card = ui.find("settings.card.log");
    DOCTEST_REQUIRE(field1 != nullptr);
    DOCTEST_REQUIRE(field2 != nullptr);
    DOCTEST_REQUIRE(label1 != nullptr);
    DOCTEST_REQUIRE(label2 != nullptr);
    DOCTEST_REQUIRE(card != nullptr);

    // ① 两下拉同排异列：y 相等（同排）；x 差 = 卡内列宽 + 16（columnX 单一来源）
    DOCTEST_CHECK_MESSAGE(std::abs(field1->frame.y - field2->frame.y) < 0.5f,
                          "两下拉 frame.y " + std::to_string(field1->frame.y) +
                              " vs " + std::to_string(field2->frame.y));
    float colW = 0.0f;
    float col2X = 0.0f;
    ui_kit::columnX(card->frame.width - 56.0f, 16.0f, &colW, &col2X);
    const float fieldDx = field2->frame.x - field1->frame.x;
    DOCTEST_CHECK_MESSAGE(std::abs(fieldDx - (colW + 16.0f)) < 0.5f,
                          "两下拉 x 差 " + std::to_string(fieldDx) +
                              " 期望 " + std::to_string(colW + 16.0f));
    DOCTEST_CHECK(std::abs(field1->frame.width - field2->frame.width) < 0.5f);
    DOCTEST_CHECK(std::abs(field1->frame.height - field2->frame.height) < 0.5f);

    // ② 标签同排 + 同宽 + 标签→下拉间距一致 + 标签与控件垂直居中对齐（基线口径）
    DOCTEST_CHECK(std::abs(label1->frame.y - label2->frame.y) < 0.5f);
    DOCTEST_CHECK(std::abs(label1->frame.width - label2->frame.width) < 0.5f);
    const float gap1 = field1->frame.x - (label1->frame.x + label1->frame.width);
    const float gap2 = field2->frame.x - (label2->frame.x + label2->frame.width);
    DOCTEST_CHECK_MESSAGE(std::abs(gap1 - gap2) < 0.5f,
                          "标签→下拉间距 " + std::to_string(gap1) + " vs " +
                              std::to_string(gap2));
    DOCTEST_CHECK(gap1 > 0.0f);
    DOCTEST_CHECK(std::abs((label1->frame.y + label1->frame.height * 0.5f) -
                           (field1->frame.y + field1->frame.height * 0.5f)) <
                  0.5f);
    DOCTEST_CHECK(std::abs((label2->frame.y + label2->frame.height * 0.5f) -
                           (field2->frame.y + field2->frame.height * 0.5f)) <
                  0.5f);

    // ③ 标签单行（框高不越行盒 / 无换行 / 文本放得进框；E 批迁 FormRow 后
    // label 盒高 = 行高 roundFs(36)，单行约束由文本宽 ≤ 框宽保证）
    for (const core::dsl::Element* label : {label1, label2}) {
        DOCTEST_CHECK_MESSAGE(label->frame.height <= 36.5f,
                              "标签框高 " + std::to_string(label->frame.height));
        DOCTEST_CHECK_MESSAGE(label->text.find('\n') == std::string::npos,
                              "标签文案含换行：" + label->text);
        const float textW =
            module::settings::estimatedTextWidth(label->text, label->fontSize);
        DOCTEST_CHECK_MESSAGE(textW <= label->frame.width + 0.5f,
                              "标签文本宽 " + std::to_string(textW) + " > 框宽 " +
                                  std::to_string(label->frame.width));
    }
    DOCTEST_CHECK(std::string(label1->text) == "日志保留");
    DOCTEST_CHECK(std::string(label2->text) == "日志级别");

    // ④ 不与标题重叠；hint 并一行：两 hint 同 y、在控件行盒下方、各随其列，
    // 且内容底沿仍留 ≥16 下边距（卡高 144 包住 hint 行）
    DOCTEST_CHECK(field1->frame.y > card->frame.y + 38.0f);
    const auto* hint = ui.find("settings.card.log.hint");
    const auto* levelHint = ui.find("settings.card.log.level.hint");
    DOCTEST_REQUIRE(hint != nullptr);
    DOCTEST_REQUIRE(levelHint != nullptr);
    DOCTEST_CHECK(std::abs(hint->frame.y - levelHint->frame.y) < 0.5f);
    DOCTEST_CHECK(hint->frame.y >=
                  field1->frame.y + field1->frame.height);
    DOCTEST_CHECK(std::abs((levelHint->frame.x - hint->frame.x) - col2X) < 0.5f);
    DOCTEST_CHECK(hint->frame.y + hint->frame.height + 16.0f <=
                  card->frame.y + card->frame.height + 0.5f);

    mod->onStop();
    ::core::theme::setDark();
    return true;
})

// 行盒 / 行距 / 卡高随生效字号派生（roundFs 口径见 settings_ui_logic.h）
// 纯件例与 compose 例分工：
//   - 纯件例 = proxyCardHeightFor 在 100% 档与旧字面公式逐值相等（零回归锚）+
//     130% 档等于派生式字面期望；
//   - compose 例 = 三 tab 每卡行盒矩形两两不重叠（跨卡叠印同池判定；x 相离的同行
//     「标签|控件|说明」列不算重叠）+ 行盒 ⊆ 卡 frame + 派生钉值。
// 缩放守卫：fontScale 是进程级全局状态，用 RAII 还原（fail-fast REQUIRE 提前 return
// 时靠析构，尾部手动还原会漏）。
REGISTER_TEST(settings_fs_derive_pure,
              "settings: 行盒派生纯件 proxyCardHeightFor（100% 锚 + 130% 档）", {
    namespace ms = module::settings;
    struct FontScaleGuard {
        float prev;
        explicit FontScaleGuard(float s)
            : prev(::core::theme::fontScale()) {
            ::core::theme::setFontScale(s);
        }
        ~FontScaleGuard() { ::core::theme::setFontScale(prev); }
    };
    {
        FontScaleGuard g{1.0f};
        // 零回归锚：need155 三带布局字面公式（带2 y=16+28+12=56；无警告
        // 56+36+16=108；警告带 y=56+36+10=102，2 条容器 12+32+2=46 → 102+46+16=164）
        DOCTEST_CHECK_EQ(ms::proxyCardHeightFor(0), 108.0f);
        DOCTEST_CHECK_EQ(ms::proxyCardHeightFor(1), 146.0f);
        DOCTEST_CHECK_EQ(ms::proxyCardHeightFor(2), 164.0f);
        DOCTEST_CHECK_EQ(ms::roundFs(16.0f), 16.0f);
        DOCTEST_CHECK_EQ(ms::roundFs(28.0f), 28.0f);
    }
    {
        FontScaleGuard g{1.3f};
        // round(基准×1.3)：16→21 / 28→36 / 12→16 / 36→47 / 10→13 / 6→8 /
        // 2→3 / 16（下边距）→21
        DOCTEST_CHECK_EQ(ms::roundFs(16.0f), 21.0f);
        DOCTEST_CHECK_EQ(ms::roundFs(28.0f), 36.0f);
        // 带2 y=21+36+16=73；无警告 73+47+21=141；警告带 y=73+47+13=133，
        // 2 条容器 8×2+2×21+1×3=61 → 133+61+21=215
        DOCTEST_CHECK_EQ(ms::proxyCardHeightFor(0), 141.0f);
        DOCTEST_CHECK_EQ(ms::proxyCardHeightFor(2), 215.0f);
    }
    return true;
})

REGISTER_TEST(settings_card_rows_scale_derived,
              "settings: 卡片行盒派生（130% 不重叠 + 派生钉值，RAII 守卫）", {
    test_support::TestEnv env(kCfgPrefix, "fsderive", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "fsderive_cfg"));
    // 写显式全启用配置，全部卡参与几何判定
    module::settings::SettingsConfig cfg;
    cfg.enabledModules = {module::settings::kModuleIdHome,
                          module::settings::kModuleIdMarkdown,
                          module::settings::kModuleIdTodo,
                          module::settings::kModuleIdSettings,
                          module::settings::kModuleIdClaudeProxy};
    DOCTEST_REQUIRE(
        module::settings::SettingsStore(::core::appDatabase()).save(cfg).isOk());
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();  // 读临时 config：全模块启用、fontScale=100

    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;

    // 每卡参与判定的行元素（条件行——降级提示 / 警告行在 headless 默认档不渲染，
    // 不列入）。下拉字段包装（.ddwrap）随字号派生并入池。
    struct CardRows {
        int tab;
        const char* card;
        std::vector<const char*> rows;
    };
    // 开机自启动行（UAT6）按平台能力入池：win/mac 渲染、POSIX 兜底整行不建。
    // 151/152 批：字号行 + hint 删除；「动态背景」自外观卡迁入本卡行 2
    //（editor.fluid，无平台门控恒建）
    std::vector<const char*> editorRows = {"settings.card.editor.title"};
    if (platform::autostart::supported()) {
        editorRows.push_back("settings.card.editor.autostart.label");
        editorRows.push_back("settings.card.editor.autostart.desc");
        editorRows.push_back("settings.card.editor.autostart.sw.track");
    }
    editorRows.push_back("settings.card.editor.fluid.label");
    editorRows.push_back("settings.card.editor.fluid.desc");
    editorRows.push_back("settings.card.editor.fluid.sw.track");
    // need#578：浓度滑杆行 3 三元素入池（label/滑杆盒/右贴百分比——叠印与越卡
    // 覆盖随池免费拿到）
    editorRows.push_back("settings.card.editor.fluidint.label");
    editorRows.push_back("settings.card.editor.fluidint.slider");
    editorRows.push_back("settings.card.editor.fluidint.pct");
    std::vector<CardRows> kCards = {
        {0, "settings.card.appearance",
         {"settings.card.appearance.title",
          "settings.card.appearance.font.label",
          "settings.card.appearance.effect.label"}},
        {0, "settings.card.editor", editorRows},
        {0, "settings.card.proxy",
         {"settings.card.proxy.title",
          "settings.card.proxy.port.label", "settings.card.proxy.port.hint",
          "settings.card.proxy.pill.run",
          "settings.card.proxy.pill.takeover",
          "settings.card.proxy.autostart"}},
        {1, "settings.card.modules",
         {"settings.card.modules.title", "settings.card.modules.desc",
          "settings.card.modules.name.0", "settings.card.modules.rowdesc.0",
          "settings.card.modules.name.1", "settings.card.modules.rowdesc.1",
          "settings.card.modules.name.2", "settings.card.modules.rowdesc.2",
          "settings.card.modules.name.3", "settings.card.modules.rowdesc.3"}},
        {2, "settings.card.log",
         {"settings.card.log.title", "settings.card.log.label",
          "settings.card.log.hint", "settings.card.log.ddwrap",
          "settings.card.log.level.label", "settings.card.log.level.hint",
          "settings.card.log.level.ddwrap"}},
        {2, "settings.tab.log", {"settings.tab.log.title"}},
    };
    // 2026-10-27 用户真机拍板：独立全宽壁纸卡废除 → 壁纸 = 模块插拔卡第 7 格，
    // 格内三行按平台能力并入模块卡行池（supported 才建，归属卡 = modules 卡）。
    if (platform::wallpaper::supported()) {
        for (auto& cr : kCards) {
            if (std::string(cr.card) == "settings.card.modules") {
                cr.rows.push_back("settings.card.wallpaper.name");
                cr.rows.push_back("settings.card.wallpaper.rowdesc");
                cr.rows.push_back("settings.card.wallpaper.sw.track");
            }
        }
    }

    struct FontScaleGuard {
        float prev;
        explicit FontScaleGuard(float s)
            : prev(::core::theme::fontScale()) {
            ::core::theme::setFontScale(s);
        }
        ~FontScaleGuard() { ::core::theme::setFontScale(prev); }
    };

    // 判定 helper（返回空串 = 通过；框架断言宏展开含 return false，只能写在用例体里）：
    //   ① 行盒矩形两两不重叠（同 tab 全行池化，跨卡叠印也在此被抓）
    //   ② 卡 frame 两两不重叠 + 行盒 ⊆ 所属卡 frame（卡高没跟派生即红）
    //   ③ 派生钉值：行盒高 / y 偏移 == 字面期望（at 按 scale 三档选值）
    namespace ms = module::settings;
    const auto tabProblem = [&](eui::Ui& ui, int tab, float scale) {
        struct Rect {
            const char* id;
            float x0, y0, x1, y1;
        };
        std::vector<Rect> rowRects;
        std::vector<Rect> cardRects;
        const auto nearEq = [](float a, float b) {
            return std::fabs(a - b) < 0.01f;
        };
        for (const CardRows& cr : kCards) {
            if (cr.tab != tab) continue;
            const auto* card = ui.find(cr.card);
            if (card == nullptr) {
                return std::string("缺卡 ") + cr.card;
            }
            const float cardBottom = card->frame.y + card->frame.height;
            cardRects.push_back({cr.card, card->frame.x, card->frame.y,
                                 card->frame.x + card->frame.width,
                                 cardBottom});
            for (const char* rid : cr.rows) {
                const auto* row = ui.find(rid);
                if (row == nullptr) {
                    return std::string("缺行 ") + rid;
                }
                if (row->frame.y < card->frame.y - 0.5f ||
                    row->frame.y + row->frame.height > cardBottom + 0.5f) {
                    return std::string("行越卡: ") + rid + " 行底 " +
                           std::to_string(row->frame.y + row->frame.height) +
                           " 卡底 " + std::to_string(cardBottom);
                }
                rowRects.push_back({rid, row->frame.x, row->frame.y,
                                    row->frame.x + row->frame.width,
                                    row->frame.y + row->frame.height});
            }
        }
        for (size_t i = 0; i < rowRects.size(); ++i) {
            for (size_t j = i + 1; j < rowRects.size(); ++j) {
                const Rect& p = rowRects[i];
                const Rect& q = rowRects[j];
                if (p.x0 < q.x1 - 0.01f && q.x0 < p.x1 - 0.01f &&
                    p.y0 < q.y1 - 0.01f && q.y0 < p.y1 - 0.01f) {
                    return std::string("行盒叠印: ") + p.id + " × " + q.id;
                }
            }
        }
        for (size_t i = 0; i < cardRects.size(); ++i) {
            for (size_t j = i + 1; j < cardRects.size(); ++j) {
                const Rect& p = cardRects[i];
                const Rect& q = cardRects[j];
                if (p.x0 < q.x1 - 0.01f && q.x0 < p.x1 - 0.01f &&
                    p.y0 < q.y1 - 0.01f && q.y0 < p.y1 - 0.01f) {
                    return std::string("卡叠印: ") + p.id + " × " + q.id;
                }
            }
        }
    // 派生钉值（字面期望）。f(id) = frame 高，yOff = 两行 frame.y 差
        const auto heightOf = [&](const char* id) -> float {
            const auto* e = ui.find(id);
            return e != nullptr ? e->frame.height : -1.0f;
        };
        const auto yOf = [&](const char* id) -> float {
            const auto* e = ui.find(id);
            return e != nullptr ? e->frame.y : -1.0f;
        };
        const auto xOf = [&](const char* id) -> float {
            const auto* e = ui.find(id);
            return e != nullptr ? e->frame.x : -1.0f;
        };
        const auto widthOf = [&](const char* id) -> float {
            const auto* e = ui.find(id);
            return e != nullptr ? e->frame.width : -1.0f;
        };
        const auto pin = [&](const char* what, float got, float want) {
            if (!nearEq(got, want)) {
                return std::string(what) + " = " + std::to_string(got) +
                       "（期望 " + std::to_string(want) + "）";
            }
            return std::string();
        };
        std::string err;
    // 三档期望值按生产公式 roundFs(基准) = round(基准 × scale) 手算
        const auto at = [&](float a85, float a100, float a130) {
            return scale < 0.9f ? a85 : (scale > 1.1f ? a130 : a100);
        };
        if (tab == 0) {
            // E 批统一：标题盒字面 22（与 editor/modules 等卡同款、不随字号缩放），
            // desc 盒 roundFs(16) 派生
            // B6/F-69-3：cardTitle 盒 y/h 走 roundFs(基) → 三档 19/22/29
            err = pin("appearance.title 高", heightOf("settings.card.appearance.title"),
                      at(19.0f, 22.0f, 29.0f));
            // 151/152 批：appearance.desc 随动态背景迁卡清退；editor 字号行
            //（ddwrap）与 hint 删除。通用卡两行 = autostart（行 1，68 锚）+
            // fluid（行 2 = 行 1 底 + roundFs(6) = 104；POSIX 无行 1 则顶到 68）
            // bug565 后行顶锚走 .desc 盒（两行分支盒=行盒 rowY）；label 字高真
            // 居中后不再顶行——量 .label 得到的是 rowY+(rowH−textH)/2 的居中位
            if (err.empty())
                err = pin("editor.autostart 行顶（editorFontRowY=roundFs(68)）",
                          yOf("settings.card.editor.autostart.desc") -
                              yOf("settings.card.editor"),
                          at(58.0f, 68.0f, 88.0f));
            if (err.empty())
                err = pin("editor.autostart 开关高（字面 24）",
                          heightOf("settings.card.editor.autostart.sw.track"),
                          at(24.0f, 24.0f, 24.0f));
            if (err.empty()) {
                if (platform::autostart::supported()) {
                    err = pin("editor.fluid 行顶（行 1 底 + roundFs(6)=104）",
                              yOf("settings.card.editor.fluid.desc") -
                                  yOf("settings.card.editor"),
                              at(89.0f, 104.0f, 135.0f));
                } else {
                    err = pin("editor.fluid 行顶（POSIX 顶到行 1 位 68）",
                              yOf("settings.card.editor.fluid.desc") -
                                  yOf("settings.card.editor"),
                              at(58.0f, 68.0f, 88.0f));
                }
            }
            if (err.empty())
                err = pin("editor.fluid 开关高（字面 24）",
                          heightOf("settings.card.editor.fluid.sw.track"),
                          at(24.0f, 24.0f, 24.0f));
            if (err.empty())
                // need506：卡内增第 3 行 → 184→222；need568：与外观卡统一 222→240
                //（配对行高随两卡同值 240，max 语义不变）；need575 行 4 吃卡底呼吸位不抬卡高
                // need578：通用卡 +1 浓度滑杆行 → 两卡统一 240→279（三档 roundFs 值）
                err = pin("editor 卡高", heightOf("settings.card.editor"),
                          at(237.0f, 279.0f, 363.0f));
            if (err.empty())
                err = pin("appearance 卡高", heightOf("settings.card.appearance"),
                          at(237.0f, 279.0f, 363.0f));
            // 代理卡（UAT5 迁入通用 tab；bug#524 老板裁决：两状态胶囊与标题行等高 28）
            if (err.empty())
                err = pin("proxy.pill.run.bg 高（胶囊行盒 28，与标题行等高）",
                          heightOf("settings.card.proxy.pill.run.bg"),
                          at(24.0f, 28.0f, 36.0f));
            if (err.empty())
                err = pin("proxy 卡高（无警告）",
                          heightOf("settings.card.proxy"),
                          ms::proxyCardHeightFor(0));
        } else if (tab == 1) {
            err = pin("modules.name.0 高",
                      heightOf("settings.card.modules.name.0"),
                      ms::modulesNameH());
            if (err.empty() && !ms::modulesCardSingleColumn())
                // UAT3 多列分栏：同行异列 x 差 = 格宽+16。列数与生产同源
                //（modulesCardCols）：>2 列等分 + gap16（池#371 修后常规 4 列），
                // 两列走 columnX。>1.15 档降单列，该判据在单列档缺席。
                err = pin("modules 同行异列 x 差（格宽+16）",
                          xOf("settings.card.modules.name.1") -
                              xOf("settings.card.modules.name.0"),
                          [&] {
                              const float contentW =
                                  widthOf("settings.card.modules") - 56.0f;
                              const int cols = ms::modulesCardCols(
                                  ms::kModuleToggleCellCount(platform::
                                                                 wallpaper::
                                                                     supported()));
                              if (cols >= 3) {
                                  return (contentW -
                                          static_cast<float>(cols - 1) *
                                              16.0f) /
                                             static_cast<float>(cols) +
                                         16.0f;
                              }
                              float cellW = 0.0f;
                              float cell2X = 0.0f;
                              ui_kit::columnX(contentW, 16.0f, &cellW,
                                              &cell2X);
                              return cell2X;
                          }());
            if (err.empty()) {
                // B6/F-69-3：次行距 rowPitch。次行格 = 行主序下一行首格
                // name.<cols>（2 列→name.2；池#371 修后 4 列→name.4；
                // >1.15 档降单列隔两格→name.2 距 2×rowPitch）。
                const int colsN =
                    ms::modulesCardCols(
                        ms::kModuleToggleCellCount(
                            platform::wallpaper::supported()));
                const int nextRowCell =
                    ms::modulesCardSingleColumn() ? 2 : colsN;
                err = pin("modules 次行 y 差（rowPitch=roundFs(48)）",
                          yOf(("settings.card.modules.name." +
                               std::to_string(nextRowCell))
                                  .c_str()) -
                              yOf("settings.card.modules.name.0"),
                          ms::modulesCardSingleColumn()
                              ? 2.0f * ms::modulesRowPitch()
                              : ms::modulesRowPitch());
            }
            if (err.empty())
                err = pin("modules 行内偏移",
                          yOf("settings.card.modules.rowdesc.0") -
                              yOf("settings.card.modules.name.0"),
                          ms::modulesRowDescDy());
            if (err.empty())
                // B6/F-69-3：卡高内容派生（列数按字号档，格数含壁纸格）
                err = pin("modules 卡高",
                          heightOf("settings.card.modules"),
                          ms::modulesCardHeightFor(ms::kModuleToggleCellCount(
                              platform::wallpaper::supported())));
            // 壁纸末格（模块卡内末行）：格几何随常规格机制派生——
            // 行 y = roundFs(68) + row×roundFs(56)、开关行内偏移 +6（字面）。
            if (err.empty() && platform::wallpaper::supported()) {
                // 列数与生产同源（末行 row = (cells-1)/cols，池#371 修后 4 列）
                const int cols = ms::modulesCardCols(
                    ms::kModuleToggleCellCount(true));
                const int cells = ms::kModuleToggleCellCount(true);
                const float lastRow = static_cast<float>((cells - 1) / cols);
                err = pin("wallpaper.name 高（同常规格 name）",
                          heightOf("settings.card.wallpaper.name"),
                          ms::modulesNameH());
                if (err.empty())
                    err = pin("wallpaper 格行距（末行 × rowPitch）",
                              yOf("settings.card.wallpaper.name") -
                                  yOf("settings.card.modules.name.0"),
                              lastRow * ms::modulesRowPitch());
                if (err.empty())
                    err = pin("wallpaper 开关行顶（格 y+6，字面偏移）",
                              yOf("settings.card.wallpaper.sw.track") -
                                  yOf("settings.card.modules"),
                              ms::modulesGridTopY() +
                                  lastRow * ms::modulesRowPitch() + 6.0f);
                if (err.empty())
                    err = pin("wallpaper 开关高（字面 24）",
                              heightOf("settings.card.wallpaper.sw.track"),
                              at(24.0f, 24.0f, 24.0f));
            }
        } else {
    // 日志卡入派生池：UAT3 双列后两行同排（行 y=roundFs(68)、行高=logFieldHeight）、
    // hint 并一行（hintRowBelowY）、卡高 roundFs(144) 三档同缩放
            err = pin("log.label 高（FormRow label 盒=行高 logFieldHeight）",
                      heightOf("settings.card.log.label"),
                      at(31.0f, 36.0f, 47.0f));
            if (err.empty())
                err = pin("log.ddwrap 行顶（logDropdownOffsetY）",
                          yOf("settings.card.log.ddwrap") -
                              yOf("settings.card.log"),
                          at(58.0f, 68.0f, 88.0f));
            if (err.empty())
                err = pin("log.ddwrap 高（logFieldHeight=roundFs(36)）",
                          heightOf("settings.card.log.ddwrap"),
                          at(31.0f, 36.0f, 47.0f));
            if (err.empty())
                // 双列同排：级别行 y 从 116 收到 68（与保留行同锚）
                err = pin("log.level.ddwrap 行顶（同排 = logDropdownOffsetY）",
                          yOf("settings.card.log.level.ddwrap") -
                              yOf("settings.card.log"),
                          at(58.0f, 68.0f, 88.0f));
            if (err.empty())
                err = pin("log.hint 行顶（hintRowBelowY）",
                          yOf("settings.card.log.hint") -
                              yOf("settings.card.log"),
                          at(94.0f, 110.0f, 143.0f));
            if (err.empty())
                err = pin("log 卡高", heightOf("settings.card.log"),
                          at(122.0f, 144.0f, 187.0f));
        }
        return err;
    };

    // 断言宏展开含 return，只能留在用例体——helper 只收集问题串，逐 tab 一条
    const auto runAllTabs = [&](float scale) -> std::vector<std::string> {
        std::vector<std::string> problems;
        for (int tab : {0, 1, 2}) {
            if (!clickSettingsTab(*mod, screen, tab)) {
                problems.push_back("tab 切换失败: " + std::to_string(tab));
                continue;
            }
            eui::Ui ui;
            ui.begin(scale < 0.9f ? "fsderive85"
                                  : (scale > 1.1f ? "fsderive130"
                                                  : "fsderive100"));
            mod->compose(ui, screen);
            ui.end();
            ui.layout(screen.width, screen.height);
            problems.push_back(tabProblem(ui, tab, scale));
        }
        return problems;
    };

    // 100% 档（零回归锚）
    {
        FontScaleGuard g{1.0f};
        for (const std::string& problem : runAllTabs(1.0f)) {
            DOCTEST_CHECK_MESSAGE(problem.empty(), problem);
        }
    }
    // 130% 档：行盒随字号派生 → 两两不重叠
    {
        FontScaleGuard g{1.3f};
        for (const std::string& problem : runAllTabs(1.3f)) {
            DOCTEST_CHECK_MESSAGE(problem.empty(), problem);
        }
    }
    // 85% 档（kFontPresets[0]）：E 批统一后行 y/行高同走 roundFs 派生、卡高给足
    // 富余，字面几何不再溢出卡外（UAT5 删目录卡后 34 字面行高的兜底项已不存在）
    {
        FontScaleGuard g{0.85f};
        for (const std::string& problem : runAllTabs(0.85f)) {
            DOCTEST_CHECK_MESSAGE(problem.empty(), problem);
        }
    }

    mod->onStop();
    return true;
})

// 文案宽度纯件（③ 判据的来源）
REGISTER_TEST(settings_label_fit_pure,
              "settings: 文案宽度估算/单行适配/皮肤下拉宽度（不溢出判据）", {
    namespace ms = module::settings;
    // 估算口径钉死：ASCII 0.62em / 全角 1.0em（UTF-8 多字节按字符计一次）
    DOCTEST_CHECK(std::abs(ms::estimatedTextWidth("abc", 10.0f) - 18.6f) < 1e-3f);
    DOCTEST_CHECK(std::abs(ms::estimatedTextWidth("永久保留", 12.0f) - 48.0f) <
                  1e-3f);
    DOCTEST_CHECK(std::abs(ms::estimatedTextWidth("ab中文", 10.0f) -
                           (2.0f * 0.62f + 2.0f) * 10.0f) < 1e-3f);
    DOCTEST_CHECK(std::abs(ms::estimatedTextWidth("", 16.0f)) < 1e-3f);

    // 放得下 → 原文；放不下 → 截断 + U+2026，且含省略号后仍不超宽
    const std::string kLong = "super-long-skin-name-here";
    DOCTEST_CHECK(ms::fitControlLabel("robot", 178.0f, 16.0f) == "robot");
    const std::string fit = ms::fitControlLabel(kLong, 178.0f, 16.0f);
    DOCTEST_CHECK(fit != kLong);
    DOCTEST_CHECK(fit.size() >= 4u);  // ≥1 字符 + '…'(3 字节)
    DOCTEST_CHECK(fit.compare(fit.size() - 3u, 3u, "\xE2\x80\xA6") == 0);
    DOCTEST_CHECK_MESSAGE(ms::estimatedTextWidth(fit, 16.0f) <= 178.0f + 1e-3f,
                          "截断后宽 " +
                              std::to_string(ms::estimatedTextWidth(fit, 16.0f)));
    DOCTEST_CHECK(kLong.compare(0, fit.size() - 3u,
                                fit.substr(0, fit.size() - 3u)) == 0);
    return true;
})

REGISTER_TEST(settings_appearance_dropdown_popup_above_following_cards,
              "settings: appearance 卡下拉弹层盖过配对右侧邻卡（不被编辑器字号卡截断）", {
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    eui::Ui ui;
    ui.begin("apddesc");
    mod->compose(ui, screen);
    ui.end();
    ui.layout(screen.width, screen.height);

    // 主题选择器删除（D-12/E3）且字号行改滑杆（批I）后，改用窗口效果下拉弹层验证 z 序
    const auto* popup =
        ui.find("settings.card.appearance.effect.dd.popup");
    const auto* appearanceCard = ui.find("settings.card.appearance");
    const auto* editorCard = ui.find("settings.card.editor");
    DOCTEST_REQUIRE(popup != nullptr);
    DOCTEST_REQUIRE(appearanceCard != nullptr);
    DOCTEST_REQUIRE(editorCard != nullptr);

    DOCTEST_CHECK(popup->frame.y + popup->frame.height >
                  appearanceCard->frame.y + appearanceCard->frame.height);

    // 绘制序 = orderedChildren 顺序（后者在上）。弹层深嵌外观卡子树、与字号卡没有
    // 共同直接父——按「整卡抬层」语义（subtreeMaxZIndex 让含弹层的卡片整卡作为一个
    // 绘制单元与兄弟卡竞争）。UAT3 多列分栏后两卡经配对 row 成为兄弟（原先是滚动
    // 内容列里的上下兄弟，现在是同一 pair row 里的左右兄弟）：断言配对行内兄弟序，
    // 外观卡（z 40，含弹层链）必须排在字号卡（z 30）之后 = 盖过右侧邻卡。
    const core::dsl::Element* parent = nullptr;
    for (const auto& root : ui.roots()) {
        parent = commonParentOf(root.get(), appearanceCard, editorCard);
        if (parent != nullptr) break;
    }
    DOCTEST_REQUIRE(parent != nullptr);
    DOCTEST_CHECK(orderedIndexOf(parent, appearanceCard) >
                  orderedIndexOf(parent, editorCard));

    mod->onStop();
    ::core::theme::setDark();
    return true;
})

// UAT3 多列分栏几何钉值：
//   ① 两档窗口宽的列宽（ui_kit::columnX 单一来源）：最小窗 1000 → 页宽 792 →
//     contentW=712 → colW=348；默认窗 1600 → 页宽 1392 → contentW=1312 → colW=648；
//   ② 配对行：行宽 = contentW、行高 = max(对内卡高)（右卡矮于行高时下方留白不拉伸）；
//     右卡 x = 左卡 x + colW + 8（need224 批3：卡间距统一档 8，规范 §4.3）；
//   ③ modules 卡（UAT4 按用户拍板全宽撑满，原 cols1 批落单半宽）：宽 = contentW；
//   ④ 85% / 130% 档「卡高包住内容」：modules（2×2 格）/ editor（hint 下移）/
//     log（hint 并一行）三卡高随 roundFs 同缩放且内容底不出卡。
REGISTER_TEST(settings_card_pair_column_geometry,
              "settings: 多列分栏几何——两档 colW / 右卡 x / 行高 max / 85%与130% 包住", {
    test_support::TestEnv env(kCfgPrefix, "pairgeom", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "pairgeom_cfg"));
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();

    struct FontScaleGuard {
        float prev;
        explicit FontScaleGuard(float s)
            : prev(::core::theme::fontScale()) {
            ::core::theme::setFontScale(s);
        }
        ~FontScaleGuard() { ::core::theme::setFontScale(prev); }
    };
    const auto nearEq = [](float a, float b) {
        return std::abs(a - b) < 0.5f;
    };

    // ①②③ 两档窗口宽的配对几何（100% 档：appearance 240 | editor 240（need568
    // 两卡统一）→ 行高 240）
    for (const float pageW : {792.0f, 1392.0f}) {
        FontScaleGuard g{1.0f};
        eui::Screen screen;
        screen.width = pageW;
        screen.height = 1000.0f;
        DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 0));   // 通用 tab（跨迭代复位）
        eui::Ui ui;
        ui.begin(pageW < 1000.0f ? "pairgeo_min" : "pairgeo_def");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);

        const float contentW = pageW - ui_kit::density::pageInsetV() * 2.0f;   // 页内边距随平台密度档
        float colWant = 0.0f;
        ui_kit::columnX(contentW, 8.0f, &colWant, nullptr);  // 卡间距统一档 8（§4.3）
        const auto* pair = ui.find("settings.cards.pair.0");
        const auto* appearance = ui.find("settings.card.appearance");
        const auto* editor = ui.find("settings.card.editor");
        DOCTEST_REQUIRE(pair != nullptr);
        DOCTEST_REQUIRE(appearance != nullptr);
        DOCTEST_REQUIRE(editor != nullptr);
        DOCTEST_CHECK_MESSAGE(nearEq(appearance->frame.width, colWant),
                              "appearance 宽 " +
                                  std::to_string(appearance->frame.width) +
                                  " 期望 " + std::to_string(colWant));
        DOCTEST_CHECK(nearEq(editor->frame.width, colWant));
        DOCTEST_CHECK(nearEq(editor->frame.x,
                             appearance->frame.x + colWant + 8.0f));
        DOCTEST_CHECK(nearEq(pair->frame.width, contentW));
        // 行高 = max(对内卡高)：need578 两卡统一 279 → 行高 279，
        // editor 保持自身卡高（kEditorFontCardHeight 同值）
        DOCTEST_CHECK(nearEq(pair->frame.height, 279.0f));
        DOCTEST_CHECK(nearEq(appearance->frame.height, 279.0f));
        DOCTEST_CHECK(nearEq(editor->frame.height,
                             module::settings::kEditorFontCardHeight));
        // 两卡同排（行顶同 y）且都在行内
        DOCTEST_CHECK(nearEq(appearance->frame.y, pair->frame.y));
        DOCTEST_CHECK(nearEq(editor->frame.y, pair->frame.y));

        // UAT4：modules 卡按用户拍板改全宽（原 cols1 批落单半宽）——宽 = contentW
        DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 1));
        eui::Ui uiM;
        uiM.begin("pairgeo_modules");
        mod->compose(uiM, screen);
        uiM.end();
        uiM.layout(screen.width, screen.height);
        const auto* modulesCard = uiM.find("settings.card.modules");
        DOCTEST_REQUIRE(modulesCard != nullptr);
        DOCTEST_CHECK_MESSAGE(nearEq(modulesCard->frame.width, contentW),
                              "modules 宽 " +
                                  std::to_string(modulesCard->frame.width) +
                                  " 期望 " + std::to_string(contentW));
        DOCTEST_CHECK(nearEq(modulesCard->frame.x, appearance->frame.x));
    }

    // ④ 85% / 130% 档「卡高包住内容」（逐卡：卡高 == roundFs(常量)，尾行/hint 底 ≤ 卡底）
    for (const float scale : {0.85f, 1.3f}) {
        FontScaleGuard g{scale};
        // B6/F-69-3：模块卡高改内容派生（>1.15 档两列降单列），与生产同源取值
        const float modulesH = module::settings::modulesCardHeightFor(
            module::settings::kModuleToggleCellCount(
                ::platform::wallpaper::supported()));
        const float editorH = module::settings::roundFs(
            module::settings::kEditorFontCardHeight);
        const float logH = module::settings::roundFs(
            module::settings::kLogSettingsCardHeight);
        eui::Screen screen;
        screen.width = 1392.0f;
        screen.height = 1000.0f;
        DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 0));   // 通用 tab（跨迭代复位）

        // 通用 tab：通用卡末行（151/152 批后 = fluid 行，POSIX 无行 1 时亦末行）
        // 底不出卡 + 配对行高随档位缩放（max 语义）
        eui::Ui ui;
        ui.begin(scale < 0.9f ? "pairgeo85" : "pairgeo130");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);
        const auto* editor = ui.find("settings.card.editor");
        const auto* fluidTrack = ui.find("settings.card.editor.fluid.sw.track");
        const auto* appearance = ui.find("settings.card.appearance");
        const auto* pair = ui.find("settings.cards.pair.0");
        DOCTEST_REQUIRE(editor != nullptr);
        DOCTEST_REQUIRE(fluidTrack != nullptr);
        DOCTEST_REQUIRE(appearance != nullptr);
        DOCTEST_REQUIRE(pair != nullptr);
        DOCTEST_CHECK(nearEq(editor->frame.height, editorH));
        DOCTEST_CHECK(fluidTrack->frame.y + fluidTrack->frame.height <=
                      editor->frame.y + editor->frame.height + 0.5f);
        const float appearanceH = module::settings::roundFs(
            module::settings::kAppearanceCardHeight);
        DOCTEST_CHECK(nearEq(pair->frame.height,
                             std::max(appearanceH, editorH)));

        // 模块 tab：格子次行 desc 底不出卡（壁纸为第 7 格，id 无数字后缀；
        // 格存在性按平台判据门控——wallpaper 格仅 platform::wallpaper::supported()
        // 时建，macOS 第二阶段 ObjC++ 前整格不建，与其他用例的 supported() 门控同口径）
        DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 1));
        eui::Ui uiM;
        uiM.begin(scale < 0.9f ? "pairgeoM85" : "pairgeoM130");
        mod->compose(uiM, screen);
        uiM.end();
        uiM.layout(screen.width, screen.height);
        const auto* modulesCard = uiM.find("settings.card.modules");
        DOCTEST_REQUIRE(modulesCard != nullptr);
        DOCTEST_CHECK(nearEq(modulesCard->frame.height, modulesH));
        if (platform::wallpaper::supported()) {
            const auto* rowdesc3 = uiM.find("settings.card.wallpaper.rowdesc");
            DOCTEST_REQUIRE(rowdesc3 != nullptr);
            DOCTEST_CHECK(rowdesc3->frame.y + rowdesc3->frame.height <=
                          modulesCard->frame.y + modulesCard->frame.height + 0.5f);
        }

        // 日志 tab：hint 并一行底不出卡
        DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 2));
        eui::Ui uiL;
        uiL.begin(scale < 0.9f ? "pairgeoL85" : "pairgeoL130");
        mod->compose(uiL, screen);
        uiL.end();
        uiL.layout(screen.width, screen.height);
        const auto* logCard = uiL.find("settings.card.log");
        const auto* logHint = uiL.find("settings.card.log.hint");
        const auto* levelHint = uiL.find("settings.card.log.level.hint");
        DOCTEST_REQUIRE(logCard != nullptr);
        DOCTEST_REQUIRE(logHint != nullptr);
        DOCTEST_REQUIRE(levelHint != nullptr);
        DOCTEST_CHECK(nearEq(logCard->frame.height, logH));
        DOCTEST_CHECK(logHint->frame.y + logHint->frame.height <=
                      logCard->frame.y + logCard->frame.height + 0.5f);
        DOCTEST_CHECK(levelHint->frame.y + levelHint->frame.height <=
                      logCard->frame.y + logCard->frame.height + 0.5f);
        // 下拉两列 x 差 = 卡内列宽+16（columnX(卡宽−56) 单一来源，与卡级配对列宽不同源）
        const auto* field1 = uiL.find("settings.card.log.dd.field");
        const auto* field2 = uiL.find("settings.card.log.level.dd.field");
        DOCTEST_REQUIRE(field1 != nullptr);
        DOCTEST_REQUIRE(field2 != nullptr);
        float logCellW = 0.0f;
        float logCell2X = 0.0f;
        ui_kit::columnX(logCard->frame.width - 56.0f, 16.0f, &logCellW,
                        &logCell2X);
        DOCTEST_CHECK(nearEq(field2->frame.x - field1->frame.x, logCell2X));
    }

    // ⑤ 同步 tab：github_sync 卡高恒 roundFs(kGithubSyncCardHeight)（UAT4 起不
    // 按启用态折叠；UAT5 方案 A 三段式后常量改在 settings_ui_logic.h 按最坏行序
    // 复算，本断言与注册表同源取值、常量一改自动跟随）
    {
        FontScaleGuard g{1.0f};
        eui::Screen screen;
        screen.width = 1392.0f;
        screen.height = 1000.0f;
        DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 3));
        eui::Ui uiS;
        uiS.begin("pairgeo_sync");
        mod->compose(uiS, screen);
        uiS.end();
        uiS.layout(screen.width, screen.height);
        const auto* syncCard = uiS.find("settings.card.github_sync");
        DOCTEST_REQUIRE(syncCard != nullptr);
        const float wantH = module::settings::roundFs(
            module::settings::kGithubSyncCardHeight);
        DOCTEST_CHECK_MESSAGE(nearEq(syncCard->frame.height, wantH),
                              "github_sync 卡高 " +
                                  std::to_string(syncCard->frame.height) +
                                  " 期望(恒满高) " + std::to_string(wantH));
        // H28: 420 = S4.2 后最小窗可用高恰好值（600−144−20−16；S1.2 #24 时代 362）。
        // 100%/85% 档零滚动（420/357 ≤ 可用高），115%/130% 档（483/546）设计内滚动。
        const float heightTiers[][2] = {{0.85f, 357.0f}, {1.0f, 420.0f},
                                        {1.15f, 483.0f}, {1.3f, 546.0f}};
        for (const auto& kv : heightTiers) {
            FontScaleGuard g2{kv[0]};
            const float h = module::settings::roundFs(
                module::settings::kGithubSyncCardHeight);
            DOCTEST_CHECK_MESSAGE(nearEq(h, kv[1]),
                                  "kGithubSyncCardHeight@" +
                                      std::to_string(kv[0]) + " 档 = " +
                                      std::to_string(h) + " 期望 " +
                                      std::to_string(kv[1]) +
                                      "（零滚动收口常量被改？）");
        }
    }

    mod->onStop();
    ::core::theme::setDark();
    return true;
})

// 按钮在「位置重置」左侧同排（间距 8）、文案 / 点击回调齐备。
// 卡高保持 120（内容底沿 104 不变 → contentKey 不变，不触发滚动高度重测）
REGISTER_TEST(settings_port_esc_discards_draft,
              "settings: 端口草稿 Esc=丢弃回落已应用端口，不触发应用（headless）", {
    test_support::TestEnv env(kCfgPrefix, "portesc", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "portesc_cfg"));
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    // 端口输入在代理卡（UAT5 迁「通用」tab）
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 0));
    eui::Ui ui;
    auto frame = [&](const char* page) {
        ui.begin(page);
        mod->compose(ui, screen);
        ui.end();
    };

    // 初始显示已应用端口 8888
    frame("pe1");
    const auto* shown1 = ui.find("settings.card.proxy.port.input.text");
    DOCTEST_REQUIRE(shown1 != nullptr);
    DOCTEST_CHECK_EQ(shown1->text, std::string("8888"));

    // Ctrl+A 全选后输入 → 替换成合法草稿 9999（不替换会追加成非法值，apply 校验
    // 失败即早退，失去「Esc 是否触发 apply」的判别力）
    auto* input = ui.find("settings.card.proxy.port.input.hit");
    DOCTEST_REQUIRE(input != nullptr);
    DOCTEST_REQUIRE(input->onTextInput != nullptr);
    eui::KeyEvent selectAll;
    selectAll.key = eui::InputKey::A;
    selectAll.action = eui::KeyAction::Press;
    test_support::setShortcutModifier(selectAll.modifiers);
    input->onKeyEvent(selectAll);
    eui::TextInputEvent t;
    t.text = "9999";
    input->onTextInput(t);
    frame("pe2");
    const auto* shown2 = ui.find("settings.card.proxy.port.input.text");
    DOCTEST_REQUIRE(shown2 != nullptr);
    DOCTEST_CHECK_EQ(shown2->text, std::string("9999"));   // 草稿已显示

    // Esc = onCancel：丢弃草稿、回落 8888；配置与代理均未被触碰
    auto* input2 = ui.find("settings.card.proxy.port.input.hit");
    DOCTEST_REQUIRE(input2 != nullptr);
    DOCTEST_REQUIRE(input2->onKeyEvent != nullptr);
    eui::KeyEvent esc;
    esc.key = eui::InputKey::Escape;
    esc.action = eui::KeyAction::Press;
    DOCTEST_CHECK(input2->onKeyEvent(esc));   // 被 onCancel 消费
    frame("pe3");
    const auto* shown3 = ui.find("settings.card.proxy.port.input.text");
    DOCTEST_REQUIRE(shown3 != nullptr);
    DOCTEST_CHECK_EQ(shown3->text, std::string("8888"));   // 草稿清空回落

    // 未落盘：配置仍是默认 8888
    module::settings::SettingsStore store(::core::appDatabase());
    DOCTEST_CHECK_EQ(store.load().proxyPort, 8888);

    mod->onStop();
    ::core::theme::setDark();
    return true;
})

// 设置页 Ctrl+S 保存快捷键（headless）
// 设置页除端口草稿外全部即时落盘，Ctrl+S 语义 = 提交待决草稿（=「应用」按钮全链路，
// 含 ClaudeService 端口同步），无待决时显式重写落盘（「已保存」回显原在页头副标题，
// UAT5 页头小字删除后无渲染面，落盘效果以 app_config 行为准）。
// 服务注册 + 代理启动用于验证代理运行中的 Ctrl+S 分支。
REGISTER_TEST(settings_ctrl_s_save_shortcut,
              "settings: Ctrl+S 提交端口草稿 / 显式落盘", {
    test_support::TestEnv env(kCfgPrefix, "ctrls", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "ctrls_cfg"));
    module::claude::ClaudeService svc(env.db->db());
    module::claude::ClaudeService::setGlobal(&svc);
    ScopedClaudeProxy proxyForSettings;  // 设置页经定位器取代理运行面
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
        // 端口输入 / 重新生成按钮在「通用」tab（UAT5 代理卡迁入）
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 0));
    eui::Ui ui;
    auto frame = [&](const char* page) {
        ui.begin(page);
        mod->compose(ui, screen);
        ui.end();
    };
        // Ctrl+S（修饰位按平台取，见 setShortcutModifier）
    auto ctrlS = [](eui::KeyAction action) {
        eui::KeyEvent e;
        e.key = eui::InputKey::S;
        e.action = action;
        test_support::setShortcutModifier(e.modifiers);
        return e;
    };

    // 1) 无草稿：Ctrl+S → 配置落库（onStart 只读不写，此处才出现行）
        // 「落盘了没有」看 app_config 的那一行在不在
    DOCTEST_CHECK(test_support::readRawConfigRow(
                      ::core::appDatabase(), "config.json:claudeProxyPort").empty());
    DOCTEST_CHECK(mod->onKeyEvent(ctrlS(eui::KeyAction::Press)));
    DOCTEST_CHECK(!test_support::readRawConfigRow(
                      ::core::appDatabase(), "config.json:claudeProxyPort").empty());
    {
        module::settings::SettingsStore store(::core::appDatabase());
        DOCTEST_CHECK_EQ(store.load().proxyPort, 8888);
    }
    // 2) 门控：裸 S（无 Ctrl）/ Release / 其他 Ctrl 组合 → 不消费
    {
        eui::KeyEvent plain;
        plain.key = eui::InputKey::S;
        plain.action = eui::KeyAction::Press;
        DOCTEST_CHECK(!mod->onKeyEvent(plain));
        DOCTEST_CHECK(!mod->onKeyEvent(ctrlS(eui::KeyAction::Release)));
        eui::KeyEvent ctrlA = ctrlS(eui::KeyAction::Press);
        ctrlA.key = eui::InputKey::A;
        DOCTEST_CHECK(!mod->onKeyEvent(ctrlA));
        eui::KeyEvent ctrlAltS = ctrlS(eui::KeyAction::Press);
        ctrlAltS.modifiers.alt = true;
        DOCTEST_CHECK(!mod->onKeyEvent(ctrlAltS));
    }
    // 3) 端口草稿 ≠ 已应用端口 → Ctrl+S 提交草稿（ClaudeService::configuredProxyPort
    //    同步；代理未运行 → 状态文案见 settings_module.cpp 的 applyProxyPort）
    frame("css2");
    {
        auto* input = ui.find("settings.card.proxy.port.input.hit");
        DOCTEST_REQUIRE(input != nullptr);
        DOCTEST_REQUIRE(input->onKeyEvent != nullptr);
        DOCTEST_REQUIRE(input->onTextInput != nullptr);
        eui::KeyEvent selectAll;
        selectAll.key = eui::InputKey::A;
        selectAll.action = eui::KeyAction::Press;
        test_support::setShortcutModifier(selectAll.modifiers);
        input->onKeyEvent(selectAll);           // Ctrl+A 全选
        eui::TextInputEvent t;
        t.text = "9001";
        input->onTextInput(t);                  // 替换 → draft = "9001"
    }
    frame("css3");
    DOCTEST_CHECK(mod->onKeyEvent(ctrlS(eui::KeyAction::Press)));
    {
        module::settings::SettingsStore store(::core::appDatabase());
        DOCTEST_CHECK_EQ(store.load().proxyPort, 9001);
    }
    DOCTEST_CHECK_EQ(svc.configuredProxyPort(), 9001);
    // 4) 代理运行中再按 Ctrl+S：draft 已应用，走显式落盘分支
    auto started = svc.startProxy("127.0.0.1", 0);
    DOCTEST_REQUIRE(started.isOk());
    frame("css4");
    DOCTEST_CHECK(mod->onKeyEvent(ctrlS(eui::KeyAction::Press)));

    svc.stopProxy();
    module::claude::ClaudeService::setGlobal(nullptr);
    mod->onStop();
    ::core::theme::setDark();
    return true;
})

// 跟随系统主题（themeMode 三档 + platform::prefersDarkTheme）

REGISTER_TEST(settings_theme_mode_roundtrip_and_legacy,
              "settings: themeMode 默认 auto/读写往返/非法值回落（spec缩水 A）", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg12", true);
    using namespace module::settings;
    const auto path = test_support::tempConfigFile(kCfgPrefix, "thememode");
    removeQuietly(path);
    SettingsStore store(::core::appDatabase());

    // 无配置 → 默认 auto
    DOCTEST_CHECK_EQ(store.load().themeMode, std::string(kThemeModeAuto));

    // 三档读写往返；theme 键随 darkTheme 同步写（main.cpp 启动通道）
    SettingsConfig light;
    light.themeMode = kThemeModeLight;
    light.darkTheme = false;
    DOCTEST_REQUIRE(store.save(light).isOk());
    {
        const auto loaded = store.load();
        DOCTEST_CHECK_EQ(loaded.themeMode, std::string(kThemeModeLight));
        DOCTEST_CHECK_FALSE(loaded.darkTheme);
    }
    SettingsConfig dark;
    dark.themeMode = kThemeModeDark;
    dark.darkTheme = true;
    DOCTEST_REQUIRE(store.save(dark).isOk());
    {
        const auto loaded = store.load();
        DOCTEST_CHECK_EQ(loaded.themeMode, std::string(kThemeModeDark));
        DOCTEST_CHECK(loaded.darkTheme);
    }

    // themeMode 键缺失 → auto（只认 themeMode 键，不从 theme 键派生）
    {
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), R"({"theme": "light"})"));
    }
    DOCTEST_CHECK_EQ(store.load().themeMode, std::string(kThemeModeAuto));

        // themeMode 非法值 → auto
    {
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), R"({"themeMode": "neon", "theme": "light"})"));
    }
    DOCTEST_CHECK_EQ(store.load().themeMode, std::string(kThemeModeAuto));
    {
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), R"({"themeMode": "neon"})"));
    }
    DOCTEST_CHECK_EQ(store.load().themeMode, std::string(kThemeModeAuto));

    // sanitized：未知档收敛 auto（纯函数，不经 platform）
    SettingsConfig bad;
    bad.themeMode = "sepia";
    DOCTEST_CHECK_EQ(SettingsStore::sanitized(bad).themeMode,
                     std::string(kThemeModeAuto));
    removeQuietly(path);
    return true;
})

REGISTER_TEST(settings_resolve_theme_dark_matrix,
              "settings: resolveThemeDark 纯函数矩阵（spec缩水 A）", {
    using namespace module::settings;
    DOCTEST_CHECK(resolveThemeDark(kThemeModeDark, false));
    DOCTEST_CHECK(resolveThemeDark(kThemeModeDark, true));
    DOCTEST_CHECK_FALSE(resolveThemeDark(kThemeModeLight, true));
    DOCTEST_CHECK_FALSE(resolveThemeDark(kThemeModeLight, false));
    DOCTEST_CHECK(resolveThemeDark(kThemeModeAuto, true));
    DOCTEST_CHECK_FALSE(resolveThemeDark(kThemeModeAuto, false));
    // 未知 mode 按 auto 语义防御
    DOCTEST_CHECK(resolveThemeDark("neon", true));
    return true;
})

REGISTER_TEST(settings_theme_auto_follows_platform,
              "settings: auto 模式 onStart 解析跟系统深浅（platform 检测，spec缩水 A）", {
    test_support::TestEnv env(kCfgPrefix, "thauto", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "thauto_cfg"));
    {
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), R"({"themeMode": "auto", "theme": "dark"})"));
    }
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    // 落盘的 theme=dark 是陈旧值；auto 解析后实际档必须等于本机系统检测结果（机器无关）
    const bool systemDark = platform::prefersDarkTheme();
    DOCTEST_CHECK_EQ(::core::theme::current().isDark, systemDark);
    mod->onStop();
    ::core::theme::setDark();
    return true;
})

// 主题模式下拉测试已随主题选择器删除（D-12/E3 去功能例外）移除——WeChat 皮肤即主题、暗色延后 D-04。

// 编辑器字号可配（SettingsConfig + settings UI + 通道写入）

REGISTER_TEST(settings_editor_font_size_roundtrip_clamp,
              "settings: editorFontSize 默认 15/读写往返/越界钳制（spec缩水 B）", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg13", true);
    using namespace module::settings;
    const auto path = test_support::tempConfigFile(kCfgPrefix, "edfont");
    removeQuietly(path);
    SettingsStore store(::core::appDatabase());

    // 默认 15 = fontSizeBody token 基准
    DOCTEST_CHECK_EQ(store.load().editorFontSize, kDefaultEditorFontSize);

    // 读写往返
    SettingsConfig cfg;
    cfg.editorFontSize = 17;
    DOCTEST_REQUIRE(store.save(cfg).isOk());
    DOCTEST_CHECK_EQ(store.load().editorFontSize, 17);

    // sanitized 钳制 [10,32]
    SettingsConfig lo;
    lo.editorFontSize = 5;
    DOCTEST_CHECK_EQ(SettingsStore::sanitized(lo).editorFontSize,
                     kMinEditorFontSize);
    SettingsConfig hi;
    hi.editorFontSize = 999;
    DOCTEST_CHECK_EQ(SettingsStore::sanitized(hi).editorFontSize,
                     kMaxEditorFontSize);

    // 存量文件无该键 → 默认 15
    {
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), R"({"theme": "dark", "logRetentionDays": 30})"));
    }
    DOCTEST_CHECK_EQ(store.load().editorFontSize, 15);
    removeQuietly(path);
    return true;
})

// 151 批（2026-11-03 老板令）：设置侧「字号」行删除（被字号缩放替代；md 编辑器
// 仍经 mdEditorFontSize() 消费 editorFontSize 通道，键与通道保留待 B4 复用）。
// 随 UI 行一并退场的两条用例（断言对象 = 已删节点，无新宿主可迁）：
//   - settings_editor_font_dropdown_applies_channel（编辑器字号下拉点档 → 通道+落盘）
//   - settings_editor_font_hint_fits_all_tiers（编辑器字号 hint 四档单行适配）
// 通道/持久化键本身的读写钳制护栏仍在 settings_editor_font_size_roundtrip_clamp。

// UAT6「字号设置无效，起码没实时生效」：字号缩放滑杆（批I 改 80-130% 无级，原四档
// 下拉退役）拖到最大档必须即时写 core::theme（token 重建当帧可见），且 apply 路径
// 显式请求下一帧 compose（不依赖输入顺带触发的 composeRequested）+ 落盘。
REGISTER_TEST(settings_font_scale_slider_applies_live,
              "settings: 字号缩放滑杆拖到 130% → fontScale/token 即时生效 + 请求重排 + 落盘", {
    test_support::TestEnv env(kCfgPrefix, "fontui", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "fontui_cfg"));
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    eui::Ui ui;
    ui.begin("fontui");
    mod->compose(ui, screen);
    ui.end();

    // 通用 tab（默认）外观卡的字号缩放滑杆在场
    const auto* sliderEl = ui.find("settings.card.appearance.font.slider");
    DOCTEST_REQUIRE(sliderEl != nullptr);
    // 清掉 compose 期可能遗留的唤醒位，回调后的置位才可归因于 apply 路径
    (void)::core::platform::consumeUiUpdate();
    // 拖到最大 ratio=1.0 → 量化 130% → 通道 + token 即时生效 + 显式请求重排 + 持久化
    DOCTEST_REQUIRE(sliderEl->onSliderValueChanged != nullptr);
    sliderEl->onSliderValueChanged(1.0f);
    DOCTEST_CHECK_EQ(::core::theme::fontScale(), 1.3f);
    DOCTEST_CHECK_EQ(::core::theme::current().sizes.fontSizeBody, 14.0f * 1.3f);
    DOCTEST_CHECK(::core::platform::consumeUiUpdate());
    module::settings::SettingsStore store(::core::appDatabase());
    DOCTEST_CHECK_EQ(store.load().fontScalePercent, 130);

    mod->onStop();
    ::core::theme::setFontScale(1.0f);  // 恢复档位默认
    ::core::theme::setDark();           // onStart 的 auto 解析可能 setLight，防串扰
    return true;
})

// 关于文案纯函数（版本 / EUI-NEO rev / 构建信息，CMake 注入宏）
// 设置页关于卡已拆成独立模块 module_about，settings_config.cpp 的 about* 函数为死代码。
// 纯函数测试保留，防宏注入回归。

// 版本断言与真值同源的前提：本 TU 必须拿到与 devdesk_module_settings **同一**
// PROJECT_VERSION 注入的 DEVDESK_VERSION 宏（tests/CMakeLists.txt 的
// target_compile_definitions）。缺了就是编译期硬失败，不让断言退化成假绿。
#ifndef DEVDESK_VERSION
#error "devdesk_tests 缺 DEVDESK_VERSION 宏注入（见 tests/CMakeLists.txt）"
#endif

REGISTER_TEST(settings_about_text_helpers,
              "settings: aboutVersionLine/aboutEuiNeoLine 纯函数（spec缩水 C）", {
    // 期望版本段取自 DEVDESK_VERSION 宏——写死版本号会在真值涨版后恒红，
    // 且与 settings_config.cpp 构造 aboutVersionLine() 的宏不同源。
    const std::string expectPrefix = std::string("DevDesk ") + DEVDESK_VERSION;
    const std::string v = module::settings::aboutVersionLine();
    DOCTEST_CHECK_MESSAGE(v.rfind(expectPrefix, 0) == 0,
                          "actual=[" + v + "] expected_prefix=[" + expectPrefix + "]");
    // 格式不变式（不依赖具体版本值）：
    // "DevDesk <版本> · <构建类型> · 构建 <日期> <时刻>"
    DOCTEST_CHECK(v.rfind(expectPrefix + " · ", 0) == 0);
    DOCTEST_CHECK(v.find(" · 构建 ") != std::string::npos);
        // 前缀比对已直接证明注入生效
    const std::string e = module::settings::aboutEuiNeoLine();
    DOCTEST_CHECK(e.find("EUI-NEO rev") != std::string::npos);
    // 消费政策（ADR 0006）：不锁版本、每次用最新源码——关于文案不得再出现
    // 「最低依赖 rev」（该机制已于 2026-10-26 随政策清理删除）
    DOCTEST_CHECK(e.find("最低依赖 rev") == std::string::npos);
    DOCTEST_CHECK(e.find("min") == std::string::npos);
    return true;
})

// 日志级别可配（SettingsConfig + core::log::setLevel 应用）

REGISTER_TEST(settings_log_level_roundtrip_matrix,
              "settings: logLevel 默认 INFO/读写往返/未知收敛/parseLogLevel 矩阵（spec缩水 D）", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg14", true);
    using namespace module::settings;
    const auto path = test_support::tempConfigFile(kCfgPrefix, "loglevel");
    removeQuietly(path);
    SettingsStore store(::core::appDatabase());

    // 默认 INFO
    DOCTEST_CHECK_EQ(store.load().logLevel, std::string(kLogLevelInfo));

    // 四档读写往返
    SettingsConfig cfg;
    cfg.logLevel = kLogLevelDebug;
    DOCTEST_REQUIRE(store.save(cfg).isOk());
    DOCTEST_CHECK_EQ(store.load().logLevel, std::string(kLogLevelDebug));
    cfg.logLevel = kLogLevelWarn;
    DOCTEST_REQUIRE(store.save(cfg).isOk());
    DOCTEST_CHECK_EQ(store.load().logLevel, std::string(kLogLevelWarn));
    cfg.logLevel = kLogLevelError;
    DOCTEST_REQUIRE(store.save(cfg).isOk());
    DOCTEST_CHECK_EQ(store.load().logLevel, std::string(kLogLevelError));

    // 未知值（含小写/脏值）→ sanitized 收敛 INFO
    SettingsConfig bad;
    bad.logLevel = "verbose";
    DOCTEST_CHECK_EQ(SettingsStore::sanitized(bad).logLevel,
                     std::string(kLogLevelInfo));
    bad.logLevel = "debug";  // 大小写敏感
    DOCTEST_CHECK_EQ(SettingsStore::sanitized(bad).logLevel,
                     std::string(kLogLevelInfo));

    // parseLogLevel 矩阵（Trace/Fatal 字面量不开放 → Info）
    DOCTEST_CHECK(parseLogLevel(kLogLevelDebug) ==
                  core::log::Level::Debug);
    DOCTEST_CHECK(parseLogLevel(kLogLevelWarn) == core::log::Level::Warn);
    DOCTEST_CHECK(parseLogLevel(kLogLevelError) == core::log::Level::Error);
    DOCTEST_CHECK(parseLogLevel(kLogLevelInfo) == core::log::Level::Info);
    DOCTEST_CHECK(parseLogLevel("TRACE") == core::log::Level::Info);
    DOCTEST_CHECK(parseLogLevel("") == core::log::Level::Info);
    removeQuietly(path);
    return true;
})

REGISTER_TEST(settings_log_level_applied_on_start_and_click,
              "settings: 日志级别 onStart 恢复 + 下拉切档即时应用（spec缩水 D headless）", {
    test_support::TestEnv env(kCfgPrefix, "loglvl", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "loglvl_cfg"));
    {
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), R"({"logLevel": "WARN"})"));
    }
    const core::log::Level prev = core::log::level();
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    // 持久化 WARN 档在 onStart 即应用
    DOCTEST_CHECK(core::log::level() == core::log::Level::Warn);

    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    // 日志级别下拉在「日志」tab
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 2));
    eui::Ui ui;
    ui.begin("loglvl");
    mod->compose(ui, screen);
    ui.end();
    DOCTEST_CHECK(ui.find("settings.card.log.level.dd") != nullptr);

    // 点第 1 项 DEBUG → 运行时 + 落盘同步
    const auto* item = ui.find("settings.card.log.level.dd.item.0");
    DOCTEST_REQUIRE(item != nullptr);
    DOCTEST_REQUIRE(item->onClick != nullptr);
    item->onClick();
    DOCTEST_CHECK(core::log::level() == core::log::Level::Debug);
    module::settings::SettingsStore store(::core::appDatabase());
    DOCTEST_CHECK_EQ(store.load().logLevel,
                     std::string(module::settings::kLogLevelDebug));

    mod->onStop();
    core::log::setLevel(prev);  // 恢复（测试进程默认 Info）
    ::core::theme::setDark();   // onStart 的 auto 解析可能 setLight，防串扰
    return true;
})

// 日志级别「切档 → 立即生效 → 重启后仍生效」三段可观察
// 机制层（setLevel + persist / onStart 恢复 / 四档 ↔ core::log::Level 映射）由上一条
// 用例钉着。缺口在可见面：级别下拉与「运行日志」卡同屏，而 tail 快照只在「切 tab /
// 点刷新」时置脏重读，切档后同屏日志内容一动不动。本用例把三段钉死：
//   (a) 切档后后续 LOG_DEBUG **真进日志文件**（过滤对写入生效，非仅内存字段）；
//   (b) 不切 tab、不点刷新，「运行日志」卡自己重读到新行；
//   (c) 新实例 onStart 恢复持久化档。
REGISTER_TEST(settings_log_level_effective_visible_and_persistent,
              "settings: 日志级别切档→文件真过滤 + 运行日志卡自动重读 + 重启恢复（batch-C C-5）", {
    test_support::TestEnv env(kCfgPrefix, "lvlvis", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "lvlvis_cfg"));
    test_support::AppDataEnv appdata("lvlvis");   // 日志文件隔离到临时 HOME
    {
        // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), R"({"logLevel": "INFO"})"));
    }
    writeLogFile("C5-SEED\n");   // 冷启动即有一次装载（tailLoaded_ 走 onStart 路径）

    const core::log::Level prev = core::log::level();
    core::log::addFileOutput(::core::paths::logFile());   // 与生产 main 同款：落文件
    core::log::setLevel(core::log::Level::Info);

    auto readLogFile = []() -> std::string {
        std::ifstream f(::core::paths::logFile(), std::ios::binary);
        std::ostringstream ss;
        ss << f.rdbuf();
        return ss.str();
    };

    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;

    // 前置：INFO 档下 DEBUG 行被过滤（写进文件的是空）
    LOG_INFO("C5-INFO-BEFORE");
    LOG_DEBUG("C5-DEBUG-BEFORE");
    {
        const std::string log = readLogFile();
        DOCTEST_CHECK(log.find("C5-INFO-BEFORE") != std::string::npos);
        DOCTEST_CHECK(log.find("C5-DEBUG-BEFORE") == std::string::npos);
    }

    // 进日志 tab（级别下拉 + 运行日志卡同屏）
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 2));
    // 日志查看卡渲染出的行（"" 结束；同 settings_h2_log_tail_snapshot 口径）
    auto tailLines = [&]() -> std::vector<std::string> {
        eui::Ui ui;
        ui.begin("settings_c5_probe");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);
        std::vector<std::string> out;
        for (size_t i = 0;; ++i) {
            const auto* e =
                ui.find("settings.tab.log.line." + std::to_string(i));
            if (e == nullptr) break;
            out.push_back(e->text);
        }
        return out;
    };
    auto hasLine = [](const std::vector<std::string>& lines,
                      const char* needle) {
        for (const auto& l : lines) {
            if (l.find(needle) != std::string::npos) return true;
        }
        return false;
    };
    DOCTEST_CHECK(hasLine(tailLines(), "C5-SEED"));   // 基准快照已装载

    // 切 DEBUG（点下拉第 0 项）
    {
        eui::Ui ui;
        ui.begin("settings_c5_click");
        mod->compose(ui, screen);
        ui.end();
        const auto* item = ui.find("settings.card.log.level.dd.item.0");
        DOCTEST_REQUIRE(item != nullptr);
        DOCTEST_REQUIRE(item->onClick != nullptr);
        item->onClick();
    }
    DOCTEST_CHECK(core::log::level() == core::log::Level::Debug);   // 立即生效

    // (a) 过滤对「写入」生效：切档后的 DEBUG 行真落进日志文件
    LOG_DEBUG("C5-DEBUG-AFTER");
    {
        const std::string log = readLogFile();
        DOCTEST_CHECK(log.find("C5-DEBUG-AFTER") != std::string::npos);
        DOCTEST_CHECK(log.find("C5-DEBUG-BEFORE") == std::string::npos);
    }

    // (b) 可见面：不切 tab、不点刷新 → 运行日志卡自己重读到新行
    //（tail 读盘异步：置脏后隔帧收割，有界轮询等可见）
    bool visible = false;
    for (int i = 0; i < 40 && !visible; ++i) {
        visible = hasLine(tailLines(), "C5-DEBUG-AFTER");
        if (!visible) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    DOCTEST_CHECK(visible);

    // 切档后的可见回显两处：① 下拉选中态（field.label 换成新档文案）；
    // ② 页头状态行「日志级别：DEBUG（即时生效）」
    {
        eui::Ui ui;
        ui.begin("settings_c5_selected");
        mod->compose(ui, screen);
        ui.end();
        const auto* label = ui.find("settings.card.log.level.dd.label");
        DOCTEST_REQUIRE(label != nullptr);
        DOCTEST_CHECK_EQ(label->text, std::string("DEBUG（详尽）"));
        // 「日志级别：DEBUG（即时生效）」回显原在页头副标题——UAT5 页头小字
        // 删除后以控件选中态（上面 label 断言）为可见回显面。
    }

    // 配置落盘 + (c) 重启（新实例 onStart）恢复持久化档
    {
        module::settings::SettingsStore store(::core::appDatabase());
        DOCTEST_CHECK_EQ(store.load().logLevel,
                         std::string(module::settings::kLogLevelDebug));
    }
    mod->onStop();
    std::unique_ptr<::core::Module> mod2(create_settings_module());
    mod2->onStart();
    DOCTEST_CHECK(core::log::level() == core::log::Level::Debug);
    LOG_DEBUG("C5-DEBUG-RESTART");
    DOCTEST_CHECK(readLogFile().find("C5-DEBUG-RESTART") != std::string::npos);
    mod2->onStop();

    core::log::setLevel(prev);  // 恢复（测试进程默认 Info）
    ::core::theme::setDark();   // onStart 的 auto 解析可能 setLight，防串扰
    return true;
})

// 日志 tail 读盘在后台线程，compose 只读快照
// compose 顶部同步读 256KB 日志文件会与代理 worker 的 DB 写抢同一把锁。切 tab /
// 点刷新只置脏标记 → 发一次读意图（std::async 后台线程），结果下一帧收割；
// 快照恒非空沿用上次值（不闪空、不丢行）。
REGISTER_TEST(settings_h2_log_tail_snapshot,
              "settings: 日志 tail 后台重读快照（H2 tick 前旧值/后新值）", {
    test_support::TestEnv env(kCfgPrefix, "h2tail", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "h2tail_cfg"));
    test_support::AppDataEnv appdata("h2tail");   // 日志文件隔离到临时 APPDATA
    writeLogFile("H2-TAIL-ONE\n");

    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();   // 首次装载在启动期同步做（非渲染路径）
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;

    // 探针：跑一帧 compose，返回日志查看卡渲染出的全部行（"" 结束）
    auto tailLines = [&]() -> std::vector<std::string> {
        eui::Ui ui;
        ui.begin("settings_h2_probe");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);   // scrollView 内容在 layout 期展开
        std::vector<std::string> out;
        for (size_t i = 0;; ++i) {
            const auto* e =
                ui.find("settings.tab.log.line." + std::to_string(i));
            if (e == nullptr) break;
            out.push_back(e->text);
        }
        return out;
    };
    auto hasLine = [](const std::vector<std::string>& lines,
                      const char* needle) {
        for (const auto& l : lines) {
            if (l.find(needle) != std::string::npos) return true;
        }
        return false;
    };

    // 切到日志 tab（置脏）+ 外部追加新行 → 下一帧 compose 才发出读意图
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 2));
    appendLogFile("H2-TAIL-TWO\n");

    // tick 前：本帧才发读意图（读盘本帧上路），快照 = 上次装载值且不含新行
    const auto before = tailLines();
    DOCTEST_CHECK(!before.empty());                 // 非空（不闪空）
    DOCTEST_CHECK(hasLine(before, "H2-TAIL-ONE"));  // = 上次值
    DOCTEST_CHECK(!hasLine(before, "H2-TAIL-TWO")); // 新值未到（确定，非时序）

    // tick 后：后台结果被收割 → 新行可见（有界轮询，不依赖固定睡眠）
    bool updated = false;
    for (int i = 0; i < 200 && !updated; ++i) {
        updated = hasLine(tailLines(), "H2-TAIL-TWO");
        if (!updated) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    DOCTEST_CHECK(updated);
    DOCTEST_CHECK(hasLine(tailLines(), "H2-TAIL-ONE"));   // 旧行不丢

    mod->onStop();
    ::core::theme::setDark();
    return true;
})

// （UAT5 删目录卡）settings_ths01_fs_snapshot 随卡移除：笔记目录存在性快照
//（notesDirExists）的唯一消费者是目录卡，卡删则快照与刷新用例一并删除；
// 接管状态快照的刷新语义已由 takeover 用例（onPageEnter 刷新点）覆盖。

// 下拉「谁打开着」的唯一持有者（5 个 bool → 1 个索引）
// ① 打开第二个下拉会自动关掉先前那个（同时最多一个展开）；
// ② Esc 关当前打开的下拉，全关时 Esc 不消费（不越权吃键）。

REGISTER_TEST(settings_dropdown_single_holder,
              "settings: 下拉唯一持有者——开第二个自动关第一个 + Esc 关当前项（审计 THS-05）", {
    test_support::TestEnv env(kCfgPrefix, "ddholder", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "ddholder_cfg"));
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;

    eui::Ui ui;
    auto frame = [&](const char* page) {
        ui.begin(page);
        mod->compose(ui, screen);
        ui.end();
    };
    // 两个下拉同在「通用」tab 的外观卡（默认 tab，无需切换）
    // 主题选择器删除后改用字号 + 窗口效果两个下拉（D-12/E3）
    const std::string effectDd = "settings.card.appearance.effect.dd";
    // 展开态 = 弹层 opacity（EUI-NEO dropdown 收起时 opacity 0，元素仍在树上）
    auto popupOpacity = [&](const std::string& dd) -> float {
        const auto* p = ui.find(dd + ".popup");
        return p != nullptr ? p->opacity : -1.0f;
    };
    auto clickField = [&](const std::string& dd) {
        auto* f = ui.find(dd + ".field");
        if (f == nullptr || f->onClick == nullptr) return false;
        f->onClick();
        return true;
    };
    auto escPress = [] {
        eui::KeyEvent e;
        e.key = eui::InputKey::Escape;
        e.action = eui::KeyAction::Press;
        return e;
    };

    // 批I：字号行改滑杆后设置页仅剩效果一个下拉，「唯一持有者」语义退化为
    // 开/关 + Esc 消费链（font 下拉断言随组件退役删除）
    frame("dd0");
    DOCTEST_CHECK_EQ(popupOpacity(effectDd), 0.0f);
    DOCTEST_CHECK(!mod->onKeyEvent(escPress()));

    // 1) 开效果下拉 → 展开
    DOCTEST_REQUIRE(clickField(effectDd));
    frame("dd1");
    DOCTEST_CHECK_EQ(popupOpacity(effectDd), 1.0f);

    // 2) Esc 关当前项；再按一次（已全关）不消费
    DOCTEST_CHECK(mod->onKeyEvent(escPress()));
    frame("dd3");
    DOCTEST_CHECK_EQ(popupOpacity(effectDd), 0.0f);
    DOCTEST_CHECK(!mod->onKeyEvent(escPress()));

    mod->onStop();
    ::core::theme::setDark();
    return true;
})

// 代理端口 / 解耦护栏用例

REGISTER_TEST(settings_no_direct_claude_service_coupling,
              "settings: R0/D6 —— 设置页零 ClaudeService 直连（改经 core 只读服务定位器）", {
                  const std::string report = r0CouplingGuardReport();
                  DOCTEST_CHECK_MESSAGE(report.empty(), report);
                  return true;
              })

REGISTER_TEST(settings_proxy_port_single_source,
              "settings: R0/D7 —— 代理端口常量单一来源 core/proxy_port.h", {
    // 1) 取值钉死（两侧仍须 8888 / 1 / 65535）
                  DOCTEST_CHECK_EQ(::core::kDefaultProxyPort, 8888);
                  DOCTEST_CHECK_EQ(::core::kMinProxyPort, 1);
                  DOCTEST_CHECK_EQ(::core::kMaxProxyPort, 65535);
    // 2) 两个消费方都跟随 core（改值只有一个落点）
                  DOCTEST_CHECK_EQ(module::settings::kDefaultProxyPort,
                                   ::core::kDefaultProxyPort);
                  DOCTEST_CHECK_EQ(module::settings::kMinProxyPort,
                                   ::core::kMinProxyPort);
                  DOCTEST_CHECK_EQ(module::settings::kMaxProxyPort,
                                   ::core::kMaxProxyPort);
                  DOCTEST_CHECK_EQ(module::claude::ClaudeService::kDefaultProxyPort,
                                   ::core::kDefaultProxyPort);
                  DOCTEST_CHECK_EQ(module::claude::ClaudeService::kMinProxyPort,
                                   ::core::kMinProxyPort);
                  DOCTEST_CHECK_EQ(module::claude::ClaudeService::kMaxProxyPort,
                                   ::core::kMaxProxyPort);
    // 3) 源码级：字面量只许在 core/proxy_port.h 定义
                  const std::string report = proxyPortSingleSourceReport();
                  DOCTEST_CHECK_MESSAGE(report.empty(), report);
                  return true;
              })

REGISTER_TEST(settings_service_locator_contract,
              "settings: R0/D6 —— core 只读服务定位器契约（未注册 fail / 注册可解析 / RAII 还原）", {
                  using ::core::IClaudeProxyService;
                  using ::core::ServiceLocator;

                  // 未注册 → fail（不返回裸空指针）；注册 → 可解析；RAII 结束 → 复原
                  DOCTEST_CHECK(
                      ServiceLocator::requireService<IClaudeProxyService>().isFail());
                  ::core::GlobalClaudeProxyService<module::claude::ClaudeService>
                      adapter;
                  {
                      ::core::ScopedService<IClaudeProxyService> registration(
                          &adapter);
                      auto resolved =
                          ServiceLocator::requireService<IClaudeProxyService>();
                      DOCTEST_REQUIRE(resolved.isOk());
                      DOCTEST_CHECK(resolved.value() == &adapter);
                  }
                  DOCTEST_CHECK(
                      ServiceLocator::requireService<IClaudeProxyService>().isFail());

    // 适配器「空单例」语义（未 setGlobal / claude 模块关闭）
                  DOCTEST_CHECK_FALSE(adapter.isProxyRunning());
                  DOCTEST_CHECK_EQ(adapter.proxyPort(), 0);
                  DOCTEST_CHECK_EQ(adapter.lastSyncWarnings().size(),
                                   static_cast<size_t>(0));
                  DOCTEST_CHECK_EQ(adapter.settingsFilePath(), std::string());
                  DOCTEST_CHECK_FALSE(adapter.isClaudeCodeManaged());
                  DOCTEST_CHECK(adapter.startProxy("127.0.0.1", 0).isFail());
                  adapter.setConfiguredProxyPort(9000);  // no-op，不崩
                  adapter.stopProxy();                   // no-op，不崩
                  return true;
              })

// settings_module 拆分 + 卡片表驱动
// 拆分要求零行为变化。以下两条用例是「拆出的纯件 / 注册表」与拆分前逐字等价的护栏：
// 纯件断言逐点复刻拆分前的内联式；注册表断言 tab 归属、绘制顺序与模块门控
//（拆分前是 compose 内 switch 的分支）。

REGISTER_TEST(settings_ui_logic_equivalence,
              "settings: R6 纯件等价——openUp 几何/档位表/最近邻/字号缩放/保留档/下拉持有者", {
    namespace ms = module::settings;
    // 1) openUp 几何：与拆分前三处内联式逐点比对（右侧字面量 = 拆分前取值）
    auto legacyOverflows = [](float cardTopY, float fieldOffsetY,
                              float fieldHeight, int itemCount,
                              float screenH) {
        const float fieldBottomY = cardTopY + fieldOffsetY + fieldHeight;
        const float popupH = static_cast<float>(itemCount) * 34.0f + 12.0f;
        return fieldBottomY + 8.0f + popupH > screenH - 16.0f;
    };
    int gridHits = 0;
    for (float top : {0.0f, 100.0f, 176.0f, 400.0f, 984.0f}) {
        // UAT3 双列后级别行并入 row1 同排（原 logLevelOffsetY=116 常量随迁删除），
        // 第三采样点换 hint 下移行 y（hintRowBelowY(68)=110）保持 off 轴多样。
        for (float off : {ms::logDropdownOffsetY(), ms::editorFontRowY(),
                          ms::hintRowBelowY(ms::logRow1LabelY())}) {
    // 三处下拉高单一来源 logFieldHeight()，fh 轴收敛为 1 档
            for (float fh : {ms::logFieldHeight()}) {
                for (int n : {ms::kRetentionPresetCount,
                              ms::kEditorFontPresetCount,
                              ms::kLogLevelPresetCount}) {
                    for (float sh : {484.0f, 500.0f, 1000.0f, 1300.0f}) {
                        DOCTEST_CHECK_EQ(
                            ms::dropdownPopupOverflows(top, off, fh, n, sh),
                            legacyOverflows(top, off, fh, n, sh));
                        ++gridHits;
                    }
                }
            }
        }
    }
    DOCTEST_CHECK_EQ(gridHits, 5 * 3 * 1 * 3 * 4);

    // 2) 弹层几何 / 卡片高度常量取值（拆分前后同源，值不得漂）
    DOCTEST_CHECK_EQ(ms::kDropdownItemHeight, 34.0f);
    DOCTEST_CHECK_EQ(ms::kDropdownPopupPadding, 12.0f);
    DOCTEST_CHECK_EQ(ms::kDropdownPopupGap, 8.0f);
    DOCTEST_CHECK_EQ(ms::kWindowBottomMargin, 16.0f);
    // 2026-11-01：页面级 tab 高度统一跟 ui_kit::kWtabHeight（全站单一高度）
    DOCTEST_CHECK_EQ(ms::kSettingsTabHeight, ui_kit::kWtabHeight);
    // 2026-11-03 池167 放大档：36→40（= kHeaderH，页头归一），断言跟常量同步
    DOCTEST_CHECK_EQ(ui_kit::kWtabHeight, 40.0f);
    // UAT5 全局顶部收紧：共享 kHeaderH 64→40，kSettingsHeaderH 已删并入共享源
    DOCTEST_CHECK_EQ(ui_kit::kHeaderH, 40.0f);
    // need560：外观卡增不透明度滑杆行（30 盒，占位恒空提示行槽）→ 226→240；
    // need578：通用卡增动态背景浓度滑杆行（行 3）→ 两卡统一 240→279
    //（85% 档下边距 ≥16 契约由「卡片行盒派生」用例逐档断言钉住）
    DOCTEST_CHECK_EQ(ms::kAppearanceCardHeight, 279.0f);
    // need506：编辑器字号卡增第 3 行（首页动画 dropdown）→ 184→222；need568 与
    // 外观卡统一（两卡同值，配对行高不再由外观卡单方掌）；need575 行 4
    DOCTEST_CHECK_EQ(ms::kEditorFontCardHeight, 279.0f);
    DOCTEST_CHECK_EQ(ms::kAppearanceCardHeight, ms::kEditorFontCardHeight);
    // 模块卡：#532/#533 删 memory/release/agent 后常规 7 格 + 壁纸 = 8 格，>6 格走 4 列 2 行 = 164
    //（64 顶 + 48 行距 + 36 格高 + 16 底距；模块 tab 164+8+108+8+130=418 ≤ 424 零滚动）
    DOCTEST_CHECK_EQ(ms::kModulesCardHeight, 310.0f);
    DOCTEST_CHECK_EQ(ms::kModuleToggleCellCount(false), 7);
    DOCTEST_CHECK_EQ(ms::kModuleToggleCellCount(true), 8);
    DOCTEST_CHECK_EQ(ms::modulesCardCols(8), 4);
    DOCTEST_CHECK_EQ(ms::modulesCardCols(7), 4);
    DOCTEST_CHECK_EQ(ms::modulesCardCols(6), 2);
    DOCTEST_CHECK_EQ(ms::modulesCardHeightFor(ms::kModuleToggleCellCount(true)),
                     164.0f);
    // bug#524：#532 后提醒卡仅留调度全屏单行，卡高 108 / 窄窗 124
    DOCTEST_CHECK_EQ(ms::kReminderCardHeight, 108.0f);
    DOCTEST_CHECK_EQ(ms::kReminderCardHeightNarrow, 124.0f);
    // UAT3 多列分栏：日志卡两下拉双列同排，hint 并一行下移（行底 104，hint 行底 126，+16 → 144）
    DOCTEST_CHECK_EQ(ms::kLogSettingsCardHeight, 144.0f);

    // 3) 档位表（值 + 标签，逐项钉死）
    DOCTEST_CHECK_EQ(ms::kFontPresetCount, 4);
    DOCTEST_CHECK_EQ(ms::kFontPresets[0], 85);
    DOCTEST_CHECK_EQ(ms::kFontPresets[3], 130);
    DOCTEST_CHECK(std::string(ms::kFontPresetLabels[2]) == "大 115%");
    DOCTEST_CHECK_EQ(ms::kRetentionPresetCount, 3);
    DOCTEST_CHECK_EQ(ms::kRetentionPresets[0], 0);
    DOCTEST_CHECK_EQ(ms::kRetentionPresets[2], 365);
    DOCTEST_CHECK_EQ(ms::kWindowEffectPresetCount, 3);
    DOCTEST_CHECK(std::string(ms::kWindowEffectPresets[2]) ==
                  ms::kWindowEffectFrosted);
    DOCTEST_CHECK(std::string(ms::kWindowEffectPresetLabels[0]) == "关闭（默认）");
    DOCTEST_CHECK_EQ(ms::kThemeModePresetCount, 3);
    DOCTEST_CHECK(std::string(ms::kThemeModePresets[0]) == ms::kThemeModeAuto);
    DOCTEST_CHECK(std::string(ms::kThemeModePresetLabels[2]) == "深色");
    DOCTEST_CHECK_EQ(ms::kEditorFontPresetCount, 4);
    DOCTEST_CHECK_EQ(ms::kEditorFontPresets[1], 15);   // 默认 = fontSizeBody 基准
    DOCTEST_CHECK_EQ(ms::kLogLevelPresetCount, 4);
    DOCTEST_CHECK(std::string(ms::kLogLevelPresets[0]) == ms::kLogLevelDebug);
    DOCTEST_CHECK(std::string(ms::kLogLevelPresetLabels[1]) == "INFO（默认）");

    // 4) nearestIndex：命中 / 最近 / 越界回落
    DOCTEST_CHECK_EQ(ms::nearestIndex(100, ms::kFontPresets, ms::kFontPresetCount), 1);
    DOCTEST_CHECK_EQ(ms::nearestIndex(86, ms::kFontPresets, ms::kFontPresetCount), 0);
    DOCTEST_CHECK_EQ(ms::nearestIndex(0, ms::kFontPresets, ms::kFontPresetCount), 0);
    DOCTEST_CHECK_EQ(ms::nearestIndex(999, ms::kFontPresets, ms::kFontPresetCount), 3);
    DOCTEST_CHECK_EQ(ms::nearestIndex(90, ms::kRetentionPresets, ms::kRetentionPresetCount), 1);  // 90 → 30 更近（60 vs 275）
    DOCTEST_CHECK_EQ(ms::nearestIndex(20, ms::kRetentionPresets, ms::kRetentionPresetCount), 1);  // 20 → 30 更近
    DOCTEST_CHECK_EQ(ms::nearestIndex(400, ms::kRetentionPresets, ms::kRetentionPresetCount), 2); // 400 → 365 更近
    DOCTEST_CHECK_EQ(ms::nearestIndex(15, ms::kEditorFontPresets, ms::kEditorFontPresetCount), 1);

    // 5) fs：非 token 字号跟随全局缩放（同一来源 core::theme::fontScale）
    const float savedScale = ::core::theme::fontScale();
    ::core::theme::setFontScale(1.0f);
    DOCTEST_CHECK_EQ(ms::fs(12.0f), 12.0f);
    ::core::theme::setFontScale(1.5f);
    DOCTEST_CHECK_EQ(ms::fs(12.0f), 18.0f);
    ::core::theme::setFontScale(savedScale);

    // 6) retentionLabel：0 = 永久保留
    DOCTEST_CHECK(ms::retentionLabel(0) == "永久保留");
    DOCTEST_CHECK(ms::retentionLabel(30) == "30 天");
    DOCTEST_CHECK(ms::retentionLabel(365) == "365 天");

    // 7) 下拉唯一持有者：开 = 独占；关 = 只关自己（迟到回调不误关）
    DOCTEST_CHECK(ms::isDropdownOpen(1, ms::Dropdown::Font));
    DOCTEST_CHECK_FALSE(ms::isDropdownOpen(-1, ms::Dropdown::Font));
    DOCTEST_CHECK_EQ(ms::applyDropdownOpen(-1, ms::Dropdown::Theme, true),
                     static_cast<int>(ms::Dropdown::Theme));
    DOCTEST_CHECK_EQ(ms::applyDropdownOpen(static_cast<int>(ms::Dropdown::Theme),
                                           ms::Dropdown::Font, true),
                     static_cast<int>(ms::Dropdown::Font));   // 开第二个关第一个
    DOCTEST_CHECK_EQ(ms::applyDropdownOpen(static_cast<int>(ms::Dropdown::Font),
                                           ms::Dropdown::Font, false), -1);
    DOCTEST_CHECK_EQ(ms::applyDropdownOpen(static_cast<int>(ms::Dropdown::Font),
                                           ms::Dropdown::Theme, false),
                     static_cast<int>(ms::Dropdown::Font));   // 迟到回调不误关
    return true;
})

REGISTER_TEST(settings_card_registry_order,
              "settings: R6 卡片注册表——tab 归属 / 绘制顺序 / 模块门控（headless）", {
    // 卡根 id 序列 = scrollView 内容列的直接子元素（创建序 = 绘制序）。
    // UAT3 多列分栏：半宽成对卡（appearance|editor）包进 pair row——序列含 pair 行，
    // 卡根转为其子元素；落单半宽卡（modules）仍是内容列直接子元素。
    auto cardIdsOf = [](::core::Module& mod, const eui::Screen& screen) {
        eui::Ui ui;
        ui.begin("registry");
        mod.compose(ui, screen);
        ui.end();
        std::vector<std::string> ids;
        const auto* content = ui.find("settings.cards.scroll.content");
        if (content == nullptr) return ids;
        for (const auto& child : content->children) {
            const auto pos = child->id.find("settings.");
            ids.push_back(pos == std::string::npos ? child->id
                                                   : child->id.substr(pos));
        }
        return ids;
    };
    // pair row 内的卡根序列（半宽配对两卡的直接子元素序 = 左|右）
    auto pairChildIdsOf = [](::core::Module& mod, const eui::Screen& screen,
                             const char* pairId) {
        eui::Ui ui;
        ui.begin("registry_pair");
        mod.compose(ui, screen);
        ui.end();
        std::vector<std::string> ids;
        const auto* pair = ui.find(pairId);
        if (pair == nullptr) return ids;
        for (const auto& child : pair->children) {
            const auto pos = child->id.find("settings.");
            ids.push_back(pos == std::string::npos ? child->id
                                                   : child->id.substr(pos));
        }
        return ids;
    };
    // 断言宏展开含 return false，只许写在用例体（返回 bool）里；helper 只回传值
    auto join = [](const std::vector<std::string>& ids) {
        std::string s;
        for (const auto& id : ids) s += id + " | ";
        return s;
    };

    eui::Screen screen{1600.0f, 1000.0f};

    // ① 全模块开启：三 tab 各自的卡序列（含受门控的卡）
    {
        test_support::TestEnv env(kCfgPrefix, "registryall", true);
        test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "registryall_cfg"));
        {
                // 按顶层键写进 app_config 表各行
            DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
                ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), "{\"theme\":\"dark\",\"enabledModules\":[\"home\"," "\"markdown\",\"todo\",\"claude_proxy\",\"settings\"]}"));
        }
        std::unique_ptr<::core::Module> mod(create_settings_module());
        mod->onStart();
        const std::vector<std::string> wantGeneral = {
            "settings.cards.pair.0",
            "settings.card.proxy"};   // UAT5：代理卡迁通用 tab（配对行下方全宽）；F-10 卡在模块 tab（零滚动预算，见 settings_module 注册表注释）
        const auto t0 = cardIdsOf(*mod, screen);
        DOCTEST_CHECK_MESSAGE(t0 == wantGeneral, "通用 tab 实测：" + join(t0));
        const auto pairChildren = pairChildIdsOf(*mod, screen, "settings.cards.pair.0");
        const std::vector<std::string> wantPairChildren = {
            "settings.card.appearance",
            "settings.card.editor"};
        DOCTEST_CHECK_MESSAGE(pairChildren == wantPairChildren,
                              "配对行子卡 实测：" + join(pairChildren));
        DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 1));
        // 模块 tab 序列：插拔卡（全宽）→ 提醒|记事本半宽配对行（pair.0）→ 快捷键卡（全宽，need556 无门控）。
        const std::vector<std::string> wantModulesAll = {
            "settings.card.modules",
            "settings.cards.pair.0",
            "settings.card.hotkey"};
        const auto t1 = cardIdsOf(*mod, screen);
        DOCTEST_CHECK_MESSAGE(t1 == wantModulesAll, "模块 tab（全开） 实测：" + join(t1));
        const auto modulesPairChildren =
            pairChildIdsOf(*mod, screen, "settings.cards.pair.0");
        const std::vector<std::string> wantModulesPairChildren = {
            "settings.card.reminder",
            "settings.card.notepad_assoc"};
        DOCTEST_CHECK_MESSAGE(modulesPairChildren == wantModulesPairChildren,
                              "模块 tab 配对行子卡 实测：" +
                                  join(modulesPairChildren));
        DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 2));
        const std::vector<std::string> wantLog = {
            "settings.card.log",
            "settings.card.backup",
            "settings.tab.log"};
        const auto t2 = cardIdsOf(*mod, screen);
        DOCTEST_CHECK_MESSAGE(t2 == wantLog, "日志 tab 实测：" + join(t2));
        mod->onStop();
    }
    // ② pet / markdown / claude 关：模块 tab 只剩插拔卡（其余整卡隐藏）
    {
        test_support::TestEnv env(kCfgPrefix, "registrygated", true);
        test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "registrygated_cfg"));
        {
                // 按顶层键写进 app_config 表各行
            DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
                ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), "{\"theme\":\"dark\",\"enabledModules\":[\"home\"," "\"settings\"]}"));
        }
        std::unique_ptr<::core::Module> mod(create_settings_module());
        mod->onStart();
        DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 1));
        const std::vector<std::string> wantModulesGated = {
            "settings.card.modules",
            "settings.cards.pair.0",   // schedule 默认迁移启用 → reminder|notepad_assoc 配对行
            "settings.card.hotkey"};   // 应用级热键卡无模块门控，恒显
        const auto g1 = cardIdsOf(*mod, screen);
        DOCTEST_CHECK_MESSAGE(g1 == wantModulesGated, "模块 tab（门控全关） 实测：" + join(g1));
        DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 0));
        // claude 关 → 代理卡（已迁通用 tab）随 gate 整卡隐藏；F-10 卡在模块 tab
        const std::vector<std::string> wantGeneralGated = {
            "settings.cards.pair.0"};
        const auto g0 = cardIdsOf(*mod, screen);
        DOCTEST_CHECK_MESSAGE(g0 == wantGeneralGated, "通用 tab（claude 关） 实测：" + join(g0));
        mod->onStop();
    }
    ::core::theme::setDark();
    return true;
})

// 「开机自启动」行（UAT6）：编辑器字号卡内第二段。直绘卡片（github_sync_card
// 测试同款）：注入 SettingsCardsIn 真值 + 假 applyAutostartEnabled 记录回调、点
// track 断言接线——不经模块，不触真注册表（headless 干净）。
// 防的事故：开关尺寸漂移（44×24 是 §4.4 钉值）、行底挤出卡外（零滚动批在收紧
// 卡高，下边距 ≥16 是卡内边距契约）、不支持平台漏判（POSIX 行不建）。
REGISTER_TEST(settings_editor_card_autostart_row,
              "settings: 编辑器字号卡「开机自启动」行——渲染几何（44×24/右贴 28/三档行底留边）+ 回调接线 + 不支持平台整行不建", {
    namespace ms = module::settings;
    struct FontScaleGuard {
        float prev;
        explicit FontScaleGuard(float s)
            : prev(::core::theme::fontScale()) {
            ::core::theme::setFontScale(s);
        }
        ~FontScaleGuard() { ::core::theme::setFontScale(prev); }
    };

    // 三档复算：行几何随 roundFs 派生，行底永远在卡高内且下边距 ≥16
    //（85% = 156-139=17 / 100% = 184-162=22 / 130% = 239-211=28）
    for (const float scale : {0.85f, 1.0f, 1.3f}) {
        FontScaleGuard g{scale};
        ms::SettingsConfig cfg;
        std::string draft;
        std::vector<std::string> tail;
        ms::SettingsCardsIn in{cfg, draft, tail};
        in.autostartSupported = true;
        in.autostartRegistered = false;
        int toggles = 0;
        bool lastToggle = false;
        ms::SettingsCardActions a;
        a.applyAutostartEnabled = [&](bool v) { ++toggles; lastToggle = v; };

        const float w = 416.0f;  // 半宽列宽（1000 窗折叠侧栏档 colW）
        const float h = ms::roundFs(ms::kEditorFontCardHeight);
        eui::Ui ui;
        ui.begin(scale < 0.9f   ? "autorow85"
                 : scale > 1.2f ? "autorow130"
                                : "autorow100");
        ms::CardDrawArgs args{ui, "settings.card.editor", w, h,
                              ::core::theme::current(), 0.0f, 1000.0f, in, a};
        ms::drawEditorFontCard(args);
        ui.end();
        ui.layout(w, h);   // frame 断言必须真 layout

        const auto* track =
            ui.find("settings.card.editor.autostart.sw.track");
        DOCTEST_REQUIRE(track != nullptr);
        DOCTEST_CHECK_EQ(track->frame.width, ms::kAutostartSwitchW);   // 44
        DOCTEST_CHECK_EQ(track->frame.height, ms::kAutostartSwitchH);  // 24
        // 右贴卡内边距 28（模块插拔卡/同步卡同款右锚）
        DOCTEST_CHECK(std::fabs(track->frame.x -
                                (w - 28.0f - ms::kAutostartSwitchW)) < 0.5f);
        // 行 y 单一来源复算：151 批后自启动 = 通用卡行 1（内容起始 68 锚），
        // 行盒 roundFs(30) 内垂直居中
        const float rowY = ms::editorFontRowY();
        const float rowH = ms::autostartRowHeight();
        DOCTEST_CHECK(std::fabs(track->frame.y -
                               (rowY + (rowH - ms::kAutostartSwitchH) * 0.5f)) <
                     0.5f);
        // 行底不出卡 + 下边距 ≥16（卡内边距契约，零滚动批收紧卡高的护栏）
        DOCTEST_CHECK(rowY + rowH <= h - 16.0f + 0.5f);

        if (scale == 1.0f) {
            // 文案：标签 + 说明一行
            const auto* label =
                ui.find("settings.card.editor.autostart.label");
            DOCTEST_REQUIRE(label != nullptr);
            DOCTEST_CHECK_EQ(label->text, std::string("开机自启动"));
            const auto* desc = ui.find("settings.card.editor.autostart.desc");
            DOCTEST_REQUIRE(desc != nullptr);
            DOCTEST_CHECK_EQ(desc->text,
                             std::string("开机后自动运行并最小化到托盘"));
            // 回调接线：点 track = 拨到对面态（wswitch 命中元素 .track）
            DOCTEST_REQUIRE(track->onClick != nullptr);
            track->onClick();   // 初始 off → on
            DOCTEST_CHECK_EQ(toggles, 1);
            DOCTEST_CHECK(lastToggle);
        }
    }

    // 不支持平台（POSIX 兜底）：整行不建，字号段照常（卡高不变、阴影留白）
    {
        ms::SettingsConfig cfg;
        std::string draft;
        std::vector<std::string> tail;
        ms::SettingsCardsIn in{cfg, draft, tail};
        in.autostartSupported = false;
        ms::SettingsCardActions a;
        eui::Ui ui;
        ui.begin("autorownosupport");
        ms::CardDrawArgs args{ui, "settings.card.editor", 416.0f,
                              ms::roundFs(ms::kEditorFontCardHeight),
                              ::core::theme::current(), 0.0f, 1000.0f, in, a};
        ms::drawEditorFontCard(args);
        ui.end();
        DOCTEST_CHECK(
            ui.find("settings.card.editor.autostart.sw.track") == nullptr);
        DOCTEST_CHECK(ui.find("settings.card.editor.autostart.label") ==
                      nullptr);
        DOCTEST_CHECK(ui.find("settings.card.editor.fluid.sw") !=
                      nullptr);  // 动态背景行不受影响（152 迁入本卡，POSIX 行 1 位）
    }
    ::core::theme::setDark();
    return true;
})

// 「防止系统休眠」行（need575 落行 4，need578 滑杆行插入后顺移行 5）：通用卡
// 防休眠开关行——直绘卡片（上行 autostart 同款夹具）。防的事故：①行底挤出卡外/
// 破下边距 ≥16 契约；②开关几何漂移（44×24/右贴 28 钉值）；
//③回调接线断链（拨了没生效）；④checked 态不吃 cfg（显示与持久化漂移）。
REGISTER_TEST(settings_editor_card_prevent_sleep_row,
              "settings: 通用卡「防止系统休眠」行 5——三档行底留边 + 44×24/右贴 28 几何 + 回调接线 + cfg 驱动 checked", {
    namespace ms = module::settings;
    struct FontScaleGuard {
        float prev;
        explicit FontScaleGuard(float s)
            : prev(::core::theme::fontScale()) {
            ::core::theme::setFontScale(s);
        }
        ~FontScaleGuard() { ::core::theme::setFontScale(prev); }
    };

    // 三档复算：行 5 y = 行 1(68) 起五行 + 四行距（roundFs 派生），行底永远
    // 在卡高内且下边距 ≥16（各档余量由下方「rowY+rowH ≤ h−16」断言逐档钉，
    // 卡高与行盒同随 roundFs 缩放——need578 浓度滑杆行插入后本行顺移行 5）
    for (const float scale : {0.85f, 1.0f, 1.3f}) {
        FontScaleGuard g{scale};
        ms::SettingsConfig cfg;
        std::string draft;
        std::vector<std::string> tail;
        ms::SettingsCardsIn in{cfg, draft, tail};
        in.autostartSupported = true;
        int toggles = 0;
        bool lastToggle = false;
        ms::SettingsCardActions a;
        a.applyPreventSleepEnabled = [&](bool v) { ++toggles; lastToggle = v; };

        const float w = 416.0f;  // 半宽列宽（1000 窗折叠侧栏档 colW）
        const float h = ms::roundFs(ms::kEditorFontCardHeight);
        eui::Ui ui;
        ui.begin(scale < 0.9f   ? "sleeprow85"
                 : scale > 1.2f ? "sleeprow130"
                                : "sleeprow100");
        ms::CardDrawArgs args{ui, "settings.card.editor", w, h,
                              ::core::theme::current(), 0.0f, 1000.0f, in, a};
        ms::drawEditorFontCard(args);
        ui.end();
        ui.layout(w, h);   // frame 断言必须真 layout

        const auto* track = ui.find("settings.card.editor.sleep.sw.track");
        DOCTEST_REQUIRE(track != nullptr);
        DOCTEST_CHECK_EQ(track->frame.width, ms::kAutostartSwitchW);   // 44
        DOCTEST_CHECK_EQ(track->frame.height, ms::kAutostartSwitchH);  // 24
        // 右贴卡内边距 28（行 1-3 同款右锚）
        DOCTEST_CHECK(std::fabs(track->frame.x -
                                (w - 28.0f - ms::kAutostartSwitchW)) < 0.5f);
        // 行 5 y 单一来源复算：68 锚起五行四距（need578 浓度滑杆行插为行 3，
        // 防休眠行自行 4 顺移）
        const float rowY = ms::editorFontRowY() +
                           4.0f * (ms::autostartRowHeight() + ms::roundFs(6.0f));
        const float rowH = ms::autostartRowHeight();
        DOCTEST_CHECK(std::fabs(track->frame.y -
                               (rowY + (rowH - ms::kAutostartSwitchH) * 0.5f)) <
                     0.5f);
        // 行底不出卡 + 下边距 ≥16（卡内边距契约——预算红线的直接护栏）
        DOCTEST_CHECK(rowY + rowH <= h - 16.0f + 0.5f);

        if (scale == 1.0f) {
            // 文案：标签 + 说明（平台边界在说明里，mac 同款显示 no-op）
            const auto* label = ui.find("settings.card.editor.sleep.label");
            DOCTEST_REQUIRE(label != nullptr);
            DOCTEST_CHECK_EQ(label->text, std::string("防止系统休眠"));
            const auto* desc = ui.find("settings.card.editor.sleep.desc");
            DOCTEST_REQUIRE(desc != nullptr);
            DOCTEST_CHECK_EQ(desc->text,
                             std::string("阻止系统自动休眠（仅 Windows 生效）"));
            // 回调接线：点 track = 拨到对面态（wswitch 命中元素 .track）
            DOCTEST_REQUIRE(track->onClick != nullptr);
            track->onClick();   // 初始 off → on
            DOCTEST_CHECK_EQ(toggles, 1);
            DOCTEST_CHECK(lastToggle);
        }
    }

    // cfg 驱动 checked：cfg 开 → 首次点击回调送 false（关方向）
    {
        ms::SettingsConfig cfg;
        cfg.preventSleepEnabled = true;
        std::string draft;
        std::vector<std::string> tail;
        ms::SettingsCardsIn in{cfg, draft, tail};
        in.autostartSupported = true;
        int toggles = 0;
        bool lastToggle = true;
        ms::SettingsCardActions a;
        a.applyPreventSleepEnabled = [&](bool v) { ++toggles; lastToggle = v; };
        eui::Ui ui;
        ui.begin("sleeprowcfg");
        ms::CardDrawArgs args{ui, "settings.card.editor", 416.0f,
                              ms::roundFs(ms::kEditorFontCardHeight),
                              ::core::theme::current(), 0.0f, 1000.0f, in, a};
        ms::drawEditorFontCard(args);
        ui.end();
        const auto* track = ui.find("settings.card.editor.sleep.sw.track");
        DOCTEST_REQUIRE(track != nullptr);
        DOCTEST_REQUIRE(track->onClick != nullptr);
        track->onClick();   // 初始 on → off
        DOCTEST_CHECK_EQ(toggles, 1);
        DOCTEST_CHECK_FALSE(lastToggle);
    }
    ::core::theme::setDark();
    return true;
})

// 动态背景浓度滑杆行（need#578 行 3，紧跟动态背景开关）：直绘通用卡。防的事故：
// ①滑杆行几何漂移（行 y 单一来源 = 行 2 底 + 6；盒 30）破卡高预算；
// ②量化映射断链/漂移（80/170 护栏锚 + 1% 步进）；
// ③need578 对齐统一回退——label/desc 必须同用「盒 y=行顶 h=行盒 + verticalAlign
// 墨迹居中」单一口径（回退成「两行分支 desc 顶锚」即重现用户验收的一贴顶一居中
// 视觉错乱）；④label 列宽回 92 → 6 字设置项名字（如「防止系统休眠」）贴右缘
// 触发省略号截断。⑤右侧百分比不吃 cfg（拖动后显示不跟随）。
REGISTER_TEST(settings_fluid_intensity_slider_row,
              "settings: 通用卡行 3 浓度滑杆——结构/行几何/量化映射/接线 + label·desc 对齐统一与 112 列宽", {
    namespace ms = module::settings;
    ms::SettingsConfig cfg;   // 默认档：浓度 120（默认锚随动断言）
    std::string draft;
    std::vector<std::string> tail;
    ms::SettingsCardsIn in{cfg, draft, tail};
    in.autostartSupported = true;
    int calls = 0;
    int lastPct = 0;
    ms::SettingsCardActions a;
    a.applyFluidBackgroundIntensityPercent = [&](int pct) {
        ++calls;
        lastPct = pct;
    };

    const float w = 416.0f;  // 半宽列宽（与 sleep 行用例同款）
    const float h = ms::roundFs(ms::kEditorFontCardHeight);
    eui::Ui ui;
    ui.begin("fluidintrow");
    ms::CardDrawArgs args{ui, "settings.card.editor", w, h,
                          ::core::theme::current(), 0.0f, 1000.0f, in, a};
    ms::drawEditorFontCard(args);
    ui.end();
    ui.layout(w, h);

    const float rowH = ms::autostartRowHeight();
    // 行 3 y 单一来源：68 锚起三行两距
    const float rowY = ms::editorFontRowY() +
                       2.0f * (rowH + ms::roundFs(6.0f));

    // 结构 + 文案 + 默认锚（120% 右侧实时百分比）
    const auto* label = ui.find("settings.card.editor.fluidint.label");
    DOCTEST_REQUIRE(label != nullptr);
    DOCTEST_CHECK_EQ(label->text, std::string("动态背景浓度"));
    const auto* pct = ui.find("settings.card.editor.fluidint.pct");
    DOCTEST_REQUIRE(pct != nullptr);
    DOCTEST_CHECK_EQ(pct->text, std::string("120%"));
    const auto* slider = ui.find("settings.card.editor.fluidint.slider");
    DOCTEST_REQUIRE(slider != nullptr);

    // 对齐统一钉值：label 盒 = 行盒（y=行顶、高=行盒），列宽 112
    DOCTEST_CHECK(std::fabs(label->frame.y - rowY) < 0.5f);
    DOCTEST_CHECK(std::fabs(label->frame.height - rowH) < 0.5f);
    DOCTEST_CHECK(std::fabs(label->frame.width - ms::roundFs(112.0f)) < 0.5f);
    // 开关行 label/desc 同口径（行 2 抽代表）：盒 y=行顶 h=行盒
    const auto* fluidLabel = ui.find("settings.card.editor.fluid.label");
    const auto* fluidDesc = ui.find("settings.card.editor.fluid.desc");
    DOCTEST_REQUIRE(fluidLabel != nullptr);
    DOCTEST_REQUIRE(fluidDesc != nullptr);
    const float fluidRowY = ms::editorFontRowY() + rowH + ms::roundFs(6.0f);
    DOCTEST_CHECK(std::fabs(fluidLabel->frame.y - fluidRowY) < 0.5f);
    DOCTEST_CHECK(std::fabs(fluidLabel->frame.height - rowH) < 0.5f);
    DOCTEST_CHECK(std::fabs(fluidDesc->frame.y - fluidRowY) < 0.5f);
    DOCTEST_CHECK(std::fabs(fluidDesc->frame.height - rowH) < 0.5f);

    // 滑杆行几何：行盒 30 同款、右缘贴卡内边距 28（pct 右贴 → 滑杆右接 pct 左）
    DOCTEST_CHECK(std::fabs(slider->frame.y - rowY) < 0.5f);
    DOCTEST_CHECK(std::fabs(slider->frame.height - rowH) < 0.5f);
    DOCTEST_CHECK(std::fabs(pct->frame.y - rowY) < 0.5f);
    DOCTEST_CHECK(std::fabs((pct->frame.x + pct->frame.width) -
                            (w - 28.0f)) < 0.5f);
    const float sliderX = 28.0f + ms::roundFs(112.0f) + ms::roundFs(8.0f);
    DOCTEST_CHECK(std::fabs(slider->frame.x - sliderX) < 0.5f);
    DOCTEST_CHECK(std::fabs(slider->frame.width -
                           (pct->frame.x - ms::roundFs(8.0f) - sliderX)) <
                  0.5f);

    // 量化映射（纯函数）：两端锚 + 中点 1% 步进 + 越界钳
    DOCTEST_CHECK_EQ(ms::fluidIntensityPercentFromRatio(0.0f), 80);
    DOCTEST_CHECK_EQ(ms::fluidIntensityPercentFromRatio(1.0f), 170);
    DOCTEST_CHECK_EQ(ms::fluidIntensityPercentFromRatio(0.5f), 125);
    DOCTEST_CHECK_EQ(ms::fluidIntensityPercentFromRatio(-0.5f), 80);
    DOCTEST_CHECK_EQ(ms::fluidIntensityPercentFromRatio(1.5f), 170);

    // 接线：拖到满格/零位 → 量化 170/80 落回调（设置侧 apply 再落 cfg + 镜像）
    DOCTEST_REQUIRE(slider->onSliderValueChanged != nullptr);
    slider->onSliderValueChanged(1.0f);
    DOCTEST_CHECK_EQ(calls, 1);
    DOCTEST_CHECK_EQ(lastPct, 170);
    slider->onSliderValueChanged(0.0f);
    DOCTEST_CHECK_EQ(calls, 2);
    DOCTEST_CHECK_EQ(lastPct, 80);
    ::core::theme::setDark();
    return true;
})

// 浓度滑杆生效链（need#578）：真模块拖滑杆 → cfg 落库（SettingsStore 读回）+
// app 层运行时镜像同步（drawFluidBackground 每帧吃镜像）。防「拖了没存」与
//「存了镜像不更新（要重启才生效）」双断链；镜像惰性读路径（未拖先读 = 走库）
// 一并覆盖。
REGISTER_TEST(settings_fluid_intensity_apply_chain,
              "settings: 浓度滑杆拖动 → cfg 落库 + app 镜像同步（实时生效链）", {
    test_support::TestEnv env(kCfgPrefix, "fluidintchain", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "fluidintchain_cfg"));
    app::resetFluidBackgroundForTests();  // 隔离前序用例的进程级镜像
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;
    eui::Ui ui;
    ui.begin("fluidintchain");
    mod->compose(ui, screen);
    ui.end();
    const auto* slider = ui.find("settings.card.editor.fluidint.slider");
    DOCTEST_REQUIRE(slider != nullptr);
    DOCTEST_REQUIRE(slider->onSliderValueChanged != nullptr);
    // 镜像惰性读路径：未拖先读 → 走库（测试库默认档）→ 120 默认锚
    DOCTEST_CHECK_EQ(app::fluidBackgroundIntensityPercent(), 120);
    // 拖到满格 → 量化 170：cfg 落库 + 镜像同步 + 乘数口径
    slider->onSliderValueChanged(1.0f);
    {
        module::settings::SettingsStore store(::core::appDatabase());
        DOCTEST_CHECK_EQ(store.load().fluidBackgroundIntensityPercent, 170);
    }
    DOCTEST_CHECK_EQ(app::fluidBackgroundIntensityPercent(), 170);
    DOCTEST_CHECK_EQ(app::fluidIntensityBoost(), 1.7f);
    mod->onStop();
    app::resetFluidBackgroundForTests();  // 复位：进程级镜像不拖尾污染后续用例
    return true;
})

// 防系统休眠生效链（need575）：真模块点通用卡防休眠开关 → platform 请求态翻转 +
// cfg 落库往返（状态断言钉「设置 apply 回调 → platform::prevent_sleep」链路，
// 全平台可测——win 真下发为线程级随进程消亡，mac no-op 同构）。
REGISTER_TEST(settings_prevent_sleep_apply_chain,
              "settings: 防系统休眠生效链——点开关 → platform 请求态 + cfg 落库同步翻转", {
    namespace ms = module::settings;
    platform::prevent_sleep::resetForTest();
    test_support::TestEnv env(kCfgPrefix, "sleepchain", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "sleepchain_cfg"));
    {
        std::unique_ptr<::core::Module> mod(create_settings_module());
        mod->onStart();
        eui::Screen screen;
        screen.width = 1000.0f;
        screen.height = 600.0f;
        // 默认通用 tab（tab 0）；点防休眠开关（初始 off → on）
        {
            eui::Ui ui;
            ui.begin("sleepclick_on");
            mod->compose(ui, screen);
            ui.end();
            const auto* track = ui.find("settings.card.editor.sleep.sw.track");
            DOCTEST_REQUIRE(track != nullptr);
            DOCTEST_REQUIRE(track->onClick != nullptr);
            track->onClick();
        }
        auto req = platform::prevent_sleep::preventSleepRequested();
        DOCTEST_REQUIRE(req.has_value());
        DOCTEST_CHECK_EQ(*req, true);   // platform 收到「开」
        DOCTEST_CHECK(ms::SettingsStore(::core::appDatabase())
                          .load()
                          .preventSleepEnabled);   // cfg 已落库
        // 关回去（on → off）：双向都验，防「只会开不会关」的单向接线
        {
            eui::Ui ui;
            ui.begin("sleepclick_off");
            mod->compose(ui, screen);
            ui.end();
            const auto* track = ui.find("settings.card.editor.sleep.sw.track");
            DOCTEST_REQUIRE(track != nullptr);
            DOCTEST_REQUIRE(track->onClick != nullptr);
            track->onClick();
        }
        req = platform::prevent_sleep::preventSleepRequested();
        DOCTEST_REQUIRE(req.has_value());
        DOCTEST_CHECK_EQ(*req, false);
        DOCTEST_CHECK_FALSE(ms::SettingsStore(::core::appDatabase())
                                .load()
                                .preventSleepEnabled);
        mod->onStop();
    }
    platform::prevent_sleep::resetForTest();
    return true;
})

// 通用 tab 零滚动预算（护栏）：1000×640 窗（Windows 自绘壳 → 页区高 600）下
// 内容 = 配对行 + 16 + 代理卡（0/1/2 条警告 = 108/146/164，need155）。
// need#578/#568 通用卡对齐统一后配对行 279：正常态（0 警告）403 ≤ 424 零滚动，
// 最坏 2 警告态 459 > 424 滚动 35px——已报取舍（警告 = 代理故障态），
// 取舍数字见 ① 段断言注释。
REGISTER_TEST(settings_general_tab_zero_scroll_budget,
              "settings: 通用 tab 1000×640 零滚动预算——配对行 279 + 正常态 ≤ 可用；最坏代理态 459 滚动为已报取舍", {
    namespace ms = module::settings;
    struct FontScaleGuard {
        float prev;
        explicit FontScaleGuard(float s)
            : prev(::core::theme::fontScale()) {
            ::core::theme::setFontScale(s);
        }
        ~FontScaleGuard() { ::core::theme::setFontScale(prev); }
    };
    FontScaleGuard g{1.0f};

    // ① 纯件：配对行掌高者不变量（两卡同值 → 恒等）
    DOCTEST_CHECK_EQ(ms::kAppearanceCardHeight, ms::kEditorFontCardHeight);
    // need#578 取舍（两卡统一 279 后重算，已报）：正常态（0 代理警告）零滚动
    // 保持——279 + 16 + 108 = 403 ≤ 424 生产可用高；最坏 2 警告态 = 279 + 16 +
    // 164 = 459 > 424 → 最小窗滚动 35px（警告 = 代理故障态，用户已验收接受；
    // 卡内已无呼吸位可吃）。
    DOCTEST_CHECK_EQ(ms::proxyCardHeightFor(2), 164.0f);
    DOCTEST_CHECK_EQ(ms::roundFs(ms::kAppearanceCardHeight) +
                         16.0f + ms::proxyCardHeightFor(2),
                     459.0f);
    DOCTEST_CHECK_EQ(ms::roundFs(ms::kAppearanceCardHeight) +
                         16.0f + ms::proxyCardHeightFor(0),
                     403.0f);
    // ② compose 实测（headless 无代理服务 → 0 警告态）：配对行/代理卡节点高与
    // 纯件一致，内容高 350 ≤ 可用 424（need321 后 0 警告态；页级滚动条断言由同库
    // settings_min_window_tabs_zero_scroll 承担，本用例钉预算等式与掌高者不变量）
    test_support::TestEnv env(kCfgPrefix, "autostartbudget", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "autostartbudget_cfg"));
    {
        std::unique_ptr<::core::Module> mod(create_settings_module());
        mod->onStart();
        // 页区 = 1000 窗（侧栏 208 展开 → 792 宽）× 640 窗（Windows 自绘壳 40 → 600 高）
        eui::Screen screen;
        screen.width = 792.0f;
        screen.height = 600.0f;
        eui::Ui ui;
        ui.begin("autostartbudget");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);
        const auto* pair = ui.find("settings.cards.pair.0");
        const auto* proxy = ui.find("settings.card.proxy");
        const auto* editor = ui.find("settings.card.editor");
        DOCTEST_REQUIRE(pair != nullptr);
        DOCTEST_REQUIRE(proxy != nullptr);
        DOCTEST_REQUIRE(editor != nullptr);
        DOCTEST_CHECK_EQ(pair->frame.height, ms::roundFs(ms::kAppearanceCardHeight));
        DOCTEST_CHECK_EQ(editor->frame.height, ms::roundFs(ms::kEditorFontCardHeight));
        DOCTEST_CHECK_EQ(proxy->frame.height, ms::proxyCardHeightFor(0));
        // 可用高与 compose 同式（token/常量同源，不写字面 152）。底 pad 不另减：
        // 生产 cardsTopY 已含 pad（root 列 bottom padding 占高，S4.2 口径），再减
        // 一道 pad 是双计——杆会比生产真实可用高虚严 40px，263 时代起恒红
        const ::core::theme::Tokens& t = ::core::theme::current();
        const float pad = t.sizes.spacingXXLarge;
        const float cardsTopY = pad + ui_kit::kHeaderH + t.sizes.spacingLarge +
                                ms::kSettingsTabHeight + t.sizes.spacingLarge;
        const float cardsH = screen.height - cardsTopY -
                            ms::roundFs(20.0f) - t.sizes.spacingLarge;
        DOCTEST_CHECK(pair->frame.height + t.sizes.spacingLarge +
                          proxy->frame.height <
                      cardsH);   // 403 < 412：零滚动（内容 ≤ 可用，need321 后）
        // 配对行内矮卡不变量：editor 不掌行（== appearance 高 → 行高不变）
        DOCTEST_CHECK(editor->frame.height <= pair->frame.height + 0.5f);
        mod->onStop();
    }
    ::core::theme::setDark();
    return true;
})

// S6.1 玻璃退役→实底白卡：每卡均有实底白 bg rect（id = <stack>.bg），
// surface 底色 + radiusLarge 圆角 + Sm 阴影。断言 bg rect 存在且 stack 内容未丢。
REGISTER_TEST(settings_cards_solid_white_bg,
              "settings: 6 卡实底白 bg——每卡有 surface 底色 bg rect（S6.1 玻璃退役）", {
    test_support::TestEnv env(kCfgPrefix, "noframe", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "noframe_cfg"));
    {
            // 按顶层键写进 app_config 表各行
        DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
            ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(), "{\"theme\":\"dark\",\"enabledModules\":[" "\"home\",\"markdown\",\"todo\",\"claude_proxy\",\"settings\"]}"));
    }
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen;
    screen.width = 1600.0f;
    screen.height = 1000.0f;

    // 卡 root stack id（内容锚）+ cardFrame 若加回会出现的 bg id（cardFrame 在 (0,0)
    // 铺的矩形，id = <stack>.bg）。顺序 = 注册表序
    const int kTabOf[] = {0, 0, 0, 1, 2, 2};
    const char* const kStackIds[] = {
        "settings.card.appearance",
        "settings.card.editor",
        "settings.card.proxy",
        "settings.card.modules",
        "settings.card.log",
        "settings.tab.log",
    };
    const char* const kBgIds[] = {
        "settings.card.appearance.bg",
        "settings.card.editor.bg",
        "settings.card.proxy.bg",
        "settings.card.modules.bg",
        "settings.card.log.bg",
        "settings.tab.log.bg",
    };
    for (int pass = 0; pass < 2; ++pass) {
        const std::string tag = pass == 0 ? "dark" : "light";
        if (pass == 0) {
            ::core::theme::setDark();
        } else {
            ::core::theme::setLight();
        }
        int lastTab = -1;
        for (size_t i = 0; i < 6; ++i) {
            if (kTabOf[i] != lastTab) {
                lastTab = kTabOf[i];
                DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, lastTab));
            }
            eui::Ui ui;
            ui.begin("noframe_" + tag);
            mod->compose(ui, screen);
            ui.end();
            ui.layout(screen.width, screen.height);
            DOCTEST_CHECK_MESSAGE(ui.find(kBgIds[i]) != nullptr,
                                  tag + " 卡 " + kBgIds[i] +
                                      " 应有实底白 bg rect（S6.1 玻璃退役→实底白卡）");
            DOCTEST_REQUIRE_MESSAGE(ui.find(kStackIds[i]) != nullptr,
                                    tag + " 卡 stack " + kStackIds[i] +
                                        " 应存在（内容未丢）");
            // H10 对比度门禁：白卡 bg 必须有 borderDefault 描边（白卡浮于 #FAFAF9 底）
            const auto* bg = ui.find(kBgIds[i]);
            if (bg) {
                // B5 白卡面双锚：底色 = cardSurface（H15 alpha 0.92）+ 描边存在（H10）
                const auto cs = ui_kit::cardSurface(core::theme::current());
                DOCTEST_CHECK_MESSAGE(bg->color.r == cs.r && bg->color.g == cs.g &&
                                          bg->color.b == cs.b && bg->color.a == cs.a,
                                      tag + " 卡 " + kBgIds[i] +
                                          " 底色应为 cardSurface（alpha 0.92）");
                DOCTEST_CHECK_MESSAGE(bg->border.width > 0.005f,
                                      tag + " 卡 " + kBgIds[i] +
                                          " 白底应有 borderDefault 描边（H10 对比度门禁），"
                                          "当前 border.width=" +
                                          std::to_string(bg->border.width));
            }
        }
    }
    // 2026-10-27：壁纸收进模块插拔卡第 7 格，无独立卡 bg——白卡契约由上方
    // kBgIds 通用循环对 modules 卡统一覆盖，此处不再有壁纸专属断言面。
    mod->onStop();
    ::core::theme::setDark();
    return true;
})


// AppTools（app.read_settings）
// 取数面 = SettingsStore.load()（自持实例，不摸模块成员——agent 工作线程调用天然
// 安全）。钉三件事：读回持久化值、输出经 sanitized 钳制且只暴露字段白名单（不泄配置里的
// 敏感键）、磁盘异常不静默。

REGISTER_TEST(app_read_settings_tool_roundtrip,
              "app_tools: app.read_settings 读回持久化配置（只读非破坏）", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg15", true);
    const auto path = test_support::tempConfigFile(kCfgPrefix, "appread");
    module::settings::SettingsStore store(::core::appDatabase());
    module::settings::SettingsConfig cfg;                    // 默认值 + 改两处
    cfg.fontScalePercent = 110;
    cfg.proxyPort = 9999;
    DOCTEST_REQUIRE(store.save(cfg).isOk());
    auto tool = module::settings::makeAppReadSettingsTool(::core::appDatabase());
    DOCTEST_CHECK_EQ(tool->name(), std::string("app.read_settings"));
    DOCTEST_CHECK_FALSE(tool->isDestructive());
    auto r = tool->execute(core::ToolArgs{"{}"});
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_FALSE(r.value().isError);
    auto parsed = platform::json::parse(r.value().contentJson);
    DOCTEST_REQUIRE(parsed.isOk());
    auto obj = parsed.value().asObject();
    DOCTEST_CHECK_EQ(obj.get("fontScalePercent").asInt(), 110);
    DOCTEST_CHECK_EQ(obj.get("proxyPort").asInt(), 9999);
    DOCTEST_CHECK(obj.get("themeMode").isString());
    return true;
})

    // 安全面：输出只含白名单字段——不 dump 整份配置，配置里将来若混入敏感键（此处以
    // apiToken 模拟）也不得外泄；越界值以 sanitized 后的「能生效的值」返回。
    // 盘上直写 raw JSON = 绕开 save 的 sanitized（模拟手改）
REGISTER_TEST(app_read_settings_tool_sanitizes_and_whitelists_fields,
              "app_tools: app.read_settings 输出钳制 + 字段白名单（不泄敏感键）", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg16", true);
    const auto path =
        test_support::tempConfigFile(kCfgPrefix, "appread_sanitize");
    removeQuietly(path);
        // 盘上键名（不是工具出参键名）：直写必须按盘上契约，否则测的是「键没读到」。
        // 未知键（apiToken）照样写进去——那正是白名单要挡的东西。
    DOCTEST_REQUIRE(test_support::seedConfigJsonRows(
        ::core::appDatabase(), module::settings::SettingsStore::keyNamespace(),
        std::string("{\n") +
            // 带当前迁移版本 + 显式豁免默认模块：模拟本版本写出的配置。否则池
            // bug246 的内容自校验会把 schedule/terminal/git 补回
            // enabledModules，污染下面的条目数/顺序断言。
            "\"moduleDefaultsVersion\": " +
            std::to_string(module::settings::kModuleDefaultsVersion) + ",\n" +
            "\"userDisabledModules\": [\"schedule\", \"terminal\", \"git\"],\n" +
            "\"fontScalePercentV3\": 9999,\n" +
            "\"logRetentionDays\": -5,\n" +
            "\"claudeProxyPort\": 70000,\n" + "\"themeMode\": \"neon\",\n" +
            "\"windowEffect\": \"liquid-glass\",\n" +
            "\"apiToken\": \"sk-should-never-leak\",\n" +
            "\"enabledModules\": [\"markdown\", \"not-a-module\"]\n" + "}\n"));

    auto tool = module::settings::makeAppReadSettingsTool(::core::appDatabase());
    auto r = tool->execute(core::ToolArgs{"{}"});
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_FALSE(r.value().isError);
    auto parsed = platform::json::parse(r.value().contentJson);
    DOCTEST_REQUIRE(parsed.isOk());
    auto obj = parsed.value().asObject();

    DOCTEST_CHECK_EQ(obj.get("fontScalePercent").asInt(),
                     static_cast<int64_t>(
                         module::settings::kMaxFontScalePercent));
    DOCTEST_CHECK_EQ(obj.get("logRetentionDays").asInt(), 0);
    DOCTEST_CHECK_EQ(obj.get("proxyPort").asInt(),
                     static_cast<int64_t>(module::settings::kDefaultProxyPort));
    DOCTEST_CHECK_EQ(obj.get("themeMode").asString(),
                     std::string(module::settings::kThemeModeAuto));
    DOCTEST_CHECK_EQ(obj.get("windowEffect").asString(),
                     std::string(module::settings::kWindowEffectOff));

    // 白名单：恰好 9 个键；敏感 / 未知键一个都不出现
    DOCTEST_CHECK_EQ(obj.keys().size(), 9u);
    DOCTEST_CHECK_FALSE(obj.has("apiToken"));
    DOCTEST_CHECK(r.value().contentJson.find("sk-should-never-leak") ==
                  std::string::npos);

    // 模块开关数组：未知 ID 被过滤 + 恒启用项补齐（sanitized 口径）
    auto mods = obj.get("enabledModules");
    DOCTEST_REQUIRE(mods.isArray());
    DOCTEST_CHECK_EQ(mods.size(), 3);
    DOCTEST_CHECK_EQ(mods[0].asString(), std::string("markdown"));
    DOCTEST_CHECK(r.value().contentJson.find("not-a-module") ==
                  std::string::npos);
    return true;
})

    // 磁盘异常：配置存在但不可读 → isError 回喂。load() 对同类异常静默回落默认值
    //（settings_config.cpp 只 WARN）——工具若照抄，agent 会把「读不到」当成「用户就是
    // 这么配的」= 静默假答案。
REGISTER_TEST(app_read_settings_tool_reports_unreadable_config,
              "app_tools: app.read_settings 配置不可读 → isError（不静默回落）", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg17", true);
        // 「读不到配置」= app_config 表不存在。用一个**只 open、没 migrate** 的连接造出
        // 这个形态（表真的不存在，不是模拟），并另外钉住 db 为 nullptr 的那一支。
    test_support::InMemoryDb noSchema;
    auto noSchemaTool = module::settings::makeAppReadSettingsTool(&noSchema.handle());
    auto noSchemaResult = noSchemaTool->execute(core::ToolArgs{"{}"});
    DOCTEST_REQUIRE(noSchemaResult.isOk());   // 工具级错误走 isError，不是 Result fail
    DOCTEST_CHECK(noSchemaResult.value().isError);
    DOCTEST_CHECK(platform::json::parse(noSchemaResult.value().contentJson)
                      .value()
                      .asObject()
                      .get("error")
                      .isString());

    auto nullDbTool = module::settings::makeAppReadSettingsTool(nullptr);
    auto nullDbResult = nullDbTool->execute(core::ToolArgs{"{}"});
    DOCTEST_REQUIRE(nullDbResult.isOk());
    DOCTEST_CHECK(nullDbResult.value().isError);

    // 对照支：库正常且表在 → 读得到，**不**是错误（否则前两条断言就成了
    // 「工具对任何输入都报错」的恒真）
    auto tool = module::settings::makeAppReadSettingsTool(::core::appDatabase());
    auto r = tool->execute(core::ToolArgs{"{}"});
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_FALSE(r.value().isError);

    return true;
})

    // 非破坏性：无配置（首次启动路径）→ 默认值 + isError=false，且**不落盘**
REGISTER_TEST(app_read_settings_tool_missing_file_is_defaults_without_write,
              "app_tools: app.read_settings 无配置文件 → 默认值且不落盘", {
    // 配置落 app_config 表，生产代码经 core::appDatabase() 取连接；未注册则 save 一律失败。
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "cfg18", true);
    const auto path =
        test_support::tempConfigFile(kCfgPrefix, "appread_missing");
    removeQuietly(path);
    DOCTEST_REQUIRE(!std::filesystem::exists(path));

    auto tool = module::settings::makeAppReadSettingsTool(::core::appDatabase());
    auto r = tool->execute(core::ToolArgs{"{}"});
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_FALSE(r.value().isError);
    auto parsed = platform::json::parse(r.value().contentJson);
    DOCTEST_REQUIRE(parsed.isOk());
    DOCTEST_CHECK_EQ(parsed.value().asObject().get("fontScalePercent").asInt(),
                     100);

    std::error_code ec;
    DOCTEST_CHECK_FALSE(std::filesystem::exists(path, ec));
    return true;
})

// Token 持久化落 github_sync_state（本机专属表，不进 dump）。存的是 credential::protect
// 后形态，读回必须还原明文；未存过 = fail(NotFound)（hasToken 判据依赖 fail，不是空串）。
REGISTER_TEST(settings_github_token_db_roundtrip,
              "settings: GitHub Sync Token 落库往返 + 未存过 NotFound + 删除", {
    test_support::TestEnv env(kCfgPrefix, "gstoken", true);
    module::settings::GithubSyncStore store(::core::appDatabase());

    auto none = store.loadToken();
    DOCTEST_CHECK(none.isFail());

    const std::string tok = "ghp_roundtrip_token_0123456789abcdef";
    DOCTEST_REQUIRE(store.saveToken(tok).isOk());
    auto back = store.loadToken();
    DOCTEST_REQUIRE(back.isOk());
    DOCTEST_CHECK_EQ(back.value(), tok);

    // 行里确实是 protect 后形态：明文平台 = 原文；加密平台不得出现明文
    {
        auto* db = ::core::appDatabase();
        std::lock_guard<std::recursive_mutex> lk(db->mutex());
        auto prep = db->prepare("SELECT value FROM github_sync_state WHERE key = 'token'");
        DOCTEST_REQUIRE(prep.isOk());
        auto& st = prep.value();
        auto step = st.step();
        DOCTEST_REQUIRE(step.isOk());
        DOCTEST_REQUIRE(step.value());
        auto row = st.currentRow();
        DOCTEST_REQUIRE(row.isOk());
        auto stored = row.value().getString("value");
        DOCTEST_REQUIRE(stored.isOk());
        if (!platform::credential::storesPlaintext()) {
            DOCTEST_CHECK(stored.value().find(tok) == std::string::npos);
        }
    }

    // 同键覆盖写：upsert 不报错、读回是新值
    DOCTEST_REQUIRE(store.saveToken("ghp_second_token").isOk());
    auto again = store.loadToken();
    DOCTEST_REQUIRE(again.isOk());
    DOCTEST_CHECK_EQ(again.value(), std::string("ghp_second_token"));

    // 删除后回到「未存过」态
    DOCTEST_REQUIRE(store.deleteToken().isOk());
    DOCTEST_CHECK(store.loadToken().isFail());
    return true;
})

// 「自动推送」开关接线：关掉后**自动**路径不得发起推送，手动按钮不受开关限制。
// 观察口：仓库 URL 留空时，自动闸一放行就落在本地错误分支（setGithubSyncError
// 「未配置仓库 URL」）→ 卡片红字行出现即证明「自动推送真被发起」；红字不出现即
// 证明闸拦住了。该分支不起线程、不出网，故可作无头判据。
REGISTER_TEST(settings_github_sync_autopush_switch_gates_auto_path,
              "settings: 关「自动推送」→ dirty 不自动推、手动「立即同步」照常发起", {
    test_support::TestEnv env(kCfgPrefix, "gsautopush", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "gsautopush_cfg"));
    eui::Screen screen{1600.0f, 1000.0f};
    const char* kErrRow = "settings.card.github_sync.error";

    // 一次「置 dirty → 帧内跑自动闸 → 看卡片有没有红字」的完整往返
    auto autoPathFiresWhenDirty = [&](bool autoPush) {
        module::settings::GithubSyncConfig cfg;
        cfg.enabled = true;
        cfg.autoPush = autoPush;   // repoUrl 留空
        // 有意忽略：造数失败会被用例断言抓（need295）
        (void)module::settings::GithubSyncStore(::core::appDatabase()).save(cfg);

        std::unique_ptr<::core::Module> mod(create_settings_module());
        mod->onStart();
        DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 3));
        ::core::event::bus().emit(::core::event::kMdSaved);   // 笔记写入 → 置 dirty

        eui::Ui ui;
        ui.begin("gsautopush");
        mod->compose(ui, screen);   // 帧内跑自动闸（dirty 已置位）
        ui.end();
        const bool fired = ui.find(kErrRow) != nullptr;

        if (!fired) {
            // 闸拦住时才验「手动仍可」：手动按钮不经自动闸 → 红字必须出现
            const auto* btn = ui.find("settings.card.github_sync.btn.push.bg");
            DOCTEST_REQUIRE(btn != nullptr);
            DOCTEST_REQUIRE(btn->onClick != nullptr);
            btn->onClick();
            eui::Ui ui2;
            ui2.begin("gsautopush_manual");
            mod->compose(ui2, screen);
            ui2.end();
            DOCTEST_CHECK(ui2.find(kErrRow) != nullptr);
        }
        mod->onStop();
        return fired;
    };

    // 关掉开关：dirty 也不自动推；开着（对照）：同一 dirty 立刻发起
    const bool off = autoPathFiresWhenDirty(false);
    const bool on = autoPathFiresWhenDirty(true);
    DOCTEST_CHECK_MESSAGE(!off, "关掉「自动推送」后自动路径仍发起了推送");
    DOCTEST_CHECK_MESSAGE(on, "开着「自动推送」时自动路径未发起（判据恒假）");
    return true;
})

// dirty 触发源：笔记写入/删除 + 待办增删改，每个写路径事件都必须把 GitHub Sync 置
// dirty（只订一部分 = 那类改动永远不自动同步）。逐个事件名验证，并带无关事件对照
// ——否则断言退化成「任何事件都置位」。观察口同 autopush 用例：无仓库 URL 时自动闸
// 一放行就报「未配置仓库 URL」，卡片红字行即「dirty 已置位」的可见证据。
REGISTER_TEST(settings_github_sync_dirty_from_write_events,
              "settings: 笔记/待办各写路径事件 → GitHub Sync 置 dirty（带无关事件对照）", {
    test_support::TestEnv env(kCfgPrefix, "gsdirty", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "gsdirty_cfg"));
    eui::Screen screen{1600.0f, 1000.0f};
    const char* kErrRow = "settings.card.github_sync.error";

    // dirty 是闩（置位后不再变、日志也只记首次），故每个事件名用独立模块实例
    auto dirtyAfter = [&](const char* ev) {
        module::settings::GithubSyncConfig cfg;
        cfg.enabled = true;
        cfg.autoPush = true;   // 自动闸开着：dirty 一置位就发起推送 → 红字可见
        // 有意忽略：造数失败会被用例断言抓（need295）
        (void)module::settings::GithubSyncStore(::core::appDatabase()).save(cfg);

        std::unique_ptr<::core::Module> mod(create_settings_module());
        mod->onStart();
        DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 3));
        ::core::event::bus().emit(ev);

        eui::Ui ui;
        ui.begin("gsdirty");
        mod->compose(ui, screen);
        ui.end();
        const bool dirty = ui.find(kErrRow) != nullptr;
        mod->onStop();
        return dirty;
    };

    DOCTEST_CHECK(dirtyAfter(::core::event::kMdSaved));
    DOCTEST_CHECK(dirtyAfter(::core::event::kMdCreated));
    DOCTEST_CHECK(dirtyAfter(::core::event::kMdRenamed));
    DOCTEST_CHECK(dirtyAfter(::core::event::kMdDeleted));
    DOCTEST_CHECK(dirtyAfter(::core::event::kTodoCreated));
    DOCTEST_CHECK(dirtyAfter(::core::event::kTodoUpdated));
    DOCTEST_CHECK(dirtyAfter(::core::event::kTodoMoved));
    DOCTEST_CHECK(dirtyAfter(::core::event::kTodoCompleted));
    DOCTEST_CHECK(dirtyAfter(::core::event::kTodoUncompleted));
    DOCTEST_CHECK(dirtyAfter(::core::event::kTodoDeleted));
    // 标签写路径（加/删标签）——标签只落 DB、不碰笔记文件，md.saved 兜不住
    DOCTEST_CHECK(dirtyAfter(::core::event::kMdTagsChanged));
    // 对照：本模块没订阅的事件名 → 不置 dirty
    DOCTEST_CHECK(!dirtyAfter(::core::event::kDbImported));
    return true;
})

// 关掉「自动推送」时的退出：不推（尊重用户选择），但必须留下「有未同步改动」信号——
// 否则退出后既不推也没黄字，用户无从知道改动还没上传。观察口两条：卡片无「未配置仓库
// URL」红字（= 没发起推送；repoUrl 留空，一旦走推送路径就会本地报错变红）+ 提示键落库。
REGISTER_TEST(settings_github_sync_exit_push_keeps_unsynced_notice_when_autopush_off,
              "settings: 关自动推送时退出不推但落「有未同步改动」提示（带无改动对照）", {
    test_support::TestEnv env(kCfgPrefix, "gsexitnotice", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "gsexitnotice_cfg"));
    eui::Screen screen{1600.0f, 1000.0f};
    const char* kErrRow = "settings.card.github_sync.error";

    // 断言宏一律 return false（自制 doctest 的 fail-fast 形态），故 lambda 里不嵌断言，
    // 把「前置是否成立」一并回传，由调用方判——否则前置失败会退化成恒假断言（假绿）。
    struct Probe {
        bool tabOk = false;    // 卡片确实在渲染（否则 pushed 恒假）
        bool pushed = false;   // 红字 = 真发起了推送
        bool noticed = false;  // 「有未同步改动」提示已落库
    };
    auto runExitAndProbe = [&](bool dirty) -> Probe {
        module::settings::GithubSyncConfig cfg;
        cfg.enabled = true;
        cfg.autoPush = false;   // repoUrl 留空：走推送路径会立刻本地报错 → 红字可见
        module::settings::GithubSyncStore store(::core::appDatabase());
        // 有意忽略：造数失败会被用例断言抓（need295）
        (void)store.save(cfg);
        (void)store.clearUnsyncedNotice();

        std::unique_ptr<::core::Module> mod(create_settings_module());
        mod->onStart();
        const bool tabOk = clickSettingsTab(*mod, screen, 3);
        if (dirty) ::core::event::bus().emit(::core::event::kMdSaved);

        ::module::settings::runGithubSyncExitPush();   // 生产退出路径（atexit 调的就是它）

        eui::Ui ui;
        ui.begin("gsexitnotice");
        mod->compose(ui, screen);
        ui.end();
        Probe out;
        out.tabOk = tabOk;
        out.pushed = ui.find(kErrRow) != nullptr;
        const auto notice = store.hasUnsyncedNotice();
        out.noticed = notice.isOk() && notice.value();
        mod->onStop();
        return out;
    };

    const Probe withDirty = runExitAndProbe(true);
    DOCTEST_CHECK(withDirty.tabOk);
    DOCTEST_CHECK(!withDirty.pushed);    // 关掉开关 → 退出不发起推送
    DOCTEST_CHECK(withDirty.noticed);    // 但「有未同步改动」必须留下
    const Probe noDirty = runExitAndProbe(false);
    DOCTEST_CHECK(noDirty.tabOk);
    DOCTEST_CHECK(!noDirty.pushed);
    DOCTEST_CHECK(!noDirty.noticed);     // 对照：没改动 → 不留信号（证明上面那条来自 dirty）
    return true;
})

REGISTER_TEST(settings_log_tail_level_parse, "settings: log_tail_level 解析各行级别", {
    using module::settings::logLineLevel;
    using core::log::Level;

    // 四档标准行（levelToString 对 INFO/WARN 加尾空格 padding）
    DOCTEST_CHECK_EQ(logLineLevel("[2025-01-01 00:00:00.000] [DEBUG] x"), Level::Debug);
    DOCTEST_CHECK_EQ(logLineLevel("[2025-01-01 00:00:00.000] [INFO ] x"), Level::Info);
    DOCTEST_CHECK_EQ(logLineLevel("[2025-01-01 00:00:00.000] [WARN ] x"), Level::Warn);
    DOCTEST_CHECK_EQ(logLineLevel("[2025-01-01 00:00:00.000] [ERROR] x"), Level::Error);

    // TRACE / FATAL 虽不开放给设置页下拉，但日志文件中可能出现
    DOCTEST_CHECK_EQ(logLineLevel("[2025-01-01 00:00:00.000] [TRACE] x"), Level::Trace);
    DOCTEST_CHECK_EQ(logLineLevel("[2025-01-01 00:00:00.000] [FATAL] x"), Level::Fatal);

    // 解析失败 → nullopt
    DOCTEST_CHECK_FALSE(logLineLevel("garbage line").has_value());
    DOCTEST_CHECK_FALSE(logLineLevel("[stamp] no-second-bracket").has_value());
    DOCTEST_CHECK_FALSE(logLineLevel("[stamp] [XYZ] unknown level").has_value());
    DOCTEST_CHECK_FALSE(logLineLevel("").has_value());
    // 第一个方括号不是时间戳但格式上存在两个方括号 → 仍能解析
    DOCTEST_CHECK_EQ(logLineLevel("[a] [DEBUG] functional"), Level::Debug);
    return true;
})

REGISTER_TEST(settings_log_tail_level_filter, "settings: log_tail_level 按级别过滤", {
    using module::settings::filterLogTailByLevel;
    using core::log::Level;

    const std::vector<std::string> lines = {
        "[2025-01-01 00:00:00.000] [TRACE] t",
        "[2025-01-01 00:00:01.000] [DEBUG] d",
        "[2025-01-01 00:00:02.000] [INFO ] i",
        "[2025-01-01 00:00:03.000] [WARN ] w",
        "[2025-01-01 00:00:04.000] [ERROR] e",
        "[2025-01-01 00:00:05.000] [FATAL] f",
        "garbage line",
        "",
    };

    // DEBUG → 保留 DEBUG 及以上（TRACE 被过滤）
    auto rDebug = filterLogTailByLevel(lines, Level::Debug);
    DOCTEST_CHECK_EQ(rDebug.size(), 7u);  // TRACE 被滤，garbage+空行保留

    // INFO → 保留 INFO 及以上 + 无级别行
    auto rInfo = filterLogTailByLevel(lines, Level::Info);
    DOCTEST_CHECK_EQ(rInfo.size(), 6u);  // TRACE/DEBUG 被过滤

    // WARN → 保留 WARN 及以上 + 无级别行
    auto rWarn = filterLogTailByLevel(lines, Level::Warn);
    DOCTEST_CHECK_EQ(rWarn.size(), 5u);  // WARN/ERROR/FATAL + garbage + 空行

    // ERROR → 保留 ERROR 及以上 + 无级别行
    auto rError = filterLogTailByLevel(lines, Level::Error);
    DOCTEST_CHECK_EQ(rError.size(), 4u);  // ERROR/FATAL + garbage + 空行

    // FATAL → FATAL 本身 + garbage + 空行
    auto rFatal = filterLogTailByLevel(lines, Level::Fatal);
    DOCTEST_CHECK_EQ(rFatal.size(), 3u);  // FATAL(5) + garbage + 空行，其余均被滤

    // TRACE 永远保留全部
    auto rTrace = filterLogTailByLevel(lines, Level::Trace);
    DOCTEST_CHECK_EQ(rTrace.size(), 8u);
    return true;
})

REGISTER_TEST(settings_log_tail_level_filter_empty, "settings: log_tail_level 空输入与全滤空", {
    using module::settings::filterLogTailByLevel;
    using core::log::Level;

    // 空输入 → 空输出
    auto rEmpty = filterLogTailByLevel({}, Level::Info);
    DOCTEST_CHECK(rEmpty.empty());

    // 所有行级别都低于阈值 → 只保留无级别行；全有级别则全滤空
    const std::vector<std::string> allDebug = {"[x] [DEBUG] a", "[x] [DEBUG] b"};
    auto rErr = filterLogTailByLevel(allDebug, Level::Error);
    DOCTEST_CHECK(rErr.empty());

    // 纯 garbage 行 → 全部保留（fail-open）
    const std::vector<std::string> garbage = {"foo", "bar", ""};
    auto rG = filterLogTailByLevel(garbage, Level::Error);
    DOCTEST_CHECK_EQ(rG.size(), 3u);

    return true;
})

// 池 358：同步卡「仓库 URL / 分支 / 自动推送」改后必须落库。此前只有启用开关切换
// 才顺带全量 save（applyGithubSyncEnabled），单独改这三个字段只改内存 → 重启丢
// 配置（老板实测：仓库 URL 之类的配置不能持久化保存）。链路全真：输入 onTextInput
// / 开关 onClick → 卡片回调 → GithubSyncStore（app_config 表）；「重启」= 第二个
// 模块实例（onStart → load）compose 后读输入 state 回显。
REGISTER_TEST(settings_github_sync_config_fields_persist,
              "github_sync: 仓库URL/分支/自动推送改后落库并重启读回（池358）", {
    test_support::TestEnv env(kCfgPrefix, "gspersist", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "gspersist_cfg"));
    eui::Screen screen{1600.0f, 1000.0f};

    // 预置启用开（三字段否则被锁灰）；URL/分支/自动推送留默认 → 改动可观察
    module::settings::GithubSyncStore store(::core::appDatabase());
    module::settings::GithubSyncConfig cfg;
    cfg.enabled = true;
    DOCTEST_REQUIRE(store.save(cfg).isOk());

    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 3));

    // ── 改值（真 UI 链）：URL/分支走输入 onTextInput，自动推送点开关 ──
    eui::Ui ui;
    ui.begin("gspersist");
    mod->compose(ui, screen);
    ui.end();
    auto* urlInput = ui.find("settings.card.github_sync.url.input.hit");
    DOCTEST_REQUIRE(urlInput != nullptr);
    DOCTEST_REQUIRE(urlInput->onTextInput != nullptr);
    eui::TextInputEvent urlEvt;
    urlEvt.text = "https://github.com/devdesk-test/persist-repo.git";
    urlInput->onTextInput(urlEvt);

    auto* branchInput = ui.find("settings.card.github_sync.branch.input.hit");
    DOCTEST_REQUIRE(branchInput != nullptr);
    DOCTEST_REQUIRE(branchInput->onTextInput != nullptr);
    // 分支输入预填默认 main：先清 state（等价用户全选删除后再输入）
    auto& branchState = ui.state<components::input_detail::InputModel::InputState>(
        "settings.card.github_sync.branch.input");
    branchState.text.clear();
    branchState.cursor = branchState.selectionStart = branchState.selectionEnd = 0;
    eui::TextInputEvent branchEvt;
    branchEvt.text = "persist-branch";
    branchInput->onTextInput(branchEvt);

    auto* autoTrack = ui.find("settings.card.github_sync.autopush.sw.track");
    DOCTEST_REQUIRE(autoTrack != nullptr);
    DOCTEST_REQUIRE(autoTrack->onClick != nullptr);
    autoTrack->onClick();   // 默认开 → 关

    // ── 落库断言（写链）：不依赖启用开关/同步按钮，改完库里即有 ──
    auto saved = store.load();
    DOCTEST_CHECK_EQ(saved.repoUrl,
                     "https://github.com/devdesk-test/persist-repo.git");
    DOCTEST_CHECK_EQ(saved.branch, "persist-branch");
    DOCTEST_CHECK_FALSE(saved.autoPush);
    DOCTEST_CHECK(saved.enabled);

    // ── 重启读回（读链）：新模块实例 onStart → load → 输入回显落库值 ──
    mod->onStop();
    std::unique_ptr<::core::Module> mod2(create_settings_module());
    mod2->onStart();
    DOCTEST_REQUIRE(clickSettingsTab(*mod2, screen, 3));
    eui::Ui ui2;
    ui2.begin("gspersist_reboot");
    mod2->compose(ui2, screen);
    DOCTEST_CHECK_EQ(
        ui2.state<components::input_detail::InputModel::InputState>(
            "settings.card.github_sync.url.input").text,
        "https://github.com/devdesk-test/persist-repo.git");
    DOCTEST_CHECK_EQ(
        ui2.state<components::input_detail::InputModel::InputState>(
            "settings.card.github_sync.branch.input").text,
        "persist-branch");
    ui2.end();
    mod2->onStop();
    return true;
})

// 推送分支定向（审计 finding 4 回归钉）：PUT/DELETE 的 body 必须带配置分支
//（branch 字段），与拉取（?ref= / listTree）同一分支——不传 = Contents API 落
// 仓库默认分支，推拉分叉。离线：setDefaultSender 静态注入假发送器，模块真跑
// 推送路径（真按钮 → 后台线程 → onStop join 后断言录到的请求）。
// 前置 REQUIRE 全部在点击之前（线程未起，fail-fast 安全）；点击后只用非致命 CHECK。
REGISTER_TEST(settings_github_sync_push_writes_target_configured_branch,
              "github_sync: 推送 PUT/DELETE 全部定向配置分支（非默认分支）", {
    test_support::TestEnv env(kCfgPrefix, "gsbranch", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "gsbranch_cfg"));
    eui::Screen screen{1600.0f, 1000.0f};

    // 笔记夹具：本地一篇（New → Put）+ 登记有而本地无（LocalDeleted → Delete 传播）
    const auto notesDir = test_support::makeTempDir("devdesk_test_notes_", "gsbranch");
    test_support::ScopedEnv notesEnv("DEVDESK_NOTES_DIR", notesDir.string());
    {
        std::ofstream(notesDir / "note-a.md", std::ios::binary) << "本地新增";
    }

    module::settings::GithubSyncConfig cfg;
    cfg.enabled = true;
    cfg.repoUrl = "https://github.com/devdesk-test/sync-repo";
    cfg.branch = "sync-branch";   // 刻意 ≠ 默认分支 main：错落默认分支立刻显形
    cfg.autoPush = false;
    module::settings::GithubSyncStore store(::core::appDatabase());
    DOCTEST_REQUIRE(store.save(cfg).isOk());
    DOCTEST_REQUIRE(store.setFirstSyncDone().isOk());   // 手动同步直走 Push 不跑 FirstSync
    // Delete 传播：登记 sha 与远端树一致（gonesha）→ LocalDeleted 且远端未变
    DOCTEST_REQUIRE(store.recordSyncedNote("gone.md", "gonesha", "0deadbeef").isOk());

    // 假发送器：按序回放脚本化响应；模块在后台线程里自建 api 实例，靠
    // setDefaultSender（静态）注入——实例级 setSender 够不着那个实例。
    struct ScriptedSender {
        std::mutex mu;
        std::vector<platform::http::Request> reqs;
        std::vector<platform::http::Response> plan;
        core::Result<platform::http::Response> operator()(
            const platform::http::Request& r) {
            platform::http::Response resp;
            {
                std::lock_guard<std::mutex> lk(mu);
                reqs.push_back(r);
                if (!plan.empty()) {
                    resp = reqs.size() <= plan.size() ? plan[reqs.size() - 1]
                                                      : plan.back();
                }
            }
            return core::Result<platform::http::Response>::ok(std::move(resp));
        }
    };
    ScriptedSender rec;
    // 顺序 = runGithubSyncPush 的请求序：getRepo → listTree（笔记判态与
    // database.sql 的冲突检测 sha 同源同一棵树，无独立 probe 请求；树清单必须
    // 带 sql 条目，否则 PUT 不带 sha、断言必红）→ PUT database.sql
    //（步④，先于笔记）→ DELETE gone.md → PUT note-a.md（步⑤，plans 按名字字典序）。
    rec.plan = {
        {200, R"({"full_name":"devdesk-test/sync-repo","default_branch":"main",)"
              R"("private":true,"permissions":{"push":true}})"},
        {200, R"({"sha":"t0","truncated":false,"tree":[)"
              R"({"path":"data/database.sql","sha":"sqlremotesha","type":"blob","size":3},)"
              R"({"path":"notes/gone.md","sha":"gonesha","type":"blob","size":5}]})"},
        {201, R"({"content":{"sha":"sqlnewsha"}})"},
        {200, R"({"commit":{"sha":"delsha"}})"},
        {201, R"({"content":{"sha":"notenewsha"}})"},
    };
    struct SenderGuard {
        SenderGuard(platform::github::GithubApi::Sender s) {
            platform::github::GithubApi::setDefaultSender(std::move(s));
        }
        ~SenderGuard() { platform::github::GithubApi::setDefaultSender(nullptr); }
        SenderGuard(const SenderGuard&) = delete;
        SenderGuard& operator=(const SenderGuard&) = delete;
    } senderGuard(
        [&rec](const platform::http::Request& r) { return rec(r); });

    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 3));

    // Token 草稿经卡片真输入框注入
    eui::Ui ui;
    ui.begin("gsbranch");
    mod->compose(ui, screen);
    ui.end();
    auto* tokenInput = ui.find("settings.card.github_sync.token.input.hit");
    DOCTEST_REQUIRE(tokenInput != nullptr);
    DOCTEST_REQUIRE(tokenInput->onTextInput != nullptr);
    eui::TextInputEvent tok;
    tok.text = "test-token";
    tokenInput->onTextInput(tok);

    auto* pushBtn = ui.find("settings.card.github_sync.btn.push.bg");
    DOCTEST_REQUIRE(pushBtn != nullptr);
    DOCTEST_REQUIRE(pushBtn->onClick != nullptr);

    pushBtn->onClick();   // 起后台推送线程
    // 轮询帧直到后台线程完成（compose 每帧 harvest → 按钮解禁），再 onStop join
    for (int i = 0; i < 40; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        eui::Ui w;
        w.begin("gsbranch_wait");
        mod->compose(w, screen);
        w.end();
        const auto* b = w.find("settings.card.github_sync.btn.push.bg");
        std::lock_guard<std::mutex> lk(rec.mu);
        if (b != nullptr && !b->disabled && rec.reqs.size() >= 4) break;
    }
    mod->onStop();        // join；此后无 REQUIRE，全部非致命 CHECK


    std::vector<platform::http::Request> reqs;
    {
        std::lock_guard<std::mutex> lk(rec.mu);
        reqs = rec.reqs;
    }
    DOCTEST_CHECK_MESSAGE(reqs.size() >= 5,
                          "请求数不足（推送未按脚本走完）: " +
                              std::to_string(reqs.size()));

    std::vector<const platform::http::Request*> puts;
    std::vector<const platform::http::Request*> dels;
    for (const auto& r : reqs) {
        if (r.method == "PUT") puts.push_back(&r);
        if (r.method == "DELETE") dels.push_back(&r);
    }
    DOCTEST_CHECK_MESSAGE(puts.size() == 2,
                          "PUT 数应为 2（database.sql + note-a.md），实际 " +
                              std::to_string(puts.size()));
    DOCTEST_CHECK_MESSAGE(dels.size() == 1,
                          "DELETE 数应为 1（gone.md），实际 " +
                              std::to_string(dels.size()));

    // 核心断言：每条写请求 body 都带 branch=sync-branch（缺 = 落默认分支）
    for (const auto* p : puts) {
        DOCTEST_CHECK_MESSAGE(
            p->body.find("\"branch\":\"sync-branch\"") != std::string::npos,
            "PUT " + p->url + " body 缺 branch=sync-branch: " + p->body);
    }
    for (const auto* d : dels) {
        DOCTEST_CHECK_MESSAGE(
            d->body.find("\"branch\":\"sync-branch\"") != std::string::npos,
            "DELETE " + d->url + " body 缺 branch=sync-branch: " + d->body);
    }
    // 写入对象核对：database.sql / notes/gone.md / notes/note-a.md
    bool sawSqlPut = false;
    bool sawNotePut = false;
    bool sawGoneDel = false;
    for (const auto* p : puts) {
        if (p->url.find("/contents/data/database.sql") != std::string::npos) {
            sawSqlPut = true;
            DOCTEST_CHECK_MESSAGE(
                p->body.find("\"sha\":\"sqlremotesha\"") != std::string::npos,
                "database.sql PUT 缺冲突检测 sha: " + p->body);
        }
        if (p->url.find("/contents/notes/note-a.md") != std::string::npos) {
            sawNotePut = true;
        }
    }
    if (!dels.empty()) {
        sawGoneDel = dels[0]->url.find("/contents/notes/gone.md") !=
                     std::string::npos;
    }
    DOCTEST_CHECK_MESSAGE(sawSqlPut, "未 PUT database.sql");
    DOCTEST_CHECK_MESSAGE(sawNotePut, "未 PUT notes/note-a.md");
    DOCTEST_CHECK_MESSAGE(sawGoneDel, "未 DELETE notes/gone.md");

    // 拉取侧基线：contents GET 的 ref 必须也是配置分支（防「两边都退回默认分支」假绿）
    for (const auto& r : reqs) {
        if (r.method == "GET" && r.url.find("/contents/") != std::string::npos) {
            DOCTEST_CHECK_MESSAGE(r.url.find("ref=sync-branch") !=
                                      std::string::npos,
                                  "contents GET ref 非配置分支: " + r.url);
        }
    }
    return true;
})

// UAT4 布局自适应（用户真机反馈：布局应随窗宽伸缩）——log 卡下拉宽窗填满卡内
// 可用宽（240 固定帽退位）。防：宽窗下拉停在 240、卡内右侧大段空白；同时锁
//「窄窗让位」语义——控件区本身 <240 时随列收缩不变。
// 151 批：editor 字号卡下拉随「字号」行删除，editor 侧断言一并退场。
// 期望链：contentW=屏宽−80；半宽卡 colW=(contentW−16)/2；卡内列 colW=(卡宽−56−16)/2；
// 控件区 cw=行宽−110(label)−8(gap)。
REGISTER_TEST(settings_dropdown_fill_available_width,
              "settings: log 下拉宽窗填满可用宽 + 窄窗让位保留（UAT4）", {
    test_support::TestEnv env(kCfgPrefix, "ddfill", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "ddfill_cfg"));
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    const auto nearEq = [](float a, float b) {
        return std::abs(a - b) < 0.5f;
    };
    const auto ddwrapW = [&](eui::Ui& ui, const char* id) -> float {
        const auto* e = ui.find(id);
        return e != nullptr ? e->frame.width : -1.0f;
    };
    // 下拉期望宽不写死：卡内双列 colW = columnX(卡宽−56, 16)，控件区 = colW − label110 − spacing。
    // 卡宽本身随平台密度档（页内边距）变化——期望值从实际卡宽派生，100%/125% 同源。
    const auto ddWant = [&](float cardW) -> float {
        const float colW = (cardW - 56.0f - 16.0f) / 2.0f;
        return colW - ui_kit::kFormRowLabelWidth -
               ::core::theme::current().sizes.spacing;
    };
    const auto cardW = [&](eui::Ui& ui, const char* id) -> float {
        const auto* e = ui.find(id);
        return e != nullptr ? e->frame.width : -1.0f;
    };

    // 宽窗（窗 1600 → 屏宽 1392）：固定帽若未退位会得 240
    {
        eui::Screen screen{1392.0f, 1000.0f};
        DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 0));   // 通用 tab
        eui::Ui ui;
        ui.begin("ddfill_wide_general");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);
        DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 2));   // 日志 tab
        ui.begin("ddfill_wide_log");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);
        // log 全宽卡：下拉填满控件区（期望 = 卡内 colW − label − spacing，随卡宽派生）
        DOCTEST_CHECK_MESSAGE(
            nearEq(ddwrapW(ui, "settings.card.log.ddwrap"),
                   ddWant(cardW(ui, "settings.card.log.bg"))),
            "log 下拉宽 " +
                std::to_string(ddwrapW(ui, "settings.card.log.ddwrap")) +
                " 期望 " + std::to_string(ddWant(cardW(ui, "settings.card.log.bg"))) +
                "（H3 弹性骨架退位填满）");
        // 两下拉同宽口径不变（同一列公式来源）
        DOCTEST_CHECK(nearEq(ddwrapW(ui, "settings.card.log.level.ddwrap"),
                             ddwrapW(ui, "settings.card.log.ddwrap")));
    }

    // 窄窗（窗 1000 → 屏宽 792）：让位保留——控件区随列收缩，无帽值 240 出现
    {
        eui::Screen screen{792.0f, 1000.0f};
        DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 0));
        eui::Ui ui;
        ui.begin("ddfill_narrow_general");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);
        DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 2));
        ui.begin("ddfill_narrow_log");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);
        // log 全宽卡：窄窗让位收缩，期望同样从卡宽派生（不写死 210）
        DOCTEST_CHECK_MESSAGE(
            nearEq(ddwrapW(ui, "settings.card.log.ddwrap"),
                   ddWant(cardW(ui, "settings.card.log.bg"))),
            "log 窄窗下拉宽 " +
                std::to_string(ddwrapW(ui, "settings.card.log.ddwrap")) +
                " 期望 " + std::to_string(ddWant(cardW(ui, "settings.card.log.bg"))) +
                "（窄窗让位收缩随 H3 骨架）");
    }

    mod->onStop();
    return true;
})

// UAT6 最小窗零滚动（用户：「日志和同步 tab 出现滚动条，完全没必要」）：最小窗
// 1000×640 在 Windows 自绘壳下页面高 = 600（标题条 40，app_sidebar.cpp bodyTop；
// macOS 无自绘壳 = 640 更宽松，以 600 为准），卡区可用高 cardsH = 600 −
// cardsTopY 152 − pad 40 − hint 20 − gap 16 = 372（85% 档 375）。
// 判据（每 tab × 100%/85% 两档）：
//   ① 页级滚动条不渲染：scrollView 只在「内容高 > 视口」时才 build
//      <id>.scroll 滚动条元素（scrollview.h scrollable 分支）——
//      "settings.cards.scroll.scroll" 必须查无（生产同一条判定路径，不是旁路估算）；
//   ② 内容列实测高 ≤ 视口高（belt：frame 级双保险）。
// 期望内容高（100% 档）：通用 342（无警告代理卡、MCP 关档实测）、模块
// 164+8+108+8+130=418（4 列 2 行插拔卡 + 提醒|记事本配对行 + 快捷键卡）、日志
// FillRemainder 恰好填满（= 可用高）、同步 420；可用高 cardsH = 600−140−20−16
// = 424（池167 tab 40 + tab 内容距 12 后）。85% 档整体随 roundFs 收缩。
REGISTER_TEST(settings_min_window_tabs_zero_scroll,
              "settings: 最小窗 1000×640 四 tab 零滚动（100%/85% 档，headless）", {
    struct FontScaleGuard {
        float prev;
        explicit FontScaleGuard(float s)
            : prev(::core::theme::fontScale()) {
            ::core::theme::setFontScale(s);
        }
        ~FontScaleGuard() { ::core::theme::setFontScale(prev); }
    };
    test_support::TestEnv env(kCfgPrefix, "zeroscroll", true);
    test_support::ScopedConfigPath cfgEnv(test_support::tempConfigFile(kCfgPrefix, "zeroscroll_cfg"));
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    // 页面高 600 = Windows 自绘壳下 1000×640 最小窗的真实页区高（宽度侧边栏由
    // router 裁剪，settings compose 直接收全宽，用 1000 对齐卡区几何）
    eui::Screen screen;
    screen.width = 1000.0f;
    screen.height = 600.0f;
    const char* tierNames[] = {"100%", "85%"};
    const float tiers[] = {1.0f, 0.85f};
    for (int ti = 0; ti < 2; ++ti) {
        FontScaleGuard g{tiers[ti]};
        for (int tab = 0; tab < module::settings::kSettingTabCount; ++tab) {
            DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, tab));
            eui::Ui ui;
            ui.begin("zeroscroll");
            mod->compose(ui, screen);
            ui.end();
            ui.layout(screen.width, screen.height);
            const auto* bar = ui.find("settings.cards.scroll.scroll");
            DOCTEST_CHECK_MESSAGE(
                bar == nullptr,
                std::string("最小窗 ") + tierNames[ti] + " 档 tab " +
                    module::settings::kSettingTabLabels[tab] +
                    " 出现页级滚动条（内容高 > 可用高 424，零滚动收口被回退？）");
            const auto* content = ui.find("settings.cards.scroll.content");
            const auto* viewport = ui.find("settings.cards.scroll");
            DOCTEST_REQUIRE(content != nullptr);
            DOCTEST_REQUIRE(viewport != nullptr);
            DOCTEST_CHECK_MESSAGE(
                content->frame.height <= viewport->frame.height + 0.5f,
                std::string("最小窗 ") + tierNames[ti] + " 档 tab " +
                    module::settings::kSettingTabLabels[tab] + " 内容高 " +
                    std::to_string(content->frame.height) + " > 视口高 " +
                    std::to_string(viewport->frame.height));
        }
    }

    mod->onStop();
    return true;
})

// 网页终端 tab 跟随终端开关、同步 tab 跟随 Markdown 开关：关 → tab 不建（无 hit 区），
// 开 → 恢复。全程走真实开关点击（applyModuleEnabled → cfg_ 落库），不手改配置。
REGISTER_TEST(settings_tabs_follow_module_switch,
              "settings: 网页终端/同步 tab 跟随所属模块开关（关→不建 hit，开→恢复）", {
    namespace ms = module::settings;
    test_support::TestEnv env(kCfgPrefix, "tabgate", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "tabgate_cfg"));
    // 桥不接接收方：只验 tab 显隐，不验 onModuleToggled 的副作用
    app::toggle::setToggleHandler(nullptr);

    eui::Screen screen;
    screen.width = 1000.0f;
    screen.height = 600.0f;
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    auto hasTab = [&](int tab) {
        return hasSettingsElement(
            *mod, screen, "settings.tabs." + std::to_string(tab) + ".hit");
    };

    // 默认配置终端 / Markdown 均启用 → 五枚 tab 全建（钉前提，否则下面的「恢复」是空话）
    DOCTEST_REQUIRE(hasTab(ms::kTabWebAccess));
    DOCTEST_REQUIRE(hasTab(ms::kTabSync));
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, ms::kTabModules));

    // 终端关 → 网页终端 tab 消失，同步 tab 不受牵连
    DOCTEST_REQUIRE(clickModuleSwitch(*mod, screen, ms::kModuleIdTerminal));
    DOCTEST_CHECK_FALSE(hasTab(ms::kTabWebAccess));
    DOCTEST_REQUIRE(hasTab(ms::kTabSync));

    // Markdown 关 → 同步 tab 消失；恒显示的三枚仍在
    DOCTEST_REQUIRE(clickModuleSwitch(*mod, screen, ms::kModuleIdMarkdown));
    DOCTEST_CHECK_FALSE(hasTab(ms::kTabSync));
    DOCTEST_CHECK_FALSE(hasTab(ms::kTabWebAccess));
    DOCTEST_REQUIRE(hasTab(ms::kTabGeneral));
    DOCTEST_REQUIRE(hasTab(ms::kTabModules));
    DOCTEST_REQUIRE(hasTab(ms::kTabLog));

    // 终端开 → 网页终端 tab 恢复；同步仍随 Markdown 关着
    DOCTEST_REQUIRE(clickModuleSwitch(*mod, screen, ms::kModuleIdTerminal));
    DOCTEST_CHECK(hasTab(ms::kTabWebAccess));
    DOCTEST_CHECK_FALSE(hasTab(ms::kTabSync));

    // 选中页回落（纯函数）：此刻库内 = 终端开 / Markdown 关
    const ms::SettingsConfig now =
        ms::SettingsStore(::core::appDatabase()).load();
    DOCTEST_REQUIRE(ms::moduleEnabled(now, ms::kModuleIdTerminal));
    DOCTEST_CHECK_FALSE(ms::moduleEnabled(now, ms::kModuleIdMarkdown));
    DOCTEST_CHECK(ms::resolveSettingTab(ms::kTabSync, now) == ms::kTabGeneral);
    DOCTEST_CHECK(ms::resolveSettingTab(ms::kTabWebAccess, now) ==
                  ms::kTabWebAccess);
    DOCTEST_CHECK(ms::resolveSettingTab(ms::kTabLog, now) == ms::kTabLog);

    // Markdown 开回 → 同步 tab 恢复
    DOCTEST_REQUIRE(clickModuleSwitch(*mod, screen, ms::kModuleIdMarkdown));
    DOCTEST_CHECK(hasTab(ms::kTabSync));

    mod->onStop();
    return true;
})

// 提醒弹窗卡唯一行随 schedule 开关：schedule 关 → 行不建、整卡不建；开回即恢复。
REGISTER_TEST(settings_reminder_card_rows_follow_module_switch,
              "settings: 提醒弹窗卡行随 schedule 开关（关则整卡不建）", {
    namespace ms = module::settings;
    test_support::TestEnv env(kCfgPrefix, "remindergate", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "remindergate_cfg"));
    // 桥不接接收方：只验卡行显隐，不验 onModuleToggled 的副作用
    app::toggle::setToggleHandler(nullptr);

    eui::Screen screen;
    screen.width = 1000.0f;
    screen.height = 600.0f;
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, ms::kTabModules));
    auto has = [&](const char* id) {
        return hasSettingsElement(*mod, screen, id);
    };
    auto cardVisible = [&] {
        return ms::reminderCardVisible(
            ms::SettingsStore(::core::appDatabase()).load());
    };
    const char* cardId = "settings.card.reminder";
    const char* fsRow = "settings.card.reminder.fs.sw.track";

    // 默认配置 schedule 启用 → 卡与行俱全
    DOCTEST_REQUIRE(has(cardId));
    DOCTEST_REQUIRE(has(fsRow));
    DOCTEST_CHECK(cardVisible());

    // 关 schedule → 行不建、整卡不建
    DOCTEST_REQUIRE(clickModuleSwitch(*mod, screen, ms::kModuleIdSchedule));
    DOCTEST_CHECK_FALSE(has(fsRow));
    DOCTEST_CHECK_FALSE(has(cardId));
    DOCTEST_CHECK_FALSE(cardVisible());

    // 开回 → 卡与行恢复
    DOCTEST_REQUIRE(clickModuleSwitch(*mod, screen, ms::kModuleIdSchedule));
    DOCTEST_REQUIRE(has(cardId));
    DOCTEST_REQUIRE(has(fsRow));
    DOCTEST_CHECK(cardVisible());

    mod->onStop();
    return true;
})


// bug181：第二写者陈旧覆盖——md 页直写 config.json:editorFontSize 后，设置页
// 进页（onPageEnter）必须重载 cfg_，否则本页任意改动触发 persist() 整份 save
// 会用陈旧内存值把 md 写入的字号回滚（下次启动字号静默变回旧值，163 同生缺陷）。
REGISTER_TEST(settings_on_page_enter_reloads_external_writes,
              "settings: 进页重载 cfg_——md 写 editorFontSize 后本页 persist 不回滚（bug181）", {
    test_support::TestEnv cfgDbEnv(kCfgPrefix, "stalewriter", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "stalewriter_cfg"));
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();   // cfg_ 载入（editorFontSize=默认档 15）

    // 模拟 md 页写字号（md_view_state saveEditorFontSizePref 同键同形：
    // 十进制整数文本 = SettingsStore makeInt 序列化契约）
    DOCTEST_REQUIRE(::core::appconfig::set(
                        *::core::appDatabase(), "config.json:editorFontSize",
                        std::to_string(17)).isOk());

    mod->onPageEnter();   // 修复点：重载 cfg_ 收编外部写入

    // 本页改任意项（日志级别下拉第 0 项 → Debug）→ persist() 整份 save
    eui::Screen screen{1600.0f, 1000.0f};
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 2));
    {
        eui::Ui ui;
        ui.begin("bug181_click");
        mod->compose(ui, screen);
        ui.end();
        const auto* item = ui.find("settings.card.log.level.dd.item.0");
        DOCTEST_REQUIRE(item != nullptr);
        DOCTEST_REQUIRE(item->onClick != nullptr);
        item->onClick();
    }

    // 直读落库：persist 确实发生（级别键已变 Debug）且字号保持 md 值——
    // 若去掉 onPageEnter 重载，persist 会把陈旧 editorFontSize=15 写回（用例即红）。
    module::settings::SettingsStore store(::core::appDatabase());
    const auto loaded = store.load();
    DOCTEST_CHECK_EQ(loaded.logLevel, std::string(module::settings::kLogLevelDebug));
    DOCTEST_CHECK_EQ(loaded.editorFontSize, 17);
    mod->onStop();
    return true;
})

// bug#524 事 1：模块 tab 提醒弹窗卡 + 记事本文件关联卡半宽配对等高且顶对齐；
// 提醒卡因 schedule 关而不建时记事本卡落单回自身高；窄窗堆叠各占全宽保持各自高。
REGISTER_TEST(settings_reminder_notepad_pair_equal_height_and_lone_fallback,
              "settings: 提醒/记事本配对等高顶对齐 + 落单回自身高 + 窄窗各持己高（bug524）", {
    namespace ms = module::settings;
    struct FontScaleGuard {
        float prev;
        explicit FontScaleGuard(float s) : prev(::core::theme::fontScale()) {
            ::core::theme::setFontScale(s);
        }
        ~FontScaleGuard() { ::core::theme::setFontScale(prev); }
    };
    FontScaleGuard scaleGuard(1.0f);
    const auto nearEq = [](float a, float b) { return std::fabs(a - b) <= 0.5f; };

    // 配对行高派生函数：max(提醒卡 108, 记事本四态 80/108/140/152)
    DOCTEST_CHECK(nearEq(
        ms::reminderNotepadPairHeight(ms::roundFs(ms::kNotepadAssocCardHeightNoStatus)),
        108.0f));
    DOCTEST_CHECK(nearEq(
        ms::reminderNotepadPairHeight(ms::roundFs(ms::kNotepadAssocCardHeight)),
        108.0f));
    DOCTEST_CHECK(nearEq(
        ms::reminderNotepadPairHeight(ms::roundFs(ms::kNotepadAssocCardHeightTextGuide)),
        140.0f));
    DOCTEST_CHECK(nearEq(
        ms::reminderNotepadPairHeight(ms::roundFs(ms::kNotepadAssocCardHeightBtnGuide)),
        152.0f));

    test_support::TestEnv env(kCfgPrefix, "bug524pair", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "bug524pair_cfg"));
    app::toggle::setToggleHandler(nullptr);

    eui::Screen screen{1000.0f, 600.0f};
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, ms::kTabModules));

    // ① 配对态（默认 schedule 启用、记事本 None 态自身高 80）：两卡同高 108 且顶边对齐
    {
        eui::Ui ui;
        ui.begin("bug524_paired");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);

        const auto* pair = ui.find("settings.cards.pair.0");
        const auto* reminder = ui.find("settings.card.reminder");
        const auto* notepad = ui.find("settings.card.notepad_assoc");
        DOCTEST_REQUIRE(pair != nullptr);
        DOCTEST_REQUIRE(reminder != nullptr);
        DOCTEST_REQUIRE(notepad != nullptr);
        DOCTEST_CHECK(nearEq(reminder->frame.height, notepad->frame.height));
        DOCTEST_CHECK(nearEq(reminder->frame.y, notepad->frame.y));
        DOCTEST_CHECK(nearEq(reminder->frame.height, pair->frame.height));
        DOCTEST_CHECK(nearEq(reminder->frame.y, pair->frame.y));
        DOCTEST_CHECK(nearEq(notepad->frame.height, ms::roundFs(ms::kReminderCardHeight)));
    }

    // ② 落单态（关 schedule → 提醒卡不建）：记事本卡回自身高 80，不留配对空洞
    DOCTEST_REQUIRE(clickModuleSwitch(*mod, screen, ms::kModuleIdSchedule));
    {
        eui::Ui ui;
        ui.begin("bug524_lone");
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);

        DOCTEST_CHECK(ui.find("settings.card.reminder") == nullptr);
        DOCTEST_CHECK(ui.find("settings.cards.pair.0") == nullptr);
        const auto* notepad = ui.find("settings.card.notepad_assoc");
        DOCTEST_REQUIRE(notepad != nullptr);
        DOCTEST_CHECK(nearEq(notepad->frame.height,
                             ms::roundFs(ms::kNotepadAssocCardHeightNoStatus)));
        DOCTEST_CHECK(notepad->frame.height < ms::roundFs(ms::kReminderCardHeight));
    }

    // ③ 窄窗单列堆叠态（开回 schedule，内容宽 < 640）：各占全宽保持各自窄档高（124 / 100）
    DOCTEST_REQUIRE(clickModuleSwitch(*mod, screen, ms::kModuleIdSchedule));
    {
        eui::Screen narrow{600.0f, 600.0f};
        eui::Ui ui;
        ui.begin("bug524_narrow");
        mod->compose(ui, narrow);
        ui.end();
        ui.layout(narrow.width, narrow.height);

        DOCTEST_CHECK(ui.find("settings.cards.pair.0") == nullptr);
        const auto* reminder = ui.find("settings.card.reminder");
        const auto* notepad = ui.find("settings.card.notepad_assoc");
        DOCTEST_REQUIRE(reminder != nullptr);
        DOCTEST_REQUIRE(notepad != nullptr);
        DOCTEST_CHECK(nearEq(reminder->frame.height,
                             ms::roundFs(ms::kReminderCardHeightNarrow)));
        DOCTEST_CHECK(nearEq(
            notepad->frame.height,
            ms::roundFs(ms::kNotepadAssocCardHeightNoStatus +
                        ms::kNotepadAssocNarrowHintExtra)));
        DOCTEST_CHECK(notepad->frame.y > reminder->frame.y + reminder->frame.height);
    }

    mod->onStop();
    return true;
})

// bug#524 事 2：Claude 代理卡标题行两状态胶囊与标题行等高（28）且上下边对齐（y == 标题行 y）。
REGISTER_TEST(settings_proxy_status_pills_match_title_row,
              "settings: 代理卡状态胶囊高 28 且顶边对齐标题行（bug524）", {
    namespace ms = module::settings;
    struct FontScaleGuard {
        float prev;
        explicit FontScaleGuard(float s) : prev(::core::theme::fontScale()) {
            ::core::theme::setFontScale(s);
        }
        ~FontScaleGuard() { ::core::theme::setFontScale(prev); }
    };
    FontScaleGuard scaleGuard(1.0f);
    const auto nearEq = [](float a, float b) { return std::fabs(a - b) <= 0.5f; };

    test_support::TestEnv env(kCfgPrefix, "bug524pill", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "bug524pill_cfg"));

    eui::Screen screen{1000.0f, 600.0f};
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, ms::kTabGeneral));

    auto checkAtScale = [&](const char* frameName, float expectedH) -> bool {
        eui::Ui ui;
        ui.begin(frameName);
        mod->compose(ui, screen);
        ui.end();
        ui.layout(screen.width, screen.height);

        const auto* title = ui.find("settings.card.proxy.title");
        const auto* runPill = ui.find("settings.card.proxy.pill.run");
        const auto* runBg = ui.find("settings.card.proxy.pill.run.bg");
        const auto* takePill = ui.find("settings.card.proxy.pill.takeover");
        const auto* takeBg = ui.find("settings.card.proxy.pill.takeover.bg");
        DOCTEST_REQUIRE(title != nullptr);
        DOCTEST_REQUIRE(runPill != nullptr);
        DOCTEST_REQUIRE(runBg != nullptr);
        DOCTEST_REQUIRE(takePill != nullptr);
        DOCTEST_REQUIRE(takeBg != nullptr);

        DOCTEST_CHECK(nearEq(title->frame.height, expectedH));
        DOCTEST_CHECK(nearEq(runPill->frame.height, expectedH));
        DOCTEST_CHECK(nearEq(runBg->frame.height, expectedH));
        DOCTEST_CHECK(nearEq(takePill->frame.height, expectedH));
        DOCTEST_CHECK(nearEq(takeBg->frame.height, expectedH));
        // 相对坐标断言：胶囊与标题行顶边/底边一致（frame 为页面绝对坐标）
        DOCTEST_CHECK(nearEq(runPill->frame.y, title->frame.y));
        DOCTEST_CHECK(nearEq(takePill->frame.y, title->frame.y));
        DOCTEST_CHECK(nearEq(runPill->frame.y + runPill->frame.height,
                             title->frame.y + title->frame.height));
        DOCTEST_CHECK(nearEq(takePill->frame.y + takePill->frame.height,
                             title->frame.y + title->frame.height));
        return true;
    };

    DOCTEST_REQUIRE(checkAtScale("bug524_pill_100", 28.0f));
    ::core::theme::setFontScale(1.30f);
    DOCTEST_REQUIRE(checkAtScale("bug524_pill_130", 36.0f));

    mod->onStop();
    return true;
})

// 清理日志（need#549）：日志查看卡必须有「清理日志」按钮且挂回调；点回调后
// 日志文件被清空、查看区回空态。删掉按钮或 onClick 接线后本用例必红。
REGISTER_TEST(settings_log_clear_button_empties_view,
              "settings: 日志查看卡清理日志按钮存在且点击后查看区回空态", {
    test_support::TestEnv env(kCfgPrefix, "logclear", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "logclear_cfg"));
    test_support::AppDataEnv appdata("logclear");   // 日志文件隔离到临时 HOME

    writeLogFile("CLEAR-SEED\n");
    core::log::addFileOutput(::core::paths::logFile());
    const core::log::Level prev = core::log::level();
    core::log::setLevel(core::log::Level::Info);

    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    eui::Screen screen{1600.0f, 1000.0f};
    DOCTEST_REQUIRE(clickSettingsTab(*mod, screen, 2));

    eui::Ui ui;
    ui.begin("logclear1");
    mod->compose(ui, screen);
    ui.end();
    ui.layout(screen.width, screen.height);   // frame 断言必须真 layout
    const auto* clear = ui.find("settings.tab.log.clear.bg");
    DOCTEST_REQUIRE(clear != nullptr);
    DOCTEST_REQUIRE(clear->onClick != nullptr);
    // 与刷新同排且不重叠（清理在刷新左侧）
    const auto* refresh = ui.find("settings.tab.log.refresh.bg");
    DOCTEST_REQUIRE(refresh != nullptr);
    DOCTEST_CHECK(std::fabs(clear->frame.y - refresh->frame.y) < 0.5f);
    DOCTEST_CHECK(clear->frame.x + clear->frame.width <= refresh->frame.x + 0.5f);

    // 点击：日志文件被清空（原内容不在了；后台线程可能有零星新行，不作 0 字节硬断言）
    clear->onClick();
    {
        std::ifstream in(::core::paths::logFile(), std::ios::binary);
        const std::string content((std::istreambuf_iterator<char>(in)),
                                  std::istreambuf_iterator<char>());
        DOCTEST_CHECK(content.find("CLEAR-SEED") == std::string::npos);
    }

    // 下一帧 compose 收割重读 → 旧内容从查看区消失；文件为空时走 empty 占位
    auto renderedLines = [&]() -> std::vector<std::string> {
        eui::Ui frame;
        frame.begin("logclear2");
        mod->compose(frame, screen);
        frame.end();
        frame.layout(screen.width, screen.height);
        std::vector<std::string> out;
        for (size_t i = 0;; ++i) {
            const auto* e = frame.find("settings.tab.log.line." + std::to_string(i));
            if (e == nullptr) break;
            out.push_back(e->text);
        }
        return out;
    };
    bool seedGone = false;
    for (int i = 0; i < 200 && !seedGone; ++i) {
        bool hasSeed = false;
        for (const auto& l : renderedLines()) {
            if (l.find("CLEAR-SEED") != std::string::npos) hasSeed = true;
        }
        seedGone = !hasSeed;
        if (!seedGone) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    DOCTEST_CHECK(seedGone);
    // 旧内容清空后若无新行，查看区必须走空态占位（不是空白滚动区）
    if (renderedLines().empty()) {
        eui::Ui frame;
        frame.begin("logclear3");
        mod->compose(frame, screen);
        frame.end();
        frame.layout(screen.width, screen.height);
        DOCTEST_CHECK(frame.find("settings.tab.log.empty") != nullptr);
    }

    mod->onStop();
    core::log::setLevel(prev);
    ::core::theme::setDark();
    return true;
})

// 自动备份标签盒（need#549）：「自动备份」文本盒必须整行高承载 + 垂直居中、
// 不被 clip 截字底——行盒高 28 而非旧字高盒 13×1.15≈15。
REGISTER_TEST(settings_backup_label_box_fits_text,
              "settings: 数据备份卡「自动备份」标签盒整行高 + 垂直居中 + 不 clip", {
    namespace ms = module::settings;
    test_support::TestEnv env(kCfgPrefix, "backuplabel", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile(kCfgPrefix, "backuplabel_cfg"));

    ms::SettingsConfig cfg;
    std::string draft;
    std::vector<std::string> tail;
    ms::SettingsCardsIn in{cfg, draft, tail};
    ms::SettingsCardActions a;

    const float w = 1000.0f;
    const float h = ms::roundFs(ms::kDatabaseBackupCardHeight);
    eui::Ui ui;
    ui.begin("backuplabel");
    ms::CardDrawArgs args{ui, "settings.card.backup", w, h,
                          ::core::theme::current(), 0.0f, 1000.0f, in, a};
    ms::drawDatabaseBackupCard(args);
    ui.end();
    ui.layout(w, h);

    const auto* label = ui.find("settings.card.backup.label");
    DOCTEST_REQUIRE(label != nullptr);
    DOCTEST_CHECK_EQ(label->text, std::string("自动备份"));
    // 整行盒：盒高 = 行盒 28（非 15 字高盒），垂直居中，不 clip
    DOCTEST_CHECK(std::fabs(label->frame.height - ms::roundFs(28.0f)) < 0.5f);
    DOCTEST_CHECK(label->verticalAlign == core::VerticalAlign::Center);
    DOCTEST_CHECK_FALSE(label->clip);
    return true;
})
