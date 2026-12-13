// MCP 菜单页实现：页头卡（标题/说明/状态行；整卡可点折叠——宿主安装区 +
// 破坏性工具开关默认收在折叠区内）+ TAB 行（「MCP 任务」「注册的工具」两区
// 归并切换，need#572）→ 当前 tab pane 在列表容器内自滚（外壳不滚、内容区唯一
// 自滚）→ 详情弹窗（components::dialog，关闭 = 按钮 + Esc + backdrop 三通道）→
// 「试一下」（参数表单校验 + execute 后台线程 + compose 轮询收割，禁 UI 线程直调）。
// 视觉基准 = 桌面 mcp-menu-demo.html（token 对齐，图标 FA7 码点；页内开关与
// 关闭置灰不照抄——关闭态 = 模块门控整页注销）。
#include "mcp_page_module.h"

#include "core/component_theme.h"
#include "core/logging.h"
#include "core/paths.h"  // need244：~/.claude.json 定位（claudeConfigFile）
#include "core/theme.h"
#include "core/tool.h"
#include "mcp_health_tool.h"
#include "agent_section_bridge.h"  // MCP 页嵌任务区桥（app 层缝）
#include "mcp_service_bridge.h"

#include <core/platform/platform.h>  // core::platform::requestUiUpdate（唤醒主循环）

#include "core/router.h"
#include "core/ticker.h"
#include <components/button.h>
#include <components/dialog.h>
#include <components/input.h>
#include <components/scrollview.h>
#include <components/switch.h>
#include <components/theme.h>
#include <components/tooltip.h>  // need#597 #641⑦⑧：截断文案 hover 承载全文

#include <core/render/text.h>  // core::TextPrimitive::measureTextWidth
#include <ui_kit/text_metrics.h>  // need:296 D2：估宽缓存归一

#include <eui/dsl_layout.h>
#include <eui/dsl_shapes.h>
#include <eui/dsl_text.h>

#include <platform/http_client.h>  // mcp.health 回环探活（need 219）
#include <platform/json.h>  // 池146：解析 inputSchema / 组装试跑入参

#include <ui_kit/card.h>    // cardSurface（全站填充卡口径，need143）
#include <ui_kit/empty_state.h>
#include <ui_kit/grid.h>
#include <ui_kit/materials.h>
#include <ui_kit/wtab.h>  // need#572：两区 TAB 化（wtabRow 页面级范式）
#include <ui_kit/wswitch.h>

#include <algorithm>
#include <cstdlib>  // strtoll / strtod（不抛异常的数字解析）
#include <utility>
namespace module::mcp {

namespace {

namespace pj = ::platform::json;

// mcp.health（need 219 F-05）：hub 只读诊断工具。状态源走 app::mcp 桥
//（settings 同款函数指针缝）而非直接依赖 McpService——本 TU 被探针 /
// ui_driver / github_sync_live 直编且链接集没有 devdesk_module_mcp，引库符号
// 即断链。运行中时回环 POST initialize 探活（1.5s 超时，连接拒绝即失败，
// 不挂起）；判据只看 HTTP 200（hub 为本仓实现，JSON-RPC 语义由 mcp_protocol 自管）。
constexpr long kMcpHealthProbeTimeoutMs = 1500;
constexpr const char* kMcpHealthProbeBody =
    "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{"
    "\"protocolVersion\":\"2025-06-18\",\"capabilities\":{},"
    "\"clientInfo\":{\"name\":\"devdesk-health\",\"version\":\"1.0\"}}}";

class McpHealthTool : public ::core::ITool {
public:
    std::string name() const override { return "mcp.health"; }

    std::string schemaJson() const override {
        return R"({"name":"mcp.health","description":"本机 MCP 服务健康检测（监听状态 / 注册工具数 / 回环探活），只读","input_schema":{"type":"object","properties":{}}})";
    }

    ::core::Result<::core::ToolResult> execute(
        const ::core::ToolArgs& args) override {
        (void)args;  // 无参数
        const auto live = app::mcp::status();  // running/port/lastError
        const char* state = live.running ? "running"
                            : !live.lastError.empty() ? "failed"
                                                      : "stopped";

        pj::JsonObject probe;
        if (live.running && live.port > 0) {
            platform::http::Request req;
            req.method = "POST";
            req.url = "http://127.0.0.1:" + std::to_string(live.port) + "/mcp";
            req.body = kMcpHealthProbeBody;
            req.headers["Content-Type"] = "application/json";
            req.headers["Accept"] = "application/json, text/event-stream";
            req.timeoutMs = kMcpHealthProbeTimeoutMs;
            const auto r = platform::http::send(req);
            if (!r.isOk()) {
                probe.set("ok", pj::makeBool(false));
                probe.set("reason", pj::makeString(r.errorMessage()));
            } else {
                const bool ok = r.value().statusCode == 200;
                probe.set("ok", pj::makeBool(ok));
                probe.set("reason",
                          pj::makeString(ok ? ""
                                            : "HTTP " + std::to_string(
                                                          r.value().statusCode)));
            }
        } else {
            probe.set("ok", pj::makeBool(false));
            probe.set("reason",
                      pj::makeString(!live.lastError.empty()
                                         ? live.lastError
                                         : "服务未启动"));
        }

        pj::JsonObject o;
        o.set("state", pj::makeString(state));
        o.set("port", pj::makeInt(static_cast<int64_t>(live.port)));
        o.set("tools", pj::makeInt(static_cast<int64_t>(
                           core::mcp::globalMcpTools().size())));
        o.set("lastError", pj::makeString(live.lastError));
        o.set("probe", pj::JsonValue(std::move(probe)));
        auto text = pj::stringify(pj::JsonValue(std::move(o)));
        if (text.isFail()) {
            return ::core::Result<::core::ToolResult>::fail(
                core::ErrorCode::Internal,
                "健康结果序列化失败: " + text.errorMessage());
        }
        return ::core::Result<::core::ToolResult>::ok(
            ::core::ToolResult{false, text.value()});
    }
};

} // namespace

std::shared_ptr<::core::ITool> makeMcpHealthTool() {
    return std::make_shared<McpHealthTool>();
}

namespace {

// 工具卡列宽算法（2026-11-01 F-13）：
// 原为定宽 340，1600 窗内只排 3 张（1020px），右侧空 210px。现在列宽随内容宽
// 自适应：列数按「能放下多少列最小宽」取，卡宽 = (内容宽 - 列间距×(列数-1)) / 列数。
// 区间锁 340–420：太窄描述挤、太宽一行字飘。
// 页头卡折叠箭头与宿主安装区行盒尺寸
// 折叠箭头（FA fa-chevron-right，项目图标惯例）14px 档（13–15 取中）。竖直锚=
// 标题文字墨心而非行盒中心：标题 Top 对齐 + lineHeight(titleH)，DevDeskSans 的
// hhea ascent=1.16em（titleH 即该档），基线≈titleY+titleH；标题墨带≈基线上
// 0.8em（Latin cap 0.74 / CJK 0.85），光学中心≈基线上 0.4em，比行盒中心低
// ~0.2×字号——按行盒中心居中会把图标顶高 ~4px（14px 图标肉眼可见）。EUI-NEO
// verticalAlign(Center) 是墨迹精确居中（ink 盒中心钉到盒中心，lineHeight 与
// fs×1.15 都不参与竖直定位），勿改回行盒中心或 fs×1.15 假居中；标题若改钉
// 行盒中心，本锚须同步回 0.5×titleH。展开态旋 90°（右指→下指）。
constexpr float kHeadChevronFs = 14.0f;
constexpr float kHeadChevronBoxW = 24.0f;
constexpr float kHeadTitleInkCenterEm = 0.4f;  // 标题墨心在基线上方（×fontSizeLarge）
constexpr unsigned int kHeadChevronGlyph = 0xF054u;  // fa-chevron-right
constexpr float kHeadChevronExpandedRad = 1.5707963f;
constexpr float kHostRowH = 36.0f;
constexpr float kHostRowGap = 8.0f;
constexpr float kHostLabelH = 18.0f;
constexpr float kHostBtnW = 160.0f;
constexpr float kHostBtnH = 32.0f;
constexpr float kDestrRowH = 64.0f;
// need#597 #640①：状态行「启动服务」入口尺寸（次级灰钮档，与宿主行安装钮同高）
constexpr float kStartBtnW = 88.0f;
constexpr float kStartBtnH = 28.0f;

constexpr float kCardMinW = 340.0f;
constexpr float kCardMaxW = 420.0f;
constexpr int kCardMaxCols = 5;
// need343「文本全左侧」：卡高 120→96（设计稿 §4.1，消 y=84 以下无信息空带）
constexpr float kCardH = 96.0f;
constexpr float kDialogW = 600.0f;
// need394（D-2 外置=迁移）：安装行整块迁到页头后弹窗收缩回 480——need279 的
// +36（双安装行 32+行距 4）随安装行一并回收，结果区不再为安装行让位
constexpr float kDialogH = 480.0f;

// 卡内布局常量（need343 设计稿 docs/design/2026-11-18-mcp-card-redesign.md §4
// 全数值，2026-12-06 老板令去掉右轨图标位与 hover 箭头，卡面只剩单左文本列）：
// 名称/状态行/描述一条左缘 x=16。
constexpr float kCardPad = 16.0f;        // 左基线 = 卡内边距（§4.2）
constexpr float kNameRowH = 22.0f;       // §2.3 行盒：16+22+4+18+4+16+16 = 96
constexpr float kStatusRowY = 42.0f;     // 状态行顶（点+词+chips 同行）
constexpr float kStatusRowH = 18.0f;
constexpr float kDescRowY = 64.0f;       // 描述行顶（§4.2）
constexpr float kDescRowH = 16.0f;
constexpr float kChipW = 40.0f;          // 标签 chip 宽（§4.3）
constexpr float kChipH = 18.0f;

// 工具卡图标：按名字族派发 FA7 Free-Solid 码点（待办=list-check / 笔记=file-lines /
// 抓取=globe / 服务信息=server / 其余=cube）；匹配顺序=表序
//（need394 设计 §4.1，同码点跨页统一：todo.* 智能体面 todo_tools 同族图标 /
// md.* 文件树 md_module_tree）。
// 码点均在 EUI-NEO 内置 FA7 整字体覆盖内。
unsigned int toolIconGlyph(const std::string& name) {
    if (app::agent_section::isAgentTaskTool(name)) {
        return 0xF544;  // fa-robot（动态任务工具投影）
    }
    if (name.find("todo") != std::string::npos) {
        return 0xF0AE;  // fa-list-check
    }
    if (name.find("md_") != std::string::npos) {
        return 0xF15C;  // fa-file-lines
    }
    if (name.find("fetch") != std::string::npos ||
        name.find("web") != std::string::npos) {
        return 0xF0AC;  // fa-globe
    }
    if (name.find("server") != std::string::npos ||
        name.find("info") != std::string::npos) {
        return 0xF233;  // fa-server
    }
    return 0xF1B2;  // fa-cube
}

// 结果区文案单源：运行中 / 尚未运行 / 成功前缀 / 失败前缀（测试按前缀断言）。
std::string resultDisplayText(bool running, bool hasResult, bool isError,
                              const std::string& text) {
    if (running) return "运行中…";
    if (!hasResult) return "（尚未运行）";
    return std::string(isError ? "失败：\n" : "成功：\n") + text;
}

// 结果文本按行拆分（bug145：输出区按行滚动）；行数上限 500（超长输出防每帧
// 元素爆炸，运行日志卡同口径），超出截断并尾注总行数。
constexpr std::size_t kResultMaxLines = 500;
std::vector<std::string> splitResultLines(const std::string& text) {
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (lines.size() < kResultMaxLines) {
        const std::size_t pos = text.find('\n', start);
        if (pos == std::string::npos) {
            lines.push_back(text.substr(start));
            return lines;
        }
        lines.push_back(text.substr(start, pos - start));
        start = pos + 1;
    }
    const std::size_t total =
        static_cast<std::size_t>(std::count(text.begin(), text.end(), '\n')) + 1;
    lines.back() = "…（已截断，共 " + std::to_string(total) + " 行）";
    return lines;
}

} // namespace

McpPageModule::McpPageModule() : McpPageModule(::core::mcp::globalMcpTools()) {}

McpPageModule::McpPageModule(::core::mcp::McpToolRegistry& registry)
    : registry_(&registry) {}

McpPageModule::~McpPageModule() { joinTryThread(); }

::core::PageId McpPageModule::pageId() const { return ::core::PageId::Mcp; }

std::string McpPageModule::displayName() const { return "MCP"; }

std::string McpPageModule::shortName() const { return "MCP"; }

// fa-plug (U+F1E6) 的 UTF-8 字节；须与 app_registry 表行 iconGlyph 列同值。
std::string McpPageModule::iconGlyph() const { return "\xEF\x87\xA6"; }

McpPageModule::HeadLayout McpPageModule::computeHeadLayout(
    const core::theme::Tokens& t, bool withTabs) const {
    HeadLayout l;
    l.pad = t.sizes.spacingXLarge;  // 24
    l.titleH = core::theme::scaled(22.0f);
    l.descH = core::theme::scaled(16.0f);
    l.statusH = core::theme::scaled(20.0f);
    l.titleY = l.pad;
    l.descY = l.titleY + l.titleH + t.sizes.spacingSmall;
    l.statusY = l.descY + l.descH + t.sizes.spacingSmall * 2.0f;
    l.dividerY = l.statusY + l.statusH + t.sizes.spacingSmall * 3.0f;  // 106
    l.labelY = l.dividerY + t.sizes.spacingSmall * 3.0f;               // 118
    l.labelH = core::theme::scaled(kHostLabelH);
    l.hostRowH = core::theme::scaled(kHostRowH);
    const float hostRowGap = core::theme::scaled(kHostRowGap);
    l.hostRow1Y = l.labelY + l.labelH + hostRowGap;      // 144
    l.hostRow2Y = l.hostRow1Y + l.hostRowH + hostRowGap;  // 188
    // need#572：破坏性开关行随折叠区（ZCode 行下 + 行距 8 + 行高 64 + 底距 24）
    l.destrRowY = l.hostRow2Y + l.hostRowH + hostRowGap;  // 232
    const float destrRowH = core::theme::scaled(kDestrRowH);
    const float collapsedCardH = l.statusY + l.statusH + l.pad;                    // 118
    const float expandedCardH = l.destrRowY + destrRowH + l.pad;                   // 320
    l.cardH = headExpanded_ ? expandedCardH : collapsedCardH;
    // 固定区 = 页头卡 + 一个 column gap（页头→tab 行）+（tab 行 + gap）。
    // need#572：删底部固定空白——旧公式额外预留 scaled(64+26)+2×gap 给已下沉
    // 滚动区的开关行/区头（need#533 R1a 搬移后未回收），页底常驻 ~106px 空带。
    l.headerH = l.cardH + t.sizes.spacingLarge +
                (withTabs ? ui_kit::kWtabHeight + t.sizes.spacingLarge : 0.0f);
    return l;
}

void McpPageModule::compose(eui::Ui& ui, const eui::Screen& screen) {
    harvestTryRun();
    // 宿主安装态按需现读（首次进页 / 服务态或端口变化 / 安装卸载后），
    // 不逐帧读 105KB 配置文件，且与页头折叠态解耦。
    refreshInstallStatesIfNeeded();
    const auto& t = core::theme::current();
    const auto comp = core::theme::componentTokensWeChat(t);
    const float pad = t.sizes.spacingLarge * 2.0f;  // 32：页面外边距与他页同档
    auto tools = registry_->list();  // 每帧快照（单锁，量小）
    // 用户创建的 MCP 任务工具不上「注册的工具」（老板令 2026-12-06）：任务只在
    // 「MCP 任务」区可见。投影闸与 drawToolCard 同口径。
    std::erase_if(tools, [](const std::shared_ptr<core::mcp::IMcpTool>& tool) {
        const std::string& name = tool->name();
        return app::agent_section::parseTaskToolId(name).has_value() &&
               app::agent_section::isAgentTaskTool(name);
    });

    // 服务状态行数据源：app::mcp 桥只读快照（本页不放模块启停开关——在设置页；
    // 页内工具权限（破坏性工具）开关在页头卡折叠区内。
    const app::mcp::LiveStatus svc = app::mcp::status();

    // 每帧恰一次的量取（含 agent 侧 prepareTaskFrame 副作用）：必须在 scrollView
    // 回调外——本 scrollView 无 contentKey，EUI 每帧进回调 2-3 次（量高+实绘），
    // 回调内量取会把 prepare/refreshData 放大成每帧 2-3 次免节流主线程 SQL
    //（bug418 双刷回归源）。need#572：tab 可用性与任务 tab 计数同源此快照，
    // 且无论当前激活哪个 tab 都量——agent 侧数据刷新不因切 tab 停摆。
    const auto sectionMeasure = app::agent_section::measure();
    const bool taskSectionAvailable = sectionMeasure.taskCount >= 0;

    // 固定区（页头卡 + tab 行）不随列表滚动，宿主安装区/破坏性工具开关默认收起
    // 在页头卡内；滚动区 = 当前 tab pane（need#572 两区 TAB 化），是唯一滚动区。
    const float contentW = std::max(0.0f, screen.width - pad * 2.0f);
    const HeadLayout head = computeHeadLayout(t, taskSectionAvailable);
    const float headInnerW = std::max(0.0f, contentW - head.pad * 2.0f);
    // need#572：底部固定空白删除——headerH 公式已回收旧预留（见
    // computeHeadLayout），根列底部 padding 一并移除，滚动区直抵窗口底缘。
    const float listH = std::max(core::theme::scaled(120.0f),
                                 screen.height - head.headerH);

    // ⚠ 上游坑（home_module 同款）：column 流式子元素只看流式游标，flow 子元素
    // 必须显式 size()。
    ui.column("mcp.root")
        .width(screen.width)
        .height(core::SizeValue::wrapContent())
        .padding(pad, 0.0f, pad, 0.0f)
        .gap(t.sizes.spacingLarge)
        // need#597 #640①/⑥：启动回执 8s 驻留计时（本帧秒数累计，离页即停）。
        .onFrame([this](float dt) {
            if (serviceStartFailed_) {
                serviceStartElapsed_ += dt;
                if (serviceStartElapsed_ >= kServiceErrorSeconds) {
                    serviceStartElapsed_ = kServiceErrorSeconds;
                }
            }
        })
        .content([&] {
                    // 页头卡：标题/说明/状态行常驻，分隔线以下宿主安装区+破坏性
                    // 工具开关默认折叠（need#572：整卡可点开合）。
                    ui.stack("mcp.head")
                        .size(contentW, head.cardH)
                        .content([&] {
                            ui.rect("mcp.head.bg")
                                .size(contentW, head.cardH)
                                .color(ui_kit::cardSurface(t))
                                .radius(t.sizes.radiusLarge)
                                .shadow(components::theme::shadow(comp, 3.0f, 1.0f,
                                                                 0.04f, 0.02f))
                                .border(1.0f, t.colors.borderDefault)
                                .build();
                            const eui::Color kTransparent{0.0f, 0.0f, 0.0f, 0.0f};
                            // need#572：整卡可点折叠（原 28×28 钮区域升级为全卡
                            // 透明 hit）。z 序：宿主钮/破坏性开关画在其后（更顶层）
                            // 先命中；纯文本无 handler 不拦。
                            ui.rect("mcp.head.collapse")
                                .size(contentW, head.cardH)
                                .states(kTransparent, kTransparent, kTransparent)
                                .onClick([this] { headExpanded_ = !headExpanded_; })
                                .build();
                            // 折叠箭头：竖直锚=标题墨心（字体度量推导见
                            // kHeadTitleInkCenterEm 头注释）；Center 为墨迹精确
                            // 居中，盒中心即图标墨心。
                            const float chevronTextH =
                                core::theme::scaled(kHeadChevronFs) * 1.15f;
                            const float chevronBoxW =
                                core::theme::scaled(kHeadChevronBoxW);
                            const float chevronX =
                                head.pad + headInnerW - chevronBoxW;
                            const float chevronY =
                                head.titleY + head.titleH
                                - kHeadTitleInkCenterEm * t.sizes.fontSizeLarge
                                - chevronTextH * 0.5f;
                            const float headTitleW = std::max(
                                0.0f, headInnerW - chevronBoxW - t.sizes.spacing);
                            ui.text("mcp.title")
                                .position(head.pad, head.titleY)
                                .size(headTitleW, head.titleH)
                                .text("MCP 服务")
                                .fontSize(t.sizes.fontSizeLarge)
                                .lineHeight(head.titleH)
                                .fontWeight(600)
                                .color(t.colors.textPrimary)
                                .build();
                            ui.text("mcp.head.collapse.icon")
                                .position(chevronX, chevronY)
                                .size(chevronBoxW, chevronTextH)
                                .icon(kHeadChevronGlyph)
                                .fontSize(core::theme::scaled(kHeadChevronFs))
                                .lineHeight(chevronTextH)
                                .horizontalAlign(eui::HorizontalAlign::Center)
                                .verticalAlign(eui::VerticalAlign::Center)
                                .color(t.colors.textTertiary)
                                .transformOrigin(0.5f, 0.5f)
                                .rotate(headExpanded_ ? kHeadChevronExpandedRad
                                                      : 0.0f)
                                .transition(0.15f, core::Ease::OutCubic)
                                .animate(core::AnimProperty::Transform)
                                .hitTestMode(core::dsl::HitTestMode::None)
                                .build();
                            ui.text("mcp.subtitle")
                                .position(head.pad, head.descY)
                                .size(headInnerW, head.descH)
                                .text("将 DevDesk 内置能力以标准 MCP 协议（Streamable HTTP）"
                                      "暴露给本机客户端；仅监听回环地址，不对局域网开放。")
                                .fontSize(core::theme::scaled(12.5f))
                                .color(t.colors.textTertiary)
                                .maxWidth(headInnerW)
                                .wrap(false)
                                .overflow(core::TextOverflow::Ellipsis)
                                .build();

                            // 服务状态行：静态状态点（pulse 动画明确不做）
                            const std::string statusText =
                                svc.running
                                    ? "运行中 · 127.0.0.1:" +
                                          std::to_string(svc.port)
                                    : (svc.lastError.empty()
                                           ? "已停止"
                                           : "已停止 · " + svc.lastError);
                            const float startBtnW = core::theme::scaled(kStartBtnW);
                            ui.row("mcp.status")
                                .position(head.pad, head.statusY)
                                .size(headInnerW, head.statusH)
                                .alignItems(eui::Align::CENTER)
                                .gap(t.sizes.spacingSmall)
                                .content([&] {
                                    ui.rect("mcp.status.dot")
                                        .size(8.0f, 8.0f)
                                        .radius(t.sizes.radiusSmall)
                                        .color(svc.running ? t.colors.success
                                                           : t.colors.textDisabled)
                                        .build();
                                    // need#597 #640①：状态文案可截断（行尾恒给
                                    // 「启动服务」入口，未运行时）；截断全文经
                                    // tooltip 承载（#641⑦）。
                                    ui.text("mcp.status.text")
                                        .size(std::max(0.0f, headInnerW - 16.0f -
                                                                    startBtnW),
                                              head.statusH)
                                        .text(statusText)
                                        .fontSize(core::theme::scaled(12.5f))
                                        .color(svc.running ? t.colors.textSecondary
                                                           : t.colors.textTertiary)
                                        .verticalAlign(eui::VerticalAlign::Center)
                                        .maxWidth(std::max(0.0f, headInnerW - 16.0f -
                                                                        startBtnW))
                                        .overflow(core::TextOverflow::Ellipsis)
                                        .build();
                                    if (!svc.running) {
                                        components::button(ui, "mcp.status.start")
                                            .theme(comp, false)
                                            .position(head.pad + headInnerW - startBtnW,
                                                      head.statusY +
                                                          (head.statusH -
                                                           core::theme::scaled(kStartBtnH)) *
                                                              0.5f)
                                            .size(startBtnW,
                                                  core::theme::scaled(kStartBtnH))
                                            .text("启动服务")
                                            .fontSize(core::theme::scaled(12.0f))
                                            .onClick([this] { requestServiceStart(); })
                                            .build();
                                    }
                                })
                                .build();
                            // need#597 #641⑦：状态文案截断时 hover 承载全文
                            // （宿主页 hint 槽同款口径；只在真截断时挂）。
                            const float statusTextW =
                                std::max(0.0f, headInnerW - 16.0f - startBtnW);
                            if (core::TextPrimitive::measureTextWidth(
                                    statusText, {}, core::theme::scaled(12.5f), 400) >
                                statusTextW) {
                                components::tooltip(ui, "mcp.status.text.tip")
                                    .theme(comp)
                                    .source("mcp.status.text")
                                    .value(statusText)
                                    .anchor(head.pad + 16.0f +
                                                std::max(0.0f, headInnerW - 16.0f -
                                                                     startBtnW) *
                                                    0.5f,
                                            head.statusY + head.statusH * 0.5f)
                                    .bounds(contentW, head.cardH)
                                    .minWidth(160.0f)
                                    .maxWidth(std::max(240.0f, contentW * 0.6f))
                                    .zIndex(40)
                                    .build();
                            }
                            // need#597 #640①：启动回执——失败原因就地显示，
                            // 成功/超时回退（serviceStartFailed_ 与计时器驱动）。
                            if (!svc.running) {
                                const std::string line = serviceStartLine();
                                if (!line.empty()) {
                                    ui.text("mcp.status.start.feedback")
                                        .position(head.pad,
                                                  head.statusY + head.statusH +
                                                      core::theme::scaled(2.0f))
                                        .size(headInnerW, core::theme::scaled(14.0f))
                                        .text(line)
                                        .fontSize(core::theme::scaled(11.0f))
                                        .color(serviceStartFailed_
                                                   ? t.colors.errorText
                                                   : t.colors.textTertiary)
                                        .maxWidth(headInnerW)
                                        .overflow(core::TextOverflow::Ellipsis)
                                        .clip()
                                        .build();
                                }
                            }

                            if (headExpanded_) {
                                ui.rect("mcp.head.divider")
                                    .position(head.pad, head.dividerY)
                                    .size(headInnerW, 1.0f)
                                    .color(t.colors.borderDefault)
                                    .build();
                                {
                                    const std::string labelText = "宿主安装";
                                    const float labelW = ui_kit::cachedTextWidth(
                                        labelText, core::theme::scaled(12.0f), 600);
                                    const std::string noteText =
                                        "一次性注册整个服务，宿主连接后自动发现全部工具";
                                    ui.text("mcp.head.host.label")
                                        .position(head.pad, head.labelY)
                                        .size(labelW, head.labelH)
                                        .text(labelText)
                                        .fontSize(core::theme::scaled(12.0f))
                                        .fontWeight(600)
                                        .color(t.colors.textSecondary)
                                        .verticalAlign(eui::VerticalAlign::Center)
                                        .build();
                                    const float noteX = head.pad + labelW + 8.0f;
                                    const float noteW =
                                        std::max(0.0f, head.pad + headInnerW - noteX);
                                    ui.text("mcp.head.host.note")
                                        .position(noteX, head.labelY)
                                        .size(noteW, head.labelH)
                                        .text(noteText)
                                        .fontSize(core::theme::scaled(11.0f))
                                        .color(t.colors.textTertiary)
                                        .maxWidth(noteW)
                                        .wrap(false)
                                        .overflow(core::TextOverflow::Ellipsis)
                                        .verticalAlign(eui::VerticalAlign::Center)
                                        .clip()
                                        .build();
                                }
                                drawHostInstallRow(ui, HostKind::Claude, head.pad,
                                                   head.hostRow1Y, headInnerW, t,
                                                   comp);
                                drawHostInstallRow(ui, HostKind::Zcode, head.pad,
                                                   head.hostRow2Y, headInnerW, t,
                                                   comp);
                                // need#572：破坏性工具开关移入折叠卡（原滚动区
                                // 顶行；zcode 行下 + 行距 8 + 行高 64 + 底距 24）
                                drawDestructiveModuleRow(
                                    ui, head.pad, head.destrRowY, headInnerW, t,
                                    comp);
                            }
                        })
                        .build();

                    // need#572：两区 TAB 行（任务区可用时）——「MCP 任务」「注册的
                    // 工具」两区头归并为 tab，计数钉行右缘（wtabRow 范式）。外层
                    // stack 必须有：wtabRow 内元素带绝对 position，column 流式游标
                    // 会覆写子元素 y（md.mode 同款包装）。
                    if (taskSectionAvailable) {
                        const int taskCount = std::max(0, sectionMeasure.taskCount);
                        const int activeCount =
                            activeTab_ == 0
                                ? taskCount
                                : static_cast<int>(tools.size());
                        const std::string countText =
                            "共 " + std::to_string(activeCount) + " 个";
                        ui.stack("mcp.tabs.row")
                            .size(contentW, ui_kit::kWtabHeight)
                            .content([&] {
                                ui_kit::wtabRow(
                                    ui, "mcp.tabs",
                                    {std::string("MCP 任务"),
                                     std::string("注册的工具")},
                                    activeTab_, countText, 0.0f, 0.0f, contentW,
                                    ui_kit::kWtabHeight, t,
                                    [this](int i) { activeTab_ = i; });
                            })
                            .build();
                    }

                    // 列表滚动区（池144 唯一滚动区）：内容 = 当前 tab pane——任务
                    // pane（桥嵌）或工具 pane（网格/空态）；任务区不可用时无 tab，
                    // 工具区保持独立区头形态（降级路径与旧布局一致）。
                    components::scrollView(ui, "mcp.list.scroll")
                        .size(contentW, listH)
                        .theme(comp)
                        .content([&](eui::Ui& listUi, float listW, float listVh) {
                            // listVh = 滚动区可视高：空态按此盒高垂直居中（#641④）
                            listUi.column("mcp.scroll.content")
                                .width(listW)
                                .content([&] {
                    // ── 任务 pane（tab 0）：未注册 handler 时整块不建，不留
                    // 空洞。stack 显式高 = sectionHeight（工具条/错误行/空态/网格
                    // 单源），clip 防内容越界；agent 侧在 (0,0) 局部坐标画（区头
                    // 为右锚工具条，标题与计数已归并到页级 tab 行）。
                    if (activeTab_ == 0 && taskSectionAvailable) {
                        const float sectionH = app::agent_section::sectionHeight(
                            listW, sectionMeasure, core::theme::fontScale());
                        listUi.stack("mcp.embed.task")
                            .size(listW, sectionH)
                            .clip()
                            .content([&] {
                                app::agent_section::composeSection(
                                    listUi, 0.0f, 0.0f, listW, sectionH);
                            })
                            .build();
                        return;
                    }

                    // ── 工具 pane。区头（标题 + 计数 chip）：任务区不可用（无
                    // tab）时的降级形态——tab 形态下标题与计数由 tab 行承载，
                    // 区头不画。
                    // 2026-11-01 F-13：量出标题实际宽度 → chip 紧随其后（原
                    // contentW-40 占满把 chip 推到页面最右，关联性为零）。
                    if (!taskSectionAvailable) {
                    const std::string sectionTitle = "注册的工具";
                    const float titleW = ui_kit::cachedTextWidth(
                        sectionTitle, t.sizes.fontSizeLarge, 600);
                    const std::string countText = std::to_string(tools.size());
                    const float countW =
                        ui_kit::cachedTextWidth(
                            countText, core::theme::scaled(11.0f), 400) +
                        14.0f;

                    listUi.row("mcp.section")
                        .size(listW, core::theme::scaled(26.0f))
                        .alignItems(eui::Align::CENTER)
                        .gap(8.0f)
                        .content([&] {
                            listUi.text("mcp.section.title")
                                .size(titleW, core::theme::scaled(26.0f))
                                .text(sectionTitle)
                                .fontSize(t.sizes.fontSizeLarge)
                                .fontWeight(600)
                                .color(t.colors.textPrimary)
                                .build();
                            // need#597 #640②：chip 底与文字必须**叠放**——row
                            // 流式会把两个子元素左右排开（实测 bg x=335 / text
                            // x=363 右偏 28px，胶囊空、计数成孤儿）。改 stack
                            // 叠放，同卡片 chips（:747 段）口径。
                            listUi.stack("mcp.section.count")
                                .size(countW, core::theme::scaled(18.0f))
                                .content([&] {
                                    listUi.rect("mcp.section.count.bg")
                                        .size(countW, core::theme::scaled(18.0f))
                                        .radius(t.sizes.radiusPill)
                                        .color(t.colors.primarySoftBg)
                                        .build();
                                    listUi.text("mcp.section.count.text")
                                        .size(countW, core::theme::scaled(18.0f))
                                        .text(countText)
                                        .fontSize(core::theme::scaled(11.0f))
                                        .color(t.colors.primaryText)
                                        .horizontalAlign(eui::HorizontalAlign::Center)
                                        .verticalAlign(eui::VerticalAlign::Center)
                                        .build();
                                })
                                .build();
                        })
                        .build();
                    }  // 降级区头（!taskSectionAvailable）终

                            if (tools.empty()) {
                                // 空态：走全站统一组件（图标 + 主句 + 引导句 + 居中）。
                                // need#597 #641②：引导句提「设置」→ 就近给「打开
                                // 设置」行动钮（组件原生 action 槽，§4.12 就近原则）；
                                // #641④：盒高用**列表可视高**（原写死 220 → 高窗
                                // 下内容挤上半、下方 45% 空）。
                                ui_kit::EmptyStateOptions emptyOpts;
                                emptyOpts.message = "暂无已注册的 MCP 工具";
                                emptyOpts.guide =
                                    "工具由各模块在启动时自动注册；想看到更多工具，"
                                    "可在「设置」里打开对应模块。";
                                emptyOpts.icon = 0xF1B2;  // fa-cube
                                emptyOpts.action.emplace(
                                    "打开设置", [this] { openSettings(); });
                                ui_kit::emptyState(listUi, "mcp.empty", emptyOpts,
                                                   0.0f, 0.0f, listW, listVh, t);
                                return;
                            }
                            // 网格：列宽随内容宽自适应（340–420），填满可用宽度，
                            // 不再在右侧留大片空白（2026-11-01 F-13）。
                            // 卡间距统一 16 档（need156）：行距 = 列距；gridColumns
                            // 的列宽预留与 flow 同 gap 口径。
                            const auto [cols, cardW] = ui_kit::gridColumns(
                                listW, t.sizes.spacingLarge, kCardMinW, kCardMaxW,
                                kCardMaxCols);
                            listUi.column("mcp.grid")
                                .width(listW)
                                .gap(t.sizes.spacingLarge)
                                .content([&] {
                                    const int rowCount =
                                        (static_cast<int>(tools.size()) +
                                         cols - 1) /
                                        cols;
                                    for (int r = 0; r < rowCount; ++r) {
                                        listUi.row("mcp.grid.row." +
                                                   std::to_string(r))
                                            .size(listW, kCardH)
                                            .gap(t.sizes.spacingLarge)
                                            .content([&] {
                                                for (int c = 0; c < cols; ++c) {
                                                    const int idx = r * cols + c;
                                                    if (idx >= static_cast<int>(
                                                                   tools.size()))
                                                        break;
                                                    drawToolCard(
                                                        listUi, tools[idx], t,
                                                        comp, svc.running,
                                                        cardW);
                                                }
                                            })
                                            .build();
                                    }
                                })
                                .build();
                                })   // mcp.scroll.content
                                .build();
                        })
                        .build();
                })
                .build();

    // 桥嵌宿主的根级转发——任务区弹窗 / toast 画在本页 ui 根上
    //（弹窗状态机全在 agent 侧；Router 单页 compose，同帧无双画）。
    drawDetailDialog(ui, screen, t, comp);
    app::agent_section::composeOverlays(ui, screen);
}

void McpPageModule::drawToolCard(eui::Ui& ui,
                                 const std::shared_ptr<core::mcp::IMcpTool>& tool,
                                 const core::theme::Tokens& t,
                                 const components::theme::ThemeColorTokens& comp,
                                 bool serviceRunning,
                                 float cardWidth) {
    const std::string& name = tool->name();
    const std::string id = "mcp.card." + name;
    const auto taskToolId = app::agent_section::parseTaskToolId(name);
    const bool hovered = hoveredCards_.count(name) > 0;
    const eui::Color kTransparent{0.0f, 0.0f, 0.0f, 0.0f};

    // need343「文本全左侧」构图（设计稿 §2.2/§4）：文本列 x=16 单基线四层
    //（名称/状态行/描述，chips 挂状态行内）。2026-12-06 老板令去掉右轨 40×40
    // 图标位与 hover 箭头（点卡本体开详情），文本列吃到两侧 16 内边距。
    const std::string statusText = serviceRunning ? "可用" : "未启用";
    const float statusTextW = ui_kit::cachedTextWidth(
        statusText, core::theme::scaled(11.0f), 400);
    const float textW = std::max(0.0f, cardWidth - kCardPad * 2.0f);
    // 状态行内部横排（§4.3）：点 8 + 点词距 6 + 词 + 词距 chip 12 + chip 40 +
    // chip 距 6 + chip 40，定宽合计 ≤134 < 最小卡文本列 308（340−2×16）。
    const float statusTextX = kCardPad + 8.0f + 6.0f;
    const float builtinChipX = statusTextX + statusTextW + 12.0f;
    const float svcChipX = builtinChipX + kChipW + 6.0f;

    ui.stack(id)
        .size(cardWidth, kCardH)
        .content([&] {
            // 卡框 = 全站填充卡口径（need143 D-6）：cardSurface + radiusLarge +
            // 1px borderDefault + 3-1 微阴影。原玻璃三件套（白玻璃边 + 24 模糊
            // 大影）在大影向下偏移时溢进 16px 行距，视觉上行距 < 列距（need156）。
            ui.rect(id + ".bg")
                .size(cardWidth, kCardH)
                // hover 底色 surface→hover 120ms ease-out（§4.6）：目标值每帧
                // 随命中面换，claude_ui_list/schedule tint 同款 transition 通道
                .color(hovered ? t.colors.hover : ui_kit::itemSurface(t))
                .transition(core::Transition::make(0.12f, core::Ease::OutQuad))
                .animate(core::AnimProperty::Color)
                .radius(t.sizes.radiusLarge)
                .shadow(components::theme::shadow(comp, 3.0f, 1.0f, 0.04f, 0.02f))
                .border(1.0f, t.colors.borderDefault)
                .build();

            // 名称（行盒 16..38，单行省略号 §4.2）+ 描述（行盒 64..80）——
            // 同一条左缘 x=16（Ellipsis 只在 wrap(false)+maxWidth>0 生效）
            ui.text(id + ".name")
                .position(kCardPad, kCardPad)
                .size(textW, core::theme::scaled(kNameRowH))
                .text(name)
                .fontFamily("monospace")
                .fontSize(core::theme::scaled(14.0f))
                .fontWeight(600)
                .color(t.colors.textPrimary)
                .maxWidth(textW)
                .wrap(false)
                .overflow(core::TextOverflow::Ellipsis)
                .build();
            ui.text(id + ".desc")
                .position(kCardPad, kDescRowY)
                .size(textW, core::theme::scaled(kDescRowH))
                .text(tool->description())
                .fontSize(core::theme::scaled(12.0f))
                .color(t.colors.textTertiary)
                .maxWidth(textW)
                .wrap(false)
                .overflow(core::TextOverflow::Ellipsis)
                .build();

            // 状态行（文本列第二层 y=42：点+词+chips 同行左对齐；服务运行态
            // 只读反映，开关在设置页）。点 8×8 全圆（§4.3 圆角 4，中心线 y=51）。
            ui.rect(id + ".status.dot")
                .position(kCardPad, kStatusRowY + 5.0f)
                .size(8.0f, 8.0f)
                .radius(4.0f)  // 全圆；radiusSmall=6 非全圆
                .color(serviceRunning ? t.colors.success : t.colors.textDisabled)
                .build();
            ui.text(id + ".status.text")
                .position(statusTextX, kStatusRowY)
                .size(statusTextW, core::theme::scaled(kStatusRowH))
                .text(statusText)
                .fontSize(core::theme::scaled(11.0f))
                // 状态词两档制=600（规范 §2.1；池235 收编：原先无 fontWeight
                // 渲染 400，与 agent/schedule/claude 三页同语义 600 漂移）
                .fontWeight(600)
                .color(t.colors.textTertiary)
                .verticalAlign(eui::VerticalAlign::Center)
                .build();

            // 标签 chips（挂状态行内 y=42）：「内置」+「服务」。任务 chip 与破坏性
            // chip 已删：任务工具在 compose 侧被 need#547 过滤，本函数收不到此类
            // 工具，两分支不可达（2026-12-06 随两处冗余一并清理）。
            ui.rect(id + ".tag.builtin.bg")
                .position(builtinChipX, kStatusRowY)
                .size(kChipW, kChipH)
                .radius(t.sizes.radiusPill)
                .color(t.colors.primarySoftBg)
                .build();
            ui.text(id + ".tag.builtin")
                .position(builtinChipX, kStatusRowY)
                .size(kChipW, kChipH)
                .text("内置")
                .fontSize(core::theme::scaled(11.0f))
                .color(t.colors.primaryText)
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .build();
            ui.rect(id + ".tag.svc.bg")
                .position(svcChipX, kStatusRowY)
                .size(kChipW, kChipH)
                .radius(t.sizes.radiusPill)
                .color(t.colors.borderMuted)
                .build();
            ui.text(id + ".tag.svc")
                .position(svcChipX, kStatusRowY)
                .size(kChipW, kChipH)
                .text("服务")
                .fontSize(core::theme::scaled(11.0f))
                .color(t.colors.primaryText)
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .build();

            // 命中面：透明三态 + onHover/onClick（顶层，吃整卡点击）
            ui.rect(id + ".hit")
                .size(cardWidth, kCardH)
                .states(kTransparent, kTransparent, kTransparent)
                .onHover([this, name](bool h) {
                    if (h) {
                        hoveredCards_.insert(name);
                    } else {
                        hoveredCards_.erase(name);
                    }
                })
                .onClick([this, name, taskToolId] {
                    if (taskToolId.has_value() &&
                        app::agent_section::isAgentTaskTool(name)) {
                        app::agent_section::openTaskDetail(*taskToolId);
                    } else {
                        openDetail(name);
                    }
                })
                .build();
        })
        .build();
}

// 「模块行」通用体：全宽轻量行卡（状态行同构；不用 340 网格卡，为后续模块行
// 自然堆叠留形）。开关态每帧由调用方从桥读——set fail 时注册态未变，下一帧自动
// 回弹，无需额外状态回写；反馈红字占用说明行槽位，行盒几何不变。
void McpPageModule::drawToolSwitchRow(
    eui::Ui& ui, float x, float y, float contentW,
    const core::theme::Tokens& t,
    const components::theme::ThemeColorTokens& comp, const char* idPrefix,
    const char* title, const char* desc, uint32_t iconCodepoint,
    const eui::Color& iconColor, bool checked, std::string& errorSlot,
    std::function<::core::Result<void>(bool)> onToggle) {
    const std::string id = idPrefix;
    // B6/F-69-2：行高与文字行盒随字号派生——放大档字变大而 64 行高不变时，
    // 标题（scaled 18）与描述行叠字、描述底越出卡外。
    const float kRowH = core::theme::scaled(kDestrRowH);
    constexpr float kPad = 12.0f;
    constexpr float kIconSize = 40.0f;
    constexpr float kSwitchW = 44.0f;
    constexpr float kSwitchH = 24.0f;
    // 说明/标题区：图标右侧到开关左侧（130% 字号档靠 Ellipsis 兜底）
    const float textW = std::max(
        0.0f, contentW - kPad - kIconSize - 12.0f - kSwitchW - kPad);

    ui.stack(id)
        .position(x, y)
        .size(contentW, kRowH)
        .content([&] {
            ui.rect(id + ".bg")
                .size(contentW, kRowH)
                // 玻璃三件套（need:296 D5；池235/need219 §5.2-1）：对齐同页工具卡
                //（drawToolCard 同款 itemSurface + glassBorder + glassShadowColor，
                // 24 模糊 / 8 偏移）——原 surface+borderDefault 无影掉出玻璃语言
                .color(ui_kit::itemSurface(t))
                .radius(t.sizes.radiusLarge)
                .shadow(core::Shadow{true, {0.0f, 8.0f}, 24.0f, 0.0f,
                                     ui_kit::glassShadowColor(t), false})
                .border(1.0f, ui_kit::glassBorder(t))
                .build();
            ui.rect(id + ".icon.bg")
                .position(kPad, kPad)
                .size(kIconSize, kIconSize)
                .radius(t.sizes.radius)
                .color(t.colors.primarySoftBg)
                .build();
            ui.text(id + ".icon")
                .position(kPad, kPad)
                .size(kIconSize, kIconSize)
                .icon(iconCodepoint)
                .fontSize(core::theme::scaled(16.0f))
                .color(iconColor)
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .build();
            ui.text(id + ".title")
                .position(kPad + kIconSize + 12.0f, kPad)
                .size(textW, core::theme::scaled(18.0f))
                .text(title)
                .fontSize(core::theme::scaled(14.0f))
                .fontWeight(600)
                .color(t.colors.textPrimary)
                .build();
            const bool hasError = !errorSlot.empty();
            // 描述行顶 = 标题行底 + 4（100% = 12+18+4 = 34，与原字面 22 偏移等价）
            ui.text(id + ".desc")
                .position(kPad + kIconSize + 12.0f,
                          kPad + core::theme::scaled(18.0f) +
                              core::theme::scaled(4.0f))
                .size(textW, core::theme::scaled(16.0f))
                .text(hasError ? "保存失败：" + errorSlot : std::string(desc))
                .fontSize(core::theme::scaled(12.0f))
                .color(hasError ? t.colors.errorText : t.colors.textTertiary)
                .maxWidth(textW)
                .wrap(false)
                .overflow(core::TextOverflow::Ellipsis)
                .build();
            components::toggleSwitch(ui, id + ".toggle")
                .position(contentW - kPad - kSwitchW, (kRowH - kSwitchH) * 0.5f)
                .size(kSwitchW, kSwitchH)
                .checked(checked)
                .theme(comp)
                .onChange([onToggle = std::move(onToggle),
                           this, &errorSlot](bool on) {
                    const auto r = onToggle(on);
                    errorSlot = r.isFail() ? r.errorMessage() : std::string();
                    // #641⑤：失败红字 8s 自动回退静态说明；重新展开页头时计时归零
                    if (r.isFail()) {
                        destructiveSaveElapsed_ = 0.0f;
                        core::platform::requestUiUpdate();
                    }
                })
                .build();
        })
        .build();
}

// 「破坏性工具」开关：默认关（fail-closed），开启后协议闸放行会写入/删除
// 本机数据或配置的工具（闸在服务侧，本页只做开关与人可见的失败反馈）。
// need#572：迁入页头卡折叠区（x/y 显式定位，见 compose 调用处）。
void McpPageModule::drawDestructiveModuleRow(
    eui::Ui& ui, float x, float y, float contentW,
    const core::theme::Tokens& t,
    const components::theme::ThemeColorTokens& comp) {
    drawToolSwitchRow(
        ui, x, y, contentW, t, comp, "mcp.module.destructive", "破坏性工具",
        "允许 MCP 客户端调用会写入或删除本机数据/配置的工具（默认关闭）",
        0xF071,  // fa-triangle-exclamation
        t.colors.warning, app::mcp::allowDestructive(), destructiveSaveError_,
        [](bool on) { return app::mcp::setAllowDestructive(on); });
}

// need394：安装态刷新时机 —— 首次进页 / 服务运行态与端口变化（zcode 的
// installed/conflict 判定依赖 live 端点，端口变必须重判）/ 每次安装卸载后
// （toggle 里显式调 refresh）。配置文件最多百 KB 级，但不在帧内重读。
void McpPageModule::refreshInstallStatesIfNeeded() {
    const auto live = app::mcp::status();
    const bool running = live.running && live.port > 0;
    if (installStatesLoaded_ && running == lastInstallServiceRunning_ &&
        (live.port < 0 ? 0 : live.port) == lastInstallPort_) {
        return;
    }
    installStatesLoaded_ = true;
    lastInstallServiceRunning_ = running;
    lastInstallPort_ = live.port < 0 ? 0 : live.port;
    refreshClaudeInstallState();
    refreshZcodeInstallState();
}

// 宿主行镜像（设计 §3.3）：左锚 dot+宿主名+状态词 → 弹性 hint 槽 → 右锚 160×32
// 次级灰双态钮。hint 优先级链（#641①②）：宿主缺失 → 服务未启 → 冲突（含
// 服务未启时不再用「请先启动」压住冲突处置说明）→ 写/备份失败 → 成功待重启。
void McpPageModule::drawHostInstallRow(
    eui::Ui& ui, HostKind kind, float x, float y, float rowW,
    const core::theme::Tokens& t,
    const components::theme::ThemeColorTokens& comp) {
    const bool isClaude = kind == HostKind::Claude;
    const std::string id = isClaude ? "mcp.head.host.claude"
                                    : "mcp.head.host.zcode";
    const std::string hostName = isClaude ? "Claude Code" : "ZCode";
    const std::string uninstallText =
        isClaude ? "从 Claude Code 卸载" : "从 ZCode 卸载";
    const std::string installText =
        isClaude ? "安装到 Claude Code" : "安装到 ZCode";
    const std::string missingText =
        isClaude ? "未检测到 Claude Code（~/.claude.json 不存在）"
                 : "未检测到 ZCode（~/.zcode/cli 目录不存在）";
    // 共同字段显式拆取（两宿主 state 类型不同，三目不可取引用）。
    // need#572：ZCode 宿主判定改 cli 目录存在性（json 可缺失，安装时补建骨架）；
    // Claude 仍按 ~/.claude.json 存在性。
    const bool hostPresent =
        isClaude ? ccState_.filePresent : zcState_.hostPresent;
    const bool installed = isClaude ? ccState_.installed : zcState_.installed;
    const bool serviceRunning =
        isClaude ? ccState_.serviceRunning : zcState_.serviceRunning;
    const bool conflict = !isClaude && zcState_.conflict;
    const bool actionable = hostPresent && serviceRunning && !conflict;
    const std::string& error = isClaude ? ccError_ : zcError_;
    const std::string& notice = isClaude ? ccNotice_ : zcNotice_;

    const float rowH = core::theme::scaled(kHostRowH);
    const float dotY = y + core::theme::scaled(14.0f);
    const float nameX = x + 8.0f + 6.0f;
    const float nameW = ui_kit::cachedTextWidth(
        hostName, core::theme::scaled(13.0f), 600);
    const std::string stateText =
        conflict ? "配置冲突" : (installed ? "已安装" : "未安装");
    const float stateW = ui_kit::cachedTextWidth(
        stateText, core::theme::scaled(11.0f), 600);
    const float stateX = nameX + nameW + 6.0f;

    ui.rect(id + ".dot")
        .position(x, dotY)
        .size(8.0f, 8.0f)
        .radius(t.sizes.radiusSmall)
        .color(conflict ? t.colors.error
                        : (installed ? t.colors.success : t.colors.textDisabled))
        .build();
    ui.text(id + ".name")
        .position(nameX, y)
        .size(nameW, rowH)
        .text(hostName)
        .fontSize(core::theme::scaled(13.0f))
        .fontWeight(600)
        .color(t.colors.textPrimary)
        .verticalAlign(eui::VerticalAlign::Center)
        .build();
    ui.text(id + ".state")
        .position(stateX, y)
        .size(stateW, rowH)
        .text(stateText)
        .fontSize(core::theme::scaled(11.0f))
        .fontWeight(600)
        .color(conflict
                   ? t.colors.errorText
                   : (installed ? t.colors.successText
                                   : t.colors.textDisabled))
        .verticalAlign(eui::VerticalAlign::Center)
        .build();

    // hint 优先级链（#641①②）：宿主缺失 → 冲突（不再被「请先启动」压住）→
    // 服务未启 → 写/备份失败 → 成功待重启。服务未启且冲突时先给冲突处置说明
    //（红字），服务态另在状态行有「启动服务」入口（#640①）。
    std::string hint;
    bool hintIsError = false;
    if (!hostPresent) {
        hint = missingText;
        // #641③：宿主缺失态给可执行补救指引（此前只有「文件不存在」即终点）
        hint += isClaude ? "；安装 Claude Code 后会自动出现"
                        : "；安装 ZCode 后会自动出现";
    } else if (conflict) {
        hint = "ZCode 配置已有同名 devdesk 条目且地址不同，"
               "请先在 ZCode 配置中移除该条目后再安装";
        hintIsError = true;
    } else if (!serviceRunning) {
        hint = "请先启动 MCP 服务（状态行右侧「启动服务」）";
    } else if (!error.empty()) {
        hint = error;
        hintIsError = true;
    } else if (!notice.empty()) {
        hint = notice;
    }

    const float btnW = core::theme::scaled(kHostBtnW);
    const float btnH = core::theme::scaled(kHostBtnH);
    const float btnX = x + rowW - btnW;
    const float hintX = stateX + stateW + 12.0f;
    const float hintW = std::max(0.0f, btnX - 12.0f - hintX);
    if (!hint.empty()) {
        ui.text(id + ".hint")
            .position(hintX, y)
            .size(hintW, rowH)
            .text(hint)
            .fontSize(core::theme::scaled(11.0f))
            .color(hintIsError ? t.colors.errorText : t.colors.textTertiary)
            .verticalAlign(eui::VerticalAlign::Center)
            .maxWidth(hintW)
            .wrap(false)
            .overflow(core::TextOverflow::Ellipsis)
            .clip()
            .build();
        // #641⑦：hint 窄槽 Ellipsis 必丢含路径的错误全文 → hover tooltip
        // 承载（debt250-5 已补 LOG_WARN，这里补 UI 通道）。
        if (core::TextPrimitive::measureTextWidth(
                hint, {}, core::theme::scaled(11.0f), 400) > hintW) {
            components::tooltip(ui, id + ".hint.tip")
                .theme(comp)
                .source(id + ".hint")
                .value(hint)
                .anchor(hintX + hintW * 0.5f, y + rowH * 0.5f)
                .bounds(rowW, kHostRowH)
                .minWidth(160.0f)
                .maxWidth(std::max(280.0f, rowW * 0.6f))
                .zIndex(40)
                .build();
        }
    }
    // 双态钮：未装=安装文案 / 已装=卸载文案；冲突态置灰且不提供卸载入口
    //（N6 防误删用户条目）；服务未启/文件缺失 → 置灰（D-4，语义文案保留）
    components::button(ui, id + ".btn")
        .theme(comp, false)  // 次级灰：主色填充留给弹窗「试一下」
        .position(btnX, y + (rowH - btnH) * 0.5f)
        .size(btnW, btnH)
        .text(installed ? uninstallText : installText)
        .fontSize(core::theme::scaled(12.0f))
        .disabled(!actionable)
        .onClick([this, isClaude] {
            if (isClaude) {
                toggleClaudeInstall();
            } else {
                toggleZcodeInstall();
            }
        })
        .build();
}

void McpPageModule::refreshClaudeInstallState() {
    const cc::ConfigState st = cc::readConfigState(core::paths::claudeConfigFile());
    ccState_.filePresent = st.filePresent;
    ccState_.installed = st.installed;
    const auto live = app::mcp::status();
    ccState_.serviceRunning = live.running && live.port > 0;
    if (!st.error.empty()) ccError_ = st.error;
}

void McpPageModule::toggleClaudeInstall() {
    if (!ccState_.actionable()) return;  // 置灰态点击不生效（防御：disabled 已拦）
    const auto file = core::paths::claudeConfigFile();
    core::Result<void> r;
    if (ccState_.installed) {
        r = cc::removeServerFile(file);
    } else {
        // 端点拼法同既有先例（手册 §3.8）：单一 HTTP 服务 + /mcp
        const auto live = app::mcp::status();
        r = cc::installServerFile(
            file, "http://127.0.0.1:" + std::to_string(live.port) + "/mcp");
    }
    ccError_ = r.isFail() ? r.errorMessage() : std::string();
    if (r.isFail()) {
        // debt250-5：toggle 失败此前无日志，现场只在 hint 槽（窄且 Ellipsis 截断，
        // 含路径的 errorMessage 必丢尾）；补 LOG_WARN 留全量（同文件注册失败先例）。
        LOG_WARN("MCP: 向 Claude Code 安装/卸载失败: " + ccError_);
    }
    // 审计 P1-4：写入成功 ≠ 立即生效（Claude Code 启动时读配置）——就地提示重启
    if (r.isOk() && !ccState_.installed) {
        ccNotice_ = "已写入，重启 Claude Code 后生效";
    } else {
        ccNotice_.clear();
    }
    refreshClaudeInstallState();  // 立即重读，按钮态与文件同步
    core::platform::requestUiUpdate();
}

// ── 「安装到 ZCode」（need279；need#572 宿主判定改 cli 目录）──

void McpPageModule::refreshZcodeInstallState() {
    const zc::ConfigState st = zc::readConfigState(core::paths::zcodeConfigFile());
    // need#572：宿主判定 = cli 目录（目录在 = ZCode 已安装；json 缺失时安装
    // 按钮可点，zc::installServerFile 新建默认骨架）
    zcState_.hostPresent = st.cliDirPresent;
    const auto live = app::mcp::status();
    zcState_.serviceRunning = live.running && live.port > 0;
    zcState_.installed = false;
    zcState_.conflict = false;
    if (st.installed) {
        // installed/conflict 判据 = 键存在时比对 live 端点；服务未运行（端口无效）
        // 时不判冲突（hint 优先级里「请先启动 MCP 服务」先行）
        const std::string endpoint =
            "http://127.0.0.1:" + std::to_string(live.port) + "/mcp";
        zcState_.installed = !st.installedUrl.empty() && st.installedUrl == endpoint;
        zcState_.conflict = !zcState_.installed;  // 异址或缺 url = 冲突（D2）
    }
    if (!st.error.empty()) zcError_ = st.error;
}

void McpPageModule::toggleZcodeInstall() {
    if (!zcState_.actionable()) return;  // 置灰态点击不生效（防御：disabled 已拦）
    const auto file = core::paths::zcodeConfigFile();
    core::Result<void> r;
    if (zcState_.installed) {
        r = zc::removeServerFile(file);
    } else {
        // 端点拼法同 Claude 行（手册 §3.8）：单一 HTTP 服务 + /mcp
        const auto live = app::mcp::status();
        r = zc::installServerFile(
            file, "http://127.0.0.1:" + std::to_string(live.port) + "/mcp");
    }
    zcError_ = r.isFail() ? r.errorMessage() : std::string();
    if (r.isFail()) {
        // debt250-5：同 Claude 行——toggle 失败补留痕（hint 槽窄 + Ellipsis 截断）。
        LOG_WARN("MCP: 向 ZCode 安装/卸载失败: " + zcError_);
    }
    // 写入成功 ≠ 立即生效（ZCode 启动时读配置，D3 裁决）——就地提示重启
    if (r.isOk() && !zcState_.installed) {
        zcNotice_ = "已写入，重启 ZCode 后生效";
    } else {
        zcNotice_.clear();
    }
    refreshZcodeInstallState();  // 立即重读，按钮态与文件同步
    core::platform::requestUiUpdate();
}

void McpPageModule::drawDetailDialog(
    eui::Ui& ui, const eui::Screen& screen, const core::theme::Tokens& t,
    const components::theme::ThemeColorTokens& comp) {
    const bool running = tryRunning();
    bool hasResult = false;
    bool isError = false;
    std::string resultText;
    {
        std::lock_guard<std::mutex> lk(tryMutex_);
        hasResult = !tryResultText_.empty();
        isError = tryError_.load(std::memory_order_acquire);
        resultText = tryResultText_;
    }

    components::dialog(ui, "mcp.dialog.detail")
        .open(detailOpen())
        .screen(screen.width, screen.height)
        .size(kDialogW, kDialogH)
        .theme(comp)
        .onOpenChange([this](bool v) {
            if (!v) closeDetail();  // backdrop 点击 / 关闭钮 / Esc 三通道同汇
        })
        .content([&] {
            if (!detailTool_) return;
            // keep-alive 本帧副本：弹窗开着时工具被注销也不会悬垂
            const auto tool = detailTool_;
            const float w = kDialogW;
            const float h = kDialogH;

            // hero：图标位 + 名称（mono）+ 标签行
            ui.rect("mcp.dialog.detail.hero.icon.bg")
                .position(20.0f, 16.0f)
                .size(52.0f, 52.0f)
                .radius(t.sizes.radiusLarge)
                .color(t.colors.primarySoftBg)
                .build();
            ui.text("mcp.dialog.detail.hero.icon")
                .position(20.0f, 16.0f)
                .size(core::theme::scaled(52.0f), core::theme::scaled(52.0f))
                .icon(eui::utf8(toolIconGlyph(tool->name())))
                .fontSize(core::theme::scaled(20.0f))
                .color(t.colors.primary)
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .build();
            ui.text("mcp.dialog.detail.hero.name")
                .position(88.0f, 20.0f)
                .size(w - 108.0f, core::theme::scaled(24.0f))
                .text(tool->name())
                .fontFamily("monospace")
                .fontSize(core::theme::scaled(18.0f))
                .fontWeight(600)
                .color(t.colors.textPrimary)
                .build();
            ui.rect("mcp.dialog.detail.hero.tag.builtin.bg")
                .position(88.0f, 50.0f)
                .size(40.0f, core::theme::scaled(18.0f))
                .radius(t.sizes.radiusPill)
                .color(t.colors.primarySoftBg)
                .build();
            ui.text("mcp.dialog.detail.hero.tag.builtin")
                .position(88.0f, 50.0f)
                .size(40.0f, core::theme::scaled(18.0f))
                .text("内置")
                .fontSize(core::theme::scaled(11.0f))
                .color(t.colors.primaryText)
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .build();
            ui.rect("mcp.dialog.detail.hero.tag.svc.bg")
                .position(134.0f, 50.0f)
                .size(40.0f, core::theme::scaled(18.0f))
                .radius(t.sizes.radiusPill)
                .color(t.colors.borderMuted)
                .build();
            ui.text("mcp.dialog.detail.hero.tag.svc")
                .position(134.0f, 50.0f)
                .size(40.0f, core::theme::scaled(18.0f))
                .text("服务")
                .fontSize(core::theme::scaled(11.0f))
                .color(t.colors.primaryText)
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .build();

            // 描述（可换行）。bug180：固定高盒（88..136）+ wrap，长描述折行溢出
            // 须按节点框 clip——不变量同 schema.text（折行溢出不越盒压参数区），
            // 否则墨迹直铺压到 148 的「参数 schema」标题/框。
            ui.text("mcp.dialog.detail.desc")
                .position(20.0f, 88.0f)
                .size(w - 40.0f, core::theme::scaled(48.0f))
                .text(tool->description())
                .fontSize(core::theme::scaled(13.0f))
                .lineHeight(core::theme::scaled(19.0f))
                .color(t.colors.textSecondary)
                .wrap(true)
                .clip()
                .build();

            // 参数区（池146）：inputSchema 全部属性为扁平类型（string/number/
            // integer/boolean）且 ≤ 6 个 → 两列镜像参数表单（行高 30 + 行距 8，
            // 3 行占 168..274；label 110 定宽同 formRow 口径（含墨迹 Center 垂直
            // 居中，bug216），输入/开关贴半列右缘，镜像几何对照提醒卡池132）；
            // 否则（嵌套 schema / 无参数 / 超上限）回退 schema JSON monospace
            // 展示块（空参调用，原行为不变）。
            if (!paramSpecs_.empty()) {
                const float paramHalfW = (w - 40.0f - 16.0f) * 0.5f;
                ui.text("mcp.dialog.detail.params.title")
                    .position(20.0f, 148.0f)
                    .size(w - 40.0f, core::theme::scaled(16.0f))
                    .text("参数")
                    .fontSize(core::theme::scaled(11.0f))
                    .color(t.colors.textTertiary)
                    .build();
                constexpr float kParamRowH = 30.0f;
                constexpr float kParamRowGap = 8.0f;
                constexpr float kParamLabelW = 110.0f;
                for (std::size_t i = 0; i < paramSpecs_.size(); ++i) {
                    const ParamSpec& spec = paramSpecs_[i];
                    const float rowY = 168.0f + static_cast<float>(i / 2) *
                                                   (kParamRowH + kParamRowGap);
                    const float colX = 20.0f +
                                       (i % 2 == 0 ? 0.0f
                                                   : paramHalfW + 16.0f);
                    const std::string baseId =
                        "mcp.dialog.detail.param." + spec.name;
                    ui.text(baseId + ".label")
                        .position(colX, rowY)
                        .size(kParamLabelW, kParamRowH)
                        .text(spec.name)
                        .fontFamily("monospace")
                        .fontSize(core::theme::scaled(11.0f))
                        // bug216：墨迹垂直居中（ui_kit::formRow 同口径）——旧
                        // lineHeight(30) 顶置凑数的墨迹落点与 components::input
                        // 盒内居中不一致，参数名与输入框错位（老板 2026-11-04 实测）
                        .verticalAlign(eui::VerticalAlign::Center)
                        .color(t.colors.textSecondary)
                        .maxWidth(kParamLabelW)
                        .overflow(core::TextOverflow::Ellipsis)
                        .clip()
                        .build();
                    // #641⑧：label 定宽截断 → hover 承载完整参数名。
                    if (core::TextPrimitive::measureTextWidth(
                            spec.name, "monospace",
                            core::theme::scaled(11.0f), 400) > kParamLabelW) {
                        components::tooltip(ui, baseId + ".label.tip")
                            .theme(comp)
                            .source(baseId + ".label")
                            .value(spec.name)
                            .anchor(colX + kParamLabelW * 0.5f,
                                    rowY + kParamRowH * 0.5f)
                            .bounds(kDialogW, kDialogH)
                            .minWidth(120.0f)
                            .maxWidth(kDialogW - 40.0f)
                            .zIndex(40)
                            .build();
                    }
                    if (spec.kind == ParamSpec::Kind::Bool) {
                        // 开关贴半列右缘（44×24 字面口径）；未拨动过不写入参数 JSON
                        ui_kit::wswitch(
                            ui, baseId + ".sw", boolValues_[spec.name],
                            colX + paramHalfW - 44.0f, rowY + 3.0f, 44.0f, 24.0f,
                            t, [this, key = spec.name](bool v) {
                                boolValues_[key] = v;
                                boolTouched_[key] = true;
                            });
                        continue;
                    }
                    const auto draftIt = stringDrafts_.find(spec.name);
                    components::input(ui, baseId + ".input")
                        .position(colX + kParamLabelW + 8.0f, rowY + 2.0f)
                        .size(paramHalfW - kParamLabelW - 8.0f, 26.0f)
                        .value(draftIt != stringDrafts_.end() ? draftIt->second
                                                              : std::string())
                        .placeholder(spec.required ? "必填" : "可选")
                        .fontSize(core::theme::scaled(12.0f))
                        .theme(comp)
                        .onChange([this, key = spec.name](const std::string& v) {
                            stringDrafts_[key] = v;
                        })
                        .build();
                }
                // 校验错误就近红字（表单下方固定槽位 278..294；无错不建不占位）
                if (!paramsError_.empty()) {
                    ui.text("mcp.dialog.detail.params.error")
                        .position(28.0f, 278.0f)
                        .size(w - 56.0f, 16.0f)
                        .text(paramsError_)
                        .fontSize(core::theme::scaled(11.0f))
                        .lineHeight(16.0f)
                        .color(t.colors.errorText)
                        .maxWidth(w - 56.0f)
                        .overflow(core::TextOverflow::Ellipsis)
                        .clip()
                        .build();
                }
            } else {
                // inputSchemaJson：monospace 展示块（浅底 + muted 边）
                ui.text("mcp.dialog.detail.schema.title")
                    .position(20.0f, 148.0f)
                    .size(w - 40.0f, core::theme::scaled(16.0f))
                    .text("参数 schema（JSON）")
                    .fontSize(core::theme::scaled(11.0f))
                    .color(t.colors.textTertiary)
                    .build();
                // #640③：回退形态无表单 →「试一下」以空参 {} 执行；执行前必须
                // 有明示（此前静默空参，带副作用工具有误跑风险）。
                ui.text("mcp.dialog.detail.schema.hint")
                    .position(20.0f, 162.0f)
                    .size(w - 40.0f, core::theme::scaled(14.0f))
                    .text("该工具参数为嵌套结构或超过 6 项，无参数表单；"
                          "点「试一下」将按空参数 {} 调用。")
                    .fontSize(core::theme::scaled(11.0f))
                    .color(t.colors.warningText)
                    .maxWidth(w - 40.0f)
                    .wrap(false)
                    .overflow(core::TextOverflow::Ellipsis)
                    .clip()
                    .build();
                ui.rect("mcp.dialog.detail.schema.box")
                    .position(20.0f, 168.0f)
                    .size(w - 40.0f, 118.0f)
                    .radius(t.sizes.radius)
                    .color(t.colors.background)
                    .border(1.0f, t.colors.borderMuted)
                    .build();
                // 不变量：schema 文本按节点框 clip，折行溢出不越 schema.box 压「运行结果」标题。
                ui.text("mcp.dialog.detail.schema.text")
                    .position(28.0f, 190.0f)
                    .size(w - 56.0f, core::theme::scaled(88.0f))
                    .text(tool->inputSchemaJson())
                    .fontFamily("monospace")
                    .fontSize(core::theme::scaled(12.0f))
                    .lineHeight(core::theme::scaled(17.0f))
                    .color(t.colors.textSecondary)
                    .wrap(true)
                    .clip()
                    .build();
            }

            // 结果区：成功/失败前缀区分；运行中占位
            ui.text("mcp.dialog.detail.result.title")
                .position(20.0f, 298.0f)
                .size(w - 40.0f, core::theme::scaled(16.0f))
                .text("运行结果")
                .fontSize(core::theme::scaled(11.0f))
                .color(t.colors.textTertiary)
                .build();
            const bool resultEmpty = !running && !hasResult;
            ui.rect("mcp.dialog.detail.result.box")
                .position(20.0f, 318.0f)
                // need394（D-2）：安装行迁走后结果区不再为两行安装钮让位，
                // 底缘预留回到操作行一行（32 + 上距 16 + 底距 20）→ 高 94
                .size(w - 40.0f, h - 318.0f - 52.0f - 16.0f)
                .radius(t.sizes.radius)
                .color(t.colors.background)
                .border(1.0f, t.colors.borderMuted)
                .build();
            // bug145：结果文本按行拆分入滚动区（盒内按行滚动、超长单行裁剪），
            // 不再单文本盒直铺越框；measure cache 键 = 运行序号 + 文本长度（换轮失效）
            const std::string display =
                resultDisplayText(running, hasResult, isError, resultText);
            const std::vector<std::string> resultLines = splitResultLines(display);
            const float resultLineH = core::theme::scaled(17.0f);
            components::scrollView(ui, "mcp.dialog.detail.result.scroll")
                .position(28.0f, 326.0f)
                .size(w - 56.0f, h - 326.0f - 52.0f - 16.0f)  // need394 D-2 同上
                .gap(0.0f)
                .step(resultLineH)
                .theme(comp)
                .contentKey("mcp.dialog.detail.result.v" +
                            std::to_string(tryRunSeq_) + "." +
                            std::to_string(resultText.size()))
                .content([&](eui::Ui& inner, float cw, float vh) {
                    (void)vh;
                    for (std::size_t i = 0; i < resultLines.size(); ++i) {
                        inner.text("mcp.dialog.detail.result.line." +
                                   std::to_string(i))
                            .position(0.0f, static_cast<float>(i) * resultLineH)
                            .size(cw, resultLineH)
                            .text(resultLines[i])
                            .fontFamily("monospace")
                            .fontSize(core::theme::scaled(12.0f))
                            .lineHeight(resultLineH)
                            .color(isError ? t.colors.errorText
                                           : (resultEmpty ? t.colors.textTertiary
                                                          : t.colors.textSecondary))
                            .maxWidth(cw)
                            .overflow(core::TextOverflow::Clip)
                            .clip()
                            .build();
                    }
                })
                .build();

            // 操作行（need394 D-2）：安装/卸载元素已整块迁到页头固定区，弹窗
            // 不再绘制任何安装行/hint 槽；只剩单行 [关闭][试一下]
            //（关闭 404..476、试一下 484..580，w=600，右缘留 20）
            components::button(ui, "mcp.dialog.detail.btn.try")
                .theme(comp, true)
                .position(w - 20.0f - 96.0f, h - 52.0f)
                .size(96.0f, 32.0f)
                .text(running ? "运行中…" : "试一下")
                .fontSize(core::theme::scaled(13.0f))
                .disabled(running)
                .onClick([this] { startTryRun(); })
                .build();
            components::button(ui, "mcp.dialog.detail.btn.close")
                .theme(comp, false)
                .position(w - 20.0f - 96.0f - 8.0f - 72.0f, h - 52.0f)
                .size(72.0f, 32.0f)
                .text("关闭")
                .fontSize(core::theme::scaled(13.0f))
                .onClick([this] { closeDetail(); })
                .build();
        })
        .build();
}

bool McpPageModule::onKeyEvent(const eui::KeyEvent& event) {
    if (event.action != eui::KeyAction::Press &&
        event.action != eui::KeyAction::Repeat) {
        return false;
    }
    if (event.key == eui::InputKey::Escape && detailOpen()) {
        closeDetail();
        return true;
    }
    // need#533 R1a：本页弹窗未消费时轮到桥嵌任务区弹窗（agent 侧自管开合）
    return app::agent_section::onSectionKey(event);
}

// need#597 #641⑥：切页重进不再复位折叠态（need#572 已裁决默认折叠 = 冷启口径，
// 由构造/onStart 保证；会话内保持展开是本次走查打磨项）。
void McpPageModule::onPageEnter() {}

void McpPageModule::onStart() {
    headExpanded_ = false;
    // 宿主安装态下一帧进页时重读（模块重入 / off→on 后文件可能变）
    installStatesLoaded_ = false;
    // need#597 #641⑤：开关失败红字 8s 自动回退静态说明（ticker 每帧驱动）。
    if (switchErrorTick_ == 0) {
        switchErrorTick_ = core::ticker::subscribe(
            {"mcp.switch_error_fade",
             [](core::ticker::Now, void* user) {
                 const auto self = static_cast<McpPageModule*>(user);
                 if (self->destructiveSaveError_.empty()) return;
                 self->destructiveSaveElapsed_ += 1.0f;
                 if (self->destructiveSaveElapsed_ >= kSwitchErrorSeconds) {
                     self->destructiveSaveError_.clear();
                     self->destructiveSaveElapsed_ = 0.0f;
                     core::platform::requestUiUpdate();
                 }
             },
             this, 0, 1, 0});
    }
    // mcp.health：只读诊断工具（need 219 F-05），注册跟随模块启停；
    // 注册失败只留痕不中断（agent 模块同口径）
    if (!healthRegistered_) {
        healthTool_ = makeMcpHealthTool();
        auto reg = ::core::ToolRegistry::instance().registerTool(healthTool_);
        if (reg.isFail()) {
            LOG_WARN("MCP: mcp.health 注册失败: " + reg.errorMessage());
            return;
        }
        healthRegistered_ = true;
    }
}

void McpPageModule::onStop() {
    // 先停后注销的 join 收束点：在途 execute 完整跑完（web_fetch 自限 10s），
    // 不硬杀不悬垂
    joinTryThread();
    tryRunning_.store(false, std::memory_order_release);
    // mcp.health 随模块停用注销（need 219 F-05）
    if (healthRegistered_) {
        ::core::ToolRegistry::instance().unregisterTool("mcp.health");
        healthRegistered_ = false;
    }
    healthTool_.reset();
    if (switchErrorTick_ != 0) {
        core::ticker::unsubscribe(switchErrorTick_);
        switchErrorTick_ = 0;
    }
}

// need#597 #640①：页内启动入口。模块页与设置模块互不依赖（模块隔离），改走
// Router payload 请设置页执行——设置页 compose 消费 "action:mcp_start"，从
// 配置读端口并启服务，失败经 toast 回执（跨页可见）。端口不在此处硬编码。
void McpPageModule::requestServiceStart() {
    auto* router = ::core::appRouter();
    if (router == nullptr) {
        serviceStartFailed_ = true;
        serviceStartError_ = "路由未装配，无法启动服务";
        serviceStartElapsed_ = 0.0f;
        return;
    }
    // 先假设成功；失败回执由设置页经 toast 投递（本行只承载路由不可达的兜底）。
    serviceStartFailed_ = false;
    serviceStartError_.clear();
    serviceStartElapsed_ = 0.0f;
    router->navigateTo(::core::PageId::Settings, "action:mcp_start");
}

// 启动回执行（8s 驻留）：失败原因红字；无消息 = 空（不占位）。计时走 compose
// 的 onFrame 秒数累计（测试不装 ticker 也能驱动）。
std::string McpPageModule::serviceStartLine() const {
    if (!serviceStartFailed_ || serviceStartElapsed_ >= kServiceErrorSeconds) {
        return std::string();
    }
    return "启动失败：" + serviceStartError_;
}

void McpPageModule::openSettings() const {
    if (auto* router = ::core::appRouter(); router != nullptr) {
        router->navigateTo(::core::PageId::Settings);
    }
}

void McpPageModule::openDetail(const std::string& name) {
    auto found = registry_->find(name);
    if (found.isFail()) return;  // 工具已被注销：不开空弹窗
    detailTool_ = found.value();
    buildParamSpecs();  // 池146：按当前工具 inputSchema 重建参数表单规格
    // need394：安装态归页头固定区（refreshInstallStatesIfNeeded 按需现读），
    // 详情弹窗不再读写安装态；不再因开窗清掉页头错误/待重启提示
    // 换工具打开：清上一工具的残留结果（同工具重开保留在途/已完成态）
    if (tryToolName_ != name && !tryRunning()) {
        std::lock_guard<std::mutex> lk(tryMutex_);
        tryResultText_.clear();
        tryDone_.store(false, std::memory_order_release);
        tryError_.store(false, std::memory_order_release);
        tryToolName_.clear();
        // 换工具同步清参数草稿与校验错误（同工具重开保留草稿，便于重试）
        stringDrafts_.clear();
        boolValues_.clear();
        boolTouched_.clear();
        paramsError_.clear();
    }
}

void McpPageModule::closeDetail() { detailTool_.reset(); }

void McpPageModule::startTryRun() {
    if (!detailTool_ || tryRunning()) return;
    if (tryThread_.joinable()) {
        tryThread_.join();  // 上一轮已完成未收割的先收（防御重复点击竞态）
    }
    // 池146：先校验 + 组装入参（UI 线程）；失败不发起 execute，错误就近显示
    auto args = buildArgsJson();
    if (args.isFail()) {
        paramsError_ = args.errorMessage();
        return;
    }
    paramsError_.clear();
    ++tryRunSeq_;
    const auto tool = detailTool_;  // keep-alive：注销瞬间不悬垂
    tryToolName_ = tool->name();
    tryRunning_.store(true, std::memory_order_release);
    tryDone_.store(false, std::memory_order_release);
    tryError_.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lk(tryMutex_);
        tryResultText_.clear();
    }
    tryThread_ = std::thread([this, tool, argsJson = args.value()] {
        auto r = tool->execute(argsJson);
        bool err = false;
        std::string text;
        if (r.isFail()) {
            err = true;
            text = r.errorMessage();
        } else {
            err = r.value().isError;
            text = r.value().text;
        }
        {
            std::lock_guard<std::mutex> lk(tryMutex_);
            tryResultText_ = std::move(text);
        }
        tryError_.store(err, std::memory_order_release);
        tryDone_.store(true, std::memory_order_release);
        // worker 置 done 后主动要帧，不等用户输入（settings 后台任务同口径）
        core::platform::requestUiUpdate();
    });
}

// 池146：解析当前工具 inputSchema → 参数规格。properties 缺失/为空、含非扁平类型
//（object/array/未知）或参数 > 6（两列 3 行上限）→ 表单不建，回退 schema JSON 框。
// 只重建规格，不动草稿（换工具的草稿清理在 openDetail）。
void McpPageModule::buildParamSpecs() {
    paramSpecs_.clear();
    if (!detailTool_) return;
    auto parsed = platform::json::parse(detailTool_->inputSchemaJson());
    if (parsed.isFail() || !parsed.value().isObject()) return;
    const platform::json::JsonObject schema = parsed.value().asObject();
    std::set<std::string> required;
    const platform::json::JsonValue reqValue = schema.get("required");
    if (reqValue.isArray()) {
        for (int i = 0; i < reqValue.size(); ++i) {
            const platform::json::JsonValue item = reqValue[i];
            if (item.isString()) required.insert(item.asString());
        }
    }
    const platform::json::JsonValue propsValue = schema.get("properties");
    if (!propsValue.isObject()) return;  // 无参数工具：无表单（schema 框兜底）
    const platform::json::JsonObject props = propsValue.asObject();
    std::vector<ParamSpec> specs;
    for (const auto& key : props.keys()) {
        const platform::json::JsonValue propValue = props.get(key);
        if (!propValue.isObject()) return;
        const platform::json::JsonValue typeValue =
            propValue.asObject().get("type");
        if (!typeValue.isString()) return;
        ParamSpec spec;
        spec.name = key;
        spec.required = required.count(key) > 0;
        const std::string type = typeValue.asString();
        if (type == "string") {
            spec.kind = ParamSpec::Kind::String;
        } else if (type == "number") {
            spec.kind = ParamSpec::Kind::Number;
        } else if (type == "integer") {
            spec.kind = ParamSpec::Kind::Integer;
        } else if (type == "boolean") {
            spec.kind = ParamSpec::Kind::Bool;
        } else {
            return;  // object/array/未知类型：不可简单渲染 → 整体回退
        }
        specs.push_back(std::move(spec));
    }
    if (specs.empty() || specs.size() > 6) return;
    paramSpecs_ = std::move(specs);
}

// 池146：草稿 → 入参 JSON 对象文本；校验失败文案点名参数与错因（可执行修正）。
// string 空串 = 未填；boolean 未拨动 = 不写入（工具侧默认值语义不被显式 false 覆盖）。
core::Result<std::string> McpPageModule::buildArgsJson() {
    platform::json::JsonObject args;
    static const std::string kEmpty;
    for (const auto& spec : paramSpecs_) {
        if (spec.kind == ParamSpec::Kind::Bool) {
            const auto touched = boolTouched_.find(spec.name);
            if (touched != boolTouched_.end() && touched->second) {
                args.set(spec.name, platform::json::makeBool(
                                        boolValues_[spec.name]));
            }
            continue;
        }
        const auto draftIt = stringDrafts_.find(spec.name);
        const std::string& raw =
            draftIt != stringDrafts_.end() ? draftIt->second : kEmpty;
        if (raw.empty()) {
            if (spec.required) {
                return core::Result<std::string>::fail(
                    core::ErrorCode::ValidationError,
                    "缺少必填参数：" + spec.name);
            }
            continue;  // 可选留空 = 不写入
        }
        char* end = nullptr;
        if (spec.kind == ParamSpec::Kind::Integer) {
            const long long value = std::strtoll(raw.c_str(), &end, 10);
            if (end == raw.c_str() || *end != '\0') {
                return core::Result<std::string>::fail(
                    core::ErrorCode::ValidationError,
                    "参数 " + spec.name + " 需为整数：当前「" + raw + "」");
            }
            args.set(spec.name, platform::json::makeInt(
                                    static_cast<std::int64_t>(value)));
        } else if (spec.kind == ParamSpec::Kind::Number) {
            const double value = std::strtod(raw.c_str(), &end);
            if (end == raw.c_str() || *end != '\0') {
                return core::Result<std::string>::fail(
                    core::ErrorCode::ValidationError,
                    "参数 " + spec.name + " 需为数字：当前「" + raw + "」");
            }
            args.set(spec.name, platform::json::makeDouble(value));
        } else {
            args.set(spec.name, platform::json::makeString(raw));
        }
    }
    auto serialized = platform::json::stringify(
        platform::json::JsonValue(std::move(args)));
    if (serialized.isFail()) {
        return core::Result<std::string>::fail(core::ErrorCode::Internal,
                                               "入参序列化失败");
    }
    return core::Result<std::string>::ok(serialized.value());
}

void McpPageModule::harvestTryRun() {
    if (!tryThread_.joinable()) return;
    if (!tryDone_.load(std::memory_order_acquire)) return;
    tryThread_.join();  // join 即 happens-before，之后读 tryResultText_ 安全
    tryRunning_.store(false, std::memory_order_release);
}

void McpPageModule::joinTryThread() {
    if (tryThread_.joinable()) {
        tryThread_.join();
    }
}

} // namespace module::mcp

extern "C" ::core::Module* create_mcp_page_module() {
    return new module::mcp::McpPageModule();
}
