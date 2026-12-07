// src/agent_section_bridge.h
// MCP 页嵌任务区桥。module_mcp 与 module_agent 互不 include，
// 均只经此缝交互（模式同 mcp_service_bridge / module_toggle_bridge：函数指针缝 +
// 默认桩 + static_assert 签名哨兵）。
// 弹窗归属（need533-tech §3）：弹窗状态机全在 agent 侧，MCP 根级只转发
// composeOverlays；同一时刻 Router 只 compose 一个宿主，无双画。
#pragma once

#include <eui/dsl_base.h>
#include <eui/types.h>  // 本头自含契约：eui::KeyEvent 此前靠消费方先包含——独立 -fsyntax-only 探测按单 TU 编译即暴露

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include <ui_kit/grid.h>

namespace app::agent_section {

// 任务区量取结果。taskCount < 0 = 语义「不画任务区」（未注册 / 任务源未就绪），
// 宿主不建节点、不留空洞。
struct SectionMeasure {
    int taskCount = -1;
    bool storeReady = false;
    // 区头下错误行占位（agent 侧 pageError_ 非空时网格体被压低的行数）；
    // 主页不再渲染「去 Claude 页」引导行（老板令 2026-12-06）
    int errorRows = 0;   // 0=无 1=错误行
};

// ── 布局协议常量（宿主与 agent 端共用唯一真源；均为 scaled 前基准 px）──
// 断点（gridColumns(340,560,8,3) 换算）：内容宽 ≥1036 → 3 列、688–1035 → 2 列、
// <688 → 1 列。改任一常量须同步 need533 设计 §6 断点表。
inline constexpr float kGridMinW = 340.0f;
inline constexpr float kGridMaxW = 560.0f;
inline constexpr float kGridGap = 8.0f;
inline constexpr int kGridMaxCols = 3;
inline constexpr float kSectionHeadH = 40.0f;
inline constexpr float kEmptyStateH = 200.0f;
inline constexpr float kErrorRowH = 24.0f;      // storeReady=false 的库错误行
inline constexpr float kPageErrorRowH = 16.0f;  // 区头下 pageError 行（与 UI 行盒一致）
inline constexpr float kCardH = 120.0f;

using MeasureHandler = SectionMeasure (*)();
// 在给定宽高内画任务区（区头 + 网格/空态/错误行）。坐标约定：agent 侧在
// (x, y) 平移后的局部 (0,0) 起画——宿主把区放进 clip stack，x/y 恒传区左上角。
using ComposeSectionHandler = void (*)(eui::Ui& ui, float x, float y, float w,
                                       float h);
// 根级弹窗 / toast 转发（agent 侧按各自开合标志决定画什么）。
using ComposeOverlaysHandler = void (*)(eui::Ui& ui, const eui::Screen& screen);
// Esc 等按键转发（宿主自己的弹窗优先消费，未消费才轮到任务区弹窗）。
using SectionKeyHandler = bool (*)(const eui::KeyEvent& event);

// 每槽传 nullptr = 恢复默认桩；四槽一起安装（装配期 / onStart 一次调用）。
void setHandlers(MeasureHandler measure, ComposeSectionHandler composeSection,
                 ComposeOverlaysHandler composeOverlays,
                 SectionKeyHandler onKey);

// 任务工具名判定缝（R2-lite 投影闸）：仅 agent 侧已注册的 task_<id>_<slug> 才算
// 任务投影卡——外部 MCP 服务的同名前缀工具不得被画成任务卡。默认桩 = false。
using TaskToolNamePredicate = bool (*)(const std::string& toolName);
void setTaskToolNamePredicate(TaskToolNamePredicate pred);
bool isAgentTaskTool(const std::string& toolName);

// 每帧 poll 缝（need#533 R1b）：AgentModule 降为装配层持有的组件后不再经 Router
// 帧驱动，run 结束迁移检测 / 通知授权等页无关维护由壳层（app_sidebar 帧路径）经
// 此缝轮询。独立 setter（不扩 setHandlers 元数，仿 mcp_service_bridge 的
// setDestructiveHandlers 先例）；默认桩 = no-op。
using PollHandler = void (*)();
void setPollHandler(PollHandler poll);
void pollRunEnd();

// 打开指定任务详情弹窗缝：MCP 工具网格点击 task_* 投影卡时经此缝路由至 agent 侧，
// 保持 module_mcp 与 module_agent 零互 include。默认桩 = no-op。
using OpenTaskDetailHandler = void (*)(int64_t taskId);
void setOpenTaskDetailHandler(OpenTaskDetailHandler handler);
void openTaskDetail(int64_t taskId);

// 解析动态任务工具名 task_<id> 或 task_<id>_<slug> → taskId；非任务工具返回 nullopt。
inline std::optional<int64_t> parseTaskToolId(const std::string& toolName) {
    constexpr std::string_view kPrefix = "task_";
    if (toolName.size() <= kPrefix.size() ||
        toolName.compare(0, kPrefix.size(), kPrefix) != 0) {
        return std::nullopt;
    }
    std::size_t pos = kPrefix.size();
    int64_t id = 0;
    while (pos < toolName.size() && toolName[pos] >= '0' &&
           toolName[pos] <= '9') {
        const int digit = toolName[pos] - '0';
        if (id > (std::numeric_limits<int64_t>::max() - digit) / 10) {
            return std::nullopt;
        }
        id = id * 10 + digit;
        ++pos;
    }
    if (pos == kPrefix.size() || id <= 0) return std::nullopt;
    if (pos != toolName.size() && toolName[pos] != '_') return std::nullopt;
    return id;
}

namespace detail {
// 嵌套 detail ns：字号倍率由调用方传（生产 = core::theme::fontScale()），
// 本桥不 drag core/theme.h 进 settings/probe 直编 TU。
inline float sectionHeight(float w, const SectionMeasure& m, float fontScale) {
    const float head = kSectionHeadH * fontScale +
                       m.errorRows * (kPageErrorRowH * fontScale);
    if (!m.storeReady) return head + kErrorRowH * fontScale;
    if (m.taskCount <= 0) return head + kEmptyStateH * fontScale;
    const auto [cols, cardW] =
        ui_kit::gridColumns(w, kGridGap, kGridMinW, kGridMaxW, kGridMaxCols);
    (void)cardW;
    const int rows = (m.taskCount + cols - 1) / cols;
    return head + rows * (kCardH * fontScale) +
           (rows - 1) * kGridGap * fontScale;
}
}  // namespace detail

namespace bridge_slots {

inline MeasureHandler& measureSlot() {
    static MeasureHandler h = nullptr;
    return h;
}
inline ComposeSectionHandler& composeSectionSlot() {
    static ComposeSectionHandler h = nullptr;
    return h;
}
inline ComposeOverlaysHandler& composeOverlaysSlot() {
    static ComposeOverlaysHandler h = nullptr;
    return h;
}
inline SectionKeyHandler& keySlot() {
    static SectionKeyHandler h = nullptr;
    return h;
}

}  // namespace bridge_slots

inline void setHandlers(MeasureHandler measure,
                        ComposeSectionHandler composeSection,
                        ComposeOverlaysHandler composeOverlays,
                        SectionKeyHandler onKey) {
    bridge_slots::measureSlot() = measure;
    bridge_slots::composeSectionSlot() = composeSection;
    bridge_slots::composeOverlaysSlot() = composeOverlays;
    bridge_slots::keySlot() = onKey;
}

// 任务区总高（host stack 显式高单源）：错误行 / 空态 / 网格三态。
inline float sectionHeight(float w, const SectionMeasure& m, float fontScale) {
    return detail::sectionHeight(w, m, fontScale);
}

inline SectionMeasure measure() {
    auto h = bridge_slots::measureSlot();
    return h ? h() : SectionMeasure{};
}
inline void composeSection(eui::Ui& ui, float x, float y, float w, float h) {
    auto fn = bridge_slots::composeSectionSlot();
    if (fn) fn(ui, x, y, w, h);
}
inline void composeOverlays(eui::Ui& ui, const eui::Screen& screen) {
    auto fn = bridge_slots::composeOverlaysSlot();
    if (fn) fn(ui, screen);
}
inline bool onSectionKey(const eui::KeyEvent& event) {
    auto fn = bridge_slots::keySlot();
    return fn ? fn(event) : false;
}

inline TaskToolNamePredicate& taskToolNameSlot() {
    static TaskToolNamePredicate h = nullptr;
    return h;
}
inline void setTaskToolNamePredicate(TaskToolNamePredicate pred) {
    taskToolNameSlot() = pred;
}
inline bool isAgentTaskTool(const std::string& toolName) {
    auto fn = taskToolNameSlot();
    return fn ? fn(toolName) : false;
}

inline PollHandler& pollSlot() {
    static PollHandler h = nullptr;
    return h;
}
inline void setPollHandler(PollHandler poll) { pollSlot() = poll; }
inline void pollRunEnd() {
    auto fn = pollSlot();
    if (fn) fn();
}

inline OpenTaskDetailHandler& openTaskDetailSlot() {
    static OpenTaskDetailHandler h = nullptr;
    return h;
}
inline void setOpenTaskDetailHandler(OpenTaskDetailHandler handler) {
    openTaskDetailSlot() = handler;
}
inline void openTaskDetail(int64_t taskId) {
    auto fn = openTaskDetailSlot();
    if (fn) fn(taskId);
}

}  // namespace app::agent_section

// 签名漂移哨兵：转发函数或 Handler 别名任一变动即编译红（抄 mcp_service_bridge）。
static_assert(
    std::is_same_v<decltype(&app::agent_section::measure),
                   app::agent_section::MeasureHandler>,
    "agent_section_bridge: measure 签名漂移");
static_assert(
    std::is_same_v<decltype(&app::agent_section::composeSection),
                   app::agent_section::ComposeSectionHandler>,
    "agent_section_bridge: composeSection 签名漂移");
static_assert(
    std::is_same_v<decltype(&app::agent_section::composeOverlays),
                   app::agent_section::ComposeOverlaysHandler>,
    "agent_section_bridge: composeOverlays 签名漂移");
static_assert(
    std::is_same_v<decltype(&app::agent_section::onSectionKey),
                   app::agent_section::SectionKeyHandler>,
    "agent_section_bridge: onSectionKey 签名漂移");
static_assert(
    std::is_same_v<decltype(&app::agent_section::setHandlers),
                   void (*)(app::agent_section::MeasureHandler,
                            app::agent_section::ComposeSectionHandler,
                            app::agent_section::ComposeOverlaysHandler,
                            app::agent_section::SectionKeyHandler)>,
    "agent_section_bridge: setHandlers 签名漂移");
static_assert(
    std::is_same_v<decltype(&app::agent_section::openTaskDetail),
                   app::agent_section::OpenTaskDetailHandler>,
    "agent_section_bridge: openTaskDetail 签名漂移");
static_assert(
    std::is_same_v<decltype(&app::agent_section::setOpenTaskDetailHandler),
                   void (*)(app::agent_section::OpenTaskDetailHandler)>,
    "agent_section_bridge: setOpenTaskDetailHandler 签名漂移");

static_assert(std::is_same_v<decltype(&app::agent_section::setPollHandler),
                             void (*)(app::agent_section::PollHandler)>,
              "agent_section_bridge: setPollHandler 签名漂移");
static_assert(std::is_same_v<decltype(&app::agent_section::pollRunEnd),
                             app::agent_section::PollHandler>,
              "agent_section_bridge: pollRunEnd 签名漂移");

static_assert(std::is_same_v<decltype(&app::agent_section::setTaskToolNamePredicate),
                             void (*)(app::agent_section::TaskToolNamePredicate)>,
              "agent_section_bridge: setTaskToolNamePredicate 签名漂移");
static_assert(std::is_same_v<decltype(&app::agent_section::isAgentTaskTool),
                             app::agent_section::TaskToolNamePredicate>,
              "agent_section_bridge: isAgentTaskTool 签名漂移");
