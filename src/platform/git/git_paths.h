// src/platform/git/git_paths.h
// fs::path ↔ UTF-8 转换（原 git_libgit2.h 迁出，libgit2 移除后仅剩这两个纯函数）。
//
// pathToUtf8 用 generic 形态：'/' 分隔与 git 输出路径同风格（native 形态在 Windows
// 是 '\'，直接与 git 回传路径比较会假性不等）。
// 入参喂系统 git / C API 必须是 UTF-8：窄字符串直接构造 fs::path 在 Windows 会按
// ACP 误读中文，必须走 char8_t 通道（C++20）。
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace platform::git {

inline std::string pathToUtf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.generic_u8string();
    return std::string(u8.begin(), u8.end());
}

inline std::filesystem::path utf8ToPath(std::string_view utf8) {
    const std::u8string u8(reinterpret_cast<const char8_t*>(utf8.data()),
                           reinterpret_cast<const char8_t*>(utf8.data() + utf8.size()));
    return std::filesystem::path(u8);
}

} // namespace platform::git
