// src/platform/process_host.h
// 常驻子进程托管平台抽象（memcpp S2：telemem / llama-server 拉起与终止）。
// 与 process_runner（同步捕获式）的分工：本层拉起**长期常驻**进程——不接管道、不等待、
// 输出丢弃；生命周期由托管方显式 terminateTree。
// 接口缝 + 零纯逻辑：实现按平台拆（*_win / *_posix），业务代码零平台宏。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/result.h"

namespace platform::process_host {

// 拉起常驻子进程：脱离父进程独立存活（Windows CREATE_NO_WINDOW + 新进程组；
// POSIX double-fork + setsid），stdout/stderr 丢弃。返回工作进程 pid——POSIX
// double-fork 下是孙进程（父→中间→孙：中间进程由本层立即收尸不留 zombie，
// 孙进程过继给 launchd；详见 process_host_posix.cpp 头注释）。
// 历史教训：POSIX 侧禁止用全局 signal(SIGCHLD, SIG_IGN) 防僵尸——那会让
// exec_capture / process_runner 等 waitpid 调用方全部 ECHILD、退出码全丢。
// envPairs：追加环境项（"KEY=VALUE"），同名键覆盖继承值；空 = 纯继承。
// workingDir：空 = 继承父进程 cwd。启动失败返回 fail（含系统错误文本）。不抛异常。
core::Result<std::int64_t> spawnDetached(
    const std::vector<std::string>& argv,
    const std::vector<std::string>& envPairs,
    const std::string& workingDir);

// 终止进程树（子进程 + 其后代）。幂等：进程已不存在视为成功（ok）。
// Windows = taskkill /PID <pid> /T /F；POSIX = kill 进程组 SIGTERM。
core::Result<void> terminateTree(std::int64_t pid);

// pid 是否仍对应一个存活进程（不区分僵尸；仅探活用）
bool isAlive(std::int64_t pid);

// pid 之下是否存在后代进程（不含自身）。
// 用途：终端关闭确认判据（bug512）——shell 一 spawn 就活着，判「有没有在跑的程序」必须
// 落到「shell 之下有没有东西」，否则空提示符会话天天误报。
// **fail-open**：判不出（pid 非法 / 平台读不到 / 系统调用失败）一律返回 false = 不拦。
// 方向与 window_visibility 相反，理由：确认框误报比漏报更烦人（老板已明确报修误报）。
// POSIX=libproc（macOS）；Linux 等其它 POSIX 无实现 → 恒 false。Windows=Toolhelp 快照。
bool hasDescendantProcesses(std::int64_t pid);

} // namespace platform::process_host
