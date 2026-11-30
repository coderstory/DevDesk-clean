// src/module_terminal/terminal_quit_guard.h
// 终端会话的关窗/退出确认判定（纯函数，可单测）。
//
// bug512（老板 2026-11-29 报修）：判据必须是「shell 之下有程序在跑」，不是「shell 活着」。
// shell 一 spawn 成功就是 Running（哪怕只是空提示符），旧判据 state==Running 让零负载
// 会话天天弹确认。
//
// 三种边界口径（均已定，写入契约）：
//  - exec 替换 shell 自身（`exec vim`）：shell 进程号变成 vim 本体，没有子进程 →
//    **不拦**。这是刻意取舍：确认框的目的是「别丢掉正在跑的东西的输出」，此类前台
//    程序仍在终端里、关窗本就该由用户自己看着办；误报方向明确要避免。
//  - nohup 脱离（`nohup foo &`）：foo 仍是 shell 的子进程 → 拦。真·双 fork 守护化
//    （被 launchd 收养）后不再是后代 → 不拦（fail-open，同上）。
//  - 后台 job（`sleep 30 &`）：仍是 shell 的子进程 → 拦（关窗会带走它，属该提醒）。
// 拿不到 pid（平台未实现 / 会话已结束）/ 查询失败 → 一律 false（fail-open，不拦）。
#pragma once

#include "terminal_session_controller.h"

#include "platform/process_host.h"

namespace terminal {

// 仅状态层：Running。**不用于关窗确认**——它无法区分空提示符与真在跑程序。
// 保留给「跨标签批量关闭」这类只关心会话是否还活着的场景（need511 面在用）。
inline bool stateNeedsCloseConfirm(SessionState state) {
    return state == SessionState::Running;
}

// 关窗/退出确认的真实判据：Running **且** shell 之下有后代进程。
// 判不出（句柄空 / childPid=-1 / 平台无实现）→ false（不拦用户，与误报方向一致）。
inline bool stateNeedsCloseConfirm(const Session& s) {
    if (s.state != SessionState::Running) return false;
    if (s.handle == nullptr) return false;
    return platform::process_host::hasDescendantProcesses(s.handle->childPid());
}

inline bool anyRunningSession(const SessionController& c) {
    for (int i = 0; i < c.count(); ++i) {
        const Session* s = c.at(i);
        if (s != nullptr && stateNeedsCloseConfirm(*s)) return true;
    }
    return false;
}

inline int firstRunningSession(const SessionController& c) {
    for (int i = 0; i < c.count(); ++i) {
        const Session* s = c.at(i);
        if (s != nullptr && stateNeedsCloseConfirm(*s)) return i;
    }
    return -1;
}

// 应用退出守卫（app::setQuitGuard 组合入口；实现见 module_terminal.cpp）
bool terminalQuitGuard();

} // namespace terminal
