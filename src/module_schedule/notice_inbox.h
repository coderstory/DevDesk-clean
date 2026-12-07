// 主动找我（need382 B 档）：统一通知收件箱（聚合视图）。
// 与 #384（TodoDueWatcher，A 档）边界：那边负责「到期弹 toast」的投递闭环；本层只做
// 聚合视图（汇入内存列表供回看），不投递第二遍——不打渠道、不碰 ChannelRegistry。
// 事件源只读既有表（不新增事件总线/线程）：todo_tasks 到期（同 core::overdue 口径，
// dedupeKey 与 TodoDueWatcher 同形状）+ schedule_run 的 remind 类运行。
// 并发：只在主线程（引擎 1Hz 泵 tick）读写，无锁。
#pragma once

#include "core/sqlite_db.h"
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace module::schedule {

// dedupeKey 是唯一身份（重复汇入只留一条）。
struct NoticeItem {
    std::string sourceKey;  // todo / schedule
    std::string title;
    std::string body;
    int64_t dueAt = 0;      // 事件时刻（Unix 秒），列表按其倒序
    std::string dedupeKey;
    bool read = false;
};

// 内存收件箱（进程级，不落库；重启清零——落库要新表+迁移，超出本期最小闭环）。
class NoticeInbox {
public:
    static constexpr std::size_t kMaxItems = 50;
    bool push(NoticeItem item);  // dedupeKey 已存在 → false 且不入表
    const std::vector<NoticeItem>& items() const { return items_; }  // dueAt 倒序
    int unreadCount() const;
    bool markRead(const std::string& dedupeKey);
    int markAllRead();  // 返回本次转已读条数
    // 清空列表；已清空的 dedupeKey 记入屏蔽集——待办到期源每轮全量重扫，
    // 不记会让清掉的条目 60s 内原样回来
    int clearAll();
    void resetForTest();
private:
    std::vector<NoticeItem> items_;
    std::set<std::string> dismissed_;
};

NoticeInbox& appNoticeInbox();  // 进程级单例；模块开关不清空

// 1Hz 泵驱动的填充器：按 kScanIntervalSec 节流扫表，只汇入不投递。
class NoticeInboxWatcher {
public:
    NoticeInboxWatcher(core::data::SqliteDb& db, NoticeInbox& inbox);
    void tick(int64_t nowUnix);
    void resetForTest();
    static constexpr int kScanIntervalSec = 60;
    static constexpr int kMaxPerSourcePerScan = 20;         // 单源单轮上限
    static constexpr int64_t kFirstScanLookbackSec = 3600;  // 首轮回看窗口
private:
    void scan(int64_t nowUnix, int64_t prevScanAt);
    core::data::SqliteDb& db_;
    NoticeInbox& inbox_;
    int64_t lastScanAt_ = 0;
};

inline const char* noticeSourceLabel(const std::string& key) {
    return key == "todo" ? "待办" : "定时";
}

}  // namespace module::schedule
