// 动作执行与渠道投递编排实现（S4）。分层：本文件不依赖 platform/EUI-NEO，
// 只经 S3 ScheduleStore 落账、经 S5 ChannelRegistry 投递。
// 例外（need527）：wecom 行级物化需要 parseWecomConfig + makeWecomChannel + HTTP
// 发送，故本文件经 channels/wecom.h 引入 platform::http——这是渠道实现自身的
// 依赖，不是业务层新增耦合。
#include "module_schedule/action_runner.h"

#include "core/logging.h"
#include "core/time.h"
#include "module_schedule/channels/wecom.h"
#include "module_schedule/schedule_store.h"

#include <memory>
#include <sstream>
#include <utility>

namespace module::schedule {

// ============ 纯函数 ============

// 阶梯 0s/30s/300s 是三次尝试相对 planned_at 的绝对偏移（§4.9/验收 7）：第 1 次
// 失败 → 下次在 +30s，第 2 次失败 → 下次在 +300s。真实 Receipt 只有 status 稳定串、
// 无结构化建议延迟字段，suggestedSec 保留参数位（当前 dispatch 恒传 0）。
int64_t retryDelaySec(int attempt, int64_t suggestedSec) {
    const int idx = (attempt >= 1 && attempt < kMaxDeliveryAttempts)
                        ? attempt
                        : (kMaxDeliveryAttempts - 1);
    const int64_t ladder = kRetryLadderSec[idx];
    return suggestedSec > ladder ? suggestedSec : ladder;
}

// S5 对齐点①：真实 Receipt 只有 {status, detail} 两个稳定串字段
// （channel_registry.h，渠道实现与测试断言共用同一套 status 词汇，见 wecom.h 状态表）。
// 分类（§4.9）：ok/queued = 成功；retryable:* 与 rate_limited = 可重试；
// missing_secret = 配置缺失（app_secrets 无密钥，wecom.h 状态表），终态 dropped
// 但不停用不重试——§4.9 只允许 93000 类永久失败停用渠道；其余 = 永久失败。
ReceiptClass classifyReceipt(const module::schedule::Receipt& receipt) {
    const std::string& s = receipt.status;
    // 成功：本仓渠道自报 ok/queued；OS 通知渠道直接透传 platform::notify::Status
    // 的字符串（见 channels/os_notification.cpp 与 notification.cpp statusToString）。
    // accepted/deduped 是「已投递」语义——此前未列入，导致首投成功即被判
    // kPermanent → 按 §4.9 停用渠道（提醒永久失效且用户不知情）。
    if (s == "ok" || s == "queued" || s == "accepted" || s == "deduped" ||
        s == "not_bundled")
        return ReceiptClass::kSuccess;
    if (s == "missing_secret") return ReceiptClass::kConfigMissing;
    // 可重试：本仓 retryable:* 前缀 + 限速 + OS 侧环境类失败（权限未定/后端不可用）。
    // permission_denied 归可重试而非永久：用户去系统设置授权后即可恢复，
    // 停用渠道会让「授权后仍收不到」变成需要手工重新启用的暗坑。
    if (s.rfind("retryable:", 0) == 0 || s == "rate_limited" ||
        s == "permission_denied" || s == "not_determined" ||
        s == "backend_unavailable")
        return ReceiptClass::kRetryable;
    return ReceiptClass::kPermanent;
}

namespace {

// action_json 只认三个可选文本字段；解析失败/缺失一律回退，不因配置错误崩执行。
ActionText parseActionTextImpl(const std::string& actionJson, const std::string& ruleName) {
    ActionText out;
    out.title = ruleName;
    out.body = ruleName;
    // 轻量提取：{"title":"...","body":"...","deeplink":"...","key":"..."}——按 JSON
    // 字符串规则扫描：反斜杠转义不终止取值，并还原 \\ \" \n \r \t（与编辑弹窗
    // escapeJsonString 写侧成对：多行提示文本里的换行必须还原成真换行）。
    const auto extract = [&](const char* key) -> std::string {
        const std::string needle = std::string("\"") + key + "\":\"";
        std::size_t pos = actionJson.find(needle);
        if (pos == std::string::npos) return {};
        pos += needle.size();
        std::string value;
        for (; pos < actionJson.size(); ++pos) {
            const char c = actionJson[pos];
            if (c == '"') return value;
            if (c != '\\') {
                value += c;
                continue;
            }
            if (++pos >= actionJson.size()) break;
            switch (actionJson[pos]) {
                case 'n': value += '\n'; break;
                case 'r': value += '\r'; break;
                case 't': value += '\t'; break;
                default: value += actionJson[pos]; break;  // \" \\ 及其余转义取字面字符
            }
        }
        return {};  // 未闭合
    };
    const std::string title = extract("title");
    const std::string body = extract("body");
    const std::string deeplink = extract("deeplink");
    const std::string key = extract("key");
    if (!title.empty()) out.title = title;
    if (!body.empty()) out.body = body;
    if (!deeplink.empty()) out.deeplink = deeplink;
    if (!key.empty()) out.key = key;
    return out;
}

} // namespace

ActionText parseActionText(const std::string& actionJson, const std::string& ruleName) {
    return parseActionTextImpl(actionJson, ruleName);
}

// ============ InternalTaskRegistry ============

void InternalTaskRegistry::registerTask(const std::string& key, TaskFn fn) {
    tasks_[key] = std::move(fn);
}

core::Result<TaskOutcome> InternalTaskRegistry::invoke(const TaskInvoke& invoke) const {
    const auto it = tasks_.find(invoke.key);
    if (it == tasks_.end() || !it->second) {
        return core::Result<TaskOutcome>::fail(
            core::ErrorCode::NotFound,
            "InternalTaskRegistry：未注册的任务 key=" + invoke.key);
    }
    return it->second(invoke);
}

void InternalTaskRegistry::resetForTest() { tasks_.clear(); }

std::vector<std::string> InternalTaskRegistry::taskKeys() const {
    std::vector<std::string> out;
    out.reserve(tasks_.size());
    for (const auto& [key, fn] : tasks_) {
        (void)fn;
        out.push_back(key);
    }
    return out;
}

// ============ ActionRunner ============

ActionRunner::ActionRunner(ScheduleStore& store, ChannelRegistry& channels,
                           InternalTaskRegistry& tasks)
    : store_(store), channels_(channels), tasks_(tasks) {}

void ActionRunner::resetForTest() {
    httpInFlight_.clear();
    rowChannels_.clear();
}

void ActionRunner::setWecomSenderForTest(WecomHttpSender sender) {
    wecomSenderForTest_ = std::move(sender);
    // 已物化的实例必须丢弃：换 sender 后旧实例仍指向旧发送器
    rowChannels_.clear();
}

// S5 对齐点②：真实注册表键 = 渠道 kind 字符串（"toast" 等），入口是
// deliver(vector<string>, Delivery) → Result<DispatchReport>（无按 int64 id 的
// deliver）。引擎按 schedule_channel 配置行 id（int64）分发：先经 store 取该行
// kind，再投递并取该渠道回执。配置行缺失/未注册渠道/已停用 = 配置错误 → fail，
// 由 dispatchOnce 判永久失败不重试。
//
// 行级物化（need527）：wecom 是**按行配置**的渠道——每行有自己的 config_json
// 与 secret_ref，而注册表按 kind 只有一个单例，且内置单例是用 WecomConfig{}
// 默认构造的（channelDbId=0 → 恒读 app_secrets 的 wecom.0）。用户新建的渠道行
// 因此永远读不到自己那条密钥，投递恒回 missing_secret。修法 = wecom 行在投递
// 时按行构造渠道实例（不走注册表单例），其余 kind（fullscreen/toast/os/silent
// 无 per-row 配置）仍走注册表。实例按行 id 缓存，配置行 updated_at 变化才重建
// ——令牌桶限频状态必须跨投递保留，每次新建会让 18 条/分钟限额失效。
namespace {
core::Result<module::schedule::Receipt> deliverViaRegistry(
    ScheduleStore& store, ChannelRegistry& channels, int64_t channelId,
    const module::schedule::Delivery& delivery,
    std::map<int64_t, RowChannel>& rowChannels,
    const WecomHttpSender& wecomSender) {
    auto got = store.getChannel(channelId);
    if (got.isFail()) {
        return core::propagate<module::schedule::Receipt>(got);
    }
    if (!got.value().has_value()) {
        return core::Result<module::schedule::Receipt>::fail(
            core::ErrorCode::NotFound,
            "渠道配置不存在：id=" + std::to_string(channelId));
    }
    if (!got.value()->enabled) {
        // 停用渠道（§4.9 永久失败后 enabled=0）不再参与投递：后续触发按配置错误
        // 落 dropped 终态，不打后端、不重试。
        return core::Result<module::schedule::Receipt>::fail(
            core::ErrorCode::NotFound,
            "渠道已停用：id=" + std::to_string(channelId));
    }
    const ChannelRecord& row = *got.value();
    const std::string kind = row.kind;

    // 行级物化：只有带 per-row 配置的渠道需要（当前仅 wecom）。
    if (kind == kChannelWecom) {
        RowChannel& slot = rowChannels[channelId];
        if (!slot.channel || slot.updatedAt != row.updatedAt) {
            auto cfg = parseWecomConfig(row.configJson, row.id, row.secretRef);
            if (cfg.isFail()) {
                return core::propagate<module::schedule::Receipt>(cfg);
            }
            slot.channel = makeWecomChannel(cfg.value(), wecomSender);
            slot.updatedAt = row.updatedAt;
        }
        return slot.channel->deliver(delivery);
    }

    auto report = channels.deliver(std::vector<std::string>{kind}, delivery);
    if (report.isFail()) {
        return core::propagate<module::schedule::Receipt>(report);
    }
    const auto& entries = report.value().entries;
    if (entries.empty()) {
        return core::Result<module::schedule::Receipt>::fail(
            core::ErrorCode::NotFound, "渠道分发报告为空");
    }
    return entries.front().receipt;
}
// S5 对齐点③：真实注册表无 deliverLocal——本地一次性告警（最终失败降级/
// 永久失败告警）改为「取内置 toast 渠道 id 再 deliver」，只改本函数。
core::Result<module::schedule::Receipt> localAlertViaRegistry(
    ChannelRegistry& channels, const module::schedule::Delivery& delivery) {
    auto report = channels.deliver(std::vector<std::string>{kChannelToast}, delivery);
    if (report.isFail()) {
        return core::propagate<module::schedule::Receipt>(report);
    }
    const auto& entries = report.value().entries;
    if (entries.empty()) {
        return core::Result<module::schedule::Receipt>::fail(
            core::ErrorCode::NotFound, "本地告警分发报告为空");
    }
    return entries.front().receipt;
}

// need291 fire-and-forget 收口：store/告警写失败统一 WARN 留痕（含 sqlite
// errorMessage），不静默丢弃。投递行插入（insertDelivery）既有严检早退
// 不变；本 helper 只负责可见性，不改变调用点的 Result 链语义。
template <typename T>
void logWriteFailure(const char* site, const core::Result<T>& r) {
    if (r.isFail()) {
        LOG_WARN(std::string("action_runner: ") + site + " 落库失败：" +
                 r.errorMessage());
    }
}
} // namespace

core::Result<Receipt> ActionRunner::localAlert(const Delivery& delivery) {
    return localAlertViaRegistry(channels_, delivery);
}

core::Result<RetryOutcome> ActionRunner::dispatchOnce(int64_t channelId,
                                                      const Delivery& delivery,
                                                      int runId, int attempt,
                                                      int64_t plannedAt, int64_t nowUnix) {
    RetryOutcome out;
    // HTTP 每渠道并发 ≤2（§4.7）：超并发不记账、0 秒后重试（同步渠道恒不命中）。
    // 不计次：本次尝试没发生，引擎侧不得递增 attempt。
    if (httpInFlight_[channelId] >= 2) {
        out.terminal = false;
        out.nextRetryAt = nowUnix;
        out.retryWithoutCharge = true;
        out.error = "渠道并发已满，稍后重试";
        return core::Result<RetryOutcome>::ok(std::move(out));
    }
    ++httpInFlight_[channelId];

    // 每次尝试先落一行（pending），再投递，再回写终态——崩溃在两者之间时
    // 记录留 pending，重启后 run 行唯一索引保证不重复执行，投递行不会丢。
    DeliveryRecord rec;
    rec.runId = runId;
    rec.channelId = channelId;
    rec.attempt = attempt;
    rec.status = "pending";
    rec.createdAt = nowUnix;
    auto inserted = store_.insertDelivery(rec);
    if (inserted.isFail()) {
        --httpInFlight_[channelId];
        return core::propagate<RetryOutcome>(inserted);
    }
    rec = inserted.value();

    auto delivered = deliverViaRegistry(store_, channels_, channelId, delivery,
                                        rowChannels_, wecomSenderForTest_);
    if (delivered.isFail()) {
        // 渠道配置缺失/未注册 = 配置错误，判永久失败不重试。
        rec.status = "dropped";
        rec.error = delivered.errorMessage();
        logWriteFailure("updateDelivery[deliver-fail]", store_.updateDelivery(rec));
        --httpInFlight_[channelId];
        out.terminal = true;
        out.error = rec.error;
        return core::Result<RetryOutcome>::ok(std::move(out));
    }

    const module::schedule::Receipt& receipt = delivered.value();
    const ReceiptClass cls = classifyReceipt(receipt);
    // 真实 Receipt 无 http/errcode 数字字段（分类已编码进 status 串），投递行留空。
    rec.responseCode = std::nullopt;
    rec.remoteErrcode = std::nullopt;

    switch (cls) {
        case ReceiptClass::kSuccess:
            rec.status = "success";
            rec.nextRetryAt = std::nullopt;
            logWriteFailure("updateDelivery[success]", store_.updateDelivery(rec));
            --httpInFlight_[channelId];
            out.success = true;
            return core::Result<RetryOutcome>::ok(std::move(out));

        case ReceiptClass::kRetryable:
            rec.error = receipt.detail;
            if (attempt >= kMaxDeliveryAttempts) {
                // 达上限：最终失败——降级本地提示一次（§4.9），run 仍 success。
                rec.status = "failed";
                rec.nextRetryAt = std::nullopt;
                logWriteFailure("updateDelivery[failed]", store_.updateDelivery(rec));
                --httpInFlight_[channelId];
                out.terminal = true;
                out.degradedLocally = true;
                out.error = "投递重试达上限：" + receipt.detail;
                return core::Result<RetryOutcome>::ok(std::move(out));
            }
            rec.status = "retry";
            // 真实 Receipt 无结构化建议延迟：按固定阶梯 0s/30s/300s（§4.9）。
            rec.nextRetryAt = plannedAt + retryDelaySec(attempt, 0);
            logWriteFailure("updateDelivery[retry]", store_.updateDelivery(rec));
            --httpInFlight_[channelId];
            out.terminal = false;
            out.nextRetryAt = rec.nextRetryAt;
            out.error = receipt.detail;
            return core::Result<RetryOutcome>::ok(std::move(out));

        case ReceiptClass::kConfigMissing:
            // 配置缺失（app_secrets 无密钥）：终态 dropped、不停用、不重试；降级本地
            // 提示引导补配置（每次触发提示一次，同 §4.9 降级模式）。
            rec.status = "dropped";
            rec.error = receipt.detail.empty() ? "渠道未配置密钥" : receipt.detail;
            rec.nextRetryAt = std::nullopt;
            logWriteFailure("updateDelivery[config-missing]",
                            store_.updateDelivery(rec));
            --httpInFlight_[channelId];
            out.terminal = true;
            out.degradedLocally = true;
            out.error = rec.error;
            LOG_WARN("action_runner: 渠道缺少密钥，本次投递放弃（不停用）channel=" +
                     std::to_string(channelId));
            return core::Result<RetryOutcome>::ok(std::move(out));

        case ReceiptClass::kPermanent:
        default:
            // 永久失败：不重试、停用渠道、本地告警一次（§4.9）。
            rec.status = "dropped";
            rec.error = receipt.detail;
            rec.nextRetryAt = std::nullopt;
            logWriteFailure("updateDelivery[permanent]", store_.updateDelivery(rec));
            --httpInFlight_[channelId];
            out.terminal = true;
            out.channelDisabled = true;
            out.error = receipt.detail;
            return core::Result<RetryOutcome>::ok(std::move(out));
    }
}

core::Result<RetryOutcome> ActionRunner::attemptDelivery(const DeliveryRetry& retry,
                                                         int64_t nowUnix) {
    // 重试不改正文：delivery 是入队时的快照（§4.9）。
    return dispatchOnce(retry.channelId, retry.delivery, retry.runId, retry.attempt,
                        retry.plannedAt, nowUnix);
}

core::Result<RunOutcome> ActionRunner::run(const RunContext& ctx) {
    RunOutcome out;

    if (ctx.actionKind == "run_task") {
        // 静默执行内部任务：只认 key（如 agent:<task_id>）；不投递渠道。
        const ActionText text = parseActionText(ctx.actionJson, ctx.ruleName);
        TaskInvoke invoke;
        invoke.key = text.key;
        invoke.actionJson = ctx.actionJson;
        invoke.runId = ctx.runId;
        invoke.plannedAt = ctx.plannedAt;
        invoke.nowUnix = ctx.nowUnix;
        auto result = tasks_.invoke(invoke);
        if (result.isFail()) {
            out.status = "failed";
            out.error = result.errorMessage();
            return core::Result<RunOutcome>::ok(std::move(out));
        }
        const TaskOutcome& task = result.value();
        out.status = task.status;
        out.summary = task.summary;
        out.error = task.error;
        return core::Result<RunOutcome>::ok(std::move(out));
    }

    if (ctx.actionKind == "alarm") {
        // 闹钟：固定投内置 alarm 渠道，不看 channel_ids（闹钟自带呈现面，用户不必勾渠道）。
        Delivery delivery;
        const ActionText text = parseActionText(ctx.actionJson, ctx.ruleName);
        delivery.title = text.title;
        delivery.body = text.body;
        delivery.level = 3;
        delivery.runId = ctx.runId;
        delivery.dedupeKey = ctx.originKey + ":" + std::to_string(ctx.plannedAt);
        auto report = channels_.deliver(std::vector<std::string>{kChannelAlarm}, delivery);
        if (report.isFail()) {
            out.status = "failed";
            out.error = report.errorMessage();
            return core::Result<RunOutcome>::ok(std::move(out));
        }
        const auto& entries = report.value().entries;
        const bool delivered = !entries.empty() && entries.front().receipt.isOk() &&
            classifyReceipt(entries.front().receipt.value()) == ReceiptClass::kSuccess;
        if (!delivered) {
            out.status = "failed";
            if (entries.empty()) out.error = "闹钟渠道分发报告为空";
            else if (entries.front().receipt.isFail()) out.error = entries.front().receipt.errorMessage();
            else out.error = "闹钟投递失败：" + entries.front().receipt.value().detail;
            return core::Result<RunOutcome>::ok(std::move(out));
        }
        out.status = "success";
        out.summary = "闹钟已触发";
        return core::Result<RunOutcome>::ok(std::move(out));
    }

    if (ctx.actionKind != "remind" && ctx.actionKind != "remind_open" &&
        ctx.actionKind != "webhook_only") {
        return core::Result<RunOutcome>::fail(
            core::ErrorCode::NotImplemented,
            "ActionRunner：未知动作类型 " + ctx.actionKind);
    }

    // remind / remind_open / webhook_only：统一按 channel_ids[] 分发（§4.3 反模式禁令：
    // 不在这里判渠道种类）。remind_open 额外产出 deeplink 载荷，跳转执行归 app 层。
    // 提醒类动作零渠道 = 无处呈现：run 记 failed，不再以「已投递 0 个渠道」记成功
    //（保存侧已红字拦，这里兜存量规则与绕过 UI 的写入）。
    if (ctx.channelIds.empty()) {
        out.status = "failed";
        out.error = "提醒类动作未配置任何通知渠道";
        return core::Result<RunOutcome>::ok(std::move(out));
    }

    const ActionText text = parseActionText(ctx.actionJson, ctx.ruleName);
    Delivery delivery;
    delivery.title = text.title;
    delivery.body = text.body;
    delivery.level = (ctx.actionKind == "remind_open") ? 3 : 2;
    if (ctx.actionKind == "remind_open") delivery.deeplink = text.deeplink;
    delivery.runId = ctx.runId;
    delivery.dedupeKey = ctx.originKey + ":" + std::to_string(ctx.plannedAt);

    for (const int64_t channelId : ctx.channelIds) {
        auto attempt = dispatchOnce(channelId, delivery, ctx.runId, 1, ctx.plannedAt,
                                    ctx.nowUnix);
        if (attempt.isFail()) {
            // 记账失败：run 记 failed（投递侧彻底不可信）。
            out.status = "failed";
            out.error = attempt.errorMessage();
            continue;
        }
        RetryOutcome r = attempt.value();
        if (!r.terminal && r.nextRetryAt.has_value()) {
            DeliveryRetry retry;
            retry.runId = ctx.runId;
            retry.channelId = channelId;
            retry.attempt = 2;
            retry.plannedAt = ctx.plannedAt;
            retry.nextRetryAt = *r.nextRetryAt;
            retry.delivery = delivery;
            out.retries.push_back(std::move(retry));
        }
        if (r.channelDisabled) {
            // 永久失败：停用渠道（§4.9 93000/93001/93004 类）。
            auto ch = store_.getChannel(channelId);
            if (ch.isOk() && ch.value().has_value()) {
                ChannelRecord record = *ch.value();
                record.enabled = false;
                logWriteFailure("updateChannel[disable]", store_.updateChannel(record));
            }
            Delivery alert = delivery;
            alert.title = "调度渠道已停用";
            alert.body = "渠道投递永久失败已停用：" + r.error;
            logWriteFailure("localAlert[channel-disabled]", localAlert(alert));
        }
        if (r.degradedLocally) {
            // 最终失败：降级本地提示恰好一次（§4.9），不每次重试都弹。
            Delivery alert = delivery;
            alert.title = "提醒投递失败";
            alert.body = "「" + delivery.title + "」连续投递失败，请检查渠道配置";
            logWriteFailure("localAlert[degrade]", localAlert(alert));
        }
    }
    // 渠道失败不改 run 的 success（§4.5）：提醒类动作本身已尽力。
    if (out.status != "failed") {
        out.status = "success";
        out.summary = "已投递 " + std::to_string(ctx.channelIds.size()) + " 个渠道";
    }
    return core::Result<RunOutcome>::ok(std::move(out));
}

} // namespace module::schedule
