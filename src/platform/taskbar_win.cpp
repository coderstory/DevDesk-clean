// Windows 任务栏按屏显示（need:31）：HKCU 的 Explorer\Advanced 键
// MMTaskbarEnabled/MMTaskbarMode 读写（DWORD），照 autostart_win.cpp 注入缝
// 模式；重启 explorer 接口只由用户确认后调用。
#include "taskbar.h"

#include "core/logging.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>  // 重启 explorer：进程快照

#include <string>

namespace platform::taskbar {

namespace {

constexpr wchar_t kAdvancedSubkey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
constexpr wchar_t kEnabledValueName[] = L"MMTaskbarEnabled";
constexpr wchar_t kModeValueName[] = L"MMTaskbarMode";

core::Result<DWORD> readDword(const wchar_t* name) {
    DWORD value = 0;
    DWORD size = sizeof(value);
    const LSTATUS st =
        RegGetValueW(HKEY_CURRENT_USER, kAdvancedSubkey, name,
                     RRF_RT_REG_DWORD, nullptr, &value, &size);
    if (st == ERROR_FILE_NOT_FOUND) {
        return core::Result<DWORD>::ok(0);  // 缺键 = Windows 默认
    }
    if (st != ERROR_SUCCESS) {
        return core::Result<DWORD>::fail(
            core::ErrorCode::Internal,
            "读任务栏注册表值失败 (RegGetValueW=" +
                std::to_string(static_cast<long>(st)) + ")");
    }
    return core::Result<DWORD>::ok(value);
}

core::Result<void> writeDword(HKEY key, const wchar_t* name, DWORD value) {
    const LSTATUS st =
        RegSetValueExW(key, name, 0, REG_DWORD,
                       reinterpret_cast<const BYTE*>(&value), sizeof(value));
    if (st != ERROR_SUCCESS) {
        return core::Result<void>::fail(
            core::ErrorCode::Internal,
            "写任务栏注册表值失败 (RegSetValueExW=" +
                std::to_string(static_cast<long>(st)) + ")");
    }
    return core::Result<void>::ok();
}

struct WinTaskbarOps final : public TaskbarOps {
    core::Result<TaskbarSettings> read() override {
        TaskbarSettings settings;
        const auto enabled = readDword(kEnabledValueName);
        if (enabled.isFail()) {
            return core::Result<TaskbarSettings>::fail(
                enabled.errorCode(), enabled.errorMessage());
        }
        settings.enabled = enabled.value() != 0;
        const auto mode = readDword(kModeValueName);
        if (mode.isFail()) {
            return core::Result<TaskbarSettings>::fail(
                mode.errorCode(), mode.errorMessage());
        }
        const int raw = static_cast<int>(mode.value());
        // 脏值（非 0/1/2）收敛默认 0；读取不造假，回读后由上层显示真值
        settings.mode = isValidMode(raw) ? raw : 0;
        return core::Result<TaskbarSettings>::ok(settings);
    }

    core::Result<void> write(const TaskbarSettings& settings) override {
        if (!isValidMode(settings.mode)) {
            return core::Result<void>::fail(
                core::ErrorCode::ValidationError,
                "任务栏模式非法：" + std::to_string(settings.mode));
        }
        HKEY key = nullptr;
        const LSTATUS opened =
            RegCreateKeyExW(HKEY_CURRENT_USER, kAdvancedSubkey, 0, nullptr, 0,
                            KEY_SET_VALUE, nullptr, &key, nullptr);
        if (opened != ERROR_SUCCESS) {
            return core::Result<void>::fail(
                core::ErrorCode::Internal,
                "打开任务栏注册表键失败 (RegCreateKeyExW=" +
                    std::to_string(static_cast<long>(opened)) + ")");
        }
        auto wrote = writeDword(key, kEnabledValueName,
                                settings.enabled ? 1u : 0u);
        if (wrote.isOk()) {
            wrote = writeDword(key, kModeValueName,
                               static_cast<DWORD>(settings.mode));
        }
        RegCloseKey(key);
        return wrote;
    }

    core::Result<void> restartExplorer() override {
        // 结束当前用户的 explorer.exe 后重新拉起（需用户确认后显式调用）
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) {
            return core::Result<void>::fail(
                core::ErrorCode::Internal, "枚举进程失败（explorer 未重启）");
        }
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        int terminated = 0;
        if (Process32FirstW(snapshot, &entry)) {
            do {
                if (_wcsicmp(entry.szExeFile, L"explorer.exe") == 0) {
                    HANDLE proc = OpenProcess(PROCESS_TERMINATE, FALSE,
                                              entry.th32ProcessID);
                    if (proc != nullptr) {
                        if (TerminateProcess(proc, 1)) ++terminated;
                        CloseHandle(proc);
                    }
                }
            } while (Process32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION procInfo{};
        wchar_t command[] = L"explorer.exe";
        if (CreateProcessW(nullptr, command, nullptr, nullptr, FALSE, 0,
                           nullptr, nullptr, &startup, &procInfo) == FALSE) {
            return core::Result<void>::fail(
                core::ErrorCode::Internal,
                "重新拉起 explorer.exe 失败（GetLastError=" +
                    std::to_string(static_cast<long>(GetLastError())) + "）");
        }
        CloseHandle(procInfo.hProcess);
        CloseHandle(procInfo.hThread);
        LOG_INFO("taskbar: 已请求重启资源管理器（结束 " +
                 std::to_string(terminated) + " 个 explorer.exe）");
        return core::Result<void>::ok();
    }
};

} // namespace

bool supported() { return true; }

std::unique_ptr<TaskbarOps> systemOps() {
    return std::make_unique<WinTaskbarOps>();
}

} // namespace platform::taskbar