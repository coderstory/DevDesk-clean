// src/module_wallpaper/core/fda_alert.h
// debt#276：完全磁盘访问（FDA）授权失效提示的**节流闸**（纯逻辑，零平台依赖）。
//
// 为什么需要闸：覆盖安装换二进制后 ad-hoc 签名身份变了，TCC 里旧授权条目对当前
// 副本失效（列表看着已授权、实际 EPERM）。启动探测命中一次就该提示一次——每帧
// 重探/每次进页重弹都会把「引导」变成骚扰。闸的语义 = 每次进程启动最多放行一次；
// 用户点「知道了」后要能关掉（由调用方把可见位清零，闸不再放行）。
//
// 探测为 false 不消耗令牌（否则一次未生效的探测会把机会烧掉，之后真失效就不再提示）。
#pragma once

namespace module::wallpaper {

class FdaAlertGate {
public:
    // detected = 探测判定 FDA 未生效。仅当 detected 且本次启动尚未放行过时返回 true，
    // 并消耗本次机会；其余情况恒 false（幂等，可每帧调用）。
    bool promptFor(bool detected) {
        if (!detected || !armed_) return false;
        armed_ = false;
        return true;
    }

    // 测试/重新武装用：生产只在对象构造时武装一次（= 每次进程启动一次）。
    void reset() { armed_ = true; }

    bool armed() const { return armed_; }

private:
    bool armed_ = true;
};

} // namespace module::wallpaper
