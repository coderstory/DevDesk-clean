// Router：模块列表只读访问、compose 只渲染当前页、跨模块跳转负载的设/取/一次性消费。
// core 只派发不绘制：compose 的空态兜底回调由 app 层注入，core 侧没有兜底 UI 代码
#include "doctest.h"
#include "test_support.h"   // pressShortcut 的修饰位口径与生产同源
#include "core/module_interface.h"
#include "core/router.h"
#include "core/ui_geometry.h"

#include <eui/dsl_text.h>

#include <limits>

namespace {

class StubModule : public ::core::Module {
public:
    StubModule(::core::PageId page, std::string name)
        : page_(page), name_(std::move(name)) {}
    ::core::PageId pageId() const override { return page_; }
    std::string displayName() const override { return name_; }
    std::string iconGlyph() const override { return "•"; }
    void compose(eui::Ui& ui, const eui::Screen&) override {
        ui.text("stub." + name_).text(name_).size(120.0f, 20.0f).build();
    }

private:
    ::core::PageId page_;
    std::string name_;
};

} // namespace

REGISTER_TEST(router_modules_lists_registered, "router: modules() exposes registered modules read-only", {
    ::core::Router router;
    StubModule home(::core::PageId::Home, "home");
    StubModule settings(::core::PageId::Settings, "settings");
    router.registerModule(&home);
    router.registerModule(&settings);

    const auto& mods = router.modules();
    DOCTEST_CHECK_EQ(mods.size(), static_cast<size_t>(2));
    DOCTEST_CHECK_EQ(mods[0]->displayName(), std::string("home"));
    DOCTEST_CHECK(mods[1]->pageId() == ::core::PageId::Settings);
    DOCTEST_CHECK(mods[0] == &home);
    return true;
})

REGISTER_TEST(router_compose_renders_current_page_only, "router: compose renders current page only", {
    ::core::Router router;
    StubModule home(::core::PageId::Home, "home");
    StubModule todo(::core::PageId::Todo, "todo");
    router.registerModule(&home);
    router.registerModule(&todo);

    eui::Screen screen;
    screen.width = 800.0f;
    screen.height = 600.0f;
    eui::Ui ui;

    ui.begin("t1");
    router.compose(ui, screen);
    ui.end();
    DOCTEST_CHECK(ui.find("stub.home") != nullptr);
    DOCTEST_CHECK(ui.find("stub.todo") == nullptr);

    router.navigateTo(::core::PageId::Todo);
    ui.begin("t2");
    router.compose(ui, screen);
    ui.end();
    DOCTEST_CHECK(ui.find("stub.todo") != nullptr);
    DOCTEST_CHECK(ui.find("stub.home") == nullptr);
    return true;
})

// 当前页无对应模块时 core 不自行绘制，改调 app 层注入的回调（生产注入点 =
// app_assembly.cpp 装配段）；未注入则不画、不崩

REGISTER_TEST(router_compose_calls_injected_fallback,
              "router: 当前页无模块 → 调 app 层注入的兜底回调（只在不匹配时）", {
    core::Router r;
    int calls = 0;
    r.setFallbackCompose([&calls](eui::Ui& ui, const eui::Screen&) {
        ++calls;
        ui.text("test.fallback").text("无页面").build();
    });

    eui::Screen screen;
    screen.width = 800.0f;
    screen.height = 600.0f;
    eui::Ui ui;

    ui.begin("f1");
    r.compose(ui, screen);
    ui.end();
    DOCTEST_CHECK_EQ(calls, 1);
    DOCTEST_CHECK(ui.find("test.fallback") != nullptr);

    StubModule home(core::PageId::Home, "home");
    r.registerModule(&home);
    ui.begin("f2");
    r.compose(ui, screen);
    ui.end();
    DOCTEST_CHECK_EQ(calls, 1);
    DOCTEST_CHECK(ui.find("stub.home") != nullptr);
    return true;
})

REGISTER_TEST(router_compose_without_fallback_degrades_silently,
              "router: 未注入兜底 → 不绘制不崩（保持静默降级语义）", {
    core::Router r;
    eui::Screen screen;
    screen.width = 800.0f;
    screen.height = 600.0f;
    eui::Ui ui;

    ui.begin("n1");
    r.compose(ui, screen);  // 不崩
    ui.end();
    // core 侧不再画任何东西：app 层占位 id "empty" 在本帧不存在
    DOCTEST_CHECK(ui.find("empty") == nullptr);
    return true;
})

// 负载语义一张表：默认无负载 / 设取 / 一次性消费 / 页面隔离 / 纯导航保留 / 覆盖。
// 每行独立构造 Router（模块注册是前置，navigateTo 会校验目标页已注册）。
REGISTER_TEST(router_payload_semantics,
              "router: 负载 设/取/一次性/隔离/保留/覆盖", {
    struct Case {
        core::PageId page;
        const char* payload;          // nullptr = 无负载导航
        const char* expectConsumed;   // 该页最终取到的负载（"" = 空）
        bool assertCurrentPage;       // 原用例是否断言 currentPage
    };
    const Case cases[] = {
        {core::PageId::Markdown, nullptr, "", true},
        {core::PageId::Markdown, "open:notes/a.md", "open:notes/a.md", false},
    };

    for (const Case& c : cases) {
        core::Router r;
        StubModule md(core::PageId::Markdown, "md");
        r.registerModule(&md);
        if (c.payload) {
            r.navigateTo(c.page, c.payload);
        } else {
            r.navigateTo(c.page);
        }
        if (c.assertCurrentPage) DOCTEST_CHECK_EQ(r.currentPage(), c.page);
        DOCTEST_CHECK_EQ(r.consumePendingPayload(c.page), std::string(c.expectConsumed));
    }

    // 一次性消费：compose 每帧都调，不能重复触发同一个负载
    {
        core::Router r;
        StubModule todo(core::PageId::Todo, "todo");
        r.registerModule(&todo);
        r.navigateTo(core::PageId::Todo, "action:new_task");
        DOCTEST_CHECK_EQ(r.consumePendingPayload(core::PageId::Todo),
                         std::string("action:new_task"));
        DOCTEST_CHECK(r.consumePendingPayload(core::PageId::Todo).empty());
    }

    // 页面隔离：别页取不走，且不清掉本页挂起的负载
    {
        core::Router r;
        StubModule md(core::PageId::Markdown, "md");
        r.registerModule(&md);
        r.navigateTo(core::PageId::Markdown, "action:new_note");
        DOCTEST_CHECK(r.consumePendingPayload(core::PageId::Todo).empty());
        DOCTEST_CHECK(r.consumePendingPayload(core::PageId::Home).empty());
        DOCTEST_CHECK_EQ(r.consumePendingPayload(core::PageId::Markdown),
                         std::string("action:new_note"));
    }

    // 纯导航不清已挂起负载
    {
        core::Router r;
        StubModule md(core::PageId::Markdown, "md");
        StubModule home(core::PageId::Home, "home");
        r.registerModule(&md);
        r.registerModule(&home);
        r.navigateTo(core::PageId::Markdown, "open:x.md");
        r.navigateTo(core::PageId::Home);
        r.navigateTo(core::PageId::Markdown);
        DOCTEST_CHECK_EQ(r.consumePendingPayload(core::PageId::Markdown),
                         std::string("open:x.md"));
    }

    // 新负载覆盖旧负载
    {
        core::Router r;
        StubModule md(core::PageId::Markdown, "md");
        r.registerModule(&md);
        r.navigateTo(core::PageId::Markdown, "open:old.md");
        r.navigateTo(core::PageId::Markdown, "open:new.md");
        DOCTEST_CHECK_EQ(r.consumePendingPayload(core::PageId::Markdown),
                         std::string("open:new.md"));
    }

    // 目标页未注册：导航回退 Home 且负载整体作废（不得留在任何页）
    {
        core::Router r;
        StubModule home(core::PageId::Home, "home");
        r.registerModule(&home);
        r.navigateTo(core::PageId::Markdown, "open:x.md");
        DOCTEST_CHECK_EQ(r.currentPage(), core::PageId::Home);
        DOCTEST_CHECK(r.consumePendingPayload(core::PageId::Home).empty());
        DOCTEST_CHECK(r.consumePendingPayload(core::PageId::Markdown).empty());
    }
    return true;
})

// dispatchKeyEvent 把焦点元素没消费的按键派给当前页模块；模块返回 true = 已消费。
// 非当前页模块收不到，Module::onKeyEvent 的默认实现返回 false

namespace {

class KeyStubModule : public ::core::Module {
public:
    KeyStubModule(::core::PageId page, std::string name)
        : page_(page), name_(std::move(name)) {}
    ::core::PageId pageId() const override { return page_; }
    std::string displayName() const override { return name_; }
    std::string iconGlyph() const override { return "•"; }
    void compose(eui::Ui& ui, const eui::Screen&) override {
        ui.text("stub." + name_).text(name_).size(120.0f, 20.0f).build();
    }
    bool onKeyEvent(const eui::KeyEvent& key) override {
        lastKey_ = key.key;
        return consume_;
    }
    ::eui::InputKey lastKey_ = ::eui::InputKey::Unknown;
    bool consume_ = false;

private:
    ::core::PageId page_;
    std::string name_;
};

} // namespace

REGISTER_TEST(router_dispatch_key_event, "router: dispatchKeyEvent 派发到当前页模块", {
    ::core::Router router;
    KeyStubModule md(::core::PageId::Markdown, "md");
    StubModule home(::core::PageId::Home, "home");
    router.registerModule(&md);
    router.registerModule(&home);

    eui::KeyEvent key = test_support::pressShortcut(eui::InputKey::P, /*shift=*/true);

    // 默认 current_=Home，而 Home 模块没覆盖 onKeyEvent，走默认的 false
    DOCTEST_CHECK(!router.dispatchKeyEvent(key));
    DOCTEST_CHECK(md.lastKey_ == ::eui::InputKey::Unknown);

    router.navigateTo(::core::PageId::Markdown);
    md.consume_ = true;
    DOCTEST_CHECK(router.dispatchKeyEvent(key));
    DOCTEST_CHECK(md.lastKey_ == ::eui::InputKey::P);

    md.consume_ = false;
    DOCTEST_CHECK(!router.dispatchKeyEvent(key));
    return true;
})

// navigateTo 会回调目标模块的 onPageEnter（含同页重入）；非目标页模块不收。
// Home 借此在进页时重查仪表盘数据

namespace {

class EnterStubModule : public ::core::Module {
public:
    EnterStubModule(::core::PageId page, std::string name)
        : page_(page), name_(std::move(name)) {}
    ::core::PageId pageId() const override { return page_; }
    std::string displayName() const override { return name_; }
    std::string iconGlyph() const override { return "•"; }
    void compose(eui::Ui& ui, const eui::Screen&) override {
        ui.text("stub." + name_).text(name_).size(120.0f, 20.0f).build();
    }
    void onPageEnter() override { ++enterCount_; }
    int enterCount_ = 0;

private:
    ::core::PageId page_;
    std::string name_;
};

} // namespace

REGISTER_TEST(router_navigate_page_enter, "router: navigateTo 回调目标模块 onPageEnter", {
    ::core::Router router;
    EnterStubModule home(::core::PageId::Home, "home");
    EnterStubModule todo(::core::PageId::Todo, "todo");
    router.registerModule(&home);
    router.registerModule(&todo);

    router.navigateTo(::core::PageId::Todo);
    DOCTEST_CHECK_EQ(todo.enterCount_, 1);
    DOCTEST_CHECK_EQ(home.enterCount_, 0);

    router.navigateTo(::core::PageId::Home);
    DOCTEST_CHECK_EQ(home.enterCount_, 1);
    DOCTEST_CHECK_EQ(todo.enterCount_, 1);

    // 同页重入（侧边栏再点当前页）也算进页
    router.navigateTo(::core::PageId::Home);
    DOCTEST_CHECK_EQ(home.enterCount_, 2);

    router.navigateTo(::core::PageId::Todo, "action:new_task");
    DOCTEST_CHECK_EQ(todo.enterCount_, 2);
    DOCTEST_CHECK_EQ(router.consumePendingPayload(::core::PageId::Todo),
                     std::string("action:new_task"));
    return true;
})

REGISTER_TEST(router_is_registered, "router: isRegistered 反映注册状态", {
    core::Router r;
    DOCTEST_CHECK(!r.isRegistered(core::PageId::Home));
    StubModule home(core::PageId::Home, "home");
    r.registerModule(&home);
    DOCTEST_CHECK(r.isRegistered(core::PageId::Home));
    DOCTEST_CHECK(!r.isRegistered(core::PageId::Todo));
    return true;
})

REGISTER_TEST(router_navigate_unregistered_falls_back_home, "router: 未注册页导航回退 Home（不进空白页）", {
    core::Router r;
    StubModule home(core::PageId::Home, "home");
    r.registerModule(&home);
    r.navigateTo(core::PageId::Home);
    r.navigateTo(core::PageId::Todo);
    DOCTEST_CHECK_EQ(r.currentPage(), core::PageId::Home);
    StubModule todo(core::PageId::Todo, "todo");
    r.registerModule(&todo);
    r.navigateTo(core::PageId::Todo);
    DOCTEST_CHECK_EQ(r.currentPage(), core::PageId::Todo);
    return true;
})

REGISTER_TEST(router_navigate_nothing_registered_stays, "router: 全未注册时导航保持当前页（防御兜底）", {
    core::Router r;
    r.navigateTo(core::PageId::Markdown, "open:x.md");
    DOCTEST_CHECK_EQ(r.currentPage(), core::PageId::Home);
    return true;
})

// 运行期活门控会在开/关之间反复注册/注销模块：重复注册不得产生双条目（侧边栏同页
// 双入口），未注册 / 空指针的注销必须是幂等 no-op

REGISTER_TEST(router_unregister_and_idempotent_register,
              "router: unregisterModule 移除注册；register/unregister 双向幂等", {
    ::core::Router router;
    StubModule a(::core::PageId::Terminal, "terminal");
    StubModule b(::core::PageId::About, "about");
    router.registerModule(&a);
    router.registerModule(&a);            // 重复注册
    DOCTEST_CHECK_EQ(router.modules().size(), static_cast<size_t>(1));
    router.registerModule(&b);
    DOCTEST_CHECK(router.isRegistered(a.pageId()));
    DOCTEST_CHECK(router.isRegistered(b.pageId()));

    router.unregisterModule(&a);
    DOCTEST_CHECK_FALSE(router.isRegistered(a.pageId()));
    DOCTEST_CHECK(router.isRegistered(b.pageId()));
    router.unregisterModule(&a);
    router.unregisterModule(nullptr);
    DOCTEST_CHECK_EQ(router.modules().size(), static_cast<size_t>(1));
    // 注销当前页后 currentPage 不自动改：重定向是 app 层职责，Router 不越权做
    return true;
})

// 指针空间 → 页面 compose 坐标的唯一换算：compose = 指针 / dpiScale - 页面原点。
// 覆盖 100%/125%/150% × 侧边栏展开(208)/折叠(72)。取值都是二进制精确值，故直接按 == 断言

REGISTER_TEST(core_window_to_compose_three_scales_both_origins,
              "core: windowToCompose 三档 DPI × 侧边栏展开/折叠", {
    // 同一 compose 落点（页面内 x=192）在三档缩放下对应的指针 x：
    //   100% → 192 + 208 = 400；125% → 240 + 260 = 500；150% → 288 + 312 = 600
    // 展开（原点 208）：指针 400/500/600 → 192
    DOCTEST_CHECK_EQ(core::windowToCompose(400.0f, 208.0f, 1.0f), 192.0f);
    DOCTEST_CHECK_EQ(core::windowToCompose(500.0f, 208.0f, 1.25f), 192.0f);
    DOCTEST_CHECK_EQ(core::windowToCompose(600.0f, 208.0f, 1.5f), 192.0f);
    // 折叠（原点 72）：同样指针位置整体左移 136 compose px（展开-折叠宽差）
    DOCTEST_CHECK_EQ(core::windowToCompose(400.0f, 72.0f, 1.0f), 328.0f);
    DOCTEST_CHECK_EQ(core::windowToCompose(500.0f, 72.0f, 1.25f), 328.0f);
    DOCTEST_CHECK_EQ(core::windowToCompose(600.0f, 72.0f, 1.5f), 328.0f);
    // 展开/折叠差恒等于原点差：换算对原点只是平移
    DOCTEST_CHECK_EQ(core::windowToCompose(500.0f, 72.0f, 1.25f) -
                         core::windowToCompose(500.0f, 208.0f, 1.25f),
                     136.0f);
    // y 轴：页面区纵跨整窗，原点恒 0
    DOCTEST_CHECK_EQ(core::windowToCompose(300.0f, 0.0f, 1.25f), 240.0f);

    // dpiScale 入参取自框架值，不由几何反推：主窗口取 app::contentScale()，子窗取 compose
    // 收到的 Screen::scale，二者与 PointerEvent/DragEvent::scale 同源同值，恒等于
    // 「物理 / 逻辑」比。这里喂真实 Screen 的 scale 字段，锁住「框架值 ⇒ 同一 compose
    // 落点」的等价性
    eui::Screen frame;  // 当帧 compose 的 Screen（真实运行时 scale 由框架填）
    DOCTEST_CHECK_EQ(frame.scale, 1.0f);  // 手工构造的 Screen 未填 scale 时默认为 1.0（100% 档退化值），见 core/dsl.h
    DOCTEST_CHECK_EQ(core::windowToCompose(400.0f, 208.0f, frame.scale), 192.0f);
    frame.scale = 1.25f;  // Screen::scale 的定义即「物理 = 逻辑 × scale」
    DOCTEST_CHECK_EQ(core::windowToCompose(500.0f, 208.0f, frame.scale), 192.0f);
    frame.scale = 1.5f;
    DOCTEST_CHECK_EQ(core::windowToCompose(600.0f, 208.0f, frame.scale), 192.0f);
    return true;
})

REGISTER_TEST(core_window_to_compose_degenerate_and_legacy,
              "core: windowToCompose 退化 dpiScale 归一化 + 旧行为等价", {
    // 无 Router / 无缩放（原点 0、尺度 1）= 直通语义
    DOCTEST_CHECK_EQ(core::windowToCompose(400.0f, 0.0f, 1.0f), 400.0f);
    // 退化尺度（0 / 负数 / NaN）按同尺度处理，不得产生 inf/NaN 坐标
    DOCTEST_CHECK_EQ(core::windowToCompose(400.0f, 208.0f, 0.0f), 192.0f);
    DOCTEST_CHECK_EQ(core::windowToCompose(400.0f, 208.0f, -2.0f), 192.0f);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    DOCTEST_CHECK_EQ(core::windowToCompose(400.0f, 208.0f, nan), 192.0f);
    return true;
})

// 本用例名 core_pageid_order 是 module_interface.h 里 PageId 声明处的指针注释目标

// PageId 枚举序是侧边栏顺序与 Router 分发依赖的契约，重排会静默改变默认导航顺序。
// 断言写成显式钉死预期序：`PageId::Todo >= 0` 这类对 enum class 的比较恒真，验证不了
// 任何顺序。
// 逐位比对完整顺序数组：下标即枚举值，同时锁序与锁值。
REGISTER_TEST(core_pageid_order,
              "core: PageId ordering contract (Home<Markdown<Git<Todo<Schedule<ClaudeProxy<Wallpaper<Mcp<Terminal<Settings<About)", {
    using core::PageId;
    const PageId kExpectedOrder[] = {
        PageId::Home,         PageId::Markdown,      PageId::Git,
        PageId::Todo,         PageId::Pool,          PageId::Schedule,
        PageId::ClaudeProxy,
        PageId::Wallpaper,
        PageId::Mcp,          PageId::Terminal,      PageId::Settings,
        PageId::About,
    };
    constexpr int kExpectedCount =
        static_cast<int>(sizeof(kExpectedOrder) / sizeof(kExpectedOrder[0]));
    DOCTEST_REQUIRE_EQ(kExpectedCount, 12);
    // 显式完整顺序数组：逐位断言「枚举值 == 下标」，少项/多项/换位都会红
    for (int i = 0; i < kExpectedCount; ++i) {
        DOCTEST_CHECK_EQ(static_cast<int>(kExpectedOrder[i]), i);
    }
    return true;
})

// registerModule 按 PageId 枚举序插入，不是 append 末尾：活门控 off→on 重注册后侧边栏
// 条目要回表序原位。枚举序 == kModuleRegistry 表序
REGISTER_TEST(router_register_inserts_table_order,
              "router: 乱序注册仍得表序（Terminal 先注册、Markdown 后注册 → modules() 序为表序）", {
    ::core::Router router;
    StubModule terminal(::core::PageId::Terminal, "terminal");
    StubModule markdown(::core::PageId::Markdown, "markdown");
    StubModule home(::core::PageId::Home, "home");
    // 乱序注册：Terminal 最先、Markdown 其次、Home 最后
    router.registerModule(&terminal);
    router.registerModule(&markdown);
    router.registerModule(&home);

    const auto& mods = router.modules();
    DOCTEST_CHECK_EQ(mods.size(), static_cast<size_t>(3));
    // Markdown 排在 Terminal 前，尽管 Terminal 先注册
    DOCTEST_CHECK(mods[0] == &home);
    DOCTEST_CHECK(mods[1] == &markdown);
    DOCTEST_CHECK(mods[2] == &terminal);
    DOCTEST_CHECK(static_cast<int>(mods[0]->pageId()) <
                  static_cast<int>(mods[1]->pageId()));
    DOCTEST_CHECK(static_cast<int>(mods[1]->pageId()) <
                  static_cast<int>(mods[2]->pageId()));

    // 重复注册仍幂等，modules().size() 不变
    router.registerModule(&terminal);
    DOCTEST_CHECK_EQ(mods.size(), static_cast<size_t>(3));
    return true;
})
