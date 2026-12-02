// web_access_probe.cpp — 设置页「网页终端」专区四态探针（need#490 W6 / need#2 整改）
//
// 运行：web_access_probe [--screenshot <路径>] [--size WxH]
// 不带 --screenshot = 纯 compose + 断言（零文件）。
// 断言：四态卡（关闭 / 错误 / 未绑定 / 已绑定）专区结构存在、开关/端口/地址/
// 二维码/绑定/自诊区齐备、错误态文案、二维码矩阵按 rect 落树；并采样二维码
// 绘制（~数百 rect）与无 QR 卡的 compose 帧耗时差。
#include "probes/probe_harness.h"
#include <eui/dsl_layout.h>
#include <eui/detail/dsl_app_impl.h>
#include "core/module_interface.h"
#include "settings_config.h"
#include "settings_ui_cards.h"
#include "web_access_card.h"
#include "module_terminal/web/web_terminal_service.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

// app:: 层桩（probe 不建应用级 UI，compose 走 probe::composeModuleFrame）
namespace app {
const app::DslAppConfig& dslAppConfig() {
    static const DslAppConfig config =
        DslAppConfig{}.title("devdesk_web_access_probe");
    return config;
}
void compose(eui::Ui&, const eui::Screen&) {}
}  // namespace app

namespace {

using module::settings::CardDrawArgs;
using module::settings::SettingsCardActions;
using module::settings::SettingsCardsIn;
using module::settings::SettingsConfig;

constexpr float kCardW = 540.0f;

// 卡绘制：构造只读入参/空回调（探针不点击，回调不触发）。
// need#583：面板状态机三槽由模块覆写——探针镜像模块采样口径（bindPanel 槽）。
void drawCard(eui::Ui& ui, const std::string& id,
              const core::WebAccessSnapshot& snap, float w) {
    static SettingsConfig cfg;
    static std::string proxyDraft;
    static std::vector<std::string> logTail;
    SettingsCardsIn in{cfg, proxyDraft, logTail};
    in.webAccess = snap;
    SettingsCardActions a;
    const auto& t = core::theme::current();
    CardDrawArgs args{ui, id, w,
                      module::settings::webAccessCardHeight(snap, w), t,
                      0.0f, 0.0f, in, a, /*narrow=*/false};
    module::settings::drawWebAccessCard(args);
}

int countPrefixInUi(core::dsl::Ui& ui, const std::string& prefix) {
    int n = 0;
    std::function<void(const core::dsl::Element*)> walk =
        [&](const core::dsl::Element* e) {
            if (e == nullptr) return;
            // 元素 id 带页面 id 前缀（<pageId>.<逻辑 id>），按「包含」计数。
            if (e->id.find(prefix) != std::string::npos) ++n;
            for (const auto& c : e->children) walk(c.get());
        };
    for (const auto& root : ui.roots()) walk(root.get());
    return n;
}

bool requireText(core::dsl::Ui& ui, const std::string& id,
                 const std::string& needle, bool* passed) {
    const auto* e = ui.find(id);
    if (e == nullptr) {
        std::cerr << "web_access_probe: FAIL——缺元素 " << id << "\n";
        *passed = false;
        return false;
    }
    if (!needle.empty() && e->text.find(needle) == std::string::npos) {
        std::cerr << "web_access_probe: FAIL——" << id << " 文案=\""
                  << e->text << "\" 不含 \"" << needle << "\"\n";
        *passed = false;
        return false;
    }
    return true;
}

core::WebAccessSnapshot makeUnbound(int qrSize, std::vector<uint8_t> qr) {
    core::WebAccessSnapshot s;
    s.running = true;
    s.port = 7878;
    s.configuredPort = 7878;
    s.bindState = core::WebBindState::Listening;
    s.addresses = {"http://192.168.1.23:7878", "http://127.0.0.1:7878"};
    s.qrSize = qrSize;
    s.qrMatrix = std::move(qr);
    s.tokenRemainingSec = 272;
    // need#583：面板状态机三槽（模块采样口径镜像——真实快照未绑定展开）
    s.bindPanel = core::WebBindPanelState::Unbound;
    s.bindRemainingAttempts = module::settings::kWebBindMaxAttempts;
    return s;
}

template <typename Fn>
double averageComposeMs(core::dsl::Runtime& runtime,
                        core::window::Handle window, const char* page,
                        float w, float h, Fn&& fn, int iterations) {
    double total = 0.0;
    for (int i = 0; i < iterations; ++i) {
        const auto start = std::chrono::steady_clock::now();
        probe::composeModuleFrame(runtime, window, page, w, h, fn);
        const auto end = std::chrono::steady_clock::now();
        total += std::chrono::duration<double, std::milli>(end - start).count();
    }
    return total / static_cast<double>(iterations);
}

}  // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    if (!probe::initializeWindowBackend()) return 1;
    auto window = probe::makeWindow("web_access_probe", args.windowW,
                                    args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        return 2;
    }

    core::dsl::Runtime runtime;
    runtime.initialize(window);
    const float w = static_cast<float>(args.windowW);
    const float h = static_cast<float>(args.windowH);
    bool passed = true;

    // 四态快照
    core::WebAccessSnapshot closed;
    closed.configuredPort = 7878;

    core::WebAccessSnapshot error;
    error.configuredPort = 7878;
    error.bindState = core::WebBindState::Error;
    error.error = "端口 7878 被占用，请更换端口后重试";

    // 未绑定态必须来自真实服务快照（不得自造矩阵）：起服务 → snapshot() 取 QR/地址/倒计时。
    module::terminal::web::WebTerminalService service;
    service.setPortForTest(0);
    auto started = service.start();
    if (started.isFail()) {
        std::cerr << "web_access_probe: FAIL——服务启动失败: " << started.errorMessage() << "\n";
        probe::terminateWindowBackend();
        return 1;
    }
    core::WebAccessSnapshot unbound = service.snapshot();
    // need#583：服务快照不含面板状态机三槽（模块覆写契约）——探针在此镜像
    // module_settings 采样口径：未绑定展开态
    unbound.bindPanel = core::WebBindPanelState::Unbound;
    unbound.bindRemainingAttempts = module::settings::kWebBindMaxAttempts;
    if (!unbound.running || unbound.qrSize < 21 || unbound.qrMatrix.empty() ||
        unbound.tokenRemainingSec <= 0) {
        std::cerr << "web_access_probe: FAIL——真实服务快照缺二维码/令牌"
                  << " qrSize=" << unbound.qrSize
                  << " token=" << unbound.tokenRemainingSec << "\n";
        passed = false;
    }
    const int qrSize = unbound.qrSize;

    core::WebAccessSnapshot bound = makeUnbound(0, {});
    bound.qrMatrix.clear();
    bound.tokenRemainingSec = 0;
    bound.bindTime = 1763900000;
    bound.lastLogin = 1763903600;
    bound.onlineCount = 2;
    bound.bindPanel = core::WebBindPanelState::Bound;

    // 2×2 四态图（截图证据）
    core::dsl::Ui* ui = nullptr;
    auto composeGrid = [&](eui::Ui& uiRef, const eui::Screen&) {
        ui = &uiRef;
        const float colW = (w - 48.0f) / 2.0f;
        uiRef.row("probe.grid").size(w, h).gap(16.0f).content([&] {
            uiRef.column("probe.col1").size(colW, h).gap(16.0f).content([&] {
                // 未绑定卡必须排首列首位：QR 盒（卡内 y=240 逻辑）是本探针
                // --screenshot 渲染取证的唯一拍摄对象，排在关闭卡（高 ~500）
                // 之后会被推出工作区窗口（探针窗口高被钳到 ~726 逻辑）——
                // bug#576 复验因此取证不到像素。四态断言全部按 id 查树，
                // 与可视位置无关，本顺序不影响任何断言。
                drawCard(uiRef, "web.unbound", unbound, colW);
                drawCard(uiRef, "web.closed", closed, colW);
            });
            uiRef.column("probe.col2").size(colW, h).gap(16.0f).content([&] {
                drawCard(uiRef, "web.error", error, colW);
                drawCard(uiRef, "web.bound", bound, colW);
            });
        });
    };
    probe::composeModuleFrame(runtime, window, "webprobe", w, h, composeGrid);

    if (ui == nullptr) {
        std::cerr << "web_access_probe: FAIL——compose 未建出 UI 树\n";
        return 1;
    }

    // 专区四部分 + 开关/端口（关闭态）；F2/F3 后地址块与日志按钮不复存在
    requireText(*ui, "web.closed.title", "网页终端", &passed);
    requireText(*ui, "web.closed.switch.label", "启用网页终端", &passed);
    ui->find("web.closed.sw.track") != nullptr ||
        (std::cerr << "web_access_probe: FAIL——缺开关轨道\n", passed = false);
    ui->find("web.closed.port.input") != nullptr ||
        (std::cerr << "web_access_probe: FAIL——关闭态端口不可编辑\n",
         passed = false);
    ui->find("web.closed.addr.empty") == nullptr ||
        (std::cerr << "web_access_probe: FAIL——地址块未删净\n", passed = false);
    requireText(*ui, "web.closed.bind.empty", "开启网页终端后可在此绑定", &passed);
    requireText(*ui, "web.closed.diag.title", "自诊信息", &passed);

    // 错误态：红字含「端口」
    requireText(*ui, "web.error.error", "端口", &passed);

    // 未绑定态：二维码 + 步骤列 + 确认行（need583：倒计时/刷新/说明列退役）；地址行已删
    ui->find("web.unbound.addr.0.text") == nullptr ||
        (std::cerr << "web_access_probe: FAIL——未绑定态地址行未删净\n",
         passed = false);
    const auto* qrBg = ui->find("web.unbound.qr.bg");
    if (qrBg == nullptr) {
        std::cerr << "web_access_probe: FAIL——未绑定态缺二维码底\n";
        passed = false;
    } else {
        // 网格对齐口径：渲染盒 = modPx×total ≤ 160 槽、差 < 1 模块行（total=qrSize+8
        // 静区）、正方——有效 QR 版本 total 除不尽 160，「恰好 160」恒红。同 doctest
        // 侧 web_access_card_geometry 口径。
        const float qrTotal = static_cast<float>(qrSize + 8);
        if (qrBg->frame.width > 160.0f ||
            qrBg->frame.width <= 160.0f - qrTotal ||
            std::fabs(qrBg->frame.width - qrBg->frame.height) > 0.01f) {
            std::cerr << "web_access_probe: FAIL——二维码盒 "
                      << qrBg->frame.width << "x" << qrBg->frame.height
                      << " 越 160 槽不变量\n";
            passed = false;
        }
    }
    const int qrRects = countPrefixInUi(*ui, "web.unbound.qr.m.");
    if (qrRects <= 0 || ui->find("web.unbound.qr.m.0.0") == nullptr) {
        std::cerr << "web_access_probe: FAIL——二维码未按 rect 落树（"
                  << qrRects << "）\n";
        passed = false;
    }
    ui->find("web.unbound.qr.countdown") == nullptr ||
        (std::cerr << "web_access_probe: FAIL——旧倒计时列未删净\n",
         passed = false);
    ui->find("web.unbound.qr.refresh") == nullptr ||
        (std::cerr << "web_access_probe: FAIL——旧刷新钮未删净\n",
         passed = false);
    requireText(*ui, "web.unbound.step1.text", "扫二维码", &passed);
    requireText(*ui, "web.unbound.step2.text", "6 位数字", &passed);
    requireText(*ui, "web.unbound.step.note", "均可", &passed);
    ui->find("web.unbound.code.input") != nullptr ||
        (std::cerr << "web_access_probe: FAIL——缺六位码输入框\n",
         passed = false);
    // 按钮文案在 EUI components::button 的 .text.normal 逐态子节点（本体 text 恒空）
    requireText(*ui, "web.unbound.bind.confirm.text.normal", "确认绑定",
                &passed);

    // 已绑定态：状态点+状态字+解绑钮+无二维码；旧内联确认行退役（need583 D1 弹窗）
    requireText(*ui, "web.bound.bind.state", "验证器已绑定", &passed);
    // 以下三查 need583 编辑时极性写反过一次（缺席态短接跳过断言/在场态误报），
    // 与 doctest 侧同口径回正：状态点必须在场；last 行与旧 confirm 行必须全缺席。
    ui->find("web.bound.bind.dot") != nullptr ||
        (std::cerr << "web_access_probe: FAIL——缺状态点\n", passed = false);
    ui->find("web.bound.bind.last") == nullptr ||
        (std::cerr << "web_access_probe: FAIL——左列最近登录行未删（need583 去重）\n",
         passed = false);
    const auto* unbindBtn = ui->find("web.bound.unbind");
    if (unbindBtn == nullptr) {
        std::cerr << "web_access_probe: FAIL——已绑定态缺解绑按钮\n";
        passed = false;
    }
    // 按钮文案同上：.text.normal 逐态子节点
    requireText(*ui, "web.bound.unbind.text.normal", "解绑", &passed);
    if (ui->find("web.bound.qr.bg") != nullptr) {
        std::cerr << "web_access_probe: FAIL——已绑定态仍渲染二维码\n";
        passed = false;
    }
    // need583：旧内联确认行由 D1 弹窗替代——本卡 confirm.* 节点必须全为零
    //（原链极性反了：全缺席才落 FAIL——好态反红）
    (ui->find("web.bound.confirm.text") == nullptr &&
     ui->find("web.bound.confirm.yes") == nullptr &&
     ui->find("web.bound.confirm.no") == nullptr) ||
        (std::cerr << "web_access_probe: FAIL——旧内联确认行未删净（D1 弹窗替代）\n",
         passed = false);
    // F4 并排带：两分组标题同树；自诊改 label-value 两列
    requireText(*ui, "web.bound.bind.title", "验证器绑定", &passed);
    requireText(*ui, "web.bound.diag.port.label", "监听地址", &passed);
    requireText(*ui, "web.bound.diag.online.label", "在线设备", &passed);
    requireText(*ui, "web.bound.diag.last.label", "最近登录", &passed);

    // 截图（渲染当前已断言的四态树）
    probe::captureIfRequested(args, window, runtime, &passed);

    // QR 绘制耗时采样：未绑定卡（含 ~数百 rect）vs 关闭卡
    auto composeUnbound = [&](eui::Ui& u, const eui::Screen&) {
        drawCard(u, "solo.unbound", unbound, kCardW);
    };
    auto composeClosed = [&](eui::Ui& u, const eui::Screen&) {
        drawCard(u, "solo.closed", closed, kCardW);
    };
    const double msClosed = averageComposeMs(runtime, window, "timing-a",
                                             kCardW, 900.0f, composeClosed, 10);
    const double msUnbound = averageComposeMs(
        runtime, window, "timing-b", kCardW, 900.0f, composeUnbound, 10);
    std::cout << "web_access_probe: qr size=" << qrSize
              << " darkRects=" << qrRects << " compose closed=" << msClosed
              << "ms unbound=" << msUnbound
              << "ms qrCost=" << (msUnbound - msClosed) << "ms\n";

    (void)service.stop();
    probe::terminateWindowBackend();
    if (!passed) {
        std::cerr << "web_access_probe: FAIL\n";
        return 1;
    }
    std::cout << "web_access_probe: PASS\n";
    return 0;
}
