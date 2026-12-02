// web_access_page_probe.cpp — bug#576 渲染取证（页面级）：真实 settings 模块
// 整页 compose + 真实 WebTerminalService（未绑定态 MFA QR）+ 点 tab 切到
// 「网页终端」+ 截图。与 web_access_probe（单卡直绘）互补：本探针走装机同款
// 页面链路（页头/tab 行/scrollView 内容高缓存/contentWidth 卡宽），用于把
// 「用户截图黑块+右下截断」钉到具体渲染层。
//
// 用法：web_access_page_probe --screenshot <路径> [--size WxH]
// 纯证据物：打印 web 卡与 qr.bg 的逻辑 frame + 截图，判据归分析脚本。
#include "probes/probe_harness.h"
#include <eui/detail/dsl_app_impl.h>  // app:: 层内联实现自给（链接需要）
#include "test_support.h"             // TestEnv（appDatabase 注册，配置写临时目录）
#include "app_registry.h"             // create_settings_module 工厂声明
#include "core/claude_proxy_service.h"
#include "core/module_interface.h"
#include "core/service_locator.h"     // ScopedService（假运行面注册）
#include "core/theme.h"
#include "core/web_terminal_service.h"
#include "module_terminal/web/web_terminal_service.h"

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

// dsl_app_impl.h 引用的两个符号：探针不建应用级 UI（同 settings_proxy_card_probe）
// + 流质背景两桥桩（真值面在 app_fluid.cpp，探针最小链接面不拖 app 层——
// settings compose 的通用 tab 滑杆 live 路径引用，缺桩链接红）。
namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const DslAppConfig config =
        DslAppConfig{}.title("devdesk_web_access_page_probe");
    return config;
}
void compose(eui::Ui&, const eui::Screen&) {}
void setFluidBackgroundEnabled(bool) {}
void setFluidBackgroundIntensity(int) {}
}  // namespace app

namespace {

// 代理运行面假服务（settings 整页 compose 会取代理状态；口径抄
// settings_proxy_card_probe，避免 nullptr 分支混入取证画面）
class FakeProxyService final : public ::core::IClaudeProxyService {
public:
    bool running_ = false;
    int port_ = 8888;
    bool managed_ = true;
    std::vector<std::string> warns_;
    std::string path_ = "C:/dev/null/.claude/settings.json";

    bool isProxyRunning() const override { return running_; }
    int proxyPort() const override { return port_; }
    void setConfiguredProxyPort(int port) override { port_ = port; }
    void stopProxy() override { running_ = false; }
    ::core::Result<int> startProxy(const std::string&, int port) override {
        running_ = true;
        return ::core::Result<int>::ok(port);
    }
    bool isClaudeCodeManaged() const override { return managed_; }
    std::vector<std::string> lastSyncWarnings() const override { return warns_; }
    std::string settingsFilePath() const override { return path_; }
};

void printFrame(const char* name, const core::dsl::Element* e) {
    if (e == nullptr) {
        std::cerr << "web_access_page_probe: FAIL——缺元素 " << name << "\n";
        return;
    }
    std::cout << "[frame] " << name << " x=" << e->frame.x << " y=" << e->frame.y
              << " w=" << e->frame.width << " h=" << e->frame.height << "\n";
}

}  // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    if (!probe::initializeWindowBackend()) return 1;
    auto window = probe::makeWindow("web_access_page_probe", args.windowW,
                                    args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        return 2;
    }

    test_support::TestEnv env("web_access_page_probe", "webpage", true);

    FakeProxyService fake;
    ::core::ScopedService<::core::IClaudeProxyService> proxyReg{&fake};

    // 真实网页终端服务：端口 0（临时）→ 未绑定态（MFA QR + 倒计时）
    module::terminal::web::WebTerminalService webSvc;
    webSvc.setPortForTest(0);
    if (webSvc.start().isFail()) {
        std::cerr << "web_access_page_probe: FAIL——服务启动失败\n";
        return 1;
    }
    ::core::ScopedService<::core::IWebTerminalService> webReg{&webSvc};
    const core::WebAccessSnapshot snap = webSvc.snapshot();
    std::cout << "[svc] running=" << snap.running << " port=" << snap.port
              << " qrSize=" << snap.qrSize
              << " token=" << snap.tokenRemainingSec << "s\n";

    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();
    mod->onPageEnter();
    ::core::theme::setDark();  // 装机默认暗色（onStart 之后置档，同款已知坑）

    ::core::dsl::Runtime runtime;
    runtime.initialize(window);
    const float w = static_cast<float>(args.windowW);
    const float h = static_cast<float>(args.windowH);
    eui::Ui* ui = nullptr;
    auto composeOnce = [&](eui::Ui& u, const eui::Screen& s) {
        ui = &u;
        mod->compose(u, s);
    };
    // 帧泵：首遍建树（通用 tab），随后找「网页终端」tab 按元素中心注入点击
    probe::composeModuleFrame(runtime, window, "webpage", w, h, composeOnce);
    const auto* tab = ui->find("settings.tabs.4");
    if (tab == nullptr) {
        std::cerr << "web_access_page_probe: FAIL——网页终端 tab 不可见"
                  << "（终端模块门控未开？）\n";
        return 1;
    }
    const double cx = tab->frame.x + tab->frame.width * 0.5;
    const double cy = tab->frame.y + tab->frame.height * 0.5;
    std::cout << "[click] settings.tabs.4 at (" << cx << "," << cy << ")\n";
    probe::click(window, runtime, cx, cy);
    // 点击后的渲染帧（两遍：建树 + 出图）
    probe::composeModuleFrame(runtime, window, "webpage", w, h, composeOnce);
    probe::composeModuleFrame(runtime, window, "webpage", w, h, composeOnce);

    printFrame("settings.card.web_access",
               ui->find("settings.card.web_access"));
    printFrame("settings.card.web_access.qr.bg",
               ui->find("settings.card.web_access.qr.bg"));

    bool passed = ui->find("settings.card.web_access.qr.bg") != nullptr;
    probe::captureIfRequested(args, window, runtime, &passed);

    (void)webSvc.stop();
    probe::terminateWindowBackend();
    std::cout << (passed ? "web_access_page_probe: PASS\n"
                        : "web_access_page_probe: FAIL\n");
    return passed ? 0 : 1;
}
