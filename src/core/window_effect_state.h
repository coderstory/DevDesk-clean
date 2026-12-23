// 当前窗口效果档位的进程内单值 + 整面铺色 alpha 映射（header-only，无新增 .cpp）。
// 为什么放 core：写者 = module_settings::applyWindowVisuals（settings_config.cpp），
// 读者 = app 层 sidebar（app_sidebar.cpp）与 module_about（about_module.cpp）的
// 磨砂底色按档带 alpha——module_* 之间不可互相依赖（模块 CMakeLists 隔离铁律），
// core 是双方公共下游。档位字符串与 module_settings/settings_config.h 的
// kWindowEffectOff/Translucent/Frosted 同值（test_settings 用后者喂本头锁同值防漂移）。
// 线程：仅 UI/主线程读写（applyWindowVisuals 与 compose 同线程），无锁。
#pragma once

#include "core/theme.h"

#include <string>

namespace core::window_effect_state {

// 档位单值存取：applyWindowVisuals 在启动恢复 / 切档 / 主题切换写入；默认 off（实色）。
// inline 函数内 static 跨 TU 单实例（C++ 语义保证）。
inline std::string& storage() {
    static std::string mode = "off";
    return mode;
}

inline void setCurrent(const std::string& mode) { storage() = mode; }

inline const std::string& current() { return storage(); }

// M-3（UAT2 一审）降级门控的回查缝：实际生效档位由 EUI-NEO 主循环在每次应用后
// 回写（app::activeWindowEffect，eui/app.h——请求 backdrop 材质（UAT6 起磨砂档
// 请求 Mica）而系统 < Win11 22621 时降级 Transparent/None），core 层不可见——
// app 装配段把 WindowEffect→档位串
// 的桥注入这里（main.cpp，同 module_toggle_bridge 的装配段注入模式）；测试可
// 注桩锁降级场景。未注入 = 无降级信息，按请求档取值（headless 单测默认路径，
// 行为同门控前）。线程：仅 UI/主线程读写。
using ActiveTierProvider = std::string (*)();
inline ActiveTierProvider& activeTierProviderSlot() {
    static ActiveTierProvider provider = nullptr;
    return provider;
}
inline void setActiveTierProvider(ActiveTierProvider provider) {
    activeTierProviderSlot() = provider;
}

// 档位 → 整面铺色（侧栏底 / about 页底）alpha：
// frosted=0.15 透 DWM backdrop、translucent=0.72 半透见壁纸、off/未知=1.0 实色。
// 与 settings_config 的 windowEffectAlpha（clearColor 窗口纱）不同层：那是窗口层，这是
// 页面内铺色层；两处取值各自独立，别合并推导。
inline float surfaceAlpha(const std::string& mode) {
    if (mode == "frosted") {
        // M-3 门控：frosted 的 0.15 依赖系统 DWM backdrop 真生效；不支持时
        // 主循环降级回写、active 回查与请求不一致 → 按 active 档取安全值
        // （translucent=0.72 半透 / off=1.0 实色），sidebar/about 回可读底色。
        // off/translucent 不门控：铺色不依赖 backdrop，且两档请求都是 None、
        // active 也区分不了它们。
        if (const ActiveTierProvider provider = activeTierProviderSlot()) {
            const std::string active = provider();
            if (active != "frosted") return surfaceAlpha(active);
        }
        return 0.15f;
    }
    // UAT6 真机两连（第 2 轮调值）：0.5→0.72（0.5 时亮壁纸下浅 tint 混底、正文
    // 对比度塌 4.22:1<4.5）。bug274 定标复核：窗口纱降 0.72 单层（winbg 退役）后
    // 铺色有效不透明度 1−0.28×0.72≈0.798，护栏复算两主题最紧 5.79:1（亮主题次要
    // 文字）≥4.5，本值维持不变（护栏：test_settings
    // settings_window_effect_contrast_guard）。
    if (mode == "translucent") return 0.72f;
    return 1.0f;
}

// 稳态去背景因子 [0,1]：0=窗底按当前档正常显示、1=稳态整窗透明。写者 = app 层
// logo 坍缩（动画 tick 逐帧 + enterLogoSteadyState/finishExpand）；读者 =
// settings applyWindowVisuals 与 app 层轻量 α 写口（只调制 clearColor，不重跑
// 档位/主题/材质链——动画每帧重挂材质不可接受）。放 core 同档位单值：app 与
// module_settings 互不直接依赖（模块隔离铁律）。baseWindowAlpha 由
// applyWindowVisuals 落当前档 baseα，轻量写口据此还原（磨砂/半透滑杆值不冲掉）。
// 线程：仅 UI/主线程读写（同 mode），无锁。
inline double& logoBgFadeStorage() {
    static double fade = 0.0;
    return fade;
}
inline double logoBgFade() { return logoBgFadeStorage(); }
inline void setLogoBgFade(double value) {
    logoBgFadeStorage() = value < 0.0 ? 0.0 : (value > 1.0 ? 1.0 : value);
}
inline float& baseWindowAlphaStorage() {
    static float alpha = 1.0f;
    return alpha;
}
inline float baseWindowAlpha() { return baseWindowAlphaStorage(); }
inline void setBaseWindowAlpha(float value) { baseWindowAlphaStorage() = value; }
// clearColor α 唯一调制公式 = 当前档 baseα × (1−logoBgFade)
inline float logoClearAlpha(float baseAlpha) {
    return baseAlpha * static_cast<float>(1.0 - logoBgFade());
}
// 主窗底色合成单一入口：主题背景 + α（settings applyWindowVisuals 的全局 base
// 与 app 层轻量 α 写口共用，免两处重复构造）
inline eui::Color themeBackgroundWithAlpha(float alpha) {
    const eui::Color& bg = core::theme::current().colors.background;
    return eui::Color{bg.r, bg.g, bg.b, alpha};
}

} // namespace core::window_effect_state
