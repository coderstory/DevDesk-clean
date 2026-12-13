# src/module_mcp/CMakeLists.txt
# MCP 服务模块（Streamable HTTP + 可插拔能力接缝）+ MCP 菜单页（UI 批）。
# **模块隔离**：只链接 core / platform（EUI 组件经 devdesk_core 的 PUBLIC
# eui_neo 边传递，不新增库边）；不依赖 ui_kit 与任何兄弟 module_*（settings 侧
# 只经 app 层桥读状态/发指令，不 include 本模块）。
#
# 编译期信息挂本 target（业务代码零平台宏）：DEVDESK_VERSION / DEVDESK_BUILD_TYPE
# 来自顶层 project()，平台名走 CMake 注入。
add_library(devdesk_module_mcp STATIC
    mcp_service.cpp
    mcp_session_store.cpp
    mcp_protocol.cpp
    mcp_http_handler.cpp
    mcp_tool_mirror.cpp               # need381：ITool→IMcpTool 适配层（镜像+薄适配器）
    mcp_tools_builtin.cpp
    html_to_markdown.cpp
    claude_mcp_config.cpp
    zcode_mcp_config.cpp
    omp_mcp_config.cpp
    dsh_mcp_config.cpp
    mcp_config_common.cpp              # 读-改-写编排（claude/zcode 产品名参数化，need:380 批C）
    mcp_page_module.cpp
)

devdesk_apply_warnings(devdesk_module_mcp)

target_include_directories(devdesk_module_mcp PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_link_libraries(devdesk_module_mcp PUBLIC
    devdesk_core
    devdesk_platform
)

target_compile_definitions(devdesk_module_mcp PRIVATE
    DEVDESK_VERSION="${PROJECT_VERSION}"
    DEVDESK_BUILD_TYPE="$<CONFIG>"
    DEVDESK_PLATFORM="${CMAKE_SYSTEM_NAME}"
)