// src/git_open_bridge.h
// 终端 → Git 模块打开仓库桥：函数指针缝 + 默认桩（与 terminal_fullscreen_bridge 同构）。
// module_terminal 仅经此桥请求切到 Git 模块并打开目录，不 include module_git；
// 实现 TU 只依赖标准库，tests / probe / ui_driver 链接时不产生模块边。
// 真实现由 main.cpp 装配段注入（navigateTo Git + GitModule::openRepo）。
#pragma once

#include <string>
#include <type_traits>

namespace app::git_open {

using OpenRepoHandler = bool (*)(const std::string& path);

// 传 nullptr = 恢复默认桩（未装配 / 路径空 / Git 模块未注册 → 返回 false）。
void setHandler(OpenRepoHandler handler);
bool openRepo(const std::string& path);

} // namespace app::git_open

static_assert(std::is_same_v<decltype(&app::git_open::setHandler),
                             void (*)(app::git_open::OpenRepoHandler)>,
              "git_open_bridge: setHandler 签名漂移");
static_assert(std::is_same_v<decltype(&app::git_open::openRepo),
                             app::git_open::OpenRepoHandler>,
              "git_open_bridge: openRepo 签名漂移");
