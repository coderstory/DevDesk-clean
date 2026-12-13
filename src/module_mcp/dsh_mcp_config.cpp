// dsh 全局 MCP 配置读写实现。cordis.patch.yml 顶层数组项级增删改（不解析内部
// YAML），匹配 id=devdesk 的项整块替换。
#include "dsh_mcp_config.h"

#include "mcp_config_common.h"

#include "core/atomic_write.h"
#include "core/fs_text.h"

#include <functional>
#include <cstddef>   // std::size_t / std::ptrdiff_t（check-std-includes：不靠传递包含）
#include <system_error>
#include <vector>
#include <utility>   // std::move（check-std-includes：不靠传递包含）

namespace module::mcp::dsh {
namespace {

const char* kConfigLabel = "cordis.patch.yml";

std::string rtrim(const std::string& s) {
    std::size_t e = s.size();
    while (e > 0 && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r')) --e;
    return s.substr(0, e);
}

std::string trim(const std::string& s) {
    std::size_t b = 0;
    std::size_t e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r')) --e;
    return s.substr(b, e - b);
}

bool isItemStart(const std::string& line) {
    if (line.size() < 2 || line[0] != '-') return false;
    return line[1] == ' ' || line[1] == '\t';
}

// 行尾注释（# 前须为空白；url 值内 # 属 fragment，devdesk 行 url 无 #）
std::string stripComment(const std::string& line) {
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '#' && (i == 0 || line[i - 1] == ' ' || line[i - 1] == '\t')) {
            return rtrim(line.substr(0, i));
        }
    }
    return line;
}

std::string unquote(std::string val) {
    if (val.size() >= 2 && (val.front() == '"' || val.front() == '\'')) {
        if (val.back() == val.front()) return val.substr(1, val.size() - 2);
    }
    return val;
}

// 项首行是否声明本 id（"- id: devdesk"；容忍 "- id:devdesk" 与引号）
bool itemDeclaresId(const std::string& firstLine) {
    std::string body = trim(firstLine.substr(1));
    if (body.rfind("id:", 0) != 0) return false;
    return unquote(trim(body.substr(3))) == kServerName;
}

// 项内 config.url 值（缺 url 键 / 无值 = 空串）
std::string itemUrl(const std::vector<std::string>& itemLines) {
    for (const std::string& raw : itemLines) {
        const std::string line = stripComment(raw);
        const std::size_t pos = line.find("url:");
        if (pos == std::string::npos) continue;
        return unquote(trim(line.substr(pos + 4)));
    }
    return {};
}

std::string makeServerItem(const std::string& url) {
    std::string out;
    out += "- id: ";
    out += kServerName;
    out += "\n  name: ";
    out += kMcpClientName;
    out += "\n  config:\n    serverName: ";
    out += kServerName;
    out += "\n    transport: streamable-http\n    url: ";
    out += url;
    out += "\n    failOnStartupError: true\n";
    return out;
}

// 顶层数组项列表：每项 = 首行 + 其后缩进行；首项前注释/空行并入首项（保持原位）。
// 无 "- " 项 = 非 loader patch 数组 → fail（防误改自由形态 YAML）。
core::Result<std::vector<std::vector<std::string>>> parseItems(
    const std::string& yamlText) {
    std::vector<std::vector<std::string>> items;
    std::vector<std::string> head;
    std::vector<std::string>* cur = &head;
    bool sawItem = false;
    std::size_t pos = 0;
    while (pos < yamlText.size()) {
        const std::size_t nl = yamlText.find('\n', pos);
        const std::string line = (nl == std::string::npos)
                                     ? yamlText.substr(pos)
                                     : yamlText.substr(pos, nl - pos);
        if (isItemStart(line)) {
            items.emplace_back();
            cur = &items.back();
            sawItem = true;
        }
        cur->push_back(line);
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    if (!sawItem) {
        return core::Result<std::vector<std::vector<std::string>>>::fail(
            core::ErrorCode::JsonParseError,
            std::string(kConfigLabel) + " 顶层非 loader patch 数组（无 \"- \" 项）");
    }
    if (!head.empty()) {
        std::vector<std::string> merged = head;
        merged.insert(merged.end(), items.front().begin(), items.front().end());
        items.front() = std::move(merged);
    }
    return core::Result<std::vector<std::vector<std::string>>>::ok(std::move(items));
}

std::size_t findServerItem(const std::vector<std::vector<std::string>>& items) {
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (!items[i].empty() && itemDeclaresId(items[i].front())) return i;
    }
    return items.size();
}

std::string joinItems(const std::vector<std::vector<std::string>>& items) {
    std::string out;
    for (const auto& item : items) {
        for (const std::string& line : item) {
            out += line;
            if (!line.empty()) out += '\n';
        }
    }
    return out;
}

std::vector<std::vector<std::string>> splitLines(const std::string& text) {
    std::vector<std::vector<std::string>> out;
    out.emplace_back();
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::string line = (nl == std::string::npos)
                                     ? text.substr(pos)
                                     : text.substr(pos, nl - pos);
        out.back().push_back(line);
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return out;
}

}  // namespace

ConfigState readConfigState(const std::filesystem::path& file) {
    ConfigState st;
    std::error_code ec;
    st.profileDirPresent = std::filesystem::is_directory(file.parent_path(), ec);
    ec.clear();
    st.filePresent = std::filesystem::exists(file, ec) && !ec;
    if (!st.filePresent) return st;
    bool readFailed = false;
    const std::string text = core::readTextFile(file, &readFailed);
    if (readFailed) {
        st.error = "读取 " + file.string() + " 失败";
        return st;
    }
    const auto items = parseItems(text);
    if (items.isFail()) {
        st.error = items.errorMessage();
        return st;
    }
    const std::size_t idx = findServerItem(items.value());
    if (idx < items.value().size()) {
        st.installed = true;
        st.installedUrl = itemUrl(items.value()[idx]);
    }
    return st;
}

core::Result<std::string> applyServerEntry(const std::string& yamlText,
                                           const std::string& url,
                                           bool* changed) {
    if (changed != nullptr) *changed = false;
    auto items = parseItems(yamlText);
    if (items.isFail()) return core::propagate<std::string>(items);
    auto& list = items.value();
    const std::size_t idx = findServerItem(list);
    if (idx < list.size()) {
        const std::string existing = itemUrl(list[idx]);
        if (existing == url) {
            return core::Result<std::string>::ok(yamlText);  // 幂等 no-op
        }
        return core::Result<std::string>::fail(
            core::ErrorCode::Conflict,
            "dsh 配置已有同名 devdesk 条目且地址不同（" +
                (existing.empty() ? std::string("缺少 url") : existing) +
                "），不覆盖；请先在 dsh 配置中移除该条目后再安装");
    }
    list.push_back(splitLines(makeServerItem(url)).front());
    if (changed != nullptr) *changed = true;
    return core::Result<std::string>::ok(joinItems(list));
}

core::Result<std::string> removeServerEntry(const std::string& yamlText,
                                            bool* changed) {
    if (changed != nullptr) *changed = false;
    auto items = parseItems(yamlText);
    if (items.isFail()) return core::propagate<std::string>(items);
    auto& list = items.value();
    const std::size_t idx = findServerItem(list);
    if (idx >= list.size()) {
        return core::Result<std::string>::ok(yamlText);  // 本就没有
    }
    list.erase(list.begin() + static_cast<std::ptrdiff_t>(idx));
    if (changed != nullptr) *changed = true;
    return core::Result<std::string>::ok(joinItems(list));
}

std::filesystem::path backupFile(const std::filesystem::path& file) {
    return config_common::backupFile(file);
}

core::Result<void> installServerFile(const std::filesystem::path& file,
                                     const std::string& url) {
    std::error_code ec;
    if (!std::filesystem::is_directory(file.parent_path(), ec)) {
        return core::Result<void>::fail(
            core::ErrorCode::FileNotFound,
            "未检测到 dsh（" + file.parent_path().string() + " 目录不存在）");
    }
    if (!std::filesystem::exists(file, ec) || ec) {
        return core::atomicWriteFile(file, makeServerItem(url), "dsh MCP 配置");
    }
    return config_common::rewriteExisting(
        file,
        [&url](const std::string& text, bool* changed) {
            return applyServerEntry(text, url, changed);
        },
        "dsh MCP 配置", "dsh");
}

core::Result<void> removeServerFile(const std::filesystem::path& file) {
    return config_common::rewriteExisting(
        file,
        [](const std::string& text, bool* changed) {
            return removeServerEntry(text, changed);
        },
        "dsh MCP 配置还原", "dsh");
}

}  // namespace module::mcp::dsh
