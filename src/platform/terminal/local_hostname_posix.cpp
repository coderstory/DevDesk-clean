// src/platform/terminal/local_hostname_posix.cpp
// POSIX 本机主机名查询（供 OSC 7 远端 host 校验使用；平台差异按文件拆分，禁 #ifdef）。
#include "platform/terminal/terminal_vterm_core.h"

#include <unistd.h>

#include <string>

namespace platform {

std::string localHostName() {
    char buf[256] = {};
    if (::gethostname(buf, sizeof(buf) - 1) != 0) {
        return {};
    }
    buf[sizeof(buf) - 1] = '\0';
    return std::string(buf);
}

}  // namespace platform
