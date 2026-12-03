// tests/probes/web_bind_confirm_probe.cpp — MFA 确认绑定闭环反馈 E2E。
// 真窗口 + 真 settings 模块 + 假 IWebTerminalService（ServiceLocator 注入）。
// 防的事故（2026-12-03 用户报障）：「输入 6 位码点确认绑定，啥提示都没」。
//   B0 网页访问 tab 可达 + S1 面板在位（输入框 hit / 确认按钮）
//   G0 不足 6 位点击 → 守卫不调服务（现状不变量；静默无提示属报障待裁，
//      stderr 记录现状供人工判读，不作断言）
//   T0 键入 6 位码 → 按钮转 enabled（输入值回写链）
//   D0/F1 假服务返 bad_code → 错误行在场且在视口内 + 点击送达完整 6 位 code
//   F2 假服务返 ok → S5「验证器已绑定」行 + 绑定成功 toast 在场
// 输入注入：点击输入框聚焦 → queueText（TextInputEvent 派发到聚焦元素，
// input 组件 onTextInput 逐字符触发 onChange → setWebBindCode）。
#include "probe_harness.h"

#include <core/module_interface.h>
#include <core/service_locator.h>
#include <core/web_terminal_service.h>
#include <module_settings/web_access_card.h>
#include <ui_kit/light_toast.h>
#include <components/input_model.h>
#include <test_support.h>

#include <chrono>
#include <thread>
#include <cstdio>
#include <string>

extern "C" ::core::Module* create_settings_module();

// app:: 层链接桩（同 need581_align_audit_probe 口径）：settings_config/
// settings_module/web_access_card 引用的窗体视觉桥符号在默认探针链接集里由
// eui/detail/dsl_app_impl.h 的 inline 定义兜——本探针拉到的 obj 集不含任何
// 发出这些 inline 的 TU，显式 no-op 强符号满足链接（本探针不测窗体视觉链路）。
namespace app {
void setClearColor(const eui::Color&) {}
void setTitleBarAppearance(const core::platform::TitleBarAppearance&) {}
void setWindowEffect(core::platform::WindowEffect) {}
core::platform::WindowEffect activeWindowEffect() {
    return core::platform::WindowEffect::None;
}
float contentScale() { return 1.0f; }
void setFluidBackgroundIntensity(int) {}
}  // namespace app

namespace {

// 假服务：confirmBinding 行为由 mode 槽控制；记录收到的 code 供送达断言。
class FakeWebService final : public core::IWebTerminalService {
public:
    enum class Mode { BadCode, Ok, BadToken };

    Mode mode = Mode::BadCode;
    std::string receivedCode;
    bool confirmCalled = false;
    int confirmCalls = 0;
    bool bound = false;
    int tokenSec = 300;  // 令牌剩余秒（R0 到期沿用例可控）

    core::WebAccessSnapshot snapshot() const override {
        core::WebAccessSnapshot s;
        s.running = true;
        s.port = 7878;
        s.configuredPort = 7878;
        s.addresses = {"127.0.0.1"};
        s.bindState = core::WebBindState::Listening;
        s.bindTime = bound ? 1763900000 : 0;
        // QR 矩阵给 2x2 占位（面板几何只依赖 qrSize>0）
        s.qrMatrix = {0, 1, 1, 0};
        s.qrSize = 2;
        s.tokenRemainingSec = tokenSec;
        return s;
    }
    core::Result<void> start() override {
        return core::Result<void>::ok();
    }
    core::Result<void> stop() override {
        return core::Result<void>::ok();
    }
    core::Result<void> refreshToken() override {
        tokenSec = 300;  // 真语义：重生成即满窗
        return core::Result<void>::ok();
    }
    core::Result<void> revokeBinding() override {
        bound = false;
        return core::Result<void>::ok();
    }
    core::Result<void> confirmBinding(const std::string& code) override {
        ++confirmCalls;
        confirmCalled = true;
        receivedCode = code;
        if (mode == Mode::Ok) {
            bound = true;
            return core::Result<void>::ok();
        }
        if (mode == Mode::BadToken) {
            return core::Result<void>::fail(core::ErrorCode::Conflict,
                                            "bad_token");
        }
        return core::Result<void>::fail(core::ErrorCode::ValidationError,
                                        "bad_code");
    }
    core::Result<void> writeSettings(
        const core::TerminalSettingsPatch&) override {
        return core::Result<void>::ok();
    }
};

}  // namespace

int main(int argc, char* argv[]) {
    auto args = probe::parseProbeArgs(argc, argv);
    if (!probe::initializeWindowBackend()) return 1;
    auto window = probe::makeWindow("web_bind_confirm_probe", args.windowW,
                                    args.windowH);
    if (!window) {
        probe::terminateWindowBackend();
        return 1;
    }

    // 数据根 + 配置隔离（与 test_settings 同款夹具；不碰真机 config/app_secrets）
    test_support::TestEnv env("webbind", "probe", true);
    test_support::ScopedConfigPath cfgEnv(
        test_support::tempConfigFile("webbind", "probe_cfg"));

    FakeWebService fake;
    core::ScopedService<core::IWebTerminalService> svcReg(&fake);

    core::dsl::Runtime runtime;
    runtime.initialize(window);
    std::unique_ptr<::core::Module> mod(create_settings_module());
    mod->onStart();

    eui::Ui* ui = nullptr;
    auto composeFrame = [&] {
        probe::composeModuleFrame(runtime, window, "probe",
                                  static_cast<float>(args.windowW),
                                  static_cast<float>(args.windowH),
                                  [&](eui::Ui& u, const eui::Screen& screen) {
                                      ui = &u;
                                      mod->compose(u, screen);
                                  });
    };

    bool passed = true;
    auto check = [&](bool cond, const std::string& what) {
        if (!cond) {
            std::cerr << "web_bind_confirm_probe: FAIL " << what << "\n";
            passed = false;
        }
    };

    constexpr const char* kCard = "settings.card.web_access";
    const std::string kInputHit = std::string(kCard) + ".code.input.hit";
    const std::string kInputId = std::string(kCard) + ".code.input";
    const std::string kConfirmBtn = std::string(kCard) + ".bind.confirm";
    const std::string kErrRow = std::string(kCard) + ".bind.err";

    auto clickElement = [&](const core::dsl::Element& element) {
        const float cx = element.frame.x + element.frame.width * 0.5f;
        const float cy = element.frame.y + element.frame.height * 0.5f;
        core::queuePointerButton(window, cx, cy, core::PointerButton::Left,
                                 core::PointerAction::Press, {});
        core::queuePointerButton(window, cx, cy, core::PointerButton::Left,
                                 core::PointerAction::Release, {});
    };
    auto find = [&](const std::string& id) -> const core::dsl::Element* {
        return ui != nullptr ? ui->find(id) : nullptr;
    };
    // 聚焦输入框、Esc 清空草稿（受控值覆写语义：不清空则键入为追加）再键入
    auto typeCode = [&](const std::string& digits) {
        const auto* hit = find(kInputHit);
        check(hit != nullptr, "输入框 hit 应存在");
        if (hit == nullptr) return;
        clickElement(*hit);
        composeFrame();
        check(ui != nullptr && ui->isFocused(kInputHit), "输入框应获焦");
        probe::queueKey(window, runtime, GLFW_KEY_ESCAPE,
                        core::KeyAction::Press, 0);
        probe::queueKey(window, runtime, GLFW_KEY_ESCAPE,
                        core::KeyAction::Release, 0);
        composeFrame();
        probe::queueText(window, runtime, digits);
        composeFrame();
        // 即时观测：键入后立即读输入内部 state（点击前口径）
        {
            auto& st = ui->state<components::input_detail::InputModel::InputState>(
                kInputId);
            std::cerr << "typeCode[" << digits << "] 后 state.text=[" << st.text
                      << "] focused=" << (ui->isFocused(kInputHit) ? 1 : 0)
                      << "\n";
        }
    };

    composeFrame();
    {
        // B0：切到网页访问 tab（kTabWebAccess=4），S1 面板在位
        const auto* tab = find("settings.tabs.4.hit");
        check(tab != nullptr, "B0 settings.tabs.4.hit（网页访问 tab）应存在");
        if (tab != nullptr) {
            clickElement(*tab);
            composeFrame();
        }
        check(find(kInputHit) != nullptr, "B0 六位码输入框应存在");
        check(find(kConfirmBtn) != nullptr, "B0 确认绑定按钮应存在");

        // G0（bug#588 红锚）：不足 6 位点击 → 守卫不调服务 + 可见提示（修前
        // 按钮禁用零派发=静默；修后按钮可点、守卫落「请输入 6 位数字」行）
        {
            typeCode("12345");
            fake.confirmCalled = false;
            const auto* btnG = find(kConfirmBtn);
            if (btnG != nullptr) {
                clickElement(*btnG);
                composeFrame();
            }
            check(!fake.confirmCalled, "G0 不足 6 位不应调服务（守卫在先）");
            check(find(kErrRow) != nullptr,
                  "G0 不足 6 位点击应有可见提示（勿静默）");
        }

        // R0（bug#588 红锚）：令牌到期沿静默重生 → 必须有持久可见告知
        //（修前换码零提示=用户验证器条目失配、此后每个码必错且不知情）
        {
            fake.tokenSec = 300;
            composeFrame();  // 建立到期沿基线（lastTokenSec=300）
            fake.tokenSec = 0;
            composeFrame();  // 到期沿：重生成 + 告知
            fake.tokenSec = 300;
            composeFrame();
            const auto* notice = find(std::string(kCard) + ".error");
            check(notice != nullptr,
                  "R0 令牌到期重生应有可见告知（二维码已更新）");
        }

        // T0：键入 6 位 → 按钮转 enabled
        {
            typeCode("123456");
            const auto* btn = find(kConfirmBtn);
            check(btn != nullptr && btn->disabled == false,
                  "T0 键入 6 位后确认按钮应转 enabled");
        }

        // T1：真键盘口径（GLFW 每按键 = KeyEvent+TextInputEvent 成对到达）。
        // 二分中：先用 typeCode（纯文本通道）+ 绑定 + 重置——若 F1 仍红则毒源
        // 在绑定/重置残留而非键入通道。
        {
            typeCode("654321");
            fake.mode = FakeWebService::Mode::Ok;
            fake.confirmCalled = false;
            const auto* btnT1 = find(kConfirmBtn);
            if (btnT1 != nullptr) {
                clickElement(*btnT1);
                composeFrame();
            }
            check(fake.confirmCalled && fake.receivedCode == "654321",
                  "T1 绑定点击应送达服务");
            check(find(std::string(kCard) + ".bind.state") != nullptr,
                  "T1 绑定成功应显示已绑定状态行");
            // 回未绑定态续跑 F 段（绑定真值来自假服务 bindTime）
            fake.bound = false;
            fake.mode = FakeWebService::Mode::BadCode;
            ui_kit::resetLightToastForTests();
            composeFrame();
            // 睡过 toast 展示期（1.5s）再续——若 F1 转绿即 toast 相关
            std::this_thread::sleep_for(std::chrono::milliseconds(1700));
            composeFrame();
        }

        // F1：bad_code → 错误行在场且在视口内 + 6 位码送达服务
        {
            typeCode("123456");  // T1 绑定成功已清面板，重输草稿
            fake.mode = FakeWebService::Mode::BadCode;
            fake.confirmCalled = false;
            const auto* btnF1 = find(kConfirmBtn);
            check(btnF1 != nullptr && btnF1->disabled == false,
                  "F1 六位码后按钮应可点");
            if (btnF1 != nullptr) {
                clickElement(*btnF1);
                composeFrame();
            }
            check(fake.confirmCalled && fake.receivedCode == "123456",
                  "F1 点击应把 6 位码送达服务");
            if (!fake.confirmCalled) {
                // 现场转储：输入组件内部 state.text（受控值回写断链定位）
                if (ui != nullptr) {
                    auto& st = ui->state<components::input_detail::InputModel::InputState>(
                        std::string(kCard) + ".code.input");
                    std::cerr << "F1 输入内部 state.text=[" << st.text
                              << "] cursor=" << st.cursor
                              << " composition=[" << st.compositionText << "]\n";
                }
                // 现场转储：点击未送达时的可观测树状态（拦截者定位）
                const auto* btnDbg = find(kConfirmBtn);
                const auto* hitDbg = find(kInputHit);
                std::cerr << "F1 诊断：btn=" << (btnDbg ? "在" : "无")
                          << " disabled=" << (btnDbg && btnDbg->disabled ? 1 : 0)
                          << " frame=(" << (btnDbg ? btnDbg->frame.x : -1)
                          << "," << (btnDbg ? btnDbg->frame.y : -1) << " "
                          << (btnDbg ? btnDbg->frame.width : -1) << "x"
                          << (btnDbg ? btnDbg->frame.height : -1) << ")"
                          << " hit=" << (hitDbg ? "在" : "无")
                          << " focused=" << (ui && ui->isFocused(kInputHit) ? 1 : 0)
                          << " toast="
                          << (find("settings.webbind.toast") ? "在" : "无")
                          << " dialog="
                          << (find("settings.web.unbind.title") ? "在" : "无")
                          << "\n";
                // 点击点命中栈：自 settings.root 递归收集包含点击点的元素
                //（id/interactive/disabled/zIndex——找出真正接住点击的那层）
                if (btnDbg != nullptr && ui != nullptr) {
                    const float px = btnDbg->frame.x + btnDbg->frame.width * 0.5f;
                    const float py = btnDbg->frame.y + btnDbg->frame.height * 0.5f;
                    const auto* root = ui->find("settings.root");
                    std::function<void(const core::dsl::Element*, int)> walk =
                        [&](const core::dsl::Element* e, int depth) {
                            if (e == nullptr) return;
                            const bool contains =
                                px >= e->frame.x && px < e->frame.x + e->frame.width &&
                                py >= e->frame.y && py < e->frame.y + e->frame.height;
                            if (contains && !e->id.empty()) {
                                std::cerr << "  命中栈 d" << depth << " " << e->id
                                          << " interactive=" << (e->interactive ? 1 : 0)
                                          << " disabled=" << (e->disabled ? 1 : 0)
                                          << " onClick=" << (e->onClick ? 1 : 0)
                                          << " frame=(" << e->frame.x << "," << e->frame.y
                                          << " " << e->frame.width << "x" << e->frame.height
                                          << ")\n";
                            }
                            for (const auto& c : e->children) walk(c.get(), depth + 1);
                        };
                    walk(root, 0);
                }
            }
            const auto* errRow = find(kErrRow);
            check(errRow != nullptr, "F1 bad_code 应显示错误行");
            const auto [actualW, actualH] = probe::windowLogicalSize(window);
            if (errRow != nullptr && actualH > 1.0f) {
                check(errRow->frame.y + errRow->frame.height <= actualH,
                      "F1 错误行应在视口内（y=" +
                          std::to_string(errRow->frame.y) + " 视口高 " +
                          std::to_string(actualH) + "）");
            }
        }

        // F2：ok → S5 已绑定行 + toast 在场（F1 错码已清空草稿，重新键入）
        {
            typeCode("888777");
            fake.mode = FakeWebService::Mode::Ok;
            fake.confirmCalled = false;
            const auto* btnF2 = find(kConfirmBtn);
            check(btnF2 != nullptr && btnF2->disabled == false,
                  "F2 六位码后按钮应可点");
            if (btnF2 != nullptr) {
                clickElement(*btnF2);
                composeFrame();
            }
            check(fake.confirmCalled && fake.receivedCode == "888777",
                  "F2 对码应送达服务");
            check(find(std::string(kCard) + ".bind.state") != nullptr,
                  "F2 绑定成功应显示已绑定状态行");
            check(find("settings.webbind.toast") != nullptr,
                  "F2 绑定成功 toast 应在场");
            check(find(kInputHit) == nullptr,
                  "F2 绑定成功后确认行应退役（S5）");
        }
    }

    mod->onStop();
    runtime.shutdown();
    probe::terminateWindowBackend();
    std::cout << (passed ? "PASS" : "FAIL") << "\n";
    return passed ? 0 : 1;
}
