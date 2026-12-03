cmake_minimum_required(VERSION 3.14)

# ---- 构建版本号：VERSION 文件 x.y.z ----
# VERSION 不入 git（.gitignore），只在首次 configure 自动创建 "0.1.0"、此后仅手工改。
# 每次构建的自增计数在 build 目录本地的 VERSION.build（add_custom_target(bump_version
# ALL)，见文件尾）。构建期绝不能写源树 VERSION：它注册在 CMAKE_CONFIGURE_DEPENDS
#（本文件下方），构建期写入 = 下一个构建必触发 cmake regen，且 project(VERSION)
# 变化改动 DEVDESK_VERSION define、把 121 个 TU 拖进全量重编（ninja -d explain 实证）。
if(EXISTS "${CMAKE_SOURCE_DIR}/VERSION")
    file(READ "${CMAKE_SOURCE_DIR}/VERSION" DEVDESK_VERSION)
    string(STRIP "${DEVDESK_VERSION}" DEVDESK_VERSION)
else()
    set(DEVDESK_VERSION "0.1.0")
    file(WRITE "${CMAKE_SOURCE_DIR}/VERSION" "${DEVDESK_VERSION}")
endif()
project(DevDesk VERSION ${DEVDESK_VERSION} LANGUAGES C CXX)

if(APPLE)
  # notification_macos.mm 需要 ObjC++。EUI-NEO 子项目自己启用过 OBJCXX，但 DevDesk
  # 不能依赖子项目的副作用（子目录顺序/配置变化都会让 .mm 失去正确语言识别）。
  enable_language(OBJCXX)
endif()

if(WIN32)
  # httplib 0.58+ 要求 Win10+（头内 #error + CreateFile2 需要 _WIN32_WINNT>=0x0A00）。
  # MSYS2 MinGW 默认值偏低；本项目 Windows 门槛本就是 Win10+，全局统一定义
  #（含 EUI-NEO 子目录与全部测试目标，避免各 TU 取值不一致）。
  add_compile_definitions(_WIN32_WINNT=0x0A00 WINVER=0x0A00)
endif()

if(MINGW AND NOT CMAKE_LINKER_TYPE STREQUAL "LLD")
  # 链接器内存封顶（池 need271，2026-11-16 实测）：GNU bfd ld 链接 Debug 巨型
  # 静态链（-static，338MB exe / 560MB tests）单进程峰值 2.1-3.5GB，ninja 并行
  # 3 个链接 → 5GB+ 峰值。--no-keep-memory 让 ld 处理完 reloc 即释放输入缓存
  # （代价=需要时重读输入文件，链接变慢；老板口径「慢一点没事」明确接受）。
  # 只对本仓 exe 目标生效；EUI-NEO 独立子构建不经过本顶层作用域。
  add_link_options(-Wl,--no-keep-memory)
endif()

# VERSION 文件变更（手工编辑）→ 自动重新 configure；构建期不写本文件（见文件头）
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/VERSION")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED TRUE)
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED TRUE)

# 大气档编译选项
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# ---- 编译缓存 ccache 自动探测（2026-09-27 起为仓库默认，不再依赖手敲 -D）----
# 背景：scripts/ 一体化脚本本来就带 launcher，但手工 configure 的路径全靠人记得加
# -DCMAKE_*_COMPILER_LAUNCHER——新会话 / 新 worktree / 新 agent 读不到这个约定就吃不到缓存。
# 这里在 configure 期探测一次，命中即全树生效（含 EUI-NEO 子目录，普通变量会继承下去；
# 也覆盖 Dependencies.cmake 里的 try_compile 探测）。视作**默认开**，两条路可显式关闭：
#   1) -DDEVDESK_CCACHE=OFF
#   2) 自行传 CMAKE_C/CXX_COMPILER_LAUNCHER（含 -DCMAKE_CXX_COMPILER_LAUNCHER= 置空）
# 未安装 ccache 时只打一行 STATUS 说明，不 warning、构建行为与从前完全一致。
option(DEVDESK_CCACHE "自动探测 ccache 并作为编译缓存（-DDEVDESK_CCACHE=OFF 显式关闭）" ON)
if(DEFINED CACHE{CMAKE_C_COMPILER_LAUNCHER} OR DEFINED CACHE{CMAKE_CXX_COMPILER_LAUNCHER})
    # 调用方自己指定了 launcher（含显式置空）→ 完全尊重，不覆盖
    message(STATUS "ccache: 跳过（调用方已指定 launcher: C='${CMAKE_C_COMPILER_LAUNCHER}' CXX='${CMAKE_CXX_COMPILER_LAUNCHER}'）")
elseif(NOT DEVDESK_CCACHE)
    message(STATUS "ccache: 已关闭（DEVDESK_CCACHE=OFF）")
else()
    find_program(DEVDESK_CCACHE_BIN NAMES ccache)
    if(DEVDESK_CCACHE_BIN)
        set(CMAKE_C_COMPILER_LAUNCHER "${DEVDESK_CCACHE_BIN}")
        set(CMAKE_CXX_COMPILER_LAUNCHER "${DEVDESK_CCACHE_BIN}")
        message(STATUS "ccache: 已启用 (${DEVDESK_CCACHE_BIN})")
    else()
        message(STATUS "ccache: 未找到（构建不受影响）")
    endif()
endif()

# EUI-NEO 是仓内 submodule（./EUI-NEO，见 .gitmodules）；-DEUI_NEO_DIR 可覆盖
# 不锁版本（2026-11-09 老板令）：取框架一律 fork/main 最新，gitlink 只是历史记录
# 注意：必须在 include(Dependencies.cmake) 之前定义——ZLIB 查找提示要引用自带 zlib 头
set(EUI_NEO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/EUI-NEO" CACHE PATH "EUI-NEO source dir")
if(NOT EXISTS "${EUI_NEO_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "EUI-NEO not found at ${EUI_NEO_DIR}（未检出？git submodule update --init --remote EUI-NEO，取 fork/main 最新）")
endif()

# ---- 构建期信息注入（2026-09-28 about 页设计；消费方 = src/module_about）----
# EUI-NEO 消费政策（ADR 0006，2026-10-25 用户拍板；2026-10-29 起以仓内 submodule
# 承载；2026-11-09 不锁 gitlink）：取框架一律 fork/main 最新，gitlink 只是历史
# 记录——configure 期不做任何基于 git rev 的版本校验（旧「最低依赖 rev」软校验已
# 于 2026-10-26 政策性删除：其 rev 基准在 EUI-NEO 历史重写后已蒸发，检查每次
# configure 都在误告警）。版本匹配的唯一权威判据 =
# scripts/check-eui-neo-version.sh 的内容级 API 守卫。此处仅取 EUI-NEO 当前检出
# rev 供关于页信息展示（非门槛）。DevDesk 自身 git rev：非 git 环境（源码 zip
# 下载等）回退 "unknown"，不 fail configure（D-03）。用 -C 显式指定仓库，不依赖
# execute_process 的工作目录。
set(DEVDESK_EUI_NEO_REV "unknown")
execute_process(
    COMMAND git -C "${EUI_NEO_DIR}" rev-parse --short HEAD
    OUTPUT_VARIABLE EUI_NEO_GIT_REV
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)
if(NOT EUI_NEO_GIT_REV STREQUAL "")
    set(DEVDESK_EUI_NEO_REV "${EUI_NEO_GIT_REV}")
endif()
execute_process(
    COMMAND git -C "${CMAKE_SOURCE_DIR}" rev-parse --short=7 HEAD
    OUTPUT_VARIABLE DEVDESK_GIT_REV
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE _devdesk_git_rev_rc
)
if(NOT _devdesk_git_rev_rc EQUAL 0 OR DEVDESK_GIT_REV STREQUAL "")
    set(DEVDESK_GIT_REV "unknown")
endif()
message(STATUS "DevDesk git rev: ${DEVDESK_GIT_REV} (build version ${PROJECT_VERSION})")

# ---- 关于页「构建时间」行扩展（UAT6）：构建机设备名 + 系统标签原料 ----
# 目标格式 `年-月-日 时:分:秒@设备名@系统`（时间来自 __DATE__/__TIME__ 编译期宏，
# 运行时在 about_module.cpp 解析重组，可单测）。
# 设备名：Windows 取 ENV{COMPUTERNAME}（如 E-YUNFEI-PC）；macOS/Linux 无该
# 环境变量，用 hostname 命令取同等的机器标识（取不到保持 unknown）。
set(DEVDESK_BUILD_HOST "unknown")
if(WIN32 AND DEFINED ENV{COMPUTERNAME} AND NOT "$ENV{COMPUTERNAME}" STREQUAL "")
    set(DEVDESK_BUILD_HOST "$ENV{COMPUTERNAME}")
else()
    execute_process(
        COMMAND hostname
        OUTPUT_VARIABLE _devdesk_build_host
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )
    if(NOT _devdesk_build_host STREQUAL "")
        set(DEVDESK_BUILD_HOST "${_devdesk_build_host}")
    endif()
endif()
# 系统原料 = CMAKE_SYSTEM_NAME + CMAKE_SYSTEM_VERSION（如 "Windows 10.0.26200" /
# "Darwin 24.5.0"）；用户口径归并（Windows 11 / macOS）在 about_module.cpp 运行时做。
if(NOT CMAKE_SYSTEM_VERSION STREQUAL "")
    set(DEVDESK_BUILD_SYSTEM "${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_VERSION}")
else()
    set(DEVDESK_BUILD_SYSTEM "${CMAKE_SYSTEM_NAME}")
endif()

# T3：MinGW 全静态链接（默认 ON，仅 MinGW 工具链生效，macOS/MSVC 不受影响）
# SQLite3/CURL/OpenSSL/zlib 全部用静态库 + libcurl.a 传递依赖闭包，
# 配合 EUI-NEO 给 app target 的 -static（运行时静态），产出单 exe 零外部 DLL。
option(DEVDESK_STATIC "MinGW: link everything statically into a single exe (no external DLLs)" ON)

# 系统依赖查找 + Windows/MSYS2 提示 + FTS5 检测（须在 add_subdirectory(EUI-NEO) 之前）
include(cmake/Dependencies.cmake)
# 编译警告函数（-Werror 只对 DevDesk 自己的 target 生效，见 devdesk_apply_warnings）
include(cmake/CompilerWarnings.cmake)

# EUI-NEO 子目录：不带 DevDesk 的警告选项（曾因 -Werror 泄漏产生 517 个第三方假错）
# ---- 终端 vterm 转译层（need:127 Phase 1，平台中立）----
# vendored libvterm（third_party/libvterm submodule ← neovim/libvterm nvim 分支锁 commit，
# 生成表随 fork 入库零 Perl）。仓内胶水、submodule 零写入（v1 P2-F 纪律）。
# mac：只被 devdesk_tests 链接（转译层 doctest），不进 mac app 链接面（F-06）；
# WIN32：由 devdesk_platform 链接（ConPTY 后端）。
# 位置约束：须在 add_subdirectory(src/platform) 之前（其 WIN32 分支链接本目标），
# 也须在 add_subdirectory(tests) 之前（devdesk_tests 链本目标跑转译层 doctest）。
add_library(libvterm STATIC
    third_party/libvterm/src/encoding.c
    third_party/libvterm/src/keyboard.c
    third_party/libvterm/src/mouse.c
    third_party/libvterm/src/parser.c
    third_party/libvterm/src/pen.c
    third_party/libvterm/src/screen.c
    third_party/libvterm/src/state.c
    third_party/libvterm/src/unicode.c
    third_party/libvterm/src/vterm.c
)
target_include_directories(libvterm PUBLIC ${CMAKE_SOURCE_DIR}/third_party/libvterm/include)
# 诊断期 -g：libvterm 为 vendored C99 第三方，崩溃栈须能回溯源码行（稳定后可评估移除）
target_compile_options(libvterm PRIVATE -g)

# ---- vendored imgui_rich_md mermaid 后端（need559，池 doc 41 / 调研报告路线 A）----
# third_party/imgui_rich_md_mermaid ← github pthom/imgui_rich_md tag v1.0.0（MIT）
# 只取 mermaid 四文件 + 自写 imgui shim（imgui.h/imgui_shim.cpp：记录式命令流，
# 见该目录 README）。纯 C++17 零 EUI 依赖、不套 devdesk_apply_warnings（-Werror
# 只打自家 target，libvterm 同例）；C++17 显式降档（全局 20 对 vendor 过严）。
# 位置约束：须在 add_subdirectory(src/module_markdown) 之前（其链接本目标），
# 也须在 tests 之前（devdesk_tests 经模块传递链消费）。
add_library(imgui_rich_md_mermaid STATIC
    third_party/imgui_rich_md_mermaid/mermaid_parse.cpp
    third_party/imgui_rich_md_mermaid/mermaid_layout.cpp
    third_party/imgui_rich_md_mermaid/mermaid_draw.cpp
    third_party/imgui_rich_md_mermaid/imgui_shim.cpp
)
set_target_properties(imgui_rich_md_mermaid PROPERTIES CXX_STANDARD 17)
# PUBLIC include：module_markdown 的 md_mermaid_render.* 与测试需要 imgui.h /
# mermaid_model.h（imgui.h 与 vendor 头同目录，quoted include 优先本目录解析）
target_include_directories(imgui_rich_md_mermaid PUBLIC
    ${CMAKE_SOURCE_DIR}/third_party/imgui_rich_md_mermaid
)

add_library(devdesk_terminal_vterm STATIC
    src/platform/terminal/terminal_vterm_core.cpp
)
if(WIN32)
    target_sources(devdesk_terminal_vterm PRIVATE
        src/platform/terminal/local_hostname_win.cpp
    )
else()
    target_sources(devdesk_terminal_vterm PRIVATE
        src/platform/terminal/local_hostname_posix.cpp
    )
endif()
target_include_directories(devdesk_terminal_vterm PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(devdesk_terminal_vterm PUBLIC libvterm)

add_subdirectory(${EUI_NEO_DIR} ${CMAKE_BINARY_DIR}/_eui_neo_build EXCLUDE_FROM_ALL)

# ---- libgit2 vendored（git 管理器只读 v1，池 need:8 批次一；方案 2026-11-13-git-manager-readonly-tech §4）----
# submodule 锁 tag v1.9.7（detached HEAD，gitlink 锁 commit；升级=显式动作，libvterm 先例）。
# 只读本地仓零网络面：SSH/HTTPS 后端全关（Windows 否则默认拉 WinHTTP）、zlib bundled、
# regex builtin（双平台确定性）、SHA1/SHA256 内置实现（SHA256 默认跟随 HTTPS，关后须显式）、
# iconv 关（APPLE-only 选项）。选项为普通变量：本文件 cmake_minimum_required(3.14) →
# CMP0077 NEW，option() 让位；USE_SSH 等 CACHE STRING 变量同被普通变量遮蔽。
# 选项名以 v1.9.7 版 CMakeLists 实读为准（POC-0，2026-11-13）。
# 位置约束：须在 add_subdirectory(src/platform) 之前（devdesk_platform PRIVATE 链接 git2）。
set(BUILD_SHARED_LIBS OFF)          # STATIC git2——发布形态守卫：单 exe 零外部 DLL
set(BUILD_TESTS OFF)
# 普通变量对本子目录无效：libgit2 CMakeLists cmake_minimum_required(3.5.1) → 其 policy scope
# CMP0077 为 OLD，option(BUILD_TESTS ON) 无视父级普通变量并写 cache=ON，于是 Windows 上会编
# tests/headertest（-Werror 撞顶层 _WIN32_WINNT=0x0A00 与 libgit2 自带 0x0600 的重定义 → 必失败）。
# 强制 cache=OFF（2026-11-13 本机装机实测；Mac 端无此冲突所以未暴露）。
set(BUILD_TESTS OFF CACHE BOOL "libgit2 Clar 测试：Windows 编译必失败，恒 off" FORCE)
set(BUILD_CLI OFF)
set(USE_SSH OFF)
set(USE_HTTPS OFF)
# 只读本地仓零网络面：HTTPS 关后 NTLM 无可用加密后端（libgit2 v2 ntlmclient 会 FATAL_ERROR）。
# v1.9.7 硬编码不触发该路径；当前 vendored 版本必须显式关 NTLM，否则 clean configure 直接失败。
set(USE_AUTH_NTLM OFF)
set(USE_SHA1 "CollisionDetection")  # bundled sha1dc，不依赖 HTTPS 后端栈
set(USE_SHA256 "Builtin")
set(USE_BUNDLED_ZLIB ON)
set(REGEX_BACKEND "builtin")
set(USE_ICONV OFF)
add_subdirectory(third_party/libgit2)

# Core + Platform 是 static lib
add_subdirectory(src/core)
add_subdirectory(src/platform)

# presentation 能力层（任务 D / R1）：跨模块重复的 UI 接线（当前 = toast）。
# 顺序：晚于 src/core（依赖 devdesk_core）、早于消费它的 module_* 与主程序
add_subdirectory(src/ui_kit)

# EUI-NEO include 路径（暴露给所有目标）
set(EUI_NEO_INCLUDE_DIR "${EUI_NEO_DIR}/include")
include_directories(${EUI_NEO_INCLUDE_DIR})

# 把 EUI-NEO 的 include 路径和 3rd 依赖加给所有目标
function(devdesk_add_eui_includes target)
    target_include_directories(${target} PRIVATE
        ${EUI_NEO_INCLUDE_DIR}
        ${EUI_NEO_DIR}
        ${EUI_NEO_DIR}/3rd/yyjson-0.12.0/src
        ${EUI_NEO_DIR}/3rd/md4c/src
    )
endfunction()

# 功能模块（home / markdown / todo / claude_proxy / settings / about / agent / wallpaper / schedule）
add_subdirectory(src/module_home)
add_subdirectory(src/module_markdown)
# 记事本（独立窗口模块，need:273）：不进 Router / app_registry 零登记（PRD R-7），
# 开窗入口仅 OS 漏斗与窗内打开对话框
add_subdirectory(src/module_notepad)
add_subdirectory(src/module_git)
add_subdirectory(src/module_todo)
add_subdirectory(src/module_agent)
add_subdirectory(src/module_claude_proxy)
add_subdirectory(src/module_settings)
add_subdirectory(src/module_about)
add_subdirectory(src/module_wallpaper)
add_subdirectory(src/module_mcp)
add_subdirectory(src/module_terminal)
# 定时调度子系统（S3 存储层先行，S7a 完成 app_registry/PageId/宿主装配接线）
add_subdirectory(src/module_schedule)

# UAT6：构建机信息注入关于页构建行。定义挂在根而非 src/module_about/
# CMakeLists.txt——本批冻结清单只开根 CMakeLists（module_about 侧文件不动），
# target 已存在，add_subdirectory 之后追加 PRIVATE 定义等效同源。
target_compile_definitions(devdesk_module_about PRIVATE
    DEVDESK_BUILD_HOST="${DEVDESK_BUILD_HOST}"
    DEVDESK_BUILD_SYSTEM="${DEVDESK_BUILD_SYSTEM}"
)
# module_pet 已于 2026-10-13 整模块摘除（分支 feat/remove-pet-module）

# ---- 覆盖率插桩（2026-10-03 已知欠账落地）：DEVDESK_COVERAGE=ON 按编译器分路线 ----
# 配套 scripts/coverage.sh（独立 build-coverage/ 目录：configure → 编 devdesk_tests →
# 跑测试 → 汇总分层报告），build-test-run.sh 保持零改动。
# 默认 OFF：正常构建的编译 / 链接命令一字不变，CI 与日常路径不受影响。
# 插桩口径：只插桩 DevDesk 自己的库层（core / platform / ui_kit / module_*，含 agent）——
#   * EUI-NEO 子目录不插桩（外部框架，且其 add_subdirectory 在上方已处理完，
#     本块的目录级 / 目标级操作都够不着它，第三方代码不进分层口径）；
#   * 可执行文件（devdesk_tests / probes / DevDesk）只加**链接期** flag：它们链接了
#     插过桩的静态库，链接期不带 profile runtime 会 undefined symbol
#     （AppleClang 是 __llvm_profile_*，GCC 是 __gcov_* / gcov runtime）；
#     自身源码不插桩——测试代码与 UI 探针自身的行覆盖不是本工具要回答的问题，
#     插了只拖慢编译与运行（探针还要开 GL 窗口）。
# 两条路线（2026-10-26 08 号票补上 GCC/MinGW 分支）：
#   * AppleClang：llvm source-based（-fprofile-instr-generate -fcoverage-mapping）；
#   * GNU（含 Windows/MinGW GCC）：gcov（--coverage ≈ 编译 -fprofile-arcs -ftest-coverage
#     + 链接 -lgcov，一个词对编译/链接都成立）；
#   * 其余（MSVC、非 Apple 的 Clang……）直接 FATAL_ERROR，不静默产出带错 flag 的构建。
option(DEVDESK_COVERAGE "覆盖率插桩（AppleClang=llvm-cov / GNU=gcov；配套 scripts/coverage.sh，默认 OFF 不影响正常构建）" OFF)
if(DEVDESK_COVERAGE)
    # 插桩目标清单（两路线共用；与上方 add_subdirectory 清单同源维护；
    # 注意 module_agent 的库名是 devdesk_agent，无 module_ 前缀）
    set(DEVDESK_COVERAGE_LIBS
        devdesk_core devdesk_platform devdesk_ui_kit
        devdesk_module_home devdesk_module_markdown devdesk_module_todo
        devdesk_agent
        devdesk_module_claude_proxy devdesk_module_settings
        devdesk_module_about devdesk_module_wallpaper
        devdesk_module_mcp devdesk_module_schedule)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
        # 链接期（目录级，置于 add_subdirectory(tests) 与主程序定义**之前**）：
        # 之后创建的所有可执行文件都拉进 profile runtime
        add_link_options(-fprofile-instr-generate -fcoverage-mapping)
        foreach(_devdesk_cov_lib IN LISTS DEVDESK_COVERAGE_LIBS)
            if(TARGET ${_devdesk_cov_lib})
                target_compile_options(${_devdesk_cov_lib} PRIVATE
                    -fprofile-instr-generate -fcoverage-mapping)
            else()
                message(WARNING "DEVDESK_COVERAGE: 目标 ${_devdesk_cov_lib} 不存在（模块清单变动？），该层不会被插桩")
            endif()
        endforeach()
        message(STATUS "覆盖率插桩: ON（AppleClang llvm-cov，DevDesk 库层；EUI-NEO / 测试 / 探针源码不插桩）")
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU")
        # GCC/MinGW 路线（08 号票，计划 T6）：结构同上，flag 换 --coverage。
        # 链接期目录级 —— devdesk_tests / DevDesk 链接时拉进 gcov runtime（-lgcov），
        # 跑完在对象文件旁落 .gcda；编译期目标级 —— 只给库层插桩。
        add_link_options(--coverage)
        foreach(_devdesk_cov_lib IN LISTS DEVDESK_COVERAGE_LIBS)
            if(TARGET ${_devdesk_cov_lib})
                target_compile_options(${_devdesk_cov_lib} PRIVATE --coverage)
            else()
                message(WARNING "DEVDESK_COVERAGE: 目标 ${_devdesk_cov_lib} 不存在（模块清单变动？），该层不会被插桩")
            endif()
        endforeach()
        message(STATUS "覆盖率插桩: ON（GNU gcov，DevDesk 库层；EUI-NEO / 测试 / 探针源码不插桩）")
    else()
        message(FATAL_ERROR "DEVDESK_COVERAGE=ON 支持 AppleClang（llvm-cov 路线）与 GNU/MinGW GCC（gcov 路线）；"
            "当前编译器 ${CMAKE_CXX_COMPILER_ID} 不支持，请勿开启")
    endif()
endif()

# 测试
enable_testing()
# ---- 终端桥接编排（macOS only；技术卡 §6，Phase 0 定稿 / Phase 1 接线）----
# 审计回填：P1-E corta-exec 由桥接包 Package.swift 声明对上游 executable product 的
# 依赖，随同一条 swift build 产出；P2-F COMMIT-STAMP 落本 build 目录，不污染 submodule。
# Swift 后端封装成独立静态库：DevDesk 与 devdesk_tests（经 module_terminal 注册链）
# 共链；库内含 SwiftPM 产物 .o 与运行时链接行。Phase 0 只接 Debug 档，release 档 Phase 2 回填。
if(APPLE)
    set(CORTA_BRIDGE_PKG ${CMAKE_SOURCE_DIR}/src/platform/terminal/swift-bridge)
    set(CORTA_GEN_DIR ${CMAKE_BINARY_DIR}/gen/corta)
    set(CORTA_COMMIT_STAMP ${CMAKE_BINARY_DIR}/corta-commit.stamp)
    file(GLOB CORTA_BRIDGE_SOURCES ${CORTA_BRIDGE_PKG}/Sources/CortaBridge/*.swift)

    add_custom_command(
        OUTPUT ${CORTA_COMMIT_STAMP}
        COMMAND sh -c "git -C ${CMAKE_SOURCE_DIR}/third_party/Corta rev-parse HEAD > ${CORTA_COMMIT_STAMP}"
        VERBATIM)

    add_custom_command(
        OUTPUT ${CORTA_GEN_DIR}/CortaBridge.o
               ${CORTA_GEN_DIR}/CortaTerminal.o
               ${CORTA_GEN_DIR}/CortaPOSIX.o
               ${CORTA_GEN_DIR}/corta-exec
        BYPRODUCTS ${CORTA_GEN_DIR}/CortaBridge-Swift.h
        COMMAND swift build -c $<LOWER_CASE:$<CONFIG>> --package-path ${CORTA_BRIDGE_PKG}
                --scratch-path ${CMAKE_BINARY_DIR}/swift-build
                -Xswiftc -cxx-interoperability-mode=default
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                ${CMAKE_BINARY_DIR}/swift-build/out/Products/$<LOWER_CASE:$<CONFIG>>
                ${CORTA_GEN_DIR}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${CMAKE_BINARY_DIR}/swift-build/out/Intermediates.noindex/GeneratedModuleMaps/CortaBridge-Swift.h
                ${CORTA_GEN_DIR}/CortaBridge-Swift.h
        DEPENDS ${CORTA_BRIDGE_SOURCES} ${CORTA_BRIDGE_PKG}/Package.swift
                ${CORTA_COMMIT_STAMP}
        VERBATIM)

    add_library(devdesk_terminal_bridge STATIC
        src/platform/terminal/swift_bridge.cpp
        src/platform/terminal/terminal_backend_mac.cpp
        ${CORTA_GEN_DIR}/CortaBridge.o
        ${CORTA_GEN_DIR}/CortaTerminal.o
        ${CORTA_GEN_DIR}/CortaPOSIX.o)
    target_include_directories(devdesk_terminal_bridge PUBLIC ${CORTA_GEN_DIR})
    target_include_directories(devdesk_terminal_bridge PRIVATE
        ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/platform)
    # Swift 运行时：SDK 的 usr/lib/swift（.tbd → 系统 /usr/lib/swift dylib，随 macOS 提供）。
    # 工具链 lib/swift-5.0/macosx 是 x86_64 遗留目录，arm64 链接禁用（踩坑实录，clue #24）。
    set(SWIFTLIB_DIR "")
    if(CMAKE_OSX_SYSROOT AND EXISTS "${CMAKE_OSX_SYSROOT}/usr/lib/swift/libswiftCore.tbd")
        get_filename_component(SWIFTLIB_DIR "${CMAKE_OSX_SYSROOT}/usr/lib/swift" ABSOLUTE)
    endif()
    if(SWIFTLIB_DIR STREQUAL "")
        execute_process(COMMAND xcrun --sdk macosx --show-sdk-path
            OUTPUT_VARIABLE _sdk_path ERROR_QUIET RESULT_VARIABLE _swift_probe)
        string(STRIP "${_sdk_path}" _sdk_path)
        if(_swift_probe EQUAL 0 AND EXISTS "${_sdk_path}/usr/lib/swift/libswiftCore.tbd")
            get_filename_component(SWIFTLIB_DIR "${_sdk_path}/usr/lib/swift" ABSOLUTE)
        endif()
    endif()
    if(SWIFTLIB_DIR STREQUAL "")
        message(FATAL_ERROR "terminal bridge Swift SDK ERROR: sysroot=[${CMAKE_OSX_SYSROOT}] sdk=[${_sdk_path}] (need Xcode 26.6+)")
    endif()
    target_link_options(devdesk_terminal_bridge PRIVATE -L${SWIFTLIB_DIR})
    target_link_libraries(devdesk_terminal_bridge PUBLIC
        swiftCore swiftFoundation swiftDarwin swift_Concurrency swift_Builtin_float
        "-framework Foundation")
    target_link_libraries(devdesk_terminal_bridge PUBLIC
        devdesk_core devdesk_platform)
    # corta-exec 裸跑寻址：拷到 build/ 与 DevDesk 二进制同级（Spawn.swift dladdr 上行寻址）
    add_custom_command(TARGET devdesk_terminal_bridge POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${CORTA_GEN_DIR}/corta-exec ${CMAKE_BINARY_DIR}/corta-exec)
endif()

# need506 首页动画配置缝实现库：小 TU 独立链接——DevDesk / devdesk_tests / 探针
#（全链 devdesk_module_home）一次到位，不把 app_fluid.cpp（带泵线程）拖进每个探针
add_library(devdesk_home_anim STATIC src/home_anim_impl.cpp)
target_include_directories(devdesk_home_anim PUBLIC
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/module_settings)
target_link_libraries(devdesk_home_anim PUBLIC devdesk_core devdesk_platform)

# Windows manifest（RT_MANIFEST 资源，生成于 <build>/devdesk_manifest.rc）：声明
# Common-Controls v6 依赖——EUI-NEO 手势桥的 GetWindowSubclass 只在 comctl32 6.0
# 导出，无 manifest 时加载器绑 WinSxS 5.82，缺该入口点 → exe 加载即
# STATUS_ENTRY_POINT_NOT_FOUND（bash 退出码 127 零输出）。须在 add_subdirectory(tests)
# 之前生成：tests 侧三处（devdesk_tests / 探针循环 / ui_driver）与下方主程序共用。
if(WIN32)
    file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/devdesk_exe.manifest" DEVDESK_MANIFEST_NATIVE)
    string(REPLACE "\\" "\\\\" DEVDESK_MANIFEST_ESCAPED "${DEVDESK_MANIFEST_NATIVE}")
    configure_file(cmake/devdesk_manifest.rc.in "${CMAKE_BINARY_DIR}/devdesk_manifest.rc" @ONLY)
endif()

add_subdirectory(tests)

# 主程序（app_sidebar.cpp = 侧边栏 + 根布局，app_assembly.cpp = 装配层，
# 两者单测复用同一份实现）
add_executable(DevDesk src/main.cpp src/app_sidebar.cpp src/app_assembly.cpp
    # app 壳 TU 拆分（debt419）：流质背景 + 20fps 泵 / 自绘标题栏（原先均在 app_sidebar.cpp）
    src/app_fluid.cpp src/app_titlebar.cpp
    # need541：主窗 logo 坍缩态控制器（窗口胶水；纯逻辑在 core/logo_collapse_anim）
    src/app_logo_collapse.cpp
    src/module_toggle_bridge.cpp src/wallpaper_tray_bridge.cpp
    # MCP 桥实现缝（B3）：app_assembly / settings_module 引用 app::mcp::* 符号；
    # 缝本体只依赖 core，不产生 module_mcp 链接边
    src/mcp_service_bridge.cpp
    # toast 通知桥实现缝：schedule toast 渠道引用 app::toast_notice::* 符号；
    # 缝本体只依赖标准库，不产生 module_schedule / app 层链接边
    src/toast_notice_bridge.cpp
    # 退出丢稿防线桥（need:291）：main.cpp 装配 guard、app_sidebar compose 绘制
    # 弹窗；缝本体依赖 ui_kit/core，不产生 module_markdown 链接边
    src/quit_save_bridge.cpp
    # 壁纸素材删除确认弹窗桥（need356 F-02）：main.cpp 装配、app_sidebar compose
    # 绘制；缝本体依赖 ui_kit/core/platform（file_trash 档位），不产生
    # module_wallpaper 链接边
    src/wallpaper_delete_bridge.cpp)
devdesk_apply_warnings(DevDesk)
# 排除 EUI-NEO 的旧图标 RC（IDI_APP_ICON）：DevDesk 已在下方用 devdesk.rc.in
# 注入自己的 "A_DEVDESK_ICON" 命名资源。两份 RC 共用 RT_ICON ID 1-6 会导致
# windres/ld 合并时 .rsrc 冲突（duplicate leaf warning + PE 图标数据损坏）。
# 清空 EUI-NEO 全局属性后再调 eui_neo_configure_app，使其不再注入图标 RC。
set_property(GLOBAL PROPERTY EUI_NEO_APP_ICON_RESOURCE "")
eui_neo_configure_app(DevDesk KEEP_EXCEPTIONS_RTTI)

# EUI-NEO 曾给非 Debug 的 app target 强加 -Os（eui_apply_compile_options），
# 该 -Os 在 MSYS2 GCC 16.2 下踩中 C4 ABI 缺口：-Os 时 GCC 对 std::string 移动
# 构造发出新式 C4 引用（constexpr 构造的压缩 mangling），而 libstdc++.a 只提供
# C1/C2 定义 → Release 链接 undefined reference。上游 U8 已改：eui_neo_configure_app
# 传 NO_SIZE_OPT，不再向消费者 app target 强加优化级别（EUI-NEO rev 3d231be），
# DevDesk 侧摘 -Os 的 workaround 于 2026-09-27 随之删除（此处不再需要改写编译选项）。
#
# 同类问题的第二个实例（2026-10-17 修）：eui_apply_compile_options 还把「框架自身
# 不用异常/RTTI」的策略**无条件**加进消费者 app target（NO_SIZE_OPT 只免 -Os）。
# DevDesk 有 24 处 catch（多为 std::filesystem / std::thread 的 std::system_error，
# 属必须捕获）与 1 处 dynamic_cast<AgentModule*> → 非 Debug 直接无法编译：
#   event_bus.h:108     error: cannot use 'try' with exceptions disabled
#   app_sidebar.cpp:245 error: use of dynamic_cast requires -frtti
# 上游已加豁免开关：此处传 KEEP_EXCEPTIONS_RTTI 保留宿主语言能力。**EUI-NEO 自己的
# target 仍带 -fno-exceptions/-fno-rtti，策略未放宽**（只停止外溢给消费者）。
target_link_libraries(DevDesk PRIVATE
    devdesk_home_anim
    devdesk_core
    devdesk_platform
    devdesk_ui_kit
    devdesk_module_home
    devdesk_module_markdown
    devdesk_module_notepad
    devdesk_module_todo
    devdesk_agent
    devdesk_module_claude_proxy
    devdesk_module_git
    devdesk_module_settings
    devdesk_module_about
    devdesk_module_wallpaper
    devdesk_module_mcp
    devdesk_module_schedule
    devdesk_module_terminal
    eui_neo
)
if(TARGET devdesk_terminal_bridge)
    target_link_libraries(DevDesk PRIVATE devdesk_terminal_bridge)
endif()
target_include_directories(DevDesk PRIVATE
    src
    # 不加 src/core：src/core/time.h 会劫持系统 <time.h>/<ctime>（详见 src/core/CMakeLists.txt）
    src/platform
    src/module_home
    src/module_markdown
    src/module_todo
    src/module_claude_proxy
    src/module_settings
    src/module_about
    src/module_agent
    src/module_wallpaper
    src/module_mcp
    ${EUI_NEO_INCLUDE_DIR}
    ${EUI_NEO_DIR}
)
target_include_directories(DevDesk PRIVATE
    ${EUI_NEO_DIR}/3rd/yyjson-0.12.0/src
    ${EUI_NEO_DIR}/3rd/md4c/src
)


# 安装 / 拷贝资源

# 托盘图标（assets/tray-icon-template.png，2026-09-30 Bug A 修；macOS 侧
# template 蒙版，Windows 侧品牌 .ico tray-icon-win.ico —— 路径由
# platform::tray::defaultIconPath() 按平台分发，main.cpp 不带平台宏）。
# 运行时经 EUI-NEO resolveIconPath 的 exeDir/assets 候选在 .app bundle 内命中
# （build-app.sh 把 <build>/assets 整树拷进 Contents/MacOS/assets，本命令负责
# 先把图标送进 <build>/assets）。文件均入 git，无需平台守卫（同上 pets：
# macOS 多拷一个 .ico 无害，反而让「产物里文件都在」可被用例直接验证）。
# 单文件用 copy_if_different；目录由上面 pets 的 copy_directory 先建，
# make_directory 兜底防顺序依赖。
# 2026-10-20 C 方案图标批：三件套全部换终端窗 >_ 设计；tray-icon-template@2x.png
# 为 44×44 Retina 倍图（EUI-NEO eui_tray_image 按同名 @2x 命名惯例拾取，与
# 底图合并为双档 NSImage 表示，见 EUI-NEO rev 0f7f60b）。
add_custom_command(TARGET DevDesk POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:DevDesk>/assets"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/tray-icon-template.png"
        "$<TARGET_FILE_DIR:DevDesk>/assets/tray-icon-template.png"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/tray-icon-template@2x.png"
        "$<TARGET_FILE_DIR:DevDesk>/assets/tray-icon-template@2x.png"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/tray-icon-win.ico"
        "$<TARGET_FILE_DIR:DevDesk>/assets/tray-icon-win.ico"
    COMMENT "Copying tray icons to build directory"
)

# 应用图标（2026-10-20 C 方案终端窗 >_ 批）：build/assets 侧的两份品牌图。
#   icon.ico → 安装包 SetupIconFile（installer/windows/devdesk.iss，经
#     scripts/package-windows.sh 的 AssetsDir 暂存链取 <build-release>/assets）；
#   icon.png → EUI-NEO dsl_app 默认 windowIconPath "assets/icon.png"
#     （applyWindowIcon 每进程一次 glfwSetWindowIcon = Windows 任务栏/alt-tab
#     运行态图标；macOS build-app.sh 亦从 <build>/assets/icon.png 派生 .icns）。
# 执行序保证：EUI-NEO 的 assets 整树 bulk copy 是 eui_neo_configure_app(:226)
# 内附加的 DevDesk POST_BUILD（其 assets/ 自带一份旧 icon.ico/icon.png）；CMake
# 对同一 target 的 POST_BUILD 按定义顺序串行执行，本节定义在 :226 之后 → 恒后跑，
# 同名覆盖确定生效（上方托盘图标块沿用同一机制，EUI assets 里的同名托盘图从未反扑）。
add_custom_command(TARGET DevDesk POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:DevDesk>/assets"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/icon.ico"
        "$<TARGET_FILE_DIR:DevDesk>/assets/icon.ico"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/icon.png"
        "$<TARGET_FILE_DIR:DevDesk>/assets/icon.png"
    COMMENT "Copying app icons to build directory"
)

# macOS 运行时窗口图标走独立的 icon-macos.png（含 Dock 规范留白，内容 79.1%）。
# 理由：macOS Dock 与 Windows 任务栏的图标格子语义不同——Dock 用统一格子绘制，
# 苹果自家图标内容只占约 80%，满幅图在同格里显得大一圈（2026-11-27 老板实测
# 「Dock 栏应用图标偏大」）；Windows 无此约定（微软 App Icon 指南不含内容占比
# 要求，只规定 48×48 网格与圆角半径），故 icon.png 对 Windows 保持满幅不动。
# 覆盖方式 = macOS 专属 POST_BUILD 用同名覆盖（EUI dsl_app 默认 iconPathValue
# 恒 "assets/icon.png"，不必改 C++），执行序在上一段之后 → 同名覆盖确定生效。
if(APPLE)
    add_custom_command(TARGET DevDesk POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/assets/icon-macos.png"
            "$<TARGET_FILE_DIR:DevDesk>/assets/icon.png"
        COMMENT "Copying macOS padded app icon (Dock 留白规范)")
endif()

# 图标源文件变更必须触发重链：上述两段 POST_BUILD 只在 DevDesk 链接时执行，
# 增量构建只改 assets/ 里的图标而不重链 → build/assets 停留旧图。挂 LINK_DEPENDS
# 使链接规则依赖全部 5 个图标源文件：源变 → 重链 → POST_BUILD 必跑。
# 禁止改为「拷贝前移 / 独立目标 + add_dependencies(DevDesk …)」：EUI-NEO bulk copy
# 是 DevDesk 上更早定义的 POST_BUILD 且自带旧 icon.ico/icon.png，前移会让其同名
# 覆盖反扑。
set(DEVDESK_ICON_SOURCES
    "${CMAKE_SOURCE_DIR}/assets/tray-icon-template.png"
    "${CMAKE_SOURCE_DIR}/assets/tray-icon-template@2x.png"
    "${CMAKE_SOURCE_DIR}/assets/tray-icon-win.ico"
    "${CMAKE_SOURCE_DIR}/assets/icon.ico"
    "${CMAKE_SOURCE_DIR}/assets/icon.png"
    "${CMAKE_SOURCE_DIR}/assets/icon-macos.png")
set_property(TARGET DevDesk APPEND PROPERTY LINK_DEPENDS "${DEVDESK_ICON_SOURCES}")

# 剔除框架 demo 资产（防搭车进装机包）：EUI-NEO assets 整树 bulk copy 会把框架
# 演示程序（apps/promo）的配乐与插画一并拷进产物——assets/music/ 全目录与
# Hard drive-rafiki.svg 在 DevDesk 全源码零引用，属纯搭车死重量（装机体积白涨）。
# 顺序约束（反挪动）：同 target POST_BUILD 按定义顺序串行，本块必须在
# eui_neo_configure_app() 的整树拷贝之后才有效——挪到其之前 = 先删后拷 = 白删。
add_custom_command(TARGET DevDesk POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E rm -rf "$<TARGET_FILE_DIR:DevDesk>/assets/music"
    COMMAND ${CMAKE_COMMAND} -E rm -f "$<TARGET_FILE_DIR:DevDesk>/assets/Hard drive-rafiki.svg"
    COMMENT "剔除框架 demo 资产（assets/music/ + Hard drive-rafiki.svg）"
    VERBATIM
)

# 随包字体（need:132 字体统一线）：6 文件平铺 assets 根——EUI resolveFontFilePath
# 只按 filename 在 exeDir/assets 等候选命中，assets 子目录不命中。DevDesk assets
# 非整树同步（本文件只对托盘/应用图标逐文件 copy；EUI bulk copy 只拷 EUI 自己的
# assets），故这里逐文件拷。文件均入 git，无需平台守卫；两份 OFL 与
# FONT-MODIFICATIONS.txt 为 OFL 条款 2 合规随包件（声明见后者）。
# shortcut: 字体资产直存 git, 任一字体文件超 10MB 时评估 LFS
add_custom_command(TARGET DevDesk POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:DevDesk>/assets"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/DevDeskSansSC-Regular.otf"
        "$<TARGET_FILE_DIR:DevDesk>/assets/DevDeskSansSC-Regular.otf"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/DevDeskSansSC-Bold.otf"
        "$<TARGET_FILE_DIR:DevDesk>/assets/DevDeskSansSC-Bold.otf"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/JetBrainsMono-Regular.ttf"
        "$<TARGET_FILE_DIR:DevDesk>/assets/JetBrainsMono-Regular.ttf"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/OFL-NotoSansCJK.txt"
        "$<TARGET_FILE_DIR:DevDesk>/assets/OFL-NotoSansCJK.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/OFL-JetBrainsMono.txt"
        "$<TARGET_FILE_DIR:DevDesk>/assets/OFL-JetBrainsMono.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/assets/FONT-MODIFICATIONS.txt"
        "$<TARGET_FILE_DIR:DevDesk>/assets/FONT-MODIFICATIONS.txt"
    COMMENT "Copying bundled fonts + licenses to build directory"
)

# ConPTY v2 redist（debt246，仅 Windows）：third_party/conpty/ 的 conpty.dll +
# OpenConsole.exe **成对**拷到 exe 旁 conpty\（运行时三级查找第二级，terminal_backend_win.cpp；
# 缺对会静默回落 inbox conhost——wtmux 实证，故两文件齐才拷）。资产不入 git 自动下载链，
# 手工放包与 SHA256 校验见 third_party/conpty/README.md；缺席 = 不拷不报错，运行时
# 静态回落 inbox。EXISTS 是 configure 期判定：放包/删包后需重新 configure 生效。
if(WIN32
   AND EXISTS "${CMAKE_SOURCE_DIR}/third_party/conpty/conpty.dll"
   AND EXISTS "${CMAKE_SOURCE_DIR}/third_party/conpty/OpenConsole.exe")
    add_custom_command(TARGET DevDesk POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:DevDesk>/conpty"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/third_party/conpty/conpty.dll"
            "$<TARGET_FILE_DIR:DevDesk>/conpty/conpty.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/third_party/conpty/OpenConsole.exe"
            "$<TARGET_FILE_DIR:DevDesk>/conpty/OpenConsole.exe"
        COMMENT "Copying ConPTY v2 redist (conpty.dll + OpenConsole.exe) to build directory"
    )
endif()

# exe 内嵌图标 + 版本资源（仅 Windows；资源管理器文件图标 / 桌面快捷方式 /
# 「应用和功能」卸载项全靠它。macOS 无内嵌资源一说，.app 图标走 build-app.sh）。
# windres 解析 .rc 里的相对路径按调用 CWD，不可靠——沿用 EUI-NEO eui_app_icon.rc
# 的约定：configure 期把绝对原生路径（反斜杠双写转义）写进生成文件。图标用命名
# 资源 "A_DEVDESK_ICON"（非数值 ID）：PE 资源目录命名条目排在数值 ID 之前，
# "A_DEVDESK_ICON" 按 Unicode 升序落在 "IDI_APP_ICON"（EUI-NEO 旧图标）之前 →
# Shell 取首个图标组 → DevDesk C 方案图标胜出；两份资源并存互不影响。
if(WIN32)
    file(TO_NATIVE_PATH "${CMAKE_SOURCE_DIR}/assets/icon.ico" DEVDESK_ICON_ICO_NATIVE)
    string(REPLACE "\\" "\\\\" DEVDESK_ICON_ICO_ESCAPED "${DEVDESK_ICON_ICO_NATIVE}")
    configure_file(src/devdesk.rc.in "${CMAKE_BINARY_DIR}/devdesk.rc" @ONLY)
    target_sources(DevDesk PRIVATE "${CMAKE_BINARY_DIR}/devdesk.rc")
    # Common-Controls v6 manifest（生成处见上方 add_subdirectory(tests) 前的 WIN32 块）
    target_sources(DevDesk PRIVATE "${CMAKE_BINARY_DIR}/devdesk_manifest.rc")
endif()

# 启动 splash shader（assets/shaders/splash.frag，随仓库分发；运行时经
# eui::platform::resolveResourcePath 从 exe 旁或 cwd 的 assets/ 下解析，
# 从 build 目录启动即可命中）
add_custom_command(TARGET DevDesk POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/assets/shaders" "$<TARGET_FILE_DIR:DevDesk>/assets/shaders"
    COMMENT "Copying splash shader to build directory"
)

# 构建版本自增（2026-09-28 about 页设计）：每次 cmake --build 都把 build 目录本地的
# VERSION.build +1（不用 PRE_BUILD——Ninja 下 PRE_BUILD = PRE_LINK，仅目标重链时跑；
# ALL 保证每次构建都执行）。计数文件只落 build 目录，绝不写源树 VERSION——
# VERSION 注册在 CMAKE_CONFIGURE_DEPENDS（见文件头），构建期写入 = 每次构建后
# 下一个构建必 regen + 121 TU 全量重编。DEVDESK_VERSION define 取 configure 期的
# PROJECT_VERSION；VERSION.build 当前无 UI 消费方，保留计数供后续按需接线。
add_custom_target(bump_version ALL
    COMMAND ${CMAKE_COMMAND}
        -D VERSION_FILE="${CMAKE_BINARY_DIR}/VERSION.build"
        -D VERSION_SEED="${PROJECT_VERSION}"
        -P "${CMAKE_SOURCE_DIR}/cmake/bump-version.cmake"
    COMMENT "Bumping build version"
)

# 构建 .app bundle（仅 macOS 平台生效）
if(APPLE)
    add_custom_target(devdesk_app
        COMMAND ${CMAKE_SOURCE_DIR}/platform/macos/build-app.sh
        DEPENDS DevDesk
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        COMMENT "Building DevDesk.app bundle"
    )
    add_dependencies(devdesk_app DevDesk)
endif()