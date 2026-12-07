#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "core/window/window_backend.h"

namespace core::platform {

/**
 * @brief 自定义托盘菜单项。text 为 "-" 表示分隔线（callback 忽略）。
 *
 * 回调在主线程托盘事件轮询中触发（与 Show/Exit 默认项同一通路）。
 */
struct TrayMenuItem {
    std::string text;
    std::function<void()> callback;

    bool isSeparator() const { return text == "-"; }
};

struct TrayOptions {
    std::string tooltip;
    std::string iconPath;
    /** 自定义菜单项；为空时回退默认 Show/Exit。 */
    std::vector<TrayMenuItem> menuItems;
    /** 有自定义项时是否保留默认 Show/Exit（默认保留）。 */
    bool keepDefaultMenuItems = true;
};

// 保存/目录模式只选路径，不执行写入。
enum class FileDialogMode { OpenFile, SaveFile, Directory };

struct FileDialogOptions {
    std::string prompt;
    std::vector<std::string> allowedExtensions;
    std::string initialDirectory;
    std::string filterName;
    bool allowMultiple = false;
    FileDialogMode mode = FileDialogMode::OpenFile;
    std::string defaultFileName;
    window::Handle parent = nullptr;
};

/** @brief 系统对话框的选中、取消或失败状态。 */
enum class FileDialogStatus {
    Selected /**< 已选中有效路径。 */,
    Cancelled /**< 用户取消。 */,
    Failed /**< 任务失败。 */
};

/** @brief 文件对话框结果，区分选中、取消与失败，并携带路径和错误信息。 */
struct FileDialogResult {
    /** @brief 操作状态，区分成功、取消与失败。 */
    FileDialogStatus status = FileDialogStatus::Cancelled;
    /** @brief 选中的本地路径集合。 */
    std::vector<std::string> paths;
    /** @brief 操作失败的具体原因。 */
    std::string error;

    /** @brief 查询用户是否确认选中了至少一个路径。 */
    bool selected() const {
        return status == FileDialogStatus::Selected && !paths.empty();
    }
};

/**
 * 保存文件对话框选项（need265）。比 FileDialogOptions 多 defaultName（预填文件名）与
 * defaultExtension（不含点；用户没输入扩展名时补齐）。跨平台契约：
 * - macOS 无扩展名过滤：AppleScript choose file name 不支持类型过滤，allowedExtensions
 *   被忽略（defaultExtension 补齐仍生效）；过滤语义只在 Windows/Linux 兑现。
 * - Cancelled ≠ Failed：Cancelled = 用户取消（error 为空），Failed = 对话框起不来或
 *   工具缺失（error 带原因）；上层对前者静默、对后者应报错。
 * - Windows 选已存在文件时由系统弹覆盖确认（OFN_OVERWRITEPROMPT），本层不二次询问；
 *   保存侧不校验文件必须存在（新文件本来就不存在）。
 */
struct SaveFileDialogOptions {
    std::string prompt;
    std::string defaultName;
    std::string defaultExtension;
    /** macOS 忽略（无类型过滤），契约见结构体注释。 */
    std::vector<std::string> allowedExtensions;
    std::string initialDirectory;
    std::string filterName;
};

/**
 * 保存文件对话框；返回与 openFileDialog 同型，paths 至多 1 项。
 */
FileDialogResult saveFileDialog(const SaveFileDialogOptions& options = {});

/** @brief 尝试修复不可用的进程工作目录，返回是否成功。 */
bool repairCurrentWorkingDirectory();
/** @brief 把资源路径解析为可访问的本地路径，兼容可执行文件旁的 assets。 */
std::string resolveResourcePath(const std::string& path);
/** @brief 请求系统打开 URL；只报告是否成功提交操作，不等待目标应用结束。 */
bool openUrl(const std::string& url);
/**
 * @brief 同步显示系统文件对话框，结果区分选中、取消与失败。
 * @param options 初始目录、筛选、多选与父窗口配置。
 * @return Selected、Cancelled 或 Failed；失败原因保存在 error。
 * @note 这是同步系统对话框调用，不在后台工作线程中驱动应用 UI。
 */
FileDialogResult openFileDialog(const FileDialogOptions& options = {});
/** @brief 保存路径选择；确认后仍由调用方写入文件。 */
FileDialogResult saveFileDialog(const FileDialogOptions& options = {});
/** @brief 选择本地目录。 */
FileDialogResult selectDirectoryDialog(const FileDialogOptions& options = {});
/** @brief 选择保存路径；取消或失败返回空串，不执行写入。 */
std::string chooseSaveFile(const FileDialogOptions& options = {});
/** @brief 选择目录并返回路径；取消或失败返回空串。 */
std::string chooseDirectory(const FileDialogOptions& options = {});
/** @brief 显示文件选择并返回首个路径；取消或失败返回空串。 */
std::string chooseFile(const FileDialogOptions& options = {});
/** @brief 显示多文件选择；取消或失败返回空集合。 */
std::vector<std::string> chooseFiles(const FileDialogOptions& options = {});
/** @brief 创建系统托盘资源，失败或后端不支持返回 false。 */
bool initializeTray(const TrayOptions& options);
/** @brief 查询托盘资源是否已经创建。 */
bool isTrayInitialized();
/**
 * @brief 注册/更新自定义托盘菜单（托盘未初始化时先存储，随 initializeTray 生效）。
 *
 * items 为空回退默认 Show/Exit；keepDefault=false 时仅有自定义项
 * （此时应用需自行提供退出入口）。主线程调用。
 */
void setTrayMenu(const std::vector<TrayMenuItem>& items, bool keepDefault = true);
/**
 * @brief 托盘菜单接管 handler（当前仅 Windows tray.h Win32 分支触发）。
 *
 * 托盘图标按下（左/右键）时先于原生菜单弹出调用 handler(x, y, leftButton)：
 * 返回 true = 上层已自行展示菜单（如 components::showStyledMenu 独立菜单窗），
 * 原生 TrackPopupMenu 被跳过；返回 false = 降级弹原生托盘菜单（保持既有行为）。
 * 坐标为光标物理像素（GetCursorPos）。在托盘消息泵（主线程）里调用，可在
 * handler 内安全走 app::openWindow / requestUpdate。传空 std::function 注销。
 * 其他平台不调用，注册无副作用。
 */
using TrayMenuRequestedHandler = std::function<bool(int x, int y, bool left_button)>;
void setTrayMenuRequestedHandler(TrayMenuRequestedHandler handler);
/** @brief 处理托盘事件；blocking 控制是否允许等待事件。 */
void pollTray(bool blocking = false);

/**
 * @brief 原生托盘通知横幅级别（Windows 映射到 NIIF_INFO / WARNING / ERROR）。
 */
enum class TrayNotificationLevel {
    Info,
    Warning,
    Error
};

/**
 * @brief 显示原生托盘通知横幅（当前仅 Windows；其余平台返回 false）。
 *
 * 可在任意线程调用：Win32 后端会把内容拷贝进队列并 PostMessage 到托盘窗口，
 * 由 UI 线程调用 Shell_NotifyIconW(NIF_INFO)。UTF-8 严格校验，标题/正文按
 * Windows 限制截断（63/255 个 UTF-16 码元，不切开代理对）。
 * 返回 true 只代表已交给 Shell，不代表用户实际看到横幅。
 */
bool showTrayNotification(std::string_view title, std::string_view body,
                          TrayNotificationLevel level = TrayNotificationLevel::Info);

/** @brief 取出并清除托盘请求显示主窗口的标记。 */
bool consumeTrayShowRequested();
/** @brief 取出并清除托盘请求退出应用的标记。 */
bool consumeTrayExitRequested();
/**
 * @brief 应用级「带回前台」（macOS Dock reopen 复原主窗用）。
 *
 * macOS：Cmd+H 隐藏态先 unhideWithoutActivation，再 activateIgnoringOtherApps
 * 抢焦点（GLFW 的 show/focus 不解除应用隐藏）。其他平台为空操作。
 */
void activateApp();

/**
 * @brief Dock 可见性（菜单栏常驻 app 的「工具态 ↔ 普通态」切换）。
 *
 * macOS：映射到 NSApplicationActivationPolicy——
 *   true  = .regular   → 显示 Dock 图标、Cmd+Tab 可切换
 *   false = .accessory → 隐藏 Dock 图标，只在菜单栏/托盘驻留
 * 托盘常驻型宿主（关窗 ≠ 退出）应在主窗显示时置 true、隐藏到托盘时置 false：
 * .accessory 态下 AppKit 不会激活本 app，弹出的窗口拿不到焦点。
 * 其他平台为空操作——Windows/Linux 没有等价概念（托盘 app 本就不占任务栏）。
 *
 * 切换有系统侧开销（Dock 图标增删动画），只该挂在「窗口显隐」这类低频跃迁上，
 * 不要逐帧刷。
 */
void setDockVisible(bool visible);

/** @brief 销毁系统托盘与菜单资源。 */
void shutdownTray();

/**
 * @brief 打开文件请求回调（Finder 双击 / 右键「打开方式」/ 拖到 Dock 图标）。
 *
 * 路径已做本地化处理（file URL -> POSIX 路径），在调用 pollOpenFiles() 的线程上回调。
 */
using OpenFileHandler = std::function<void(const std::string& path)>;

/**
 * @brief 安装原生「打开文件」事件处理器（macOS: kAEOpenDocuments Apple Event）。
 *
 * 幂等；必须在事件循环开始前从主线程调用，否则启动期的打开请求会被丢弃。
 * 非 macOS 平台为空操作。
 */
void installOpenFileHandler();

/**
 * @brief 注册唯一的打开文件回调（传空的 function 表示解绑）。
 */
void setOpenFileHandler(OpenFileHandler handler);

/**
 * @brief 排空待处理的打开文件请求并依次回调（主线程调用，见 app::initialize 与各 app main）。
 * @return 本次派发的路径数量。
 */
int pollOpenFiles();

/** @brief 提供 IME 候选框的窗口定位矩形，单位遵循窗口输入桥接接口。 */
void setImeCursorRect(window::Handle window, float x, float y, float width, float height);
/** @brief 唤醒窗口循环并标记需要绘制。 */
void requestFrame();
// 帧步调器在岗标志（bug#194 20fps 泵）：在岗期间 glfw 主循环空闲等待改限时，
// 保证泵线程的帧请求能在半个泵周期内被消费——glfwPostEmptyEvent 跨线程在
// macOS/Cocoa 上唤醒不了挂起的 glfwWaitEvents（GLFW 已知限制），不能依赖它。
void setFramePacerActive(bool active);
bool framePacerActive();
/** @brief 请求下一次 UI 重新组合，并唤醒窗口循环。 */
void requestUiUpdate();
/** @brief 取出并清除 UI 更新请求。 */
bool consumeUiUpdate();
/** @brief 取出并清除绘制请求。 */
bool consumeFrameRequest();

} // namespace core::platform
