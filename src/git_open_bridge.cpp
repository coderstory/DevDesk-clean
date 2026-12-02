// src/git_open_bridge.cpp — 终端→Git 打开目录桥实现缝。
#include "git_open_bridge.h"

namespace app::git_open {

namespace {
OpenRepoHandler g_openRepo = nullptr;
}  // namespace

void setHandler(OpenRepoHandler handler) { g_openRepo = handler; }

bool openRepo(const std::string& path) {
    if (g_openRepo == nullptr || path.empty()) return false;
    return g_openRepo(path);
}

} // namespace app::git_open
