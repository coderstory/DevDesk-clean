// 池台账页面：状态机 + 项目栏 + 三视图列表/筛选/检索 + 详情五分区/子详情 +
// 项目切换弹层（方案卡 §6/§7；新增表单/文档线索列表页签归 B3）。
#pragma once

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <eui/dsl.h>

#include "core/result.h"
#include "platform/process_runner.h"
#include "pool_detail_view.h"
#include "pool_dialog_view.h"
#include "pool_form_state.h"
#include "pool_list_view.h"
#include "pool_overlays.h"
#include "pool_project_store.h"
#include "pool_tool_client.h"
#include "pool_view_state.h"

namespace module::pool {

struct PoolPageOptions {
    platform::ProcessRunner runner;
    std::string homeDir;
    std::function<LocalFailKind(const std::string&)> localProbe;
    std::function<core::Result<std::string>(const std::string&, const std::string&)> pickFolder;
    std::function<int64_t()> clock;  // 空 = steady_clock 单调钟
    bool syncCalls = false;          // 测试用：请求同步执行（探针/生产走 worker）
};

class PoolPage {
public:
    explicit PoolPage(PoolPageOptions options = {});
    ~PoolPage();

    void onStart();
    void onPageEnter();
    void onStop();
    void compose(eui::Ui& ui, const eui::Screen& screen);
    bool onKeyEvent(const eui::KeyEvent& event);

    // 观察面（探针/单测）
    PageState state() const { return state_; }
    const ErrorView& pageError() const { return pageError_; }
    bool hasPageError() const { return hasPageError_; }
    const PoolProjectMemory& memory() const { return memory_; }
    bool popoverOpen() const { return popoverOpen_; }
    void setPopoverOpen(bool open);
    void refreshRecentProbe();
    LocalFailKind probeLocal(const std::string& path) const;
    bool isUnavailable(const std::string& path) const;
    int unavailableCount() const;
    const std::string& currentProjectPath() const { return currentProjectPath_; }
    const std::string& hoverTipSourceId() const { return hoverTipSource_; }  // 探针观察面

    const ViewListState& viewState(PoolViewKind kind) const;
    ViewListState& viewState(PoolViewKind kind);
    const DetailViewState& detailState() const { return detail_; }
    size_t detailCacheSize() const { return detailCache_.size(); }
    int64_t nowMs() const;
    void poll();  // 观察面：收 worker 回包（异步首开/任务收口；等价 compose 内 harvestInbox）
    void scrollDetailR1(float offset) { detail_.r1ScrollOffset = std::max(0.0f, offset); }
    void scrollDetailDoc(float offset) { detail_.docScrollOffset = std::max(0.0f, offset); }
    void scrollDetailSection(int idx, float offset) {
        if (idx >= 0 && idx < 5) detail_.sectionScrollOffset[idx] = std::max(0.0f, offset);
    }
    void toggleSection(int idx) {
        if (idx >= 0 && idx <= 4) detail_.expandedMask ^= (1u << idx);
    }
    void tick();
    // reloadDetail=false 供进页重置（onPageEnter 保持详情清空合同）；显式刷新连当前详情一起重取
    void refreshAll(bool reloadDetail = true);
    void onWriteSucceeded();
    void dispatchSearch(PoolViewKind view);
    void loadView(PoolViewKind view, bool append = false);
    void openDetail(int64_t id);
    void switchProject(const std::string& projectPath);
    void openClueDetail(int64_t clueId);
    void clickSupersede(int64_t srcClueId, int64_t targetId);
    void onSearchInput(const std::string& text);
    void onOwnerInput(const std::string& text);
    void applyOwnerNow();

    // B3 新增条目弹窗（探针/单测观察面）
    bool dialogOpen() const { return dialogOpen_; }
    const FormState& formState() const { return form_; }
    FormState& formState() { return form_; }
    const IterBar& iterBarState() const { return iterBar_; }
    bool hasFormError() const { return hasFormError_; }
    const FormSubmitError& formError() const { return formError_; }
    bool hasPageWarning() const { return !pageWarning_.empty(); }
    const std::string& pageWarning() const { return pageWarning_; }
    const std::string& toastText() const { return toastText_; }
    void openDialog();
    void closeDialog();
    void onFormPoolChange(const std::string& pool);
    void onFormPriorityChange(const std::string& priority);
    void onFormTitleChange(const std::string& title);
    void onFormOwnerChange(const std::string& owner);
    void onFormDetailChange(const std::string& detail);
    void submitForm();
    void closeFormError();
    void clickFormErrorAction();

private:
    struct Job {
        int kind = 0;  // 0 list / 1 detail / 2 docGet / 3 clueSubject / 4 pool_add / 5 open / 6 iteration_list
        std::string projectPath;
        int scene = 0;
        bool recordRecent = false;
        bool iterOnly = false;
        std::shared_ptr<PoolToolClient> client;  // 入队时快照（防换项目旧任务打新库）
        long long seq = 0;
        int view = 0;
        int64_t id = 0;
        bool append = false;
        std::string tool;
        platform::json::JsonValue args;
    };
    struct JobResult {
        int kind = 0;
        long long seq = 0;
        int view = 0;
        int64_t id = 0;
        bool append = false;
        bool ok1 = false;
        bool ok2 = false;
        std::string warning1;
        platform::json::JsonValue payload1;
        platform::json::JsonValue payload2;
        ErrorCategory cat1 = ErrorCategory::None;
        ErrorCategory cat2 = ErrorCategory::None;
        std::string raw1, raw2, diag1, diag2;
        std::string projectPath, dbPath, projectName;
        int scene = 0;
        bool recordRecent = false;
        bool iterOnly = false;
        std::shared_ptr<PoolToolClient> client;
        PoolRuntime runtime;
        PluginDirResult plugin;
        ProbeOutcome py;
        CallResult first;
    };

    void ensureWorker();
    void stopWorker();
    void setWake(int64_t atMs);
    void enqueue(Job job);
    JobResult runJob(const Job& job);
    void harvestInbox();
    void applyJobResult(const JobResult& r);

    void beginOpen(const std::string& projectPath, bool recordRecent, ErrorScene scene);
    void applyOpenFailure(const JobResult& r, ErrorCategory category, const std::string& diagnostic,
                          const std::string& raw);
    bool pendingSwitch_ = false;
    std::string savedPath_, savedName_;
    PageState savedState_ = PageState::Empty;
    void attemptSwitch(const std::string& projectPath);
    void setError(ErrorCategory category, ErrorScene scene, const ErrorParams& params);
    void clearError();
    void markUnavailable(const std::string& path);
    std::string projectNameFor(const std::string& path) const;
    std::vector<RecentRowData> popoverRows() const;
    void cleanupInvalid();
    void resetAllViews();
    std::string errorTextFrom(const JobResult& r, bool first) const;
    std::string echoTextFromState() const;
    void openClueSub(const ProjectedClue& clue);
    void onTipHover(const std::string& id, bool on);
    void onTipAnchor(const std::string& id, const std::string& text, float px, float py, int lines);
    void handleSupersedeClick(int64_t srcClueId, int64_t targetId);
    void applyOwnerFilter();
    void onSearchTextChanged(const std::string& text);
    void openClueDetailInternal(int64_t clueId);
    void applyFilterAndReload();

    void composeEmpty(eui::Ui& ui, const core::theme::Tokens& t, float pageW, float pageH,
                      const LayoutMetrics& m, float errorBarH);
    void composeLoading(eui::Ui& ui, const core::theme::Tokens& t, float pageW, float pageH);
    void composeReady(eui::Ui& ui, const core::theme::Tokens& t, float pageW, float pageH,
                      const LayoutMetrics& m);
    void composeHeader(eui::Ui& ui, const core::theme::Tokens& t, float pageW, float y);
    void composeFilters(eui::Ui& ui, const core::theme::Tokens& t, float pageW, float y,
                        bool reduceMotion, const LayoutMetrics& m);
    void composeDetail(eui::Ui& ui, const core::theme::Tokens& t, float x, float y, float w,
                       float h);

    PoolPageOptions options_;
    platform::ProcessRunner runner_;
    std::string homeDir_;

    PageState state_ = PageState::Empty;
    PoolProjectMemory memory_;
    std::map<std::string, LocalFailKind> localProbe_;
    std::set<std::string> sessionUnavailable_;
    ErrorView pageError_;
    bool hasPageError_ = false;
    bool popoverOpen_ = false;
    float popoverScrollOffset_ = 0.0f;
    bool viewLoaded_[3] = {false, false, false};

    std::string currentProjectPath_;
    std::string currentProjectName_;
    std::string currentPoolDb_;
    std::shared_ptr<PoolToolClient> client_;
    std::vector<std::string> iterationNames_;
    std::vector<std::string> clueDomains_;

    int viewKind_ = 0;  // 0 entries / 1 docs / 2 clues
    ViewListState views_[3];
    DetailViewState detail_;
    DetailCache detailCache_;
    long long detailSeq_ = 0;
    int64_t pendingClueSrcId_ = 0;
    int64_t pendingSupersedeTarget_ = 0;

    std::string lastSwitchTarget_;
    std::string openFilter_;
    float openFilterX_ = 0.0f;
    float openFilterW_ = 0.0f;
    const std::vector<std::string>* openFilterOptsRef_ = nullptr;
    const std::vector<std::string>* openFilterDetailsRef_ = nullptr;  // 非空 = 两行式状态弹层
    int openFilterSel_ = -1;
    int openFilterHi_ = 0;  // 弹层键盘高亮项（↑↓ 循环）
    int openFilterSep_ = -1;  // 分隔线上方项索引（-1 无）
    bool openFilterDots_ = false;  // 池种弹层色点
    float openFilterCtrlW_ = 0.0f;  // 触发器宽（弹层右越界时右对齐控件右缘）
    int64_t openFilterAnimStartMs_ = 0;  // 弹层展开动画起点（时间驱动，零额外状态）
    std::function<void(int)> openFilterPick_;
    std::string pendingFocus_;  // 下一帧请求焦点（弹层展开进首项 / 关闭回控件）
    std::string hoveredFilterId_;
    std::string filterTipText_;
    float filterTipX_ = 0.0f;
    float filterTipY_ = 0.0f;
    std::vector<std::string> iterFilterOpts_, domainFilterOpts_;  // 弹层选项缓存（渲染禁每帧分配）
    bool filterOptsDirty_ = true;
    int hoveredTab_ = -1;
    std::string ownerDraft_;
    DebounceState searchDeb_;
    DebounceState ownerDeb_;
    int searchDeadlineView_ = 0;
    std::atomic<int64_t> wakeAtMs_{0};

    PopoverAnchor switchRect_;
    float currentPageW_ = 1000.0f;
    std::string hoverTipSource_;
    std::string tipText_;
    float tipX_ = 0.0f;
    float tipY_ = 0.0f;
    int tipMaxLines_ = 1;

    // B3 新增条目弹窗
    bool dialogOpen_ = false;
    FormState form_;
    IterBar iterBar_;
    FormSubmitError formError_;
    bool hasFormError_ = false;
    std::string pageWarning_;
    std::string toastText_;
    int64_t toastUntilMs_ = 0;

    // worker（1 条常驻，兼防抖唤醒 + 工具请求串行执行）
    std::thread worker_;
    bool workerStarted_ = false;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Job> queue_;
    bool stop_ = false;
    std::mutex inboxMu_;
    std::deque<JobResult> inbox_;
};

} // namespace module::pool