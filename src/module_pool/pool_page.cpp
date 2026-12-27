#include "pool_page.h"

#include "core/component_theme.h"
#include "core/logging.h"
#include "platform/folder_picker.h"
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
            if (applyListFailure(s, r.seq, errorTextFrom(r, true), r.append) && !r.append &&
                r.cat1 == ErrorCategory::ReadTimeout) {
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
                        clueDomains_.end())
                    clueDomains_.push_back(c.domain);
            }
            for (const auto& c : detail_.proj.cluesStale) {
                if (!c.domain.empty() &&
                    std::find(clueDomains_.begin(), clueDomains_.end(), c.domain) ==
                        clueDomains_.end())
                    clueDomains_.push_back(c.domain);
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
    if (event.action == eui::KeyAction::Press && event.key == eui::InputKey::Escape) {
        if (popoverOpen_) {
            popoverOpen_ = false;
            return true;
        }
        if (!openFilter_.empty()) {
            openFilter_.clear();
            return true;
        }
    }
    return false;
}

void PoolPage::compose(eui::Ui& ui, const eui::Screen& screen) {
    harvestInbox();
    tick();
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
                              const LayoutMetrics& m) {
    ViewListState& s = views_[viewKind_];
    auto dropdown = [&](const std::string& id, const std::string& label, float x, float w,
                        bool selected, const std::vector<std::string>& options,
                        std::function<void(int)> onPick) {
        ui.stack(id).position(x, 6.0f).size(w, 28.0f)
            .accessible(::core::AccessibleRole::Button, label, joinOptions(options))
            .accessibleChecked(selected)
            .onClick([this, id] {
                if (openFilter_ == id) openFilter_.clear();
                else openFilter_ = id;
            })
            .content([&] {
                ui.rect(id + ".bg").position(0.0f, 0.0f).size(w, 28.0f).radius(8.0f)
                    .color(t.colors.surface).border(1.0f, t.colors.borderDefault).build();
                ui.text(id + ".text").position(8.0f, 0.0f).size(w - 16.0f, 28.0f).text(label)
                    .fontSize(core::theme::scaled(12.0f))
                    .verticalAlign(eui::VerticalAlign::Center).wrap(false)
                    .color(selected ? t.colors.primaryText : t.colors.textSecondary).build();
            }).build();
        if (openFilter_ == id) {
            // 选项渲染移到页面根最后绘制（避免被列表覆盖/父高度裁剪不可点）
            openFilterX_ = x;
            openFilterW_ = w;
            openFilterOpts_ = options;
            openFilterPick_ = onPick;
        }
    };
    auto switchBox = [&](const std::string& id, const std::string& label, float x, float w,
                         bool selected, std::function<void()> onToggle) {
        ui.stack(id).position(x, 6.0f).size(w, 28.0f).accessibleChecked(selected)
            .onClick(std::move(onToggle)).content([&] {
                ui.rect(id + ".bg").position(0.0f, 0.0f).size(w, 28.0f).radius(8.0f)
                    .color(selected ? t.colors.primarySoftBg : t.colors.surface)
                    .border(1.0f, t.colors.borderDefault).build();
                ui.text(id + ".text").position(8.0f, 0.0f).size(w - 16.0f, 28.0f).text(label)
                    .fontSize(core::theme::scaled(12.0f))
                    .verticalAlign(eui::VerticalAlign::Center).wrap(false)
                    .color(selected ? t.colors.primaryText : t.colors.textSecondary).build();
            }).build();
    };

    ui.stack("pool.filter").position(0.0f, y).size(currentPageW_, kHeaderCH).content([&] {
        if (viewKind_ == 0) {
            const EntryFilters f = s.entryFilters;
            const FilterRowWidths fw = m.filter;
            float fx = kFilterPadX;
            {
                const std::vector<std::string> opts = {"全部", "需求", "缺陷", "技术债", "临时"};
                static const char* vals[] = {"", "need", "bug", "debt", "temp"};
                int cur = 0;
                for (int i = 0; i < 5; ++i) if (f.pool == vals[i]) cur = i;
                dropdown("pool.filter.pool", "池种：" + opts[static_cast<size_t>(cur)], fx, fw.pool,
                         !f.pool.empty(), opts, [this](int idx) {
                             static const char* v[] = {"", "need", "bug", "debt", "temp"};
                             views_[0].entryFilters.pool = v[idx];
                             if (viewKind_ == 0) applyFilterAndReload();
                         });
                fx += fw.pool + kFilterGap;
            }
            {
                std::vector<std::string> opts = {"全部状态"};
                const auto statuses = entryStatusOptions(f.showAllStatus);
                opts.insert(opts.end(), statuses.begin(), statuses.end());
                std::string label = "状态：打开";
                if (f.showAllStatus && f.status.empty()) label = "全部状态";
                else if (!f.status.empty()) label = "状态：" + f.status;
                else {
                    int cur = 0;
                    for (size_t i = 1; i < opts.size(); ++i) if (opts[i] == f.status) cur = static_cast<int>(i);
                    label = "状态：" + opts[static_cast<size_t>(cur)];
                }
                dropdown("pool.filter.status", label, fx, fw.status,
                         !f.status.empty() || f.showAllStatus, opts, [this, opts](int idx) {
                             views_[0].entryFilters.status =
                                 idx == 0 ? std::string() : opts[static_cast<size_t>(idx)];
                             views_[0].entryFilters.showAllStatus = idx == 0;  // 「全部状态」=显示全部
                             if (viewKind_ == 0) applyFilterAndReload();
                         });
                fx += fw.status + kFilterGap;
            }
            {
                std::vector<std::string> opts = {"全部"};
                opts.insert(opts.end(), iterationNames_.begin(), iterationNames_.end());
                const std::string label = f.iteration == "all" || f.iteration.empty()
                                              ? "迭代：全部"
                                              : ("迭代：" + f.iteration);
                dropdown("pool.filter.iteration", label, fx, fw.iteration,
                         f.iteration != "all" && !f.iteration.empty(), opts, [this](int idx) {
                             views_[0].entryFilters.iteration =
                                 idx == 0 ? "all" : iterationNames_[static_cast<size_t>(idx - 1)];
                             if (viewKind_ == 0) applyFilterAndReload();
                         });
                fx += fw.iteration + kFilterGap;
            }
            {
                const std::vector<std::string> opts = {"全部", "P0", "P1", "P2", "P3"};
                dropdown("pool.filter.priority",
                         "优先级：" + (f.priority.empty() ? std::string("全部") : f.priority), fx,
                         fw.priority, !f.priority.empty(), opts, [this](int idx) {
                             static const char* vals[] = {"", "P0", "P1", "P2", "P3"};
                             views_[0].entryFilters.priority = vals[idx];
                             if (viewKind_ == 0) applyFilterAndReload();
                         });
                fx += fw.priority + kFilterGap;
            }
            {
                const float ow = fw.owner;
                ui.stack("pool.filter.owner").position(fx, 6.0f).size(ow, 28.0f)
                    .accessibleChecked(!ownerDraft_.empty())
                    .accessible(::core::AccessibleRole::TextInput, "负责人·精确", "")
                    .content([&] {
                        components::input(ui, "pool.filter.owner.input")
                            .position(0.0f, 0.0f).size(ow, 28.0f).value(ownerDraft_)
                            // 提示放输入框内（修前放行外 y=30 高 14，超出 kHeaderCH=40 被下层裁半）。
                            .placeholder("精确匹配")
                            .fontSize(core::theme::scaled(12.0f))
                            .theme(core::theme::componentTokens(t))
                            .onChange([this](const std::string& v) { onOwnerInput(v); })
                            .onEnter([this] { applyOwnerNow(); })
                            .build();
                    }).build();
            }
        } else if (viewKind_ == 1) {
            const DocFilters d = s.docFilters;
            const std::vector<std::string> opts = {"全部", "prd", "tech", "audit", "policy"};
            dropdown("pool.filter.docType",
                     "类型：" + (d.type.empty() ? std::string("全部") : d.type), 16.0f, 128.0f,
                     !d.type.empty(), opts, [this](int idx) {
                         static const char* vals[] = {"", "prd", "tech", "audit", "policy"};
                         views_[1].docFilters.type = vals[idx];
                         if (viewKind_ == 1) applyFilterAndReload();
                     });
            switchBox("pool.filter.attachedOnly", d.attachedOnly ? "关联：仅挂条目" : "关联：全部",
                      152.0f, 132.0f, d.attachedOnly, [this] {
                          views_[1].docFilters.attachedOnly = !views_[1].docFilters.attachedOnly;
                          if (viewKind_ == 1) applyFilterAndReload();
                      });
        } else {
            const ClueFilters c = s.clueFilters;
            std::vector<std::string> opts = {"全部"};
            opts.insert(opts.end(), clueDomains_.begin(), clueDomains_.end());
            dropdown("pool.filter.domain",
                     "领域：" + (c.domain.empty() ? std::string("全部") : c.domain), 16.0f, 160.0f,
                     !c.domain.empty(), opts, [this](int idx) {
                         views_[2].clueFilters.domain =
                             idx == 0 ? std::string() : clueDomains_[static_cast<size_t>(idx - 1)];
                         if (viewKind_ == 2) applyFilterAndReload();
                     });
            switchBox("pool.filter.includeStale", "显示已失效", 184.0f, 120.0f, c.includeStale,
                      [this] {
                          views_[2].clueFilters.includeStale = !views_[2].clueFilters.includeStale;
                          if (viewKind_ == 2) applyFilterAndReload();
                      });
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
        if (!f.status.empty() || f.showAllStatus)
            out += " · 状态：" + (f.showAllStatus ? std::string("全部") : f.status);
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
    composeHeader(ui, t, pageW, 0.0f);
    const float by = kHeaderAH;
    ui.stack("pool.tabs").position(0.0f, by).size(pageW, kHeaderBH).content([&] {
        ui.rect("pool.tabs.bg").position(0.0f, 0.0f).size(pageW, kHeaderBH)
            .color(t.colors.background).build();
        const char* labels[] = {"条目", "文档", "线索"};
        const char* ids[] = {"pool.tabs.entries", "pool.tabs.docs", "pool.tabs.clues"};
        for (int i = 0; i < 3; ++i) {
            const float tx = 16.0f + static_cast<float>(i) * 64.0f;
            const bool active = viewKind_ == i;
            ui.stack(ids[i]).position(tx, 8.0f).size(56.0f, 28.0f)
                .onClick([this, i] {
                    const std::string prevKeyword = views_[viewKind_].keyword;
                    viewKind_ = i;
                    openFilter_.clear();
                    // 检索词跨视图共享（PR-07：条目输入后切文档走 doc_search、线索走 attachments）
                    const bool inherited = views_[i].keyword.empty() && !prevKeyword.empty();
                    if (inherited) keywordChanged(views_[i], prevKeyword);
                    // 目标页签加载中（如负责人防抖在别页签到期清了条目视图）也要重取；
                    // 在途请求不重派
                    if (viewTabNeedsFetch(viewLoaded_[i], !views_[i].keyword.empty(),
                                          views_[i].loading, views_[i].refetchNeeded)) {
                        dispatchSearch(indexView(i));
                    }
                })
                .content([&] {
                    ui.text(std::string(ids[i]) + ".text").position(0.0f, 0.0f).size(56.0f, 28.0f)
                        .text(labels[i]).fontSize(core::theme::scaled(13.0f))
                        .fontWeight(active ? 600 : 400)
                        .horizontalAlign(eui::HorizontalAlign::Center)
                        .verticalAlign(eui::VerticalAlign::Center)
                        .color(active ? t.colors.primaryText : t.colors.textSecondary).build();
                }).build();
        }
        const float searchW = std::min(m.searchW, pageW - 300.0f);
        const float sx = pageW - 16.0f - searchW;
        ViewListState& cur = views_[viewKind_];
        components::input(ui, "pool.header.searchInput")
            .position(sx, 7.0f).size(searchW, 30.0f).value(cur.keyword).placeholder("检索…")
            .fontSize(core::theme::scaled(12.0f)).theme(core::theme::componentTokens(t))
            .onChange([this](const std::string& v) { onSearchInput(v); })
            .onEnter([this] {
                debounceCancel(searchDeb_);
                dispatchSearch(indexView(viewKind_));
            })
            .build();
        ui.stack("pool.search.status").position(sx - 78.0f, 12.0f).size(72.0f, 20.0f)
            .content([&] {
                ui.text("pool.search.status.text").position(0.0f, 0.0f).size(72.0f, 20.0f)
                    .text(searchStatusText(cur))
                    .fontSize(core::theme::scaled(11.0f))
                    .horizontalAlign(eui::HorizontalAlign::Right)
                    .verticalAlign(eui::VerticalAlign::Center)
                    .color(t.colors.textTertiary).build();
            }).build();
        if (cur.searchPending || cur.loading) {
            // 在途 spinner：相位由 nowMs() 推导（不新增成员）；onTimer 空转仅驱动重排
            //（EUI 无原生循环动画，计时器需非空回调才推进）
            const float spin =
                static_cast<float>(nowMs() % 1000) * 0.0062831853f;  // 1s/圈
            // 状态文字占 sx-78..sx-6，spinner 贴其左侧（间隔 4）、tabs 行高内垂直居中
            ui.stack("pool.header.busyIndicator")
                .position(sx - 78.0f - 18.0f, (kHeaderBH - 14.0f) * 0.5f).size(14.0f, 14.0f)
                .content([&] {
                    ui.text("pool.header.busyIndicator.spin")
                        .position(0.0f, 0.0f).size(14.0f, 14.0f)
                        .icon(0xF110)  // fa-spinner
                        .fontSize(core::theme::scaled(12.0f))
                        .horizontalAlign(eui::HorizontalAlign::Center)
                        .verticalAlign(eui::VerticalAlign::Center)
                        .color(t.colors.primary)
                        .transformOrigin(0.5f, 0.5f)
                        .rotate(spin)
                        .transition(0.08f, core::Ease::Linear)
                        .animate(core::AnimProperty::Transform)
                        .onTimer(0.08f, [] {})
                        .build();
                }).build();
        }
    }).build();

    composeFilters(ui, t, pageW, by + kHeaderBH, m);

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
    ls.errorText = state_ == PageState::Degraded
                       ? (hasPageError_ ? pageError_.primary : std::string("池工具不可用"))
                       : cur.errorText;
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
    tipText_.clear();
    composeListView(ui, t, 0.0f, bodyY, listW, m.contentH, ls, lcb);
    composeDetail(ui, t, listW + 1.0f, bodyY, detailW, m.contentH);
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
            .zIndex(50)
            .build();
    }
    if (!openFilter_.empty() && !openFilterOpts_.empty()) {
        const float optH = 28.0f;
        const float oy = kHeaderAH + kHeaderBH + kHeaderCH + 38.0f;
        ui.stack(openFilter_ + ".options").position(openFilterX_, oy).zIndex(60)
            .size(openFilterW_, optH * static_cast<float>(openFilterOpts_.size())).content([&] {
                for (size_t i = 0; i < openFilterOpts_.size(); ++i) {
                    const std::string oid = openFilter_ + ".option." + std::to_string(i);
                    ui.stack(oid).position(0.0f, optH * static_cast<float>(i))
                        .size(openFilterW_, optH).zIndex(61)
                        .onClick([this, i] {
                            const auto pick = openFilterPick_;
                            openFilter_.clear();
                            if (pick) pick(static_cast<int>(i));
                        })
                        .content([&] {
                            ui.rect(oid + ".bg").position(0.0f, 0.0f).size(openFilterW_, optH)
                                .color(t.colors.surfaceElevated).build();
                            ui.text(oid + ".text").position(8.0f, 0.0f)
                                .size(openFilterW_ - 16.0f, optH)
                                .text(openFilterOpts_[i]).fontSize(core::theme::scaled(12.0f))
                                .verticalAlign(eui::VerticalAlign::Center).wrap(false)
                                .color(t.colors.textPrimary).build();
                        }).build();
                }
            }).build();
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