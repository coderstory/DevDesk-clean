// src/platform/terminal/local_hostname_win.cpp
// Windows 本机主机名查询（供 OSC 7 远端 host 校验使用；平台差异按文件拆分，禁 #ifdef）。
#include "platform/terminal/terminal_vterm_core.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <string>

namespace platform {

std::string localHostName() {
    char buf[256] = {};
    DWORD size = static_cast<DWORD>(sizeof(buf));
    if (!::GetComputerNameExA(ComputerNameDnsHostname, buf, &size) || size == 0) {
        size = static_cast<DWORD>(sizeof(buf));
        if (!::GetComputerNameA(buf, &size) || size == 0) {
            return {};
        }
    }
    return std::string(buf, size);
}

}  // namespace platform
