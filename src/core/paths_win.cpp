// Windows 平台实现：默认数据根 = %USERPROFILE%/DevDesk（非 %APPDATA%，理由见
// paths.h）；executableDir 用 GetModuleFileNameW（宽字符）取 exe 所在目录
#include "paths.h"

#include <windows.h>
#include <shlobj.h>

#include <cstdlib>
#include <string>

namespace fs = std::filesystem;

namespace core::paths {

namespace {

// UTF-16 → UTF-8（无 locale 依赖的 Windows API）；失败返回空串
std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(),
                                           static_cast<int>(w.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                        out.data(), needed, nullptr, nullptr);
    return out;
}

// 用户主目录唯一解析口（数据根 + 四宿主配置共用）：USERPROFILE 缺失/为空时
// 不能用空串拼路径——空 base 产出的是相对路径，四个宿主都会在 CWD 找不到配置
// 而全判未安装。依次回落 HOMEDRIVE+HOMEPATH、系统已知用户目录，保证绝对路径。
fs::path homeDir() {
    if (const char* profile = std::getenv("USERPROFILE")) {
        if (*profile != '\0') return fs::path(profile);
    }
    const char* drive = std::getenv("HOMEDRIVE");
    const char* path = std::getenv("HOMEPATH");
    if (drive != nullptr && *drive != '\0' && path != nullptr && *path != '\0') {
        return fs::path(std::string(drive) + path);
    }
    wchar_t buf[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROFILE, nullptr,
                                   SHGFP_TYPE_CURRENT, buf)) &&
        buf[0] != L'\0') {
        return fs::path(wideToUtf8(buf));
    }
    return {};
}

} // namespace

fs::path executableDir() {
    // GetModuleFileNameW 取宽字符路径（不经 ANSI 代码页，非 ASCII 安装路径不乱码），
    // 再转 UTF-8。缓冲不足时 API 返回 nSize（= 缓冲长度），故以 n == size 判定截断
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n =
            GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return {};  // 失败：返回空，不回退 cwd
        if (n < buf.size()) {
            buf.resize(n);
            break;
        }
        buf.resize(buf.size() * 2);
    }
    const std::string utf8 = wideToUtf8(buf);
    if (utf8.empty()) return {};
    const fs::path exe(utf8);
    if (!exe.has_parent_path()) return {};  // 无目录成分（异常形态）：按失败处理
    return exe.parent_path();
}

// 平台默认数据根（DEVDESK_DATA_ROOT 覆盖与优先级见 paths.h / paths.cpp；
// 业务代码不要直接调用）。刻意不用 %APPDATA%（隐藏惯例位置）/ HOME（Windows 未必有）
fs::path platformDefaultAppDataDir() {
    return homeDir() / "DevDesk";
}

fs::path claudeSettingsFile() {
    const fs::path overridePath = claudeConfigDirOverride();
    if (!overridePath.empty()) {
        return overridePath;
    }
    return homeDir() / ".claude" / "settings.json";
}

fs::path claudeConfigFile() {
    // 覆盖分支复用同一 env：override 返回 <env>/settings.json，取其父目录
    const fs::path overridePath = claudeConfigDirOverride();
    if (!overridePath.empty()) {
        return overridePath.parent_path() / ".claude.json";
    }
    return homeDir() / ".claude.json";
}

// need279：ZCode 全局配置，主目录经 homeDir()（同 platformDefaultAppDataDir 口径）；
// 刻意不走 DEVDESK_DATA_ROOT / 覆盖 env——ZCode 按用户主目录定位，改了它读不到
fs::path zcodeConfigFile() {
    return homeDir() / ".zcode" / "cli" / "config.json";
}

// need279 同族：omp 用户级 MCP 配置，主目录经 homeDir()；
// 刻意不走 DEVDESK_DATA_ROOT / 覆盖 env——omp 按用户主目录定位，改了它读不到
fs::path ompConfigFile() {
    return homeDir() / ".omp" / "agent" / "mcp.json";
}

// dsh profile MCP 配置。dsh 主目录 = DSH_HOME 或 <home>/.dsh；
// profile 名取 DSH_PROFILE 或 desktop（dsh 默认 profile）
fs::path dshConfigFile() {
    fs::path base;
    if (const char* home = std::getenv("DSH_HOME")) {
        if (*home != '\0') base = fs::path(home);
    }
    if (base.empty()) {
        base = homeDir() / ".dsh";
    }
    const char* profile = std::getenv("DSH_PROFILE");
    const std::string name = (profile && *profile != '\0') ? profile : "desktop";
    return base / "profiles" / name / "cordis.patch.yml";
}

fs::path claudeManagedSettingsFile() {
    return fs::path("C:/ProgramData/ClaudeCode/managed-settings.json");
}

} // namespace core::paths
