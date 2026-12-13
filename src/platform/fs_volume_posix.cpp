// POSIX 卷大小写敏感性：无卷属性 API，用 fs::equivalent 实测。
#include "fs_volume.h"

#include <string>
#include <system_error>

namespace platform::fs_volume {

bool caseInsensitive(const std::filesystem::path& p) {
    std::error_code ec;
    std::filesystem::path probe = p;
    for (int depth = 0; depth < 8 && !probe.empty(); ++depth) {
        if (std::filesystem::exists(probe, ec)) break;
        probe = probe.parent_path();
    }
    if (probe.empty() || ec) return false;
    const std::string s = probe.string();
    if (s.empty()) return false;
    std::string alt(s);
    for (char& c : alt) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        else if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (alt == s) return false;  // 全非 ASCII，异 casing 不可构造
    return std::filesystem::equivalent(probe, std::filesystem::path(alt), ec);
}

}  // namespace platform::fs_volume
