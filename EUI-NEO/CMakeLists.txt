cmake_minimum_required(VERSION 3.14)
project(EUI-NEO VERSION 0.7.0)

# macOS 平台文件（*.mm / ObjC++）进编译链（M0：macos-three-features 设计 §3）：
# 仅 Apple 平台启用 ObjC++ 语言；Windows/Linux 分支不启用、不受影响
if(APPLE)
    enable_language(OBJCXX)
endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# -----------------------------------------------------------------------------
# Options
# -----------------------------------------------------------------------------

if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    set(EUI_NEO_TOP_LEVEL_DEFAULT ON)
else()
    set(EUI_NEO_TOP_LEVEL_DEFAULT OFF)
endif()
option(EUI_BUILD_SHARED "Build eui_neo as a shared library instead of a static library." OFF)
option(EUI_ENABLE_INSTALL "Install EUI-NEO library, headers, and CMake package files." ${EUI_NEO_TOP_LEVEL_DEFAULT})
option(EUI_INSTALL_DEMO_ASSETS "Include demo media and fonts in the installed SDK; review redistribution rights before shipping." ON)
option(EUI_ENABLE_TRAY "Enable the system tray backend. On Linux, configuration fails when neither glib/gio (SNI) nor GTK3 + libappindicator is available; turn this OFF to build without tray support." ON)

set(EUI_WINDOW_BACKEND "glfw")
set(EUI_RENDER_BACKEND "opengl")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED TRUE)
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED TRUE)

# windres uses a shell pipe for preprocessing by default. On Windows that can
# intermittently lose quoting when the MinGW toolchain path contains spaces.
if(MINGW AND CMAKE_RC_COMPILER MATCHES "windres(\\.exe)?$")
    if(NOT CMAKE_RC_FLAGS MATCHES "(^|[ \\t])--use-temp-file([ \\t]|$)")
        string(APPEND CMAKE_RC_FLAGS " --use-temp-file")
    endif()
endif()

set(EUI_MINGW_STATIC_LINK_OPTIONS -static)
if(MINGW AND NOT EUI_BUILD_SHARED)
    include(CheckCXXSourceCompiles)
    set(EUI_MINGW_STATIC_LINK_PROBE [=[
        #include <cstdio>
        #include <thread>
        int main() {
            char buffer[8]{};
            std::snprintf(buffer, sizeof(buffer), "%s", "ok");
            std::thread worker([] {});
            worker.join();
            return buffer[0] == 'o' ? 0 : 1;
        }
    ]=])
    set(EUI_SAVED_REQUIRED_LINK_OPTIONS "${CMAKE_REQUIRED_LINK_OPTIONS}")
    set(EUI_SAVED_REQUIRED_QUIET "${CMAKE_REQUIRED_QUIET}")
    set(CMAKE_REQUIRED_QUIET TRUE)
    set(CMAKE_REQUIRED_LINK_OPTIONS -static)
    check_cxx_source_compiles("${EUI_MINGW_STATIC_LINK_PROBE}"
        EUI_MINGW_DEFAULT_STATIC_RUNTIME_LINKS)
    if(NOT EUI_MINGW_DEFAULT_STATIC_RUNTIME_LINKS)
        set(CMAKE_REQUIRED_LINK_OPTIONS -static -mcrtdll=ucrt)
        check_cxx_source_compiles("${EUI_MINGW_STATIC_LINK_PROBE}"
            EUI_MINGW_UCRT_STATIC_RUNTIME_LINKS)
        if(EUI_MINGW_UCRT_STATIC_RUNTIME_LINKS)
            list(APPEND EUI_MINGW_STATIC_LINK_OPTIONS -mcrtdll=ucrt)
            message(STATUS "MinGW static runtime requires UCRT link compatibility")
        else()
            message(FATAL_ERROR
                "The selected MinGW toolchain cannot link its static runtime. "
                "Both the default CRT and UCRT compatibility mode failed.")
        endif()
    endif()
    set(CMAKE_REQUIRED_LINK_OPTIONS "${EUI_SAVED_REQUIRED_LINK_OPTIONS}")
    set(CMAKE_REQUIRED_QUIET "${EUI_SAVED_REQUIRED_QUIET}")
endif()

if(MINGW AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 12)
    message(FATAL_ERROR
        "EUI-NEO requires MinGW-w64 GCC 12 or newer; "
        "detected GCC ${CMAKE_CXX_COMPILER_VERSION}. "
        "Use a current MinGW-w64 distribution instead of legacy TDM-GCC.")
endif()

if(APPLE)
    enable_language(OBJC)
    set_source_files_properties(core/platform/native_bridge.c PROPERTIES LANGUAGE OBJC)
    set_source_files_properties(core/platform/tray_bridge.c PROPERTIES LANGUAGE OBJC)
    set_source_files_properties(core/platform/ime_bridge.c PROPERTIES LANGUAGE OBJC)
    set_source_files_properties(core/platform/gesture_bridge.c PROPERTIES LANGUAGE OBJC)
    set_source_files_properties(core/platform/open_file_bridge.c PROPERTIES LANGUAGE OBJC)
endif()

function(eui_apply_compile_options target_name)
    # Size-first codegen (-Os / /O1) is this project's own default. Consumer
    # applications pass NO_SIZE_OPT so the app keeps the optimization level its
    # CMAKE_BUILD_TYPE selects: DevDesk needs -O2/-O3, and -Os also trips a GCC
    # 16.2 constexpr std::string C4-mangling link error against MSYS2 libstdc++.
    set(_eui_size_opt TRUE)
    if("NO_SIZE_OPT" IN_LIST ARGN)
        set(_eui_size_opt FALSE)
    endif()
    # Exception/RTTI policy: the framework compiles without exceptions or RTTI
    # and its own targets keep that. But this policy is also applied to the
    # *consumer* app target (via eui_neo_configure_app), and a consumer's own
    # sources may legitimately need host-language exceptions and RTTI —
    # catching std::system_error from <filesystem>/<thread>, or dynamic_cast.
    # Consumers pass KEEP_EXCEPTIONS_RTTI to opt out; EUI's own targets are
    # unaffected either way.
    set(_eui_no_exc_rtti TRUE)
    if("KEEP_EXCEPTIONS_RTTI" IN_LIST ARGN)
        set(_eui_no_exc_rtti FALSE)
    endif()
    if(MSVC)
        target_compile_options(${target_name} PRIVATE
            /utf-8
            /wd4530
            $<$<AND:$<NOT:$<CONFIG:Debug>>,$<BOOL:${_eui_size_opt}>>:/O1>
            $<$<NOT:$<CONFIG:Debug>>:/GS->
            $<$<NOT:$<CONFIG:Debug>>:/sdl->
            $<$<NOT:$<CONFIG:Debug>>:/wd4819>
        )
    elseif(APPLE)
        target_compile_options(${target_name} PRIVATE
            $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<NOT:$<CONFIG:Debug>>,$<BOOL:${_eui_size_opt}>>:-Os>
            $<$<AND:$<BOOL:${_eui_no_exc_rtti}>,$<COMPILE_LANGUAGE:CXX>,$<NOT:$<CONFIG:Debug>>,$<NOT:$<STREQUAL:${target_name},vcd_viewer>>,$<NOT:$<STREQUAL:${target_name},gpu_image_probe>>>:-fno-exceptions>
            $<$<AND:$<BOOL:${_eui_no_exc_rtti}>,$<COMPILE_LANGUAGE:CXX>,$<NOT:$<CONFIG:Debug>>>:-fno-rtti>
        )
    else()
        target_compile_options(${target_name} PRIVATE
            $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<NOT:$<CONFIG:Debug>>,$<BOOL:${_eui_size_opt}>>:-Os>
            $<$<AND:$<BOOL:${_eui_no_exc_rtti}>,$<COMPILE_LANGUAGE:CXX>,$<NOT:$<CONFIG:Debug>>,$<NOT:$<STREQUAL:${target_name},vcd_viewer>>,$<NOT:$<STREQUAL:${target_name},gpu_image_probe>>>:-fno-exceptions>
            $<$<AND:$<BOOL:${_eui_no_exc_rtti}>,$<COMPILE_LANGUAGE:CXX>,$<NOT:$<CONFIG:Debug>>>:-fno-rtti>
        )
    endif()
endfunction()

function(eui_apply_app_link_options target_name)
    get_property(_eui_build_shared GLOBAL PROPERTY EUI_NEO_BUILD_SHARED)
    get_property(_eui_mingw_static_link_options GLOBAL PROPERTY EUI_NEO_MINGW_STATIC_LINK_OPTIONS)
    if(MSVC)
        set_target_properties(${target_name} PROPERTIES VS_GLOBAL_VcpkgXUseBuiltInApplocalDeps true)
        target_link_options(${target_name} PRIVATE
            $<$<NOT:$<CONFIG:Debug>>:/OPT:REF>
            $<$<NOT:$<CONFIG:Debug>>:/OPT:ICF>
            $<$<NOT:$<CONFIG:Debug>>:/INCREMENTAL:NO>
            /ENTRY:mainCRTStartup
            /SUBSYSTEM:WINDOWS
        )
    elseif(MINGW)
        target_link_options(${target_name} PRIVATE
            $<$<NOT:$<CONFIG:Debug>>:-Wl,--gc-sections>
            $<$<NOT:$<CONFIG:Debug>>:-s>
            -mwindows
        )
        if(NOT _eui_build_shared)
            target_link_options(${target_name} PRIVATE ${_eui_mingw_static_link_options})
        endif()
    elseif(APPLE)
        target_link_options(${target_name} PRIVATE $<$<NOT:$<CONFIG:Debug>>:-Wl,-dead_strip>)
    else()
        target_link_options(${target_name} PRIVATE
            $<$<NOT:$<CONFIG:Debug>>:-Wl,--gc-sections>
            $<$<NOT:$<CONFIG:Debug>>:-s>
        )
    endif()
endfunction()

# -----------------------------------------------------------------------------
# Dependencies and backend selection
# -----------------------------------------------------------------------------

set(EUI_RESOLVED_RENDER_BACKEND "opengl")
message(STATUS "EUI render backend: opengl")

set(EUI_NEO_LIBRARY_TYPE STATIC)
if(EUI_BUILD_SHARED)
    set(EUI_NEO_LIBRARY_TYPE SHARED)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/3rd/dependencies.cmake")

find_package(Python3 COMPONENTS Interpreter QUIET)

# -----------------------------------------------------------------------------
# Core library sources
# -----------------------------------------------------------------------------

set(CORE_SOURCES
    core/platform/async.cpp
    core/platform/json.cpp
    core/platform/network.cpp
    core/platform/native_bridge.c
    core/platform/performance_stats.cpp
    core/platform/platform.cpp
    core/render/image.cpp
    core/render/image_stream.cpp
    core/render/image_facade.cpp
    core/render/image_source.cpp
    core/render/primitive.cpp
    core/render/render_backend.cpp
    core/render/shadertoy.cpp
    core/render/shadertoy_json.cpp
    core/render/shadertoy_primitive.cpp
    core/render/stb_image_impl.cpp
    core/render/text.cpp
    core/render/text_shaping.cpp
    core/render/text_measure.cpp
    core/render/text_layout.cpp
    core/platform/tray_bridge.c
    core/platform/open_file_bridge.c
    core/window/window_backend.cpp
    core/window/window_input_backend.cpp
)


list(APPEND CORE_SOURCES
    core/render/opengl/opengl_backend.cpp
    core/render/opengl/opengl_image.cpp
    core/render/opengl/opengl_primitives.cpp
    core/render/opengl/opengl_shadertoy.cpp
    core/render/opengl/opengl_text.cpp
)

if(EUI_WINDOW_BACKEND STREQUAL "glfw")
    list(APPEND CORE_SOURCES
        core/platform/gesture_bridge.c
        core/platform/ime_bridge.c
    )
endif()

# 标题栏外观（Phase A：深浅主题联动）+ 窗口磨砂（Phase C/E）。
# Windows 走 DWM；macOS 走 NSVisualEffectView（macos-three-features 设计 §5.2，
# Tahoe 风险门：失败返回 false 由上层降级链收口）；其余平台走 stub
if(WIN32)
    list(APPEND CORE_SOURCES core/platform/window_effect_win.cpp)
elseif(APPLE)
    list(APPEND CORE_SOURCES core/platform/window_effect_macos.mm)
else()
    list(APPEND CORE_SOURCES core/platform/window_effect_stub.cpp)
endif()

# 窗口样式属性（桌宠设计 §2.6 G5：任务栏隐藏等）。Windows 走 WS_EX_TOOLWINDOW；
# macOS 走 NSWindowCollectionBehavior（macos-three-features 设计 §6.1）；其余走 stub
if(WIN32)
    list(APPEND CORE_SOURCES core/platform/window_style_win.cpp)
elseif(APPLE)
    list(APPEND CORE_SOURCES core/platform/window_style_macos.mm)
else()
    list(APPEND CORE_SOURCES core/platform/window_style_stub.cpp)
endif()

# 原生右键菜单（小尺寸覆盖窗自绘菜单被窗口 bounds 裁剪——桌宠右键菜单）。
# Windows 走 TrackPopupMenu；macOS 走 NSMenu popUp（macos-three-features 设计
# §6.2）；其余平台走 stub（nullopt，调用方回退自绘）
if(WIN32)
    list(APPEND CORE_SOURCES core/platform/context_menu_win.cpp)
elseif(APPLE)
    list(APPEND CORE_SOURCES core/platform/context_menu_macos.mm)
else()
    list(APPEND CORE_SOURCES core/platform/context_menu_stub.cpp)
endif()

# 系统电源事件（睡眠/唤醒通知宿主——DevDesk 桌宠 M2「Sleep 零渲染」）。
# Windows 走 WM_POWERBROADCAST WndProc 子类链；macOS 走 NSWorkspace 通知
#（macos-three-features 设计 §6.3）；其余平台走 stub（回调永不触发，宿主安全降级）
if(WIN32)
    list(APPEND CORE_SOURCES core/platform/power_events_win.cpp)
elseif(APPLE)
    list(APPEND CORE_SOURCES core/platform/power_events_macos.mm)
else()
    list(APPEND CORE_SOURCES core/platform/power_events_stub.cpp)
endif()

# 全局热键（DevDesk need#556 全局快捷键系统）：Windows 走 RegisterHotKey +
# 专用泵线程；macOS 走 addGlobalMonitor/RegisterEventHotKey（批 4 落地，
# 先以 stub 编译保两仓 CI 绿）；其余平台走 stub（注册恒 false，宿主按占用降级）
if(WIN32)
    list(APPEND CORE_SOURCES core/hotkey/global_hotkey_win.cpp)
elseif(APPLE)
    list(APPEND CORE_SOURCES core/hotkey/global_hotkey_stub.cpp)  # 批 4 换 _macos.mm
else()
    list(APPEND CORE_SOURCES core/hotkey/global_hotkey_stub.cpp)
endif()

# -----------------------------------------------------------------------------
# Core library target
# -----------------------------------------------------------------------------

add_library(eui_neo ${EUI_NEO_LIBRARY_TYPE} ${CORE_SOURCES})
add_library(eui::neo ALIAS eui_neo)
set_target_properties(eui_neo PROPERTIES EXPORT_NAME neo)
if(EUI_BUILD_SHARED AND WIN32)
    set_target_properties(eui_neo PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
endif()
target_include_directories(eui_neo
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${TRAY_INCLUDE_DIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/eui-neo>
)
target_include_directories(eui_neo PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/3rd/yyjson-0.12.0/src")
if(UNIX AND NOT APPLE)
    target_link_libraries(eui_neo PUBLIC ${CMAKE_DL_LIBS} m)
elseif(APPLE)
    target_link_libraries(eui_neo PUBLIC
        "-framework CoreAudio"
        "-framework AudioToolbox"
        "-framework CoreFoundation"
        # macOS 原生窗口/系统能力（M2/M3 的 NSWindow 操作、原生菜单等）
        "-framework Cocoa")
endif()
target_link_libraries(eui_neo PUBLIC Threads::Threads)
target_compile_features(eui_neo PUBLIC cxx_std_17)
# YYJSON_DISABLE_WRITER was dropped here (and on eui_yyjson below): consumers
# that include <yyjson.h> and link eui::neo need yyjson_mut_* to exist.
# Keep application-facing debug defaults tied to CMake's configuration rather
# than compiler-specific NDEBUG flags.  FetchContent consumers inherit this
# definition through eui::neo when their target links the framework.
target_compile_definitions(eui_neo INTERFACE
    $<$<CONFIG:Debug>:EUI_DEBUG_BUILD=1>)
eui_apply_compile_options(eui_neo)

include("${CMAKE_CURRENT_SOURCE_DIR}/scripts/EuiShaderToy.cmake")

set(EUI_YYJSON_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/3rd/yyjson-0.12.0/src/yyjson.c")
if(EUI_BUILD_SHARED)
    add_library(eui_yyjson STATIC "${EUI_YYJSON_SOURCE}")
    target_include_directories(eui_yyjson PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/3rd/yyjson-0.12.0/src")
    set_target_properties(eui_yyjson PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        C_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )
    eui_silence_third_party_warnings(eui_yyjson)
    target_link_libraries(eui_neo PRIVATE eui_yyjson)
else()
    target_sources(eui_neo PRIVATE "${EUI_YYJSON_SOURCE}")
endif()

target_compile_definitions(eui_neo PUBLIC EUI_RENDER_BACKEND_OPENGL=1)
target_link_libraries(eui_neo PUBLIC glad OpenGL::GL)

target_link_libraries(eui_neo PUBLIC glfw)
if(WIN32)
    target_link_libraries(eui_neo PUBLIC comctl32)
endif()
set(EUI_APP_MAIN_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/core/app/glfw_app_main.cpp")

# App helpers can be called by a parent project after add_subdirectory(). Keep
# the generated entry source in a global property because normal CMake
# variables from this directory are not visible in the parent's call scope.
set_property(GLOBAL PROPERTY EUI_NEO_APP_MAIN_SOURCE "${EUI_APP_MAIN_SOURCE}")

target_link_libraries(eui_neo PUBLIC Freetype::Freetype)

# -----------------------------------------------------------------------------
# Platform capabilities
# -----------------------------------------------------------------------------

if(WIN32)
    target_compile_definitions(eui_neo PUBLIC EUI_TRAY_WINAPI=1 NOMINMAX)
    target_link_libraries(eui_neo PUBLIC winmm urlmon shell32 user32 imm32 pdh dwmapi ole32 comdlg32 uuid)
    # need:266：字体族按名解析查 HKLM Fonts 注册表（RegOpenKeyExW/RegEnumValueW）。
    target_link_libraries(eui_neo PUBLIC advapi32)
elseif(APPLE)
    target_compile_definitions(eui_neo PUBLIC EUI_TRAY_APPKIT=1)
    target_link_libraries(eui_neo PUBLIC "-framework Cocoa" objc)
elseif(UNIX AND EUI_ENABLE_TRAY AND EUI_GIO_FOUND)
    # StatusNotifierItem 通过 GDBus 实现 SNI 和 DBusMenu，仅依赖 glib/gio。
    target_compile_definitions(eui_neo PUBLIC EUI_TRAY_SNI=1)
    target_include_directories(eui_neo PUBLIC ${EUI_GIO_INCLUDE_DIRS})
    target_compile_options(eui_neo PRIVATE ${EUI_GIO_CFLAGS_OTHER})
    target_link_directories(eui_neo PUBLIC ${EUI_GIO_LIBRARY_DIRS})
    target_link_libraries(eui_neo PUBLIC ${EUI_GIO_LIBRARIES})
elseif(UNIX AND EUI_ENABLE_TRAY AND EUI_APPINDICATOR_FOUND AND EUI_GTK3_FOUND)
    # 未找到 glib/gio 时，使用可用的 GTK3 和 libappindicator 后端。
    target_compile_definitions(eui_neo PUBLIC EUI_TRAY_APPINDICATOR=1)
    target_include_directories(eui_neo PUBLIC ${EUI_APPINDICATOR_INCLUDE_DIRS} ${EUI_GTK3_INCLUDE_DIRS})
    target_compile_options(eui_neo PRIVATE ${EUI_APPINDICATOR_CFLAGS_OTHER} ${EUI_GTK3_CFLAGS_OTHER})
    target_link_directories(eui_neo PUBLIC ${EUI_APPINDICATOR_LIBRARY_DIRS} ${EUI_GTK3_LIBRARY_DIRS})
    target_link_libraries(eui_neo PUBLIC ${EUI_APPINDICATOR_LIBRARIES} ${EUI_GTK3_LIBRARIES})
endif()

if(TARGET CURL::libcurl)
    target_link_libraries(eui_neo PUBLIC CURL::libcurl)
    target_compile_definitions(eui_neo PUBLIC EUI_HAS_CURL=1)
endif()

if(TARGET md4c::md4c)
    target_link_libraries(eui_neo PUBLIC md4c::md4c)
    target_compile_definitions(eui_neo PUBLIC EUI_HAS_MD4C=1)
endif()


# -----------------------------------------------------------------------------
# App target helpers
# -----------------------------------------------------------------------------

set(EUI_APP_ASSETS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/assets")
set(EUI_APP_RUNTIME_DIR "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_CFG_INTDIR}")
set(EUI_SHADERTOY_RUNTIME_ASSET_DIR "assets/shaders/shadertoy")

set(APP_ICON_RESOURCE)
if(WIN32)
    set(APP_ICON_ICO "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon.ico")
    set(APP_ICON_RC "${CMAKE_CURRENT_BINARY_DIR}/eui_app_icon.rc")
    file(TO_NATIVE_PATH "${APP_ICON_ICO}" APP_ICON_ICO_NATIVE)
    string(REPLACE "\\" "\\\\" APP_ICON_ICO_ESCAPED "${APP_ICON_ICO_NATIVE}")
    file(WRITE "${APP_ICON_RC}" "IDI_APP_ICON ICON \"${APP_ICON_ICO_ESCAPED}\"\n")
    set(APP_ICON_RESOURCE "${APP_ICON_RC}")
endif()
set_property(GLOBAL PROPERTY EUI_NEO_APP_ICON_RESOURCE "${APP_ICON_RESOURCE}")

set(EUI_SHARED_ASSET_TARGET)
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR AND EXISTS "${EUI_APP_ASSETS_DIR}")
    add_custom_target(eui_neo_runtime_assets
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "${EUI_APP_RUNTIME_DIR}/assets"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${EUI_APP_ASSETS_DIR}"
            "${EUI_APP_RUNTIME_DIR}/assets"
        VERBATIM
    )
    set(EUI_SHARED_ASSET_TARGET eui_neo_runtime_assets)
endif()
set_property(GLOBAL PROPERTY EUI_NEO_APP_ASSETS_DIR "${EUI_APP_ASSETS_DIR}")
set_property(GLOBAL PROPERTY EUI_NEO_SHARED_ASSET_TARGET "${EUI_SHARED_ASSET_TARGET}")
set_property(GLOBAL PROPERTY EUI_NEO_BUILD_SHARED "${EUI_BUILD_SHARED}")
set_property(GLOBAL PROPERTY EUI_NEO_WINDOW_BACKEND "${EUI_WINDOW_BACKEND}")
set_property(GLOBAL PROPERTY EUI_NEO_MINGW_STATIC_LINK_OPTIONS "${EUI_MINGW_STATIC_LINK_OPTIONS}")

function(eui_neo_copy_assets target_name)
    get_property(_eui_shared_asset_target GLOBAL PROPERTY EUI_NEO_SHARED_ASSET_TARGET)
    get_property(_eui_app_assets_dir GLOBAL PROPERTY EUI_NEO_APP_ASSETS_DIR)
    if(_eui_shared_asset_target)
        add_dependencies(${target_name} ${_eui_shared_asset_target})
    elseif(EXISTS "${_eui_app_assets_dir}")
        add_custom_command(TARGET ${target_name} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:${target_name}>/assets"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${_eui_app_assets_dir}"
                "$<TARGET_FILE_DIR:${target_name}>/assets"
            VERBATIM
        )
    endif()
endfunction()

function(eui_neo_copy_runtime_dependencies target_name)
    get_property(_eui_build_shared GLOBAL PROPERTY EUI_NEO_BUILD_SHARED)
    get_property(_eui_window_backend GLOBAL PROPERTY EUI_NEO_WINDOW_BACKEND)
    if(_eui_build_shared AND _eui_window_backend STREQUAL "glfw")
        add_custom_command(TARGET ${target_name} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:glfw>
                $<TARGET_FILE_DIR:${target_name}>
        )
    endif()
endfunction()

function(eui_neo_copy_app_assets target_name asset_dir)
    if(EXISTS "${asset_dir}")
        add_custom_command(TARGET ${target_name} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:${target_name}>/assets
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${asset_dir}" $<TARGET_FILE_DIR:${target_name}>/assets
        )
    endif()
endfunction()

function(eui_neo_configure_app target_name)
    get_property(_eui_app_main_source GLOBAL PROPERTY EUI_NEO_APP_MAIN_SOURCE)
    get_property(_eui_app_icon_resource GLOBAL PROPERTY EUI_NEO_APP_ICON_RESOURCE)
    if(NOT _eui_app_main_source)
        message(FATAL_ERROR
            "EUI app entry source is unavailable. Ensure EUI-NEO is configured "
            "before calling eui_neo_configure_app().")
    endif()
    target_sources(${target_name} PRIVATE "${_eui_app_main_source}" ${_eui_app_icon_resource})
    target_link_libraries(${target_name} PRIVATE eui::neo)
    # NO_SIZE_OPT is this entry point's own default: consumer apps keep their
    # CMAKE_BUILD_TYPE optimization level. ARGN is forwarded so consumers can
    # also pass KEEP_EXCEPTIONS_RTTI when their sources need exceptions/RTTI.
    eui_apply_compile_options(${target_name} NO_SIZE_OPT ${ARGN})
    eui_apply_app_link_options(${target_name})
    eui_neo_copy_assets(${target_name})
    eui_neo_copy_runtime_dependencies(${target_name})
endfunction()

# 仓库示例统一输出到框架构建目录，发布清单只登记实际启用的应用。
function(eui_neo_configure_bundled_app target_name)
    eui_neo_configure_app(${target_name})
    get_target_property(framework_binary_dir eui_neo BINARY_DIR)
    set_target_properties(${target_name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${framework_binary_dir}")
    set_property(GLOBAL APPEND PROPERTY EUI_NEO_RUNTIME_APPS "${target_name}")
endfunction()

function(eui_neo_configure_named_app target_name)
    eui_neo_configure_bundled_app(${target_name})
    if(target_name STREQUAL "shadertoy")
        set(shadertoy_demo_spirv
            "${EUI_APP_RUNTIME_DIR}/${EUI_SHADERTOY_RUNTIME_ASSET_DIR}/demo.frag.spv")
        set(shadertoy_demo_source
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders/shadertoy/demo.frag")
        set(shadertoy_presets_dir
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders/shadertoy")
        target_compile_definitions(${target_name} PRIVATE
            EUI_SHADERTOY_DEMO_SOURCE="${EUI_SHADERTOY_RUNTIME_ASSET_DIR}/demo.frag"
            EUI_SHADERTOY_DEMO_SPIRV="${EUI_SHADERTOY_RUNTIME_ASSET_DIR}/demo.frag.spv"
            EUI_SHADERTOY_PRESETS_DIR="${EUI_SHADERTOY_RUNTIME_ASSET_DIR}")
        if(EUI_RESOLVED_RENDER_BACKEND STREQUAL "vulkan")
            eui_compile_shadertoy(${target_name}
                SOURCE "${shadertoy_demo_source}"
                OUTPUT "${shadertoy_demo_spirv}")
            if(EXISTS "${shadertoy_presets_dir}")
                file(GLOB preset_configs CONFIGURE_DEPENDS
                     "${shadertoy_presets_dir}/*/config.json")
                foreach(preset_config IN LISTS preset_configs)
                    eui_compile_shadertoy_config(${target_name}
                        CONFIG "${preset_config}"
                        ASSET_ROOT "${shadertoy_presets_dir}"
                        OUTPUT_ROOT "${EUI_APP_RUNTIME_DIR}/${EUI_SHADERTOY_RUNTIME_ASSET_DIR}")
                endforeach()
            endif()
        endif()
    elseif(target_name STREQUAL "gallery")
        set(gallery_shadertoy_spirv
            "${EUI_APP_RUNTIME_DIR}/${EUI_SHADERTOY_RUNTIME_ASSET_DIR}/gallery_demo.frag.spv")
        target_compile_definitions(${target_name} PRIVATE
            EUI_GALLERY_SHADERTOY_SOURCE="${EUI_SHADERTOY_RUNTIME_ASSET_DIR}/demo.frag"
            EUI_GALLERY_SHADERTOY_NOISE="${EUI_SHADERTOY_RUNTIME_ASSET_DIR}/blackhole/color_noise.png"
            EUI_GALLERY_SHADERTOY_SPIRV="${EUI_SHADERTOY_RUNTIME_ASSET_DIR}/gallery_demo.frag.spv")
        if(EUI_RESOLVED_RENDER_BACKEND STREQUAL "vulkan")
            eui_compile_shadertoy(${target_name}
                SOURCE "assets/shaders/shadertoy/demo.frag"
                OUTPUT "${gallery_shadertoy_spirv}")
        endif()
    elseif(target_name STREQUAL "vcd_viewer")
        target_link_libraries(${target_name} PRIVATE ZLIB::ZLIB)
    endif()

endfunction()

# 模块在发现阶段登记脚本，在 app/test helpers 就绪后注册自己的示例与测试。
get_property(EUI_NEO_MODULE_BUILD_SCRIPTS GLOBAL PROPERTY EUI_NEO_MODULE_BUILD_SCRIPTS)
foreach(module_build_script IN LISTS EUI_NEO_MODULE_BUILD_SCRIPTS)
    include("${module_build_script}")
endforeach()

get_property(EUI_NEO_RUNTIME_APPS GLOBAL PROPERTY EUI_NEO_RUNTIME_APPS)
list(REMOVE_DUPLICATES EUI_NEO_RUNTIME_APPS)
list(SORT EUI_NEO_RUNTIME_APPS)
string(REPLACE ";" "\n" EUI_NEO_RUNTIME_APP_MANIFEST "${EUI_NEO_RUNTIME_APPS}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/eui-runtime-apps.txt" "${EUI_NEO_RUNTIME_APP_MANIFEST}\n")

# -----------------------------------------------------------------------------
# Install and CMake package export
# -----------------------------------------------------------------------------

if(EUI_ENABLE_INSTALL)
    set(EUI_NEO_INSTALL_CMAKEDIR "${CMAKE_INSTALL_LIBDIR}/cmake/EuiNeo" CACHE STRING "Install path for EUI-NEO CMake package files")

    install(TARGETS eui_neo
        EXPORT EuiNeoTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )
    install(FILES "${EUI_APP_MAIN_SOURCE}"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/eui-neo/app"
        RENAME app_main.cpp
    )
    if(EUI_INSTALL_DEMO_ASSETS)
        install(DIRECTORY assets/
            DESTINATION "${CMAKE_INSTALL_DATADIR}/eui-neo/assets")
    endif()
    if(TARGET eui_shadertoy_wrap)
        install(TARGETS eui_shadertoy_wrap
            EXPORT EuiNeoTargets
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
        install(FILES scripts/EuiShaderToy.cmake scripts/generate_shadertoy_spirv.py
            DESTINATION ${EUI_NEO_INSTALL_CMAKEDIR})
    endif()
    set(EUI_NEO_INSTALL_DEP_TARGETS freetype png_static eui_zlib eui_md4c SDL2-static)
    if(EUI_OWNS_GLAD_TARGET)
        list(APPEND EUI_NEO_INSTALL_DEP_TARGETS glad)
    endif()
    if(EUI_OWNS_GLFW_TARGET)
        list(APPEND EUI_NEO_INSTALL_DEP_TARGETS glfw)
    endif()
    foreach(optional_target ${EUI_NEO_INSTALL_DEP_TARGETS})
        if(TARGET ${optional_target})
            install(TARGETS ${optional_target}
                EXPORT EuiNeoTargets
                ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
                LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
                RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
            )
        endif()
    endforeach()

    install(DIRECTORY include/
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
        FILES_MATCHING PATTERN "*.h"
        PATTERN "detail" EXCLUDE
    )
    install(FILES
        include/eui/detail/dsl_app_impl.h
        include/eui/detail/window_size.h
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/eui/detail
    )
    set(EUI_NEO_INSTALL_HEADER_DIRS components core)
    # 自行安装公开头文件的模块从通用目录扫描中排除，避免实现头或测试头泄漏。
    get_property(EUI_NEO_MODULE_OWN_HEADER_DIRS GLOBAL PROPERTY EUI_NEO_MODULE_OWN_HEADER_DIRS)
    set(EUI_NEO_MODULE_HEADER_EXCLUSIONS)
    foreach(module_header_dir IN LISTS EUI_NEO_MODULE_OWN_HEADER_DIRS)
        list(APPEND EUI_NEO_MODULE_HEADER_EXCLUSIONS PATTERN "modules/${module_header_dir}" EXCLUDE)
    endforeach()
    install(DIRECTORY ${EUI_NEO_INSTALL_HEADER_DIRS}
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/eui-neo
        FILES_MATCHING PATTERN "*.h"
        ${EUI_NEO_MODULE_HEADER_EXCLUSIONS}
    )
    if(EUI_OWNS_GLFW_TARGET AND TARGET glfw)
        install(DIRECTORY "${EUI_GLFW_DIR}/include/GLFW"
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
            FILES_MATCHING PATTERN "*.h"
        )
    endif()
    if(TARGET freetype)
        install(DIRECTORY "${EUI_FREETYPE_DIR}/include/"
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/freetype2
            FILES_MATCHING PATTERN "*.h"
        )
    endif()
    if(TARGET png_static)
        install(FILES
            "${EUI_LIBPNG_DIR}/png.h"
            "${EUI_LIBPNG_DIR}/pngconf.h"
            "${CMAKE_CURRENT_BINARY_DIR}/_deps/libpng-bundled-build/pnglibconf.h"
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/libpng16
        )
    endif()
    install(FILES
        3rd/stb_image.h
        3rd/nanosvg.h
        3rd/nanosvgrast.h
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/eui-neo/3rd
    )
    install(FILES "${TRAY_INCLUDE_DIR}/tray.h"
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/eui-neo/3rd/tray
    )
    if(EUI_OWNS_GLAD_TARGET AND TARGET glad)
        install(DIRECTORY "${glad_SOURCE_DIR}/include/"
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/eui-neo/3rd/glad/include
            FILES_MATCHING PATTERN "*.h"
        )
    endif()
    install(FILES
        "${EUI_ZLIB_DIR}/zconf.h"
        "${EUI_ZLIB_DIR}/zlib.h"
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/eui-neo/3rd/zlib
    )
    if(TARGET eui_md4c)
        install(FILES "${EUI_MD4C_DIR}/src/md4c.h"
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/eui-neo/3rd/md4c/src
        )
    endif()

    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/EuiNeoConfigVersion.cmake"
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMajorVersion
    )
    set(EUI_NEO_CONFIG_TEMPLATE "${CMAKE_CURRENT_BINARY_DIR}/EuiNeoConfig.cmake.in")
    string(JOIN " " EUI_MINGW_STATIC_LINK_OPTIONS_CONFIG
        ${EUI_MINGW_STATIC_LINK_OPTIONS})
    file(WRITE "${EUI_NEO_CONFIG_TEMPLATE}" [=[
@PACKAGE_INIT@

include(CMakeFindDependencyMacro)

set(EUI_NEO_WINDOW_BACKEND "@EUI_WINDOW_BACKEND@")
set(EUI_NEO_RENDER_BACKEND "@EUI_RESOLVED_RENDER_BACKEND@")
set(EUI_NEO_BUILD_SHARED @EUI_BUILD_SHARED@)
set(EUI_NEO_DEPS_MODE "@EUI_DEPS_MODE@")
set(EUI_NEO_ENABLE_MARKDOWN @EUI_ENABLE_MARKDOWN@)
set(EUI_APP_MAIN_SOURCE "${PACKAGE_PREFIX_DIR}/@CMAKE_INSTALL_DATADIR@/eui-neo/app/app_main.cpp")
set(EUI_APP_ASSETS_DIR "${PACKAGE_PREFIX_DIR}/@CMAKE_INSTALL_DATADIR@/eui-neo/assets")
set_property(GLOBAL PROPERTY EUI_NEO_APP_MAIN_SOURCE "${EUI_APP_MAIN_SOURCE}")
set_property(GLOBAL PROPERTY EUI_NEO_APP_ASSETS_DIR "${EUI_APP_ASSETS_DIR}")

find_dependency(Threads)

if(EUI_NEO_RENDER_BACKEND STREQUAL "opengl")
    find_dependency(OpenGL)
    if(NOT @EUI_OWNS_GLAD_TARGET@)
        find_dependency(glad CONFIG)
    endif()
elseif(EUI_NEO_RENDER_BACKEND STREQUAL "vulkan")
    find_dependency(Vulkan)
endif()

if(EUI_NEO_WINDOW_BACKEND STREQUAL "glfw" AND NOT @EUI_OWNS_GLFW_TARGET@)
    find_dependency(glfw3 CONFIG)
endif()

if(EUI_NEO_WINDOW_BACKEND STREQUAL "sdl2")
    find_dependency(SDL2 CONFIG)
endif()

if(@EUI_LINUX_TOUCH_USES_X11@)
    find_dependency(X11)
endif()

if(NOT WIN32)
    find_dependency(CURL)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/EuiNeoTargets.cmake")

function(eui_neo_copy_assets target_name)
    get_property(_eui_app_assets_dir GLOBAL PROPERTY EUI_NEO_APP_ASSETS_DIR)
    if(EXISTS "${_eui_app_assets_dir}")
        add_custom_command(TARGET ${target_name} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:${target_name}>/assets"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${_eui_app_assets_dir}"
                "$<TARGET_FILE_DIR:${target_name}>/assets"
            VERBATIM
        )
    endif()
endfunction()

function(eui_neo_configure_app target_name)
    get_property(_eui_app_main_source GLOBAL PROPERTY EUI_NEO_APP_MAIN_SOURCE)
    if(NOT _eui_app_main_source)
        message(FATAL_ERROR
            "EUI app entry source is unavailable. Ensure EuiNeo is found "
            "before calling eui_neo_configure_app().")
    endif()
    target_sources(${target_name} PRIVATE "${_eui_app_main_source}")
    target_link_libraries(${target_name} PRIVATE eui::neo)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /utf-8)
        target_link_options(${target_name} PRIVATE /ENTRY:mainCRTStartup /SUBSYSTEM:WINDOWS)
    elseif(MINGW)
        target_link_options(${target_name} PRIVATE -mwindows)
        if(NOT EUI_NEO_BUILD_SHARED)
            target_link_options(${target_name} PRIVATE @EUI_MINGW_STATIC_LINK_OPTIONS_CONFIG@)
        endif()
    endif()
    eui_neo_copy_assets(${target_name})
endfunction()

if(EUI_NEO_RENDER_BACKEND STREQUAL "vulkan")
    include("${CMAKE_CURRENT_LIST_DIR}/EuiShaderToy.cmake")
endif()

check_required_components(EuiNeo)
]=])

    configure_package_config_file(
        "${EUI_NEO_CONFIG_TEMPLATE}"
        "${CMAKE_CURRENT_BINARY_DIR}/EuiNeoConfig.cmake"
        INSTALL_DESTINATION "${EUI_NEO_INSTALL_CMAKEDIR}"
    )

    install(EXPORT EuiNeoTargets
        FILE EuiNeoTargets.cmake
        NAMESPACE eui::
        DESTINATION "${EUI_NEO_INSTALL_CMAKEDIR}"
    )
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/EuiNeoConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/EuiNeoConfigVersion.cmake"
        DESTINATION "${EUI_NEO_INSTALL_CMAKEDIR}"
    )
endif()
