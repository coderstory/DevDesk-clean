#include "pool_project_store.h"

#include "core/atomic_write.h"
#include "core/logging.h"
#include "core/paths.h"
#include "platform/git/git_paths.h"
#include "platform/json.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <system_error>

namespace module::pool {

namespace {

namespace fs = std::filesystem;
constexpr const char* kKeyLastProject = "lastProjectPath";
constexpr const char* kKeyRecentProjects = "recentProjects";

std::string trimAscii(const std::string& s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

bool readFile(const fs::path& file, std::string& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in.good()) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return in.good() || in.eof();
}

} // namespace

ResolveResult resolvePoolDb(const std::string& projectRoot) {
    ResolveResult out;
    std::error_code ec;
    fs::path root = fs::absolute(platform::git::utf8ToPath(projectRoot), ec);
    if (ec) root = platform::git::utf8ToPath(projectRoot);
    root = root.lexically_normal();
    if (!fs::is_directory(root, ec)) {
        out.fail = LocalFailKind::DirMissing;
        return out;
    }

    fs::path poolDir = root / "docs" / "pool";
    const fs::path cfg = root / ".claude" / "devflow.json";
    if (fs::is_regular_file(cfg, ec)) {
        std::string text;
        if (readFile(cfg, text)) {
            auto parsed = platform::json::parse(text);
            if (parsed.isOk() && parsed.value().isObject()) {
                const auto obj = parsed.value().asObject();
                if (auto v = platform::json::getIfString(obj, "poolDir")) {
                    const std::string trimmed = trimAscii(*v);
                    if (!trimmed.empty()) {
                        const fs::path p = platform::git::utf8ToPath(trimmed);
                        poolDir = p.is_absolute() ? p : (root / p);
                    }
                }
            }
        }
    }

    const fs::path db = (poolDir / "pool.db").lexically_normal();
    if (!fs::is_regular_file(db, ec)) {
        out.fail = LocalFailKind::DbMissing;
        return out;
    }
    // 可读校验：库文件可打开 + 池目录可枚举（权限不足时判 NoPermission）。
    {
        std::ifstream in(db, std::ios::binary);
        if (!in.good()) {
            out.fail = LocalFailKind::NoPermission;
            return out;
        }
    }
    {
        std::error_code dirEc;
        fs::directory_iterator it(poolDir, dirEc);
        if (dirEc) {
            out.fail = LocalFailKind::NoPermission;
            return out;
        }
    }
    out.dbPath = platform::git::pathToUtf8(db);
    return out;
}

std::string normalizeProjectKey(const std::string& path) {
    fs::path p = platform::git::utf8ToPath(path).lexically_normal();
    std::string s = platform::git::pathToUtf8(p);
    while (s.size() > 1 && s.back() == '/') s.pop_back();
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

fs::path poolManagerFile() {
    return ::core::paths::appDataDir() / "pool_manager.json";
}

PoolProjectMemory loadProjectMemory() {
    PoolProjectMemory out;
    std::error_code ec;
    const fs::path file = poolManagerFile();
    if (!fs::exists(file, ec)) return out;
    std::string text;
    if (!readFile(file, text)) {
        LOG_WARN("PoolProjectStore: pool_manager.json 不可读（按空记忆处理）");
        return out;
    }
    auto parsed = platform::json::parse(text);
    if (parsed.isFail() || !parsed.value().isObject()) {
        LOG_WARN("PoolProjectStore: pool_manager.json 损坏（按空记忆处理）");
        return out;
    }
    const auto obj = parsed.value().asObject();
    if (auto v = platform::json::getIfString(obj, kKeyLastProject)) {
        out.lastProjectPath = *v;
    }
    if (obj.has(kKeyRecentProjects)) {
        const auto arr = obj.get(kKeyRecentProjects);
        if (arr.isArray()) {
            for (int i = 0; i < arr.size(); ++i) {
                const auto item = arr[i];
                if (item.isString()) out.recentProjects.push_back(item.asString());
            }
        }
    }
    return out;
}

core::Result<void> saveProjectMemory(const PoolProjectMemory& memory) {
    platform::json::JsonObject obj;
    obj.set(kKeyLastProject, platform::json::makeString(memory.lastProjectPath));
    obj.set(kKeyRecentProjects, platform::json::makeStringArray(memory.recentProjects));
    auto text = platform::json::stringify(platform::json::JsonValue(obj), true);
    if (text.isFail()) {
        LOG_WARN("PoolProjectStore: 序列化 pool_manager.json 失败：" + text.errorMessage());
        return core::propagate<void>(text);
    }
    const fs::path file = poolManagerFile();
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    return ::core::atomicWriteFile(file, text.value(), "pool_manager.json");
}

PoolProjectMemory addRecentProject(PoolProjectMemory memory, const std::string& projectPath) {
    memory.lastProjectPath = projectPath;
    const std::string key = normalizeProjectKey(projectPath);
    auto& recent = memory.recentProjects;
    recent.erase(std::remove_if(recent.begin(), recent.end(),
                                [&](const std::string& p) {
                                    return normalizeProjectKey(p) == key;
                                }),
                 recent.end());
    recent.insert(recent.begin(), projectPath);
    if (recent.size() > kMaxRecentProjects) recent.resize(kMaxRecentProjects);
    return memory;
}

core::Result<void> recordProjectOpened(const std::string& projectPath) {
    PoolProjectMemory memory = loadProjectMemory();
    memory = addRecentProject(memory, projectPath);
    return saveProjectMemory(memory);
}

size_t cleanupUnavailableProjects(PoolProjectMemory& memory,
                                  const std::set<std::string>& unavailableKeys) {
    auto& recent = memory.recentProjects;
    const size_t before = recent.size();
    recent.erase(std::remove_if(recent.begin(), recent.end(),
                                [&](const std::string& p) {
                                    return unavailableKeys.count(normalizeProjectKey(p)) > 0;
                                }),
                 recent.end());
    const size_t removed = before - recent.size();
    if (!memory.lastProjectPath.empty() &&
        unavailableKeys.count(normalizeProjectKey(memory.lastProjectPath)) > 0) {
        memory.lastProjectPath.clear();
    }
    return removed;
}

} // namespace module::pool