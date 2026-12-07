// 其他平台（Linux 等）实现：默认数据根 = ~/DevDesk（非 XDG 的
// ~/.local/share/DevDesk，理由见 paths.h）；executableDir 取 /proc/self/exe 所在目录
#include "paths.h"

#include <unistd.h>

#include <cstdlib>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace core::paths {

fs::path executableDir() {
    // /proc/self/exe 是指向可执行文件的符号链接，readlink 得到真实路径。
    // 截断时返回值 == 缓冲长度，此时翻倍重试（上界 64 KiB 防病态循环）。
    // 平台无 /proc 或无权限时返回空，不回退 cwd
    std::vector<char> buf(1024);
    for (;;) {
        const ssize_t n = ::readlink("/proc/self/exe", buf.data(), buf.size());
        if (n < 0) return {};  // 失败：返回空，不回退 cwd
        if (static_cast<std::size_t>(n) < buf.size()) {
            const fs::path exe(std::string(buf.data(), static_cast<std::size_t>(n)));
            if (!exe.has_parent_path()) return {};
            return exe.parent_path();
        }
        if (buf.size() >= 64 * 1024) return {};
        buf.resize(buf.size() * 2);
    }
}

fs::path claudeManagedSettingsFile() {
    return fs::path("/etc/claude-code/managed-settings.json");
}

} // namespace core::paths
