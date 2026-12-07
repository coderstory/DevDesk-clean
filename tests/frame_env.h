// tests/frame_env.h
// 无头帧驱动：FocusEnv / MdLiveEnv / SpikeEnv 三合一。
// 原三份 body 逐字重复（core::dsl::Runtime rt + eui::Ui* ui + frame() 调
// rt.compose(pageId, 1600.0f, 1000.0f)），仅 pageId 不同（"mdfocus" /
// "mdlive" / "mdspike"）；pageId 不是装饰：state / 焦点 / 元素 id 都以
// pageId 起头做命名空间，换名等于换命名空间——合流必须保留调用方原 pageId
// 字面量。header-only（tests/ 已在 target_include_directories，零 CMake 改动）；
// 独立于 test_support.h：dsl_runtime.h 重，收它要扩张共享头 include 面，
// 故三合一放本头。
#pragma once

#include <core/dsl_runtime.h>    // core::dsl::Runtime（compose 帧末消费 requestFocus）
#include <core/module_interface.h> // ::core::Module（composePage 入参）
#include <eui/dsl_base.h>          // eui::Ui / eui::Screen

#include <memory>
#include <string>
#include <type_traits>
#include <utility>

namespace test_support {

// 无头基准画布：绝大多数用例用 1600x1000；layout 尺寸与物理窗口无关。
inline eui::Screen screen1600() {
    eui::Screen s;
    s.width = 1600.0f;
    s.height = 1000.0f;
    return s;
}

// 一帧「begin → compose → end → layout」：pageId 进命名空间，顺序不可交换
// （layout 必须在 end 之后；compose 内断言依赖元素已入索引）。
inline void composePage(::core::Module& mod, eui::Ui& ui,
                        const eui::Screen& screen, const char* pageId) {
    ui.begin(pageId);
    mod.compose(ui, screen);
    ui.end();
    ui.layout(screen.width, screen.height);
}

// 智能指针持有方（测试里绝大多数 mod 是 unique_ptr）
template <typename M>
inline void composePage(std::unique_ptr<M>& mod, eui::Ui& ui,
                        const eui::Screen& screen, const char* pageId) {
    composePage(*mod, ui, screen, pageId);
}

// 模块装配 + 启动两行合一：构造失败即抛（unique_ptr 空指针 deref 前必先有值），
// onStart 必须在首帧 compose 之前。
inline std::unique_ptr<::core::Module> startModule(::core::Module* (*create)()) {
    std::unique_ptr<::core::Module> mod(create());
    mod->onStart();
    return mod;
}

// 无头帧驱动：唯一入口是 Runtime::compose（requestFocus 的帧末消费端在
// Runtime::compose，plain Ui 不消费挂起请求）。pageId 恒定——state/焦点/
// 元素 id 都以 pageId 起头做命名空间，换名等于换命名空间。
struct HeadlessFrame {
    core::dsl::Runtime rt;
    eui::Ui* ui = nullptr;
    std::string pageId;
    explicit HeadlessFrame(std::string pageId) : pageId(std::move(pageId)) {}
    // body 返回 bool 时（内部用 DOCTEST_CHECK 断言，失败路径 return false），
    // 结果经本返回值透出：调用方必须 `DOCTEST_CHECK(f.frame(...))` 接住，
    // 否则帧内断言失败只提前结束本帧、用例照绿 = 假绿。void body 恒 true。
    template <typename Fn>
    bool frame(Fn&& body) {
        bool bodyOk = true;
        rt.compose(pageId, 1600.0f, 1000.0f,
                   [&](eui::Ui& u, const eui::Screen&) {
                       ui = &u;
                       if constexpr (std::is_void_v<
                                         std::invoke_result_t<Fn&, eui::Ui&>>) {
                           body(u);
                       } else {
                           bodyOk = static_cast<bool>(body(u));
                       }
                   });
        return bodyOk;
    }
};

} // namespace test_support