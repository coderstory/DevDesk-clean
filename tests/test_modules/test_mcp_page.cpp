// MCP 菜单页（UI 批）用例：PageId/registry 接线、卡片网格、详情弹窗（打开/关闭
// 三通道）、「试一下」后台线程 + compose 收割、服务状态行、空态。
// 防的事故：枚举插错位（侧栏序漂移）、表行与模块虚函数双副本漂移、UI 线程直调
// execute（卡死主线程）、弹窗关不掉、页面注销时在途线程悬垂。
#include "doctest.h"

#include "mcp_page_module.h"

#include "app_registry.h"
#include "core/fs_text.h"  // need244：读回写盘内容断言
#include "core/mcp_tool.h"
#include "core/module_interface.h"
#include "core/paths.h"  // need244/审计 P1-2：真文件定位走生产契约
#include "core/theme.h"
#include "agent_section_bridge.h"  // need#533：嵌任务区桥用例（app 层缝）
#include "module_agent/agent_module.h"   // B-2 回归钉：真桥安装 + refreshCount 缝
#include "module_agent/agent_store.h"    // 在跑 run 种子
#include "mcp_service_bridge.h"
#include "settings_config.h"
#include "test_support.h"  // need244：setEnvVar 隔离 ~/.claude.json

#include <eui/dsl_shapes.h>
#include <components/input.h>  // InputModel::InputState（参数输入框全选清空的测试注入用）

#include <chrono>
#include <cmath>
#include <fstream>

namespace {

using module::mcp::McpPageModule;

// 可编程假工具：execute 记录调用线程与次数，成功/业务失败两态。
class FakeTool final : public core::mcp::IMcpTool {
public:
    FakeTool(std::string name, std::string desc, std::string schema)
        : name_(std::move(name)), desc_(std::move(desc)),
          schema_(std::move(schema)) {}

    std::string name() const override { return name_; }
    std::string description() const override { return desc_; }
    std::string inputSchemaJson() const override { return schema_; }
    bool isDestructive() const override { return destructive; }

    core::Result<core::mcp::ToolResult> execute(
        const std::string& argumentsJson) override {
        lastArgs = argumentsJson;
        executeThreadId = std::this_thread::get_id();
        ++executeCalls;
        if (sleepMs > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(sleepMs));
        }
        if (businessFail) {
            return core::Result<core::mcp::ToolResult>::ok(
                core::mcp::ToolResult{true, "boom:业务失败"});
        }
        return core::Result<core::mcp::ToolResult>::ok(
            core::mcp::ToolResult{false,
                                  okText.empty() ? "ok-42:" + name_ : okText});
    }

    std::string name_;
    std::string desc_;
    std::string schema_;
    int executeCalls = 0;
    int sleepMs = 0;
    bool businessFail = false;
    bool destructive = false;
    std::string lastArgs;  // 池146：记录收到的入参 JSON（组装断言）
    std::string okText;    // 非空时替代默认成功文案（多行结果用例）
    std::thread::id executeThreadId;
};

// 桥 recording 桩（模式同 test_mcp_settings.cpp）：状态行用例注入运行态。
struct BridgeState {
    bool running = false;
    int port = 0;
    std::string lastError;
};
BridgeState g_bridge;
app::mcp::LiveStatus recStatus() {
    app::mcp::LiveStatus st;
    st.running = g_bridge.running;
    st.port = g_bridge.port;
    st.lastError = g_bridge.lastError;
    return st;
}
core::Result<void> recStart(int) { return core::Result<void>::ok(); }
void recStop() {}
core::Result<void> recApplyPort(int) { return core::Result<void>::ok(); }

// RAII：装四槽 recording（出厂态回默认桩，防桩残留串扰）。
struct BridgeGuard {
    BridgeGuard() { app::mcp::setHandlers(&recStart, &recStop, &recApplyPort, &recStatus); }
    ~BridgeGuard() { app::mcp::setHandlers(nullptr, nullptr, nullptr, nullptr); }
    BridgeGuard(const BridgeGuard&) = delete;
    BridgeGuard& operator=(const BridgeGuard&) = delete;
};

// 全局注册表 RAII：注册进 globalMcpTools，析构注销（默认构造模块的数据源用例）。
struct GlobalToolGuard {
    explicit GlobalToolGuard(std::shared_ptr<core::mcp::IMcpTool> tool)
        : name_(tool->name()), tool_(std::move(tool)) {
        (void)core::mcp::globalMcpTools().registerTool(tool_);
    }
    ~GlobalToolGuard() { core::mcp::globalMcpTools().unregisterTool(name_); }
    GlobalToolGuard(const GlobalToolGuard&) = delete;
    GlobalToolGuard& operator=(const GlobalToolGuard&) = delete;
    std::string name_;
    std::shared_ptr<core::mcp::IMcpTool> tool_;
};

// 一帧 compose + layout（frame 断言必须真 layout）。
void composeFrame(McpPageModule& mod, eui::Ui& ui, const eui::Screen& screen,
                  const char* frame) {
    ui.begin(frame);
    mod.compose(ui, screen);
    ui.end();
    ui.layout(screen.width, screen.height);
}

eui::Screen makeScreen() {
    eui::Screen s;
    s.width = 1200.0f;
    s.height = 800.0f;
    s.scale = 1.0f;
    return s;
}

// 两个标准假工具（名字字典序 = registry list 序）。
void seedTwoTools(core::mcp::McpToolRegistry& reg,
                  std::shared_ptr<FakeTool>& alpha, std::shared_ptr<FakeTool>& beta) {
    alpha = std::make_shared<FakeTool>("test_alpha_tool", "测试工具甲的说明",
                                       R"({"type":"object","properties":{}})");
    beta = std::make_shared<FakeTool>("test_beta_tool", "测试工具乙的说明",
                                      R"({"type":"object","required":["url"]})");
    (void)reg.registerTool(alpha);
    (void)reg.registerTool(beta);
}

// bug145 后结果区按行渲染（result.line.N 单行元素入滚动区）：拼接全部行文本供断言。
std::string resultTextAll(eui::Ui& ui) {
    std::string joined;
    for (int i = 0;; ++i) {
        const auto* el =
            ui.find("mcp.dialog.detail.result.line." + std::to_string(i));
        if (el == nullptr) break;
        if (!joined.empty()) joined += "\n";
        joined += el->text;
    }
    return joined;
}

// 有界轮询：compose 收割是每帧协作式，worker 置 done 后由下一帧收割。
bool pollUntilResult(McpPageModule& mod, eui::Ui& ui, const eui::Screen& screen,
                     const std::string& marker) {
    for (int i = 0; i < 200; ++i) {
        composeFrame(mod, ui, screen, "mcp_poll");
        if (resultTextAll(ui).find(marker) != std::string::npos) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

} // namespace

// 防：枚举插错位置导致侧栏/分发顺序漂移（wallpaper_pageid_order 的镜像契约）。
REGISTER_TEST(mcp_page_pageid_order,
              "mcp_page: PageId 序 Wallpaper < Mcp < Settings 且 pageIdToString 为 Mcp", {
    DOCTEST_CHECK(static_cast<int>(::core::PageId::Wallpaper) <
                  static_cast<int>(::core::PageId::Mcp));
    DOCTEST_CHECK(static_cast<int>(::core::PageId::Mcp) <
                  static_cast<int>(::core::PageId::Settings));
    DOCTEST_CHECK_EQ(std::string(::core::pageIdToString(::core::PageId::Mcp)),
                     std::string("Mcp"));
    return true;
})

// 防：表行与模块虚函数双副本漂移（gatingKey/短名/图标/工厂四处改一漏三）。
REGISTER_TEST(mcp_page_registry_row,
              "mcp_page: 表第 8 行=Mcp，gatingKey/shortName/icon 与工厂实例一致，默认门控关", {
    using namespace module::settings;
    const ::app::registry::ModuleEntry* row = nullptr;
    for (const auto& e : ::app::registry::kModuleRegistry) {
        if (e.page == ::core::PageId::Mcp) {
            row = &e;
            break;
        }
    }
    DOCTEST_REQUIRE(row != nullptr);
    DOCTEST_REQUIRE(row->gatingKey != nullptr);
    DOCTEST_CHECK_EQ(std::string(row->gatingKey), std::string(kModuleIdMcp));
    DOCTEST_CHECK_EQ(std::string(row->shortName), std::string("MCP"));
    DOCTEST_CHECK_EQ(std::string(row->iconGlyph), std::string("\xEF\x87\xA6"));

    std::unique_ptr<::core::Module> mod(row->factory());
    DOCTEST_REQUIRE(mod != nullptr);
    DOCTEST_CHECK(mod->pageId() == ::core::PageId::Mcp);
    DOCTEST_CHECK_EQ(mod->shortName(), std::string("MCP"));
    DOCTEST_CHECK_EQ(mod->iconGlyph(), std::string("\xEF\x87\xA6"));

    const SettingsConfig cfg;
    DOCTEST_CHECK(!moduleEnabled(cfg, kModuleIdMcp));  // 默认关（agent/wallpaper 同口径）
    return true;
})

// 防：网格不渲染 / 卡片缺件（图标、名称、描述、双 chip、命中面）。
REGISTER_TEST(mcp_page_grid_cards,
              "mcp_page: 卡片网格按字典序出卡，名称/描述/chip/hit 齐全，列宽自适应，计数正确", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_grid");

    DOCTEST_REQUIRE_FIND(grid, ui.find("mcp.grid"));
    DOCTEST_REQUIRE_NE(ui.find("mcp.card.test_alpha_tool"), nullptr);
    DOCTEST_REQUIRE_NE(ui.find("mcp.card.test_beta_tool"), nullptr);
    DOCTEST_CHECK_EQ(ui.find("mcp.empty.message"), nullptr);  // 非空态：空态不得建
    DOCTEST_REQUIRE_FIND(name, ui.find("mcp.card.test_alpha_tool.name"));
    DOCTEST_CHECK_EQ(name->text, std::string("test_alpha_tool"));
    DOCTEST_REQUIRE_FIND(desc, ui.find("mcp.card.test_alpha_tool.desc"));
    DOCTEST_CHECK_EQ(desc->text, std::string("测试工具甲的说明"));
    DOCTEST_CHECK_EQ(desc->overflow, core::TextOverflow::Ellipsis);  // 单行截断
    DOCTEST_REQUIRE_NE(ui.find("mcp.card.test_alpha_tool.tag.builtin"), nullptr);
    DOCTEST_REQUIRE_NE(ui.find("mcp.card.test_alpha_tool.tag.svc"), nullptr);
    DOCTEST_REQUIRE_FIND(hit, ui.find("mcp.card.test_alpha_tool.hit"));
    DOCTEST_REQUIRE(hit->onClick != nullptr);
    const auto* card = ui.find("mcp.card.test_alpha_tool");
    // 2026-11-01 F-13：卡宽不再定死 340，改为随内容宽自适应（区间 340–420）
    DOCTEST_CHECK((card->width.value >= 340.0f));
    DOCTEST_CHECK((card->width.value <= 420.0f));
    DOCTEST_REQUIRE_FIND(count, ui.find("mcp.section.count.text"));
    DOCTEST_CHECK_EQ(count->text, std::string("2"));
    return true;
})

// ── need343「文本全左侧」结构断言 ──
// 真值源 = 设计稿具名常量（docs/design/2026-11-18-mcp-card-redesign.md §4），
// 断言引用常量名不写旧布位魔数（复盘机制②教训：布位迁移不破断言）。
namespace mcpDesign {
constexpr float kCardH = 96.0f;        // §4.1 卡高（原 120）
constexpr float kTextX = 16.0f;        // §4.2 文本列单基线（卡内相对）
constexpr float kNameY = 16.0f;        // §4.2 名称行盒顶
constexpr float kStatusY = 42.0f;      // §4.2 状态行盒顶
constexpr float kDescY = 64.0f;        // §4.2 描述行盒顶
constexpr float kDotSize = 8.0f;       // §4.3 状态点
constexpr float kGapDotWord = 6.0f;    // §4.3 点↔词间距
constexpr float kGapWordChip = 12.0f;  // §4.3 词↔chip 间距
constexpr float kGapChipChip = 6.0f;   // §4.3 chip↔chip 间距
constexpr float kEps = 0.5f;           // 浮点比较容差
} // namespace mcpDesign

// 防：need343 P3/P4 双左缘回潮——名称/描述/状态行行首必须同一条左缘 x=16
//（状态词与双 chip 在状态行内按 §4.3 间距右链，不另起基线），行序与行盒顶 =
// 设计稿 §4.2（名称 16 / 状态 42 / 描述 64），卡高 96。
REGISTER_TEST(mcp_page_card_text_all_left,
              "mcp_page: need343 文本列单基线——名称/描述/状态行首同 x=16、行盒顶 16/42/64、卡高 96", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_left_1");

    DOCTEST_REQUIRE_FIND(card, ui.find("mcp.card.test_alpha_tool"));
    DOCTEST_CHECK_EQ(card->height.value, mcpDesign::kCardH);
    const auto* nameEl = ui.find("mcp.card.test_alpha_tool.name");
    const auto* word = ui.find("mcp.card.test_alpha_tool.status.text");
    const auto* chipB = ui.find("mcp.card.test_alpha_tool.tag.builtin");
    const auto* chipS = ui.find("mcp.card.test_alpha_tool.tag.svc");
    const auto* desc = ui.find("mcp.card.test_alpha_tool.desc");
    DOCTEST_REQUIRE(nameEl != nullptr);
    DOCTEST_REQUIRE(word != nullptr);
    DOCTEST_REQUIRE(chipB != nullptr);
    DOCTEST_REQUIRE(chipS != nullptr);
    DOCTEST_REQUIRE(desc != nullptr);
    // 单基线（§4.2/§4.3）：名称/描述左缘 = 卡左缘+16；状态行行首=点 x+16，
    // 词与双 chip 按 §4.3 间距右链（不另起左缘）。（frame 为窗口绝对坐标）
    const float baseX = card->frame.x + mcpDesign::kTextX;
    DOCTEST_REQUIRE_FIND(dot, ui.find("mcp.card.test_alpha_tool.status.dot"));
    DOCTEST_CHECK(std::fabs(nameEl->frame.x - baseX) < mcpDesign::kEps);
    DOCTEST_CHECK(std::fabs(desc->frame.x - baseX) < mcpDesign::kEps);
    DOCTEST_CHECK(std::fabs(dot->frame.x - baseX) < mcpDesign::kEps);
    DOCTEST_CHECK(std::fabs(word->frame.x -
                            (baseX + mcpDesign::kDotSize + mcpDesign::kGapDotWord)) <
                  mcpDesign::kEps);
    const float wordRight = word->frame.x + word->frame.width;
    DOCTEST_CHECK(std::fabs(chipB->frame.x - (wordRight + mcpDesign::kGapWordChip)) <
                  mcpDesign::kEps);
    DOCTEST_CHECK(std::fabs(chipS->frame.x -
                            (chipB->frame.x + chipB->frame.width +
                             mcpDesign::kGapChipChip)) < mcpDesign::kEps);
    // 行序钉板：名称 16 / 状态行（词+chips）42 / 描述 64（相对卡顶）
    DOCTEST_CHECK(std::fabs(nameEl->frame.y - (card->frame.y + mcpDesign::kNameY)) <
                  mcpDesign::kEps);
    DOCTEST_CHECK(std::fabs(word->frame.y - (card->frame.y + mcpDesign::kStatusY)) <
                  mcpDesign::kEps);
    DOCTEST_CHECK(std::fabs(chipB->frame.y - (card->frame.y + mcpDesign::kStatusY)) <
                  mcpDesign::kEps);
    DOCTEST_CHECK(std::fabs(desc->frame.y - (card->frame.y + mcpDesign::kDescY)) <
                  mcpDesign::kEps);
    // 名称单行省略号（§4.2 溢出规则；长名不折行不撑高）
    DOCTEST_CHECK_EQ(nameEl->overflow, core::TextOverflow::Ellipsis);
    return true;
})

// 防：右轨图标位 / hover 箭头回潮（2026-12-06 老板令两处删除，点卡本体开详情）。
// 结构判据 = 卡内不再建 .icon / .icon.bg / .cta；名称/描述吃到两侧 16 内边距。
REGISTER_TEST(mcp_page_card_no_right_track_or_arrow,
              "mcp_page: 工具卡无右轨图标与 hover 箭头（.icon/.icon.bg/.cta 不建），文本列吃到两侧 16", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_nortrack_1");

    DOCTEST_REQUIRE_FIND(card, ui.find("mcp.card.test_alpha_tool"));
    DOCTEST_CHECK(ui.find("mcp.card.test_alpha_tool.icon") == nullptr);
    DOCTEST_CHECK(ui.find("mcp.card.test_alpha_tool.icon.bg") == nullptr);
    DOCTEST_CHECK(ui.find("mcp.card.test_alpha_tool.cta") == nullptr);
    // 文本列：名称/描述宽 = 卡宽 − 2×16（右轨回收）
    const float expectTextW = card->width.value - 2.0f * mcpDesign::kTextX;
    const auto* nameEl = ui.find("mcp.card.test_alpha_tool.name");
    const auto* desc = ui.find("mcp.card.test_alpha_tool.desc");
    DOCTEST_REQUIRE(nameEl != nullptr);
    DOCTEST_REQUIRE(desc != nullptr);
    DOCTEST_CHECK(std::fabs(nameEl->frame.width - expectTextW) < mcpDesign::kEps);
    DOCTEST_CHECK(std::fabs(desc->frame.width - expectTextW) < mcpDesign::kEps);
    return true;
})

// 防：F-13 计数 chip 离标题太远（曾相距 700px，等于两处独立信息）。
// 判据：计数 chip 左缘紧跟标题右缘（间距 ≤ 24px）。
REGISTER_TEST(mcp_page_count_chip_near_title,
              "mcp_page: 计数 chip 叠放（bg 与文字同盒）且紧跟区标题", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_chip");

    const auto* title = ui.find("mcp.section.title");
    const auto* chip = ui.find("mcp.section.count.bg");
    const auto* chipText = ui.find("mcp.section.count.text");
    DOCTEST_REQUIRE(title != nullptr);
    DOCTEST_REQUIRE(chip != nullptr);
    DOCTEST_REQUIRE(chipText != nullptr);
    const float titleRight = title->frame.x + title->frame.width;
    DOCTEST_CHECK((chip->frame.x - titleRight <= 24.0f));
    DOCTEST_CHECK((chip->frame.x - titleRight >= 0.0f));
    // need#597 #640②：文字必须叠在胶囊底上（同盒同尺寸，不再右偏成孤儿）
    DOCTEST_CHECK_EQ(chipText->frame.x, chip->frame.x);
    DOCTEST_CHECK_EQ(chipText->frame.y, chip->frame.y);
    DOCTEST_CHECK_EQ(chipText->frame.width, chip->frame.width);
    DOCTEST_CHECK_EQ(chipText->frame.height, chip->frame.height);
    return true;
})

// 防：F-12 服务 chip 借用 purple（用户可选强调色槽位）→ 微信绿白体系里冒出唯一紫。
// 判据：服务 chip 底色不是紫色系（蓝分量显著高于红分量）。
REGISTER_TEST(mcp_page_no_purple_tag,
              "mcp_page: 服务 chip 用中性灰底，不用 purple 强调色", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_purple");

    DOCTEST_REQUIRE_FIND(svc, ui.find("mcp.card.test_alpha_tool.tag.svc.bg"));
    // 精确判定：底色就是主题的 borderMuted（中性灰），而不是 purple
    const auto& expect = core::theme::current().colors.borderMuted;
    const auto& c = svc->color;
    DOCTEST_CHECK(std::fabs(c.r - expect.r) < 0.001f);
    DOCTEST_CHECK(std::fabs(c.g - expect.g) < 0.001f);
    DOCTEST_CHECK(std::fabs(c.b - expect.b) < 0.001f);
    return true;
})

// 防：空注册表白页（无任何提示、计数残留旧值）。
REGISTER_TEST(mcp_page_empty_state,
              "mcp_page: 空注册表 → 统一空态（含打开设置钮）+ 无卡片 + 计数 0", {
    core::mcp::McpToolRegistry reg;
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_empty");

    DOCTEST_REQUIRE_NE(ui.find("mcp.empty.message"), nullptr);
    DOCTEST_REQUIRE_NE(ui.find("mcp.empty.guide"), nullptr);
    // need#597 #641②：引导句提「设置」→ 就近行动钮（组件原生 action 槽）
    DOCTEST_REQUIRE_NE(ui.find("mcp.empty.action.bg"), nullptr);
    DOCTEST_CHECK_EQ(ui.find("mcp.card.test_alpha_tool"), nullptr);
    DOCTEST_REQUIRE_FIND(count, ui.find("mcp.section.count.text"));
    DOCTEST_CHECK_EQ(count->text, std::string("0"));
    return true;
})

// 防：点卡无响应 / 弹窗内容缺 schema。
REGISTER_TEST(mcp_page_card_click_opens_dialog,
              "mcp_page: 点卡开详情弹窗——backdrop opacity 1、hero 名称/schema JSON/试一下钮在", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_open_1");
    DOCTEST_REQUIRE_FIND(backdrop, ui.find("mcp.dialog.detail.backdrop"));
    DOCTEST_CHECK_EQ(backdrop->opacity, 0.0f);  // 初始关闭态

    DOCTEST_REQUIRE_FIND(hit, ui.find("mcp.card.test_beta_tool.hit"));
    DOCTEST_REQUIRE(hit->onClick != nullptr);
    hit->onClick();
    composeFrame(mod, ui, screen, "mcp_open_2");

    DOCTEST_REQUIRE_FIND(backdrop2, ui.find("mcp.dialog.detail.backdrop"));
    DOCTEST_CHECK_EQ(backdrop2->opacity, 1.0f);
    DOCTEST_REQUIRE_FIND(heroName, ui.find("mcp.dialog.detail.hero.name"));
    DOCTEST_CHECK_EQ(heroName->text, std::string("test_beta_tool"));
    DOCTEST_REQUIRE_FIND(schema, ui.find("mcp.dialog.detail.schema.text"));
    DOCTEST_CHECK(schema->text.find("\"required\"") != std::string::npos);
    DOCTEST_REQUIRE_FIND(tryBtn, ui.find("mcp.dialog.detail.btn.try.bg"));
    DOCTEST_REQUIRE(tryBtn->onClick != nullptr);
    DOCTEST_REQUIRE_FIND(closeBtn, ui.find("mcp.dialog.detail.btn.close.bg"));
    DOCTEST_REQUIRE(closeBtn->onClick != nullptr);
    return true;
})

// bug180：弹窗描述区是固定高（y=88 h=48）+ wrap 多行盒。长描述折行溢出若不按
// 节点框 clip，墨迹越过 88..136 盒直铺，压到 148 的「参数 schema」标题/框——
// 「固定高度/绝对坐标 + 内容自增溢出」族（同 bug145 schema.text 的不变量：
// 折行溢出不越框压后续区）。节点帧不随溢出变化，可检验代理 = desc 节点 clip
// 置位；用 6 行长描述构造溢出态。
REGISTER_TEST(mcp_page_dialog_desc_clip_overflow,
              "mcp_page: 弹窗长描述折行溢出按节点框 clip（bug180），不越 desc 盒压参数 schema 区", {
    core::mcp::McpToolRegistry reg;
    const std::string longDesc =
        "这是一个用于回归的超长工具描述：第一行内容足够长会折行；"
        "第二行继续铺满整行宽度迫使换行；第三行仍在增长，"
        "用来把墨迹推出 48 高的固定盒；第四行、第五行、第六行继续加码，"
        "确保溢出量远超一行，足以压到下方的参数 schema 展示区。";
    auto fat = std::make_shared<FakeTool>("test_fat_desc_tool", longDesc,
                                          R"({"type":"object","properties":{}})");
    (void)reg.registerTool(fat);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_desc_1");
    DOCTEST_REQUIRE_FIND(hit, ui.find("mcp.card.test_fat_desc_tool.hit"));
    hit->onClick();
    composeFrame(mod, ui, screen, "mcp_desc_2");

    DOCTEST_REQUIRE_FIND(desc, ui.find("mcp.dialog.detail.desc"));
    DOCTEST_CHECK_EQ(desc->text, longDesc);
    // 红证锚点：修前 desc 无 clip（溢出墨迹直铺）；修后必须按节点框 clip。
    DOCTEST_CHECK(desc->clip);
    // 几何不随内容漂移：desc 盒固定，下方 schema 标题不与其重叠。
    DOCTEST_REQUIRE_FIND(schemaTitle, ui.find("mcp.dialog.detail.schema.title"));
    DOCTEST_CHECK((schemaTitle->frame.y >= desc->frame.y + desc->frame.height));
    return true;
})

// 防：弹窗只能开不能关（关闭按钮通道）。
REGISTER_TEST(mcp_page_dialog_close_button,
              "mcp_page: 弹窗「关闭」按钮 → backdrop opacity 0", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_close_1");
    ui.find("mcp.card.test_alpha_tool.hit")->onClick();
    composeFrame(mod, ui, screen, "mcp_close_2");
    DOCTEST_REQUIRE_EQ(ui.find("mcp.dialog.detail.backdrop")->opacity, 1.0f);

    DOCTEST_REQUIRE_FIND(closeBtn, ui.find("mcp.dialog.detail.btn.close.bg"));
    DOCTEST_REQUIRE(closeBtn->onClick != nullptr);
    closeBtn->onClick();
    composeFrame(mod, ui, screen, "mcp_close_3");
    DOCTEST_CHECK_EQ(ui.find("mcp.dialog.detail.backdrop")->opacity, 0.0f);
    return true;
})

// 防：弹窗只能开不能关（Esc 通道；Router 派发当前页模块）。
REGISTER_TEST(mcp_page_dialog_esc_close,
              "mcp_page: Esc 按键 → 弹窗关闭且消费事件；弹窗未开时 Esc 不消费", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_esc_1");

    eui::KeyEvent esc;
    esc.key = eui::InputKey::Escape;
    esc.action = eui::KeyAction::Press;
    DOCTEST_CHECK_FALSE(mod.onKeyEvent(esc));  // 未开弹窗：不消费（Esc 让全局语义走）

    ui.find("mcp.card.test_alpha_tool.hit")->onClick();
    composeFrame(mod, ui, screen, "mcp_esc_2");
    DOCTEST_REQUIRE_EQ(ui.find("mcp.dialog.detail.backdrop")->opacity, 1.0f);
    DOCTEST_CHECK(mod.onKeyEvent(esc));
    composeFrame(mod, ui, screen, "mcp_esc_3");
    DOCTEST_CHECK_EQ(ui.find("mcp.dialog.detail.backdrop")->opacity, 0.0f);
    return true;
})

// 防：UI 线程直调 execute（卡死主线程）——execute 必须发生在另一线程，经 compose 收割。
REGISTER_TEST(mcp_page_try_runs_on_background_thread,
              "mcp_page: 试一下 → execute 在后台线程、结果区出现成功前缀与文本、只调一次", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_try_1");
    ui.find("mcp.card.test_alpha_tool.hit")->onClick();
    composeFrame(mod, ui, screen, "mcp_try_2");

    const auto mainTid = std::this_thread::get_id();
    ui.find("mcp.dialog.detail.btn.try.bg")->onClick();
    DOCTEST_CHECK(pollUntilResult(mod, ui, screen, "ok-42:test_alpha_tool"));
    DOCTEST_CHECK_EQ(alpha->executeCalls, 1);
    DOCTEST_CHECK(alpha->executeThreadId != mainTid);  // 禁 UI 线程直调
    DOCTEST_CHECK(resultTextAll(ui).find("成功") != std::string::npos);
    return true;
})

// 防：失败态被当成功渲染（isError 与基础设施失败都要走失败文案）。
REGISTER_TEST(mcp_page_try_error_path,
              "mcp_page: 业务失败（isError）→ 结果区失败前缀 + 错误文本", {
    core::mcp::McpToolRegistry reg;
    auto tool = std::make_shared<FakeTool>("test_fail_tool", "会失败的工具",
                                           R"({"type":"object"})");
    tool->businessFail = true;
    (void)reg.registerTool(tool);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_err_1");
    ui.find("mcp.card.test_fail_tool.hit")->onClick();
    composeFrame(mod, ui, screen, "mcp_err_2");
    ui.find("mcp.dialog.detail.btn.try.bg")->onClick();
    DOCTEST_CHECK(pollUntilResult(mod, ui, screen, "boom:业务失败"));
    DOCTEST_CHECK(resultTextAll(ui).find("失败") != std::string::npos);
    return true;
})

// bug216 回归：参数行 label 与输入框必须同轴。全站表单行口径（ui_kit/form_row.cpp）
// = label 盒高=行高、墨迹 verticalAlign Center 垂直居中；旧实现用 lineHeight 顶置
// 凑数，墨迹落点与 components::input 的盒内居中不一致（老板真机实测错位）。
REGISTER_TEST(mcp_page_param_row_label_centered_like_formrow,
              "mcp_page: 参数行 label 走 formRow 同款墨迹垂直居中（bug216）", {
    core::mcp::McpToolRegistry reg;
    auto tool = std::make_shared<FakeTool>(
        "test_axis_tool", "对齐用工具",
        R"({"type":"object","properties":{"url":{"type":"string"}},"required":["url"]})");
    (void)reg.registerTool(tool);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_axis_1");
    ui.find("mcp.card.test_axis_tool.hit")->onClick();
    composeFrame(mod, ui, screen, "mcp_axis_2");

    const auto* label = ui.find("mcp.dialog.detail.param.url.label");
    const auto* input = ui.find("mcp.dialog.detail.param.url.input");
    DOCTEST_REQUIRE_NE(label, nullptr);
    DOCTEST_REQUIRE_NE(input, nullptr);
    // DSL 契约：label 与 form_row.cpp 同款——墨迹 Center 垂直居中
    DOCTEST_CHECK_EQ(label->verticalAlign, eui::VerticalAlign::Center);
    // 盒级同轴：label 行盒中心与 input 盒中心同落行中（30/2 与 +2+26/2）
    const float labelCenterY = label->frame.y + label->frame.height * 0.5f;
    const float inputCenterY = input->frame.y + input->frame.height * 0.5f;
    DOCTEST_CHECK(std::fabs(labelCenterY - inputCenterY) < 0.5f);
    return true;
})

// 池146：参数表单——扁平 schema 出表单（label/输入/开关齐全、schema JSON 框退位）；
// 缺必填拦截（execute 不发起 + 红字点名参数）；填参试跑 → execute 收到组装入参。
REGISTER_TEST(mcp_page_param_form_validation_and_args,
              "mcp_page: 扁平 schema → 参数表单齐全；缺必填 → 不发起且红字点名参数；填参试跑 → execute 收到组装入参", {
    core::mcp::McpToolRegistry reg;
    auto tool = std::make_shared<FakeTool>(
        "test_form_tool", "带参工具",
        R"({"type":"object","properties":{"url":{"type":"string"},"limit":{"type":"integer"},"dry":{"type":"boolean"}},"required":["url"]})");
    (void)reg.registerTool(tool);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_form_1");
    ui.find("mcp.card.test_form_tool.hit")->onClick();
    composeFrame(mod, ui, screen, "mcp_form_2");

    // 表单件齐全；schema JSON 框退位
    DOCTEST_REQUIRE_NE(ui.find("mcp.dialog.detail.param.url.label"), nullptr);
    DOCTEST_REQUIRE_NE(ui.find("mcp.dialog.detail.param.url.input"), nullptr);
    DOCTEST_REQUIRE_NE(ui.find("mcp.dialog.detail.param.limit.input"), nullptr);
    DOCTEST_REQUIRE_NE(ui.find("mcp.dialog.detail.param.dry.sw.track"), nullptr);
    DOCTEST_CHECK(ui.find("mcp.dialog.detail.schema.text") == nullptr);

    // 缺必填点击「试一下」：execute 不发起 + 红字点名参数
    ui.find("mcp.dialog.detail.btn.try.bg")->onClick();
    composeFrame(mod, ui, screen, "mcp_form_3");
    DOCTEST_CHECK_EQ(tool->executeCalls, 0);
    DOCTEST_REQUIRE_FIND(err, ui.find("mcp.dialog.detail.params.error"));
    DOCTEST_CHECK(err->text.find("url") != std::string::npos);

    // 填参（TextInput 注入 input 的 .hit，走真实 onChange 草稿链）+ 拨开关
    const auto typeIn = [&](const char* param, const char* text) {
        core::TextInputEvent ev;
        ev.text = text;
        ui.find(std::string("mcp.dialog.detail.param.") + param + ".input.hit")
            ->onTextInput(ev);
    };
    typeIn("url", "https://example.com");
    typeIn("limit", "7");
    ui.find("mcp.dialog.detail.param.dry.sw.track")->onClick();
    ui.find("mcp.dialog.detail.btn.try.bg")->onClick();
    DOCTEST_CHECK(pollUntilResult(mod, ui, screen, "ok-42:test_form_tool"));
    DOCTEST_CHECK_EQ(tool->executeCalls, 1);
    DOCTEST_CHECK(tool->lastArgs.find("https://example.com") !=
                  std::string::npos);
    DOCTEST_CHECK(tool->lastArgs.find("limit") != std::string::npos);
    DOCTEST_CHECK(tool->lastArgs.find("7") != std::string::npos);
    DOCTEST_CHECK(tool->lastArgs.find("dry") != std::string::npos);
    DOCTEST_CHECK(tool->lastArgs.find("true") != std::string::npos);
    return true;
})

// bug145 + 池146 数字校验：integer 填非数字 → execute 不发起且文案点名参数与错因；
// 多行结果按行渲染进滚动区（result.line.N 逐行元素、滚动区在）。
REGISTER_TEST(mcp_page_number_validation_and_result_lines,
              "mcp_page: integer 填非数字 → 不发起且红字点名；多行结果按行渲染进 result.scroll", {
    core::mcp::McpToolRegistry reg;
    auto tool = std::make_shared<FakeTool>(
        "test_num_tool", "数字参数工具",
        R"({"type":"object","properties":{"limit":{"type":"integer"}}})");
    tool->okText = "l0\nl1\nl2";
    (void)reg.registerTool(tool);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_num_1");
    ui.find("mcp.card.test_num_tool.hit")->onClick();
    composeFrame(mod, ui, screen, "mcp_num_2");

    // 非数字：拦截 + 文案点名参数与错因
    const auto typeIn = [&](const char* text) {
        core::TextInputEvent ev;
        ev.text = text;
        ui.find("mcp.dialog.detail.param.limit.input.hit")->onTextInput(ev);
    };
    typeIn("abc");
    ui.find("mcp.dialog.detail.btn.try.bg")->onClick();
    composeFrame(mod, ui, screen, "mcp_num_3");
    DOCTEST_CHECK_EQ(tool->executeCalls, 0);
    DOCTEST_REQUIRE_FIND(err, ui.find("mcp.dialog.detail.params.error"));
    DOCTEST_CHECK(err->text.find("limit") != std::string::npos);
    DOCTEST_CHECK(err->text.find("整数") != std::string::npos);

    // 改填合法值试跑：先退格清掉「abc」（TextInput 是光标插入语义，不清会拼成
    // 「abc3」仍非法——走 input.hit 的 onKeyEvent 真实删除链），再填 3 试跑；
    // 结果按行渲染（前缀行 + 3 数据行），滚动区在
    // 改填合法值试跑：全选退格清掉「abc」再填 3——TextInput 注入后光标停在 0 位，
    // 裸退格是空操作、「3」会插到最前拼成「3abc」仍非法；须经 InputState 全选
    // 再退一格走真实删除链（test_markdown clearInput 同款）。
    // 结果按行渲染（前缀行 + 3 数据行），滚动区在
    {
        auto& st = ui.state<components::input_detail::InputModel::InputState>(
            "mcp.dialog.detail.param.limit.input");
        st.selectionStart = 0;
        st.selectionEnd = static_cast<int>(st.text.size());
        eui::KeyEvent bs;
        bs.key = eui::InputKey::Backspace;
        ui.find("mcp.dialog.detail.param.limit.input.hit")->onKeyEvent(bs);
    }
    typeIn("3");
    ui.find("mcp.dialog.detail.btn.try.bg")->onClick();
    DOCTEST_CHECK(pollUntilResult(mod, ui, screen, "l1"));
    DOCTEST_REQUIRE_NE(ui.find("mcp.dialog.detail.result.scroll"), nullptr);
    DOCTEST_REQUIRE_FIND(line0, ui.find("mcp.dialog.detail.result.line.0"));
    DOCTEST_CHECK_EQ(line0->text, std::string("成功："));
    DOCTEST_REQUIRE_NE(ui.find("mcp.dialog.detail.result.line.3"), nullptr);
    DOCTEST_CHECK_EQ(ui.find("mcp.dialog.detail.result.line.3")->text,
                     std::string("l2"));
    DOCTEST_CHECK(ui.find("mcp.dialog.detail.result.line.4") == nullptr);
    return true;
})

// 防：页面注销（模块开关关）时在途线程被硬杀或悬垂——onStop 必须 join 收束。
REGISTER_TEST(mcp_page_onstop_joins_running_try,
              "mcp_page: 试一下在途时 onStop → 等待执行完成（join 收束）不悬垂", {
    core::mcp::McpToolRegistry reg;
    auto tool = std::make_shared<FakeTool>("test_slow_tool", "慢工具",
                                           R"({"type":"object"})");
    tool->sleepMs = 150;
    (void)reg.registerTool(tool);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_stop_1");
    ui.find("mcp.card.test_slow_tool.hit")->onClick();
    composeFrame(mod, ui, screen, "mcp_stop_2");
    ui.find("mcp.dialog.detail.btn.try.bg")->onClick();
    mod.onStop();  // 立即停：必须跨过 150ms 睡眠真 join
    DOCTEST_CHECK_EQ(tool->executeCalls, 1);
    composeFrame(mod, ui, screen, "mcp_stop_3");
    DOCTEST_CHECK(resultTextAll(ui).find("ok-42:test_slow_tool") !=
                  std::string::npos);
    return true;
})

// 防：#640①「请先启动服务」死胡同——未运行态状态行必须出现「启动服务」入口；
// #640③ 回退形态（无表单）必须明示空参调用；#641⑦ 截断文案挂 tooltip 承载全文。
REGISTER_TEST(mcp_page_ux_polish_640_641,
              "mcp_page: 启动服务入口/空参明示/状态截断 tooltip（need#597 走查三项）", {
    core::mcp::McpToolRegistry reg;
    auto fallback = std::make_shared<FakeTool>(
        "test_fallback_tool", "嵌套 schema 工具",
        R"({"type":"object","properties":{"filter":{"type":"object"}}})");
    (void)reg.registerTool(fallback);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    BridgeGuard bridge;
    g_bridge = BridgeState{};  // running=false
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_ux_1");

    // ① 未运行 → 「启动服务」入口在场（死胡同消除）
    DOCTEST_REQUIRE_NE(ui.find("mcp.status.start.bg"), nullptr);
    DOCTEST_REQUIRE(ui.find("mcp.status.start.bg")->onClick != nullptr);

    // ③ 回退形态：点卡开弹窗 → 空参调用明示在场
    ui.find("mcp.card.test_fallback_tool.hit")->onClick();
    composeFrame(mod, ui, screen, "mcp_ux_2");
    DOCTEST_REQUIRE_NE(ui.find("mcp.dialog.detail.schema.hint"), nullptr);
    DOCTEST_CHECK(ui.find("mcp.dialog.detail.schema.hint")->text.find("空参数") !=
                  std::string::npos);
    ui.find("mcp.dialog.detail.btn.close.bg")->onClick();

    // ⑦ 截断文案 tooltip：构造超长 lastError → 状态文案截断、tooltip 节点在。
    // 窄屏（800）下文案必截断（1000+ 最小窗内「已停止·短错误」不截断，tooltip
    // 只在真截断时挂——与生产行为一致）。
    g_bridge.lastError = "端口 8931 被占用或无法监听（详见 DevDesk 日志与系统占用排查，"
                         "可换端口后重试；本提示刻意超长以触发截断路径）";
    eui::Screen narrow = screen;
    narrow.width = 800.0f;
    composeFrame(mod, ui, narrow, "mcp_ux_3");
    DOCTEST_REQUIRE_NE(ui.find("mcp.status.text"), nullptr);
    DOCTEST_REQUIRE_NE(ui.find("mcp.status.text.tip"), nullptr);
    DOCTEST_REQUIRE_NE(ui.find("mcp.status.text.tip.text"), nullptr);
    DOCTEST_CHECK_EQ(ui.find("mcp.status.text.tip.text")->text,
                     std::string("已停止 · ") + g_bridge.lastError);
    return true;
})

// 防：状态行不读桥或文案不带端点。
REGISTER_TEST(mcp_page_status_line,
              "mcp_page: 状态行默认「已停止」；桥运行态 → 「运行中 · 127.0.0.1:端口」且状态点为 success", {
    core::mcp::McpToolRegistry reg;
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    {
        eui::Ui ui;  // 默认桩 = 未运行
        composeFrame(mod, ui, screen, "mcp_status_1");
        DOCTEST_REQUIRE_FIND(text, ui.find("mcp.status.text"));
        DOCTEST_CHECK(text->text.find("已停止") != std::string::npos);
    }
    BridgeGuard guard;
    g_bridge = BridgeState{};
    g_bridge.running = true;
    g_bridge.port = 8931;
    {
        eui::Ui ui;
        composeFrame(mod, ui, screen, "mcp_status_2");
        DOCTEST_REQUIRE_FIND(text, ui.find("mcp.status.text"));
        DOCTEST_CHECK(text->text.find("运行中") != std::string::npos);
        DOCTEST_CHECK(text->text.find("127.0.0.1:8931") != std::string::npos);
        DOCTEST_REQUIRE_FIND(dot, ui.find("mcp.status.dot"));
        const auto& t = core::theme::current();
        DOCTEST_CHECK(dot->color.r == t.colors.success.r);
        DOCTEST_CHECK(dot->color.g == t.colors.success.g);
        DOCTEST_CHECK(dot->color.b == t.colors.success.b);
    }
    return true;
})

// 防：默认构造读不到全局注册表（生产工厂的数据源契约）。
REGISTER_TEST(mcp_page_default_ctor_reads_global_registry,
              "mcp_page: 默认构造模块消费 core::mcp::globalMcpTools() 的工具快照", {
    auto tool = std::make_shared<FakeTool>("test_global_tool", "全局注册表工具",
                                           R"({"type":"object"})");
    GlobalToolGuard guard(tool);
    McpPageModule mod;  // 默认构造 = 全局注册表（生产工厂同参）
    const eui::Screen screen = makeScreen();
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_global");
    DOCTEST_REQUIRE_NE(ui.find("mcp.card.test_global_tool"), nullptr);
    return true;
})


// 页头宿主安装区行盒、折叠/展开卡高与右锚钮尺寸常量（need#616：四宿主行）。
// 本组用例不装任务区桥（无 tab 行）。
namespace hostDesign {
constexpr float kRowH = 36.0f;
constexpr float kRowGap = 8.0f;
constexpr float kBtnW = 160.0f;
constexpr float kBtnH = 32.0f;
constexpr float kCollapsedCardH = 118.0f;    // 状态行底 94 + 底距 24
constexpr float kCardH = 336.0f;             // 四宿主行（need#616）
constexpr float kCollapsedHeaderH = 134.0f;  // 118 + gap 16（无 tab）
constexpr float kExpandedHeaderH = 352.0f;   // 336 + gap 16
constexpr float kHeadPad = 24.0f;
}  // namespace hostDesign

bool clickHeadCollapse(McpPageModule& mod, eui::Ui& ui,
                       const eui::Screen& screen, const char* tag) {
    const auto* btn = ui.find("mcp.head.collapse");
    if (btn == nullptr || btn->onClick == nullptr) return false;
    btn->onClick();
    composeFrame(mod, ui, screen, tag);
    return true;
}


// ── need244：「安装到 Claude Code」按钮 ──
// 防的事故：三钮重叠遮挡、服务未运行仍可点安装（写出连不上的地址）、
// 没有 ~/.claude.json 时凭空创建文件、装/卸后按钮态不刷新。
namespace {

// need244 点击链夹具：贴近真实 ~/.claude.json 形态（自身状态 + 既有 server，无 devdesk）
const char* kCcClickFixture = R"({
  "numStartups": 183,
  "machineID": "abc123",
  "installMethod": "npm",
  "userID": "u-demo",
  "firstStartTime": "2026-01-02T03:04:05.000Z",
  "hasCompletedOnboarding": true,
  "projects": {"/tmp/a": {"allowedTools": ["Read", "Write"], "history": [{"display": "hi"}]}},
  "oauthAccount": {"emailAddress": "demo@example.com", "organizationName": "demo"},
  "customApiKeyResponses": {"approved": [], "rejected": []},
  "tipsHistory": {"new-user-warmup": 1},
  "autoUpdates": false,
  "mcpServers": {
    "codegraph": {"type": "stdio", "command": "codegraph", "args": ["serve"]},
    "rea": {"type": "http", "url": "http://127.0.0.1:7777/mcp"},
    "fetch": {"type": "stdio", "command": "fetch"}
  }
})";

// 隔离用户真实 ~/.claude.json：DEVDESK_CLAUDE_CONFIG_DIR 覆盖到临时目录，
// 目录里按需放/不放 .claude.json（paths::claudeConfigFile 的覆盖契约）
struct CcConfigGuard {
    explicit CcConfigGuard(bool createFile) {
        dir_ = test_temp::tempPath("cc_ui_cfg");
        std::error_code ec;
        std::filesystem::create_directories(dir_, ec);
        test_support::setEnvVar("DEVDESK_CLAUDE_CONFIG_DIR", dir_.string());
        if (createFile) {
            std::ofstream f(dir_ / ".claude.json", std::ios::binary | std::ios::trunc);
            f << R"({"numStartups": 7, "mcpServers": {"codegraph": {"type": "stdio"}}})";
        }
    }
    ~CcConfigGuard() {
        test_support::setEnvVar("DEVDESK_CLAUDE_CONFIG_DIR", "");
        std::error_code ec;
        std::filesystem::remove_all(dir_, ec);
    }
    CcConfigGuard(const CcConfigGuard&) = delete;
    CcConfigGuard& operator=(const CcConfigGuard&) = delete;
    std::filesystem::path configFile() const { return dir_ / ".claude.json"; }
    std::filesystem::path dir_;
};

// need#572：ZCode 宿主三态夹具——隔离真实 ~/.zcode/cli：覆盖平台 home env
//（Windows=USERPROFILE / 其余=HOME，与 paths_win/paths_macos 同源）到临时目录，
// 按需建/不建 cli 目录、按需建/不建 config.json。析构恢复原值并清理。
// ⚠ 仅覆盖 zcodeConfigFile 读取链（claude 走 DEVDESK_CLAUDE_CONFIG_DIR 独立隔离）。
const char* zcHomeEnvName() {
#if defined(_WIN32)
    return "USERPROFILE";
#else
    return "HOME";
#endif
}
struct ZcHostGuard {
    // cliDir：建 ~/.zcode/cli 目录（宿主判定 = 已安装）；json：再建 config.json
    explicit ZcHostGuard(bool cliDir, bool json) {
        const char* saved = std::getenv(zcHomeEnvName());
        savedHome_ = saved ? saved : std::string();
        home_ = test_temp::tempPath("zc_host_cfg");
        std::error_code ec;
        if (cliDir) {
            std::filesystem::create_directories(home_ / ".zcode" / "cli", ec);
        }
        if (cliDir && json) {
            std::ofstream f(home_ / ".zcode" / "cli" / "config.json",
                            std::ios::binary | std::ios::trunc);
            f << "{}";
        }
        test_support::setEnvVar(zcHomeEnvName(), home_.string());
    }
    ~ZcHostGuard() {
        test_support::setEnvVar(zcHomeEnvName(), savedHome_);
        std::error_code ec;
        std::filesystem::remove_all(home_, ec);
    }
    ZcHostGuard(const ZcHostGuard&) = delete;
    ZcHostGuard& operator=(const ZcHostGuard&) = delete;
    std::filesystem::path configFile() const {
        return home_ / ".zcode" / "cli" / "config.json";
    }
    std::filesystem::path home_;
    std::string savedHome_;
};

// need244 测试辅助：JSON 解析成对象（失败返回空对象，由断言处判红）与键拼接打印
platform::json::JsonObject pjParse(const std::string& text) {
    const auto parsed = platform::json::parse(text);
    if (parsed.isFail() || !parsed.value().isObject()) return platform::json::JsonObject();
    return parsed.value().asObject();
}

std::string joinKeys(const std::vector<std::string>& keys) {
    std::string out = "[";
    for (std::size_t i = 0; i < keys.size(); ++i) {
        if (i != 0) out += ",";
        out += keys[i];
    }
    return out + "]";
}

// components::button 的文案节点：有 hover/pressed 逐态字时为 <id>.text.normal，
// 否则为 <id>.text（见 EUI-NEO/components/button.h 的 hasText 两分支）
const core::dsl::Element* buttonLabel(const eui::Ui& ui, const std::string& id) {
    if (const auto* n = ui.find(id + ".text.normal"); n != nullptr) return n;
    return ui.find(id + ".text");
}

// 打开某工具详情弹窗并回一帧
void openDetailOf(McpPageModule& mod, eui::Ui& ui, const eui::Screen& screen,
                  const char* toolName, const char* frame) {
    composeFrame(mod, ui, screen, frame);
    ui.find(std::string("mcp.card.") + toolName + ".hit")->onClick();
    composeFrame(mod, ui, screen, (std::string(frame) + "_d").c_str());
}

} // namespace

// 页头卡默认折叠（收起宿主安装区+破坏性开关）；点折叠区展开、再点收起；
// 固定区高与列表滚动区高随折叠态同步派生；切页重进（onPageEnter）**保持**展开态
//（need#597 #641⑥ 走查项：旧口径每次进页复位，频繁切页每次重新展开）。
// need#572：整卡可点（hit = 全卡透明 rect）；箭头 fa-chevron-right 14px
// 真居中（行高 = fs×1.15），展开旋 90°；破坏性开关行收在折叠区内。
REGISTER_TEST(mcp_page_head_collapse_toggle,
              "mcp_page: 页头卡默认折叠（卡高 < 展开态），整卡点开/收起，列表区高随之派生", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    BridgeGuard bridge;
    g_bridge = BridgeState{};
    g_bridge.running = true;
    g_bridge.port = 8888;
    CcConfigGuard cfg(true);
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_head_col_1");

    // 1. 默认折叠态：卡高 118 < 展开态 320；标题/副标题/状态行在场；宿主区与
    //    破坏性开关行均未挂（同收在折叠区内）
    DOCTEST_REQUIRE_FIND(headCollapsed, ui.find("mcp.head"));
    DOCTEST_CHECK_EQ(headCollapsed->frame.height, hostDesign::kCollapsedCardH);
    DOCTEST_CHECK(headCollapsed->frame.height < hostDesign::kCardH);
    DOCTEST_CHECK_NE(ui.find("mcp.title"), nullptr);
    DOCTEST_CHECK_NE(ui.find("mcp.subtitle"), nullptr);
    DOCTEST_CHECK_NE(ui.find("mcp.status.text"), nullptr);
    DOCTEST_CHECK(ui.find("mcp.head.host.claude.btn.bg") == nullptr);
    DOCTEST_REQUIRE_FIND(collapseBtn, ui.find("mcp.head.collapse"));
    DOCTEST_REQUIRE(collapseBtn->onClick != nullptr);
    // 整卡可点：hit 面覆盖整卡（need#572）
    DOCTEST_CHECK_EQ(collapseBtn->frame.width, headCollapsed->frame.width);
    DOCTEST_CHECK_EQ(collapseBtn->frame.height, headCollapsed->frame.height);
    DOCTEST_REQUIRE_FIND(collapseIcon, ui.find("mcp.head.collapse.icon"));
    DOCTEST_CHECK_EQ(collapseIcon->text, eui::utf8(0xF054u));  // fa-chevron-right
    DOCTEST_CHECK_EQ(collapseIcon->fontSize, core::theme::scaled(14.0f));
    // 真居中（bug#565 同族）：行盒 = 字高×1.15，钉在标题行盒内居中
    const float expectIconH = core::theme::scaled(14.0f) * 1.15f;
    DOCTEST_CHECK(std::fabs(collapseIcon->height.value - expectIconH) < 0.01f);
    DOCTEST_CHECK_EQ(collapseIcon->transform.rotate, 0.0f);
    DOCTEST_CHECK(ui.find("mcp.head.divider") == nullptr);
    DOCTEST_CHECK(ui.find("mcp.head.host.label") == nullptr);
    DOCTEST_CHECK(ui.find("mcp.head.host.claude.btn.bg") == nullptr);
    DOCTEST_CHECK(ui.find("mcp.head.host.zcode.btn.bg") == nullptr);
    DOCTEST_REQUIRE_FIND(listCollapsed, ui.find("mcp.list.scroll"));
    const float expectedCollapsedListH =
        screen.height - hostDesign::kCollapsedHeaderH;
    DOCTEST_CHECK_EQ(listCollapsed->frame.height, expectedCollapsedListH);

    // 2. 点折叠区后展开：卡高 336（四宿主行），箭头旋 90°，列表区高相应收缩
    DOCTEST_REQUIRE(clickHeadCollapse(mod, ui, screen, "mcp_head_col_2"));
    DOCTEST_REQUIRE_FIND(headExpanded, ui.find("mcp.head"));
    DOCTEST_CHECK_EQ(headExpanded->frame.height, hostDesign::kCardH);
    DOCTEST_CHECK_NE(ui.find("mcp.head.divider"), nullptr);
    DOCTEST_CHECK_NE(ui.find("mcp.head.host.label"), nullptr);
    DOCTEST_CHECK_NE(ui.find("mcp.head.host.claude.btn.bg"), nullptr);
    DOCTEST_CHECK_NE(ui.find("mcp.head.host.dsh.btn.bg"), nullptr);
    DOCTEST_CHECK_NE(ui.find("mcp.head.host.omp.btn.bg"), nullptr);
    DOCTEST_REQUIRE_FIND(collapseIconOpen, ui.find("mcp.head.collapse.icon"));
    DOCTEST_CHECK(std::fabs(collapseIconOpen->transform.rotate - 1.5707963f) < 0.01f);
    DOCTEST_REQUIRE_FIND(listExpanded, ui.find("mcp.list.scroll"));
    const float expectedExpandedListH =
        screen.height - hostDesign::kExpandedHeaderH;
    DOCTEST_CHECK_EQ(listExpanded->frame.height, expectedExpandedListH);
    DOCTEST_CHECK(expectedCollapsedListH > expectedExpandedListH);

    // 3. 再点收起：回到 118，宿主安装区卸载，箭头归零，列表区恢复
    DOCTEST_REQUIRE(clickHeadCollapse(mod, ui, screen, "mcp_head_col_3"));
    DOCTEST_REQUIRE_FIND(headClosedAgain, ui.find("mcp.head"));
    DOCTEST_CHECK_EQ(headClosedAgain->frame.height, hostDesign::kCollapsedCardH);
    DOCTEST_CHECK(ui.find("mcp.head.divider") == nullptr);
    DOCTEST_CHECK(ui.find("mcp.head.host.claude.btn.bg") == nullptr);
    DOCTEST_REQUIRE_FIND(collapseIconClosed, ui.find("mcp.head.collapse.icon"));
    DOCTEST_CHECK_EQ(collapseIconClosed->transform.rotate, 0.0f);
    DOCTEST_REQUIRE_FIND(listClosedAgain, ui.find("mcp.list.scroll"));
    DOCTEST_CHECK_EQ(listClosedAgain->frame.height, expectedCollapsedListH);

    // 4. need#597 #641⑥：展开后切页重进**保持**展开（冷启折叠由构造/onStart 保证）
    DOCTEST_REQUIRE(clickHeadCollapse(mod, ui, screen, "mcp_head_col_4"));
    DOCTEST_CHECK_EQ(ui.find("mcp.head")->frame.height, hostDesign::kCardH);
    mod.onPageEnter();
    composeFrame(mod, ui, screen, "mcp_head_col_5");
    DOCTEST_CHECK_EQ(ui.find("mcp.head")->frame.height, hostDesign::kCardH);
    DOCTEST_CHECK_NE(ui.find("mcp.head.divider"), nullptr);
    return true;
})

// 展开态页头四宿主行镜像（Claude/ZCode/dsh/omp，行距 8），右锚钮 160×32 右缘对齐卡内边距
REGISTER_TEST(mcp_page_host_rows_geometry,
              "mcp_page: 展开态页头四宿主行镜像——钮 160×32 右锚对齐，行序 Claude/ZCode/dsh/omp", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    BridgeGuard bridge;
    g_bridge = BridgeState{};
    g_bridge.running = true;
    g_bridge.port = 8888;
    CcConfigGuard cfg(true);
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_host_geo");
    DOCTEST_REQUIRE(clickHeadCollapse(mod, ui, screen, "mcp_host_geo_open"));

    const auto* claude = ui.find("mcp.head.host.claude.btn.bg");
    const auto* zcode = ui.find("mcp.head.host.zcode.btn.bg");
    const auto* dsh = ui.find("mcp.head.host.dsh.btn.bg");
    const auto* omp = ui.find("mcp.head.host.omp.btn.bg");
    DOCTEST_REQUIRE(zcode != nullptr);
    DOCTEST_REQUIRE(dsh != nullptr);
    DOCTEST_REQUIRE(omp != nullptr);
    DOCTEST_CHECK_EQ(claude->frame.width, hostDesign::kBtnW);
    DOCTEST_CHECK_EQ(claude->frame.height, hostDesign::kBtnH);
    DOCTEST_CHECK_EQ(zcode->frame.width, hostDesign::kBtnW);
    DOCTEST_CHECK_EQ(dsh->frame.width, hostDesign::kBtnW);
    DOCTEST_CHECK_EQ(omp->frame.width, hostDesign::kBtnW);
    // 两宿主互为镜像：钮右缘同一垂线（右锛 = 卡右 − 24）
    const float claudeRight = claude->frame.x + claude->frame.width;
    const float zcodeRight = zcode->frame.x + zcode->frame.width;
    const float dshRight = dsh->frame.x + dsh->frame.width;
    const float ompRight = omp->frame.x + omp->frame.width;
    DOCTEST_CHECK_EQ(claudeRight, zcodeRight);
    DOCTEST_CHECK_EQ(claudeRight, dshRight);
    DOCTEST_CHECK_EQ(claudeRight, ompRight);
    // 行序与行距：四行等距，差值 = 行高 + 行距
    DOCTEST_CHECK_EQ(zcode->frame.y - claude->frame.y,
                     hostDesign::kRowH + hostDesign::kRowGap);
    DOCTEST_CHECK_EQ(dsh->frame.y - zcode->frame.y,
                     hostDesign::kRowH + hostDesign::kRowGap);
    DOCTEST_CHECK_EQ(omp->frame.y - dsh->frame.y,
                     hostDesign::kRowH + hostDesign::kRowGap);
    // 钉位锛链齐备（dot / 宿主名 / 状态词）+ 标签行/分隔线
    DOCTEST_CHECK_NE(ui.find("mcp.head.host.claude.dot"), nullptr);
    const auto* claudeName = ui.find("mcp.head.host.claude.name");
    const auto* zcodeName = ui.find("mcp.head.host.zcode.name");
    const auto* dshName = ui.find("mcp.head.host.dsh.name");
    const auto* ompName = ui.find("mcp.head.host.omp.name");
    DOCTEST_REQUIRE(claudeName != nullptr);
    DOCTEST_REQUIRE(zcodeName != nullptr);
    DOCTEST_CHECK_EQ(claudeName->text, std::string("Claude Code"));
    DOCTEST_CHECK_EQ(zcodeName->text, std::string("ZCode"));
    DOCTEST_REQUIRE(dshName != nullptr);
    DOCTEST_REQUIRE(ompName != nullptr);
    DOCTEST_CHECK_EQ(dshName->text, std::string("dsh"));
    DOCTEST_CHECK_EQ(ompName->text, std::string("omp"));
    DOCTEST_CHECK_NE(ui.find("mcp.head.host.dsh.state"), nullptr);
    DOCTEST_CHECK_NE(ui.find("mcp.head.host.omp.state"), nullptr);
    DOCTEST_CHECK_NE(ui.find("mcp.head.host.label"), nullptr);
    DOCTEST_CHECK_NE(ui.find("mcp.head.divider"), nullptr);
    // 页头卡展开态（四宿主行收在折叠区，卡随内容长高）
    DOCTEST_REQUIRE_FIND(head, ui.find("mcp.head"));
    DOCTEST_CHECK_EQ(head->frame.height, hostDesign::kCardH);
    // 钮在卡内（右缘不越卡内边距 24）
    DOCTEST_CHECK(claudeRight <= head->frame.x + head->frame.width -
                                       hostDesign::kHeadPad + 0.5f);
    return true;
})

// need394 F-3：未装 + 服务运行 → 页头「安装到 Claude Code」可点；点击写盘后立刻
// 翻卸载文案 + 待重启 hint，再点恢复（入口已从弹窗迁到页头固定区）
REGISTER_TEST(mcp_page_host_install_then_uninstall,
              "mcp_page: need394 页头未装=安装文案；点击写盘后立刻变卸载文案，再点恢复", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    BridgeGuard bridge;
    g_bridge = BridgeState{};
    g_bridge.running = true;
    g_bridge.port = 8888;
    CcConfigGuard cfg(true);
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_cc_inst");
    DOCTEST_REQUIRE(clickHeadCollapse(mod, ui, screen, "mcp_cc_inst_open"));

    const auto* label = buttonLabel(ui, "mcp.head.host.claude.btn");
    DOCTEST_REQUIRE(label != nullptr);
    DOCTEST_CHECK_EQ(label->text, std::string("安装到 Claude Code"));
    DOCTEST_CHECK_FALSE(ui.find("mcp.head.host.claude.btn.bg")->disabled);

    ui.find("mcp.head.host.claude.btn.bg")->onClick();
    composeFrame(mod, ui, screen, "mcp_cc_inst_2");
    const auto* label2 = buttonLabel(ui, "mcp.head.host.claude.btn");
    DOCTEST_REQUIRE(label2 != nullptr);
    DOCTEST_CHECK_EQ(label2->text, std::string("从 Claude Code 卸载"));
    // 落盘内容：devdesk 条目 = http + 当前端口，其余字段保留
    const std::string written = core::readTextFile(cfg.configFile());
    DOCTEST_CHECK(written.find("\"devdesk\"") != std::string::npos);
    DOCTEST_CHECK(written.find("http://127.0.0.1:8888/mcp") != std::string::npos);
    DOCTEST_CHECK(written.find("\"codegraph\"") != std::string::npos);
    DOCTEST_CHECK(written.find("\"numStartups\"") != std::string::npos);
    // 审计 P1-4：安装成功就地提示「需重启 Claude Code 生效」（写入 ≠ 立即生效）
    {
        DOCTEST_REQUIRE_FIND(hint, ui.find("mcp.head.host.claude.hint"));
        DOCTEST_CHECK(hint->text.find("重启 Claude Code") != std::string::npos);
    }

    ui.find("mcp.head.host.claude.btn.bg")->onClick();
    composeFrame(mod, ui, screen, "mcp_cc_inst_3");
    DOCTEST_CHECK_EQ(buttonLabel(ui, "mcp.head.host.claude.btn")->text,
                     std::string("安装到 Claude Code"));
    const std::string after = core::readTextFile(cfg.configFile());
    DOCTEST_CHECK(after.find("\"devdesk\"") == std::string::npos);
    DOCTEST_CHECK(after.find("\"codegraph\"") != std::string::npos);
    // 卸载成功后「待重启」提示清空（hint 槽不再显示过期提示）
    DOCTEST_CHECK(ui.find("mcp.head.host.claude.hint") == nullptr);
    return true;
})

// 服务未运行 → 置灰 + 提示；没有 ~/.claude.json → 置灰 + 未检测到，且不创建文件
REGISTER_TEST(mcp_page_host_btn_gating,
              "mcp_page: need394 服务未运行/无 .claude.json → 页头钮置灰并给提示，不建文件", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    const eui::Screen screen = makeScreen();

    {  // 服务未运行（有文件）
        McpPageModule mod(reg);
        BridgeGuard bridge;
        g_bridge = BridgeState{};  // running=false
        CcConfigGuard cfg(true);
        eui::Ui ui;
        composeFrame(mod, ui, screen, "mcp_cc_gate_1");
        DOCTEST_REQUIRE(clickHeadCollapse(mod, ui, screen, "mcp_cc_gate_1_open"));
        DOCTEST_CHECK(ui.find("mcp.head.host.claude.btn.bg")->disabled);
        DOCTEST_REQUIRE_FIND(hint, ui.find("mcp.head.host.claude.hint"));
        DOCTEST_CHECK(hint->text.find("请先启动 MCP 服务") != std::string::npos);
        // need#597 #641①：服务未启提示点名页内入口（死胡同消除）
        DOCTEST_CHECK(hint->text.find("启动服务") != std::string::npos);
        // 两宿主各有一行提示槽（文案随宿主文件存在性而变化，只验在场）
        DOCTEST_CHECK_NE(ui.find("mcp.head.host.zcode.hint"), nullptr);
    }
    {  // 没有 .claude.json
        McpPageModule mod(reg);
        BridgeGuard bridge;
        g_bridge = BridgeState{};
        g_bridge.running = true;
        g_bridge.port = 8888;
        CcConfigGuard cfg(false);
        eui::Ui ui;
        composeFrame(mod, ui, screen, "mcp_cc_gate_2");
        DOCTEST_REQUIRE(clickHeadCollapse(mod, ui, screen, "mcp_cc_gate_2_open"));
        DOCTEST_CHECK(ui.find("mcp.head.host.claude.btn.bg")->disabled);
        DOCTEST_REQUIRE_FIND(hint, ui.find("mcp.head.host.claude.hint"));
        DOCTEST_CHECK(hint->text.find("未检测到 Claude Code") != std::string::npos);
        // need#597 #641③：宿主缺失态给可执行补救指引
        DOCTEST_CHECK(hint->text.find("安装 Claude Code") != std::string::npos);
        // 禁自动创建
        DOCTEST_CHECK_FALSE(std::filesystem::exists(cfg.configFile()));
    }
    return true;
})

// need#572：ZCode 宿主三态——cli 目录缺失=未安装（置灰+目录提示）；目录在 +
// json 缺失=可装（点击真装：新建默认骨架→翻已装态）。隔离真实 ~/.zcode/cli。
REGISTER_TEST(mcp_page_zcode_host_dir_detection,
              "mcp_page: ZCode 宿主判定=cli 目录；json 缺失时点击安装新建骨架翻已装", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    const eui::Screen screen = makeScreen();

    {  // 态 1：cli 目录缺失 → 置灰 + 「目录不存在」提示，点击不建任何文件
        McpPageModule mod(reg);
        BridgeGuard bridge;
        g_bridge = BridgeState{};
        g_bridge.running = true;
        g_bridge.port = 8888;
        CcConfigGuard ccCfg(true);
        ZcHostGuard zc(false, false);
        eui::Ui ui;
        composeFrame(mod, ui, screen, "mcp_zc_dir_1");
        DOCTEST_REQUIRE(clickHeadCollapse(mod, ui, screen, "mcp_zc_dir_1_open"));
        DOCTEST_CHECK(ui.find("mcp.head.host.zcode.btn.bg")->disabled);
        DOCTEST_REQUIRE_FIND(hint, ui.find("mcp.head.host.zcode.hint"));
        DOCTEST_CHECK(hint->text.find("未检测到 ZCode") != std::string::npos);
        DOCTEST_CHECK(hint->text.find("目录不存在") != std::string::npos);
        DOCTEST_CHECK_FALSE(std::filesystem::exists(zc.configFile()));
    }
    {  // 态 2：cli 目录在 + json 缺失 → 按钮可点（安装到 ZCode）、无提示；
        // 真点击 → json 新建默认骨架（devdesk 条目）→ 状态翻「已安装」
        McpPageModule mod(reg);
        BridgeGuard bridge;
        g_bridge = BridgeState{};
        g_bridge.running = true;
        g_bridge.port = 8888;
        CcConfigGuard ccCfg(true);
        ZcHostGuard zc(true, false);
        eui::Ui ui;
        composeFrame(mod, ui, screen, "mcp_zc_dir_2");
        DOCTEST_REQUIRE(clickHeadCollapse(mod, ui, screen, "mcp_zc_dir_2_open"));
        DOCTEST_REQUIRE_FIND(btnBg, ui.find("mcp.head.host.zcode.btn.bg"));
        DOCTEST_CHECK_FALSE(btnBg->disabled);
        DOCTEST_CHECK_EQ(buttonLabel(ui, "mcp.head.host.zcode.btn")->text,
                         std::string("安装到 ZCode"));
        // json 缺失不再是「未检测到」（宿主判定已改目录口径）
        const auto* hint2 = ui.find("mcp.head.host.zcode.hint");
        if (hint2 != nullptr) {
            DOCTEST_CHECK(hint2->text.find("未检测到") == std::string::npos);
        }

        btnBg->onClick();   // 真安装：写盘走 zc::installServerFile 新建骨架
        composeFrame(mod, ui, screen, "mcp_zc_dir_2b");
        DOCTEST_CHECK(std::filesystem::exists(zc.configFile()));
        const auto writtenRoot = pjParse(core::readTextFile(zc.configFile()));
        const auto writtenServers =
            writtenRoot.get("mcp").asObject().get("servers").asObject();
        DOCTEST_REQUIRE(writtenServers.has("devdesk"));
        const auto writtenEntry = writtenServers.get("devdesk").asObject();
        DOCTEST_CHECK_EQ(writtenEntry.get("url").asString(),
                         std::string("http://127.0.0.1:8888/mcp"));
        DOCTEST_CHECK(writtenEntry.get("enabled").asBool());
        DOCTEST_CHECK_EQ(writtenEntry.get("type").asString(),
                         std::string("http"));
        // 状态翻已装（安装按钮变卸载文案）
        DOCTEST_CHECK_EQ(buttonLabel(ui, "mcp.head.host.zcode.btn")->text,
                         std::string("从 ZCode 卸载"));
        DOCTEST_REQUIRE_FIND(stateWord, ui.find("mcp.head.host.zcode.state"));
        DOCTEST_CHECK_EQ(stateWord->text, std::string("已安装"));
    }
    return true;
})

// need#616：dsh / omp 宿主行——目录缺失=未安装（置灰）；目录在 + 文件缺失=可装，
// 点击真装（写盘 → 翻已装态）。隔离真实 ~/.dsh / ~/.omp。
namespace {

struct DshHomeGuard {
    DshHomeGuard(bool profileDir, bool patchFile) {
        const char* savedHome = std::getenv(zcHomeEnvName());
        savedHome_ = savedHome ? savedHome : std::string();
        const char* savedDshHome = std::getenv("DSH_HOME");
        savedDshHome_ = savedDshHome ? savedDshHome : std::string();
        home_ = test_temp::tempPath("dsh_host_cfg");
        std::error_code ec;
        if (profileDir) {
            std::filesystem::create_directories(home_ / ".dsh" / "profiles" / "desktop",
                                                ec);
        }
        if (profileDir && patchFile) {
            std::ofstream f(home_ / ".dsh" / "profiles" / "desktop" /
                                "cordis.patch.yml",
                            std::ios::binary | std::ios::trunc);
            f << "- id: other\n  name: \"@deepseek-ai/dsh-other\"\n";
        }
        test_support::setEnvVar(zcHomeEnvName(), home_.string());
        test_support::setEnvVar("DSH_HOME", (home_ / ".dsh").string());
    }
    ~DshHomeGuard() {
        test_support::setEnvVar(zcHomeEnvName(), savedHome_);
        test_support::setEnvVar("DSH_HOME", savedDshHome_);
        std::error_code ec;
        std::filesystem::remove_all(home_, ec);
    }
    DshHomeGuard(const DshHomeGuard&) = delete;
    DshHomeGuard& operator=(const DshHomeGuard&) = delete;
    std::filesystem::path patchFile() const {
        return home_ / ".dsh" / "profiles" / "desktop" / "cordis.patch.yml";
    }
    std::filesystem::path home_;
    std::string savedHome_;
    std::string savedDshHome_;
};

struct OmpHomeGuard {
    explicit OmpHomeGuard(bool agentDir) {
        const char* savedHome = std::getenv(zcHomeEnvName());
        savedHome_ = savedHome ? savedHome : std::string();
        home_ = test_temp::tempPath("omp_host_cfg");
        std::error_code ec;
        if (agentDir) {
            std::filesystem::create_directories(home_ / ".omp" / "agent", ec);
        }
        test_support::setEnvVar(zcHomeEnvName(), home_.string());
    }
    ~OmpHomeGuard() {
        test_support::setEnvVar(zcHomeEnvName(), savedHome_);
        std::error_code ec;
        std::filesystem::remove_all(home_, ec);
    }
    OmpHomeGuard(const OmpHomeGuard&) = delete;
    OmpHomeGuard& operator=(const OmpHomeGuard&) = delete;
    std::filesystem::path mcpFile() const {
        return home_ / ".omp" / "agent" / "mcp.json";
    }
    std::filesystem::path home_;
    std::string savedHome_;
};

}  // namespace

REGISTER_TEST(mcp_page_dsh_omp_host_dir_detection,
              "mcp_page: dsh/omp 宿主判定=目录；文件缺失时点击安装新建并翻已装", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    const eui::Screen screen = makeScreen();

    {  // dsh：profile 目录缺失 → 置灰 + 提示，不建文件
        McpPageModule mod(reg);
        BridgeGuard bridge;
        g_bridge = BridgeState{};
        g_bridge.running = true;
        g_bridge.port = 8888;
        CcConfigGuard ccCfg(true);
        DshHomeGuard dsh(false, false);
        eui::Ui ui;
        composeFrame(mod, ui, screen, "mcp_dsh_dir_1");
        DOCTEST_REQUIRE(clickHeadCollapse(mod, ui, screen, "mcp_dsh_dir_1_open"));
        DOCTEST_CHECK(ui.find("mcp.head.host.dsh.btn.bg")->disabled);
        DOCTEST_REQUIRE_FIND(hint, ui.find("mcp.head.host.dsh.hint"));
        DOCTEST_CHECK(hint->text.find("未检测到 dsh") != std::string::npos);
        DOCTEST_CHECK_FALSE(std::filesystem::exists(dsh.patchFile()));
    }
    {  // dsh：目录在 + patch 缺失 → 点击安装 → 写盘 → 翻已装
        McpPageModule mod(reg);
        BridgeGuard bridge;
        g_bridge = BridgeState{};
        g_bridge.running = true;
        g_bridge.port = 8888;
        CcConfigGuard ccCfg(true);
        DshHomeGuard dsh(true, false);
        eui::Ui ui;
        composeFrame(mod, ui, screen, "mcp_dsh_dir_2");
        DOCTEST_REQUIRE(clickHeadCollapse(mod, ui, screen, "mcp_dsh_dir_2_open"));
        const auto* btnBg = ui.find("mcp.head.host.dsh.btn.bg");
        DOCTEST_REQUIRE(btnBg != nullptr);
        DOCTEST_CHECK_FALSE(btnBg->disabled);
        btnBg->onClick();
        composeFrame(mod, ui, screen, "mcp_dsh_dir_2b");
        const std::string written = core::readTextFile(dsh.patchFile());
        DOCTEST_CHECK(written.find("url: http://127.0.0.1:8888/mcp") !=
                      std::string::npos);
        DOCTEST_CHECK_EQ(buttonLabel(ui, "mcp.head.host.dsh.btn")->text,
                         std::string("从 dsh 卸载"));
    }
    {  // omp：agent 目录缺失 → 置灰 + 提示，不建文件
        McpPageModule mod(reg);
        BridgeGuard bridge;
        g_bridge = BridgeState{};
        g_bridge.running = true;
        g_bridge.port = 8888;
        CcConfigGuard ccCfg(true);
        OmpHomeGuard omp(false);
        eui::Ui ui;
        composeFrame(mod, ui, screen, "mcp_omp_dir_1");
        DOCTEST_REQUIRE(clickHeadCollapse(mod, ui, screen, "mcp_omp_dir_1_open"));
        DOCTEST_CHECK(ui.find("mcp.head.host.omp.btn.bg")->disabled);
        DOCTEST_REQUIRE_FIND(hint, ui.find("mcp.head.host.omp.hint"));
        DOCTEST_CHECK(hint->text.find("未检测到 omp") != std::string::npos);
        DOCTEST_CHECK_FALSE(std::filesystem::exists(omp.mcpFile()));
    }
    {  // omp：目录在 + json 缺失 → 点击安装 → 写盘 → 翻已装
        McpPageModule mod(reg);
        BridgeGuard bridge;
        g_bridge = BridgeState{};
        g_bridge.running = true;
        g_bridge.port = 8888;
        CcConfigGuard ccCfg(true);
        OmpHomeGuard omp(true);
        eui::Ui ui;
        composeFrame(mod, ui, screen, "mcp_omp_dir_2");
        DOCTEST_REQUIRE(clickHeadCollapse(mod, ui, screen, "mcp_omp_dir_2_open"));
        const auto* btnBg = ui.find("mcp.head.host.omp.btn.bg");
        DOCTEST_REQUIRE(btnBg != nullptr);
        DOCTEST_CHECK_FALSE(btnBg->disabled);
        btnBg->onClick();
        composeFrame(mod, ui, screen, "mcp_omp_dir_2b");
        const std::string written = core::readTextFile(omp.mcpFile());
        DOCTEST_CHECK(written.find("\"devdesk\"") != std::string::npos);
        DOCTEST_CHECK(written.find("http://127.0.0.1:8888/mcp") != std::string::npos);
        DOCTEST_CHECK_EQ(buttonLabel(ui, "mcp.head.host.omp.btn")->text,
                         std::string("从 omp 卸载"));
    }
    return true;
})

// 点击链 × 真实 105KB 配置副本（need244 实测证据）：把用户真实 ~/.claude.json
// 整份复制进隔离目录后走**真按钮点击**（onClick → toggleClaudeInstall →
// installServerFile/removeServerFile），断言安装/卸载两侧内容。不碰真文件。
REGISTER_TEST(mcp_page_claude_click_on_real_config_copy,
              "mcp_page: need244 真点击安装/卸载（自洽夹具副本），其余顶层键与既有 server 全保", {
    // 2026-11-25 改为自洽夹具（kCcClickFixture）：本机真实 ~/.claude.json 已被
    // 运行中的 App 装上 devdesk（8931），页头初始态变「从 Claude Code 卸载」、真点击
    // 走卸载而非安装（环境漂移，非实现回归）。夹具保留原防回归判据：安装只加
    // devdesk，其余顶层键/既有 server 全保；卸载回到原状。
    const std::string original = kCcClickFixture;

    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    BridgeGuard bridge;
    g_bridge = BridgeState{};
    g_bridge.running = true;
    g_bridge.port = 8888;
    CcConfigGuard cfg(false);
    {  // 真文件副本入隔离目录
        std::ofstream f(cfg.configFile(), std::ios::binary | std::ios::trunc);
        DOCTEST_REQUIRE(static_cast<bool>(f));
        f << original;
    }
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_cc_real");
    DOCTEST_REQUIRE(clickHeadCollapse(mod, ui, screen, "mcp_cc_real_open"));

    const auto* label = buttonLabel(ui, "mcp.head.host.claude.btn");
    DOCTEST_REQUIRE(label != nullptr);
    DOCTEST_CHECK_EQ(label->text, std::string("安装到 Claude Code"));
    DOCTEST_CHECK_FALSE(ui.find("mcp.head.host.claude.btn.bg")->disabled);
    DOCTEST_CHECK(ui.find("mcp.head.host.claude.hint") == nullptr);  // 可操作态无提示

    ui.find("mcp.head.host.claude.btn.bg")->onClick();
    composeFrame(mod, ui, screen, "mcp_cc_real_2");
    const std::string installedText = core::readTextFile(cfg.configFile());
    DOCTEST_CHECK(installedText.find("\"devdesk\"") != std::string::npos);
    DOCTEST_CHECK(installedText.find("http://127.0.0.1:8888/mcp") != std::string::npos);
    DOCTEST_CHECK_EQ(buttonLabel(ui, "mcp.head.host.claude.btn")->text,
                     std::string("从 Claude Code 卸载"));
    // 其余顶层字段与既有 server 全保（真文件 51 个顶层键）
    {
        const auto before = pjParse(original);
        const auto after = pjParse(installedText);
        DOCTEST_CHECK_EQ(after.keys().size(), before.keys().size());
        for (const std::string& key : before.keys()) {
            DOCTEST_CHECK_MESSAGE(after.has(key), "安装后丢顶层键: " + key);
        }
        const auto servers = after.get("mcpServers").asObject();
        DOCTEST_CHECK(servers.has("devdesk"));
        for (const std::string& key : before.get("mcpServers").asObject().keys()) {
            DOCTEST_CHECK_MESSAGE(servers.has(key), "安装后丢既有 server: " + key);
        }
        std::printf("[click-e2e] after install: bytes=%zu topKeys=%zu servers=%zu\n",
                    installedText.size(), after.keys().size(), servers.keys().size());
    }

    ui.find("mcp.head.host.claude.btn.bg")->onClick();
    composeFrame(mod, ui, screen, "mcp_cc_real_3");
    const std::string restoredText = core::readTextFile(cfg.configFile());
    DOCTEST_CHECK(restoredText.find("\"devdesk\"") == std::string::npos);
    DOCTEST_CHECK_EQ(buttonLabel(ui, "mcp.head.host.claude.btn")->text,
                     std::string("安装到 Claude Code"));
    {
        const auto before = pjParse(original);
        const auto after = pjParse(restoredText);
        DOCTEST_CHECK_EQ(after.keys().size(), before.keys().size());
        const auto beforeServers = before.get("mcpServers").asObject();
        const auto afterServers = after.get("mcpServers").asObject();
        DOCTEST_CHECK_EQ(afterServers.keys().size(), beforeServers.keys().size());
        for (const std::string& key : beforeServers.keys()) {
            DOCTEST_CHECK_MESSAGE(afterServers.has(key), "卸载后丢既有 server: " + key);
        }
        std::printf("[click-e2e] after remove: bytes=%zu topKeys=%zu servers=%s\n",
                    restoredText.size(), after.keys().size(),
                    joinKeys(afterServers.keys()).c_str());
    }
    return true;
})

// need394 F-3/D-2：外置=迁移非复制——详情弹窗不再绘制任何安装/卸载/提示槽元素，
// 弹窗从 516 收缩到 480，结果区回到 86 高，操作行只剩单行 [关闭][试一下]
REGISTER_TEST(mcp_page_dialog_no_install_rows,
              "mcp_page: need394 弹窗 600×480——无安装行/提示槽，结果区 46 高（迁壳后口径），操作行单行", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    BridgeGuard bridge;
    g_bridge = BridgeState{};
    g_bridge.running = true;
    g_bridge.port = 8888;
    CcConfigGuard cfg(true);
    eui::Ui ui;
    openDetailOf(mod, ui, screen, "test_alpha_tool", "mcp_dlg_nofix");

    DOCTEST_REQUIRE_FIND(panel, ui.find("mcp.dialog.detail.panel"));
    DOCTEST_CHECK_EQ(panel->frame.width, 600.0f);
    DOCTEST_CHECK_EQ(panel->frame.height, 480.0f);  // D-2：516→480
    // 安装行/hint 槽不做任何绘制（迁移非复制）
    DOCTEST_CHECK(ui.find("mcp.dialog.detail.btn.claude.bg") == nullptr);
    DOCTEST_CHECK(ui.find("mcp.dialog.detail.btn.zcode.bg") == nullptr);
    DOCTEST_CHECK(ui.find("mcp.dialog.detail.claude.hint") == nullptr);
    DOCTEST_CHECK(ui.find("mcp.dialog.detail.zcode.hint") == nullptr);
    // 结果区：迁壳后内容净高 322（480−158 壳头尾），盒高 46（322−276）、滚动 38（322−284）
    DOCTEST_REQUIRE_FIND(resultBox, ui.find("mcp.dialog.detail.result.box"));
    DOCTEST_CHECK_EQ(resultBox->frame.height, 46.0f);
    DOCTEST_REQUIRE_FIND(scroll, ui.find("mcp.dialog.detail.result.scroll"));
    DOCTEST_CHECK_EQ(scroll->frame.height, 38.0f);
    // 操作行：关闭与试一下同行（h−52），右缘贴弹窗内边距 20
    const auto* close = ui.find("mcp.dialog.detail.btn.close.bg");
    const auto* tryBtn = ui.find("mcp.dialog.detail.btn.try.bg");
    DOCTEST_REQUIRE(close != nullptr);
    DOCTEST_REQUIRE(tryBtn != nullptr);
    DOCTEST_CHECK_EQ(close->frame.y, tryBtn->frame.y);
    DOCTEST_CHECK(close->frame.x + close->frame.width <= tryBtn->frame.x);
    DOCTEST_CHECK(tryBtn->frame.x + tryBtn->frame.width <=
                  panel->frame.x + 600.0f - 20.0f + 0.5f);
    return true;
})

// need394 F-4：详情弹窗 hero 图标族（卡面右轨图标位已删，2026-12-06）——
// 名族匹配顺序 todo → md_ → fetch/web → server/info → cube 兜底
REGISTER_TEST(mcp_page_tool_icon_family,
              "mcp_page: need394 详情 hero 图标族——todo_*=list-check、md_*=file-lines、fetch/web=globe、server/info=server", {
    core::mcp::McpToolRegistry reg;
    struct Entry {
        const char* name;
        unsigned int glyph;
    };
    const Entry entries[] = {
        {"todo_list", 0xF0AE},          // fa-list-check
        {"todo_complete", 0xF0AE},
        {"md_search", 0xF15C},          // fa-file-lines
        {"md_list_tags", 0xF15C},
        {"web_fetch_markdown", 0xF0AC},  // fa-globe
        {"devdesk_server_info", 0xF233},  // fa-server
        {"mystery_tool", 0xF1B2},        // fa-cube 兜底
    };
    for (const auto& e : entries) {
        (void)reg.registerTool(std::make_shared<FakeTool>(
            std::string(e.name), "x", R"({"type":"object","properties":{}})"));
    }
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    BridgeGuard bridge;
    g_bridge = BridgeState{};
    g_bridge.running = true;
    g_bridge.port = 8888;
    CcConfigGuard cfg(true);
    for (const auto& e : entries) {
        eui::Ui ui;
        openDetailOf(mod, ui, screen, e.name,
                     (std::string("mcp_icon_family_") + e.name).c_str());
        const auto* icon = ui.find("mcp.dialog.detail.hero.icon");
        DOCTEST_REQUIRE_MESSAGE(icon != nullptr,
                                std::string("缺图标: ") + e.name);
        DOCTEST_CHECK_MESSAGE(icon->text == eui::utf8(e.glyph),
                              std::string("码点不符: ") + e.name);
    }
    return true;
})


// ── need#533 R1a：MCP 页嵌智能体任务区（桥）────────────────────────

// 桥桩 RAII：注册/解绑 app::agent_section 四槽（探针矩形 + 计数可编程）。
namespace {
int g_probeTaskCount = -1;
bool g_probeStoreReady = false;
void probeComposeSection(eui::Ui& ui, float x, float y, float w, float h) {
    ui.rect("mcp.embed.probe")
        .position(x, y)
        .size(w, h)
        .color(core::theme::current().colors.primarySoftBg)
        .build();
}
void probeComposeOverlays(eui::Ui& ui, const eui::Screen& screen) {
    (void)ui;
    (void)screen;
}
bool probeOnKey(const eui::KeyEvent& event) {
    (void)event;
    return false;
}
app::agent_section::SectionMeasure probeMeasure() {
    return {g_probeTaskCount, g_probeStoreReady};
}
struct AgentSectionGuard {
    AgentSectionGuard() {
        app::agent_section::setHandlers(&probeMeasure, &probeComposeSection,
                                        &probeComposeOverlays, &probeOnKey);
    }
    ~AgentSectionGuard() {
        app::agent_section::setHandlers(nullptr, nullptr, nullptr, nullptr);
    }
    AgentSectionGuard(const AgentSectionGuard&) = delete;
    AgentSectionGuard& operator=(const AgentSectionGuard&) = delete;
};
}  // namespace

// 防：任务区未注册时不画（不留空洞）；注册后走 TAB 形态（任务 pane + tab 行）。
// need#572：两区归并 tab——注册后 tab 行在场、任务 pane 为 tab 0 默认内容、
// 工具区降级区头（mcp.section）不画；未注册时无 tab、工具区保持降级区头。
REGISTER_TEST(mcp_page_embed_task_section_register_toggle,
              "mcp_page: 桥注册后 TAB 行在场且任务 pane 为默认 tab；未注册降级区头整块不建", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    BridgeGuard bridge;
    g_bridge = BridgeState{};
    g_bridge.running = true;
    g_bridge.port = 8888;
    CcConfigGuard cfg(true);

    {
        // 1. 未注册：无任务区节点、无 tab 行；工具区降级区头在场（页不空洞）
        eui::Ui ui;
        composeFrame(mod, ui, screen, "mcp_embed_off");
        DOCTEST_CHECK(ui.find("mcp.embed.task") == nullptr);
        DOCTEST_CHECK(ui.find("mcp.tabs.row") == nullptr);
        DOCTEST_CHECK_NE(ui.find("mcp.section.title"), nullptr);
        DOCTEST_CHECK_NE(ui.find("mcp.grid"), nullptr);
    }
    {
        // 2. 注册（2 任务）：tab 行在场、任务 pane = 默认 tab 0、降级区头不画
        AgentSectionGuard section;
        g_probeTaskCount = 2;
        g_probeStoreReady = true;
        eui::Ui ui;
        composeFrame(mod, ui, screen, "mcp_embed_on");
        DOCTEST_REQUIRE_FIND(embed, ui.find("mcp.embed.task"));
        DOCTEST_REQUIRE_FIND(probe, ui.find("mcp.embed.probe"));
        DOCTEST_CHECK(std::fabs(probe->frame.height - embed->frame.height) <
                  mcpDesign::kEps);
        DOCTEST_REQUIRE_FIND(tabsRow, ui.find("mcp.tabs.row"));
        DOCTEST_CHECK_NE(ui.find("mcp.tabs.tab.0.hit"), nullptr);
        DOCTEST_CHECK_NE(ui.find("mcp.tabs.tab.1.hit"), nullptr);
        DOCTEST_REQUIRE_FIND(tabCount, ui.find("mcp.tabs.tabcount"));
        DOCTEST_CHECK_EQ(tabCount->text, std::string("共 2 个"));
        // tab 形态下工具区降级区头不画（标题与计数归并 tab 行）
        DOCTEST_CHECK(ui.find("mcp.section.title") == nullptr);
        // tab 行在页头卡与滚动区之间（固定区，不随内容滚）
        DOCTEST_REQUIRE_FIND(head, ui.find("mcp.head"));
        DOCTEST_REQUIRE_FIND(scroll, ui.find("mcp.list.scroll"));
        DOCTEST_CHECK(tabsRow->frame.y >= head->frame.y + head->frame.height - 0.5f);
        DOCTEST_CHECK(tabsRow->frame.y + tabsRow->frame.height <=
                      scroll->frame.y + 0.5f);
        // 区高公式单源：2 任务 × 1200 宽内容 → 列数按 gridColumns(340,560,8,3)
        // 推导（1200 视口 − 2×32 页边 = 1136 内容宽 → 3 列 1 行）
        const float expectH = app::agent_section::sectionHeight(
            embed->frame.width, {2, true}, core::theme::fontScale());
        DOCTEST_CHECK(std::fabs(embed->frame.height - expectH) < mcpDesign::kEps);
    }
    return true;
})

// need#572：TAB 切换行为——tab 1 工具 pane（任务区卸载、工具网格在场、计数随
// 活动页换），切回 tab 0 任务 pane 恢复；tab 行计数随选中 tab 的内容源。
REGISTER_TEST(mcp_page_tab_switch,
              "mcp_page: tab1→工具 pane（任务区卸载/网格在场/计数换源），tab0→任务 pane 恢复", {
    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    BridgeGuard bridge;
    g_bridge = BridgeState{};
    g_bridge.running = true;
    g_bridge.port = 8888;
    CcConfigGuard cfg(true);
    AgentSectionGuard section;
    g_probeTaskCount = 1;   // 与工具数（2）区分，钉死计数随 tab 换源
    g_probeStoreReady = true;
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_tab_1");
    // 默认 tab 0：任务 pane + 任务计数
    DOCTEST_REQUIRE(ui.find("mcp.embed.task") != nullptr);
    DOCTEST_CHECK(ui.find("mcp.grid") == nullptr);
    DOCTEST_CHECK_EQ(ui.find("mcp.tabs.tabcount")->text, std::string("共 1 个"));
    // tab 0 激活指示条在场、tab 1 无
    DOCTEST_CHECK(ui.find("mcp.tabs.tab.0.ind") != nullptr);
    DOCTEST_CHECK(ui.find("mcp.tabs.tab.1.ind") == nullptr);

    // 切 tab 1：工具 pane——任务区整块卸载，网格/空态属工具 pane，计数 = 工具数
    DOCTEST_REQUIRE_FIND(tab1Hit, ui.find("mcp.tabs.tab.1.hit"));
    DOCTEST_REQUIRE(tab1Hit->onClick != nullptr);
    tab1Hit->onClick();
    composeFrame(mod, ui, screen, "mcp_tab_2");
    DOCTEST_CHECK(ui.find("mcp.embed.task") == nullptr);
    DOCTEST_REQUIRE(ui.find("mcp.grid") != nullptr);
    DOCTEST_REQUIRE_NE(ui.find("mcp.card.test_alpha_tool"), nullptr);
    DOCTEST_CHECK(ui.find("mcp.tabs.tab.0.ind") == nullptr);
    DOCTEST_CHECK(ui.find("mcp.tabs.tab.1.ind") != nullptr);
    DOCTEST_CHECK_EQ(ui.find("mcp.tabs.tabcount")->text, std::string("共 2 个"));
    // 工具 pane 无降级区头（tab 承载标题与计数）
    DOCTEST_CHECK(ui.find("mcp.section.title") == nullptr);

    // 切回 tab 0：任务 pane 恢复
    DOCTEST_REQUIRE_FIND(tab0Hit, ui.find("mcp.tabs.tab.0.hit"));
    tab0Hit->onClick();
    composeFrame(mod, ui, screen, "mcp_tab_3");
    DOCTEST_REQUIRE(ui.find("mcp.embed.task") != nullptr);
    DOCTEST_CHECK(ui.find("mcp.grid") == nullptr);
    DOCTEST_CHECK_EQ(ui.find("mcp.tabs.tabcount")->text, std::string("共 1 个"));
    return true;
})

// 防：任务卡网格断点漂移（设计 §6 硬值：≥1036 三列 / 688–1035 两列 / <688 一列，
// 经 sectionHeight 的行数换算钉死）。
REGISTER_TEST(mcp_page_embed_task_grid_breakpoints,
              "mcp_page: 任务网格断点 3/2/1 列——sectionHeight 按行数钉死", {
    AgentSectionGuard section;
    g_probeStoreReady = true;
    // 断点硬值（设计 §6）由 sectionHeight 的行数换算钉死——该函数是 compose 的
    // 区高单源，公式红 = 页面 stack 高红：
    const float scale = core::theme::fontScale();
    const float head = app::agent_section::kSectionHeadH * scale;
    const float card = app::agent_section::kCardH * scale;
    const float gap = app::agent_section::kGridGap * scale;
    // 1100 → 3 列；7 任务 = 3 行；800 → 2 列；5 任务 = 3 行；600 → 1 列；3 任务 = 3 行
    const float h3 = app::agent_section::sectionHeight(1100.0f, {7, true}, scale);
    const float h2 = app::agent_section::sectionHeight(800.0f, {5, true}, scale);
    const float h1 = app::agent_section::sectionHeight(600.0f, {3, true}, scale);
    DOCTEST_CHECK(std::fabs(h3 - (head + 3 * card + 2 * gap)) < mcpDesign::kEps);
    DOCTEST_CHECK(std::fabs(h2 - (head + 3 * card + 2 * gap)) < mcpDesign::kEps);
    DOCTEST_CHECK(std::fabs(h1 - (head + 3 * card + 2 * gap)) < mcpDesign::kEps);
    // 列数断点反向钉：同一任务数在不同宽下列数变化 → 行数变化 → 总高变化
    // 7 任务：1100 宽 3 列 3 行；700 宽 2 列 4 行；600 宽 1 列 7 行
    const float w2 = app::agent_section::sectionHeight(700.0f, {7, true}, scale);
    const float w1 = app::agent_section::sectionHeight(600.0f, {7, true}, scale);
    DOCTEST_CHECK(std::fabs(w2 - (head + 4 * card + 3 * gap)) < mcpDesign::kEps);
    DOCTEST_CHECK(std::fabs(w1 - (head + 7 * card + 6 * gap)) < mcpDesign::kEps);
    return true;
})

REGISTER_TEST(mcp_page_task_tool_projection_card_and_click,
              "mcp_page: 用户 MCP 任务工具不上「注册的工具」区，内建工具照常展示（need#547）", {
    core::mcp::McpToolRegistry reg;
    auto taskTool = std::make_shared<FakeTool>(
        "task_7_daily_sync", "MCP 任务：Daily Sync——巡检待办",
        R"({"type":"object","properties":{"input":{"type":"string"}},"required":[]})");
    auto destrTaskTool = std::make_shared<FakeTool>(
        "task_8_cleanup", "MCP 任务：Cleanup——清理缓存",
        R"({"type":"object","properties":{"input":{"type":"string"}},"required":[]})");
    destrTaskTool->destructive = true;
    auto builtinTool = std::make_shared<FakeTool>(
        "test_builtin_probe", "内建工具探测",
        R"({"type":"object","properties":{}})");
    DOCTEST_REQUIRE(reg.registerTool(taskTool).isOk());
    DOCTEST_REQUIRE(reg.registerTool(destrTaskTool).isOk());
    DOCTEST_REQUIRE(reg.registerTool(builtinTool).isOk());

    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    BridgeGuard bridge;
    g_bridge = BridgeState{};
    g_bridge.running = true;
    g_bridge.port = 8931;

    static int64_t s_openedTaskId = 0;
    s_openedTaskId = 0;
    app::agent_section::setOpenTaskDetailHandler([](int64_t tid) { s_openedTaskId = tid; });
    struct OpenGuard {
        ~OpenGuard() { app::agent_section::setOpenTaskDetailHandler(nullptr); }
    } openGuard;
    // R2-lite 投影闸：本用例的 task_* 假工具模拟 agent 侧已注册（测试桩按名放行）
    app::agent_section::setTaskToolNamePredicate(
        [](const std::string& n) {
            return app::agent_section::parseTaskToolId(n).has_value();
        });
    struct NameGuard {
        ~NameGuard() { app::agent_section::setTaskToolNamePredicate(nullptr); }
    } nameGuard;

    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_task_proj_1");
    // need#547（老板令 2026-12-06）：用户创建的任务工具不上「注册的工具」区
    DOCTEST_CHECK(ui.find("mcp.card.task_7_daily_sync") == nullptr);
    DOCTEST_CHECK(ui.find("mcp.card.task_8_cleanup") == nullptr);
    DOCTEST_CHECK_EQ(s_openedTaskId, 0);   // 无卡可点，不触发打开详情
    // 内建工具展示不变（同一帧里仍在，带「内置」chip）
    DOCTEST_REQUIRE_NE(ui.find("mcp.card.test_builtin_probe"), nullptr);
    DOCTEST_REQUIRE_NE(ui.find("mcp.card.test_builtin_probe.tag.builtin"), nullptr);

    // 组件化后弹窗节点恒在场（open 驱动 opacity 显隐）——关态断言 = panel opacity 0
    eui::Ui ui2;
    composeFrame(mod, ui2, screen, "mcp_task_proj_2");
    DOCTEST_REQUIRE_FIND(closedPanel, ui2.find("mcp.dialog.detail.panel"));
    DOCTEST_CHECK_EQ(closedPanel->opacity, 0.0f);
    return true;
})

// need#533 B-2 回归钉（非空转版）：真 McpPageModule::compose 的 scrollView 回调
// 无 contentKey、EUI 每帧进回调 2-3 次——measure（含 prepareTaskFrame 副作用）
// 若写在回调内，uiPolling_ 期间每帧会免节流刷 2-3 次（bug418 复发）。
// 断言：在跑 run（uiPolling_ 恒真）下每帧 refreshCount 恰 +1、三帧 +3。
REGISTER_TEST(mcp_page_embed_measure_once_per_frame_with_running_run,
              "mcp_page: 在跑 run 下真 compose 每帧 refreshData 恰一次（measure 回调外单次量高回归钉）", {
    test_support::TestDb tdb("mcppage", "embedmeasure");
    module::agent::AgentModule::Deps deps;
    deps.db = &tdb.handle();
    module::agent::AgentModule agentMod(deps);
    agentMod.onStart();   // 真实安装桥（measure 跳板 + 谓词）
    module::agent::AgentStore store(tdb.handle());
    auto task = store.createTask("在跑任务", "目标", "manual", "default", 10, false);
    DOCTEST_REQUIRE(task.isOk());
    auto run = store.startRunExclusive(task.value());
    DOCTEST_REQUIRE(run.isOk());   // 在跑 run：uiPolling_ 恒真不被清

    core::mcp::McpToolRegistry reg;
    std::shared_ptr<FakeTool> alpha, beta;
    seedTwoTools(reg, alpha, beta);
    McpPageModule mod(reg);
    const eui::Screen screen = makeScreen();
    BridgeGuard bridge;
    g_bridge = BridgeState{};
    g_bridge.running = true;
    g_bridge.port = 8931;
    CcConfigGuard cfg(true);

    agentMod.setUiPollingForTest(true);
    eui::Ui ui;
    composeFrame(mod, ui, screen, "mcp_embed_measure_1");
    const int64_t afterFrame1 = agentMod.refreshCountForTest();
    composeFrame(mod, ui, screen, "mcp_embed_measure_2");
    const int64_t afterFrame2 = agentMod.refreshCountForTest();
    composeFrame(mod, ui, screen, "mcp_embed_measure_3");
    const int64_t afterFrame3 = agentMod.refreshCountForTest();

    DOCTEST_CHECK_MESSAGE(afterFrame1 - 0 >= 1,
                          "首帧量取应触发一次刷新（实际 " +
                              std::to_string(afterFrame1) + "）");
    DOCTEST_CHECK_MESSAGE(afterFrame2 - afterFrame1 == 1,
                          "第 2 帧应恰刷 1 次（实测 +" +
                              std::to_string(afterFrame2 - afterFrame1) + "）");
    DOCTEST_CHECK_MESSAGE(afterFrame3 - afterFrame2 == 1,
                          "第 3 帧应恰刷 1 次（实测 +" +
                              std::to_string(afterFrame3 - afterFrame2) + "）");
    agentMod.setUiPollingForTest(false);
    agentMod.onStop();
    return true;
})
