// Todo 看板模块：Module 接口 + compose 骨架 + 拖拽状态机 + 归档折叠动画状态机 + 数据 reload + 写操作 + 右键菜单分发。
// 看板绘制在 todo_ui_board.{h,cpp}，弹窗状态在 todo_dialogs.h，纯函数在 todo_ui_logic.h。
// 两条通道（BoardActions / DialogHost）构造期绑定一次，回调体读模块当下状态，UI 单元不持有本类
#include <ui_kit/density.h>  // need534：平台布局密度档
#include "core/database.h"
#include "core/logging.h"
#include "core/markdown_notes_source.h"
#include "core/module_interface.h"
#include "core/platform_info.h"
#include "core/router.h"
#include "core/service_locator.h"
#include "core/theme.h"
#include "core/time.h"   // C-17：自动归档计数用本地零点
#include <core/platform/platform.h>   // core::platform::requestUiUpdate（唤醒主循环续帧）
#include "platform/reduced_motion.h"  // C-2：系统减动效 → 卡果冻静止
#include "core/component_theme.h"
#include "core/event_bus.h"
#include <ui_kit/metrics.h>
#include <ui_kit/toast.h>
#include "todo_dialogs.h"
#include "todo_observability.h"
#include "todo_service.h"
#include "todo_tools.h"
#include "todo_ui_board.h"
#include "todo_ui_logic.h"
#include "todo_view_state.h"

#include <eui/app.h>
#include <eui/dsl_layout.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <vector>

namespace module::todo {

namespace {

// H20 归档折叠动画时长（设计 §3）：展开 240ms / 收起 200ms，ease-out cubic。
// 取 float 毫秒：反向点击时按剩余行程等比缩短，避免「半程慢爬」。
constexpr float kArchiveExpandMs = 240.0f;
constexpr float kArchiveCollapseMs = 200.0f;
// 拖卡悬停折叠归档列 300ms 自动展开（设计 §5.3）
constexpr int64_t kArchiveHoverExpandMs = 300;
// 拖离/取消且本次为自动展开 → 200ms 后收回（设计 §5.3；延迟避免手抖回弹）
constexpr int64_t kArchiveAutoCollapseDelayMs = 200;

// C-6：搜索防抖窗口（输入后 ~180ms 再查库；清空/回车立即提交）
constexpr int64_t kSearchDebounceMs = 180;
// bug629：到期唤醒等待的分片上界（ms）——新键入/取消能及时收束，不白等满窗口
constexpr int64_t kSearchDebounceWakeSliceMs = 20;
// C-5：逾期计数低频重算（页头 badge 随时间/跨日刷新；不每帧查库）
constexpr int64_t kOverdueRefreshMs = 30000;

// 壁钟毫秒（steady_clock 单调钟，不受系统时间调整影响）。与 H13 71ce7d4c 同源：
// 进度一律由「起始壁钟 + 已过毫秒」反算，不依赖 EUI onFrame 的 dt 累积
//（headless/探针帧循环下 onFrame 回调可能不推进，dt 口径会冻结）。
int64_t steadyNowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// ease-out cubic：1-(1-t)^3（设计 §3 指定曲线，先快后缓）
float easeOutCubic(float t) {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    const float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

} // namespace

class TodoModule : public ::core::Module {
public:
    ::core::PageId pageId() const override { return ::core::PageId::Todo; }
    std::string displayName() const override { return "Todo 看板"; }
    std::string shortName() const override { return "待办"; }
    std::string iconGlyph() const override { return eui::utf8(0xF058); }  // fa-circle-check

    ~TodoModule() override {
        // 后台重载线程引用 service_（本对象成员）：析构前必须回收，在途结果直接丢弃
        stopAsyncReload();
        // bug629：到期唤醒线程可能在等防抖窗口，析构前必须收口（否则 joinable → terminate）
        stopDebounceThread();
    }

    void onStart() override {
        // 重入幂等：double-onStart = no-op（不重跑 attachTools/reloadAll/视图恢复）
        if (started_) return;
        started_ = true;
        // GitHub Sync 拉取会 DROP 重建整个库：订阅导入成功事件，导入线程同步回调里
        // 只置原子脏标记（不得摸 UI 线程成员），compose 收割 reloadAll。
        // 闸 = 存活守卫：onStop 先关闸再退订，挡住在途 handler。
        dbImportHandlersEnabled_.store(true, std::memory_order_release);
        dbImportedSub_ = ::core::event::bus().subscribe(
            ::core::event::kDbImported, [this](const std::string&) {
                if (dbImportHandlersEnabled_.load(std::memory_order_acquire)) {
                    dbImportedDirty_.store(true, std::memory_order_release);
                }
            });
        // MCP 工具改了待办：工具写路径不发 6 个业务事件（防事件型任务循环），
        // 只发专用事件；这里同样只置原子脏标记，compose 收割后台重读。
        toolChangedSub_ = ::core::event::bus().subscribe(
            ::core::event::kTodoChangedByTool, [this](const std::string&) {
                if (dbImportHandlersEnabled_.load(std::memory_order_acquire)) {
                    toolChangedDirty_.store(true, std::memory_order_release);
                }
            });
        // 池15 归档动画观察缝（测试驱动设施）：onStart 装 / onStop 卸（闸语义）；
        // db 未注册的早退路径也要已装配（缝是模块级设施，不依赖数据）。
        obs::setArchiveAnimProvider([this]() -> obs::ArchiveAnimSnapshot {
            const ColCollapseState& arch = colState(archiveColId(), true);
            return {arch.animating, arch.expanded, arch.t};
        });
        auto* db = ::core::appDatabase();
        if (!db) {
            LOG_WARN("Todo: 数据库尚未注册，跳过数据加载");
            return;
        }
        // 服务复用而非重建（UAF 收口）：off→on 窗口重建会析构 agent run 线程正持有的旧 service；
        // 前提：db 进程级单例、运行期不换
        if (!service_) {
            service_ = std::make_unique<TodoService>(*db);
        }
        attachTools();   // off 后 todoTools_ 已被 detachTools 置空，此处正常重挂
        reloadAll();
        // 恢复列滚动 + 选中任务（须在 reloadAll 之后）
        viewStore_ = std::make_unique<TodoViewStateStore>(::core::appDatabase());
        restoreViewState();
        LOG_INFO("Todo 模块启动（" + std::to_string(columns_.size()) + " 列 / " +
                 std::to_string(tasks_.size()) + " 任务）");
        // C-17：冷启动自动归档的感知补偿（规则本体不动）。
        // 清扫 = core::schema::archiveDoneTasksBeforeToday（启动序列先于本模块跑），
        // 单事务内把命中任务的 archived_at 统一置为清扫时刻。模块可能在清扫后很久
        // 才被开启（>120s）——旧的「模块 onStart ±120s 窗口」会漏报，故按「今天被
        // 自动归档」的形态计数（见 countAutoArchivedToday）。
        announceAutoArchive();
    }

    // H20：切页回来不补播离开时中断的归档折叠动画——直接落目标态（首帧同口径）；
    // 拖拽悬停计时随页面离开作废（残留的 hover 列不再参与 300ms 自动展开）
    void onPageEnter() override {
        // need#169：切页回来不补播任何列被中断的折叠动画——全部直接落目标态（首帧同口径）；
        // 拖拽悬停计时随页面离开作废（残留的 hover 列不再参与 300ms 自动展开）
        for (auto& [colId, st] : colCollapse_) {
            st.animating = false;
            st.t = st.expanded ? 1.0f : 0.0f;
        }
        archiveHoverArmed_ = false;
        drag_ = DragState{};   // 离开时拖拽被物理中断，锚点一并作废
        // 离开时的拖拽会被物理中断（收不到 release）：本次悬停自动展开按拖离收回收尾
        if (archiveAutoExpanded_ && archiveAutoCollapseAtMs_ == 0) {
            archiveAutoCollapseAtMs_ = steadyNowMs() + kArchiveAutoCollapseDelayMs;
        }
    }

    void onStop() override {
        // 重入幂等：未启动的 off = no-op（此路径不该落盘/注销）
        if (!started_) return;
        // 先关原子闸再退订：闸挡在途 handler，退订挡后续 emit。
        dbImportHandlersEnabled_.store(false, std::memory_order_release);
        dbImportedSub_ = {};
        toolChangedSub_ = {};
        // 池405：后台重载线程引用 service_（service_ 不随停模块析构），停模块前先回收
        stopAsyncReload();
        // C-16：停模块复位瞬态（弹层/搜索词/选中卡/看全部），下次开启不沿用。
        // 复位后无条件落盘视图态：把 selectedTaskId=0 写回，防下次 onStart restore 旧选中。
        dialogs_ = ui::DialogSet{};
        searchQuery_.clear();
        appliedSearchQuery_.clear();
        searchMatchIds_.clear();
        searchPendingAtMs_ = 0;
        stopDebounceThread();   // bug629：收口到期唤醒线程（join，防 joinable terminate）
        selectedTaskId_ = 0;
        archiveShowAll_ = false;
        searchAutoExpanded_ = false;
        searchExpandPrev_ = false;
        searchColAutoPrev_.clear();
        overdueRefreshAtMs_ = 0;
        saveViewState();
        // 只注销工具，不 reset service_：agent run 线程可能正执行 todo.* 工具（持 TodoService&），reset = UAF。
        // service_ 交给成员析构（声明序 todoTools_ 在前 → 先析构，引用不悬垂）
        detachTools();
        obs::setArchiveAnimProvider(nullptr);   // 观察缝随停卸载，防悬垂 this
        started_ = false;
        LOG_INFO("Todo 模块停止");
    }

    // 池405：查询体（同步 reloadAll 与后台重载共用）。只读 service（sqlite 单连接递归锁兜底），
    // 不碰任何 UI 成员——后台线程的直接调用点必须只经过这里
    struct ReloadResult {
        std::vector<Column> columns;
        std::vector<Task> tasks;
        bool columnsOk = false;
        bool tasksOk = false;
        std::string error;   // 最近一次失败描述（空 = 全部成功；与原 reloadAll 覆盖口径一致）
        // 逾期计数同批在后台算（UI 线程收割时不再二次查库）；失败保留上次 badge 值
        bool overdueOk = false;
        size_t overdueCount = 0;
        std::string overdueError;
    };

    static ReloadResult queryAll(TodoService& svc) {
        ReloadResult out;
        auto cols = svc.listColumns();
        if (cols.isOk()) {
            out.columns = std::move(cols).value();
            out.columnsOk = true;
        } else {
            out.error = "读取列失败: " + cols.errorMessage();
            LOG_ERROR("Todo: " + out.error);
        }
        auto all = svc.listAllTasks();
        if (all.isOk()) {
            out.tasks = std::move(all).value();
            out.tasksOk = true;
        } else {
            out.error = "读取任务失败: " + all.errorMessage();
            LOG_ERROR("Todo: " + out.error);
        }
        auto overdue = svc.listOverdue();
        if (overdue.isOk()) {
            out.overdueOk = true;
            out.overdueCount = overdue.value().size();
        } else {
            out.overdueError = overdue.errorMessage();
            LOG_ERROR("Todo: 逾期计数查询失败（badge 保留上次值）: " + out.overdueError);
        }
        return out;
    }

    // 装配（UI 线程）：查询失败的域保留旧缓存（原语义），其余剪枝/复位/刷新与旧 reloadAll 逐条一致
    void applyReloadResult(ReloadResult&& data) {
        loadError_.clear();
        if (data.columnsOk) columns_ = std::move(data.columns);
        if (data.tasksOk) tasks_ = std::move(data.tasks);
        if (!data.error.empty()) loadError_ = std::move(data.error);
        // 滚动按列 id 记忆；剪掉已不存在列的记录防膨胀（prune 有删除 → 状态待落盘）
        std::vector<int64_t> liveIds;
        liveIds.reserve(columns_.size());
        for (const auto& c : columns_) liveIds.push_back(c.id);
        if (TodoViewStateStore::pruneScrolls(columnScrolls_, liveIds) > 0) {
            viewDirty_ = true;
        }
        // 折叠状态同样按列 id 记忆（need#169）：剪掉已不存在列的条目防膨胀
        for (auto it = colCollapse_.begin(); it != colCollapse_.end();) {
            if (std::find(liveIds.begin(), liveIds.end(), it->first) == liveIds.end()) {
                it = colCollapse_.erase(it);
            } else {
                ++it;
            }
        }
        // B-7：搜索自动展开记忆同样按列 id 剪枝（删列后不残留）
        for (auto it = searchColAutoPrev_.begin(); it != searchColAutoPrev_.end();) {
            if (std::find(liveIds.begin(), liveIds.end(), it->first) == liveIds.end()) {
                it = searchColAutoPrev_.erase(it);
            } else {
                ++it;
            }
        }
        // 拖拽中任务被外部删除 → 锚点失效，复位防悬垂
        if (drag_.active && ui::findTask(tasks_, drag_.taskId) == nullptr) {
            drag_ = DragState{};
            archiveHoverArmed_ = false;
            // H20：拖拽被外部中断收不到 release，本次悬停自动展开按「取消」收回收尾
            if (archiveAutoExpanded_ && archiveAutoCollapseAtMs_ == 0) {
                archiveAutoCollapseAtMs_ = steadyNowMs() + kArchiveAutoCollapseDelayMs;
            }
        }
        if (data.overdueOk) {
            overdueCount_ = data.overdueCount;
        } else {
            // 读取失败不降级成「0 条」：badge 保留上次值并把失败报出去
            setStatus("逾期任务查询失败", data.overdueError);
        }
        // 刚查过库：低频重算窗口顺延（C-5）
        overdueRefreshAtMs_ = steadyNowMs() + kOverdueRefreshMs;
        // 重载后立即按当前输入重查（输入态防抖在途也一并提交，避免旧结果滞留）
        searchPendingAtMs_ = 0;
        cancelSearchDebounceWake();
        if (!searchQuery_.empty()) refreshSearch();
        // 重载/删卡后列内卡数可能减少：按上次视口高钳制，防旧偏移遗留空白列
        clampColumnScrolls(lastColumnViewportH_);
    }

    void reloadAll() {
        if (!service_) return;
        ++reloadStamp_;   // 同步重载越过后台轮次 → 在途后台结果作废（reap 处判）
        applyReloadResult(queryAll(*service_));
    }

    // C-17：自动归档清扫的落库形态 = 归档列 + archived_at 在「今天」+ 完成时间早于
    // 今天零点或未记完成时间（清扫判据就是 completed_at IS NULL OR < 当日零点，
    // 见 core::schema::archiveDoneTasksBeforeToday）。按形态计数而不是按「模块启动
    // 时刻回看 120s」：清扫跑在进程启动序列里，模块可能更晚才开启（关闭态→设置
    // 里打开），窗口法会漏报。
    int countAutoArchivedToday() const {
        if (tasks_.empty()) return 0;
        const int64_t archId = archiveColId();
        const int64_t midnight = static_cast<int64_t>(
            core::time::localMidnightUnix(core::time::nowUnix()));
        int n = 0;
        for (const auto& task : tasks_) {
            if (task.columnId != archId) continue;
            if (!task.archivedAt.has_value() || task.archivedAt.value() < midnight) continue;
            if (task.completedAt.has_value() && task.completedAt.value() >= midnight) continue;
            ++n;
        }
        return n;
    }

    // C-17：提示一次（沿用页头 toast 通道）。lead = 场景前缀（库导入后…）。高水位去重
    // 防同一批重复刷屏：只有比上次报过的多才再报。
    void announceAutoArchive(const char* lead = "") {
        const int n = countAutoArchivedToday();
        if (n <= 0 || n <= autoArchiveAnnouncedCount_) return;
        autoArchiveAnnouncedCount_ = n;
        toast_.show("自动归档",
                    std::string(lead) + std::to_string(n) +
                        " 条已完成任务已自动归档，可在归档列查看",
                    ui_kit::ToastLevel::Info);
    }

    // 池405：db 导入触发的全量重查搬 worker（UI 线程只收割）。结果槽单生产单消费：
    // worker 写槽 → ready(release)，compose 首步 exchange(acquire) 收割
    void startAsyncReload() {
        if (!service_) return;
        if (reloadThread_.joinable()) reloadThread_.join();
        reloadReady_.store(false, std::memory_order_release);
        reloadInFlight_.store(true, std::memory_order_release);
        asyncReloadStamp_ = reloadStamp_;
        TodoService* svc = service_.get();
        try {
            reloadThread_ = std::thread([this, svc] {
                reloadResult_ = queryAll(*svc);
                reloadReady_.store(true, std::memory_order_release);
                // 事件驱动帧循环不主动重绘：完成即要帧（task_draft_job 同款先例）
                ::core::platform::requestUiUpdate();
            });
        } catch (const std::system_error& e) {
            // 线程创建失败：退回同步重载（宁可卡一帧，不丢刷新）
            reloadInFlight_.store(false, std::memory_order_release);
            LOG_ERROR(std::string("Todo: 后台重载线程创建失败，改同步重载: ") + e.what());
            applyReloadResult(queryAll(*service_));
            if (announceAutoArchiveAfterReload_) {
                announceAutoArchiveAfterReload_ = false;
                announceAutoArchive("库导入后 ");
            }
        }
    }

    // 收割后台结果（compose 每帧首步）：ready → join → 装配 → 下一帧整板刷新（骨架退场）
    void reapAsyncReload() {
        if (!reloadReady_.exchange(false, std::memory_order_acq_rel)) return;
        if (reloadThread_.joinable()) reloadThread_.join();
        reloadInFlight_.store(false, std::memory_order_release);
        if (asyncReloadStamp_ != reloadStamp_) {
            // 后台查询期间用户写操作已同步重载过（更新鲜）：丢弃旧快照，不覆盖
            LOG_INFO("Todo: 后台重载结果已过期（其间有同步重载），丢弃");
            return;
        }
        applyReloadResult(std::move(reloadResult_));
        LOG_INFO("Todo: 后台重载完成，看板数据已刷新");
        // C-17：库导入（远端库替换）会补跑迁移=再做一次归档清扫，这里补一次提示
        if (announceAutoArchiveAfterReload_) {
            announceAutoArchiveAfterReload_ = false;
            announceAutoArchive("库导入后 ");
        }
        ::core::platform::requestUiUpdate();
    }

    // 线程引用 service_（本对象成员）：停模块/析构前必须回收；在途结果直接丢弃
    void stopAsyncReload() {
        if (reloadThread_.joinable()) reloadThread_.join();
        reloadInFlight_.store(false, std::memory_order_release);
        reloadReady_.store(false, std::memory_order_release);
    }

    void refreshSearch() {
        searchMatchIds_.clear();
        // C-6：本函数 = 「查询真正发生」的唯一落点；把当下输入记为已应用查询
        appliedSearchQuery_ = searchQuery_;
        if (!searchQuery_.empty() && service_) {
            auto r = service_->search(searchQuery_);
            if (r.isFail()) {
                setStatus("搜索失败", r.errorMessage());
                // 命中集已清空，仍要收口自动展开状态（查询失败不保留旧命中表的展开）
                syncSearchAutoExpand();
                clampColumnScrolls(lastColumnViewportH_);
                return;
            }
            // 命中表用 unordered_set（filterBySearch O(1) 查）
            for (const auto& t : r.value()) {
                searchMatchIds_.insert(t.id);
            }
        }
        // H20 + B-7：命中集变化后统一同步「列命中 → 自动展开 / 无命中或清空 → 还原」
        syncSearchAutoExpand();
        // 过滤后卡数变少 → 旧偏移可能越过内容底，立即钳制防虚拟窗口越界空白
        clampColumnScrolls(lastColumnViewportH_);
    }

    // C-6：防抖窗口推进（compose 首步）：到点后真正查库。
    void advanceSearchDebounce() {
        if (searchPendingAtMs_ == 0) return;
        if (steadyNowMs() < searchPendingAtMs_) return;
        searchPendingAtMs_ = 0;
        refreshSearch();
    }

    // bug629：键入后主循环可能长时间不出帧——打字不产生指针事件，EUI 的 onFrame
    // 帧泵（todo.archive.anim.driver）只在指针/手势事件帧派发（runtime_lifecycle.h
    // 指针事件循环），空闲期不挂/低频，防抖到期判定被 compose 间隔绑架（实测 ~2s）。
    // 独立等待线程到点 requestUiUpdate 强制出一帧，下一帧 compose 首步
    // advanceSearchDebounce 随即收口，延迟 = 防抖窗口 + 一帧。
    void ensureDebounceThread() {
        if (debounceThread_.joinable()) return;
        debounceStop_ = false;
        debounceThread_ = std::thread([this] { debounceWakeLoop(); });
    }

    void debounceWakeLoop() {
        std::unique_lock<std::mutex> lk(debounceMutex_);
        while (!debounceStop_) {
            if (debounceDeadlineMs_ == 0) {
                debounceCv_.wait(lk);
                continue;
            }
            const int64_t now = steadyNowMs();
            if (now >= debounceDeadlineMs_) {
                debounceDeadlineMs_ = 0;
                lk.unlock();
                ::core::platform::requestUiUpdate();
                lk.lock();
                continue;
            }
            debounceCv_.wait_for(
                lk, std::chrono::milliseconds(std::min<int64_t>(
                         debounceDeadlineMs_ - now, kSearchDebounceWakeSliceMs)));
        }
    }

    void scheduleSearchDebounceWake(int64_t deadlineMs) {
        ensureDebounceThread();
        {
            std::lock_guard<std::mutex> lk(debounceMutex_);
            debounceDeadlineMs_ = deadlineMs;
        }
        debounceCv_.notify_all();
    }

    void cancelSearchDebounceWake() {
        {
            std::lock_guard<std::mutex> lk(debounceMutex_);
            if (debounceDeadlineMs_ == 0) return;
            debounceDeadlineMs_ = 0;
        }
        debounceCv_.notify_all();
    }

    void stopDebounceThread() {
        {
            std::lock_guard<std::mutex> lk(debounceMutex_);
            debounceStop_ = true;
            debounceDeadlineMs_ = 0;
        }
        debounceCv_.notify_all();
        if (debounceThread_.joinable()) debounceThread_.join();
    }

    // C-5：逾期计数低频重算（口径同 core/overdue.h：未完成 + 截止日早于今天 +
    // 仅在 todo/doing 列）。页头 badge 不再只依赖重读/开弹窗，跨日也会在 ≤30s 内更新。
    size_t computeOverdueCount() const {
        size_t n = 0;
        for (const auto& task : tasks_) {
            if (!ui::isOverdue(task)) continue;
            const Column* col = ui::findColumn(columns_, task.columnId);
            if (col != nullptr && (col->kind == "todo" || col->kind == "doing")) ++n;
        }
        return n;
    }

    void maybeRefreshOverdue() {
        const int64_t now = steadyNowMs();
        if (overdueRefreshAtMs_ != 0 && now < overdueRefreshAtMs_) return;
        overdueRefreshAtMs_ = now + kOverdueRefreshMs;
        overdueCount_ = computeOverdueCount();
    }

    void openOverdueDialog() {
        if (!service_) {
            setStatus("服务未就绪（TodoService 未注册）");
            return;
        }
        auto r = service_->listOverdue();
        if (r.isFail()) {
            // 查询失败不当空结果开弹窗（会让人以为数据丢了）：报错 + 不开，弹窗保持上次内容
            LOG_ERROR("Todo: 逾期弹窗查询失败: " + r.errorMessage());
            setStatus("逾期任务加载失败", r.errorMessage());
            return;
        }
        dialogs_.overdue.tasks = std::move(r).value();
        overdueCount_ = dialogs_.overdue.tasks.size();
        overdueRefreshAtMs_ = steadyNowMs() + kOverdueRefreshMs;
        dialogs_.popups.open(ui::Popup::Overdue);
    }

    // 错误态重试：数据库晚注册或读取失败后手动恢复
    void retryLoad() {
        auto* db = ::core::appDatabase();
        if (db == nullptr) {
            setStatus("数据库尚未注册，无法重试");
            return;
        }
        if (!service_) {
            service_ = std::make_unique<TodoService>(*db);
            attachTools();
        }
        reloadAll();
        if (!loadError_.empty()) {
            setStatus("重试仍失败", loadError_);
        }
    }

    // doCreate*/doRename* 返回错误信息（空 = 成功）：失败由弹窗写进内嵌红字 formError
    //（弹窗不关）；成功静默不提示（UAT6：成功类 toast 删除，toast 只留错误/异常通道）。

    // UAT5 方案 A 富创建：attrs 与标题一次 INSERT；标签在建成且非空时补一次整字段
    // update（service 的 NewTaskAttributes 无 tags 入参——不改 service 签名）。
    // 标签补写失败不拦成功路径：任务已建成，弹窗保持开会让用户再点一次「创建」造出
    // 重复任务——改为 toast 警告（任务在、标签丢，用户可见可补）
    std::string doCreateTask(int64_t columnId, const std::string& title,
                             const NewTaskAttributes& attrs,
                             const std::vector<std::string>& tags) {
        if (!service_) return "服务未就绪（TodoService 未注册）";
        if (title.empty()) return "任务标题不能为空";
        auto r = service_->createTask(columnId, title, attrs);
        if (r.isFail()) {
            LOG_ERROR("Todo: createTask 失败: " + r.errorMessage());
            return "新建任务失败：" + r.errorMessage();
        }
        if (!tags.empty()) {
            Task created = r.value();
            created.tags = tags;
            auto u = service_->updateTask(created);
            if (u.isFail()) {
                LOG_ERROR("Todo: 新建任务写标签失败: " + u.errorMessage());
                setStatus("任务已创建，但写入标签失败", u.errorMessage());
            }
        }
        core::event::bus().emit(core::event::kTodoCreated);
        reloadAll();
        return "";
    }

    // 返回是否成功（成功静默；失败自己报错误 toast，调用方无需再提示）
    // E1-a（need297 批次E）：详情「归档」chip = 移入归档列（archived_at 由 doMoveTask
    // 按目标列 kind 置 now，与拖拽归档同一落库路径）；归档列缺失不动作。位置给 0
    //（归档列视图按归档时间排序，position 不参与展示序）
    bool doArchiveTask(int64_t taskId) {
        const int64_t archId = archiveColId();
        if (archId == 0) return false;
        return doMoveTask(taskId, archId, 0);
    }

    bool doMoveTask(int64_t taskId, int64_t toColumnId, int newPosition) {
        if (!service_) return false;
        auto r = service_->moveTask(taskId, toColumnId, newPosition);
        if (r.isFail()) {
            setStatus("移动失败", r.errorMessage());
            return false;
        }
        reloadAll();
        core::event::bus().emit(core::event::kTodoMoved);
        return true;
    }

    void doCompleteTask(int64_t taskId) {
        if (!service_) return;
        auto r = service_->completeTask(taskId);
        if (r.isFail()) {
            setStatus("标记完成失败", r.errorMessage());
            return;
        }
        // 完成后移到已完成列（kind='done'），追加列尾
        core::event::bus().emit(core::event::kTodoCompleted);
        finishCompletionMove(taskId, "done");
    }

    void doUncompleteTask(int64_t taskId) {
        if (!service_) return;
        auto r = service_->uncompleteTask(taskId);
        if (r.isFail()) {
            setStatus("取消完成失败", r.errorMessage());
            return;
        }
        core::event::bus().emit(core::event::kTodoUncompleted);
        // 2026-11-27 老板裁决（B-16）：取消完成回「进行中」，不回「待办」。
        finishCompletionMove(taskId, "doing");
    }

    // 状态迁移 + 列迁移合起来才算一次操作：列迁移失败不得再提示成功；目标列按 kind 定位（标题/下标在重命名重排后不可靠）
    void finishCompletionMove(int64_t taskId, const std::string& kind) {
        const bool toDone = (kind == "done");
        const int64_t targetCol = ui::findColumnByKind(columns_, kind);
        if (targetCol == 0) {
            // 明示而非静默：没有语义列时任务留在原列（异常态，走错误通道）
            setStatus(toDone ? "任务已完成" : "已取消完成",
                      "未找到 kind='" + kind + "' 的列，任务留在原列");
            reloadAll();
            return;
        }
        auto mv = service_->moveTask(
            taskId, targetCol, ui::computeAppendPosition(tasks_, targetCol));
        if (mv.isFail()) {
            LOG_ERROR("Todo: 完成态流转的列迁移失败（kind=" + kind +
                      "）: " + mv.errorMessage());
            setStatus(toDone ? "任务已标记完成" : "已取消完成",
                      (toDone ? "移入已完成列失败：" : "移回进行中列失败：") +
                          mv.errorMessage());
            reloadAll();
            return;
        }
        reloadAll();
    }

    // 快捷列操作（2026-11-27 C-13 落地）：⌘/Ctrl+] / ⌘/[ 移动选中任务到相邻列（跳过归档），
    // ⌘/Ctrl+D 完成/取消完成（取消完成回进行中），⌘/Ctrl+N 新建任务。
    const Task* selectedTask() const {
        if (selectedTaskId_ == 0) return nullptr;
        return ui::findTask(tasks_, selectedTaskId_);
    }

    void moveSelectedToAdjacentColumn(bool right) {
        if (service_ == nullptr) return;
        const Task* t = selectedTask();
        if (t == nullptr) return;
        int idx = -1;
        for (size_t i = 0; i < columns_.size(); ++i) {
            if (columns_[i].id == t->columnId) {
                idx = static_cast<int>(i);
                break;
            }
        }
        if (idx < 0) return;
        int next = idx + (right ? 1 : -1);
        while (next >= 0 && next < static_cast<int>(columns_.size()) &&
               columns_[static_cast<size_t>(next)].kind == "archive") {
            next += right ? 1 : -1;  // 不靠快捷键隐式归档
        }
        if (next < 0 || next >= static_cast<int>(columns_.size())) {
            setStatus("已在该方向最外侧列");
            return;
        }
        const int64_t target = columns_[static_cast<size_t>(next)].id;
        auto r = service_->moveTask(t->id, target,
                                    ui::computeAppendPosition(tasks_, target));
        if (r.isFail()) {
            setStatus("移动失败", r.errorMessage());
            return;
        }
        core::event::bus().emit(core::event::kTodoMoved);
        reloadAll();
    }

    void toggleSelectedComplete() {
        if (service_ == nullptr) return;
        const Task* t = selectedTask();
        if (t == nullptr) return;
        bool done = false;
        for (const auto& c : columns_) {
            if (c.id == t->columnId) {
                done = (c.kind == "done");
                break;
            }
        }
        if (done) {
            doUncompleteTask(t->id);
        } else {
            doCompleteTask(t->id);
        }
    }

    void doDeleteTask(int64_t taskId) {
        if (!service_) return;
        auto r = service_->deleteTask(taskId);
        if (r.isFail()) {
            setStatus("删除失败", r.errorMessage());
            return;
        }
        reloadAll();
        core::event::bus().emit(core::event::kTodoDeleted);
    }

    // 返回是否保存成功（详情弹窗先落表单再执行动作，失败要中止动作并保留弹窗）
    bool doUpdateTask(const Task& task) {
        if (!service_) return false;
        auto r = service_->updateTask(task);
        if (r.isFail()) {
            setStatus("保存失败", r.errorMessage());
            return false;
        }
        reloadAll();
        core::event::bus().emit(core::event::kTodoUpdated);
        return true;
    }

    // MCP 工具集：service 与 tools 生命周期成对（service_ 存在 ⇒ todoTools_ 存在且已注册）；
    // retryLoad 晚建 service 时同样要补注册，故收成两个小口
    void attachTools() {
        if (!service_ || todoTools_) return;
        todoTools_ = std::make_unique<TodoTools>(*service_);
        todoTools_->registerAll();
    }

    void detachTools() {
        if (!todoTools_) return;
        todoTools_->unregisterAll();
        todoTools_.reset();
    }

    void setColScrollOffset(size_t colIndex, float v) {
        if (colIndex >= columns_.size()) return;
        columnScrolls_[columns_[colIndex].id] = v;
        viewDirty_ = true;
        // 事件驱动主循环：滚动只回写状态不会自动出帧，必须主动要一帧重建虚拟窗口
        ::core::platform::requestUiUpdate();
    }

    // 可见卡数 = 搜索过滤后（归档按展开态封顶 20）；滚动上限 = 内容高 − 列视口高
    void clampColumnScrolls(float viewportH) {
        lastColumnViewportH_ = std::max(0.0f, viewportH);
        const bool searching = !appliedSearchQuery_.empty();
        for (size_t ci = 0; ci < columns_.size(); ++ci) {
            const auto& col = columns_[ci];
            auto it = columnScrolls_.find(col.id);
            if (it == columnScrolls_.end()) continue;
            auto colTasks = ui::tasksInColumn(tasks_, col.id);
            colTasks = ui::filterBySearch(colTasks, searchMatchIds_, searching);
            size_t count = colTasks.size();
            if (col.kind == "archive") {
                const ColCollapseState& st = colState(col.id, true);
                const size_t archiveCap = archiveShowAll_ ? count
                                                          : std::min(count, size_t{20});
                count = (st.expanded || st.t >= 0.4f) ? archiveCap : size_t{0};
            }
            // 双列列内容高减半（上一帧 drawBoard 写入的列态；未画过 = 单列）
            const bool twoColumn = ci < boardPlate_.columnTwo.size() &&
                                   boardPlate_.columnTwo[ci];
            const float maxScroll = std::max(
                0.0f, ui::columnContentHeight(count, twoColumn) - lastColumnViewportH_);
            const float clamped = std::clamp(it->second, 0.0f, maxScroll);
            if (clamped != it->second) {
                it->second = clamped;
                viewDirty_ = true;
            }
        }
    }

    // reloadAll 之后调用：恢复列滚动（列已不存在则丢弃）与选中任务（findTask 校验）
    void restoreViewState() {
        if (!viewStore_) return;
        const TodoViewState st = viewStore_->load();
        for (const auto& [colId, offset] : st.columnScrolls) {
            const bool live = std::any_of(columns_.begin(), columns_.end(),
                                          [&](const Column& c) { return c.id == colId; });
            if (live) columnScrolls_[colId] = offset;
        }
        if (st.selectedTaskId != 0 && ui::findTask(tasks_, st.selectedTaskId) != nullptr) {
            selectedTaskId_ = st.selectedTaskId;
            LOG_INFO("Todo: 已恢复上次选中任务 id=" + std::to_string(st.selectedTaskId));
        }
    }

    // 尽力而为：写失败只记日志，不影响看板操作
    void saveViewState() {
        if (!viewStore_) return;
        TodoViewState st;
        st.columnScrolls = columnScrolls_;
        st.selectedTaskId = selectedTaskId_;
        auto r = viewStore_->save(st);
        if (r.isFail()) {
            LOG_WARN("Todo: 视图状态落盘失败（不影响使用）: " + r.errorMessage());
        }
        viewDirty_ = false;
    }

    // B-13 / P2-7：拖到列视口上下边缘时自动滚动该列（长列里拖得到看不见的位置）。
// 指针坐标 = 窗口原始像素，换算与命中同源（windowToCompose）；每帧 10px、
// 边缘带 28px；到顶/到底由 clampColumnScrolls 收口，滚不动时不再请求帧。
void dragEdgeAutoScroll(const core::theme::Tokens& t, float boardTop,
                            float bodyH) {
        if (!drag_.active || !drag_.hasPointer) return;
        if (drag_.hoverColIndex < 0 ||
            static_cast<size_t>(drag_.hoverColIndex) >= columns_.size()) {
            return;
        }
        const float viewportH = std::max(0.0f, bodyH - ui::kColumnHeaderHeight);
        if (viewportH <= 0.0f) return;
        const float pointerY = ::core::windowToCompose(
            static_cast<float>(drag_.pointerY), 0.0f, ::app::contentScale());
        const float viewTop = boardTop + ui::kColumnHeaderHeight;
        const float viewBottom = boardTop + bodyH;
        constexpr float kEdge = 28.0f;
        constexpr float kStep = 10.0f;
        float dy = 0.0f;
        if (pointerY < viewTop + kEdge && pointerY >= boardTop) {
            dy = -kStep;
        } else if (pointerY > viewBottom - kEdge && pointerY <= viewBottom) {
            dy = kStep;
        }
        if (dy == 0.0f) return;
        const int64_t colId =
            columns_[static_cast<size_t>(drag_.hoverColIndex)].id;
        float& off = columnScrolls_[colId];
        const float before = off;
        off = std::max(0.0f, off + dy);
        clampColumnScrolls(viewportH);
        if (std::fabs(off - before) > 0.001f) {
            ::core::platform::requestUiUpdate();  // 事件驱动主循环：边缘停留要持续出帧
        }
    }

    // 指针落点 → 目标列索引（列外/板外 → -1）。换算见 ui::dragDropTarget；命中输入统一走 makeDragHitInput
    ui::DragHitInput makeDragHitInput() const {
        ui::DragHitInput in;
        in.fromColIndex = drag_.fromColIndex;
        in.colCount = static_cast<int>(columns_.size());
        in.pressX = drag_.pressX;
        in.pressY = drag_.pressY;
        in.pressWidth = drag_.pressWidth;
        // 卡宽优先用按下时刻源卡宽（同帧快照，双列/不同列宽下不被后帧覆盖）
        in.cardWidth = drag_.pressCardW > 0.0f ? drag_.pressCardW : boardPlate_.cardW;
        in.pressCardW = drag_.pressCardW;
        in.pressTwoColumn = drag_.pressTwoColumn;
        in.targetTwoColumn = boardPlate_.columnTwo;
        in.columnX = boardPlate_.columnX;
        in.columnWidth = boardPlate_.columnWidth;
        // 源列左缘钉按下时刻：origin 由 pressX − columnX[from] 反推，读当下值会被归档动画位移污染
        if (drag_.hasPressColumnX && drag_.fromColIndex >= 0 &&
            static_cast<size_t>(drag_.fromColIndex) < in.columnX.size()) {
            in.columnX[static_cast<size_t>(drag_.fromColIndex)] = drag_.pressColumnX;
        }
        in.boardHeight = boardPlate_.height;
        // 必须用按下时刻快照（与 pressY 同帧）：读"当下"值会在拖拽途中列被滚动时混帧错位
        in.scrollOffset = drag_.pressScrollOffset;
        in.cardIndex = drag_.cardIndex;
        // 尺度吃框架显式值 ::app::contentScale()（指针坐标是原始值，未被 runtime 除 dpi）；todo 渲染在主窗口故取主窗口值
        const ::core::Router* router = ::core::appRouter();
        in.pageOriginX = router ? router->pageOriginX() : 0.0f;
        in.dpiScale = ::app::contentScale();
        return in;
    }

    int hitDropColumn(double x, double y) const {
        const ui::DragHitInput in = makeDragHitInput();
        // 探针仅作断言：几何实测尺度与框架值不一致时告警一次（不刷屏）；换算本体不吃探针值
        const float probe = ui::dragAnchorScale(in);
        if (!dpiProbeWarned_ && ui::dragScaleMismatch(in.dpiScale, probe)) {
            dpiProbeWarned_ = true;
            LOG_WARN("Todo: 拖拽尺度口径不一致——框架 contentScale=" +
                     std::to_string(in.dpiScale) + "，锚点探针实测=" +
                     std::to_string(probe) + "（换算走框架值）");
        }
        return ui::dragDropTarget(in, x, y);
    }

    // 目标列悬停行（0 = 首卡前 / >= 列卡数 = 列尾追加；越界 -1）。任务数取全量
    int hitDropRow(int targetCol, double x, double y) const {
        if (targetCol < 0 || targetCol >= static_cast<int>(columns_.size())) {
            return -1;
        }
        const ui::DragHitInput in = makeDragHitInput();
        const auto colTasks = ui::tasksInColumn(tasks_, columns_[targetCol].id);
        return ui::dragDropRowIndex(
            in, targetCol, x, y,
            ui::columnScrollOffset(columns_, columnScrolls_,
                                   static_cast<size_t>(targetCol)),
            static_cast<int>(colTasks.size()));
    }

    // 松手收尾：列外 → 取消回原位；跨列 → 有悬停行按行插入否则追加列尾；同列 → 上下重排（computeReorderRow 换算），插回原位 no-op
    void finishDrag(int target) {
        const int64_t taskId = drag_.taskId;
        const int from = drag_.fromColIndex;
        const int hoverRow = drag_.hoverRow;
        drag_ = DragState{};  // 先复位（拖拽中间态结束，无论成败）

        // H20 §5.3：拖拽悬停自动展开的收尾。落在归档列 = 用户明确归档（moveTask 会写
        // archived_at），保持展开并交还手动控制；取消 / 落别列 = 200ms 后自动收回。
        if (archiveAutoExpanded_) {
            const int archCol = archiveColumnIndex();
            if (target >= 0 && target == archCol) {
                archiveAutoExpanded_ = false;
                archiveAutoCollapseAtMs_ = 0;
            } else if (archiveAutoCollapseAtMs_ == 0) {
                archiveAutoCollapseAtMs_ = steadyNowMs() + kArchiveAutoCollapseDelayMs;
            }
        }
        // B-12：搜索态落库前直接取消（渲染顺序 ≠ 全量行号，插入位不可靠）：
        // 不移动数据，给一次明确提示。
        if (!searchQuery_.empty()) {
            setStatus("搜索状态下不支持拖拽排序，请先清空搜索");
            return;
        }
        if (target < 0 || target >= static_cast<int>(columns_.size())) return;
        const auto& dst = columns_[static_cast<size_t>(target)];
        if (target == from) {
            if (hoverRow < 0) return;  // 搜索态同列拖 = 取消（旧语义）
            // 归档列内拖拽排序无效化：显示顺序强制 archived_at DESC，不写 position
            const Column* srcCol =
                static_cast<size_t>(from) < columns_.size()
                    ? &columns_[static_cast<size_t>(from)]
                    : nullptr;
            if (srcCol != nullptr && srcCol->kind == "archive") return;
            // ownIdx 现算（列数据可能被外部改动，须与当下 tasks_ 一致）
            const auto colTasks = ui::tasksInColumn(tasks_, dst.id);
            int ownIdx = -1;
            for (size_t i = 0; i < colTasks.size(); ++i) {
                if (colTasks[i]->id == taskId) {
                    ownIdx = static_cast<int>(i);
                    break;
                }
            }
            if (ownIdx < 0) return;  // 拖拽卡已不在该列（数据变更边缘态）→ 取消
            const auto row = ui::computeReorderRow(ownIdx, hoverRow);
            if (!row.has_value()) return;  // 插回原位：顺序不变，不写库不提示
            const int newPos =
                ui::computeReorderInsertPosition(tasks_, dst.id, taskId, *row);
            doMoveTask(taskId, dst.id, newPos);   // 成功静默；失败由 doMoveTask 报错
            return;
        }
        const int newPos = (hoverRow >= 0)
            ? ui::computeInsertPosition(tasks_, dst.id, hoverRow)
            : ui::computeAppendPosition(tasks_, dst.id);
        // 成功不提示；失败时 doMoveTask 自己的错误 toast 保留
        doMoveTask(taskId, dst.id, newPos);
    }

    // 键盘/菜单共用的上移下移（position 语义见 todo_ui_logic.h）
    // B-1：无选中时第一次方向键先选中首张卡（跳过归档列；搜索态按当前过滤结果）。
    // 空板返回 0 → 调用方保留原引导 toast。
    int64_t firstSelectableTaskId() const {
        const bool searching = !appliedSearchQuery_.empty();
        auto firstIn = [&](bool includeArchive) -> int64_t {
            for (const auto& col : columns_) {
                if (!includeArchive && col.kind == "archive") continue;
                auto list = ui::tasksInColumn(tasks_, col.id);
                list = ui::filterBySearch(list, searchMatchIds_, searching);
                if (!list.empty()) return list.front()->id;
            }
            return 0;
        };
        const int64_t id = firstIn(false);
        return id != 0 ? id : firstIn(true);
    }

    void moveTaskByKeyboard(bool up) {
        // 归档列内禁止 Ctrl+↑/↓ 移动（排序强制 archived_at DESC，位置写入无效）
        const Task* self = ui::findTask(tasks_, selectedTaskId_);
        if (self != nullptr) {
            const Column* taskCol = ui::findColumn(columns_, self->columnId);
            if (taskCol != nullptr && taskCol->kind == "archive") {
                setStatus("归档任务按归档时间排序，不支持手动移动");
                return;
            }
        }
        const auto mv = ui::computeKeyboardMove(tasks_, selectedTaskId_, up);
        if (!mv) {
            // 边界 no-op：操作未执行的告示走错误通道（成功类提示已删，绿色勾会误导）
            setStatus(up ? "已经在最上面了" : "已经在最下面了");
            return;
        }
        doMoveTask(selectedTaskId_, mv->columnId, mv->position);
    }

    // 错误/异常反馈走 toast 双槽（3.5s 超时自动消失）：title=短短语、
    // detail=底层错误详情（可空）。need294 批次C T9：对齐 markdown/memory 的
    // showToast(标题短语, 错误详情) 双槽范式——错误详情不再挤进标题行。
    // UAT6 口径不变：成功类提示全删，toast 仅剩错误/异常/边界引导通道。
    void setStatus(const std::string& title, const std::string& detail = "") {
        toast_.show(title, detail, true);
    }

    void drawToast(eui::Ui& ui, const eui::Screen& screen,
                   const components::theme::ThemeColorTokens& themeTokens) {
        ui_kit::drawToast(ui, screen, "todo.toast", toast_, themeTokens);
    }

    // 消费挂在 Todo 页的跳转负载（consumePendingPayload 取出即清空，逐帧调用不重复）。
    // "action:new_task" → 新建任务弹窗
    void consumeNavPayload() {
        auto* router = ::core::appRouter();
        if (router == nullptr) return;
        const std::string payload = router->consumePendingPayload(pageId());
        if (payload.empty()) return;

        if (payload == "action:new_task") {
            // H20 创建入口唯一：与页头「新建任务」同口径（kind='todo' 定位待办列）
            openNewTaskForTodoColumn();
            LOG_INFO("跨模块负载：打开新建任务弹窗");
            return;
        }
        // B-15：首页逾期卡 → 待办页并直接打开逾期弹窗（C 路负责首页发出该负载）
        if (payload == "overdue" || payload == "action:overdue") {
            openOverdueDialog();
            LOG_INFO("跨模块负载：打开逾期弹窗");
            return;
        }
        LOG_WARN("Todo: 未识别的跳转负载: " + payload);
    }

    // H20 §5.0 创建入口唯一：按 kind='todo' 定位待办列（标题/下标在重命名重排后不可靠）。
    // 缺该语义列 = 数据异常：报错中止，不静默落到首列造成误建
    void openNewTaskForTodoColumn() {
        const int64_t columnId = ui::findColumnByKind(columns_, "todo");
        if (columnId == 0) {
            LOG_ERROR("Todo: 未找到 kind='todo' 的列，新建任务已中止");
            setStatus("未找到待办列，无法新建任务");
            return;
        }
        openNewTaskDialog(columnId);
    }

    void openNewTaskDialog(int64_t columnId) {
        dialogs_.newTask.reset(columnId);   // 打开清（含内嵌红字）
        dialogs_.popups.open(ui::Popup::NewTask);
    }

    // ---- 列折叠动画 / 拖拽与搜索联动状态机（need#169 全列泛化；H20 归档列并入同一映射）----
    // 目标态 expanded 与当前进度 t 分离：点击只改目标并给动画定起点，
    // 每帧由壁钟推进 t（board 侧只读这两个值做宽度插值与内容淡入淡出）。
    struct ColCollapseState {
        bool expanded = true;
        float t = 1.0f;
        bool animating = false;   // 动画在途（compose 每帧推进；在途挂帧泵）
        float from = 1.0f;        // 本次起点进度（反向点击 = 当前 t，不回跳）
        float to = 1.0f;          // 本次终点进度（= 目标态）
        int64_t startMs = 0;      // 起始壁钟（steady_clock ms）
        float durationMs = 0.0f;  // 本次时长（240/200 × 剩余行程比例）
    };

    // 归档列 id（0 = 无归档列）。kind 权威，不按标题判
    int64_t archiveColId() const { return ui::findColumnByKind(columns_, "archive"); }

    // 折叠状态条目（缺省：普通列展开 t=1；归档列折叠 t=0，H20 缺省口径不变）。
    // colId=0（无归档列时的占位键）不与真实列冲突（列 id 恒非 0）。
    ColCollapseState& colState(int64_t colId, bool archive) {
        auto it = colCollapse_.find(colId);
        if (it == colCollapse_.end()) {
            ColCollapseState st;
            if (archive) {
                st.expanded = false;
                st.t = 0.0f;
            }
            it = colCollapse_.emplace(colId, st).first;
        }
        return it->second;
    }

    // 归档列下标（kind='archive'；无归档列 → -1）。kind 权威，不按标题判
    int archiveColumnIndex() const {
        const int64_t id = ui::findColumnByKind(columns_, "archive");
        if (id == 0) return -1;
        for (size_t i = 0; i < columns_.size(); ++i) {
            if (columns_[i].id == id) return static_cast<int>(i);
        }
        return -1;
    }

    // 归档列搜索命中数 = searchMatchIds_ ∩ 归档列任务（自动展开判据；board 侧同源自算「N 命中」）
    size_t archiveHitCount() const {
        return columnHitCount(ui::findColumnByKind(columns_, "archive"));
    }

    // 某列搜索命中数（B-7 普通列自动展开判据，与归档同口径）
    size_t columnHitCount(int64_t colId) const {
        if (appliedSearchQuery_.empty() || searchMatchIds_.empty() || colId == 0) return 0;
        size_t n = 0;
        for (const auto& t : tasks_) {
            if (t.columnId == colId && searchMatchIds_.count(t.id) != 0) ++n;
        }
        return n;
    }

    // 启动一段动画：起点取当前 t（在途反向点击从当前进度回插，不回跳）。
    // 时长 = 设计定值（展开 240 / 收起 200）× 剩余行程比例——全程 0↔1 恰为 240/200ms，
    // 反向只走半程时不出现「短距离慢爬」。全列共用（need#169），时长/曲线不另起灶。
    void beginColAnim(int64_t colId, bool expand) {
        if (colId == 0) return;
        ColCollapseState& st = colState(colId, colId == archiveColId());
        st.expanded = expand;
        st.from = st.t;
        st.to = expand ? 1.0f : 0.0f;
        const float dist = std::fabs(st.to - st.from);
        if (dist <= 0.001f) {  // 已在目标态：直接落位，不播空动画
            st.t = st.to;
            st.animating = false;
            return;
        }
        st.startMs = steadyNowMs();
        st.durationMs = (expand ? kArchiveExpandMs : kArchiveCollapseMs) * dist;
        st.animating = true;
        // 重绘请求双保险：帧泵（todo.archive.anim.driver）管持续出帧，本调用确保
        // 起播当帧即使错过输入事件的 compose 调度也会立刻被主循环捞起。
        // 走 core::platform 而非 app::requestUpdate（后者只编进 app main TU，探针/无头链接不过）。
        ::core::platform::requestUiUpdate();
    }

    // 归档列动画入口（H20 语义；搜索联动/拖拽悬停/Esc 仍只作用于归档列）
    void beginArchiveAnim(bool expand) { beginColAnim(archiveColId(), expand); }

    // 点击折叠竖条任意位置 / 展开态收起按钮 / Esc（无弹窗时）共用。
    // 手动操作优先：清掉自动展开标记与待收回截止，避免自动逻辑稍后回滚用户刚做的选择。
    void onArchiveToggle() {
        archiveAutoExpanded_ = false;
        archiveAutoCollapseAtMs_ = 0;
        archiveHoverArmed_ = false;
        searchAutoExpanded_ = false;
        beginArchiveAnim(!colState(archiveColId(), true).expanded);
    }

    // 普通列列头点击切换（need#169）：直接反转目标态。归档列保持 H20 手动口径
    //（清自动标记防回滚），经 onArchiveToggle 同一入口。
    void onColumnToggle(int64_t colId) {
        if (colId == archiveColId()) {
            onArchiveToggle();
            return;
        }
        // B-7：手动折叠/展开优先——淡出搜索自动展开记忆，清空搜索时不回滚用户本次选择
        searchColAutoPrev_.erase(colId);
        beginColAnim(colId, !colState(colId, false).expanded);
    }

    // 搜索联动（设计 §5.5/§5.7；B-7 推广到普通列）：命中 > 0 的折叠列 → 自动展开并
    // 记住展开前目标态；查询清空或命中归零 → 还原搜索前状态（同样走动画，不瞬跳）。
    // 归档列保持 H20 原口径（独立标记，不受普通列映射影响）。
    // 由 refreshSearch 收口（输入/清空/重新加载/查询失败都会经过）。
    void syncSearchAutoExpand() {
        const bool searching = !appliedSearchQuery_.empty();
        // ---- 归档列（H20 原逻辑不变）----
        const size_t hits = archiveHitCount();
        if (searching && hits > 0) {
            if (!searchAutoExpanded_) {
                searchAutoExpanded_ = true;
                const bool cur = colState(archiveColId(), true).expanded;
                searchExpandPrev_ = cur;
                if (!cur) beginArchiveAnim(true);
            }
        } else if (searchAutoExpanded_) {
            searchAutoExpanded_ = false;
            if (colState(archiveColId(), true).expanded != searchExpandPrev_) {
                beginArchiveAnim(searchExpandPrev_);
            }
        }
        // ---- B-7：普通列（待办 / 进行中 / 已完成 + 自定义列）----
        for (const auto& col : columns_) {
            if (col.kind == "archive") continue;
            auto it = searchColAutoPrev_.find(col.id);
            const bool hasHit = searching && columnHitCount(col.id) > 0;
            if (hasHit) {
                if (it == searchColAutoPrev_.end()) {
                    const bool cur = colState(col.id, false).expanded;
                    searchColAutoPrev_[col.id] = cur;
                    if (!cur) beginColAnim(col.id, true);
                }
            } else if (it != searchColAutoPrev_.end()) {
                const bool prev = it->second;
                searchColAutoPrev_.erase(it);
                if (colState(col.id, false).expanded != prev) {
                    beginColAnim(col.id, prev);
                }
            }
        }
    }

    // 每帧推进（compose 首步调用）：progress = 已过壁钟 / 本次时长，与帧率解耦；
    // 动画/悬停计时/待收回在途时由帧泵（todo.archive.anim.driver）保证持续出帧。
    void advanceColAnims() {
        const int64_t now = steadyNowMs();
        for (auto& [colId, st] : colCollapse_) {
            if (st.animating) {
                const float p = st.durationMs > 0.0f
                    ? std::clamp(static_cast<float>(now - st.startMs) /
                                     st.durationMs,
                                 0.0f, 1.0f)
                    : 1.0f;
                st.t = st.from + (st.to - st.from) * easeOutCubic(p);
                if (p >= 1.0f) {
                    st.t = st.to;
                    st.animating = false;
                }
            } else if (std::fabs(st.t - (st.expanded ? 1.0f : 0.0f)) > 0.0005f) {
                // 首帧/切页回来兜底：动画不在途但进度未落位（离开页面时被打断）→ 直接落目标态
                st.t = st.expanded ? 1.0f : 0.0f;
            }
        }

        // ---- 以下为归档列专属联动（H20 §5.3/§5.5/§5.7），不随泛化作用于普通列 ----
        const ColCollapseState& arch = colState(archiveColId(), true);
        // 拖卡悬停折叠归档列 300ms → 自动展开。只认折叠态且无动画在途；
        // 计时起点取指针首次落在竖条上的那一帧（拖拽中指针可能静止，靠帧泵推进）
        const int archCol = archiveColumnIndex();
        const bool hoverArchive = drag_.active && archCol >= 0 &&
                                  drag_.hoverColIndex == archCol &&
                                  !arch.expanded && !arch.animating;
        if (hoverArchive) {
            if (!archiveHoverArmed_) {
                archiveHoverArmed_ = true;
                archiveHoverStartMs_ = now;
            } else if (now - archiveHoverStartMs_ >= kArchiveHoverExpandMs) {
                archiveHoverArmed_ = false;
                archiveAutoExpanded_ = true;
                beginArchiveAnim(true);
            }
        } else {
            archiveHoverArmed_ = false;
        }

        // 拖离/取消后 200ms 自动收回（期间指针回到归档列由 cardDragged 撤销截止时刻）。
        // 搜索仍命中时保持展开——搜索联动的保留优先级高于拖拽收回。
        if (archiveAutoCollapseAtMs_ != 0 && now >= archiveAutoCollapseAtMs_) {
            archiveAutoCollapseAtMs_ = 0;
            const bool keepForSearch = searchAutoExpanded_;
            archiveAutoExpanded_ = false;
            if (!keepForSearch) beginArchiveAnim(false);
        }
    }

    // 动画/悬停计时/待收回在途 → 挂 1x1 空 onFrame 帧泵（见 compose）
    bool colAnimsNeedFrame() const {
        for (const auto& [colId, st] : colCollapse_) {
            if (st.animating) return true;
        }
        return archiveHoverArmed_ || archiveAutoCollapseAtMs_ != 0;
    }

    void openDetailDialog(const Task& task) {
        selectedTaskId_ = task.id;  // 选中态：详情弹窗关闭后保留，供 Ctrl+↑/↓
        saveViewState();
        dialogs_.detail.reset(task);
        // 归档列卡片详情只读：判据 = 所在列 kind（运行期真相，不靠 archived_at 值）
        const Column* col = ui::findColumn(columns_, task.columnId);
        dialogs_.detail.readOnly = (col != nullptr && col->kind == "archive");
        dialogs_.popups.open(ui::Popup::Detail);
    }

    // H31 关联文档选择器：打开时从 Markdown 提供方拉清单（不缓存跨打开，改名/删除
    // 后重开即新鲜）。提供方缺失 = Markdown 模块未启用 → 状态提示，不弹空窗。
    void openDocPickerForDetail() {
        auto src = ::core::ServiceLocator::requireService<
            ::core::IMarkdownNotesSource>();
        if (src.isFail()) {
            setStatus("关联文档需要 Markdown 模块启用");
            return;
        }
        auto notes = src.value()->listNotes();
        if (notes.isFail()) {
            setStatus("读取笔记列表失败", notes.errorMessage());
            return;
        }
        dialogs_.docPickNotes = std::move(notes.value());
        dialogs_.popups.open(ui::Popup::DocPick);
    }

    // H31 跳转打开关联文档：经 Router 挂 open:<相对路径> 负载到 Markdown 页
    //（与 Home「新建笔记」同一条 action 负载通道的 open: 形态）。
    void openLinkedDoc(const std::string& relPath) {
        if (relPath.empty()) return;
        auto* router = ::core::appRouter();
        if (router == nullptr) return;
        router->navigateTo(::core::PageId::Markdown, "open:" + relPath);
    }

    // 菜单定位走模块布局空间（ui::boardGeom），不用窗口坐标
    void openTaskContextMenu(const Task& task, int columnIndex, int cardIndex, float anchorX) {
        selectedTaskId_ = task.id;
        saveViewState();
        // 双列列里卡片按行落位：ctx 的 cardIndex 只驱动菜单 y（cardTop 行槽位），折成行号
        const bool twoColumn =
            columnIndex >= 0 &&
            static_cast<size_t>(columnIndex) < boardPlate_.columnTwo.size() &&
            boardPlate_.columnTwo[static_cast<size_t>(columnIndex)];
        const int rowIndex = twoColumn ? cardIndex / 2 : cardIndex;
        dialogs_.ctx.openTask(task, columnIndex, rowIndex, anchorX);
        dialogs_.popups.open(ui::Popup::Ctx);
    }

    // Esc 关栈顶弹窗（与绘制 z 序同源）。返回 true = 键已消费；无弹窗返回 false
    bool closeTopmostPopup() {
        if (dialogs_.popups.empty()) return false;
        const ui::Popup top = dialogs_.popups.top();
        if (top == ui::Popup::Detail) {
            // 未存改动守卫：第一次只警告不关（栈保持不动，再按一次才真关）
            dialogs_.detail.requestClose(dialogs_.popups, dialogHost_);
            return true;
        }
        if (top == ui::Popup::NewTask) {
            // B-6 模块级兜底：焦点不在输入框时 Esc 也要走草稿守卫（与 input.onCancel/
            // 遮罩同一 requestClose：有草稿首次只警告，第二次才关）
            dialogs_.newTask.requestClose(dialogs_.popups, dialogHost_);
            return true;
        }
        dialogs_.popups.close(top);
        return true;
    }

    // 菜单项点击分发（路径版）：列右键菜单已随固定四列删除，只余任务菜单
    void onContextSelectPath(const std::vector<int>& path) {
        if (dialogs_.ctx.taskId == 0 || path.empty()) return;
        onContextSelect(path[0]);
    }

    // 任务菜单：0=编辑 1=上移 2=下移 3+i=移到第 i 个其他列 末项=删除
    void onContextSelect(int index) {
        if (dialogs_.ctx.taskId != 0) {
            const Task* self = ui::findTask(tasks_, dialogs_.ctx.taskId);
            if (self == nullptr) return;
            if (index == 0) {
                openDetailDialog(*self);
                return;
            }
            if (index == 1) { moveTaskByKeyboard(true); return; }
            if (index == 2) { moveTaskByKeyboard(false); return; }
            size_t otherColumns = 0;
            for (const auto& c : columns_) {
                if (c.id != self->columnId) ++otherColumns;
            }
            const int deleteIndex = 3 + static_cast<int>(otherColumns);
            if (index == deleteIndex) {
                dialogs_.confirm.openForTask(dialogs_.ctx.taskId, self->title);
                dialogs_.popups.open(ui::Popup::Confirm);
                return;
            }
            int k = index - 3;
            for (const auto& c : columns_) {
                if (c.id == self->columnId) continue;
                if (k == 0) {
                    doMoveTask(dialogs_.ctx.taskId, c.id,
                               ui::computeAppendPosition(tasks_, c.id));
                    return;
                }
                --k;
            }
            return;
        }
    }

    void compose(eui::Ui& page, const eui::Screen& screen) override {
        // 库被 GitHub Sync 导入覆盖 → 列/任务缓存指向旧行。池405：全量重查搬后台
        //（UI 线程只收割），本轮 compose 板出骨架、数据到位下一帧整板刷新。
        reapAsyncReload();
        if (dbImportedDirty_.exchange(false, std::memory_order_acq_rel)) {
            if (reloadInFlight_.load(std::memory_order_acquire)) {
                // 在途查询可能早于本次导入：信号留回脏标记，下一帧再起一轮
                dbImportedDirty_.store(true, std::memory_order_release);
            } else {
                LOG_INFO("Todo: 检测到库导入，后台重载看板数据");
                announceAutoArchiveAfterReload_ = true;   // C-17：导入迁移里的清扫同样要提示
                startAsyncReload();
            }
        }
        if (toolChangedDirty_.exchange(false, std::memory_order_acq_rel)) {
            if (reloadInFlight_.load(std::memory_order_acquire)) {
                toolChangedDirty_.store(true, std::memory_order_release);
            } else {
                startAsyncReload();
            }
        }

        consumeNavPayload();
        // C-6：防抖到点才查库；C-5：逾期 badge 低频重算（均不每帧查库）
        advanceSearchDebounce();
        maybeRefreshOverdue();

        // 列折叠（need#169 全列）：compose 首步按壁钟推进各列进度（含归档拖拽悬停
        // 300ms 计时与拖离后 200ms 自动收回），再装配 boardView 供看板读「目标态 + 当前进度」
        advanceColAnims();

        const auto& t = core::theme::current();
        // need534：页级内边距改走平台密度档（mac 32 不变 / Windows 24 紧凑）。
        const float pad = ui_kit::density::pageInsetV();
        const float contentW = screen.width - pad * 2.0f;   // 宽 = 窗口宽 − 双侧内边距
        const float contentH = screen.height - pad;          // 高 = 窗口高 − 顶内边距（底贴底、无下 padding）
        const float headerH = ui_kit::density::headerH();
        const float bodyH = contentH - headerH - t.sizes.spacingLarge;

        // B-13 / P2-7：拖到列视口上下边缘时自动滚动该列（长列里也能拖到看不见的位置）。
        // 放在钳制之后、绘制之前：本帧滚动值直接参与列内容布局。
        // boardTop = 内容区底 − 板高（compose 的 body 底贴底布局；与 press 锚点反推值同源）
        dragEdgeAutoScroll(t, contentH - bodyH, bodyH);

        // 装配看板前按列钳制滚动偏移：过滤/重载后卡数变少时旧偏移会越过内容底，
        // 虚拟窗口 first 越界 → 整列空白。回写使 scrollView 与实际内容一致
        clampColumnScrolls(bodyH - ui::kColumnHeaderHeight);

        // 页面底色 = 主窗口 clearColor（运行时跟随主题/效果档）——不自铺不透明底，半透/磨砂档才生效

        // 拖拽跟手副本锚点（页面 compose 空间）：换算因子复用 makeDragHitInput，与 hitDropColumn 同源，不另造尺度
        const ui::DragHitInput dragHit = makeDragHitInput();
        const ui::GhostAnchor ghostAnchor = ui::dragGhostAnchor(
            dragHit.pressX, dragHit.pressY, drag_.totalX, drag_.totalY,
            dragHit.pageOriginX, dragHit.dpiScale);

        // 看板绘制入参（容器是成员引用，不每帧拷贝）。H20：archiveExpanded 给目标态
        //（列头/内容阈值），archiveT 给当前动画进度（宽度插值）。archiveT 用构造后赋值，
        // 与 BoardView 新增字段的声明位置解耦（todo_ui_board.h 由并行子任务改）。
        const ColCollapseState& archSt = colState(archiveColId(), true);
        ui::BoardView boardView{
            .columns = columns_,
            .tasks = tasks_,
            .searchMatchIds = searchMatchIds_,
            .searchQuery = searchQuery_,
            .searchActive = !appliedSearchQuery_.empty(),
            .columnScrolls = columnScrolls_,
            .selectedTaskId = selectedTaskId_,
            .dragActive = drag_.active,
            .dragTaskId = drag_.taskId,
            .dragHoverColumn = drag_.hoverColIndex,
            .dragHoverRow = drag_.hoverRow,
            .dragGhostOn = drag_.active && drag_.taskId != 0,
            .dragGhostX = ghostAnchor.x,
            .dragGhostY = ghostAnchor.y,
            .overdueCount = overdueCount_,
            .hasService = service_ != nullptr,
            .loadError = loadError_,
            .act = boardActions_,
            .archiveExpanded = archSt.expanded};
        boardView.archiveT = archSt.t;
        boardView.archiveShowAll = archiveShowAll_;
        boardView.loading = reloadInFlight_.load(std::memory_order_acquire);
        // C-2 / P2-8：减动效每帧查一次（平台调用只走主线程；不按卡逐次查）
        boardView.reducedMotion = ::platform::reduced_motion::systemReducedMotion();
        // need#169：全列折叠进度/目标态按列序装配（归档位同源填充；board 归档路径仍读 archiveT）
        boardView.columnCollapseT.assign(columns_.size(), 1.0f);
        boardView.columnExpanded.assign(columns_.size(), true);
        for (size_t ci = 0; ci < columns_.size(); ++ci) {
            const ColCollapseState& st =
                colState(columns_[ci].id, columns_[ci].kind == "archive");
            boardView.columnCollapseT[ci] = st.t;
            boardView.columnExpanded[ci] = st.expanded;
        }
        page.column("todo.root")
            .size(screen.width, screen.height)
            .padding(pad, 0.0f, pad, pad)  // 上=0 标题顶格（2026-10-25 拍板）——EUI padding 序=(left,top,right,bottom)
            .gap(t.sizes.spacingLarge)
            .content([&] {
                // 板面左缘 = 页面内边距（平台密度档）：菜单锚点/坐标换算的 page 原点
                boardPlate_.originX = pad;
                ui::drawHeader(page, contentW, headerH, bodyH, t, boardView);
                ui::drawBoard(page, contentW, bodyH, t, boardView, boardPlate_);
                // H20 归档折叠帧泵（照 md.tree.anim.driver / H13 的 1x1 空 onFrame 先例）：
                // 真机主循环事件驱动，指针静止时无输入即不 compose；动画/300ms 悬停计时/
                // 200ms 待收回在途挂本元素，runtime 每帧置 animating_ 持续出帧推进，
                // 收敛后不再挂载自动剪除，零常驻功耗。
                if (colAnimsNeedFrame() || searchPendingAtMs_ != 0) {
                    page.stack("todo.archive.anim.driver")
                        .size(1.0f, 1.0f)
                        .onFrame([](float) {})
                        .build();
                }
                // C-5：30s 低频心跳（0 尺寸 onTimer）——跨日/时间流逝后重算页头逾期数，
                // 不常驻高频轮询；回调只置标记 + 要一帧，真正重算在 compose。
                page.stack("todo.overdue.refresh")
                    .size(0.0f, 0.0f)
                    .onTimer(30.0f, [this] {
                        overdueRefreshAtMs_ = 0;
                        ::core::platform::requestUiUpdate();
                    })
                    .build();
            })
            .build();

        // 拖拽跟手副本：顶层 root（压在列之上、低于弹窗），plate 取本帧 drawBoard 刚写入的卡宽
        ui::drawDragGhost(page, t, boardView, boardPlate_);

        ui::drawNewTaskDialog(page, screen, t, dialogs_, dialogHost_);
        ui::drawDetailDialog(page, screen, t, dialogs_, dialogHost_);
        ui::drawOverdueDialog(page, screen, t, dialogs_, dialogHost_);
        ui::drawContextMenu(page, screen, t, dialogs_, dialogHost_, columnScrolls_);
        ui::drawDatePicker(page, screen, t, dialogs_, dialogHost_);
        ui::drawConfirmDeleteDialog(page, screen, t, dialogs_, dialogHost_);
        ui::drawDocPickerDialog(page, screen, t, dialogs_, dialogHost_);
        drawToast(page, screen, core::theme::componentTokensWeChat(t));
    }

    // Ctrl/Cmd+↑↓ 上移/下移选中任务（选中 = 最近点击的卡片）。无聚焦元素消费时经 Router 转发到本页
    bool onKeyEvent(const eui::KeyEvent& event) override {
        if (event.action != eui::KeyAction::Press &&
            event.action != eui::KeyAction::Repeat) {
            return false;
        }
        if (event.key == eui::InputKey::Escape) {
            if (closeTopmostPopup()) return true;
            // 搜索词在而输入框未聚焦：Esc 先清搜索（无需先点搜索框）
            if (!searchQuery_.empty()) {
                searchQuery_.clear();
                searchPendingAtMs_ = 0;
                cancelSearchDebounceWake();
                refreshSearch();
                return true;
            }
            // H20 §5.1：无弹窗时 Esc 收起展开态的归档列（与点收起按钮同走手动切换）
            if (colState(archiveColId(), true).expanded) {
                onArchiveToggle();
                return true;
            }
            return false;
        }
        // C-13（2026-11-27 裁决：按规范实现）：⌘/Ctrl+N 新建任务、
        // ⌘/Ctrl+] / ⌘/[ 移动选中任务到相邻列、⌘/Ctrl+D 完成/取消完成。
        if (event.modifiers.shortcut() && !event.modifiers.shift &&
            !event.modifiers.alt) {
            if (event.key == eui::InputKey::N) {
                openNewTaskForTodoColumn();
                return true;
            }
            if (event.key == eui::InputKey::D ||
                event.key == eui::InputKey::LeftBracket ||
                event.key == eui::InputKey::RightBracket) {
                if (selectedTask() == nullptr) {
                    const int64_t first = firstSelectableTaskId();
                    if (first == 0) return false;
                    selectedTaskId_ = first;
                    saveViewState();
                    ::core::platform::requestUiUpdate();
                }
                if (event.key == eui::InputKey::D) {
                    toggleSelectedComplete();
                } else {
                    moveSelectedToAdjacentColumn(
                        event.key == eui::InputKey::RightBracket);
                }
                return true;
            }
        }
        if (event.key != eui::InputKey::Up && event.key != eui::InputKey::Down) {
            return false;
        }
        if (!event.modifiers.shortcut()) return false;
        if (service_ == nullptr) return false;
        if (selectedTaskId_ == 0 || ui::findTask(tasks_, selectedTaskId_) == nullptr) {
            // B-1：无选中时首次按键 = 选中首张卡并同帧移动（旧行为只选中不移，
            // 用户误判功能坏）。空板仍走引导提示。
            const int64_t first = firstSelectableTaskId();
            if (first != 0) {
                selectedTaskId_ = first;
                saveViewState();
                moveTaskByKeyboard(event.key == eui::InputKey::Up);
                return true;
            }
            setStatus("先点击卡片选中任务，再用 " +
                      ::core::platform_info::shortcutModifierLabel() + "+↑/↓ 移动");
            return false;
        }
        moveTaskByKeyboard(event.key == eui::InputKey::Up);
        return true;
    }

private:
    // 拖拽状态机：onPress 记锚点 → onDrag 更新悬停列 → onRelease 按落点落库；
    // pressX/pressY/pressScrollOffset 同帧快照，拖动途中不重算，绘制单元只读快照值
    struct DragState {
        bool active = false;       // 超过 dragThreshold 才置位
        int64_t taskId = 0;        // 稳定任务 id（不用会过期的列/卡索引做落库依据）
        int fromColIndex = -1;
        int cardIndex = -1;
        float pressX = 0.0f;       // 按下时卡片 bounds（指针像素空间）
        float pressY = 0.0f;
        float pressWidth = 0.0f;
        // 双列槽位还原：按下时刻源卡 compose 宽 + 源列是否双列（同帧快照）
        float pressCardW = 0.0f;
        bool pressTwoColumn = false;
        // 与 pressX/pressY 同帧的源列滚动快照；dragDropTarget 靠它还原板面顶边
        float pressScrollOffset = 0.0f;
        // 按下时刻源列左缘（板面空间）：归档展开动画会移动列，命中换算钉住按下时原点
        float pressColumnX = 0.0f;
        bool hasPressColumnX = false;
        int hoverColIndex = -1;    // 拖动中指针所在列（-1 = 列外，松手取消）
        // B-13：指针最近位置（指针空间原始像素）——边缘自动滚动的换算输入
        double pointerX = 0.0;
        double pointerY = 0.0;
        bool hasPointer = false;
        // 目标列行（-1 = 不预览；仅搜索态不置位）。驱动占位条 + 落库插入位
        int hoverRow = -1;
        // 按下点起的指针累计位移（DragEvent::totalX/Y）：只喂副本锚点，不参与命中换算；复位 DragState{} 即归零
        double totalX = 0.0;
        double totalY = 0.0;
    };

    // 通道绑定（构造期绑定一次）：回调体读模块当下状态；UI 单元只拿通道与只读数据，不持有本类

    ui::BoardActions boardActions_{
        .searchChanged = [this](const std::string& value) {
            // C-6：输入只更新文本并起防抖窗口，不每键同步查库；清空立即提交
            searchQuery_ = value;
            searchPendingAtMs_ = 0;
            cancelSearchDebounceWake();
            if (value.empty()) {
                refreshSearch();
                return;
            }
            searchPendingAtMs_ = steadyNowMs() + kSearchDebounceMs;
            // 先要一帧渲染新输入；再调度到期唤醒，防抖窗口内主循环不出帧也能到点收口
            ::core::platform::requestUiUpdate();
            scheduleSearchDebounceWake(searchPendingAtMs_);
        },
        .searchCancelled = [this] {
            // 清除（Esc / 搜索框「×」）：立即提交空查询
            searchPendingAtMs_ = 0;
            cancelSearchDebounceWake();
            if (!searchQuery_.empty()) {
                searchQuery_.clear();
                refreshSearch();
            }
        },
        .searchSubmitted = [this] {
            // 回车：跳过防抖立即查库（无待提交时 no-op，保持既有 Enter 无副作用口径）
            if (searchPendingAtMs_ == 0) return;
            searchPendingAtMs_ = 0;
            cancelSearchDebounceWake();
            refreshSearch();
        },
        .overdueClicked = [this] {
            if (overdueCount_ > 0) openOverdueDialog();
        },
        .addTaskClicked = [this] {
            // H20 创建入口唯一：页头「新建任务」按 kind='todo' 定位待办列
            openNewTaskForTodoColumn();
        },
        .retryClicked = [this] { retryLoad(); },
        // 固定四列：列右键菜单/列改名/加列/加任务入口已全部删除
        .columnScrollChanged = [this](size_t colIndex, float value) {
            setColScrollOffset(colIndex, value);
        },
        .cardClicked = [this](const Task& task) { openDetailDialog(task); },
        .cardMenu = [this](const Task& task, int columnIndex, int cardIndex, float anchorX) {
            openTaskContextMenu(task, columnIndex, cardIndex, anchorX);
        },
        .cardPressed = [this](const Task& task, int colIndex, int cardIndex,
                              const eui::Rect& bounds) {
            // 记录拖拽锚点（bounds 为指针像素空间，含列内滚动）
            drag_ = DragState{};
            drag_.taskId = task.id;
            drag_.fromColIndex = colIndex;
            drag_.cardIndex = cardIndex;
            drag_.pressX = bounds.x;
            drag_.pressY = bounds.y;
            drag_.pressWidth = bounds.width;
            // bounds.y 含「按下这一帧」的列滚动；在此快照与 pressY 同帧（onDrag 再读新值会混帧 → 命中框上下偏）
            drag_.pressScrollOffset =
                ui::columnScrollOffset(columns_, columnScrolls_,
                                       static_cast<size_t>(colIndex));
            if (colIndex >= 0 &&
                static_cast<size_t>(colIndex) < boardPlate_.columnX.size()) {
                drag_.pressColumnX =
                    boardPlate_.columnX[static_cast<size_t>(colIndex)];
                drag_.hasPressColumnX = true;
            }
            if (colIndex >= 0 &&
                static_cast<size_t>(colIndex) < boardPlate_.columnTwo.size()) {
                drag_.pressTwoColumn =
                    boardPlate_.columnTwo[static_cast<size_t>(colIndex)];
                drag_.pressCardW =
                    boardPlate_.columnCardW[static_cast<size_t>(colIndex)];
            }
        },
        .cardDragged = [this](double x, double y, double totalX, double totalY) {
            // 超过 dragThreshold 才派发 → 到这里即视为拖拽激活
            if (drag_.taskId == 0) return;
            drag_.active = true;
            // 只快照原始位移，换算在 compose（与命中同源）
            drag_.totalX = totalX;
            drag_.totalY = totalY;
            drag_.pointerX = x;
            drag_.pointerY = y;
            drag_.hasPointer = true;
            const int target = hitDropColumn(x, y);
            drag_.hoverColIndex = target;
            // 跨列与同列都置位（同列 = 上下重排）；搜索态不置位（渲染行 ≠ 全量行号，跨列回落追加、同列回落取消）
            drag_.hoverRow = (target >= 0 && searchQuery_.empty())
                ? hitDropRow(target, x, y)
                : -1;
            // H20 §5.3：悬停计时本身由 compose 逐帧推进（指针可静止，靠帧泵）；
            // 这里只维护「本次自动展开后拖离」的 200ms 收回截止：回到归档列撤销，
            // 离开归档列开始计时（drop 落定后由 finishDrag 再判一次）
            if (archiveAutoExpanded_) {
                const int archCol = archiveColumnIndex();
                if (target == archCol) {
                    archiveAutoCollapseAtMs_ = 0;
                } else if (archiveAutoCollapseAtMs_ == 0) {
                    archiveAutoCollapseAtMs_ =
                        steadyNowMs() + kArchiveAutoCollapseDelayMs;
                }
            }
        },
        .cardReleased = [this](double x, double y, bool released) {
            if (!drag_.active) {
                drag_ = DragState{};  // 普通点击：只清锚点（onClick 已处理）
                return;
            }
            // 落位淡入不设标志：列容器 opacity 直接门控 drag_.active，归 false 那帧起 0.6→1.0 淡回
            const int target = released ? hitDropColumn(x, y) : -1;
            finishDrag(target);
        },
        .archiveToggle = [this] { onArchiveToggle(); },
        .archiveSeeAll = [this] {
            // B-9：本次会话解除归档 20 张上限（onStop 复位）
            if (archiveShowAll_) return;
            archiveShowAll_ = true;
            clampColumnScrolls(lastColumnViewportH_);
            ::core::platform::requestUiUpdate();
        },
        .columnToggle = [this](size_t colIndex) {
            if (colIndex < columns_.size()) onColumnToggle(columns_[colIndex].id);
        },
    };

    ui::DialogHost dialogHost_{
        .columns = &columns_,
        .tasks = &tasks_,
        .createTask = [this](int64_t columnId, const std::string& title,
                             const NewTaskAttributes& attrs,
                             const std::vector<std::string>& tags) {
            return doCreateTask(columnId, title, attrs, tags);
        },
        .deleteTask = [this](int64_t taskId) { doDeleteTask(taskId); },
        .updateTask = [this](const Task& task) { return doUpdateTask(task); },
        .moveTask = [this](int64_t taskId, int64_t toColumnId, int newPosition) {
            doMoveTask(taskId, toColumnId, newPosition);
        },
        .completeTask = [this](int64_t taskId) { doCompleteTask(taskId); },
        .uncompleteTask = [this](int64_t taskId) { doUncompleteTask(taskId); },
        .archiveTask = [this](int64_t taskId) { doArchiveTask(taskId); },
        .openDocPicker = [this] { openDocPickerForDetail(); },
        .openLinkedDoc = [this](const std::string& relPath) {
            openLinkedDoc(relPath);
        },
        .docExists = [](const std::string& relPath) {
            auto src = ::core::ServiceLocator::requireService<
                ::core::IMarkdownNotesSource>();
            return src.isOk() && src.value()->noteExists(relPath);
        },
        // 提供方可用性与存在性分开：Markdown 模块被禁用时详情灰态提示
        // 「模块未启用」而非误导性的「文档不存在」（与选择器入口状态提示同口径）
        .notesSourceAvailable = [] {
            auto src = ::core::ServiceLocator::requireService<
                ::core::IMarkdownNotesSource>();
            return src.isOk();
        },
        .openDetail = [this](const Task& task) { openDetailDialog(task); },
        .contextSelectPath = [this](const std::vector<int>& path) {
            onContextSelectPath(path);
        },
        .warn = [this](const std::string& msg) { setStatus(msg); },
    };

    std::unique_ptr<TodoService> service_;
    // 工具集（引用 service_；声明在前 = 先于 service_ 析构，引用不悬垂）
    std::unique_ptr<TodoTools> todoTools_;
    // GitHub Sync 导入成功 → 置脏，compose 收割 reloadAll（导入线程只碰原子，不碰 UI 成员）。
    // 闸 = 存活守卫，onStop 先关闸再退订（token 析构即退订）。
    std::atomic<bool> dbImportedDirty_{false};
    std::atomic<bool> dbImportHandlersEnabled_{false};
    ::core::event::EventBus::Subscription dbImportedSub_;
    // MCP 工具改待办 → 置脏，compose 收割后台重读（与库导入同一条重载链）。
    std::atomic<bool> toolChangedDirty_{false};
    ::core::event::EventBus::Subscription toolChangedSub_;
    // 池405：db 导入后台重载线程。worker 只读 service 并写 reloadResult_，不碰 UI 成员；
    // ready(release) → compose 首步 exchange(acquire) 收割。onStop/析构 join。
    std::thread reloadThread_;
    std::atomic<bool> reloadInFlight_{false};
    std::atomic<bool> reloadReady_{false};
    ReloadResult reloadResult_;
    // bug629：搜索防抖到期唤醒线程（不依赖 compose 帧泵；onStop/析构 join）。
    // 只在防抖在途时持有截止壁钟；等待分片化，取消/停止能及时收束。
    std::thread debounceThread_;
    std::mutex debounceMutex_;
    std::condition_variable debounceCv_;
    int64_t debounceDeadlineMs_ = 0;   // 0 = 无待唤醒
    bool debounceStop_ = false;
    // 轮次戳（仅 UI 线程读写）：同步 reloadAll 递增，reap 时若与起点的戳不同 → 丢弃后台旧快照
    uint64_t reloadStamp_ = 0;
    uint64_t asyncReloadStamp_ = 0;
    bool started_ = false;
    std::vector<Column> columns_;
    std::vector<Task> tasks_;
    // 列内滚动偏移按列 id 记忆 + 跨会话持久化（viewDirty_ = 有未落盘变更，onStop 收口）
    std::map<int64_t, float> columnScrolls_;
    float lastColumnViewportH_ = 0.0f;  // 上次 compose 的列视口高（非 compose 期间钳制用）
    std::unique_ptr<TodoViewStateStore> viewStore_;
    bool viewDirty_ = false;

    DragState drag_;

    // 板面几何快照（每帧刷新，拖拽命中换算用）
    ui::BoardPlate boardPlate_;

    // dpi 探针告警只出一次（hitDropColumn 是 const 且每帧调用，故 mutable）
    mutable bool dpiProbeWarned_ = false;

    ui::DialogSet dialogs_;

    // 选中态（最近点击的卡片，详情弹窗关闭后保留）
    int64_t selectedTaskId_ = 0;

    ui_kit::ToastState toast_;

    // C-17：自动归档提示高水位（已报过的条数；只报新增，0 = 未报过）
    int autoArchiveAnnouncedCount_ = 0;
    // C-17：本次后台重载由库导入触发 → 重载落地后补一次归档提示
    bool announceAutoArchiveAfterReload_ = false;

    std::string searchQuery_;
    // C-6：结果已实际应用的那份查询（防抖窗口内 searchQuery_ 领先于它；
    // board 过滤看 appliedSearchQuery_ 是否为空 = v.searchActive）
    std::string appliedSearchQuery_;
    // 防抖截止壁钟 ms（0 = 无待提交）；到点由 compose 首步 advanceSearchDebounce 查库
    int64_t searchPendingAtMs_ = 0;
    std::unordered_set<int64_t> searchMatchIds_;

    size_t overdueCount_ = 0;
    // C-5：下次逾期计数重算壁钟（0 = 下一帧重算；30s 心跳 onTimer 置 0 后要帧）
    int64_t overdueRefreshAtMs_ = 0;

    // B-9：本次会话归档「看全部」（onStop 复位 → 下次开启回到 20 张）
    bool archiveShowAll_ = false;

    // 数据加载错误（空 = 正常；与空态区分）
    std::string loadError_;

    // ---- 列折叠动画 / 联动状态机（need#169 全列泛化；H20 归档列并入同一映射）----
    // expanded = 目标态（唯一语义口径），t = 当前进度 0..1（壁钟推进）；
    // BoardView.archiveExpanded/archiveT 传归档位，columnCollapseT/columnExpanded 按列序传全体。
    // 列 id → 折叠状态（按列 id 记忆，重排/删列不串列；缺省口径见 colState）
    std::map<int64_t, ColCollapseState> colCollapse_;
    // 拖拽悬停 300ms 自动展开（只对折叠态；指针离开竖条重新计时）
    bool archiveHoverArmed_ = false;
    int64_t archiveHoverStartMs_ = 0;
    bool archiveAutoExpanded_ = false;     // 本次展开由拖拽悬停触发 → 拖离/取消后自动收回
    int64_t archiveAutoCollapseAtMs_ = 0;  // 待收回截止壁钟（0 = 无）
    // 搜索联动：归档命中 > 0 自动展开，记住展开前目标态；清空搜索/命中归零还原
    bool searchAutoExpanded_ = false;
    bool searchExpandPrev_ = false;
    // B-7：普通列搜索自动展开前的目标态（colId → 展开前 expanded）；清空/无命中还原
    std::map<int64_t, bool> searchColAutoPrev_;
};

} // namespace module::todo

extern "C" ::core::Module* create_todo_module() {
    return new module::todo::TodoModule();
}
