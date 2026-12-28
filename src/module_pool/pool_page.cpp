#include "pool_page.h"

#include "core/component_theme.h"
#include "core/logging.h"
#include "platform/folder_picker.h"
#include "platform/reduced_motion.h"
#include "platform/git/git_paths.h"
#include "platform/terminal_launch.h"
#include "pool_platform.h"

#include <components/input.h>
#include <components/tooltip.h>
#include <core/platform/platform.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <utility>

namespace module::pool {

namespace {
namespace fs = std::filesystem;

constexpr float kSwitchW = 84.0f;
constexpr float kRefreshW = 64.0f;
constexpr float kAddW = 96.0f;
constexpr float kHeaderBtnH = 28.0f;
constexpr float kHeaderBtnY = 10.0f;

int64_t steadyNowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

ErrorCategory categoryForLocal(LocalFailKind kind) {
    switch (kind) {
        case LocalFailKind::DirMissing: return ErrorCategory::LocalDirMissing;
        case LocalFailKind::DbMissing: return ErrorCategory::LocalDbMissing;
        case LocalFailKind::NoPermission: return ErrorCategory::LocalNoPermission;
        case LocalFailKind::None: break;
    }
    return ErrorCategory::None;
}

std::string localFailReason(LocalFailKind kind) {
    switch (kind) {
        case LocalFailKind::DirMissing: return "目录不存在";
        case LocalFailKind::DbMissing: return "无池库文件";
        case LocalFailKind::NoPermission: return "无权限读取";
        case LocalFailKind::None: break;
    }
    return {};
}

int viewIndex(PoolViewKind k) {
    return k == PoolViewKind::Entries ? 0 : (k == PoolViewKind::Docs ? 1 : 2);
}
PoolViewKind indexView(int i) {
    return i == 0 ? PoolViewKind::Entries : (i == 1 ? PoolViewKind::Docs : PoolViewKind::Clues);
}
std::string joinOptions(const std::vector<std::string>& opts) {
    std::string out;
    for (size_t i = 0; i < opts.size(); ++i) {
        if (i) out += "\n";
        out += opts[i];
    }
    return out;
}

void pushSubFrame(DetailViewState& d) {
    if (d.subKind == DetailSubKind::None) return;
    DetailSubFrame f;
    f.kind = d.subKind;
    f.doc = d.doc;
    f.clue = d.clue;
    f.clueHasSupersedeTarget = d.clueHasSupersedeTarget;
    f.clueSupersedeDegraded = d.clueSupersedeDegraded;
    f.docScrollOffset = d.docScrollOffset;
    d.subStack.push_back(std::move(f));
}

void popSubFrame(DetailViewState& d) {
    DetailSubFrame f = std::move(d.subStack.back());
    d.subStack.pop_back();
    d.subKind = f.kind;
    d.doc = std::move(f.doc);
    d.clue = std::move(f.clue);
    d.clueHasSupersedeTarget = f.clueHasSupersedeTarget;
    d.clueSupersedeDegraded = f.clueSupersedeDegraded;
    d.docScrollOffset = f.docScrollOffset;
    d.loading = false;
}
} // namespace

PoolPage::PoolPage(PoolPageOptions options) : options_(std::move(options)) {
    runner_ = options_.runner ? options_.runner : platform::systemProcessRunner();
    homeDir_ = options_.homeDir.empty() ? platform::terminal::homeDir() : options_.homeDir;
    views_[0].kind = PoolViewKind::Entries;
    views_[1].kind = PoolViewKind::Docs;
    views_[2].kind = PoolViewKind::Clues;
}

PoolPage::~PoolPage() { stopWorker(); }

int64_t PoolPage::nowMs() const { return options_.clock ? options_.clock() : steadyNowMs(); }

ViewListState& PoolPage::viewState(PoolViewKind kind) { return views_[viewIndex(kind)]; }
const ViewListState& PoolPage::viewState(PoolViewKind kind) const {
    return views_[viewIndex(kind)];
}

void PoolPage::onStart() {}
void PoolPage::onStop() { stopWorker(); }
void PoolPage::setPopoverOpen(bool open) {
    popoverOpen_ = open;
    if (open) popoverScrollOffset_ = 0.0f;
}

void PoolPage::onPageEnter() {
    if (state_ == PageState::Ready || state_ == PageState::Degraded ||
        state_ == PageState::ProjectLoading) {
        if (state_ == PageState::Ready) refreshAll(false);
        return;
    }
    clearError();
    memory_ = loadProjectMemory();
    refreshRecentProbe();
    if (!memory_.lastProjectPath.empty()) {
        beginOpen(memory_.lastProjectPath, false, ErrorScene::FirstOpen);
        return;
    }
    state_ = PageState::Empty;
}

LocalFailKind PoolPage::probeLocal(const std::string& path) const {
    if (options_.localProbe) return options_.localProbe(path);
    return resolvePoolDb(path).fail;
}

void PoolPage::refreshRecentProbe() {
    for (const auto& path : memory_.recentProjects)
        localProbe_[normalizeProjectKey(path)] = probeLocal(path);
}

bool PoolPage::isUnavailable(const std::string& path) const {
    const std::string key = normalizeProjectKey(path);
    auto it = localProbe_.find(key);
    if (it != localProbe_.end() && it->second != LocalFailKind::None) return true;
    return sessionUnavailable_.count(key) > 0;
}

int PoolPage::unavailableCount() const {
    int count = 0;
    const size_t limit = std::min<size_t>(memory_.recentProjects.size(), kMaxRecentProjects);
    for (size_t i = 0; i < limit; ++i)
        if (isUnavailable(memory_.recentProjects[i])) ++count;
    return count;
}

void PoolPage::markUnavailable(const std::string& path) {
    sessionUnavailable_.insert(normalizeProjectKey(path));
}

std::string PoolPage::projectNameFor(const std::string& path) const {
    fs::path p = platform::git::utf8ToPath(path).lexically_normal();
    std::string name = platform::git::pathToUtf8(p.filename());
    if (name.empty()) name = path;
    return name;
}

void PoolPage::clearError() {
    hasPageError_ = false;
    pageError_ = ErrorView{};
}

void PoolPage::setError(ErrorCategory category, ErrorScene scene, const ErrorParams& params) {
    pageError_ = mapError(category, scene, params);
    hasPageError_ = true;
}

void PoolPage::resetAllViews() {
    for (int i = 0; i < 3; ++i) {
        views_[i] = ViewListState{};
        views_[i].kind = indexView(i);
        viewLoaded_[i] = false;
    }
    viewKind_ = 0;
    detail_ = DetailViewState{};
    detailCache_.clear();
    openFilter_.clear();
    clueDomains_.clear();
    filterOptsDirty_ = true;
    ownerDraft_.clear();
    debounceCancel(searchDeb_);
    debounceCancel(ownerDeb_);
}

void PoolPage::beginOpen(const std::string& projectPath, bool recordRecent, ErrorScene scene) {
    state_ = PageState::ProjectLoading;
    clearError();
    const LocalFailKind local = probeLocal(projectPath);
    auto localFail = [&](LocalFailKind kind) {
        localProbe_[normalizeProjectKey(projectPath)] = kind;
        markUnavailable(projectPath);
        ErrorParams p;
        p.projectName = projectNameFor(projectPath);
        p.targetName = p.projectName;
        p.raw = localFailReason(kind);
        if (scene == ErrorScene::Switch && pendingSwitch_) {
            // R-10：本地类失败保留旧项目界面
            currentProjectPath_ = savedPath_;
            currentProjectName_ = savedName_;
            state_ = savedState_;
            pendingSwitch_ = false;
            lastSwitchTarget_ = projectPath;
            setError(categoryForLocal(kind), ErrorScene::Switch, p);
            return;
        }
        state_ = PageState::Empty;
        setError(categoryForLocal(kind),
                 scene == ErrorScene::Switch ? ErrorScene::Switch : ErrorScene::FirstOpen, p);
    };
    if (local != LocalFailKind::None) {
        localFail(local);
        return;
    }
    const ResolveResult resolved = resolvePoolDb(projectPath);
    if (!resolved.ok()) {
        localFail(resolved.fail);
        return;
    }
    localProbe_[normalizeProjectKey(projectPath)] = LocalFailKind::None;
    // 插件发现 / python 探测 / iteration_list 首调统一入 worker（卡 §6）；syncCalls 同步收口
    Job job;
    job.kind = 5;
    job.projectPath = projectPath;
    job.scene = static_cast<int>(scene);
    job.recordRecent = recordRecent;
    job.tool = resolved.dbPath;
    enqueue(std::move(job));
}

void PoolPage::applyOpenFailure(const JobResult& r, ErrorCategory category,
                                const std::string& diagnostic, const std::string& raw) {
    const ErrorScene scene = static_cast<ErrorScene>(r.scene);
    ErrorParams p;
    p.projectName = projectNameFor(r.projectPath);
    p.targetName = p.projectName;
    p.diagnostic = diagnostic;
    p.raw = raw;
    if (scene == ErrorScene::Switch) {
        state_ = currentProjectPath_.empty() ? PageState::Empty : PageState::Ready;
        setError(category, ErrorScene::Switch, p);
        lastSwitchTarget_ = r.projectPath;
        if (pendingSwitch_) {
            currentProjectPath_ = savedPath_;
            currentProjectName_ = savedName_;
            state_ = savedState_;
            pendingSwitch_ = false;
        }
        return;
    }
    if (category == ErrorCategory::PythonMissing || category == ErrorCategory::PluginToolMissing ||
        category == ErrorCategory::ToolStartupFailed || category == ErrorCategory::ProbeTimeout ||
        category == ErrorCategory::DbMissingDegraded) {
        if (scene == ErrorScene::OpenedRefresh) {
            state_ = PageState::Degraded;
            setError(category, ErrorScene::OpenedRefresh, p);
            return;
        }
    }
    if (category == ErrorCategory::ReadTimeout &&
        (scene == ErrorScene::FirstOpen || scene == ErrorScene::OpenedRefresh)) {
        state_ = PageState::Empty;
        setError(category, ErrorScene::FirstOpen, p);
        return;
    }
    if (category == ErrorCategory::DbNotInitialized ||
        category == ErrorCategory::DbVersionMismatch || category == ErrorCategory::DbTooOld ||
        category == ErrorCategory::DbNewerThanPlugin) {
        markUnavailable(r.projectPath);
        state_ = PageState::Empty;
        setError(category, ErrorScene::FirstOpen, p);
        return;
    }
    state_ = PageState::Empty;
    setError(category, ErrorScene::FirstOpen, p);
}

void PoolPage::attemptSwitch(const std::string& projectPath) {
    popoverOpen_ = false;
    lastSwitchTarget_ = projectPath;
    savedPath_ = currentProjectPath_;
    savedName_ = currentProjectName_;
    savedState_ = state_;
    pendingSwitch_ = true;
    beginOpen(projectPath, true, ErrorScene::Switch);
    if (options_.syncCalls && hasPageError_ && pageError_.key == ErrorKey::SwitchFailed) {
        currentProjectPath_ = savedPath_;
        currentProjectName_ = savedName_;
        state_ = savedState_;
        pendingSwitch_ = false;
    }
}

void PoolPage::cleanupInvalid() {
    std::set<std::string> keys = sessionUnavailable_;
    for (const auto& kv : localProbe_)
        if (kv.second != LocalFailKind::None) keys.insert(kv.first);
    const size_t removed = cleanupUnavailableProjects(memory_, keys);
    if (removed > 0) {
        const auto saved = saveProjectMemory(memory_);
        if (saved.isFail()) LOG_WARN("PoolPage: 清理失效项写盘失败：" + saved.errorMessage());
        sessionUnavailable_.clear();
    }
}

std::vector<RecentRowData> PoolPage::popoverRows() const {
    std::vector<RecentRowData> rows;
    const std::string currentKey = normalizeProjectKey(currentProjectPath_);
    const size_t limit = std::min<size_t>(memory_.recentProjects.size(), kMaxRecentProjects);
    rows.reserve(limit);
    for (size_t i = 0; i < limit; ++i) {
        const std::string& path = memory_.recentProjects[i];
        RecentRowData row;
        row.path = path;
        row.name = projectNameFor(path);
        row.current = !currentProjectPath_.empty() && normalizeProjectKey(path) == currentKey;
        row.unavailable = isUnavailable(path);
        rows.push_back(std::move(row));
    }
    return rows;
}

void PoolPage::ensureWorker() {
    if (options_.syncCalls || workerStarted_) return;
    workerStarted_ = true;
    stop_ = false;
    worker_ = std::thread([this] {
        for (;;) {
            Job job;
            bool hasJob = false;
            bool wake = false;
            {
                std::unique_lock<std::mutex> lk(mu_);
                if (queue_.empty() && !stop_) {
                    const int64_t wakeAt = wakeAtMs_.load();
                    if (wakeAt > 0) {
                        const int64_t waitMs = std::max<int64_t>(1, wakeAt - nowMs());
                        cv_.wait_for(lk, std::chrono::milliseconds(waitMs),
                                     [&] { return stop_ || !queue_.empty(); });
                    } else {
                        cv_.wait(lk, [&] { return stop_ || !queue_.empty(); });
                    }
                }
                if (stop_) break;
                if (!queue_.empty()) {
                    job = queue_.front();
                    queue_.pop_front();
                    hasJob = true;
                } else {
                    wakeAtMs_.store(0);
                    wake = true;
                }
            }
            if (!hasJob) {
                if (wake) ::core::platform::requestUiUpdate();
                continue;
            }
            JobResult r = runJob(job);
            {
                std::lock_guard<std::mutex> lock(inboxMu_);
                inbox_.push_back(std::move(r));
            }
            ::core::platform::requestUiUpdate();
        }
    });
}

void PoolPage::stopWorker() {
    if (!workerStarted_) return;
    {
        std::lock_guard<std::mutex> lock(mu_);
        stop_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
    workerStarted_ = false;
}

void PoolPage::setWake(int64_t atMs) {
    if (options_.syncCalls) return;
    wakeAtMs_.store(atMs);
    ensureWorker();
    cv_.notify_all();
}

PoolPage::JobResult PoolPage::runJob(const Job& job) {
    JobResult r;
    r.kind = job.kind;
    r.iterOnly = job.iterOnly;
    r.seq = job.seq;
    r.view = job.view;
    r.id = job.id;
    r.append = job.append;
    if (job.kind == 5) {
        r.projectPath = job.projectPath;
        r.dbPath = job.tool;
        r.scene = job.scene;
        r.recordRecent = job.recordRecent;
        r.plugin = discoverPluginDirIn(homeDir_);
        if (!r.plugin.ok) {
            LOG_WARN("PoolPage: 插件工具查找失败：" + r.plugin.diagnostic);
            r.cat1 = ErrorCategory::PluginToolMissing;
            r.diag1 = r.plugin.diagnostic;
            return r;
        }
        r.py = probePython(runner_, pythonCandidates());
        if (!r.py.ok()) {
            r.cat1 = r.py.category;
            r.diag1 = r.py.diagnostic;
            return r;
        }
        r.runtime.pythonArgv = r.py.pythonArgv;
        r.runtime.mcpScriptAbs = r.plugin.mcpScriptAbs;
        r.client = std::make_shared<PoolToolClient>(runner_, job.tool);
        r.client->setRuntime(r.runtime);
        r.first = r.client->call("iteration_list", platform::json::makeObject(),
                                 TimeoutClass::Read);
        r.ok1 = r.first.ok;
        if (!r.first.ok) {
            r.cat1 = r.first.error.category;
            r.diag1 = r.first.error.diagnostic;
            r.raw1 = r.first.error.raw;
            return r;
        }
        return r;
    }
    if (job.kind == 6) {
        auto client = job.client;
        if (!client) {
            r.cat1 = ErrorCategory::ProcessError;
            r.diag1 = "通道未就绪";
            return r;
        }
        r.first = client->call("iteration_list", platform::json::makeObject(), TimeoutClass::Read);
        r.ok1 = r.first.ok;
        if (!r.first.ok) {
            r.cat1 = r.first.error.category;
            r.diag1 = r.first.error.diagnostic;
            r.raw1 = r.first.error.raw;
        }
        return r;
    }
    auto client = job.client;
    if (!client) {
        r.cat1 = ErrorCategory::ProcessError;
        r.diag1 = "通道未就绪";
        return r;
    }
    if (job.kind == 0) {
        const auto res = client->call(job.tool, job.args, TimeoutClass::Read);
        r.ok1 = res.ok;
        r.cat1 = res.error.category;
        r.raw1 = res.error.raw;
        r.diag1 = res.error.diagnostic;
        if (res.ok) r.payload1 = res.reply.payload;
        return r;
    }
    if (job.kind == 1) {
        const auto trace = client->call("pool_trace", detailTraceArgs(job.id), TimeoutClass::Read);
        r.ok1 = trace.ok;
        r.cat1 = trace.error.category;
        r.raw1 = trace.error.raw;
        r.diag1 = trace.error.diagnostic;
        if (trace.ok) {
            r.payload1 = trace.reply.payload;
            const auto clue = client->call("clue_fetch", detailClueArgs(job.id), TimeoutClass::Read);
            r.ok2 = clue.ok;
            r.cat2 = clue.error.category;
            r.raw2 = clue.error.raw;
            r.diag2 = clue.error.diagnostic;
            if (clue.ok) r.payload2 = clue.reply.payload;
        }
        return r;
    }
    if (job.kind == 2) {
        const auto res = client->call("doc_get", job.args, TimeoutClass::Read);
        r.ok1 = res.ok;
        r.cat1 = res.error.category;
        r.raw1 = res.error.raw;
        r.diag1 = res.error.diagnostic;
        if (res.ok) r.payload1 = res.reply.payload;
        return r;
    }
    if (job.kind == 3) {
        const auto res = client->call("clue_fetch", job.args, TimeoutClass::Read);
        r.ok1 = res.ok;
        r.cat1 = res.error.category;
        r.raw1 = res.error.raw;
        r.diag1 = res.error.diagnostic;
        if (res.ok) r.payload1 = res.reply.payload;
        return r;
    }
    if (job.kind == 4) {
        const auto res = client->call("pool_add", job.args, TimeoutClass::Write);
        r.ok1 = res.ok;
        r.cat1 = res.error.category;
        r.raw1 = res.error.raw;
        r.diag1 = res.error.diagnostic;
        r.warning1 = res.reply.warning;
        r.payload1 = res.reply.payload;
        return r;
    }
    return r;
}

void PoolPage::enqueue(Job job) {
    if (!job.client && job.kind != 5 && client_) job.client = client_;  // 任务携带自身 client 快照
    if (options_.syncCalls) {
        applyJobResult(runJob(job));
        return;
    }
    ensureWorker();
    {
        std::lock_guard<std::mutex> lock(mu_);
        queue_.push_back(std::move(job));
    }
    cv_.notify_all();
}

void PoolPage::harvestInbox() {
    std::deque<JobResult> local;
    {
        std::lock_guard<std::mutex> lock(inboxMu_);
        local.swap(inbox_);
    }
    for (auto& r : local) applyJobResult(r);
}

std::string PoolPage::errorTextFrom(const JobResult& r, bool first) const {
    const ErrorCategory cat = first ? r.cat1 : r.cat2;
    ErrorParams p;
    p.raw = first ? r.raw1 : r.raw2;
    p.diagnostic = first ? r.diag1 : r.diag2;
    return mapError(cat, ErrorScene::OpenedRead, p).primary;
}

void PoolPage::applyJobResult(const JobResult& r) {
    if (r.kind == 0) {
        const int idx = std::clamp(r.view, 0, 2);
        ViewListState& s = views_[idx];
        if (!r.ok1) {
            if (applyListFailure(s, r.seq, errorTextFrom(r, true), r.append,
                                 r.raw1.empty() ? r.diag1 : r.raw1) &&
                !r.append && r.cat1 == ErrorCategory::ReadTimeout) {
                ErrorParams ep;
                ep.raw = r.raw1;
                ep.diagnostic = r.diag1;
                pageError_ = mapError(r.cat1, ErrorScene::OpenedRead, ep);
                hasPageError_ = true;
            }
            return;
        }
        const auto obj = r.payload1.asObject();
        if (!applyListPayload(s, r.seq, obj, r.append)) return;
        viewLoaded_[idx] = true;
        if (s.kind == PoolViewKind::Clues) {
            filterOptsDirty_ = true;
            for (const auto& row : s.rows) {
                if (!row.domain.empty() &&
                    std::find(clueDomains_.begin(), clueDomains_.end(), row.domain) ==
                        clueDomains_.end())
                    clueDomains_.push_back(row.domain);
            }
        }
        return;
    }
    if (r.kind == 1) {
        if (r.seq != detailSeq_) return;
        detail_.loading = false;
        if (r.ok1) {
            const auto traceObj = r.payload1.asObject();
            platform::json::JsonObject empty;
            const DetailProjection check = projectTrace(traceObj, empty);
            if (check.notFound) {
                detail_.notFound = true;
                ErrorParams p;
                p.needId = r.id;
                detail_.errorText =
                    mapError(ErrorCategory::ToolResultError, ErrorScene::IdDirect, p).primary;
                return;
            }
            if (!r.ok2) {
                detail_.errorText = errorTextFrom(r, false);
                return;
            }
            const auto clueObj = r.payload2.asObject();
            detail_.proj = projectTrace(traceObj, clueObj);
            detail_.notFound = false;
            detail_.errorText.clear();
            detail_.expandedMask = (1u << 4);
            detail_.showStaleClues = false;
            for (const auto& c : detail_.proj.cluesActive) {
                if (!c.domain.empty() &&
                    std::find(clueDomains_.begin(), clueDomains_.end(), c.domain) ==
                        clueDomains_.end()) {
                    clueDomains_.push_back(c.domain);
                    filterOptsDirty_ = true;
                }
            }
            for (const auto& c : detail_.proj.cluesStale) {
                if (!c.domain.empty() &&
                    std::find(clueDomains_.begin(), clueDomains_.end(), c.domain) ==
                        clueDomains_.end()) {
                    clueDomains_.push_back(c.domain);
                    filterOptsDirty_ = true;
                }
            }
            CachedDetail cached;
            cached.trace = r.payload1;
            cached.clues = r.payload2;
            cached.fetchedAtMs = nowMs();
            cached.lastUsedMs = cached.fetchedAtMs;
            detailCache_.put(r.id, std::move(cached));
            return;
        }
        // 工具缺失态无结构化错误码（仅 ok:false + 中文「条目 N 不存在」），暂以子串判定；
        // 插件后续补 error code 再改结构化判定
        if (r.cat1 == ErrorCategory::ToolResultError &&
            r.raw1.find("不存在") != std::string::npos) {
            detail_.notFound = true;
            ErrorParams p;
            p.needId = r.id;
            detail_.errorText =
                mapError(ErrorCategory::ToolResultError, ErrorScene::IdDirect, p).primary;
            return;
        }
        detail_.errorText = errorTextFrom(r, true);
        return;
    }
    if (r.kind == 2) {
        if (r.seq != detailSeq_) return;
        detail_.loading = false;
        if (r.ok1) {
            pushSubFrame(detail_);
            detail_.subKind = DetailSubKind::Doc;
            detail_.doc = projectDocGet(r.payload1.asObject());
            detail_.notFound = false;
        } else {
            ErrorParams p;
            p.raw = r.raw1;
            p.diagnostic = r.diag1;
            pageError_ = mapError(r.cat1, ErrorScene::OpenedRead, p);
            hasPageError_ = true;
        }
        return;
    }
    if (r.kind == 3) {
        if (r.seq != detailSeq_) return;
        detail_.loading = false;
        bool found = false;
        ProjectedClue target;
        if (r.ok1) {
            const auto clues = parseClueRows(r.payload1.asObject());
            found = resolveSupersedeTarget(clues, pendingSupersedeTarget_, target);
        }
        if (found) {
            openClueSub(target);
            return;
        }
        detail_.supersedeUnavailable.insert(pendingClueSrcId_);
        if (detail_.subKind == DetailSubKind::Clue && detail_.clue.id == pendingClueSrcId_)
            detail_.clueSupersedeDegraded = true;
        return;
    }
    if (r.kind == 4) {
        form_.submitting = false;
        if (r.ok1) {
            const auto obj = r.payload1.isObject() ? r.payload1.asObject() : platform::json::JsonObject{};
            const auto okField = platform::json::getIfBool(obj, "ok");
            const int64_t newId = platform::json::getIfInt(obj, "id").value_or(0);
            const std::string warning = !r.warning1.empty()
                                            ? r.warning1
                                            : platform::json::getIfString(obj, "warning").value_or("");
            if ((okField && *okField) && newId > 0) {
                dialogOpen_ = false;
                hasFormError_ = false;
                form_ = FormState{};
                pageWarning_ = warning;
                toastText_ = "已新增 #" + std::to_string(newId);
                toastUntilMs_ = nowMs() + 3000;
                detailCache_.clear();
                if (viewKind_ == 0) dispatchSearch(PoolViewKind::Entries);
                openDetail(newId);
                return;
            }
            formError_ = formSubmitError("", !r.raw1.empty() ? r.raw1 : std::string("未知错误"), iterBar_,
                                         false, false);
            hasFormError_ = true;
            return;
        }
        std::string code;
        if (r.cat1 == ErrorCategory::IterationRequired) code = "ITERATION_REQUIRED";
        else if (r.cat1 == ErrorCategory::IterationExpired) code = "ITERATION_EXPIRED";
        const auto obj = r.payload1.isObject() ? r.payload1.asObject() : platform::json::JsonObject{};
        if (code.empty()) code = platform::json::getIfString(obj, "code").value_or("");
        const std::string raw = r.raw1.empty()
                                    ? platform::json::getIfString(obj, "error").value_or("未知错误")
                                    : r.raw1;
        formError_ = formSubmitError(code, raw, iterBar_, r.cat1 == ErrorCategory::WriteTimeout,
                                     r.cat1 == ErrorCategory::ReadonlyRejected);
        hasFormError_ = true;
        return;
    }
    if (r.kind == 6) {
        if (!r.ok1) {
            if (r.iterOnly) {
                // [刷新迭代] 失败反馈进弹窗（不被页面错误条/zIndex 遮挡）
                hasFormError_ = true;
                formError_.primary = "刷新迭代失败：" + (r.raw1.empty() ? r.diag1 : r.raw1);
                formError_.guide = "请在池工具里确认迭代状态后重试。";
                formError_.action = "刷新迭代";
                return;
            }
            ErrorParams ep;
            ep.projectName = currentProjectName_;
            ep.targetName = currentProjectName_;
            ep.raw = r.raw1;
            ep.diagnostic = r.diag1;
            pageError_ = mapError(r.cat1, ErrorScene::RefreshFailed, ep);
            hasPageError_ = true;  // 刷新失败错误条，不静默
            return;
        }
        const auto payload = r.first.reply.payload.asObject();
        iterBar_ = iterBarFromPayload(payload);
        iterationNames_.clear();
        filterOptsDirty_ = true;
        const auto rows = payload.get("rows");
        if (rows.isArray()) {
            for (int i = 0; i < rows.size(); ++i)
                if (rows[i].isObject())
                    if (auto n = platform::json::getIfString(rows[i].asObject(), "name"))
                        if (!n->empty()) iterationNames_.push_back(*n);
        }
        return;
    }
    if (r.kind == 5) {
        if (!r.ok1) {
            applyOpenFailure(r, r.cat1, r.diag1, r.raw1);
            return;
        }
        const auto firstPayload = r.first.reply.payload.asObject();
        iterBar_ = iterBarFromPayload(firstPayload);
        iterationNames_.clear();
        filterOptsDirty_ = true;
        const auto rows = firstPayload.get("rows");
        if (rows.isArray()) {
            for (int i = 0; i < rows.size(); ++i) {
                const auto t = rows[i];
                if (t.isObject()) {
                    if (auto n = platform::json::getIfString(t.asObject(), "name"))
                        if (!n->empty()) iterationNames_.push_back(*n);
                }
            }
        }
        currentProjectPath_ = r.projectPath;
        currentProjectName_ = projectNameFor(r.projectPath);
        currentPoolDb_ = r.dbPath;
        client_ = r.client;
        pendingSwitch_ = false;
        state_ = PageState::Ready;
        popoverOpen_ = false;
        resetAllViews();
        if (r.recordRecent) {
            const auto saved = recordProjectOpened(r.projectPath);
            if (saved.isFail()) LOG_WARN("PoolPage: 写 pool_manager.json 失败：" + saved.errorMessage());
            memory_ = loadProjectMemory();
            refreshRecentProbe();
        }
        views_[0].loading = true;
        loadView(PoolViewKind::Entries, false);
        return;
    }
}

void PoolPage::openDialog() {
    form_ = FormState{};
    hasFormError_ = false;
    formError_ = FormSubmitError{};
    dialogOpen_ = true;
}

void PoolPage::closeDialog() {
    if (form_.submitting) return;
    dialogOpen_ = false;
    hasFormError_ = false;
    formError_ = FormSubmitError{};
    form_ = FormState{};
}

void PoolPage::onFormPoolChange(const std::string& pool) {
    if (form_.submitting) return;
    formSetPool(form_, pool);
    if (!form_.titleError && !form_.priorityError && !form_.ownerError) form_.focusedField.clear();
}

void PoolPage::onFormPriorityChange(const std::string& priority) {
    if (form_.submitting) return;
    form_.priority = priority;
    form_.priorityError = false;
    form_.priorityErrorText.clear();
    if (form_.focusedField == "priority") form_.focusedField.clear();
}

void PoolPage::onFormTitleChange(const std::string& title) {
    if (form_.submitting) return;
    form_.title = title;
    form_.titleError = false;
    form_.titleErrorText.clear();
    if (form_.focusedField == "title") form_.focusedField.clear();
}

void PoolPage::onFormOwnerChange(const std::string& owner) {
    if (form_.submitting) return;
    form_.owner = owner;
    form_.ownerError = false;
    form_.ownerErrorText.clear();
    if (form_.focusedField == "owner") form_.focusedField.clear();
}

void PoolPage::onFormDetailChange(const std::string& detail) {
    if (form_.submitting) return;
    form_.detail = detail;
}

void PoolPage::closeFormError() {
    hasFormError_ = false;
    formError_ = FormSubmitError{};
}

void PoolPage::submitForm() {
    if (form_.submitting) return;
    hasFormError_ = false;
    formError_ = FormSubmitError{};
    formValidate(form_);
    if (!form_.validationPassed) return;
    form_.submitting = true;
    Job job;
    job.kind = 4;
    job.tool = "pool_add";
    job.args = formPoolAddArgs(form_);
    enqueue(std::move(job));
}

void PoolPage::clickFormErrorAction() {
    if (!hasFormError_) return;
    if (formError_.action == "刷新迭代") {
        hasFormError_ = false;
        formError_ = FormSubmitError{};
        Job job;
        job.kind = 6;
        job.iterOnly = true;
        enqueue(std::move(job));  // worker 刷新 iteration_list（UI 线程不同步子进程）
    } else if (formError_.action == "刷新") {
        hasFormError_ = false;
        formError_ = FormSubmitError{};
        refreshAll();
    }
}

void PoolPage::poll() { harvestInbox(); }

void PoolPage::tick() {
    const int64_t now = nowMs();
    if (debounceDue(searchDeb_, now)) {
        debounceCancel(searchDeb_);
        dispatchSearch(indexView(searchDeadlineView_));
    }
    if (debounceDue(ownerDeb_, now)) {
        debounceCancel(ownerDeb_);
        applyOwnerFilter();
    }
    if (!options_.syncCalls) {
        int64_t next = 0;
        if (debouncePending(searchDeb_)) next = searchDeb_.deadlineMs;
        if (debouncePending(ownerDeb_) && (next == 0 || ownerDeb_.deadlineMs < next))
            next = ownerDeb_.deadlineMs;
        if (next != wakeAtMs_.load()) setWake(next);
    }
}

void PoolPage::dispatchSearch(PoolViewKind kind) {
    const int idx = viewIndex(kind);
    ViewListState& s = views_[idx];
    Job job;
    job.kind = 0;
    job.view = idx;
    job.append = false;
    job.seq = ++s.requestSeq;
    s.loading = true;
    s.refetchNeeded = false;
    s.loadMoreError.clear();
    s.errorText.clear();
    s.errorReason.clear();
    switch (kind) {
        case PoolViewKind::Entries:
            job.tool = listToolName(PoolViewKind::Entries, s.entryFilters, s.docFilters,
                                    s.clueFilters, s.keyword);
            job.args = entryListArgs(s.entryFilters, s.keyword, 1);
            break;
        case PoolViewKind::Docs:
            job.tool = s.keyword.empty() ? "doc_list" : "doc_search";
            job.args = docListArgs(s.docFilters, s.keyword);
            break;
        case PoolViewKind::Clues:
            job.tool = s.keyword.empty() ? "clue_fetch" : "pool_search";
            job.args = clueListArgs(s.clueFilters, s.keyword);
            break;
    }
    enqueue(std::move(job));
}

void PoolPage::loadView(PoolViewKind kind, bool append) {
    const int idx = viewIndex(kind);
    ViewListState& s = views_[idx];
    if (!append) {
        dispatchSearch(kind);
        return;
    }
    if (!s.hasMore || s.loadingMore) return;
    const int reqPage = nextRequestPage(s);
    if (reqPage <= 0) return;
    Job job;
    job.kind = 0;
    job.view = idx;
    job.append = true;
    job.seq = ++s.requestSeq;
    appendPageRequested(s);
    job.tool = listToolName(PoolViewKind::Entries, s.entryFilters, s.docFilters,
                            s.clueFilters, s.keyword);
    job.args = entryListArgs(s.entryFilters, s.keyword, reqPage);
    enqueue(std::move(job));
}

void PoolPage::applyOwnerFilter() {
    ViewListState& s = views_[0];
    if (s.entryFilters.owner == ownerDraft_) return;
    s.entryFilters.owner = ownerDraft_;
    filtersChanged(s);
    if (viewKind_ == 0) dispatchSearch(PoolViewKind::Entries);
}

void PoolPage::applyFilterAndReload() {
    ViewListState& s = views_[viewKind_];
    filtersChanged(s);
    dispatchSearch(indexView(viewKind_));
}

void PoolPage::refreshAll(bool reloadDetail) {
    const int64_t detailId =
        (reloadDetail && viewKind_ == 0 && detail_.hasSelection && detail_.originEntryId > 0)
            ? detail_.originEntryId
            : 0;
    detailCache_.clear();
    detail_ = DetailViewState{};
    if (currentProjectPath_.empty() || state_ != PageState::Ready) return;
    // 列表/详情缓存立即刷新，不等 iteration_list（它失败或慢不挡列表重载）
    loadView(indexView(viewKind_), false);
    // iteration_list 刷新入 worker（UI 线程零同步子进程）
    Job job;
    job.kind = 6;
    job.iterOnly = false;
    enqueue(std::move(job));
    if (detailId > 0) openDetail(detailId);  // 当前详情强刷：缓存已清，openDetail 走 kind1 重取
}

void PoolPage::onWriteSucceeded() {
    detailCache_.clear();
    detail_ = DetailViewState{};
    if (state_ == PageState::Ready) loadView(indexView(viewKind_), false);
}

void PoolPage::openDetail(int64_t id) {
    if (id <= 0) return;
    pendingClueSrcId_ = 0;
    pendingSupersedeTarget_ = 0;
    detail_ = DetailViewState{};
    detail_.hasSelection = true;
    detail_.loading = true;
    detail_.originEntryId = id;
    views_[viewKind_].selectedId = id;
    for (const auto& row : views_[viewKind_].rows) {
        if (row.id == id) {
            detail_.proj.id = row.id;
            detail_.proj.title = row.title;
            detail_.proj.pool = row.pool;
            detail_.proj.status = row.status;
            detail_.proj.priority = row.priority;
            detail_.proj.owner = row.owner;
            break;
        }
    }
    CachedDetail cached;
    if (detailCache_.lookup(id, nowMs(), cached)) {
        ++detailSeq_;  // 缓存命中令在途旧包失效
        detail_.proj = projectTrace(cached.trace.asObject(), cached.clues.asObject());
        detail_.loading = false;
        detail_.notFound = false;
        detail_.errorText.clear();
        detail_.expandedMask = (1u << 4);
        detail_.showStaleClues = false;
        return;
    }
    detailSeq_++;
    Job job;
    job.kind = 1;
    job.seq = detailSeq_;
    job.id = id;
    enqueue(std::move(job));
}

void PoolPage::switchProject(const std::string& projectPath) { attemptSwitch(projectPath); }

void PoolPage::openClueDetailInternal(int64_t clueId) {
    const auto& all = detail_.proj.cluesActive;
    const auto& stale = detail_.proj.cluesStale;
    if (const auto* c = findClueById(all, clueId)) openClueSub(*c);
    else if (const auto* c = findClueById(stale, clueId)) openClueSub(*c);
}

void PoolPage::openClueDetail(int64_t clueId) { openClueDetailInternal(clueId); }

void PoolPage::clickSupersede(int64_t srcClueId, int64_t targetId) {
    handleSupersedeClick(srcClueId, targetId);
}

void PoolPage::onSearchTextChanged(const std::string& v) {
    const int idx = viewKind_;
    keywordChanged(views_[idx], v);
    if (v.empty()) {
        debounceCancel(searchDeb_);
        dispatchSearch(indexView(idx));
    } else {
        debounceInput(searchDeb_, nowMs());
        searchDeadlineView_ = idx;
        if (!options_.syncCalls) setWake(searchDeb_.deadlineMs);
    }
}

void PoolPage::onSearchInput(const std::string& text) { onSearchTextChanged(text); }

void PoolPage::onOwnerInput(const std::string& text) {
    ownerDraft_ = text;
    debounceInput(ownerDeb_, nowMs());
    if (!options_.syncCalls) setWake(ownerDeb_.deadlineMs);
}

void PoolPage::applyOwnerNow() {
    debounceCancel(ownerDeb_);
    applyOwnerFilter();
}

void PoolPage::openClueSub(const ProjectedClue& clue) {
    pushSubFrame(detail_);
    detail_.subKind = DetailSubKind::Clue;
    detail_.clue = clue;
    detail_.clueSupersedeDegraded = false;
    detail_.originEntryId = detail_.proj.id;
    if (clue.supersededBy > 0) {
        const auto& all = detail_.proj.cluesActive;
        const auto& stale = detail_.proj.cluesStale;
        detail_.clueHasSupersedeTarget = findClueById(all, clue.supersededBy) != nullptr ||
                                         findClueById(stale, clue.supersededBy) != nullptr;
    } else {
        detail_.clueHasSupersedeTarget = false;
    }
}

void PoolPage::handleSupersedeClick(int64_t srcClueId, int64_t targetId) {
    const auto& all = detail_.proj.cluesActive;
    const auto& stale = detail_.proj.cluesStale;
    if (const auto* t = findClueById(all, targetId)) {
        openClueSub(*t);
        return;
    }
    if (const auto* t = findClueById(stale, targetId)) {
        openClueSub(*t);
        return;
    }
    if (detail_.supersedeUnavailable.count(srcClueId) > 0) return;
    const ProjectedClue* src = findClueById(all, srcClueId);
    if (src == nullptr) src = findClueById(stale, srcClueId);
    if (src == nullptr || src->subject.empty()) {
        detail_.supersedeUnavailable.insert(srcClueId);
        if (detail_.subKind == DetailSubKind::Clue && detail_.clue.id == srcClueId)
            detail_.clueSupersedeDegraded = true;
        return;
    }
    pendingClueSrcId_ = srcClueId;
    pendingSupersedeTarget_ = targetId;
    Job job;
    job.kind = 3;
    job.seq = ++detailSeq_;
    job.id = srcClueId;
    job.tool = "clue_fetch";
    job.args = clueSubjectArgs(src->subject);
    enqueue(std::move(job));
}

bool PoolPage::onKeyEvent(const eui::KeyEvent& event) {
    if (event.action != eui::KeyAction::Press) return false;
    if (event.key == eui::InputKey::Escape) {
        if (popoverOpen_) {
            popoverOpen_ = false;
            return true;
        }
        if (!openFilter_.empty()) {
            const std::string src = openFilter_;
            openFilter_.clear();
            pendingFocus_ = src + ".bg";
            return true;
        }
    }
    if (!openFilter_.empty() && openFilterOptsRef_ != nullptr && !openFilterOptsRef_->empty()) {
        const int n = static_cast<int>(openFilterOptsRef_->size());
        if (event.key == eui::InputKey::Down || event.key == eui::InputKey::Up) {
            const int step = event.key == eui::InputKey::Down ? 1 : n - 1;
            openFilterHi_ = (openFilterHi_ + step) % n;
            pendingFocus_ = openFilter_ + ".option." + std::to_string(openFilterHi_) + ".bg";
            return true;
        }
        if (event.key == eui::InputKey::Enter) {
            const auto pick = openFilterPick_;
            openFilter_.clear();
            if (pick) pick(openFilterHi_);
            return true;
        }
    }
    return false;
}

void PoolPage::compose(eui::Ui& ui, const eui::Screen& screen) {
    harvestInbox();
    tick();
    if (!pendingFocus_.empty()) {
        ui.requestFocus(pendingFocus_);
        pendingFocus_.clear();
    }
    const core::theme::Tokens& t = core::theme::current();
    const float pageW = screen.width > 0.0f ? screen.width : 1000.0f;
    const float pageH = screen.height > 0.0f ? screen.height : 640.0f;
    currentPageW_ = pageW;
    const LayoutMetrics m = computeLayout(pageW + kSidebarExpandedW, pageH, kSidebarExpandedW);
    ui.stack("pool.page.root").position(0.0f, 0.0f).size(pageW, pageH).content([&] {
        ui.rect("pool.page.bg").position(0.0f, 0.0f).size(pageW, pageH)
            .color(t.colors.background).build();
        if (state_ == PageState::Empty)
            composeEmpty(ui, t, pageW, pageH, m, hasPageError_ ? 60.0f : 0.0f);
        else if (state_ == PageState::ProjectLoading)
            composeLoading(ui, t, pageW, pageH);
        else
            composeReady(ui, t, pageW, pageH, m);
        if (hasPageError_) {
            composeErrorBar(ui, t, pageW, state_ == PageState::Empty ? 8.0f : 48.0f, pageError_,
                            [this] {
                                if (pageError_.key == ErrorKey::SwitchFailed && !lastSwitchTarget_.empty()) {
                                    attemptSwitch(lastSwitchTarget_);  // 重试重走切换目标
                                } else if (pageError_.key == ErrorKey::RefreshFailed) {
                                    refreshAll();
                                } else if (state_ == PageState::Degraded || !currentProjectPath_.empty())
                                    beginOpen(currentProjectPath_, false, ErrorScene::OpenedRefresh);
                                else if (!memory_.lastProjectPath.empty())
                                    beginOpen(memory_.lastProjectPath, false, ErrorScene::FirstOpen);
                            },
                            [this] { clearError(); },
                            [this] { clearError(); });  // 次操作 [取消] 清错
        }
    }).build();
    if (popoverOpen_) {
        PopoverRenderModel model;
        model.rows = popoverRows();
        model.unavailableCount = unavailableCount();
        model.rowsScrollOffset = popoverScrollOffset_;
        PopoverCallbacks cb;
        cb.onPickRow = [this](int idx) {
            const auto rows = popoverRows();
            if (idx < 0 || static_cast<size_t>(idx) >= rows.size()) return;
            if (rows[static_cast<size_t>(idx)].unavailable) return;
            attemptSwitch(rows[static_cast<size_t>(idx)].path);
        };
        cb.onBrowse = [this] {
            popoverOpen_ = false;
            std::function<core::Result<std::string>(const std::string&, const std::string&)> pick;
            if (options_.pickFolder) pick = options_.pickFolder;
            else pick = [](const std::string& title, const std::string& startDir) {
                return platform::folderpicker::pickFolder(title, startDir);
            };
            const auto picked = pick("选择池台账项目", currentProjectPath_);
            if (picked.isOk()) {
                if (currentProjectPath_.empty())
                    beginOpen(picked.value(), true, ErrorScene::FirstOpen);
                else
                    attemptSwitch(picked.value());
            }
        };
        cb.onCleanup = [this] {
            cleanupInvalid();
            popoverOpen_ = false;
        };
        cb.onClose = [this] { popoverOpen_ = false; };
        cb.onRowsScroll = [this](float v) { popoverScrollOffset_ = std::max(0.0f, v); };
        composePopover(ui, t, pageW, pageH, switchRect_, model, cb);
    }
}

void PoolPage::composeEmpty(eui::Ui& ui, const core::theme::Tokens& t, float pageW, float pageH,
                            const LayoutMetrics& /*m*/, float errorBarH) {
    const float blockW = std::min(420.0f, pageW - 32.0f);
    const float bx = (pageW - blockW) * 0.5f;
    const float top = std::max(24.0f, (pageH - 360.0f) * 0.5f) + errorBarH;
    ui.stack("pool.empty.root").position(0.0f, 0.0f).size(pageW, pageH).content([&] {
        float y = top;
        ui.stack("pool.empty.title").position(bx, y).size(blockW, 32.0f).content([&] {
            ui.text("pool.empty.title.text").position(0.0f, 0.0f).size(blockW, 32.0f)
                .text("还没有选择项目").fontSize(core::theme::scaled(20.0f)).fontWeight(700)
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center).color(t.colors.textPrimary).build();
        }).build();
        y += 40.0f;
        ui.stack("pool.empty.desc").position(bx, y).size(blockW, 24.0f).content([&] {
            ui.text("pool.empty.desc.text").position(0.0f, 0.0f).size(blockW, 24.0f)
                .text("选一个项目的目录，读取它的池台账").fontSize(core::theme::scaled(13.0f))
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center).color(t.colors.textSecondary).build();
        }).build();
        y += 36.0f;
        const float btnW = 132.0f;
        const float btnH = 36.0f;
        ui.stack("pool.empty.selectBtn").position((pageW - btnW) * 0.5f, y).size(btnW, btnH)
            .onClick([this] {
                std::function<core::Result<std::string>(const std::string&, const std::string&)> pick;
                if (options_.pickFolder) pick = options_.pickFolder;
                else pick = [](const std::string& title, const std::string& startDir) {
                    return platform::folderpicker::pickFolder(title, startDir);
                };
                const auto picked = pick("选择池台账项目", currentProjectPath_);
                if (picked.isOk()) beginOpen(picked.value(), true, ErrorScene::FirstOpen);
            })
            .content([&] {
                ui.rect("pool.empty.selectBtn.bg").position(0.0f, 0.0f).size(btnW, btnH)
                    .radius(10.0f).color(t.colors.primary).build();
                ui.text("pool.empty.selectBtn.text").position(0.0f, 0.0f).size(btnW, btnH)
                    .text("选择项目").fontSize(core::theme::scaled(14.0f)).fontWeight(600)
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .verticalAlign(eui::VerticalAlign::Center).color(t.colors.onPrimary).build();
            }).build();
        y += btnH + 24.0f;
        const size_t limit = std::min<size_t>(memory_.recentProjects.size(), kMaxRecentProjects);
        if (limit == 0) {
            ui.stack("pool.empty.recentText").position(bx, y).size(blockW, 24.0f).content([&] {
                ui.text("pool.empty.recentText.text").position(0.0f, 0.0f).size(blockW, 24.0f)
                    .text("还没有最近项目").fontSize(core::theme::scaled(12.0f))
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .verticalAlign(eui::VerticalAlign::Center)
                    .color(t.colors.textTertiary).build();
            }).build();
            return;
        }
        ui.stack("pool.empty.recentText").position(bx, y).size(blockW, 20.0f).content([&] {
            ui.text("pool.empty.recentText.text").position(0.0f, 0.0f).size(blockW, 20.0f)
                .text("最近项目").fontSize(core::theme::scaled(12.0f)).fontWeight(600)
                .color(t.colors.textSecondary).build();
        }).build();
        y += 24.0f;
        bool emittedBadge = false;
        for (size_t i = 0; i < limit; ++i) {
            const std::string& path = memory_.recentProjects[i];
            const std::string rid = "pool.empty.recentRow." + std::to_string(i);
            const bool unavailable = isUnavailable(path);
            ui.stack(rid).position(bx, y).size(blockW, 36.0f)
                .onClick([this, path, unavailable] {
                    if (!unavailable) beginOpen(path, true, ErrorScene::FirstOpen);
                })
                .content([&] {
                    ui.rect(rid + ".bg").position(0.0f, 0.0f).size(blockW, 36.0f)
                        .color(t.colors.surface).radius(8.0f).build();
                    ui.text(rid + ".name").position(10.0f, 0.0f)
                        .size(blockW - 20.0f - (unavailable ? 64.0f : 0.0f), 36.0f)
                        .text(projectNameFor(path) + "  ·  " + path)
                        .fontSize(core::theme::scaled(12.0f))
                        .verticalAlign(eui::VerticalAlign::Center).wrap(false)
                        .color(unavailable ? t.colors.textTertiary : t.colors.textPrimary).build();
                    if (unavailable) {
                        const std::string bid =
                            emittedBadge ? (rid + ".unavailableBadge")
                                         : std::string("pool.empty.recentBadgeUnavailable");
                        ui.stack(bid).position(blockW - 60.0f, 8.0f).size(52.0f, 20.0f).content([&] {
                            ui.rect(bid + ".bg").position(0.0f, 0.0f).size(52.0f, 20.0f)
                                .radius(6.0f).color(t.colors.error).opacity(0.12f).build();
                            ui.text(bid + ".text").position(0.0f, 0.0f).size(52.0f, 20.0f)
                                .text("不可用").fontSize(core::theme::scaled(11.0f))
                                .fontWeight(500).horizontalAlign(eui::HorizontalAlign::Center)
                                .verticalAlign(eui::VerticalAlign::Center)
                                .color(t.colors.errorText).build();
                        }).build();
                        emittedBadge = true;
                    }
                }).build();
            y += 40.0f;
        }
        const int count = unavailableCount();
        ui.stack("pool.empty.recentCleanup").position(bx + blockW - 152.0f, y + 4.0f)
            .size(152.0f, 24.0f).onClick([this] { cleanupInvalid(); }).content([&] {
                ui.text("pool.empty.recentCleanup.text").position(0.0f, 0.0f).size(152.0f, 24.0f)
                    .text("清理失效项（" + std::to_string(count) + "）")
                    .fontSize(core::theme::scaled(12.0f))
                    .horizontalAlign(eui::HorizontalAlign::Right)
                    .verticalAlign(eui::VerticalAlign::Center)
                    .color(count > 0 ? t.colors.errorText : t.colors.textTertiary).build();
            }).build();
    }).build();
}

void PoolPage::composeLoading(eui::Ui& ui, const core::theme::Tokens& t, float pageW, float pageH) {
    ui.stack("pool.overlay.loading").position(0.0f, 0.0f).size(pageW, pageH).content([&] {
        ui.rect("pool.overlay.loading.bg").position(0.0f, 0.0f).size(pageW, pageH)
            .color(t.colors.background).build();
        ui.text("pool.overlay.loadingText").position(0.0f, pageH * 0.5f - 12.0f).size(pageW, 24.0f)
            .text("正在校验项目…").fontSize(core::theme::scaled(13.0f))
            .horizontalAlign(eui::HorizontalAlign::Center)
            .verticalAlign(eui::VerticalAlign::Center).color(t.colors.textSecondary).build();
    }).build();
}

void PoolPage::composeHeader(eui::Ui& ui, const core::theme::Tokens& t, float pageW, float y) {
    const float addX = pageW - 16.0f - kAddW;
    const float refreshX = addX - 8.0f - kRefreshW;
    const float switchX = refreshX - 8.0f - kSwitchW;
    switchRect_ = {switchX, y + kHeaderBtnY, kSwitchW, kHeaderBtnH};
    ui.stack("pool.header.root").position(0.0f, y).size(pageW, kHeaderAH).content([&] {
        ui.rect("pool.header.bg").position(0.0f, 0.0f).size(pageW, kHeaderAH)
            .color(t.colors.surface).build();
        ui.text("pool.header.projectName").position(16.0f, 8.0f).size(280.0f, 20.0f)
            .text(currentProjectName_).fontSize(core::theme::scaled(14.0f)).fontWeight(600)
            .wrap(false).color(t.colors.textPrimary).build();
        ui.text("pool.header.path").position(16.0f, 26.0f).size(360.0f, 16.0f)
            .text(currentProjectPath_).fontSize(core::theme::scaled(11.0f)).fontFamily("monospace")
            .wrap(false).color(t.colors.textTertiary).build();
        if (!currentPoolDb_.empty()) {
            components::tooltip(ui, "pool.header.path.tip")
                .theme(core::theme::componentTokens(t))
                .source("pool.header.path")
                .value(currentPoolDb_)
                .anchor(196.0f, 34.0f)
                .bounds(pageW, kHeaderAH)
                .minWidth(160.0f)
                .maxWidth(std::min(420.0f, pageW * 0.6f))
                .zIndex(40)
                .build();
        }
        auto btn = [&](const std::string& id, const std::string& label, float x, float w,
                       std::function<void()> onClick, bool enabled) {
            ui.stack(id).position(x, kHeaderBtnY).size(w, kHeaderBtnH).disabled(!enabled)
                .onClick(std::move(onClick)).content([&] {
                    ui.rect(id + ".bg").position(0.0f, 0.0f).size(w, kHeaderBtnH).radius(8.0f)
                        .color(t.colors.background).border(1.0f, t.colors.borderDefault).build();
                    ui.text(id + ".text").position(0.0f, 0.0f).size(w, kHeaderBtnH).text(label)
                        .fontSize(core::theme::scaled(12.0f))
                        .horizontalAlign(eui::HorizontalAlign::Center)
                        .verticalAlign(eui::VerticalAlign::Center)
                        .color(enabled ? t.colors.textPrimary : t.colors.textDisabled).build();
                }).build();
        };
        btn("pool.header.switchBtn", "切换项目", switchX, kSwitchW,
            [this] { setPopoverOpen(true); }, true);
        btn("pool.header.refreshBtn", "刷新", refreshX, kRefreshW, [this] { refreshAll(); },
            state_ != PageState::Degraded);
        btn("pool.header.addBtn", "＋新增条目", addX, kAddW,
            [this] {
                if (state_ != PageState::Degraded) openDialog();
            },
            state_ != PageState::Degraded);
        if (state_ == PageState::Degraded) {
            ui.text("pool.header.addBtnTooltip").position(addX, kHeaderAH - 4.0f).size(kAddW, 14.0f)
                .text("池工具不可用，无法新增").fontSize(core::theme::scaled(10.0f))
                .color(t.colors.textTertiary).build();
        }
    }).build();
    if (state_ == PageState::Degraded) {
        const float dw = std::min(420.0f, pageW - 32.0f);
        ui.stack("pool.degraded.root")
            .position(16.0f, y + kHeaderAH + kHeaderBH + kHeaderCH + 8.0f).size(dw, 48.0f)
            .content([&] {
                ui.text("pool.degraded.reason").position(0.0f, 0.0f).size(dw, 48.0f)
                    .text(hasPageError_ ? pageError_.primary : std::string())
                    .fontSize(core::theme::scaled(13.0f)).color(t.colors.errorText).build();
            }).build();
    }
}

void PoolPage::composeFilters(eui::Ui& ui, const core::theme::Tokens& t, float /*pageW*/, float y,
                              bool reduceMotion, const LayoutMetrics& m) {
    ViewListState& s = views_[viewKind_];
    static const std::vector<std::string> kPoolLabels = {"全部", "需求", "缺陷", "技术债", "临时"};
    static const std::vector<std::string> kPriorityLabels = {"全部", "P0", "P1", "P2", "P3"};
    static const std::vector<std::string> kDocTypeLabels = {"全部", "prd", "tech", "audit", "policy"};
    static const std::vector<std::string> kStatusLabels = {"打开", "推迟", "关闭", "全部状态"};
    static const std::vector<std::string> kStatusDetails = {
        kLifecycleOptions[0].detail, kLifecycleOptions[1].detail,
        kLifecycleOptions[2].detail, kLifecycleOptions[3].detail};
    const auto soft = [&t](const eui::Color& c) {
        return eui::Color(c.r, c.g, c.b, t.isDark ? 0.18f : 0.12f);
    };

    auto dropdown = [&](const std::string& id, const std::string& prefix,
                        const std::string& value, int dotIdx, float x, float w, bool selected,
                        const std::vector<std::string>& options, std::function<void(int)> onPick,
                        int popupSel, float popupW, const char* dotMode) {
        const bool compact = w < 80.0f;
        const bool poolDots = dotMode != nullptr;
        const bool open = openFilter_ == id;
        ui.stack(id).position(x, 6.0f).size(w, 28.0f)
            .visualStateFrom(id + ".bg", reduceMotion ? 1.0f : 0.97f)
            .content([&] {
                ui.rect(id + ".bg").position(0.0f, 0.0f).size(w, 28.0f).radius(6.0f)
                    .states(t.colors.surface, t.colors.hover, t.colors.active)
                    .border(1.0f, selected ? t.colors.primary : t.colors.borderDefault)
                    .accessible(::core::AccessibleRole::Button, prefix + "：" + value,
                                joinOptions(options))
                    .accessibleChecked(selected)
                    .accessibleExpanded(open)
                    .hoverDelay(0.6f)
                    .onHover([this, id](bool on) { onTipHover(id + ".bg", on); })
                    .onClick([this, id] {
                        if (openFilter_ == id) {
                            openFilter_.clear();
                            pendingFocus_ = id + ".bg";
                        } else {
                            openFilter_ = id;
                            openFilterHi_ = 0;
                            openFilterAnimStartMs_ = nowMs();
                            pendingFocus_ = id + ".option.0.bg";
                        }
                    })
                    .build();
                float vx = 8.0f;
                if (!compact) {
                    ui.text(id + ".prefix").position(8.0f, 0.0f).size(22.0f, 28.0f)
                        .text(prefix).fontSize(core::theme::scaled(11.0f))
                        .verticalAlign(eui::VerticalAlign::Center).wrap(false)
                        .color(t.colors.textTertiary).build();
                    ui.rect(id + ".sep").position(34.0f, 7.0f).size(1.0f, 14.0f)
                        .color(t.colors.borderMuted).build();
                    vx = 41.0f;
                    if (poolDots) {
                        const int d = dotIdx < 0 ? 0 : dotIdx;
                        const eui::Color dc = d == 1 ? t.colors.primary
                                              : d == 2 ? t.colors.error
                                              : d == 3 ? t.colors.warning
                                              : d == 4 ? t.colors.purple
                                                       : t.colors.textTertiary;
                        if (d == 0)
                            ui.rect(id + ".dot").position(vx, 11.0f).size(6.0f, 6.0f)
                                .radius(3.0f).color(eui::Color(0.0f, 0.0f, 0.0f, 0.0f))
                                .border(1.5f, dc).build();
                        else
                            ui.rect(id + ".dot").position(vx, 11.0f).size(6.0f, 6.0f)
                                .radius(3.0f).color(dc).build();
                        vx += 12.0f;
                    }
                    ui.text(id + ".chevron").position(w - 18.0f, 0.0f).size(10.0f, 28.0f)
                        .icon(0xF078).fontSize(core::theme::scaled(10.0f))
                        .horizontalAlign(eui::HorizontalAlign::Center)
                        .verticalAlign(eui::VerticalAlign::Center)
                        .transformOrigin(0.5f, 0.5f)
                        .rotate(open ? 3.14159265f : 0.0f)
                        .transition(reduceMotion ? 0.0f : 0.15f, core::Ease::OutCubic)
                        .animate(core::AnimProperty::Transform)
                        .color(t.colors.textTertiary).build();
                }
                ui.text(id + ".text").position(vx, 0.0f)
                    .size(std::max(0.0f, w - vx - (compact ? 8.0f : 18.0f)), 28.0f)
                    .text(value).fontSize(core::theme::scaled(12.0f)).fontWeight(500)
                    .verticalAlign(eui::VerticalAlign::Center).wrap(false).maxLines(1)
                    .overflow(core::TextOverflow::Ellipsis)
                    .color(selected ? t.colors.textPrimary : t.colors.textSecondary).build();
                if (ui.isFocused(id + ".bg") && ui.isFocusVisible())
                    ui.rect(id + ".focus").position(1.0f, 1.0f).size(w - 2.0f, 26.0f)
                        .radius(5.0f).border(2.0f, t.colors.primary).build();
            }).build();
        if (open) {
            // 选项渲染移到页面根最后绘制（避免被列表覆盖/父高度裁剪不可点）
            openFilterX_ = x;
            openFilterW_ = popupW > 0.0f ? popupW : w;
            openFilterCtrlW_ = w;
            openFilterOptsRef_ = &options;  // 引用调用方静态/缓存，禁每帧拷贝
            openFilterDetailsRef_ = nullptr;
            openFilterSel_ = popupSel;
            openFilterSep_ = -1;
            openFilterDots_ = poolDots;
            openFilterPick_ = std::move(onPick);
        }
        if (hoverTipSource_ == id + ".bg") {
            filterTipText_ = prefix + "：" + value;
            filterTipX_ = x + w * 0.5f;
            filterTipY_ = y + kHeaderCH - 6.0f;
        }
    };

    // 筛选行唯一软底控件
    auto statusDropdown = [&](float x, float w) {
        const std::string lc =
            views_[0].entryFilters.lifecycle.empty() ? "open" : views_[0].entryFilters.lifecycle;
        int sel = 3;
        for (int i = 0; i < kLifecycleOptionCount; ++i)
            if (lc == kLifecycleOptions[i].value) sel = i;
        const std::string label = kLifecycleOptions[sel].label;
        const std::string detail = kLifecycleOptions[sel].detail;
        const bool isAll = sel == 3;
        const bool open = openFilter_ == "pool.filter.status";
        const bool hovered = hoveredFilterId_ == "pool.filter.status";
        const eui::Color accent = sel == 0 ? t.colors.primary
                                 : sel == 1 ? t.colors.pink
                                 : sel == 2 ? t.colors.textTertiary
                                            : t.colors.textSecondary;
        const eui::Color valueColor = sel == 0 ? t.colors.primaryText
                                      : sel == 1 ? t.colors.textPrimary
                                      : sel == 2 ? t.colors.textTertiary
                                                 : t.colors.textSecondary;
        const eui::Color bg = sel == 0 ? t.colors.primarySoftBg
                             : sel == 1 ? soft(t.colors.pink)
                             : sel == 2 ? t.colors.hover
                                        : t.colors.surface;
        const eui::Color hoverBg = sel == 0 ? t.colors.primarySoftBg
                                  : sel == 1 ? soft(t.colors.pink)
                                             : t.colors.hover;
        const eui::Color borderColor =
            hovered ? (sel == 0 ? t.colors.primaryHover
                       : sel == 1 ? t.colors.pink
                                  : t.colors.textTertiary)
                    : (sel == 0 ? t.colors.primary
                       : sel == 1 ? t.colors.pink
                                  : t.colors.borderDefault);
        const bool compact = w < 80.0f;
        ui.stack("pool.filter.status").position(x, 6.0f).size(w, 28.0f)
            .visualStateFrom("pool.filter.status.bg", reduceMotion ? 1.0f : 0.97f)
            .content([&] {
                ui.rect("pool.filter.status.bg").position(0.0f, 0.0f).size(w, 28.0f)
                    .radius(999.0f)
                    .states(bg, hoverBg, t.colors.active)
                    .border(1.0f, borderColor)
                    .transition(0.1f, core::Ease::OutCubic)
                    .animate(core::AnimProperty::Border)
                    .accessible(::core::AccessibleRole::Button,
                                "状态筛选：" + label + "（" + detail + "），按 Enter 展开",
                                joinOptions(kStatusLabels))
                    .accessibleChecked(!isAll)
                    .accessibleExpanded(open)
                    .onHover([this](bool on) {
                        if (on) hoveredFilterId_ = "pool.filter.status";
                        else if (hoveredFilterId_ == "pool.filter.status")
                            hoveredFilterId_.clear();
                        onTipHover("pool.filter.status.bg", on);
                    })
                    .hoverDelay(0.6f)
                    .onClick([this] {
                        if (openFilter_ == "pool.filter.status") {
                            openFilter_.clear();
                            pendingFocus_ = "pool.filter.status.bg";
                        } else {
                            openFilter_ = "pool.filter.status";
                            openFilterHi_ = 0;
                            openFilterAnimStartMs_ = nowMs();
                            pendingFocus_ = "pool.filter.status.option.0.bg";
                        }
                    })
                    .build();
                float vx = 8.0f;
                if (!compact) {
                    ui.text("pool.filter.status.prefix").position(8.0f, 0.0f).size(22.0f, 28.0f)
                        .text("状态").fontSize(core::theme::scaled(11.0f))
                        .verticalAlign(eui::VerticalAlign::Center).wrap(false)
                        .color(t.colors.textTertiary).build();
                    ui.rect("pool.filter.status.sep").position(34.0f, 7.0f).size(1.0f, 14.0f)
                        .color(t.colors.borderMuted).build();
                    if (!isAll)
                        ui.text("pool.filter.status.icon").position(41.0f, 0.0f).size(12.0f, 28.0f)
                            .icon(sel == 0 ? 0xF144 : (sel == 1 ? 0xF28B : 0xF058))
                            .fontSize(core::theme::scaled(12.0f))
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .verticalAlign(eui::VerticalAlign::Center)
                            .transition(0.12f, core::Ease::OutCubic)
                            .animate(core::AnimProperty::Color)
                            .color(accent).build();
                    ui.text("pool.filter.status.chevron").position(w - 18.0f, 0.0f)
                        .size(10.0f, 28.0f).icon(0xF078)
                        .fontSize(core::theme::scaled(10.0f))
                        .horizontalAlign(eui::HorizontalAlign::Center)
                        .verticalAlign(eui::VerticalAlign::Center)
                        .transformOrigin(0.5f, 0.5f)
                        .rotate(open ? 3.14159265f : 0.0f)
                        .transition(reduceMotion ? 0.0f : 0.15f, core::Ease::OutCubic)
                        .animate(core::AnimProperty::Transform)
                        .color(t.colors.textTertiary).build();
                    vx = 58.0f;
                }
                ui.text("pool.filter.status.text").position(vx, 0.0f)
                    .size(std::max(0.0f, w - vx - (compact ? 8.0f : 18.0f)), 28.0f)
                    .text(label).fontSize(core::theme::scaled(12.0f))
                    .fontWeight(isAll ? 500 : 600)
                    .verticalAlign(eui::VerticalAlign::Center).wrap(false).maxLines(1)
                    .overflow(core::TextOverflow::Ellipsis)
                    .transition(0.12f, core::Ease::OutCubic)
                    .animate(core::AnimProperty::TextColor)
                    .color(valueColor).build();
                if (ui.isFocused("pool.filter.status.bg") && ui.isFocusVisible())
                    ui.rect("pool.filter.status.focus").position(1.0f, 1.0f).size(w - 2.0f, 26.0f)
                        .radius(998.0f).border(2.0f, t.colors.primary).build();
            }).build();
        if (open) {
            openFilterX_ = x;
            openFilterW_ = std::min(320.0f, std::max(0.0f, currentPageW_ - 16.0f));
            openFilterCtrlW_ = w;
            openFilterOptsRef_ = &kStatusLabels;
            openFilterDetailsRef_ = &kStatusDetails;
            openFilterSel_ = sel;
            openFilterSep_ = 3;
            openFilterDots_ = false;
            openFilterPick_ = [this](int idx) {
                if (idx < 0 || idx >= kLifecycleOptionCount) return;
                const std::string curLc = views_[0].entryFilters.lifecycle.empty()
                                              ? std::string("open")
                                              : views_[0].entryFilters.lifecycle;
                if (curLc == kLifecycleOptions[idx].value) return;  // 选当前项只关弹层不重读
                views_[0].entryFilters.lifecycle = kLifecycleOptions[idx].value;
                if (viewKind_ == 0) applyFilterAndReload();
            };
        }
        if (hoverTipSource_ == "pool.filter.status.bg") {
            filterTipText_ = "状态筛选：" + label;
            filterTipX_ = x + w * 0.5f;
            filterTipY_ = y + kHeaderCH - 6.0f;
        }
    };

    // 公共件 + 轨开关（文档「关联」/线索「失效」）：取消软底按钮，筛选行唯一彩色软底留给状态胶囊
    auto toggleBox = [&](const std::string& id, const std::string& prefix,
                         const std::string& value, float x, float w, bool selected,
                         std::function<void()> onToggle) {
        const bool compact = w < 80.0f;
        ui.stack(id).position(x, 6.0f).size(w, 28.0f)
            .visualStateFrom(id + ".bg", reduceMotion ? 1.0f : 0.97f)
            .content([&] {
                ui.rect(id + ".bg").position(0.0f, 0.0f).size(w, 28.0f).radius(6.0f)
                    .states(t.colors.surface, t.colors.hover, t.colors.active)
                    .border(1.0f, selected ? t.colors.primary : t.colors.borderDefault)
                    .accessible(::core::AccessibleRole::Button, prefix + "：" + value, value)
                    .accessibleChecked(selected)
                    .hoverDelay(0.6f)
                    .onHover([this, id](bool on) { onTipHover(id + ".bg", on); })
                    .onClick([this, onToggle = std::move(onToggle)] {
                        openFilter_.clear();
                        onToggle();
                    })
                    .build();
                float vx = 8.0f;
                if (!compact) {
                    ui.text(id + ".prefix").position(8.0f, 0.0f).size(22.0f, 28.0f)
                        .text(prefix).fontSize(core::theme::scaled(11.0f))
                        .verticalAlign(eui::VerticalAlign::Center).wrap(false)
                        .color(t.colors.textTertiary).build();
                    ui.rect(id + ".sep").position(34.0f, 7.0f).size(1.0f, 14.0f)
                        .color(t.colors.borderMuted).build();
                    vx = 41.0f;
                    const float trackX = w - 8.0f - 32.0f;
                    ui.rect(id + ".track").position(trackX, 5.0f).size(32.0f, 18.0f)
                        .radius(9.0f)
                        .transition(0.12f, core::Ease::OutCubic)
                        .animate(core::AnimProperty::Color)
                        .color(selected ? t.colors.primary : t.colors.borderDefault).build();
                    ui.rect(id + ".knob").position(trackX + 2.0f, 7.0f)
                        .size(14.0f, 14.0f).radius(7.0f)
                        .translateX(selected ? 14.0f : 0.0f)
                        // 减动效只禁位移，颜色仍缓出
                        .transition(0.12f, core::Ease::OutCubic)
                        .animate(reduceMotion
                                     ? core::AnimProperty::Color
                                     : core::AnimProperty::Transform | core::AnimProperty::Color)
                        .color(selected ? t.colors.onPrimary : t.colors.surface).build();
                }
                ui.text(id + ".text").position(vx, 0.0f)
                    .size(std::max(0.0f, w - vx - (compact ? 8.0f : 44.0f)), 28.0f)
                    .text(value).fontSize(core::theme::scaled(12.0f)).fontWeight(500)
                    .verticalAlign(eui::VerticalAlign::Center).wrap(false).maxLines(1)
                    .overflow(core::TextOverflow::Ellipsis)
                    .color(selected ? t.colors.textPrimary : t.colors.textSecondary).build();
                if (ui.isFocused(id + ".bg") && ui.isFocusVisible())
                    ui.rect(id + ".focus").position(1.0f, 1.0f).size(w - 2.0f, 26.0f)
                        .radius(5.0f).border(2.0f, t.colors.primary).build();
            }).build();
        if (hoverTipSource_ == id + ".bg") {
            filterTipText_ = prefix + "：" + value;
            filterTipX_ = x + w * 0.5f;
            filterTipY_ = y + kHeaderCH - 6.0f;
        }
    };

    if (filterOptsDirty_) {
        iterFilterOpts_.clear();
        iterFilterOpts_.push_back("全部");
        iterFilterOpts_.insert(iterFilterOpts_.end(), iterationNames_.begin(),
                               iterationNames_.end());
        domainFilterOpts_.clear();
        domainFilterOpts_.push_back("全部");
        domainFilterOpts_.insert(domainFilterOpts_.end(), clueDomains_.begin(),
                                 clueDomains_.end());
        filterOptsDirty_ = false;
    }

    // 点外关闭挂含触发器与弹层的共同容器（EUI 只认子树内命中为内部；参考 dropdown.h）
    // 容器原点相对页根；子控件 x 与弹层均为容器局部坐标
    const float filterOriginX = 0.0f;
    ui.stack("pool.filter").position(filterOriginX, y).size(currentPageW_, kHeaderCH)
        .onOutsidePress(openFilter_.empty() ? std::function<void()>{}
                                            : std::function<void()>([this] { openFilter_.clear(); }))
        .content([&] {
        if (viewKind_ == 0) {
            const EntryFilters f = s.entryFilters;
            const FilterRowWidths fw = m.filter;
            float fx = kFilterPadX;
            {
                static const char* vals[] = {"", "need", "bug", "debt", "temp"};
                int cur = 0;
                for (int i = 0; i < 5; ++i) if (f.pool == vals[i]) cur = i;
                dropdown("pool.filter.pool", "池种", kPoolLabels[static_cast<size_t>(cur)], cur, fx,
                         fw.pool, !f.pool.empty(), kPoolLabels, [this](int idx) {
                             static const char* v[] = {"", "need", "bug", "debt", "temp"};
                             if (views_[0].entryFilters.pool == v[idx]) return;  // 选当前项不重读
                             views_[0].entryFilters.pool = v[idx];
                             if (viewKind_ == 0) applyFilterAndReload();
                         },
                         cur, 120.0f, "pool");
                fx += fw.pool + kFilterGap;
            }
            statusDropdown(fx, fw.status);
            fx += fw.status + kFilterGroupGap;
            {
                const bool sel = f.iteration != "all" && !f.iteration.empty();
                int cur = 0;
                for (size_t i = 0; i < iterationNames_.size(); ++i)
                    if (iterationNames_[i] == f.iteration) cur = static_cast<int>(i + 1);
                dropdown("pool.filter.iteration", "迭代",
                         sel ? f.iteration : std::string("全部"), -1, fx, fw.iteration, sel,
                         iterFilterOpts_, [this](int idx) {
                             const std::string next =
                                 idx == 0 ? std::string("all")
                                          : iterationNames_[static_cast<size_t>(idx - 1)];
                             if (views_[0].entryFilters.iteration == next) return;
                             views_[0].entryFilters.iteration = next;
                             if (viewKind_ == 0) applyFilterAndReload();
                         },
                         cur, 236.0f, nullptr);
                fx += fw.iteration + kFilterGap;
            }
            {
                int cur = 0;
                if (f.priority == "P0") cur = 1;
                else if (f.priority == "P1") cur = 2;
                else if (f.priority == "P2") cur = 3;
                else if (f.priority == "P3") cur = 4;
                dropdown("pool.filter.priority", "优先级", kPriorityLabels[static_cast<size_t>(cur)],
                         -1, fx, fw.priority, !f.priority.empty(), kPriorityLabels, [this](int idx) {
                             static const char* vals[] = {"", "P0", "P1", "P2", "P3"};
                             if (views_[0].entryFilters.priority == vals[idx]) return;
                             views_[0].entryFilters.priority = vals[idx];
                             if (viewKind_ == 0) applyFilterAndReload();
                         },
                         cur, 120.0f, nullptr);
                fx += fw.priority + kFilterGroupGap;
            }
            {
                const float ow = fw.owner;
                const bool hasValue = !ownerDraft_.empty();
                const bool compactOwner = ow < 80.0f;
                const float inputX = compactOwner ? 4.0f : 52.0f;
                const float inputW = std::max(0.0f, ow - inputX - (hasValue ? 20.0f : 8.0f));
                ui.stack("pool.filter.owner").position(fx, 6.0f).size(ow, 28.0f)
                    .accessibleChecked(hasValue)
                    .accessible(::core::AccessibleRole::TextInput, "负责人筛选（精确匹配）", "")
                    .hoverDelay(0.6f)
                    .onHover([this](bool on) { onTipHover("pool.filter.owner", on); })
                    .content([&] {
                        ui.rect("pool.filter.owner.bg").position(0.0f, 0.0f).size(ow, 28.0f)
                            .radius(6.0f).color(t.colors.surface)
                            .border(1.0f, hasValue ? t.colors.primary : t.colors.borderDefault)
                            .build();
                        if (!compactOwner) {
                            ui.text("pool.filter.owner.prefix").position(8.0f, 0.0f)
                                .size(33.0f, 28.0f).text("负责人")
                                .fontSize(core::theme::scaled(11.0f))
                                .verticalAlign(eui::VerticalAlign::Center).wrap(false)
                                .color(t.colors.textTertiary).build();
                            ui.rect("pool.filter.owner.sep").position(45.0f, 7.0f)
                                .size(1.0f, 14.0f).color(t.colors.borderMuted).build();
                        }
                        components::InputStyle ist(core::theme::componentTokens(t));
                        ist.background = eui::Color(0.0f, 0.0f, 0.0f, 0.0f);
                        ist.focused = eui::Color(0.0f, 0.0f, 0.0f, 0.0f);
                        ist.border = eui::Color(0.0f, 0.0f, 0.0f, 0.0f);
                        ist.focusBorder = eui::Color(0.0f, 0.0f, 0.0f, 0.0f);
                        ist.text = t.colors.textPrimary;
                        ist.placeholder = t.colors.textTertiary;
                        ist.cursor = t.colors.primary;
                        ist.radius = 0.0f;
                        components::input(ui, "pool.filter.owner.input")
                            .position(inputX, 0.0f).size(inputW, 28.0f).value(ownerDraft_)
                            .placeholder("姓名").fontSize(core::theme::scaled(12.0f))
                            .inset(2.0f).theme(core::theme::componentTokens(t)).style(ist)
                            .onChange([this](const std::string& v) { onOwnerInput(v); })
                            .onFocus([this](bool on) {
                                if (on) openFilter_.clear();
                            })
                            .onEnter([this] { applyOwnerNow(); })
                            .build();
                        if (hasValue) {
                            ui.stack("pool.filter.owner.clear")
                                .position(ow - 20.0f, 6.0f).size(16.0f, 16.0f)
                                .visualStateFrom("pool.filter.owner.clear.bg", reduceMotion ? 1.0f : 0.97f)
                                .content([&] {
                                    ui.rect("pool.filter.owner.clear.bg")
                                        .position(0.0f, 0.0f).size(16.0f, 16.0f)
                                        .radius(4.0f)
                                        .states(eui::Color(0.0f, 0.0f, 0.0f, 0.0f),
                                                t.colors.hover, t.colors.active)
                                        .accessible(::core::AccessibleRole::Button, "清除负责人", "")
                                        .onClick([this] {
                                            openFilter_.clear();
                                            debounceCancel(ownerDeb_);
                                            ownerDraft_.clear();
                                            applyOwnerFilter();
                                        })
                                        .build();
                                    ui.text("pool.filter.owner.clear.icon")
                                        .position(0.0f, 0.0f).size(16.0f, 16.0f)
                                        .icon(0xF00D).fontSize(core::theme::scaled(10.0f))
                                        .horizontalAlign(eui::HorizontalAlign::Center)
                                        .verticalAlign(eui::VerticalAlign::Center)
                                        .color(t.colors.textTertiary).build();
                                }).build();
                        }
                    }).build();
            }
        } else if (viewKind_ == 1) {
            const DocFilters d = s.docFilters;
            int cur = 0;
            if (d.type == "prd") cur = 1;
            else if (d.type == "tech") cur = 2;
            else if (d.type == "audit") cur = 3;
            else if (d.type == "policy") cur = 4;
            dropdown("pool.filter.docType", "类型", kDocTypeLabels[static_cast<size_t>(cur)], -1,
                     16.0f, 128.0f, !d.type.empty(), kDocTypeLabels, [this](int idx) {
                         static const char* vals[] = {"", "prd", "tech", "audit", "policy"};
                         if (views_[1].docFilters.type == vals[idx]) return;
                         views_[1].docFilters.type = vals[idx];
                         if (viewKind_ == 1) applyFilterAndReload();
                     },
                     cur, 128.0f, nullptr);
            toggleBox("pool.filter.attachedOnly", "关联", d.attachedOnly ? "仅挂条目" : "全部",
                      160.0f, 136.0f, d.attachedOnly, [this] {
                          views_[1].docFilters.attachedOnly = !views_[1].docFilters.attachedOnly;
                          if (viewKind_ == 1) applyFilterAndReload();
                      });
        } else {
            const ClueFilters c = s.clueFilters;
            const bool sel = !c.domain.empty();
            int cur = 0;
            for (size_t i = 0; i < clueDomains_.size(); ++i)
                if (clueDomains_[i] == c.domain) cur = static_cast<int>(i + 1);
            dropdown("pool.filter.domain", "领域", sel ? c.domain : std::string("全部"), -1,
                     16.0f, 160.0f, sel, domainFilterOpts_, [this](int idx) {
                         const std::string next =
                             idx == 0 ? std::string() : clueDomains_[static_cast<size_t>(idx - 1)];
                         if (views_[2].clueFilters.domain == next) return;
                         views_[2].clueFilters.domain = next;
                         if (viewKind_ == 2) applyFilterAndReload();
                     },
                     cur, 160.0f, nullptr);
            toggleBox("pool.filter.includeStale", "失效", c.includeStale ? "含已失效" : "仅有效",
                      192.0f, 152.0f, c.includeStale, [this] {
                          views_[2].clueFilters.includeStale = !views_[2].clueFilters.includeStale;
                          if (viewKind_ == 2) applyFilterAndReload();
                      });
        }
        if (!openFilter_.empty() && openFilterOptsRef_ != nullptr && !openFilterOptsRef_->empty()) {
            const std::vector<std::string>& opts = *openFilterOptsRef_;
            const std::vector<std::string>* details = openFilterDetailsRef_;
            const bool twoLine = details != nullptr && !details->empty();
            const float optH = twoLine ? 52.0f : 32.0f;
            const size_t n = opts.size();
            const float listW2 = openFilterW_;
            float totalH = 8.0f;
            for (size_t i = 0; i < n; ++i) {
                if (openFilterSep_ == static_cast<int>(i)) totalH += 9.0f;
                totalH += optH;
            }
            // popupLeft 按整页 x 钳制；锚点与弹层同处容器局部坐标，先平移进页坐标再减回原点
            float px = popupLeft(openFilterX_ + filterOriginX, openFilterCtrlW_, listW2,
                                 currentPageW_) - filterOriginX;
            const float oy = kHeaderCH;
            const float ap = reduceMotion ? 1.0f : std::max(0.0f, std::min(1.0f, static_cast<float>(nowMs() - openFilterAnimStartMs_) / 140.0f));
            const float eased = 1.0f - (1.0f - ap) * (1.0f - ap) * (1.0f - ap);
            auto lifecycleAccent = [&](int idx) {
                if (idx == 0) return t.colors.primary;
                if (idx == 1) return t.colors.pink;
                if (idx == 2) return t.colors.textTertiary;
                return t.colors.textSecondary;
            };
            auto poolDotColor = [&](int idx) -> eui::Color {
                if (idx == 1) return t.colors.primary;
                if (idx == 2) return t.colors.error;
                if (idx == 3) return t.colors.warning;
                if (idx == 4) return t.colors.purple;
                return t.colors.textTertiary;
            };
            ui.stack(openFilter_ + ".options").position(px, oy).zIndex(60)
                .size(listW2, totalH)
                .opacity(std::max(0.02f, eased))  // >0：零不透明会被 EUI 视为禁用子树并清焦点
                .translateY(-4.0f * (1.0f - eased))
                .onTimer(eased < 1.0f ? 0.016f : 0.0f, [] {})
                .content([&] {
                    ui.rect(openFilter_ + ".options.bg").position(0.0f, 0.0f).size(listW2, totalH)
                        .radius(6.0f).color(t.colors.surfaceElevated)
                        .border(1.0f, t.colors.borderDefault)
                        .shadow(12.0f, 4.0f, eui::Color(0.0f, 0.0f, 0.0f, t.isDark ? 0.35f : 0.08f))
                        .interactive(true)  // 弹层内空白不判外部点击
                        .build();
                    float cy = 4.0f;
                    for (size_t i = 0; i < n; ++i) {
                        const int idx = static_cast<int>(i);
                        if (openFilterSep_ == idx) {
                            ui.rect(openFilter_ + ".options.sep").position(12.0f, cy + 4.0f)
                                .size(listW2 - 24.0f, 1.0f).color(t.colors.borderMuted).build();
                            cy += 9.0f;
                        }
                        const std::string oid = openFilter_ + ".option." + std::to_string(i);
                        const bool selected = openFilterSel_ == idx;
                        const bool hi = openFilterHi_ == idx;
                        const eui::Color accent =
                            twoLine ? lifecycleAccent(idx)
                            : (openFilterDots_ ? poolDotColor(idx) : t.colors.primary);
                        ui.stack(oid).position(0.0f, cy).size(listW2, optH).zIndex(61)
                            .content([&] {
                                ui.rect(oid + ".bg").position(0.0f, 0.0f).size(listW2, optH)
                                    .states(selected ? t.colors.active
                                                     : (hi ? t.colors.hover
                                                           : eui::Color(0.0f, 0.0f, 0.0f, 0.0f)),
                                            t.colors.hover, t.colors.active)
                                    .accessible(::core::AccessibleRole::ListItem, opts[i], "")
                                    .accessibleChecked(selected)
                                    .tabStop(false)
                                    .hoverDelay(twoLine ? 0.6f : 0.0f)
                                    .onHover(twoLine ? std::function<void(bool)>(
                                               [this, oid](bool on) { onTipHover(oid + ".bg", on); })
                                         : std::function<void(bool)>{})
                                    .onClick([this, i] {
                                        const auto pick = openFilterPick_;
                                        openFilter_.clear();
                                        if (pick) pick(static_cast<int>(i));
                                    })
                                    .onKeyEvent([this, i](const eui::KeyEvent& ev) {
                                        if (ev.action != eui::KeyAction::Press) return false;
                                        if (ev.key == eui::InputKey::Down ||
                                            ev.key == eui::InputKey::Up) {
                                            const int cnt = openFilterOptsRef_
                                                                ? static_cast<int>(
                                                                      openFilterOptsRef_->size())
                                                                : 0;
                                            if (cnt <= 0) return true;
                                            const int step = ev.key == eui::InputKey::Down ? 1 : cnt - 1;
                                            openFilterHi_ = (openFilterHi_ + step) % cnt;
                                            pendingFocus_ =
                                                openFilter_ + ".option." +
                                                std::to_string(openFilterHi_) + ".bg";
                                            return true;
                                        }
                                        if (ev.key == eui::InputKey::Enter) {
                                            const auto pick = openFilterPick_;
                                            openFilter_.clear();
                                            if (pick) pick(i);
                                            return true;
                                        }
                                        if (ev.key == eui::InputKey::Escape ||
                                            ev.key == eui::InputKey::Tab) {
                                            const std::string src = openFilter_;
                                            openFilter_.clear();
                                            pendingFocus_ = src + ".bg";  // Esc/Tab 关闭回控件
                                            return true;
                                        }
                                        return false;
                                    })
                                    .build();
                                if (ui.isFocused(oid + ".bg") && ui.isFocusVisible())
                                    ui.rect(oid + ".focus").position(1.0f, 1.0f)
                                        .size(listW2 - 2.0f, optH - 2.0f).radius(4.0f)
                                        .border(2.0f, t.colors.primary).build();
                                if (selected) {
                                    ui.rect(oid + ".bar").position(0.0f, (optH - 28.0f) * 0.5f)
                                        .size(2.0f, 28.0f).color(accent).build();
                                    ui.text(oid + ".check").position(listW2 - 24.0f,
                                                                      (optH - 12.0f) * 0.5f)
                                        .size(12.0f, 12.0f).icon(0xF00C)
                                        .fontSize(core::theme::scaled(12.0f))
                                        .horizontalAlign(eui::HorizontalAlign::Center)
                                        .verticalAlign(eui::VerticalAlign::Center)
                                        .color(accent).build();
                                }
                                if (twoLine) {
                                    if (idx != 3)
                                        ui.text(oid + ".icon").position(12.0f, 12.0f)
                                            .size(12.0f, 12.0f)
                                            .icon(idx == 0 ? 0xF144 : (idx == 1 ? 0xF28B : 0xF058))
                                            .fontSize(core::theme::scaled(12.0f))
                                            .horizontalAlign(eui::HorizontalAlign::Center)
                                            .verticalAlign(eui::VerticalAlign::Center)
                                            .color(accent).build();
                                    ui.text(oid + ".text").position(30.0f, 8.0f)
                                        .size(std::max(0.0f, listW2 - 68.0f), 20.0f)
                                        .text(opts[i]).fontSize(core::theme::scaled(13.0f))
                                        .fontWeight(600).verticalAlign(eui::VerticalAlign::Center)
                                        .wrap(false).color(t.colors.textPrimary).build();
                                    ui.text(oid + ".detail").position(30.0f, 30.0f)
                                        .size(std::max(0.0f, listW2 - 68.0f), 16.0f)
                                        .text((*details)[i]).fontSize(core::theme::scaled(11.0f))
                                        .verticalAlign(eui::VerticalAlign::Center).wrap(false)
                                        .maxLines(1).overflow(core::TextOverflow::Ellipsis)
                                        .color(t.colors.textTertiary).build();
                                    if (hoverTipSource_ == oid + ".bg") {
                                        filterTipText_ = (*details)[i];  // 副行截断，悬停显示全名
                                        filterTipX_ = px + listW2 * 0.5f;
                                        filterTipY_ = y + oy + cy + 38.0f;
                                    }
                                } else {
                                    float labelX = 12.0f;
                                    if (openFilterDots_) {
                                        if (idx == 0)
                                            ui.rect(oid + ".dot").position(12.0f, 13.0f)
                                                .size(6.0f, 6.0f).radius(3.0f)
                                                .color(eui::Color(0.0f, 0.0f, 0.0f, 0.0f))
                                                .border(1.5f, accent).build();
                                        else
                                            ui.rect(oid + ".dot").position(12.0f, 13.0f)
                                                .size(6.0f, 6.0f).radius(3.0f).color(accent).build();
                                        labelX = 26.0f;
                                    }
                                    ui.text(oid + ".text").position(labelX, 0.0f)
                                        .size(std::max(0.0f, listW2 - labelX - 30.0f), 32.0f)
                                        .text(opts[i]).fontSize(core::theme::scaled(12.0f))
                                        .fontWeight(selected ? 600 : 400)
                                        .verticalAlign(eui::VerticalAlign::Center).wrap(false)
                                        .color(t.colors.textPrimary).build();
                                }
                            }).build();
                        cy += optH;
                    }
                }).build();
        }
    }).build();
    (void)t;
}

std::string PoolPage::echoTextFromState() const {
    const ViewListState& s = views_[viewKind_];
    std::string out;
    if (!s.keyword.empty()) out += "关键词：" + s.keyword;
    if (viewKind_ == 0) {
        const auto& f = s.entryFilters;
        if (!f.pool.empty()) out += " · 池种：" + f.pool;
        if (!f.lifecycle.empty() && f.lifecycle != "open")
            out += " · 状态：" + lifecycleLabel(f.lifecycle);
        if (f.iteration != "all" && !f.iteration.empty()) out += " · 迭代：" + f.iteration;
        if (!f.priority.empty()) out += " · 优先级：" + f.priority;
        if (!f.owner.empty()) out += " · 负责人：" + f.owner;
    } else if (viewKind_ == 1) {
        if (!s.docFilters.type.empty()) out += " · 类型：" + s.docFilters.type;
        if (s.docFilters.attachedOnly) out += " · 仅挂条目";
    } else {
        if (!s.clueFilters.domain.empty()) out += " · 领域：" + s.clueFilters.domain;
        if (s.clueFilters.includeStale) out += " · 显示已失效";
    }
    return out;
}

void PoolPage::composeReady(eui::Ui& ui, const core::theme::Tokens& t, float pageW,
                            float pageH, const LayoutMetrics& m) {
    const bool reduceMotion = platform::reduced_motion::systemReducedMotion();
    composeHeader(ui, t, pageW, 0.0f);
    const float by = kHeaderAH;
    ui.stack("pool.tabs").position(0.0f, by).size(pageW, kHeaderBH).content([&] {
        ui.rect("pool.tabs.bg").position(0.0f, 0.0f).size(pageW, kHeaderBH)
            .color(t.colors.background).build();
        const char* labels[] = {"条目", "文档", "线索"};
        const char* ids[] = {"pool.tabs.entries", "pool.tabs.docs", "pool.tabs.clues"};
        const char* a11y[] = {"查看条目", "查看文档", "查看线索"};
        for (int i = 0; i < 3; ++i) {
            const float tx = 16.0f + static_cast<float>(i) * 56.0f;
            const bool active = viewKind_ == i;
            const bool hovered = hoveredTab_ == i;
            const std::string idBase = ids[i];
            ui.stack(ids[i]).position(tx, 4.0f).size(52.0f, 32.0f)
                .visualStateFrom(idBase + ".bg", reduceMotion ? 1.0f : 0.97f)
                .content([&] {
                    ui.rect(idBase + ".bg").position(0.0f, 0.0f).size(52.0f, 32.0f)
                        .states(eui::Color(0.0f, 0.0f, 0.0f, 0.0f),
                                eui::Color(0.0f, 0.0f, 0.0f, 0.0f), t.colors.hover)
                        .accessible(::core::AccessibleRole::Tab, a11y[i], labels[i])
                        .accessibleChecked(active)
                        .focusGroup("pool.tabs")
                        .activateOnFocus(false)
                        .onHover([this, i](bool on) {
                            if (on) hoveredTab_ = i;
                            else if (hoveredTab_ == i) hoveredTab_ = -1;
                        })
                        .onClick([this, i] {
                            const std::string prevKeyword = views_[viewKind_].keyword;
                            viewKind_ = i;
                            openFilter_.clear();
                            // 检索词跨视图共享（切页签时继承）
                            const bool inherited = views_[i].keyword.empty() && !prevKeyword.empty();
                            if (inherited) keywordChanged(views_[i], prevKeyword);
                            // 目标页签加载中（如负责人防抖在别页签到期清了条目视图）也要重取；
                            // 在途请求不重派
                            if (viewTabNeedsFetch(viewLoaded_[i], !views_[i].keyword.empty(),
                                                  views_[i].loading, views_[i].refetchNeeded)) {
                                dispatchSearch(indexView(i));
                            }
                        })
                        .build();
                    ui.text(idBase + ".text").position(0.0f, 0.0f).size(52.0f, 32.0f)
                        .text(labels[i]).fontSize(core::theme::scaled(14.0f)).fontWeight(500)
                        .horizontalAlign(eui::HorizontalAlign::Center)
                        .verticalAlign(eui::VerticalAlign::Center)
                        .transition(0.12f, core::Ease::OutCubic)
                        .animate(core::AnimProperty::TextColor)
                        .color(active || hovered ? t.colors.textPrimary : t.colors.textSecondary)
                        .build();
                    // 下划线常驻，用 opacity 过渡（换元素无入场过渡）
                    ui.rect(idBase + ".underline").position(0.0f, 30.0f).size(52.0f, 2.0f)
                        .opacity(active ? 1.0f : 0.0f)
                        .transition(0.12f, core::Ease::OutCubic)
                        .animate(core::AnimProperty::Opacity)
                        .color(t.colors.primary).build();
                    if (ui.isFocused(idBase + ".bg") && ui.isFocusVisible())
                        ui.rect(idBase + ".focus").position(1.0f, 1.0f).size(50.0f, 30.0f)
                            .border(2.0f, t.colors.primary).build();
                }).build();
        }
        static const char* kSearchPlaceholders[] = {"搜索条目标题与详情", "搜索文档", "搜索线索"};
        const float searchW = std::min(m.searchW, pageW - 300.0f);
        const float sx = pageW - 16.0f - searchW;
        ViewListState& cur = views_[viewKind_];
        components::InputStyle sst(core::theme::componentTokens(t));
        sst.radius = 6.0f;
        sst.background = t.colors.surface;
        sst.focused = t.colors.surface;
        sst.border = t.colors.borderDefault;
        sst.focusBorder = t.colors.primary;
        sst.text = t.colors.textPrimary;
        sst.placeholder = t.colors.textTertiary;
        sst.cursor = t.colors.primary;
        components::input(ui, "pool.header.searchInput")
            .position(sx, 4.0f).size(searchW, 32.0f).value(cur.keyword)
            .placeholder(kSearchPlaceholders[viewKind_])
            .fontSize(core::theme::scaled(13.0f)).inset(28.0f)
            .theme(core::theme::componentTokens(t)).style(sst)
            .onChange([this](const std::string& v) { onSearchInput(v); })
            .onEnter([this] {
                debounceCancel(searchDeb_);
                dispatchSearch(indexView(viewKind_));
            })
            .build();
        ui.text("pool.header.searchIcon").position(sx + 10.0f, 14.0f).size(12.0f, 12.0f)
            .icon(0xF002).fontSize(core::theme::scaled(12.0f))
            .horizontalAlign(eui::HorizontalAlign::Center)
            .verticalAlign(eui::VerticalAlign::Center)
            .color(t.colors.textTertiary).build();
        if (!cur.keyword.empty()) {
            ui.stack("pool.header.searchClear").position(sx + searchW - 24.0f, 10.0f)
                .size(20.0f, 20.0f)
                .visualStateFrom("pool.header.searchClear.bg", reduceMotion ? 1.0f : 0.97f)
                .content([&] {
                    ui.rect("pool.header.searchClear.bg").position(0.0f, 0.0f)
                        .size(20.0f, 20.0f).radius(4.0f)
                        .states(eui::Color(0.0f, 0.0f, 0.0f, 0.0f), t.colors.hover,
                                t.colors.active)
                        .accessible(::core::AccessibleRole::Button, "清除检索", "")
                        .onClick([this] { onSearchInput(""); })
                        .build();
                    ui.text("pool.header.searchClear.icon").position(0.0f, 0.0f)
                        .size(20.0f, 20.0f).icon(0xF00D)
                        .fontSize(core::theme::scaled(12.0f))
                        .horizontalAlign(eui::HorizontalAlign::Center)
                        .verticalAlign(eui::VerticalAlign::Center)
                        .color(t.colors.textTertiary).build();
                }).build();
        }
        ui.stack("pool.search.status").position(sx - 80.0f, 10.0f).size(72.0f, 20.0f)
            .content([&] {
                ui.text("pool.search.status.text").position(0.0f, 0.0f).size(72.0f, 20.0f)
                    .text(searchStatusText(cur))
                    .fontSize(core::theme::scaled(11.0f))
                    .horizontalAlign(eui::HorizontalAlign::Right)
                    .verticalAlign(eui::VerticalAlign::Center)
                    .color(t.colors.textTertiary).build();
            }).build();
        // 首屏无行只在列表区提示，避免与 B 行重复
        if ((cur.searchPending || cur.loading) && !cur.rows.empty()) {
            // 在途 spinner：相位由 nowMs() 推导（不新增成员）；onTimer 空转仅驱动重排
            //（EUI 无原生循环动画，计时器需非空回调才推进）
            const float spin = static_cast<float>(nowMs() % 800) * (6.2831853f / 800.0f);
            // 状态文字占 sx-80..sx-8，spinner 贴其左侧（间隔 4）、tabs 行高内垂直居中
            ui.stack("pool.header.busyIndicator")
                .position(sx - 80.0f - 18.0f, (kHeaderBH - 14.0f) * 0.5f).size(14.0f, 14.0f)
                .content([&] {
                    ui.text("pool.header.busyIndicator.spin")
                        .position(0.0f, 0.0f).size(14.0f, 14.0f)
                        .icon(0xF110)  // fa-spinner
                        .fontSize(core::theme::scaled(12.0f))
                        .horizontalAlign(eui::HorizontalAlign::Center)
                        .verticalAlign(eui::VerticalAlign::Center)
                        .color(t.colors.primary)
                        .transformOrigin(0.5f, 0.5f)
                        .rotate(reduceMotion ? 0.0f : spin)
                        .transition(reduceMotion ? 0.0f : 0.08f, core::Ease::Linear)
                        .animate(core::AnimProperty::Transform)
                        .onTimer(reduceMotion ? 0.0f : 0.08f,
                                 reduceMotion ? std::function<void()>{}
                                              : std::function<void()>([] {}))
                        .build();
                }).build();
        }
    }).build();

    composeFilters(ui, t, pageW, by + kHeaderBH, reduceMotion, m);

    const float bodyY = kHeaderAH + kHeaderBH + kHeaderCH;
    const float listW = std::min(m.listW, pageW - 1.0f);
    const float detailW = std::max(0.0f, pageW - listW - 1.0f);
    if (!pageWarning_.empty()) {
        ui.stack("pool.bar.pageWarning")
            .position(8.0f, bodyY + 2.0f)
            .size(pageW - 16.0f, 26.0f)
            .content([&] {
                ui.rect("pool.bar.pageWarning.bg")
                    .position(0.0f, 0.0f)
                    .size(pageW - 16.0f, 26.0f)
                    .radius(6.0f)
                    .color(t.colors.background)
                    .border(1.0f, t.colors.warning)
                    .build();
                ui.text("pool.bar.pageWarning.text")
                    .position(8.0f, 0.0f)
                    .size(pageW - 32.0f, 26.0f)
                    .text(pageWarning_)
                    .fontSize(core::theme::scaled(12.0f))
                    .verticalAlign(eui::VerticalAlign::Center)
                    .wrap(false)
                    .color(t.colors.warningText)
                    .build();
            })
            .build();
    }
    if (!toastText_.empty() && nowMs() <= toastUntilMs_) {
        ui.stack("pool.toast")
            .position(pageW * 0.5f - 100.0f, pageH - 44.0f)
            .size(200.0f, 32.0f)
            .content([&] {
                ui.rect("pool.toast.bg")
                    .position(0.0f, 0.0f)
                    .size(200.0f, 32.0f)
                    .radius(8.0f)
                    .color(t.colors.surface)
                    .border(1.0f, t.colors.borderDefault)
                    .build();
                ui.text("pool.toast.text")
                    .position(0.0f, 0.0f)
                    .size(200.0f, 32.0f)
                    .text(toastText_)
                    .fontSize(core::theme::scaled(12.0f))
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .verticalAlign(eui::VerticalAlign::Center)
                    .color(t.colors.textPrimary)
                    .build();
            })
            .build();
    }
    const ViewListState& cur = views_[viewKind_];
    ListRenderState ls;
    ls.kind = cur.kind;
    ls.ready = viewLoaded_[viewKind_] || !cur.rows.empty();
    ls.loading = cur.loading && cur.rows.empty();
    ls.loadingMore = cur.loadingMore;
    const std::string errPrimary = state_ == PageState::Degraded
                                       ? (hasPageError_ ? pageError_.primary
                                                        : std::string("池工具不可用"))
                                       : cur.errorText;
    const ListErrorParts errParts = splitListErrorParts(errPrimary, cur.errorReason);
    ls.errorText = errParts.title;
    ls.errorReason = errParts.reason;
    ls.emptyTitle = listEmptyTitle(cur);
    ls.queryActive = hasActiveListQuery(cur) && cur.rows.empty();
    ls.echoText = ls.queryActive ? echoTextFromState() : std::string();
    ls.rows = cur.rows;
    ls.total = cur.total;
    ls.hasMore = cur.hasMore;
    ls.searchPending = cur.searchPending;
    ls.searchStatus = cur.searchStatus;
    ls.loadMoreError = cur.loadMoreError;
    ls.scrollOffset = cur.scrollOffset;
    ls.sortLabel = listSortLabel(cur);
    ls.loadedCountText = loadedCountText(cur);
    ls.allLoadedText = allLoadedText(cur);
    ls.selectedId = cur.selectedId;
    ls.searching = !cur.keyword.empty();
    ls.spin = static_cast<float>(nowMs() % 800) * (6.2831853f / 800.0f);
    if (state_ == PageState::Degraded) {
        ls.ready = false;
        ls.loading = false;
        ls.rows.clear();
        ls.queryActive = false;
        ls.searchPending = false;
    }
    ListCallbacks lcb;
    lcb.onSelect = [this](int64_t id) {
        if (!rowsClickable(views_[viewKind_])) return;
        if (viewKind_ == 0) {
            openDetail(id);
            return;
        }
        if (viewKind_ == 1) {
            detail_ = DetailViewState{};
            detail_.hasSelection = true;
            detail_.originEntryId = id;
            detail_.loading = true;
            Job job;
            job.kind = 2;
            job.seq = ++detailSeq_;
            job.id = id;
            job.args = docGetArgs(id);
            enqueue(std::move(job));
            return;
        }
        for (const auto& r : views_[2].rows) {
            if (r.id != id) continue;
            detail_ = DetailViewState{};
            detail_.hasSelection = true;
            ProjectedClue c;
            c.id = r.id;
            c.domain = r.domain;
            c.fact = r.fact;
            c.subject = r.subject;
            c.isCurrent = r.isCurrent;
            c.supersededBy = r.supersededBy;
            openClueSub(c);
            return;
        }
    };
    lcb.onScroll = [this](float v) { views_[viewKind_].scrollOffset = v; };
    lcb.onRetrySearch = [this] { dispatchSearch(indexView(viewKind_)); };
    lcb.onLoadMore = [this] {
        ViewListState& s = views_[viewKind_];
        if (s.kind == PoolViewKind::Entries && s.hasMore && !s.loadingMore)
            loadView(PoolViewKind::Entries, true);
    };
    lcb.onRetryMore = [this] { loadView(indexView(viewKind_), true); };
    lcb.onHoverTip = [this](const std::string& id, bool on) { onTipHover(id, on); };
    lcb.onTipAnchor = [this](const std::string& id, const std::string& text, float px, float py,
                             int lines) { onTipAnchor(id, text, px, py, lines); };
    lcb.hoverTipSource = hoverTipSource_;
    lcb.onClear = [this] {
        ViewListState& s = views_[viewKind_];
        s.keyword.clear();
        s.entryFilters = EntryFilters{};
        s.docFilters = DocFilters{};
        s.clueFilters = ClueFilters{};
        ownerDraft_.clear();
        filtersChanged(s);
        dispatchSearch(indexView(viewKind_));
    };
    lcb.onAddEntry = [this] {
        if (state_ == PageState::Ready) openDialog();
    };
    tipText_.clear();
    composeListView(ui, t, 0.0f, bodyY, listW, m.contentH, ls, lcb, reduceMotion);
    composeDetail(ui, t, listW + 1.0f, bodyY, detailW, m.contentH);
    if (hoverTipSource_ == "pool.filter.owner" && viewKind_ == 0) {
        const FilterRowWidths& fw = m.filter;
        const float ox = kFilterPadX + fw.pool + kFilterGap + fw.status + kFilterGroupGap +
                         fw.iteration + kFilterGap + fw.priority + kFilterGroupGap;
        tipText_ = "精确匹配：输入完整负责人姓名才命中，半名、模糊词不命中";
        tipX_ = ox + fw.owner * 0.5f;
        tipY_ = kHeaderAH + kHeaderBH + kHeaderCH - 6.0f;
        tipMaxLines_ = 2;
    } else if (hoverTipSource_.rfind("pool.filter.", 0) == 0 && !filterTipText_.empty()) {
        // 超长筛选值/字号放大时悬停回显全名
        tipText_ = filterTipText_;
        tipX_ = filterTipX_;
        tipY_ = filterTipY_;
        tipMaxLines_ = 1;
    }
    // 弹层已关时清掉滞留的副行提示源（选项被点击后元素即销毁，不会收到 onHover(false)）
    if (hoverTipSource_.rfind("pool.filter.", 0) == 0 &&
        hoverTipSource_.find(".option.") != std::string::npos &&
        (openFilter_.empty() || hoverTipSource_.rfind(openFilter_ + ".option.", 0) != 0)) {
        hoverTipSource_.clear();
    }
    if (!hoverTipSource_.empty() && !tipText_.empty()) {
        components::tooltip(ui, "pool.hover.tip")
            .theme(core::theme::componentTokens(t))
            .source(hoverTipSource_)
            .value(tipText_)
            .anchor(tipX_, tipY_)
            .bounds(pageW, pageH)
            .minWidth(160.0f)
            .maxWidth(std::min(560.0f, pageW * 0.6f))
            .maxLines(tipMaxLines_)
            // 高于筛选弹层子树（options 60 / option 61）、低于 dialog 70：弹层开时副行提示不被遮挡
            .zIndex(62)
            .build();
    }
    if (dialogOpen_) {
        DialogRenderModel dm;
        dm.form = form_;
        dm.iterBar = iterBar_;
        dm.error = formError_;
        dm.hasError = hasFormError_;
        DialogCallbacks dcb;
        dcb.onPool = [this](const std::string& v) { onFormPoolChange(v); };
        dcb.onPriority = [this](const std::string& v) { onFormPriorityChange(v); };
        dcb.onTitle = [this](const std::string& v) { onFormTitleChange(v); };
        dcb.onOwner = [this](const std::string& v) { onFormOwnerChange(v); };
        dcb.onDetail = [this](const std::string& v) { onFormDetailChange(v); };
        dcb.onSubmit = [this] { submitForm(); };
        dcb.onCancel = [this] { closeDialog(); };
        dcb.onCloseError = [this] { closeFormError(); };
        dcb.onErrorAction = [this] { clickFormErrorAction(); };
        composeDialog(ui, t, pageW, pageH, m.dialogW, dm, dcb);
    }
}

void PoolPage::onTipHover(const std::string& id, bool on) {
    if (on) hoverTipSource_ = id;
    else if (hoverTipSource_ == id) hoverTipSource_.clear();
}

void PoolPage::onTipAnchor(const std::string& id, const std::string& text, float px, float py,
                           int lines) {
    if (hoverTipSource_.empty() || id != hoverTipSource_) return;
    tipText_ = text;
    tipX_ = px;
    tipY_ = py;
    tipMaxLines_ = lines;
}

void PoolPage::composeDetail(eui::Ui& ui, const core::theme::Tokens& t, float x, float y, float w,
                             float h) {
    static const DetailViewState kEmptyDetail{};
    const DetailViewState& st = (state_ == PageState::Degraded) ? kEmptyDetail : detail_;
    DetailCallbacks cb;
    cb.onBack = [this] {
        if (!detail_.subStack.empty()) {
            popSubFrame(detail_);
            return;
        }
        if (detail_.subKind != DetailSubKind::None) {
            if (detail_.originEntryId == 0) {
                // 来源线索页签（无条目）：返回即回线索列表，不留 #0 空白详情
                detail_ = DetailViewState{};
                return;
            }
            detail_.subKind = DetailSubKind::None;
            detail_.loading = false;
            return;
        }
        detail_ = DetailViewState{};
        views_[viewKind_].selectedId = 0;
    };
    cb.onToggleSection = [this](int idx) {
        if (idx < 0 || idx > 4) return;
        detail_.expandedMask ^= (1u << idx);
    };
    cb.onToggleStaleClues = [this] { detail_.showStaleClues = !detail_.showStaleClues; };
    cb.onDocClick = [this](int64_t docId) {
        detail_.loading = true;
        Job job;
        job.kind = 2;
        job.seq = ++detailSeq_;
        job.id = docId;
        job.args = docGetArgs(docId);
        enqueue(std::move(job));
    };
    cb.onClueClick = [this](int64_t clueId) {
        const auto& all = detail_.proj.cluesActive;
        const auto& stale = detail_.proj.cluesStale;
        if (const auto* c = findClueById(all, clueId)) openClueSub(*c);
        else if (const auto* c = findClueById(stale, clueId)) openClueSub(*c);
    };
    cb.onSupersedeClick = [this](int64_t src, int64_t target) {
        handleSupersedeClick(src, target);
    };
    cb.onOpenEntry = [this](int64_t needId) { openDetail(needId); };
    cb.onDocScroll = [this](float v) { detail_.docScrollOffset = v; };
    cb.onR1Scroll = [this](float v) { detail_.r1ScrollOffset = v; };
    cb.onRetryDetail = [this] {
        if (detail_.originEntryId > 0) openDetail(detail_.originEntryId);
    };
    cb.onSectionScroll = [this](int idx, float v) {
        if (idx >= 0 && idx < 5) detail_.sectionScrollOffset[idx] = v;
    };
    cb.onHoverTip = [this](const std::string& id, bool on) { onTipHover(id, on); };
    cb.onTipAnchor = [this](const std::string& id, const std::string& text, float px, float py,
                            int lines) { onTipAnchor(id, text, px, py, lines); };
    cb.hoverTipSource = hoverTipSource_;
    composeDetailView(ui, t, x, y, w, h, st, cb);
}


} // namespace module::pool
