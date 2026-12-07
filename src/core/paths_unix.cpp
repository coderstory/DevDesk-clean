// macOS 与 POSIX 兜底共用的路径实现（两平台唯一差异 = executableDir / managed
// settings 落点，留在各自 _macos/_posix 文件；CMake 对 APPLE 与 else 两分支同时登记本文件）。
#include "paths.h"

#include <cstdlib>

namespace fs = std::filesystem;

namespace core::paths {

// 平台默认数据根（DEVDESK_DATA_ROOT 覆盖与优先级见 paths.h；业务代码不要直接调用）
fs::path platformDefaultAppDataDir() {
    // <主目录>/DevDesk —— 用 POSIX 惯例的 HOME，不硬编码 /Users/<名>，不用 cwd 兜底
    const char* home = std::getenv("HOME");
    fs::path base(home ? home : "");
    return base / "DevDesk";
}

fs::path claudeSettingsFile() {
    const fs::path overridePath = claudeConfigDirOverride();
    if (!overridePath.empty()) {
        return overridePath;
    }
    const char* home = std::getenv("HOME");
    fs::path base(home ? home : "");
    return base / ".claude" / "settings.json";
}

fs::path claudeConfigFile() {
    // 覆盖分支复用同一 env：override 返回 <env>/settings.json，取其父目录
    const fs::path overridePath = claudeConfigDirOverride();
    if (!overridePath.empty()) {
        return overridePath.parent_path() / ".claude.json";
    }
    const char* home = std::getenv("HOME");
    fs::path base(home ? home : "");
    return base / ".claude.json";
}

// ZCode 全局配置。主目录取 HOME（同 platformDefaultAppDataDir 口径）；
// 刻意不走 DEVDESK_DATA_ROOT / 覆盖 env——ZCode 按用户主目录定位，改了它读不到
fs::path zcodeConfigFile() {
    const char* home = std::getenv("HOME");
    fs::path base(home ? home : "");
    return base / ".zcode" / "cli" / "config.json";
}

} // namespace core::paths
