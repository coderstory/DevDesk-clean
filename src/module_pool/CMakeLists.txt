add_library(devdesk_module_pool STATIC
    pool_module.cpp
    pool_page.cpp
    pool_view_state.cpp
    pool_list_view.cpp
    pool_detail_view.cpp
    pool_overlays.cpp
    pool_form_state.cpp
    pool_dialog_view.cpp
    pool_tool_client.cpp
    pool_project_store.cpp
)

if(WIN32)
    target_sources(devdesk_module_pool PRIVATE pool_platform_win.cpp)
elseif(APPLE)
    target_sources(devdesk_module_pool PRIVATE pool_platform_macos.cpp)
else()
    target_sources(devdesk_module_pool PRIVATE pool_platform_macos.cpp)
endif()

devdesk_apply_warnings(devdesk_module_pool)

target_include_directories(devdesk_module_pool PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_link_libraries(devdesk_module_pool PUBLIC
    devdesk_core
    devdesk_platform
    devdesk_ui_kit
)