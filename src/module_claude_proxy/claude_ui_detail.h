// 右栏单元：详情面板三 pane（基础信息 / 模型配置 / 环境变量）+ 操作按钮组。
// 契约：每个 pane 函数返回本 pane 内容底沿 y（与 y0 同坐标系）。
// 布局锚定式：贴底元素锚容器底（actY = bodyH − 动作块预留），行数预算用真实裁剪下沿 contentBottom。
#pragma once

#include "claude_service.h"
#include "claude_ui_state.h"

#include <components/theme.h>
#include <core/theme.h>
#include <eui/dsl_base.h>

#include <ctime>
#include <functional>
#include <string>
#include <vector>

namespace module::claude {

// 详情面板的只读输入（compose 每帧装配；指针指向调用方存活对象）
struct DetailView {
    ClaudeService* svc = nullptr;      // 只读 getter（接管态 / 警告行 / 生效 env 端口）
    const Profile* shown = nullptr;    // 优先用户选中，其次激活；可为 null
    std::string nameValue;             // 名称（无 profile → "(未启用)"）
    std::string modelValue;            // 模型摘要（modelsSummary）
    std::string urlValue;              // Base URL
    std::string tokenValue;            // API Key 脱敏提示
    // 测试连通后台进行中（bug628①）：动作区按钮禁用 + 文案「测试中…」，结果由模块收割。
    bool testPending = false;
};

// 生效来源短标签（compose 装配与 pane 共用的单一来源）：三类来源 → 中文标签
const char* envSourceLabel(EnvSource s);

// pane 绘制副产物（诊断日志用）：实际画出的行数 / 可画的总行数。
// 只给「行数预算型」pane（环境变量）填，把「为什么只画了 N 行」客观化。
struct PaneRows {
    int shown = 0;
    int total = 0;
};

// 右栏操作按钮组的回调（compose 每帧装配）
struct DetailActions {
    // 未选中 Profile 时的统一红字提示（标题 + 说明；各键标题不同）
    std::function<void(const std::string& title, const std::string& msg)> warn;
    std::function<void(const Profile& p)> test;                      // 测试连通
    std::function<void(const Profile& p)> edit;                      // 编辑
    // 模型配置 pane 的「1M」开关落库：入参 = profile id + 槽位表下标（表序）+ 目标状态。
    // 只有可用行（支持 1M 且 base 非空）会触发（其余置灰不挂 onChange）。
    std::function<void(int64_t profileId, std::size_t slotIndex, bool on)> setOneM;
};

// 「⋯ 更多」动作菜单（bug626）：把删除/编辑/复制/设为当前从「只有右键」搬进详情
// 动作区；卡片与详情是同一份动作，语义与右键菜单一致。
struct DetailMenuActions {
    std::function<void(const Profile& p)> edit;                       // 编辑
    std::function<void(const Profile& p)> copyConfig;                 // 复制配置
    std::function<void(int64_t id, const std::string& name)> remove;  // 删除
    std::function<void(int64_t id)> setActive;                        // 设为当前
};

// 三个 pane：各自返回内容底沿（见文件头契约）
// contentBottom = 内容框可用底（drawDetailPanel 由 bodyH 推出）：pane 画出的
// 内容不得越过它（行数预算按它推）。rows 非空时回填行数统计（诊断日志用）。
// id: claude.field.* / claude.slot.* / claude.env.*
float drawDetailBasic(eui::Ui& ui, float x0, float y0, float w,
                      const core::theme::Tokens& t, const DetailView& v,
                      float contentBottom);
// a = 动作回调；模型映射 pane 的「1M」开关经 a.setOneM 落库
float drawDetailModels(eui::Ui& ui, float x0, float y0, float w,
                       const core::theme::Tokens& t, const DetailView& v,
                       const DetailActions& a, float contentBottom);
float drawDetailEnv(eui::Ui& ui, float x0, float y0, float w,
                    const core::theme::Tokens& t, const DetailView& v,
                    float contentBottom, PaneRows* rows = nullptr);
// 整个右栏（底板 column + overlay stack）：标题 + tabs 三页 + pane 分派 + 操作按钮组。
// xOffset = 右栏在 claude.body row 内的 x 起点（= 左栏宽 + gap）。
// m = bug626「⋯ 更多」菜单动作；screen = 菜单 dismiss 层与锚点换算用。
void drawDetailPanel(eui::Ui& ui, const eui::Screen& screen,
                     float rightW, float bodyH, float xOffset,
                     const core::theme::Tokens& t,
                     const components::theme::ThemeColorTokens& themeTokens,
                     DetailState& st, const DetailView& v,
                     const DetailActions& a, const DetailMenuActions& m);

} // namespace module::claude
