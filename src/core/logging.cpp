#include "logging.h"
#include "time.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <system_error>

namespace core::log {

namespace {
    // 级别/控制台开关由 UI 线程写、代理 worker 线程读，用 atomic 消数据竞争
    std::atomic<Level> g_level{Level::Info};
    std::atomic<bool> g_console{false};
    std::ofstream g_file;
    std::filesystem::path g_filePath;   // addFileOutput 记下，供 clearFileOutput 清理
    std::mutex g_mutex;

    // 文本日志按大小轮转：超过阈值把当前文件改名 .1，旧的依次后移，最多留 2 份
    constexpr std::uintmax_t kRotateThresholdBytes = 8 * 1024 * 1024; // 8MB
    constexpr int kMaxRotatedFiles = 2;                               // .1 / .2

    std::string rotatedName(const std::filesystem::path& file, int index) {
        return file.string() + "." + std::to_string(index);
    }

    // 全用 error_code 版本（本仓库不抛异常）：轮转失败静默跳过，不影响日志功能
    void rotateIfTooLarge(const std::filesystem::path& file) {
        std::error_code ec;
        auto size = std::filesystem::file_size(file, ec);
        if (ec || size <= kRotateThresholdBytes) return;

        std::filesystem::remove(rotatedName(file, kMaxRotatedFiles), ec); // 最老一份丢弃
        for (int i = kMaxRotatedFiles - 1; i >= 1; --i) {
            std::filesystem::rename(rotatedName(file, i), rotatedName(file, i + 1), ec);
        }
        std::filesystem::rename(file, rotatedName(file, 1), ec);
    }

    std::string timestamp() {
        auto now = std::chrono::system_clock::now();
        auto time = std::chrono::system_clock::to_time_t(now);
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            now.time_since_epoch()).count() % 1000;
        std::tm tm;
        core::time::localTime(time, &tm);
        std::ostringstream oss;
        oss << std::put_time(&tm, "%Y-%m-%d %H:%M:%S")
            << '.' << std::setfill('0') << std::setw(3) << ms;
        return oss.str();
    }
}

void setLevel(Level level) { g_level.store(level); }
Level level() { return g_level.load(); }

void addFileOutput(const std::filesystem::path& file) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file.is_open()) g_file.close();
    rotateIfTooLarge(file); // 先关掉旧句柄再滚动（Windows 不允许改打开中的文件名）
    g_file.open(file, std::ios::app);
    g_filePath = file;
}

void clearFileOutput() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_filePath.empty()) return;
    if (g_file.is_open()) g_file.close();   // Windows 不允许删打开中的文件
    std::error_code ec;
    std::filesystem::remove(g_filePath, ec);
    for (int i = 1; i <= kMaxRotatedFiles; ++i) {
        std::filesystem::remove(rotatedName(g_filePath, i), ec);
    }
    g_file.open(g_filePath, std::ios::app);
}

void addConsoleOutput() {
    g_console.store(true);
}

void logMessage(Level level, const std::string& message, const char* file, int line) {
    if (static_cast<int>(level) < static_cast<int>(g_level.load())) return;

    std::lock_guard<std::mutex> lock(g_mutex);

    std::ostringstream oss;
    oss << "[" << timestamp() << "] [" << levelToString(level) << "] "
        << message;
    if (line > 0 && file && *file) {
        oss << " (" << file << ":" << line << ")";
    }
    oss << "\n";

    std::string line_out = oss.str();

    if (g_console.load()) {
        std::cout << line_out;
        std::cout.flush();
    }
    if (g_file.is_open()) {
        g_file << line_out;
        g_file.flush();
    }
}

} // namespace core::log