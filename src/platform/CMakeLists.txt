add_library(devdesk_platform STATIC
    ../terminal_fullscreen_bridge.cpp
    ../git_open_bridge.cpp
    notification.h                      # 平台通知抽象（实现按平台选择）
    notification.cpp                    # facade：清洗/截断/去重/限速（平台无关，全平台编译）
    http_client.cpp
    http_server.cpp
    json.cpp
    llm_upstream.cpp                    # 上游协议唯一实现（URL/方言/鉴权/会话头/模型名标记）
    tool_kit.cpp                        # LLM 工具执行器五件套公共脚手架（need:380 批C）
    github_api.cpp                      # GitHub Contents API 客户端（libcurl，不依赖外部 git）
    utf8.cpp                            # UTF-8 良构校验/清洗（M2 审计 F1：跨模块纯函数）
    web_crypto.cpp                      # 网页终端加密原语（need:490 W1，OpenSSL；无平台分支）
    autostart.h                         # 开机自启动抽象：注入缝+纯逻辑在头（UAT6），实现按平台拆
    process_runner.h                    # 进程执行器抽象：注入缝+纯逻辑在头（UAT6），实现按平台拆
    process_host.h                      # 常驻子进程托管抽象：拉起/树杀/探活（memcpp S2），实现按平台拆
    wallpaper_capability.h              # 壁纸宿主能力抽象：实现按平台拆（Windows true / 其余 false）
    window_visibility.h                 # 主窗可见态抽象：接口平台无关，实现按平台拆（_win/_macos）
    reduced_motion.h                    # 系统减动效查询：接口平台无关，实现按平台拆（_win/_macos）
    file_open_common.cpp
    terminal_launch_common.cpp          # 跨平台纯函数（三支之外，无条件编译）
    git/git_libgit2.cpp                 # libgit2 RAII 作用域 + 错误码映射（need:8 批次一）
    git/git_repo.cpp                    # Repo：open/status/diff/isIgnored/blame，PIMPL 包 git_repository
)

# 平台适配实现按平台选择编译（接口隔离：头文件平台无关，实现 *_win/_macos/_posix，
# 业务代码零平台宏 —— 与 EUI-NEO 后端选择同一模式）
if(WIN32)
    target_sources(devdesk_platform PRIVATE
        exec_capture_win.cpp
        folder_picker_win.cpp           # IFileDialog COM 目录选择（FOS_PICKFOLDERS）
        credential_protection_win.cpp  # DPAPI 密文入库（不得降级明文）
        file_open_win.cpp
        system_theme_win.cpp
        file_watcher_win.cpp
        http_client_ca_win.cpp
        terminal_launch_win.cpp
        tray_icon_win.cpp              # 托盘图标走真 .ico（ExtractIconExW 不认 PNG）
        message_box_win.cpp             # 启动期阻塞对话框（损坏还原流程）
        single_instance_win.cpp        # 单实例互斥：命名 mutex + 事件监听线程
        notification_win.cpp           # 系统通知：EUI-NEO 托盘通知（Shell_NotifyIconW NIF_INFO）
        autostart_win.cpp              # 开机自启动：HKCU Run 注册表写/删/查（UAT6）
        process_runner_win.cpp          # 进程执行器：CreateProcess + 管道全捕获（UAT6）
        process_host_win.cpp            # 常驻子进程托管：CreateProcessW + taskkill 树杀（memcpp S2）
        wallpaper_capability_win.cpp    # 壁纸宿主能力：WorkerW/mpv 路线可用（true）
        window_visibility_win.cpp       # 主窗可见态：EnumWindows 捕获 HWND + IsIconic/IsWindowVisible
        reduced_motion_win.cpp          # 系统减动效：SPI_GETCLIENTAREAANIMATION
        prevent_sleep_win.cpp           # 防系统休眠：SetThreadExecutionState(ES_CONTINUOUS|ES_SYSTEM_REQUIRED)（need575）
        terminal/terminal_backend_win.cpp  # 终端会话后端（v1 缺口补挂：此前从未进任何 WIN32 目标，
                                           # need:127 Phase 1 本 TU 换 ConPTY 真实现）。
                                           # ⚠ 路径含 terminal/ 子目录（相对 src/platform）：
                                           # 写成裸文件名会让 CMake configure 找不到文件（Windows
                                           # job 红）且交叉编译守卫受编集合对不上磁盘（校验②红）
        file_association_win.cpp        # .md 文件关联：HKCU ProgId 登记写/查/清（F-06，注入缝见 file_association.h）
        open_settings_win.cpp           # 系统默认应用设置页一键直达：ms-settings:defaultapps（F-10 引导）
        file_trash_win.cpp              # 移入回收站：IFileOperation + 自建 STA 线程（need356，含 initguid.h）
    )
    # ConPTY 后端的 libvterm 转译层（目标定义在根 CMakeLists，platform 之前）
    target_link_libraries(devdesk_platform PRIVATE devdesk_terminal_vterm)
elseif(APPLE)
    target_sources(devdesk_platform PRIVATE
        exec_capture_posix.cpp
        folder_picker_macos.cpp         # osascript choose folder（免 ObjC 链接）
        credential_protection_posix.cpp  # macOS 与 Linux 同实现，共用 _posix
        file_open_macos.cpp
        system_theme_macos.cpp
        file_watcher_macos.cpp
        http_client_ca_posix.cpp
        terminal_launch_macos.cpp
        tray_icon_macos.cpp            # 托盘图标走 22×22 template 蒙版（不变）
        message_box_macos.cpp          # osascript display dialog（启动期阻塞对话框）
        single_instance_macos.cpp      # .app bundle 系统保证单实例，恒 true
        notification_macos.mm          # UNUserNotificationCenter（ARC，见下方编译选项）
        autostart_macos.cpp            # 开机自启动：LaunchAgents plist 写/删/查（UAT6）
        process_runner_macos.cpp        # 进程执行器：posix_spawn + 管道全捕获（UAT6）
        process_runner_common.cpp       # 排空+收尸 poll 主循环（macos/posix 共用，need:380 批C）
        process_host_posix.cpp          # 常驻子进程托管：fork/setsid + 组杀（memcpp S2）
        wallpaper_capability_macos.cpp  # 壁纸宿主能力：AVFoundation + 桌面层窗口，恒 true
        window_visibility_macos.cpp     # 主窗可见态：当前 GLFW 上下文窗口的 ICONIFIED/VISIBLE（无句柄 fail-open）
        reduced_motion_macos.cpp        # 系统减动效：NSWorkspace accessibilityDisplayShouldReduceMotion（objc C API）
        prevent_sleep_macos.cpp         # 防系统休眠 no-op：需求仅 Windows（need575），状态照记
        file_association_macos.mm      # .md 文件关联：LS/NSWorkspace 双路径（F-09，版本分支收敛单文件；ObjC++ 落点偏差见文件头）
        open_settings_macos.cpp         # 无按类型默认页直达：恒 false，UI 走文字指引（F-10）
        file_trash_macos.mm             # 移入废纸篓：NSFileManager trashItemAtURL:（need356，ARC）
    )
else()
    target_sources(devdesk_platform PRIVATE
        exec_capture_posix.cpp
        folder_picker_posix.cpp         # 无 GUI 环境 stub（NotImplemented）
        credential_protection_posix.cpp
        file_open_posix.cpp
        system_theme_posix.cpp
        file_watcher_stub.cpp
        http_client_ca_posix.cpp
        terminal_launch_posix.cpp
        tray_icon_posix.cpp            # 其它 POSIX 兜底：返回空串（用应用图标）
        message_box_posix.cpp          # 无原生阻塞对话框：诚实降级（LOG + Cancel）
        single_instance_posix.cpp      # 暂 no-op 恒 true
        notification_posix.cpp         # 无原生通知后端：诚实 NotImplemented
        autostart_posix.cpp            # 开机自启动兜底：恒不支持（UAT6）
        process_runner_posix.cpp        # 进程执行器：fork/exec + 管道全捕获（UAT6）
        process_runner_common.cpp       # 排空+收尸 poll 主循环（macos/posix 共用，need:380 批C）
        process_host_posix.cpp          # 常驻子进程托管：fork/setsid + 组杀（memcpp S2）
        wallpaper_capability_posix.cpp  # 壁纸宿主能力：无原生实现，恒 false
        # 主窗可见态：非 Win/macOS 桌面复用同一 GLFW 查询实现（只依赖 GLFW C
        # 查询 API；SDL2 后端经 EUI_WINDOW_BACKEND_SDL2 编译期走 fail-open true），
        # 保持 POSIX/UNIX 构建链路可链接。
        window_visibility_macos.cpp
        reduced_motion_macos.cpp        # POSIX 兜底：objc 缺失 → 恒 false（不减动效）
        prevent_sleep_macos.cpp         # POSIX 兜底：no-op（无 objc 依赖，macos 文件直接复用）
        open_settings_posix.cpp         # POSIX 兜底：恒不支持（F-10）
        file_trash_posix.cpp            # 移入废纸篓兜底：诚实 TrashUnavailable，不直删（need356）
    )
endif()

# 服务端 socket 绑定选项按平台选源（_win / _posix；语义见 http_server.cpp 的
# applyExclusiveServerSocketOptions 注释，共享 TU 零平台宏）
if(WIN32)
    target_sources(devdesk_platform PRIVATE http_server_sockopt_win.cpp)
else()
    target_sources(devdesk_platform PRIVATE http_server_sockopt_posix.cpp)
endif()

# 本机 IPv4 枚举按平台选源（need:490 W1；接口见 net_interfaces.h）
if(WIN32)
    target_sources(devdesk_platform PRIVATE net_interfaces_win.cpp)
else()
    target_sources(devdesk_platform PRIVATE net_interfaces_posix.cpp)
endif()

target_include_directories(devdesk_platform PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}
    # cpp-httplib header-only (P0a PoC)
    ${CMAKE_SOURCE_DIR}/3rd/cpp-httplib
)

# Windows 系统库只在 WIN32 链接：它们必须紧跟 CURL::libcurl 之后（GNU ld 左→右解析，
# 早位满足不了 libcurl.a 的 Winsock 符号），但 macOS/Linux 没有这些库，无条件链接即
# CI 链接期炸（ld: library 'ws2_32' not found）。用变量占位保序：WIN32 下展开五个库、
# 其他平台展开为空（CMake 丢弃空 list 项，不产生空 -l）
if(WIN32)
    # version：terminal_backend_win.cpp 的 conptyFileVersion（GetFileVersionInfoW/
    #   VerQueryValueW，debt246 redist 版本日志）；ole32：file_association_win.cpp
    #   的 COM 初始化/实例创建（objbase.h，F-06）；uuid：file_trash_win.cpp 的
    #   CLSID_FileOperation / IID_IFileOperationProgressSink 作 MinGW64 保底导出口
    #   （initguid.h 已在本 TU 定义，两者互为冗余，need356）
    # iphlpapi：net_interfaces_win.cpp 的 GetAdaptersAddresses（need:490 W1）
    # dwmapi：window_visibility_win.cpp 的 DwmGetWindowAttribute（DWMWA_CLOAKED，
    #   bug#228：被系统 cloak 的窗口判不可见）
    set(DEVDESK_WIN_SYSTEM_LIBS ws2_32 crypt32 shell32 advapi32 shlwapi version ole32 uuid iphlpapi dwmapi)
endif()

target_link_libraries(devdesk_platform
    PUBLIC
        devdesk_core
        CURL::libcurl
        # Windows 系统库紧跟 CURL::libcurl 之后：GNU ld 左→右解析，早位满足不了
        # libcurl.a 的 Winsock 符号——顺序即语义，别把变量占位挪走
        ${DEVDESK_WIN_SYSTEM_LIBS}
        Threads::Threads
        OpenSSL::SSL
        OpenSSL::Crypto
)

# 启用 cpp-httplib 的 OpenSSL 支持
target_compile_definitions(devdesk_platform PUBLIC
    CPPHTTPLIB_OPENSSL_SUPPORT
)

# cpp-httplib vendored 头在 OpenSSL 4.1 下调用已弃用 API（X509_check_host /
# X509_check_ip_asc / ASN1_STRING_length），Windows CI（MinGW + OpenSSL 4.1）
# 叠全仓 -Werror 即编译红（bug#493）。只对实际 include httplib.h / http_headers.h
# 的 TU 把该告警降级为非致命（仍打印、不静默）；macOS/Linux 是 OpenSSL 3.x 无此
# 告警故仅 WIN32。抑制面就是以下三个 TU，勿改回全局或整 target。
if(WIN32)
    set_source_files_properties(
        http_server.cpp github_api.cpp http_server_sockopt_win.cpp
        PROPERTIES COMPILE_OPTIONS "-Wno-error=deprecated-declarations")
endif()

# libgit2 vendored（target 定义在根 CMakeLists，platform 之前；need:8）。
# ⚠ target 名是 **libgit2package**（v1.9.7 src/libgit2/CMakeLists.txt 实读；OUTPUT_NAME=git2
# → libgit2.a）——写成 `git2` 会被当普通库名生成 `-lgit2`，ld cannot find（实测踩坑）。
# 必须 PUBLIC：静态库 PRIVATE 依赖经 $<LINK_ONLY> 传递时不展开 target 文件路径，消费方
# 链接行只拿裸名；PUBLIC 让消费方按 target 全路径解析（libgit2 自身系统库闭包随
# INTERFACE 一并传递）。泄漏面为零：该 target 的接口 include 只有 INSTALL_INTERFACE，
# git2.h 仍只在平台 .cpp 出现。
target_link_libraries(devdesk_platform PUBLIC libgit2package)
# GIT_STATIC：v1.9.7 之后 libgit2 改了导出宏判据——旧版以 `#if __GNUC__ >= 4` 优先，
# MinGW 走普通 extern；新版改成 `#if defined(_WIN32) && !defined(GIT_STATIC)` 优先，
# 于是 MinGW（也是 _WIN32）被当成 DLL 消费方，头里全变 __declspec(dllimport)，
# 而我们 BUILD_SHARED_LIBS=OFF 链的是静态库 → 整片 undefined reference to __imp_git_*。
# 本项目恒静态链，故恒定义 GIT_STATIC（PUBLIC：定义须跟着 target 传播，
# 否则任何间接 include git2.h 的 TU 会重新掉回 dllimport）。
target_compile_definitions(devdesk_platform PUBLIC GIT_STATIC)
# libgit2package 不外发构建期 include（只有 INSTALL_INTERFACE；实测编译行无该路径）——
# 显式补，出界即编译错
target_include_directories(devdesk_platform PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/libgit2/include)

# macOS CoreFoundation（APPLE 分支系统深浅检测读 NSGlobalDomain AppleInterfaceStyle，
# 以及 file_watcher_macos.cpp 的 CF 路径转换；只在 APPLE 分支链接）
# CoreServices：file_watcher_macos.cpp 的 FSEvents（FSEventStreamCreate 等）
# UniformTypeIdentifiers：file_association_macos.mm 的 UTType 类反查（12+ 路径）
if(APPLE)
    # UNUserNotificationCenter 在 UserNotifications.framework；REQUIRED 让 SDK 缺框架时
    # configure 期直接失败，而不是链接期才报未定义符号。
    find_library(USER_NOTIFICATIONS_FRAMEWORK UserNotifications REQUIRED)
    # UniformTypeIdentifiers：file_association_macos.mm 的 12+ UTI 反查走 UTType 类
    #（旧 UTTypeCreatePreferredIdentifierForTag 自 12.0 弃用，-Werror 下编译不过）。
    find_library(UNIFORM_TYPE_IDENTIFIERS_FRAMEWORK UniformTypeIdentifiers REQUIRED)
    target_link_libraries(devdesk_platform PUBLIC
        "-framework CoreFoundation"
        "-framework CoreServices"
        "-framework UniformTypeIdentifiers"
        ${USER_NOTIFICATIONS_FRAMEWORK}
        ${UNIFORM_TYPE_IDENTIFIERS_FRAMEWORK}
    )

    # notification_macos.mm / file_association_macos.mm / file_trash_macos.mm 单独开 ARC：
    # 只影响该源文件，不给整个 target 打开（其它 .cpp 不受影响；ObjC 内存管理在 ObjC 文件内自洽）。
    set_source_files_properties(notification_macos.mm file_association_macos.mm file_trash_macos.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
endif()

# CommandLineToArgvW / file_association_win.cpp SHChangeNotify）+ Advapi32（system_theme_win.cpp
#（file_association_win.cpp CoCreateInstance/CoTaskMemFree，QueryCurrentDefault 关联查询）。
# 统一经上方 WIN32 变量占位
# ${DEVDESK_WIN_SYSTEM_LIBS} 排在 CURL::libcurl 之后；早位声明会被 CMake 去重保首位
# ——别在别处再声明 Windows 系统库
# DevDesk 自己的警告等级（-Werror 只作用于 DevDesk target，不泄漏给第三方）
devdesk_apply_warnings(devdesk_platform)