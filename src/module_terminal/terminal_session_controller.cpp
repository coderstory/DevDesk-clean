#include "terminal_session_controller.h"

#include <algorithm>
#include <type_traits>
#include <utility>

#include "core/logging.h"
#include "platform/terminal_launch.h"
#include "terminal_settings.h"
#include "terminal_text_util.h"

namespace terminal {

void SessionController::setBackend(platform::TerminalBackend* backend) { backend_ = backend; }

void SessionController::setOutputWake(std::function<void()> wake) {
    outputWake_ = std::move(wake);
    for (Session& s : sessions_) {
        if (s.handle) s.handle->setOutputNotify(outputWake_);
    }
}

bool SessionController::outputNotifyAvailable() const {
    for (const Session& s : sessions_) {
        if (s.handle && s.handle->supportsOutputNotify()) return true;
    }
    return false;
}

core::Result<std::unique_ptr<platform::TerminalSessionHandle>> SessionController::spawnHandle_(
    const std::string& shell, const std::string& workDirIn, int rows, int cols,
    const std::atomic<bool>* cancel) {
    using HandleResult = core::Result<std::unique_ptr<platform::TerminalSessionHandle>>;
    // 可用性前置检查（need:127 技术卡 v2 决策 6）：OS<1809 无 ConPTY → 失败文案进
    // Failed 覆盖卡（复用既有 UI 形态）
    if (backend_ == nullptr) {
        return HandleResult::fail(core::ErrorCode::Internal, "终端后端未初始化");
    }
    if (!backend_->available()) {
        return HandleResult::fail(core::ErrorCode::NotImplemented,
                                  backend_->unavailableReason() != nullptr
                                      ? backend_->unavailableReason()
                                      : "终端不可用");
    }
    // shell/workDir 空 = 后端默认（mac：决策 6 四段链；win：pwsh→powershell→COMSPEC）；
    // 非空 = 设置面板/网页选值。PRD P-14：非空不可用目录 → 启动失败（不再静默回退
    // 主目录，用户须能看见「启动目录无效」而不是悄悄跑在别处）。
    const std::string& workDir = workDirIn;
    if (!workDir.empty() && !workDirUsableForSpawn(workDir)) {
        return HandleResult::fail(core::ErrorCode::ValidationError,
                                  "启动目录不存在、不是目录或不可进入: " + workDir);
    }
    // 关闭竞态：可用性检查可能很慢（平台探测），落 spawn 前再确认会话未被关掉，
    // 否则关闭个 Starting 会话仍会在后台拉起一个没人接的子进程。
    if (cancel != nullptr && cancel->load()) {
        return HandleResult::fail(core::ErrorCode::Internal, "会话已关闭");
    }
    return backend_->spawn(shell, {rows > 0 ? rows : 24, cols > 0 ? cols : 80}, workDir);
}

void SessionController::installHandle_(Session& s,
                                       std::unique_ptr<platform::TerminalSessionHandle> handle,
                                       int scrollback) {
    s.handle = std::move(handle);
    s.handle->setScrollbackLimit(scrollback); // need250：新会话按设置分配回滚
    // bug#667：新会话按当前播种态落默认色（OSC 10/11 查询答实际值；未播种不猜）
    if (seeded_) s.handle->setDefaultColors(seedFg_, seedBg_, seedIsDark_);
    // bug249：输出/退出唤醒接线（reader 线程 → requestUiUpdate，非 UI 线程安全路径）
    if (outputWake_) s.handle->setOutputNotify(outputWake_);
    s.state = SessionState::Running;
    s.lastGeneration = -1;
    s.lastFrameRows = 0;   // 新会话首帧不按旧尺寸判 reflow
    s.lastFrameCols = 0;
    s.lastScrollbackCount = s.handle->scrollbackCount(); // 锚定基线：接入前的输出不算增长
    s.lastScrollbackPushed = s.handle->scrollbackTotalPushed();
    s.pendingSpawnId = -1;
    s.spawnCancel.reset();
    s.error.clear();
    s.exitCode = 0;
    LOG_INFO("Terminal: 新会话已启动（终端 " + std::to_string(s.titleNumber) + "，" +
             std::to_string(s.rows > 0 ? s.rows : 24) + "x" +
             std::to_string(s.cols > 0 ? s.cols : 80) + "）");
}

int SessionController::spawnInto_(Session& s) {
    // 同步路径（restartSession / 新建 TAB）；进页走 startSessionAsync 不占 UI 帧
    const std::string& launchDir =
        s.startWorkDir.empty() ? newSessionWorkDir_ : s.startWorkDir;
    if (s.startWorkDir.empty()) s.startWorkDir = launchDir;
    auto result = spawnHandle_(newSessionShell_, launchDir, s.rows, s.cols);
    if (result.isFail()) {
        s.state = SessionState::Failed;
        s.error = result.errorMessage();
        LOG_ERROR("Terminal: spawn 失败: " + s.error);
        return -1;
    }
    installHandle_(s, std::move(result.value()), newSessionScrollback_);
    return 0;
}

int SessionController::startSession() {
    Session s;
    s.titleNumber = nextTitleNumber_++;
    s.rows = count() > 0 ? sessions_.back().rows : 0;
    s.cols = count() > 0 ? sessions_.back().cols : 0;
    s.startWorkDir = newSessionWorkDir_;
    spawnInto_(s);
    sessions_.push_back(std::move(s));
    activeIndex_ = static_cast<int>(sessions_.size()) - 1;
    return activeIndex_;
}

SessionController::~SessionController() {
    {
        std::lock_guard<std::mutex> lock(spawnMu_);
        spawnStop_ = true;
        spawnQueue_.clear(); // 未执行的建会话请求丢弃（不 spawn 子进程去陪葬）
    }
    spawnCv_.notify_all();
    if (spawnThread_.joinable()) spawnThread_.join();
    spawnOutcomes_.clear(); // 已 spawn 未接入的句柄：析构即 terminate
}

int SessionController::startSessionAsync() { return startSessionAsyncAt(newSessionWorkDir_); }

int SessionController::startSessionAsyncAt(const std::string& workDir) {
    Session s;
    s.titleNumber = nextTitleNumber_++;
    s.rows = count() > 0 ? sessions_.back().rows : 0;
    s.cols = count() > 0 ? sessions_.back().cols : 0;
    s.startWorkDir = workDir;
    s.state = SessionState::Starting;
    s.pendingSpawnId = nextSpawnId_++;
    s.spawnCancel = std::make_shared<std::atomic<bool>>(false);
    SpawnRequest req;
    req.titleNumber = s.titleNumber;
    req.spawnId = s.pendingSpawnId;
    req.shell = newSessionShell_;
    req.workDir = workDir;
    req.rows = s.rows;
    req.cols = s.cols;
    req.cancel = s.spawnCancel;
    // 先占位再派活：empty() 对 Starting 成立，ensureBackend 幂等保持
    sessions_.push_back(std::move(s));
    activeIndex_ = static_cast<int>(sessions_.size()) - 1;
    postSpawn_(std::move(req));
    return activeIndex_;
}

void SessionController::postSpawn_(SpawnRequest req) {
    {
        std::lock_guard<std::mutex> lock(spawnMu_);
        spawnQueue_.push_back(std::move(req));
        if (!spawnThread_.joinable()) {
            spawnThread_ = std::thread([this] { runSpawnLoop_(); });
        }
    }
    spawnCv_.notify_one();
}

void SessionController::runSpawnLoop_() {
    for (;;) {
        SpawnRequest req;
        {
            std::unique_lock<std::mutex> lock(spawnMu_);
            spawnCv_.wait(lock, [this] { return spawnStop_ || !spawnQueue_.empty(); });
            if (spawnStop_) return;
            req = std::move(spawnQueue_.front());
            spawnQueue_.erase(spawnQueue_.begin());
        }
        SpawnOutcome out;
        out.titleNumber = req.titleNumber;
        out.spawnId = req.spawnId;
        auto result = spawnHandle_(req.shell, req.workDir, req.rows, req.cols,
                                   req.cancel.get());
        if (result.isFail()) {
            out.error = result.errorMessage();
        } else {
            out.handle = std::move(result.value());
        }
        {
            std::lock_guard<std::mutex> lock(spawnMu_);
            spawnOutcomes_.push_back(std::move(out));
        }
        // 非 UI 线程 → 请求一帧（bug249 同通道），UI 线程 pollAll 才能收到就绪/失败
        if (outputWake_) outputWake_();
    }
}

void SessionController::drainSpawnOutcomes_() {
    std::vector<SpawnOutcome> ready;
    {
        std::lock_guard<std::mutex> lock(spawnMu_);
        ready.swap(spawnOutcomes_);
    }
    for (SpawnOutcome& out : ready) {
        Session* s = nullptr;
        for (Session& cand : sessions_) {
            if (cand.titleNumber == out.titleNumber) {
                s = &cand;
                break;
            }
        }
        // 建会话期间已关闭 / 已重启：结果直接丢弃（out.handle 析构 → terminate，不留
        // 孤儿进程）。只回填仍等这条 spawnId 的 Starting 会话——否则旧结果会串到重开
        // 的同序号会话或把重启后的 Running 打回 Failed。
        if (s == nullptr || s->state != SessionState::Starting ||
            s->pendingSpawnId != out.spawnId) {
            continue;
        }
        s->pendingSpawnId = -1;
        s->spawnCancel.reset();
        if (!out.handle) {
            s->state = SessionState::Failed;
            s->error = out.error.empty() ? "终端启动失败" : out.error;
            LOG_ERROR("Terminal: 后台建会话失败: " + s->error);
            continue;
        }
        installHandle_(*s, std::move(out.handle), newSessionScrollback_);
        // 骨架期页面已把视口行列写进 Session（无句柄只赋值），此处补一次对齐，
        // 避免句柄停在 spawn 时的默认 24x80
        if (s->rows > 0 && s->cols > 0) {
            auto r = s->handle->resize({s->rows, s->cols});
            if (r.isFail()) LOG_WARN("Terminal: 首次 resize 失败: " + r.errorMessage());
        }
    }
}

void SessionController::closeSession(int index) {
    if (index < 0 || index >= static_cast<int>(sessions_.size())) return;
    const int oldActive = activeIndex_;
    Session& s = sessions_[index];
    // 排队/在飞的建会话请求一并作废：worker 落地前看到取消旗即不再 spawn；仍在队列里
    // 的直接摘除（不拉起子进程去陪葬已关闭的 TAB）。
    if (s.spawnCancel) s.spawnCancel->store(true);
    {
        std::lock_guard<std::mutex> lock(spawnMu_);
        spawnQueue_.erase(std::remove_if(spawnQueue_.begin(), spawnQueue_.end(),
                                         [&s](const SpawnRequest& r) {
                                             return r.titleNumber == s.titleNumber;
                                         }),
                          spawnQueue_.end());
    }
    if (s.handle) s.handle->terminate();
    s.handle.reset();
    sessions_.erase(sessions_.begin() + index);
    if (sessions_.empty()) {
        activeIndex_ = -1;
    } else if (index < oldActive) {
        // 关非激活左邻（P2-2）：焦点会话不变，仅索引随删左移一位
        activeIndex_ = oldActive - 1;
    } else if (index == oldActive) {
        // 关激活：右邻优先激活（关闭位之后左移一位 → min(index, newCount-1)）
        activeIndex_ = std::min(index, static_cast<int>(sessions_.size()) - 1);
    }
    // index > oldActive：关非激活右邻，焦点不动
}

void SessionController::setActive(int index) {
    // 切到某会话 = 已查看，清掉它的 bell 提示
    if (Session* s = at(index); s != nullptr) s->bells = 0;
    if (index < 0 || index >= static_cast<int>(sessions_.size())) return;
    activeIndex_ = index;
}

void SessionController::setSessionTitle(int index, const std::string& title) {
    Session* s = at(index);
    if (s == nullptr || s->title == title) return;
    s->title = title;
    ++titleRevision_;
}

void SessionController::moveSession(int from, int to) {
    const int n = static_cast<int>(sessions_.size());
    if (from < 0 || from >= n || to < 0 || to >= n || from == to) return;
    Session moved = std::move(sessions_[static_cast<size_t>(from)]);
    sessions_.erase(sessions_.begin() + from);
    sessions_.insert(sessions_.begin() + to, std::move(moved));
    if (activeIndex_ == from) {
        activeIndex_ = to;
    } else if (from < activeIndex_ && activeIndex_ <= to) {
        --activeIndex_;
    } else if (to <= activeIndex_ && activeIndex_ < from) {
        ++activeIndex_;
    }
    ++titleRevision_; // 顺序变化 → 页面标题缓存重建
}

void SessionController::restartSession(int index) {
    if (index < 0 || index >= static_cast<int>(sessions_.size())) return;
    Session& s = sessions_[index];
    if (s.state == SessionState::Starting) return; // 建会话排队/在飞中：让原请求落地，禁止双 spawn
    if (s.handle) s.handle->terminate();
    s.handle.reset();
    s.frame = platform::TerminalFrame{};
    s.scrollOffset = 0;      // P3-1：重启=全新输出流，回滚偏移归零
    s.scrollRemainder = 0.0f;
    spawnInto_(s);
}

// need250：shell/目录存成员（仅新会话消费）；回滚即时改既有会话上限（裁最旧）。
// handle 默认空实现（mac 桥）安全无害。
void SessionController::setNewSessionOptions(const std::string& shell,
                                             const std::string& workDir,
                                             int scrollbackLimit) {
    newSessionShell_ = shell;
    newSessionWorkDir_ = workDir;
    newSessionScrollback_ = scrollbackLimit > 0 ? scrollbackLimit : 1000;
    for (Session& s : sessions_) {
        if (s.handle) {
            s.handle->setScrollbackLimit(newSessionScrollback_);
            // 上限收窄会裁旧行但 generation 不变：强制下一帧重读 bundle，
            // 否则 cached count/pushed 与 frame 停在上限变更前（视口 clamp 失效）。
            s.lastGeneration = -1;
        }
    }
}

// bug#667：播种/重播 OSC 10/11 动态默认色。值不变直接回（页面每帧送，幂等）；
// 变化才重播全部既有会话——子进程已改写的按核心 updateTheme 契约存活
//（answer 与渲染同源，宿主换色不撕裂子进程自设色）。
void SessionController::seedDefaultColors(uint32_t fgRGBA, uint32_t bgRGBA, bool isDark) {
    if (seeded_ && seedFg_ == fgRGBA && seedBg_ == bgRGBA && seedIsDark_ == isDark) return;
    seedFg_ = fgRGBA;
    seedBg_ = bgRGBA;
    seedIsDark_ = isDark;
    seeded_ = true;
    for (Session& s : sessions_) {
        if (s.handle) s.handle->setDefaultColors(fgRGBA, bgRGBA, isDark);
    }
}

Session* SessionController::active() { return at(activeIndex_); }
const Session* SessionController::active() const { return at(activeIndex_); }
Session* SessionController::at(int index) {
    if (index < 0 || index >= static_cast<int>(sessions_.size())) return nullptr;
    return &sessions_[index];
}
const Session* SessionController::at(int index) const {
    if (index < 0 || index >= static_cast<int>(sessions_.size())) return nullptr;
    return &sessions_[index];
}

int SessionController::indexOfTitleNumber(int titleNumber) const {
    for (size_t i = 0; i < sessions_.size(); ++i) {
        if (sessions_[i].titleNumber == titleNumber) return static_cast<int>(i);
    }
    return -1;
}

void SessionController::pollAll() {
    drainSpawnOutcomes_(); // bug406：后台建会话结果先接入，本帧即可渲染新会话
    for (size_t si = 0; si < sessions_.size(); ++si) {
        Session& s = sessions_[si];
        if (s.state != SessionState::Running || !s.handle) continue;
        // bell 是边沿量：每次巡检都取，不受「本帧有无新输出」影响
        s.bells += s.handle->takeBells();
        if (static_cast<int>(si) == activeIndex_) s.bells = 0; // 正在看的会话不提示
        // OSC 52 写方向（need#490）：程序发起的剪贴板写入不产生网格 damage（generation
        // 不增），故与 bell 同口径每帧无条件排空——否则 win 侧永不 fallthrough 到 polish。
        // 读方向恒拒（kAllowOsc52Read=false），后端无读取入口。
        std::string copied;
        while (s.handle->takeClipboardWrite(copied)) {
            platform::clipboardCopyText(reinterpret_cast<const uint8_t*>(copied.data()),
                                        static_cast<int32_t>(copied.size()));
        }
        const int gen = s.handle->pendingGeneration();
        if (gen != s.lastGeneration) {
            // 一致性 bundle（接缝 bug 根修）：frame 与回滚行数/累计推入必须同一
            // generation / 同一把锁，分次调用会在两次读之间跨 generation 混源，
            // 大输出时上滚视口出现整块跳行/重复。generation 未变则不重拷网格。
            platform::TerminalReadSnapshot snap;
            if (!s.handle->readSnapshot(snap)) {
                // 后端拒绝（容量溢出/已终止）→ 旧语义：本帧为空帧
                snap.frame = s.handle->poll();
                snap.scrollbackCount = s.handle->scrollbackCount();
                snap.totalPushed = s.handle->scrollbackTotalPushed();
            }
            // P1 回看锚定：回滚增长时把回看视口一起上移（scrollOffset=距底行数），
            // 否则贴着旧行看时新输出会把内容整体顶走；贴底(0)保持跟随。
            // 增量取**累计推入行数**：回滚满上限后 push 与 trim 同帧发生，count 不变，
            // 按 count 增量锚定会失效（用户实测历史内容在视口里下漂）。后端未接
            // totalPushed（恒 0）时回落到 count 增量。
            // reflow/尺寸变化（本帧 rows/cols 与上帧不同）不推入新行，不得平移偏移，
            // 只 clamp——否则「正常 resize」会把历史整块跳走。
            const bool sizeChanged =
                s.lastFrameRows > 0 && s.lastFrameCols > 0 &&
                (snap.frame.rows != s.lastFrameRows || snap.frame.cols != s.lastFrameCols);
            if (!sizeChanged) {
                if (snap.totalPushed > s.lastScrollbackPushed) {
                    const uint64_t grown = snap.totalPushed - s.lastScrollbackPushed;
                    if (s.scrollOffset > 0)
                        s.scrollOffset +=
                            static_cast<int>(std::min<uint64_t>(grown, 0x7fffffff));
                } else if (snap.scrollbackCount > s.lastScrollbackCount && s.scrollOffset > 0) {
                    s.scrollOffset += snap.scrollbackCount - s.lastScrollbackCount;
                }
            }
            s.lastFrameRows = snap.frame.rows;
            s.lastFrameCols = snap.frame.cols;
            s.lastScrollbackCount = snap.scrollbackCount;
            s.lastScrollbackPushed = snap.totalPushed;
            s.scrollOffset = std::clamp(
                s.scrollOffset, 0, std::max(0, snap.scrollbackCount + snap.frame.rows));
            s.lastGeneration = gen;
            s.frame = std::move(snap.frame);
            // P1-1 (#534)：仅在有新输出帧且超过节流间隔时刷新 cwd 缓存，空闲帧零系统调用；
            // 右键菜单等用户显式动作经 activeWorkingDirectory() 按需直读最新值。
            const auto now = std::chrono::steady_clock::now();
            if (s.lastCwdPollAt == std::chrono::steady_clock::time_point{} ||
                std::chrono::duration_cast<std::chrono::milliseconds>(now - s.lastCwdPollAt)
                        .count() >= kCwdPollIntervalMs) {
                s.lastCwdPollAt = now;
                const std::string liveDir = s.handle->workingDirectory();
                if (!liveDir.empty()) s.workDir = liveDir;
            }
            // M2 Task 6：OSC 0/2 标题 → 标签名（空值/未接后端保持原名；改名代数触发页缓存重建）
            // OSC 标题只写 oscTitle：用户改名（title）优先，不能被每帧 OSC 覆盖
            // bug#599：纯状态符轮换（emoji/符号变、文字不变）不采纳——否则 tab 文本闪、
            // 测宽随字形回退漂移、整栏 tab 平移
            const std::string handleTitle = s.handle->title();
            if (!handleTitle.empty() && handleTitle != s.oscTitle &&
                (s.oscTitle.empty() || !titleTextEqual(s.oscTitle, handleTitle))) {
                s.oscTitle = handleTitle;
                if (s.title.empty()) ++titleRevision_; // 展示名实际变化才刷新缓存
            }
        } else {
            // 无新输出：cached bundle 不变，仅收口用户/搜索写入的越界偏移
            s.scrollOffset = std::clamp(
                s.scrollOffset, 0, std::max(0, s.lastScrollbackCount + s.lastFrameRows));
        }
        // 已退出但帧未收割的面（generate 不再变的退出）每帧补收割
        int32_t code = 0;
        if (s.handle->exited(&code)) {
            s.exitCode = code;
            s.state = SessionState::Exited;
            LOG_INFO("Terminal: 终端 " + std::to_string(s.titleNumber) +
                     " 退出，exitCode=" + std::to_string(code));
        }
    }
}

void SessionController::writeToActive(const uint8_t* bytes, int32_t count, bool paste) {
    Session* s = active();
    if (s == nullptr || s->state != SessionState::Running || !s->handle) return;
    auto r = s->handle->write(bytes, count, paste);
    if (r.isFail()) LOG_WARN("Terminal: write 失败: " + r.errorMessage());
}

void SessionController::resizeActive(int rows, int cols) {
    Session* s = active();
    if (s == nullptr || rows <= 0 || cols <= 0) return;
    if (rows == s->rows && cols == s->cols) return;
    s->rows = rows;
    s->cols = cols;
    if (s->handle) {
        auto r = s->handle->resize({rows, cols});
        if (r.isFail()) LOG_WARN("Terminal: resize 失败: " + r.errorMessage());
    }
}

int SessionController::activeScrollbackCount() const {
    const Session* s = active();
    return s && s->handle ? s->handle->scrollbackCount() : 0;
}

bool SessionController::activeScrollbackLine(int index, std::string& out) const {
    const Session* s = active();
    return s && s->handle ? s->handle->scrollbackLine(index, out) : false;
}

bool SessionController::activeScrollbackCells(int index,
                                              std::vector<platform::TerminalCell>& out) const {
    const Session* s = active();
    return s && s->handle ? s->handle->scrollbackCells(index, out) : false;
}

uint64_t SessionController::activeScrollbackTotalPushed() const {
    const Session* s = active();
    return s && s->handle ? s->handle->scrollbackTotalPushed() : 0;
}

int SessionController::activeScrollbackCountCached() const {
    const Session* s = active();
    return s && s->handle ? s->lastScrollbackCount : 0;
}

uint64_t SessionController::activeScrollbackTotalPushedCached() const {
    const Session* s = active();
    return s && s->handle ? s->lastScrollbackPushed : 0;
}

bool SessionController::activeSelectionText(int rowStart, int colStart, int rowEnd, int colEnd,
                                            std::string& out) const {
    const Session* s = active();
    return s && s->handle ? s->handle->selectionText(rowStart, colStart, rowEnd, colEnd, out)
                          : false;
}

std::string SessionController::activeWorkingDirectory() const {
    const Session* s = active();
    if (s == nullptr) return {};
    if (s->handle != nullptr) {
        const std::string live = s->handle->workingDirectory();
        if (!live.empty()) return live;
    }
    if (!s->workDir.empty()) return s->workDir;
    if (!s->startWorkDir.empty()) return s->startWorkDir;
    return platform::terminal::homeDir();
}

bool SessionController::activeMouseReporting() const {
    const Session* s = active();
    return s != nullptr && s->handle != nullptr && s->handle->mouseReporting();
}

bool SessionController::activeAltscreen() const {
    const Session* s = active();
    return s != nullptr && s->handle != nullptr && s->handle->altscreen();
}

void SessionController::mouseMoveActive(int row, int col, bool buttonDown) {
    Session* s = active();
    if (s == nullptr || !s->handle) return;
    s->handle->mouseMove(row, col, buttonDown);
}

void SessionController::mouseButtonActive(int row, int col, int button, bool pressed) {
    Session* s = active();
    if (s == nullptr || !s->handle) return;
    s->handle->mouseButton(row, col, button, pressed);
}

} // namespace terminal
