// 终端设置的 Windows 选项表（need250 设计 §4.2①/④：字体/shell 选项按平台各写死一套）。
#include "terminal_settings.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>

namespace terminal {

namespace {
constexpr size_t kMaxSystemFontFamilies = 200;

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                                      nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n,
                        nullptr, nullptr);
    return s;
}

int CALLBACK collectFixedPitchFamily(const LOGFONTW* logFont, const TEXTMETRICW* metrics,
                                     DWORD, LPARAM lParam) {
    if (logFont == nullptr || metrics == nullptr) return 1;
    if (logFont->lfFaceName[0] == L'@') return 1;  // 竖排别名，不是可选族
    // TMPF_FIXED_PITCH 置位 = 变宽（历史命名反义），判定别改成 == TMPF_FIXED_PITCH
    if ((metrics->tmPitchAndFamily & TMPF_FIXED_PITCH) != 0) return 1;
    std::string name = wideToUtf8(logFont->lfFaceName);
    if (name.empty()) return 1;
    reinterpret_cast<std::vector<std::string>*>(lParam)->push_back(name);
    return 1;
}
} // namespace

std::vector<std::string> terminalFontOptionValues() {
    // 静态缓存：sanitize 每次存/读都会查表，枚举不能重复跑。
    static const std::vector<std::string> cached = [] {
        std::vector<std::string> families;
        const HDC dc = GetDC(nullptr);
        if (dc != nullptr) {
            LOGFONTW pattern = {};
            pattern.lfCharSet = DEFAULT_CHARSET;
            EnumFontFamiliesExW(dc, &pattern, collectFixedPitchFamily,
                                reinterpret_cast<LPARAM>(&families), 0);
            ReleaseDC(nullptr, dc);
        }
        // 枚举失败 / 空表 → 保留内置 4 项回退。
        if (families.empty()) {
            return std::vector<std::string>{"", "Cascadia Mono", "Consolas", "JetBrains Mono"};
        }
        std::sort(families.begin(), families.end());
        families.erase(std::unique(families.begin(), families.end()), families.end());
        if (families.size() > kMaxSystemFontFamilies) families.resize(kMaxSystemFontFamilies);
        families.insert(families.begin(), "");  // 首项恒 "" = 内置等宽
        return families;
    }();
    return cached;
}

std::vector<std::string> terminalShellOptionValues() {
    // 首项 "" = 平台默认（pwsh→powershell→COMSPEC 解析链在后端）
    return {"", "powershell", "cmd", "wsl"};
}

std::string terminalDefaultShellName() { return "pwsh"; }

// need#452：Windows 路径去重大小写不敏感（CompareStringOrdinal 语义比较，不做 locale 折叠）
bool startupDirPathEqual(const std::string& a, const std::string& b) {
    if (a == b) return true;
    const std::wstring wa = utf8ToWide(a);
    const std::wstring wb = utf8ToWide(b);
    if (wa.empty() || wb.empty()) return false;
    return CompareStringOrdinal(wa.c_str(), -1, wb.c_str(), -1, TRUE) == CSTR_EQUAL;
}

bool canEnterDirectory(const std::string& dir) {
    if (dir.empty()) return false;
    const std::wstring w = utf8ToWide(dir);
    if (w.empty()) return false;
    const DWORD attrs = GetFileAttributesW(w.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return false;
    }
    // FILE_LIST_DIRECTORY 打开即验证可列举；FILE_FLAG_BACKUP_SEMANTICS 才能开目录句柄。
    HANDLE h = CreateFileW(w.c_str(), FILE_LIST_DIRECTORY,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

} // namespace terminal
