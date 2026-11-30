// 任务执行页（票据 06 / 07 / 08 / 10）：任务级前置、环境与服务执行清单、撤回、
// 提交（Draft→Pending）、任务状态（作废 / 恢复）。
//
// 契约：
//   - 宿主注入 ReleaseStore + 跨帧 state；本页只在 state.dirty 或 taskId 变化时读库，
//     渲染帧不查库。其它层改了任务数据（例如配置查看层保存）后必须置 state.dirty。
//   - 所有判定走 release_logic 的纯函数：进度、环境完成、任务完成、时间基准、提交校验；
//     本页不另算一套。提醒窗不在这里（release_reminder 独立负责）。
//   - 配置内容查看 / 编辑由本页自绘页内全屏编辑层（不经模块回调）；actions.viewConfig
//     保留为可选扩展口，本页不再调用。撤回 / 作废 / 恢复 / 校验清单（提交 / 独立
//     校验共用）是本页交互的一部分，本页自行绘制。
//   - 状态只跟时间与完成度走：Draft 不自动离开（仅「提交」按钮显式推进）；Pending 到
//     时间基准 → Running；Running / Pending 在全部完成后 → Done；Voided 只能手动
//     恢复。提前勾选前置不会让状态提前跳变。
//   - 服务顺序没有独立列：调整结果只记一条 scope=环境名 / step=reorder 的 TaskLog，
//     渲染时按最后一条还原；没有日志按读取顺序。不要为了「更干净」给 TaskService
//     加 sort 字段——store / types 属共享契约，本页无权改。
//   - 配置顺序写回 TaskConfig.order（upsertTaskConfig）；服务 / 配置排序只在
//     Draft / Pending 可调，执行中锁定。
//   - 二次确认前不写库；所有写失败经 Result 回显到 notice，不抛异常。
//   - 「校验」是只读动作：随时可跑、不改任务状态；不通过时标红缺失项并弹清单，
//     通过只给反馈。「提交」仍按 validateTask 结果决定是否放行。
//   - 配置内容（编辑层保存）/ 服务分支保存后（宿主置 state.dirty）重读时对比旧快照：
//     内容变了旧确认不作数——已完成的对应步骤自动撤回并记 action=revoke 日志；
//     未完成的不动。分支缓冲（branchEditText）与 state.services 隔离：若 onChange
//     直改内存，重读对账 prev==DB 会空转、旧确认不撤——保存路径必须走
//     detail::applySaveBranch（落库成功才置 dirty）。
//   - 跳过（配置项）与移除（服务 / 环境）都直接写库后置 dirty 重读；已跳过配置项的
//     编辑层只读，Done / Voided 整单只读：勾选、跳过、移除、撤回、编辑、排序全部
//     禁用；配置内容仍可查看（只读）。
#pragma once

#include "release_checklist.h"
#include "release_types.h"
#include <eui/dsl.h>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace module::release {

class ReleaseStore;

// 二次确认类型（None = 无弹层；ValidationReport = 校验未通过清单；
// RemoveService / RemoveEnv = 服务 / 环境移除确认；WithdrawSubmission = 撤回提交）。
enum class ReleaseDetailConfirm {
    None,
    Revoke,
    VoidTask,
    RestoreTask,
    RemoveService,
    RemoveEnv,
    ValidationReport,
    WithdrawSubmission,
    StepComplete  // 强确认门（need192 §6）：步骤/配置/前置完成前的逐字「确认」校验
};

// 撤回目标类型。
enum class ReleaseDetailRevokeKind { Prereq, Announce, Step, Config };

// 拖拽排序的目标类型。
enum class ReleaseDetailDragKind { None, ServiceOrder, ConfigOrder };

// 拖拽中间态（跨帧）：只记录锚点与目标插位，松手才写库。
// 反重构警告：serviceId / configKind 是落库依据，不得换成会随重绘过期的列表索引。
struct ReleaseDetailDragState {
    ReleaseDetailDragKind kind = ReleaseDetailDragKind::None;
    bool active = false;             // 超过框架 dragThreshold 才置位
    std::int64_t envId = 0;          // 服务拖拽：所属环境
    std::string envName;             // 服务拖拽：日志 scope
    std::int64_t serviceId = 0;      // 服务拖拽 = 被拖服务；配置拖拽 = 所属服务
    ConfigKind configKind = ConfigKind::Nacos;
    int sourceIndex = -1;            // 去源前在可视序列中的下标
    int targetIndex = -1;            // 去源后的插入位（0..n；-1 = 无有效目标）
    float deltaY = 0.0f;             // 按下点起的逻辑像素位移（DragEvent::totalY / scale）
};

// 页面会话态（宿主持有，跨帧存活）。
struct ReleaseDetailUiState {
    std::string taskId;             // 输入：要展示的任务 id（十进制文本）
    bool dirty = true;              // 置 true 时下一帧读库
    std::string loadedTaskId;       // 内部：已加载的 taskId（检测切换）
    std::string loadError;          // 读库失败的人类可读原因
    std::string notice;             // 最近一次操作反馈（成功 / 拒绝 / 失败）
    bool noticeIsError = false;

    Task task;
    // 内部：按时间与完成度推导出的展示状态；推进写库成功后同步到 state.task.status。
    TaskStatus displayStatus = TaskStatus::Draft;
    bool statusWriteFailed = false;  // 状态推进写库失败后不每帧重复提示

    // 未移除环境；服务 / 配置 / 步骤为全部环境汇总（removed 标志保留，逻辑层自行忽略）。
    std::vector<TaskEnv> envs;
    std::vector<TaskService> services;
    std::vector<TaskConfig> configs;
    std::vector<TaskStep> steps;
    // 任务日志：服务顺序还原的唯一依据（不逐帧读库）。写入成功后同步追加。
    std::vector<TaskLog> logs;

    // 提交校验：active 时 validationMissing 为 release_logic::validateTask 的原样输出，
    // 用于标红对应项；数据重读后按同一函数重算，不在 UI 重推规则。
    bool validationActive = false;
    std::vector<std::string> validationMissing;

    // 服务 / 配置拖拽排序中间态。
    ReleaseDetailDragState drag;

    // 二次确认弹层。
    ReleaseDetailConfirm confirm = ReleaseDetailConfirm::None;
    ReleaseDetailRevokeKind revokeKind = ReleaseDetailRevokeKind::Prereq;
    std::string revokePrereq;        // "pretest" / "cab" / "nacos" / "db"
    std::int64_t revokeServiceId = 0;
    StepKind revokeStepKind = StepKind::MergeBranch;
    ConfigKind revokeConfigKind = ConfigKind::Nacos;
    std::string revokeScope;         // 日志 scope（服务名 / 任务）
    std::string revokeStepLabel;     // 日志 step 与确认文案

    // 服务 / 环境移除二次确认的目标与文案。
    std::int64_t removeServiceId = 0;
    std::int64_t removeEnvId = 0;
    std::string removeName;          // 确认文案中的服务名 / 环境名

    // 「加环境」选层（批次 A-8）：任务建好后此前只能移除环境、不能再加，
    // 漏选一个环境只能作废重建、已勾进度全丢。addEnvOpen 时弹出可选环境列表
    //（基础配置里尚未加入本任务的那些）；选中即按建单同款快照逻辑写入并重读。
    bool addEnvOpen = false;
    // 「改期」层（批次 A-8 后半）：计划上线日此前只能在建单时定，改期 = 作废重建。
    // 打开时以当前 planDate 为锚点初始化滚轮草稿。
    bool replanOpen = false;
    int replanYear = 0;
    int replanMonth = 1;
    int replanDay = 1;
    std::vector<std::int64_t> addEnvCandidates;   // 打开时算好的候选 EnvDef id
    std::vector<std::string> addEnvNames;         // 与上表一一对应的显示名

    // 配置编辑层（页内自绘全屏，不依赖模块注入）：editorOpen 时盖住整页。
    // editorText 是编辑缓冲（只写库不直改 state.configs，保存后置 dirty 重读，
    // 内容变化的自动撤回由 loadDetail → applyContentRevocations 对账完成）。
    bool editorOpen = false;
    std::int64_t editorServiceId = 0;
    ConfigKind editorKind = ConfigKind::Nacos;
    std::string editorText;

    // 分支编辑缓冲（池 54，编辑态服务卡 44px 表单行）：branchEditServiceId = 0
    // 表示无待提交缓冲（仅聚焦未输入不登记）。单槽：blur/Enter/Esc 统一经
    // detail::applySaveBranch 提交，成功清缓冲置 dirty；切任务由 loadDetail 清。
    std::int64_t branchEditServiceId = 0;
    std::string branchEditText;

    // —— 池 53 双模式（发布态状态机 + F-23 锚点）——
    // F-23：提醒「去处理」的落点请求；宿主在打开任务详情前写入，详情页
    // 消费（发布态滚动定位当前步）后立即清空，不跨重读残留。
    std::string pendingAnchor;

    // 强确认门（need192 §6）：完成类动作先弹 420 逐字确认，确认才落态（二次确认
    // 前不写库契约不变）。gateApply 暂存落态动作，输入 trim 后逐字匹配「确认」才
    // 可执行；取消 / Esc / 遮罩关闭一律无副作用。切任务由 loadDetail 清空。
    std::string gateTitle;    // 弹窗标题：「执行确认 · 合并分支」
    std::string gateSubject;  // 即将标记完成：{环境} / {服务} / {步骤名}
    std::string gateImpact;   // 完成后系统将：…
    std::string gateInput;    // 逐字校验输入缓冲
    std::function<void(ReleaseStore&, ReleaseDetailUiState&)> gateApply;

    // —— need192 §1.2 焦点式双栏（编辑态）——
    // 焦点区当前服务；0 = 未选（绘制时兜底首个 live 服务并写回）。切任务由
    // loadDetail 清零。
    std::int64_t focusedServiceId = 0;

    // —— need192 §4.6 公告弹窗（640 Wide，draft 缓冲保存才落 task）——
    bool announceEditorOpen = false;
    std::string announceEditText;
    // notice 写入时刻（nowUnix 秒）：3 秒自动消失的判据，0 = 不自动消失。
    std::int64_t noticeAt = 0;
    // 轨道组折叠记忆（键 = 组 id）：缺省 = 完成组收起、当前步所在组强制展开；
    // 状态变化（确认/撤回）触发重读后清空重算默认态。
    std::map<std::string, bool> trackGroupState;

    // —— need388 可配置检查单 ——
    // 每任务一份，随 loadDetail 一次读齐（键 release.checklist.<taskId>）。条目只从
    // UI 改（apply 收整份列表 → 落库 → 置 dirty 重读），不做增量写。
    std::vector<ChecklistItem> checklist;
    std::string checklistDraft;   // 新增项输入缓冲（跨帧；切任务清空）
};

// 调用方注入的动作。viewConfig 保留为可选扩展口（历史契约）：详情页的配置查看 /
// 编辑已改为页内自绘全屏编辑层，本页不再调用 viewConfig。
// 回调参数只是调用期引用：调用方需自行拷贝再跨帧使用（本页可能随后重读数据）。
struct ReleaseDetailActions {
    std::function<void(const TaskEnv&, const TaskService&, const TaskConfig&)> viewConfig;
    // 返回任务列表：由模块注入（模块层 Esc 返回之外的新入口）。
    // 默认空 = 页头不显示「← 返回」按钮；注入后按钮执行本回调。
    std::function<void()> onBack;
    // 「去基础配置」空态链接（任务无环境时的就近出口）：由模块注入导航；
    // 默认空 = 只显示文案不渲染链接。
    std::function<void()> onOpenConfig;
};

// 页面入口：dirty 时从 store 读一次，再渲染并处理交互。
// store 必须比本页元素树活得久（模块成员）。
void composeReleaseDetailPage(eui::Ui& ui, const eui::Screen& screen,
                              ReleaseStore& store, ReleaseDetailUiState& state,
                              const ReleaseDetailActions& actions =
                                  ReleaseDetailActions{});

} // namespace module::release