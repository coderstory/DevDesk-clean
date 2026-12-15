// 网页终端明文通道自检（need#661）：零依赖、不起浏览器、不连产品——只验**生产头文件**
// 的协议常量与结构契约（网页访问卡与 /api/status 同口径）：
//   · WebAccessSnapshot 出厂态（running/port/configuredPort/bindState/addresses）
//   · TerminalSettingsPatch 空补丁 = 无字段变更（网页设置「只改一项」语义）
//   · WebBindState 枚举序（/api/status bindState 的 JSON 数字就是这个序）
// 为什么单独一条：E2E 需要真产品 + 浏览器；本自检给改协议者一个秒级、必红的钉子
// （枚举序或出厂态一改而前端/C++ 未同步，这里先红）。退出码 0 通过 / 1 失败。
#include "core/web_terminal_service.h"

#include <cstdio>
#include <string>

namespace {

int g_failed = 0;
void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) g_failed = 1;
}

}  // namespace

int main() {
    using core::TerminalSettingsPatch;
    using core::WebAccessSnapshot;
    using core::WebBindState;

    // 快照出厂态（网页访问卡与 /api/status 同一结构；未运行 = 端口 0 / Stopped）
    WebAccessSnapshot idle;
    check(!idle.running, "snapshot.running 出厂 false");
    check(idle.port == 0, "snapshot.port 出厂 0");
    check(idle.configuredPort == 0, "snapshot.configuredPort 出厂 0");
    check(idle.bindState == WebBindState::Stopped, "snapshot.bindState 出厂 Stopped");
    check(idle.addresses.empty(), "snapshot.addresses 出厂空（服务快照才填局域网地址）");
    check(idle.error.empty(), "snapshot.error 出厂空");

    // 设置补丁契约：空 = 无字段变更；逐项可独立设置（网页设置页每次只提交一项）
    TerminalSettingsPatch emptyPatch;
    check(!emptyPatch.fontFamily && !emptyPatch.fontSize && !emptyPatch.colorMode &&
              !emptyPatch.palette && !emptyPatch.shell && !emptyPatch.startupDir &&
              !emptyPatch.webPort,
          "settings patch 空 = 无字段变更");
    TerminalSettingsPatch one;
    one.fontFamily = "system";
    check(one.fontFamily && !one.fontSize && !one.webPort, "settings patch 单项独立");

    // bindState 枚举序 = /api/status 的 JSON 数字（Stopped/Listening/Error/Stopping）
    check(static_cast<int>(WebBindState::Stopped) == 0 &&
              static_cast<int>(WebBindState::Listening) == 1 &&
              static_cast<int>(WebBindState::Error) == 2 &&
              static_cast<int>(WebBindState::Stopping) == 3,
          "bindState 枚举序 0..3（/api/status bindState 数字同源）");

    if (g_failed == 0) std::printf("E2E_CONTRACT_OK\n");
    return g_failed;
}
