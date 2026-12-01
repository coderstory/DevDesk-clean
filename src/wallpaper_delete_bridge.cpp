// src/wallpaper_delete_bridge.cpp
// 壁纸素材删除确认弹窗桥实现（语义见 wallpaper_delete_bridge.h）。
// 独立置顶子窗承接确认交互（不唤起主窗），视觉遵循 #156 危险变体规范；主题 token
// 每帧取 current()（跟随换肤）。结果队列跨线程：worker postResult，主线程 drain。
#include "wallpaper_delete_bridge.h"

#include <core/window/window_backend.h>
#include <eui/dsl_app.h>

#include "platform/file_trash.h"  // TrashFailure 档位（文案映射）
#include "ui_kit/confirm_window_shell.h"

#include <cstddef>
#include <cstdint>
#include <mutex>

namespace app::wallpaper_delete {

namespace {

TargetProvider g_target = nullptr;
ConfirmHandler g_confirm = nullptr;
bool g_dialogOpen = false;
bool g_pendingConfirm = false;
std::uint64_t g_generation = 0;
core::window::Handle g_windowHandle = nullptr;
CloseWindowHookForTest g_closeWindowForTest = nullptr;

// 打开时取的目标（仅用于标题/文件名展示）；执行时服务重新取当前项。
DeleteTarget g_openTarget{};

std::mutex g_resultsMutex;
std::vector<std::pair<std::string, std::string>> g_results;

void closeWindowHandle(core::window::Handle handle) {
    if (g_closeWindowForTest != nullptr) {
        g_closeWindowForTest(handle);
        return;
    }
    core::window::requestWindowClose(handle);
}

// 弹窗文件名展示：超长中间截断，保留扩展名（文件名进弹窗唯一入口）。
// 例：aaaaaaaaaaaaaaaaaaaaaaaaaaaa.mp4 → aaaaaaaa…aaaaaaaa.mp4
std::string middleTruncateFileName(const std::string& fileName, std::size_t maxChars) {
    if (fileName.size() <= maxChars || maxChars < 8) {
        return fileName;
    }
    const std::string::size_type dot = fileName.find_last_of('.');
    // 扩展名（含点）只在「点不在首位且不太长」时保留，否则整体当无扩展名。
    std::string extension;
    std::size_t stemLen = fileName.size();
    if (dot != std::string::npos && dot > 0 && fileName.size() - dot <= 8) {
        extension = fileName.substr(dot);
        stemLen = dot;
    }
    const std::size_t keep = maxChars - extension.size() - 1;  // 1 = 省略号
    if (keep < 2) {
        return fileName.substr(0, maxChars);
    }
    const std::size_t head = (keep + 1) / 2;
    const std::size_t tail = keep - head;
    return fileName.substr(0, head) + "\xE2\x80\xA6" +  // …
           fileName.substr(stemLen - tail, tail) + extension;
}

const char* folderNameOf(const std::string& path) {
    const std::string::size_type slash = path.find_last_of("/\\");
    return path.c_str() + (slash == std::string::npos ? 0 : slash + 1);
}

void triggerConfirmClose() {
    g_pendingConfirm = true;
    if (g_windowHandle != nullptr) {
        closeWindowHandle(g_windowHandle);
        return;
    }
    // P1-3 (#523)：开窗尚在队列期（onWindowCreated 未到）收尾必须递增 generation，
    // 让迟到的 onWindowCreated 识别过时代并立即关窗，防止挂出永不关的空白孤儿窗。
    ++g_generation;
    g_dialogOpen = false;
    g_pendingConfirm = false;
    if (g_confirm != nullptr) {
        g_confirm();
    }
}

void triggerCancelClose() {
    g_pendingConfirm = false;
    if (g_windowHandle != nullptr) {
        closeWindowHandle(g_windowHandle);
        return;
    }
    // P1-3 (#523)：同上，对称递增 generation 拦住迟到的 onWindowCreated。
    ++g_generation;
    g_dialogOpen = false;
}

void composeConfirmWindow(eui::Ui& ui, const eui::Screen& screen) {
    if (!g_dialogOpen) {
        return;
    }
    ui_kit::ConfirmWindowContentSpec spec{};
    spec.idPrefix = "app.wallpaperdelete";
    spec.title = g_openTarget.image ? "把当前图片移到废纸篓？"
                                    : "把当前视频移到废纸篓？";
    spec.mainTextId = "app.wallpaperdelete.msg.name";
    spec.mainText =
        middleTruncateFileName(folderNameOf(g_openTarget.fileName), 40);
    spec.subTextId = "app.wallpaperdelete.msg.hint";
    spec.subText =
        "文件会移到系统废纸篓，之后可从废纸篓恢复。删除后会自动播放下一个。";
    spec.confirmLabel = "移到废纸篓";
    spec.confirmDanger = true;
    spec.onConfirm = [] { triggerConfirmClose(); };
    spec.cancelLabel = "取消";
    spec.onCancel = [] { triggerCancelClose(); };
    ui_kit::composeConfirmWindowShell(ui, screen, spec);
}

void openConfirmWindow(std::uint64_t gen) {
    app::DslWindowConfig config =
        ui_kit::makeConfirmWindowConfig("删除确认", "app.wallpaper_delete");
    config.onWindowCreated([gen](core::window::Handle handle) {
        if (gen != g_generation) {
            closeWindowHandle(handle);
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
        const bool confirmed = g_pendingConfirm;
        g_pendingConfirm = false;
        if (confirmed && g_confirm != nullptr) {
            g_confirm();
        }
    });
    config.onKeyEvent([gen](const eui::KeyEvent& key) {
        if (gen == g_generation && key.key == eui::InputKey::Escape &&
            g_windowHandle != nullptr) {
            g_pendingConfirm = false;
            closeWindowHandle(g_windowHandle);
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

void setHandlers(TargetProvider target, ConfirmHandler confirm) {
    g_target = target;
    g_confirm = confirm;
}

void openConfirm() {
    if (g_target == nullptr) {
        return;
    }
    const DeleteTarget target = g_target();
    if (!target.available) {
        return;
    }
    g_openTarget = target;
    if (g_dialogOpen) {
        return;
    }
    g_dialogOpen = true;
    g_pendingConfirm = false;
    openConfirmWindow(++g_generation);
}

ToastText toastTextForResult(bool ok, const std::string& fileName, int failureKind) {
    if (ok) {
        return {"已移到废纸篓", fileName};
    }
    // failureKind = platform::file_trash::TrashFailure 整数值（桥不懂平台枚举，
    // 用裸 int 保持缝本体零平台依赖）。
    switch (static_cast<platform::file_trash::TrashFailure>(failureKind)) {
        case platform::file_trash::TrashFailure::NotFound:
            return {"删除失败", "文件已被移动或占用，文件仍在文件夹里"};
        case platform::file_trash::TrashFailure::PermissionDenied:
            return {"删除失败", "没有权限删除这个文件，文件仍在文件夹里"};
        case platform::file_trash::TrashFailure::TrashUnavailable:
            return {"删除失败", "系统废纸篓当前不可用，文件仍在文件夹里"};
        case platform::file_trash::TrashFailure::Busy:
            return {"删除失败", "文件正被占用，文件仍在文件夹里"};
        case platform::file_trash::TrashFailure::None:
            break;  // 成功已由 ok 覆盖；落到兜底
    }
    return {"删除失败", "文件仍在文件夹里"};
}

void postResult(bool ok, const std::string& fileName, int failureKind) {
    const ToastText text = toastTextForResult(ok, fileName, failureKind);
    std::lock_guard<std::mutex> lock(g_resultsMutex);
    g_results.emplace_back(text.title, text.message);
}

std::vector<std::pair<std::string, std::string>> takeResults() {
    std::lock_guard<std::mutex> lock(g_resultsMutex);
    std::vector<std::pair<std::string, std::string>> out;
    out.swap(g_results);
    return out;
}

bool dialogOpenForTest() {
    return g_dialogOpen;
}

bool windowHandleAttachedForTest() {
    return g_windowHandle != nullptr;
}

void setCloseWindowHookForTest(CloseWindowHookForTest fn) {
    g_closeWindowForTest = fn;
}

void composeWindowForTest(eui::Ui& ui, const eui::Screen& screen) {
    composeConfirmWindow(ui, screen);
}

void resetForTest() {
    ++g_generation;
    if (g_windowHandle != nullptr) {
        core::window::Handle handle = g_windowHandle;
        g_windowHandle = nullptr;
        closeWindowHandle(handle);
    }
    g_closeWindowForTest = nullptr;
    g_target = nullptr;
    g_confirm = nullptr;
    g_dialogOpen = false;
    g_pendingConfirm = false;
    g_openTarget = DeleteTarget{};
    std::lock_guard<std::mutex> lock(g_resultsMutex);
    g_results.clear();
    // 排空 EUI 待开窗队列，防本用例 openConfirm 遗留请求串味到后续用例。
    (void)app::consumeWindowRequests();
}

}  // namespace app::wallpaper_delete
