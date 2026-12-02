// src/quit_save_bridge.cpp
// 退出丢稿防线桥实现（语义见 quit_save_bridge.h）。独立置顶子窗承接确认交互
// （不唤起主窗），视觉遵循 #156 弹窗规范；主题 token 每帧取 current()（跟随换肤）。
#include "quit_save_bridge.h"

#include <core/window/window_backend.h>
#include <eui/app.h>  // app::requestExit
#include <eui/dsl_base.h>
#include <eui/dsl_app.h>

#include "ui_kit/confirm_window_shell.h"

#include <cstdint>
#include <string>

namespace app::quit_save {

namespace {

HasUnsavedHandler g_hasUnsaved = nullptr;
DiscardHandler g_discard = nullptr;
SaveNowHandler g_saveNow = nullptr;
bool g_dialogOpen = false;
std::uint64_t g_generation = 0;
core::window::Handle g_windowHandle = nullptr;
// 弹窗语义：SaveFailed = 保存失败（重试/放弃）；Unsaved = 未装配保存缝的旧确认语义
enum class DialogMode { Unsaved, SaveFailed };
DialogMode g_mode = DialogMode::Unsaved;

void closeDialogWindow() {
    ++g_generation;
    g_dialogOpen = false;
    if (g_windowHandle != nullptr) {
        core::window::Handle handle = g_windowHandle;
        g_windowHandle = nullptr;
        core::window::requestWindowClose(handle);
    }
}

void composeConfirmWindow(eui::Ui& ui, const eui::Screen& screen) {
    if (!g_dialogOpen) {
        return;
    }
    const bool saveFailed = g_mode == DialogMode::SaveFailed;
    ui_kit::ConfirmWindowContentSpec spec{};
    spec.idPrefix = "app.quitsave";
    spec.title = saveFailed ? "保存失败" : "有未保存修改";
    spec.mainTextId = "app.quitsave.msg.main";
    spec.mainText = saveFailed
        ? "退出前保存失败，未落盘的编辑仍在内存中。可重试保存，或放弃修改并退出。"
        : "有未保存的修改尚未写入磁盘，退出后将丢失。";
    spec.subTextId = "app.quitsave.msg.sub";
    spec.subText = saveFailed
        ? "「放弃并退出」将丢弃本次编辑内容。"
        : "「放弃修改并退出」将丢弃未保存内容；「放弃退出」返回应用继续编辑。";
    spec.confirmLabel = saveFailed ? "重试保存" : "放弃修改并退出";
    spec.confirmDanger = !saveFailed;
    spec.onConfirm = saveFailed ? std::function<void()>([] { retrySave(); })
                                : std::function<void()>([] { confirmDiscardAndExit(); });
    spec.cancelLabel = saveFailed ? "放弃并退出" : "放弃退出";
    spec.onCancel = saveFailed ? std::function<void()>([] { confirmDiscardAndExit(); })
                               : std::function<void()>([] { closeDialogWindow(); });
    ui_kit::composeConfirmWindowShell(ui, screen, spec);
}

void openConfirmWindow(std::uint64_t gen) {
    app::DslWindowConfig config =
        ui_kit::makeConfirmWindowConfig("退出确认", "app.quit_save");
    config.onWindowCreated([gen](core::window::Handle handle) {
        if (gen != g_generation) {
            core::window::requestWindowClose(handle);
            return;
        }
        g_windowHandle = handle;
    });
    config.onWindowDestroyed([gen](core::window::Handle handle) {
        if (gen != g_generation) {
            return;
        }
        if (g_windowHandle == handle) {
            g_windowHandle = nullptr;
        }
        g_dialogOpen = false;
    });
    config.onKeyEvent([gen](const eui::KeyEvent& key) {
        if (gen == g_generation && key.key == eui::InputKey::Escape &&
            g_windowHandle != nullptr) {
            closeDialogWindow();
        }
    });
    app::openWindow(config, [gen](eui::Ui& ui, const eui::Screen& screen) {
        if (gen != g_generation) {
            return;
        }
        composeConfirmWindow(ui, screen);
    });
}

}  // namespace

void setHandlers(HasUnsavedHandler hasUnsaved, DiscardHandler discard) {
    g_hasUnsaved = hasUnsaved;
    g_discard = discard;
}

void setSaveHandler(SaveNowHandler saveNow) {
    g_saveNow = saveNow;
}

bool guard() {
    // 未装配或无未保存修改 = 放行（退出直通）
    if (g_hasUnsaved == nullptr || !g_hasUnsaved()) {
        if (g_dialogOpen) {
            closeDialogWindow();
        }
        return true;
    }
    // 有未保存：装配了保存缝就先同步落盘；成功 = 直通退出（dirty 已清）。
    if (g_saveNow != nullptr) {
        if (g_saveNow()) {
            if (g_dialogOpen) {
                closeDialogWindow();
            }
            return true;
        }
        g_mode = DialogMode::SaveFailed;
    } else {
        g_mode = DialogMode::Unsaved;
    }
    if (!g_dialogOpen) {
        g_dialogOpen = true;
        openConfirmWindow(++g_generation);
    }
    return false;
}

bool retrySave() {
    if (g_saveNow != nullptr && g_saveNow()) {
        closeDialogWindow();
        app::requestExit();
        return true;
    }
    return false;  // 仍失败：子窗保持，用户可继续重试或取消
}

void confirmDiscardAndExit() {
    closeDialogWindow();
    if (g_discard != nullptr) {
        g_discard();
    }
    app::requestExit();
}

bool dialogOpenForTest() {
    return g_dialogOpen;
}

void resetForTest() {
    closeDialogWindow();
    g_hasUnsaved = nullptr;
    g_discard = nullptr;
    g_saveNow = nullptr;
    g_mode = DialogMode::Unsaved;
    // 排空 EUI 待开窗队列，防本用例 guard() 遗留请求串味到后续用例。
    (void)app::consumeWindowRequests();
}

}  // namespace app::quit_save
