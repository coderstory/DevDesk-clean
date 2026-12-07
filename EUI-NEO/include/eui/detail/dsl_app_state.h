// dsl_app_state.h —— app 运行时状态的独立访问头（2026-12-02 从 dsl_app_impl.h
// 抽出：测试/探针需要注入 contentScale 等状态但不应连带 impl.h 的全套 app::
// 函数定义（多 TU include 生成多份强符号=ODR 撞）。本头零函数定义负担：
// inline 单例访问器（C++17 跨 TU 唯一 static local）+ 纯数据结构。
#pragma once

namespace app::detail {

struct DslAppState {
    bool composed = false;
    bool iconApplied = false;
    bool started = false;
    float logicalWidth = 0.0f;
    float logicalHeight = 0.0f;
    // U1 尺度契约第一版：主窗口最近一次 update 的内容缩放系数
    //（物理 = 逻辑 * scale），app::contentScale() 的取值来源。
    float contentScale = 1.0f;
};

inline DslAppState& dslAppState() {
    static DslAppState state;
    return state;
}

} // namespace app::detail
