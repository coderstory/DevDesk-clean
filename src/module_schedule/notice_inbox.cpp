#include "module_schedule/notice_inbox.h"
#include "core/logging.h"
#include "core/overdue.h"
#include <algorithm>
#include <iterator>  // std::next（直接使用即显式 include，std include 守卫）
#include <utility>

namespace module::schedule {

bool NoticeInbox::push(NoticeItem item) {
    if (dismissed_.count(item.dedupeKey) != 0) return false;
    for (const auto& n : items_) if (n.dedupeKey == item.dedupeKey) return false;
    items_.push_back(std::move(item));
    std::stable_sort(items_.begin(), items_.end(), [](const NoticeItem& a, const NoticeItem& b) {
        return a.dueAt != b.dueAt ? a.dueAt > b.dueAt : a.dedupeKey > b.dedupeKey;
    });
    if (items_.size() <= kMaxItems) return true;
    // 超容量先丢最旧已读项，全未读才丢最旧一条（不静默膨胀）
    auto oldestRead = std::find_if(items_.rbegin(), items_.rend(),
                                   [](const NoticeItem& n) { return n.read; });
    if (oldestRead != items_.rend()) items_.erase(std::next(oldestRead).base());
    else items_.pop_back();
    return true;
}

int NoticeInbox::unreadCount() const {
    return static_cast<int>(std::count_if(items_.begin(), items_.end(),
                                          [](const NoticeItem& n) { return !n.read; }));
}

bool NoticeInbox::markRead(const std::string& key) {
    for (auto& n : items_) if (n.dedupeKey == key) { n.read = true; return true; }
    return false;
}

int NoticeInbox::markAllRead() {
    int c = 0;
    for (auto& n : items_) if (!n.read) { n.read = true; ++c; }
    return c;
}

int NoticeInbox::clearAll() {
    const int c = static_cast<int>(items_.size());
    for (auto& n : items_) dismissed_.insert(std::move(n.dedupeKey));
    items_.clear();
    return c;
}

void NoticeInbox::resetForTest() { items_.clear(); dismissed_.clear(); }
NoticeInbox& appNoticeInbox() { static NoticeInbox instance; return instance; }

NoticeInboxWatcher::NoticeInboxWatcher(core::data::SqliteDb& db, NoticeInbox& inbox)
    : db_(db), inbox_(inbox) {}
void NoticeInboxWatcher::resetForTest() { lastScanAt_ = 0; }

void NoticeInboxWatcher::tick(int64_t nowUnix) {
    if (lastScanAt_ != 0 && nowUnix < lastScanAt_) lastScanAt_ = nowUnix;  // 回拨重开窗口
    if (lastScanAt_ != 0 && nowUnix - lastScanAt_ < kScanIntervalSec) return;
    const int64_t prev = lastScanAt_;
    lastScanAt_ = nowUnix;
    scan(nowUnix, prev);
}

void NoticeInboxWatcher::scan(int64_t nowUnix, int64_t prevScanAt) {
    // 源 1：待办到期（同 core::overdue 口径与 dedupeKey 形状，与 TodoDueWatcher 对齐）
    auto todoPrep = db_.prepare(
        std::string("SELECT id, title, due_at FROM todo_tasks WHERE ") +
        core::overdue::kDueNowWhereSql + " ORDER BY due_at DESC, id DESC LIMIT " +
        std::to_string(kMaxPerSourcePerScan));
    if (todoPrep.isFail() || todoPrep.value().bind(1, nowUnix).isFail()) {
        LOG_WARN("notice.inbox: 待办查询失败");
    } else if (auto rows = todoPrep.value().fetchAll(); rows.isOk()) {
        for (const auto& row : rows.value()) {
            const int64_t id = row.getInt64("id").valueOr(0);
            const int64_t dueAt = row.getInt64("due_at").valueOr(0);
            if (id <= 0 || dueAt <= 0) continue;
            std::string title = row.getString("title").valueOr("");
            if (title.empty()) title = "未命名任务";
            NoticeItem item;
            item.sourceKey = "todo";
            item.title = "待办已到期";
            item.body = "「" + title + "」已到期";
            item.dueAt = dueAt;
            item.dedupeKey = "todo:due:" + std::to_string(id) + ":" + std::to_string(dueAt);
            inbox_.push(std::move(item));
        }
    }
    // 源 2：定时提醒运行（只看 remind 类动作）。窗 = 上次扫描以来，首轮回看一小时。
    const int64_t since = prevScanAt != 0 ? prevScanAt : nowUnix - kFirstScanLookbackSec;
    auto runPrep = db_.prepare(
        "SELECT r.id AS run_id, r.status AS status, r.planned_at AS planned_at,"
        " r.error AS error, s.name AS rule_name FROM schedule_run r"
        " JOIN schedule_rule s ON s.id = r.rule_id"
        " WHERE r.rule_id IS NOT NULL AND r.planned_at >= ?"
        " AND r.status IN ('success','failed','missed')"
        " AND s.action_kind IN ('remind','remind_open')"
        " ORDER BY r.planned_at DESC, r.id DESC LIMIT " +
        std::to_string(kMaxPerSourcePerScan));
    if (runPrep.isFail() || runPrep.value().bind(1, since).isFail()) {
        LOG_WARN("notice.inbox: 提醒查询失败");
        return;
    }
    auto rows = runPrep.value().fetchAll();
    if (rows.isFail()) return;
    for (const auto& row : rows.value()) {
        const int64_t runId = row.getInt64("run_id").valueOr(0);
        if (runId <= 0) continue;
        const std::string status = row.getString("status").valueOr("");
        std::string name = row.getString("rule_name").valueOr("");
        if (name.empty()) name = "提醒";
        const std::string err = row.getString("error").valueOr("");
        // read：成功提醒已送达无需处理（预置已读）；失败/错过要用户看。
        NoticeItem item;
        item.sourceKey = "schedule";
        item.dueAt = row.getInt64("planned_at").valueOr(0);
        item.dedupeKey = "schedule:run:" + std::to_string(runId);
        if (status == "success") {
            item.title = "提醒已触发";
            item.body = "「" + name + "」提醒已送达";
            item.read = true;
        } else {
            item.title = status == "missed" ? "提醒已错过" : "提醒投递失败";
            item.body = "「" + name + "」" + (status == "missed"
                                                 ? "原定提醒时刻已错过"
                                                 : (err.empty() ? "投递失败" : err));
        }
        inbox_.push(std::move(item));
    }
}

}  // namespace module::schedule
