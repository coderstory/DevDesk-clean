// src/wallpaper_delete_bridge.h
// 壁纸素材删除确认弹窗桥（need356 F-02 / bug#523）：托盘「删除当前视频/图片…」→
// 独立确认子窗（不唤起主窗）→ 确认后经壁纸托盘桥转发 service.requestDeleteCurrent()。
// 函数指针缝由 main.cpp 装配段注入；本头被 main.cpp / app_sidebar.cpp /
// wallpaper_service.cpp 引用。
//
// 线程：postResult 任意线程可入（mutex 保护的结果队列）；takeResults 只在主线程
// （showAppNotice 非线程安全，禁 worker 直投 toast）。
#pragma once

#include <eui/dsl_base.h>

#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace app::wallpaper_delete {

// 弹窗打开时的目标（仅供参考展示）：执行时服务重新取当前项，不信任本快照。
struct DeleteTarget {
    bool available = false;
    std::string fileName;
    bool image = false;
};

using TargetProvider = DeleteTarget (*)(void);
using ConfirmHandler = void (*)(void);

// 传 nullptr 对 = 恢复空桩（未装配 = 弹窗永不打开，确认无动作）。
void setHandlers(TargetProvider target, ConfirmHandler confirm);

// 托盘删除项的落点（主线程）：取目标 → 打开独立确认子窗（不唤主窗）。目标不可删 = no-op。
void openConfirm();

// 删除结果 → toast 文案（纯函数，headless 可测）。
// failureKind = platform::file_trash::TrashFailure 的整数值（ok=true 时忽略）。
struct ToastText {
    std::string title;
    std::string message;
};
ToastText toastTextForResult(bool ok, const std::string& fileName, int failureKind);

// worker 线程写结果队列（mutex）；主线程 takeResults 后逐条 showAppNotice。
void postResult(bool ok, const std::string& fileName, int failureKind);
std::vector<std::pair<std::string, std::string>> takeResults();

// ── 单测 / 探针观察缝（最小缝纪律同 quit_save_bridge）──
bool dialogOpenForTest();
bool windowHandleAttachedForTest();
using CloseWindowHookForTest = void (*)(void* handle);
void setCloseWindowHookForTest(CloseWindowHookForTest fn);
void composeWindowForTest(eui::Ui& ui, const eui::Screen& screen);
void resetForTest();

}  // namespace app::wallpaper_delete

static_assert(std::is_same_v<decltype(&app::wallpaper_delete::setHandlers),
                             void (*)(app::wallpaper_delete::TargetProvider,
                                      app::wallpaper_delete::ConfirmHandler)>,
              "wallpaper_delete_bridge: setHandlers 签名漂移");
static_assert(std::is_same_v<decltype(&app::wallpaper_delete::openConfirm),
                             void (*)(void)>,
              "wallpaper_delete_bridge: openConfirm 签名漂移");
static_assert(std::is_same_v<decltype(&app::wallpaper_delete::postResult),
                             void (*)(bool, const std::string&, int)>,
              "wallpaper_delete_bridge: postResult 签名漂移");
