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

// omp 用户级 MCP 配置。主目录取 HOME（同 zcodeConfigFile 口径）；
// 刻意不走 DEVDESK_DATA_ROOT / 覆盖 env——omp 按用户主目录定位，改了它读不到
fs::path ompConfigFile() {
    const char* home = std::getenv("HOME");
    fs::path base(home ? home : "");
    return base / ".omp" / "agent" / "mcp.json";
}

// dsh profile MCP 配置。dsh 主目录 = DSH_HOME 或 ~/.dsh（同 dsh CLI 口径）；
// profile 名取 DSH_PROFILE 或 desktop（dsh 默认 profile）
fs::path dshConfigFile() {
    fs::path base;
    if (const char* home = std::getenv("DSH_HOME")) {
        if (*home != '\0') base = fs::path(home);
    }
    if (base.empty()) {
        const char* home = std::getenv("HOME");
        base = fs::path(home ? home : "") / ".dsh";
    }
    const char* profile = std::getenv("DSH_PROFILE");
    const std::string name = (profile && *profile != '\0') ? profile : "desktop";
    return base / "profiles" / name / "cordis.patch.yml";
}

} // namespace core::paths
