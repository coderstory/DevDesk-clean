// Windows 卷大小写敏感性：卷属性直读 FILE_ATTRIBUTE_CASE_SENSITIVE。
#include "fs_volume.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace platform::fs_volume {

bool caseInsensitive(const std::filesystem::path& p) {
    const std::filesystem::path root = p.root_path();
    const DWORD attr = ::GetFileAttributesW(root.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return false;
    return (attr & FILE_ATTRIBUTE_CASE_SENSITIVE) == 0;
}

}  // namespace platform::fs_volume
