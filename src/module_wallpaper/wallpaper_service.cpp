#include "wallpaper_service.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <random>
#include <system_error>
#include <utility>

#include "core/logging.h"
#include "module_wallpaper/core/availability.h"
#include "module_wallpaper/core/folder_policy.h"
#include "module_wallpaper/core/importer.h"  // makeSignature（need356 删除前算墓碑签名）
#include "module_wallpaper/core/presentation.h"
#include "module_wallpaper/platform/image_probe.h"
#include "module_wallpaper/platform/importer_macos.h"
#include "module_wallpaper/platform/mpv_player.h"

namespace module::wallpaper {

namespace {
// 契约：与 scanImageLibrary 的扩展名白名单同口径（大小写不敏感）。
// 轮换池条目本身来自两类扫描器，此判定只用于装载时区分「静图 / 视频」语义。
bool isImageFilePath(const std::string& path) {
    std::string extension = std::filesystem::path(path).extension().string();
    if (!extension.empty() && extension.front() == '.') extension.erase(extension.begin());
    for (char& ch : extension) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return extension == "jpg" || extension == "jpeg" || extension == "png" ||
           extension == "webp" || extension == "heic";
}
} // namespace

WallpaperService::WallpaperService()
    : player_(std::make_unique<NullPlayerBackend>()),
      host_(createWallpaperHost()),
      settingsPath_(wallpaperSettingsPath().string()),
      yieldWatchers_(createYieldWatchers()),
      // 随机模式按当前时间 + random_device 播种：默认种子会让每次启动的「随机」顺序完全相同。
      rotation_(static_cast<std::uint32_t>(
          std::random_device{}() ^
          static_cast<unsigned>(
              std::chrono::steady_clock::now().time_since_epoch().count()))),
      // 删除动作默认直连平台能力；测试注入假 mover（need356）。
      trashMover_(&platform::file_trash::moveToTrash),
      // debt#276：默认走平台探测（macOS 真探；其它平台 stub 恒 false = 不提示）。
      fdaProbe_(&importer::detectFullDiskAccessBroken) {}

WallpaperService::~WallpaperService() {
    stop();
}

RotationClock::time_point WallpaperService::nowLocked() const {
    return clock_ ? clock_() : RotationClock::now();
}

std::string WallpaperService::currentFolderLocked() const {
    return folderForKind(settings_, settings_.kind);
}

void WallpaperService::start() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (started_) return;
        stopRequested_.store(false);
        scanRequested_.store(false);
        settings_ = sanitizeWallpaperSettings(loadWallpaperSettings(settingsPath_));

        snapshot_.kind = settings_.kind;
        snapshot_.mode = settings_.mode;
        snapshot_.rotationIntervalSec = settings_.rotationIntervalSec;
        snapshot_.rate = settings_.rate;
        snapshot_.volume = settings_.volume;
        snapshot_.muted = settings_.muted;
        snapshot_.pauseOnBattery = settings_.pauseOnBattery;
        snapshot_.videoMemCache = settings_.videoMemCache;
        snapshot_.imageMinPixels = settings_.imageMinPixels;
        snapshot_.imageFit = settings_.imageFit;
        snapshot_.folderPath = currentFolderLocked();
        snapshot_.paused = false;
        snapshot_.manualPaused = false;
        snapshot_.systemHolds = 0;
        snapshot_.scanning = false;
        snapshot_.hitEntryCap = false;
        // 重新启用模块 = 从干净运行时态开始：计数/让路锚点不跨 start-stop 残留。
        snapshot_.availability = Availability::FolderUnconfigured;
        snapshot_.videoCount = 0;
        snapshot_.imageTotal = 0;
        snapshot_.imagePassing = 0;
        snapshot_.imageFiltered = 0;
        arbiter_ = HoldArbiter{};
        errorStreak_ = 0;  // 失败计数不跨 start-stop 残留
        // bug#634：FDA 探测从启动期移到「从花見导入…」动作入口（checkFdaAlert）——
        // 未用花見的用户不该被无关的权限警告拦在首屏。start-stop 重入仍清残留提示位。
        snapshot_.fdaAlert = false;

        rotation_.setMode(settings_.mode);
        rotation_.setIntervalSec(settings_.rotationIntervalSec, nowLocked());
        arbiter_.setPauseOnBattery(settings_.pauseOnBattery);
        snapshot_.playbackError.clear();
        hostStarted_ = false;
        playerRunning_ = false;
        // 生产装配：真实播放器 + WorkerW 宿主；测试注入播放器时不碰桌面。
        if (!testPlayerInjected_) {
            std::lock_guard<std::mutex> playerLock(playerMu_);
            player_ = createMpvPlayer();
        }
        applySettingsToPlayerLocked();
        // 宿主启动条件：生产装配（未注入播放器）走真宿主；测试显式注入假宿主时也
        // 启动（只记 show/hide 次数，不碰桌面）。都没有 = 无宿主可用。
        if (!testPlayerInjected_ || testHostInjected_) {
            std::string error;
            if (host_ != nullptr && host_->start(&error)) {
                hostStarted_ = true;
            } else {
                snapshot_.playbackError =
                    error.empty() ? "壁纸宿主启动失败" : error;
                LOG_WARN("壁纸: " + snapshot_.playbackError);
            }
            // 契约 §9.1：宿主就绪 → mpv 以 videoChild 为 --wid 启动（尚不装载）。
            if (hostStarted_) ensurePlayerStartedLocked();
        }
        // 让路 watcher 接线：真装配（生产 watcher）或显式注入假 watcher（测试装配）
        // 都启动；测试装配 + 平台默认 watcher 不启动——单测不得碰真会话/真电源。
        if ((!testPlayerInjected_ || testWatcherInjected_) && yieldWatchers_ != nullptr) {
            yieldWatchers_->setHoldCallback(
                [this](HoldReason reason, bool active) { applySystemReason(reason, active); });
            yieldWatchers_->setDisplayChangedCallback(
                [this] { handleDisplayChanged(); });
            std::string watcherError;
            if (!yieldWatchers_->start(&watcherError)) {
                // 非致命：watcher 缺席只失去自动让路，不影响播放主链路。
                LOG_WARN("壁纸: 让路 watcher 启动失败: " +
                         (watcherError.empty() ? std::string("未知原因") : watcherError));
            }
        }
        started_ = true;
    }

    try {
        if (!tickThread_.joinable()) {
            tickThread_ = std::thread(&WallpaperService::tickLoop, this);
        }
    } catch (const std::system_error& error) {
        LOG_ERROR(std::string("壁纸服务: 计时线程创建失败: ") + error.what());
    }
    try {
        if (!scanThread_.joinable()) {
            scanThread_ = std::thread(&WallpaperService::scanLoop, this);
        }
    } catch (const std::system_error& error) {
        LOG_ERROR(std::string("壁纸服务: 扫描线程创建失败: ") + error.what());
        // 线程没起来时不能让快照永远停在「扫描中」；requestScanLocked 也会按 joinable 兜底。
        std::lock_guard<std::mutex> lock(mu_);
        snapshot_.scanning = false;
        scanningGeneration_ = 0;
    }

    {
        std::lock_guard<std::mutex> lock(mu_);
        requestScanLocked();
    }
    LOG_INFO("壁纸服务已启动");
}

void WallpaperService::stop() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        // 早退必须覆盖全部线程成员：漏一个就可能在析构时留下 joinable thread
        // 触发 terminate（bug358）。
        if (!started_ && !scanThread_.joinable() && !tickThread_.joinable() &&
            !importThread_.joinable() && !deleteThread_.joinable()) {
            return;
        }
        // 固定顺序（契约 §9.6）：保存续播 → player.stop → host.stop → join 服务线程。
        if (started_) saveResumeLocked();
        started_ = false;
        stopRequested_.store(true);
        scanRequested_.store(false);
        // 使在飞扫描结果失效：否则它可能在 host.stop 之后才把结果 apply 回来。
        scanGeneration_.fetch_add(1, std::memory_order_relaxed);
        snapshot_.scanning = false;
        scanningGeneration_ = 0;
        stopPlaybackLocked();
        // hostStarted_ 与 started_ 同一纪律：只在 mu_ 内写——在飞 tick/scan 持
        // mu_ 读此位，锁外写是数据竞争（审计 F-2）。
        hostStarted_ = false;
    }
    if (host_ != nullptr) host_->stop();
    // watcher 停在此处（mu_ 已释放）：事件回调可能与 stop 并发（回调阻塞在 mu_ 上），
    // 先放锁再 join 回调线程，否则自锁；回调体内 started_ 检查保证晚到事件安全 no-op。
    if (yieldWatchers_ != nullptr) yieldWatchers_->stop();
    scanWaitCv_.notify_all();
    tickWaitCv_.notify_all();
    if (scanThread_.joinable()) scanThread_.join();
    if (tickThread_.joinable()) tickThread_.join();
    // 导入线程可能正在跑（几十个视频的拷贝是分钟级）：置取消位后 join，
    // 与扫描线程同纪律——stop() 返回时不得留后台线程碰已销毁的 this。
    // 取消在候选之间生效（runHanamiImport 逐候选检查），退出至多等一个文件拷完。
    importCancel_.store(true);
    if (importThread_.joinable()) importThread_.join();
    // 删除线程（need356）：移废纸篓可能秒级（跨卷/大文件），stop() 返回前必须收尸。
    if (deleteThread_.joinable()) deleteThread_.join();
    LOG_INFO("壁纸服务已停止");
}

bool WallpaperService::isRunning() const {
    std::lock_guard<std::mutex> lock(mu_);
    return started_;  // 与 hostStarted_ 同纪律：只在 mu_ 内读写（见 stop 内注释）
}

WallpaperSnapshot WallpaperService::snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    WallpaperSnapshot out = snapshot_;
    const RotationClock::time_point now = nowLocked();

    out.kind = settings_.kind;
    out.folderPath = currentFolderLocked();
    out.mode = settings_.mode;
    out.rotationIntervalSec = settings_.rotationIntervalSec;
    out.rate = settings_.rate;
    out.volume = settings_.volume;
    out.muted = settings_.muted;
    out.pauseOnBattery = settings_.pauseOnBattery;
    out.videoMemCache = settings_.videoMemCache;
    out.imageMinPixels = settings_.imageMinPixels;
    out.imageFit = settings_.imageFit;

    out.paused = arbiter_.held();
    out.manualPaused = arbiter_.manuallyPaused();
    out.systemHolds = arbiter_.systemHolds() & kSystemHoldMask();
    out.secondsUntilRotation = rotation_.secondsUntilNextRotation(now);
    out.rotationProgress = rotation_.progress(now);
    out.poolCount = static_cast<int>(rotation_.itemCount());
    out.currentItemImage = currentItemImage_;
    // need356：弹窗展示用；仅在可播态给值（空态残留下标不得冒充「当前项」）。
    out.currentItemFileName.clear();
    if (out.availability == Availability::Playing) {
        if (const std::optional<std::string> current = rotation_.currentPath()) {
            out.currentItemFileName = std::filesystem::path(*current).filename().string();
        }
    }

    presentation::StatusInput status;
    status.kind = out.kind;
    status.availability = out.availability;
    status.mode = out.mode;
    status.paused = out.paused;
    status.manualPaused = out.manualPaused;
    status.systemHolds = out.systemHolds;
    status.itemCount = static_cast<int>(rotation_.itemCount());
    status.rotationIntervalSec = out.rotationIntervalSec;
    status.imageItemCount = snapshot_.poolImageCount;
    status.currentItemImage = out.currentItemImage;
    out.modeLabel = presentation::playModeLabel(out.mode, out.kind);
    out.statusTitle = presentation::statusTitle(status);
    out.statusSubtitle = presentation::statusSubtitle(status);
    out.countdownLabel = presentation::countdownLabel(
        out.kind, out.mode, out.paused, out.secondsUntilRotation);
    return out;
}

void WallpaperService::setKind(WallpaperKind kind) {
    std::lock_guard<std::mutex> lock(mu_);
    if (settings_.kind == kind) return;
    settings_.kind = kind;
    snapshot_.kind = kind;
    snapshot_.folderPath = currentFolderLocked();
    // 切换来源 = 新一轮：停当前播放与轮换，再按新目录重新扫描。
    stopPlaybackLocked();
    requestScanLocked();
    persistLocked();
}

void WallpaperService::setMode(PlayMode mode) {
    std::lock_guard<std::mutex> lock(mu_);
    settings_.mode = mode;
    snapshot_.mode = mode;
    rotation_.setMode(mode);
    persistLocked();
}

void WallpaperService::setRotationIntervalSec(int seconds) {
    std::lock_guard<std::mutex> lock(mu_);
    const int snapped = snapRotationIntervalSec(seconds);
    settings_.rotationIntervalSec = snapped;
    snapshot_.rotationIntervalSec = snapped;
    rotation_.setIntervalSec(snapped, nowLocked());
    persistLocked();
}

void WallpaperService::setRate(float rate) {
    std::lock_guard<std::mutex> lock(mu_);
    settings_.rate = rate;
    settings_ = sanitizeWallpaperSettings(settings_);
    snapshot_.rate = settings_.rate;
    {
        std::lock_guard<std::mutex> playerLock(playerMu_);
        if (player_) player_->setRate(settings_.rate);
    }
    persistLocked();
}

void WallpaperService::setVolume(float volume) {
    std::lock_guard<std::mutex> lock(mu_);
    settings_.volume = volume;
    settings_ = sanitizeWallpaperSettings(settings_);
    snapshot_.volume = settings_.volume;
    {
        std::lock_guard<std::mutex> playerLock(playerMu_);
        if (player_) player_->setVolume(settings_.volume);
    }
    persistLocked();
}

void WallpaperService::setMuted(bool muted) {
    std::lock_guard<std::mutex> lock(mu_);
    settings_.muted = muted;
    snapshot_.muted = muted;
    {
        std::lock_guard<std::mutex> playerLock(playerMu_);
        if (player_) player_->setMute(muted);
    }
    persistLocked();
}

void WallpaperService::setPauseOnBattery(bool pauseOnBattery) {
    std::lock_guard<std::mutex> lock(mu_);
    const bool changed = arbiter_.pauseOnBattery() != pauseOnBattery;
    settings_.pauseOnBattery = pauseOnBattery;
    snapshot_.pauseOnBattery = pauseOnBattery;
    arbiter_.setPauseOnBattery(pauseOnBattery);
    if (changed) applyHoldDecisionLocked(nowLocked());
    persistLocked();
}

void WallpaperService::setVideoMemCache(bool videoMemCache) {
    std::lock_guard<std::mutex> lock(mu_);
    const bool changed = settings_.videoMemCache != videoMemCache;
    settings_.videoMemCache = videoMemCache;
    snapshot_.videoMemCache = videoMemCache;
    {
        std::lock_guard<std::mutex> playerLock(playerMu_);
        if (player_) player_->setVideoMemCache(videoMemCache);
    }
    // 即时生效（PRD F4）：重装当前视频项并回到原位置；图片项不受开关影响。
    if (changed && started_ && !currentItemImage_) {
        const std::optional<std::string> current = rotation_.currentPath();
        if (current.has_value() && !isImageFilePath(*current)) {
            const float resumeSeconds = playerPositionLocked();
            loadItemLocked(*current, nowLocked());
            if (resumeSeconds > 0.05f) {
                std::lock_guard<std::mutex> playerLock(playerMu_);
                if (player_) player_->seek(resumeSeconds);
            }
        }
    }
    persistLocked();
}

void WallpaperService::setImageMinPixels(int minPixels) {
    std::lock_guard<std::mutex> lock(mu_);
    settings_.imageMinPixels = minPixels;
    settings_ = sanitizeWallpaperSettings(settings_);
    snapshot_.imageMinPixels = settings_.imageMinPixels;
    if (settings_.kind == WallpaperKind::Image) requestScanLocked();
    persistLocked();
}

void WallpaperService::setImageFit(ImageFit fit) {
    std::lock_guard<std::mutex> lock(mu_);
    settings_.imageFit = fit;
    snapshot_.imageFit = fit;
    {
        // 当场生效：只翻铺法不动图（重解码在主线程是一张卡的可见卡顿）。
        std::lock_guard<std::mutex> playerLock(playerMu_);
        if (player_) player_->setImageFit(fit);
    }
    persistLocked();
}

bool WallpaperService::selectFolder(const std::string& path, std::string* error) {
    const std::string normalized = folder_policy::normalizeFolderPath(path);
    if (normalized.empty()) {
        if (error != nullptr) *error = "目录路径为空";
        return false;
    }
    if (!folder_policy::isAcceptableFolder(normalized)) {
        if (error != nullptr) *error = "目录不存在或不是文件夹: " + normalized;
        return false;
    }

    std::lock_guard<std::mutex> lock(mu_);
    if (settings_.kind == WallpaperKind::Image) {
        settings_.imageFolderPath = normalized;
    } else {
        settings_.sourceFolder = normalized;
    }
    snapshot_.folderPath = normalized;
    requestScanLocked();
    persistLocked();
    return true;
}

void WallpaperService::rescan() {
    std::lock_guard<std::mutex> lock(mu_);
    requestScanLocked();
}

void WallpaperService::toggleManualPause() {
    std::lock_guard<std::mutex> lock(mu_);
    if (!started_) return;
    const float position = playerPositionLocked();
    const bool next = !arbiter_.manuallyPaused();
    if (!arbiter_.setManualPause(next, position)) return;
    applyHoldDecisionLocked(nowLocked());
}

void WallpaperService::next() {
    std::lock_guard<std::mutex> lock(mu_);
    // 只有真实可播时才推进：扫描中/空态下 rotation 仍可能残留上一轮清单，
    // 不挡住会装载不属于当前来源的旧条目。
    if (!started_ || snapshot_.availability != Availability::Playing) return;
    const RotationClock::time_point now = nowLocked();
    const std::optional<std::string> path = rotation_.advanceNow(now);
    if (path.has_value()) loadItemLocked(*path, now, LoadOrigin::ManualOrDelete);
}

// ---------------- 删除当前素材（need356 F-03~F-06）----------------

namespace {
platform::file_trash::TrashFailure toTrashFailure(int outcome) {
    switch (static_cast<WallpaperService::DeleteCurrentOutcome>(outcome)) {
        case WallpaperService::DeleteCurrentOutcome::NotFound:
            return platform::file_trash::TrashFailure::NotFound;
        case WallpaperService::DeleteCurrentOutcome::PermissionDenied:
            return platform::file_trash::TrashFailure::PermissionDenied;
        case WallpaperService::DeleteCurrentOutcome::TrashUnavailable:
            return platform::file_trash::TrashFailure::TrashUnavailable;
        case WallpaperService::DeleteCurrentOutcome::Busy:
            return platform::file_trash::TrashFailure::Busy;
        case WallpaperService::DeleteCurrentOutcome::Deleted:
        case WallpaperService::DeleteCurrentOutcome::NoCurrent:
            break;
    }
    return platform::file_trash::TrashFailure::None;
}

// platform 五档失败 → 服务 outcome（档名一一对应，Deleted/NoCurrent 不经此路）。
WallpaperService::DeleteCurrentOutcome deleteOutcomeFromTrash(
    platform::file_trash::TrashFailure failure) {
    switch (failure) {
        case platform::file_trash::TrashFailure::NotFound:
            return WallpaperService::DeleteCurrentOutcome::NotFound;
        case platform::file_trash::TrashFailure::PermissionDenied:
            return WallpaperService::DeleteCurrentOutcome::PermissionDenied;
        case platform::file_trash::TrashFailure::TrashUnavailable:
            return WallpaperService::DeleteCurrentOutcome::TrashUnavailable;
        case platform::file_trash::TrashFailure::Busy:
            return WallpaperService::DeleteCurrentOutcome::Busy;
        case platform::file_trash::TrashFailure::None:
            break;
    }
    return WallpaperService::DeleteCurrentOutcome::Deleted;
}
}  // namespace

void WallpaperService::setTrashMoverForTest(TrashMover mover) {
    std::lock_guard<std::mutex> lock(mu_);
    trashMover_ = std::move(mover);
}

void WallpaperService::setDeleteResultHandler(DeleteResultHandler handler) {
    std::lock_guard<std::mutex> lock(mu_);
    deleteResultHandler_ = std::move(handler);
}

bool WallpaperService::waitDeleteIdleForTest(int timeoutMs) {
    if (!deleteThread_.joinable()) return true;
    // 有界等待：轮询结果位（线程函数退出时必然已写该位）。
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (lastDeleteOutcome_.load(std::memory_order_acquire) >= 0) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

WallpaperService::DeleteCurrentOutcome WallpaperService::deleteCurrentItem() {
    std::string fileName;
    return deleteCurrentItem(&fileName);
}

WallpaperService::DeleteCurrentOutcome WallpaperService::deleteCurrentItem(
    std::string* outFileName) {
    std::string path;
    int poolCount = 0;
    TrashMover moverCopy;
    {
        std::lock_guard<std::mutex> lock(mu_);
        // P0：无当前可删项 → 静默 NoCurrent（不投失败 toast）。
        // scanning 一并拦：这是最终防线上的一致口径（与托盘/弹窗 provider 同判据），
        // 重扫窗口里 availability 与 rotation_ 都是旧值，此时推进轮换会删错项。
        if (!started_ || snapshot_.scanning ||
            snapshot_.availability != Availability::Playing) {
            return DeleteCurrentOutcome::NoCurrent;
        }
        const std::optional<std::string> current = rotation_.currentPath();
        if (!current.has_value()) {
            return DeleteCurrentOutcome::NoCurrent;
        }
        path = *current;
        poolCount = static_cast<int>(rotation_.itemCount());
        // mover 拷到局部：setter 持 mu_ 写、P3 锁外读，直读成员是数据竞争。
        moverCopy = trashMover_;
    }
    const std::string fileName = std::filesystem::path(path).filename().string();
    if (outFileName != nullptr) *outFileName = fileName;

    // P1：锁外算墓碑签名（移走后源文件不存在，stat 不到大小；签名只用文件名+字节大小）。
    long long byteSize = 0;
    {
        std::error_code sizeError;
        const auto size = std::filesystem::file_size(path, sizeError);
        if (sizeError) {
            // 区分两种失败，别一律报「已被移动」：
            //   ① 文件确实没了（ENOENT）→ NotFound（弹窗期间被外部删掉/移走）；
            //   ② 其它（EACCES/IO）→ PermissionDenied（文案是「没有权限」，
            //      误导成「被移动」会让用户白找一遍）。
            if (sizeError == std::errc::no_such_file_or_directory ||
                sizeError == std::errc::not_a_directory) {
                return DeleteCurrentOutcome::NotFound;
            }
            return DeleteCurrentOutcome::PermissionDenied;
        }
        byteSize = static_cast<long long>(size);
    }
    const std::string signature = importer::makeSignature(fileName, byteSize);

    // P2：先切走/停播，释放播放器对文件的独占（Windows 上移废纸篓成功的前提）。
    const RotationClock::time_point now = nowLocked();
    const bool keepPlaying = poolCount >= 2;
    {
        std::lock_guard<std::mutex> lock(mu_);
        // P0→P2 之间存在释放锁的窗口，tick 线程（250ms 一拍）或用户「下一个」可能已经
        // 把当前项推走。此时按 P0 记下的 path 继续删 = 删错文件（用户确认的是 A，
        // 实际删 B），且失败回滚会把已进废纸篓的路径重新装载。故在锁内复核一次：
        // 当前项已不是 path 就放弃本次删除（静默 NoCurrent，宁可不删也不能删错）。
        const std::optional<std::string> stillCurrent = rotation_.currentPath();
        if (!stillCurrent.has_value() || *stillCurrent != path) {
            return DeleteCurrentOutcome::NoCurrent;
        }
        if (keepPlaying) {
            const std::optional<std::string> next = rotation_.advanceNow(now);
            if (next.has_value()) {
                loadItemLocked(*next, now);
            }
        } else {
            stopPlaybackLocked();  // 内含 rotation_.setItems({}) + 停播放器 + 藏宿主
            snapshot_.availability = Availability::NoPlayableVideos;
        }
    }

    // P3：锁外移废纸篓（注入假 mover 时测试不碰真实废纸篓）。
    // mover 在 P0 锁内已拷到局部（moverCopy）——std::function 的写侧持 mu_，
    // 锁外直读成员是数据竞争。
    platform::file_trash::TrashOutcome outcome;
    if (moverCopy) {
        outcome = moverCopy(path);
    } else {
        outcome.failure = platform::file_trash::TrashFailure::TrashUnavailable;
    }

    if (outcome.ok()) {
        // P4a 成功：写墓碑（best effort，锁外，忽略返回值）→ 重扫刷新计数（F-05）。
        importer::recordDeletedSignature(signature);
        {
            std::lock_guard<std::mutex> lock(mu_);
            // 立即从轮换清单剔除：重扫是异步的（毫秒级但非同步），中间 250ms tick
            // 或用户「下一个」可能把刚删掉的路径重新装载回来（桌面黑屏）。
            rotation_.dropItem(path);
            requestScanLocked();
        }
        return DeleteCurrentOutcome::Deleted;
    }

    // P4b 失败：回滚原项（不切下一个，F-04）。
    {
        std::lock_guard<std::mutex> lock(mu_);
        // 重取时间点：P3 移废纸篓是秒级 IO（跨卷/大文件），用 P2 时刻的 now 会把
        // nextFireAt_ 算成已过期 → 回滚成功瞬间立刻触发下一次轮换，用户看不到
        // 「停在原项」。
        const RotationClock::time_point rollbackNow = nowLocked();
        if (keepPlaying) {
            if (rotation_.focusPath(path, rollbackNow)) {
                loadItemLocked(path, rollbackNow);
            }
        } else {
            // 池==1：P2 走过 stopPlaybackLocked()，它把宿主藏了（桌面壁纸消失）。
            // 回滚只装回播放器不够——必须把宿主重新 show 出来，否则用户看到的是
            // 「状态卡写着正在播放、桌面却一片空」。show 失败只记日志：此时已是失败
            // 回滚路径，不能再叠一层错误。
            rotation_.setItems({path});
            rotation_.start(rollbackNow);
            snapshot_.availability = Availability::Playing;
            if (hostStarted_ && host_ != nullptr) {
                std::string hostError;
                if (!host_->show(&hostError)) {
                    LOG_WARN("壁纸: 删除失败回滚时重显宿主失败: " + hostError);
                }
            }
            loadItemLocked(path, rollbackNow);
        }
    }
    return deleteOutcomeFromTrash(outcome.failure);
}

void WallpaperService::requestDeleteCurrent() {
    // 前置门（bug358）：服务已停时不必建线程——stop 已置 started_=false，此时
    // deleteCurrentItem 会立刻返回 NoCurrent，白造一个 joinable 线程对象（析构时会
    // 触发 terminate）。锁范围仅覆盖读 started_，不嵌套后续 CAS。
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!started_) return;
    }
    // 防重入用原子位，**不在主线程 join**：deleteCurrentItem 含 PerformOperations
    // （跨卷/大文件秒级），主线程 join 会冻结窗口（托盘与弹窗全停摆）。已在删 =
    // 忽略本次请求（连点两次确认不该排两条删除）。线程对象留在 deleteThread_，
    // 由 stop() 收尸——那是退出路径，允许等。
    bool expected = false;
    if (!deleteInProgress_.compare_exchange_strong(expected, true)) {
        return;
    }
    lastDeleteOutcome_.store(-1);

    // 先回收上一条线程对象：`deleteThread_ = std::thread(...)` 在成员仍 joinable 时
    // 会直接 std::terminate（CRITICAL，不是异常）。此处 CAS 已保证上一条**已跑完**
    // （deleteInProgress_ 在此线程末尾才置 false），join 立即返回、不阻塞主线程。
    if (deleteThread_.joinable()) deleteThread_.join();

    try {
        deleteThread_ = std::thread([this] {
            std::string fileName;
            const DeleteCurrentOutcome outcome = deleteCurrentItem(&fileName);
            // 结果回主线程：NoCurrent 静默（不投 toast）；其余经注入的结果出口。
            if (outcome != DeleteCurrentOutcome::NoCurrent) {
                DeleteResultHandler handler;
                {
                    std::lock_guard<std::mutex> lock(mu_);
                    handler = deleteResultHandler_;
                }
                if (handler) {
                    const bool ok = outcome == DeleteCurrentOutcome::Deleted;
                    // failureKind 用 platform::file_trash::TrashFailure 整数值（桥的纯映射口径）。
                    const int failureKind =
                        static_cast<int>(toTrashFailure(static_cast<int>(outcome)));
                    handler(ok, fileName, failureKind);
                }
            }
            // 完成位最后写：waitDeleteIdleForTest 见到它 = 结果已交给出口。
            lastDeleteOutcome_.store(static_cast<int>(outcome),
                                     std::memory_order_release);
            deleteInProgress_.store(false, std::memory_order_release);
        });
    } catch (const std::system_error& error) {
        LOG_ERROR(std::string("壁纸: 删除线程创建失败: ") + error.what());
        lastDeleteOutcome_.store(static_cast<int>(DeleteCurrentOutcome::Busy),
                                 std::memory_order_relaxed);
        deleteInProgress_.store(false, std::memory_order_release);
    }
}

// bug#634：FDA 探测改在导入动作入口——未用花見的用户首屏不再被权限警告拦。
// 闸每进程最多放行一次；探测为假不消耗令牌（真失效那次照常提示）。
void WallpaperService::checkFdaAlert() {
    std::lock_guard<std::mutex> lock(mu_);
    const bool broken = fdaProbe_ ? fdaProbe_() : false;
    if (fdaAlertGate_.promptFor(broken)) snapshot_.fdaAlert = true;
}

bool WallpaperService::hanamiImportAvailable() {
    // 能力查询走平台缝（importer_macos 真 / importer_stub false），业务层零平台宏。
    return importer::hanamiImportAvailable();
}

void WallpaperService::importFromHanami() {
    if (!hanamiImportAvailable()) return;

    std::string folder;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!started_ || snapshot_.importing) return;  // 防重入
        folder = currentFolderLocked();
        if (folder.empty()) {
            // 没选文件夹就导入等于往虚空拷——直接给出可展示的原因。
            snapshot_.importSummary = "请先选择壁纸文件夹";
            return;
        }
        snapshot_.importing = true;
        snapshot_.importDone = 0;
        snapshot_.importTotal = 0;
        snapshot_.importSummary.clear();
        importCancel_.store(false);
    }
    // 上一轮线程若已结束先收尸（joinable 但已退出）。
    if (importThread_.joinable()) importThread_.join();

    try {
        importThread_ = std::thread([this, folder] {
            const importer::ImportReport report = importer::runHanamiImport(
                folder,
                [this](int done, int total) {
                    if (importCancel_.load()) return;
                    std::lock_guard<std::mutex> lock(mu_);
                    snapshot_.importDone = done;
                    snapshot_.importTotal = total;
                },
                &importCancel_);

            // 摘要文案统一走 presentation（bug200 症状②：各分支必须携带真实数字，
            // 禁止「没有新视频」这类不带数字的表述；分项不合并）。
            const std::string summary = presentation::hanamiImportSummary(report);

            {
                std::lock_guard<std::mutex> lock(mu_);
                snapshot_.importing = false;
                snapshot_.importSummary = summary;
                // 无权限分流：UI 据此弹「打开系统设置」弹窗（不再冒充目录缺失）。
                snapshot_.importNoAccess = report.sourceNoAccess;
            }
            LOG_INFO("壁纸: 从花見导入完成 —— " + summary);
            // 有新文件才需要重扫（没导入时重扫是白跑一趟全盘枚举）。
            if (report.imported > 0) {
                std::lock_guard<std::mutex> lock(mu_);
                requestScanLocked();
            }
        });
    } catch (const std::system_error& error) {
        LOG_ERROR(std::string("壁纸: 导入线程创建失败: ") + error.what());
        std::lock_guard<std::mutex> lock(mu_);
        snapshot_.importing = false;
        snapshot_.importSummary = "导入失败：无法启动后台任务";
    }
}

// ---------------- 测试缝 ----------------

void WallpaperService::setVideoScannerForTest(VideoScanner scanner) {
    std::lock_guard<std::mutex> lock(mu_);
    videoScanner_ = std::move(scanner);
}

void WallpaperService::setImageScannerForTest(ImageScanner scanner) {
    std::lock_guard<std::mutex> lock(mu_);
    imageScanner_ = std::move(scanner);
}

void WallpaperService::setPlayerForTest(std::unique_ptr<PlayerBackend> player) {
    std::lock_guard<std::mutex> lock(mu_);
    std::lock_guard<std::mutex> playerLock(playerMu_);
    testPlayerInjected_ = true;
    player_ = std::move(player);
    if (player_ == nullptr) return;
    player_->setRate(settings_.rate);
    player_->setVolume(settings_.volume);
    player_->setMute(settings_.muted);
    player_->pause(arbiter_.held());
}

void WallpaperService::setHostForTest(std::unique_ptr<WallpaperHost> host) {
    std::lock_guard<std::mutex> lock(mu_);
    testHostInjected_ = true;
    host_ = std::move(host);
}

void WallpaperService::setClockForTest(Clock clock) {
    std::lock_guard<std::mutex> lock(mu_);
    clock_ = std::move(clock);
}

void WallpaperService::setSettingsPathForTest(std::string path) {
    std::lock_guard<std::mutex> lock(mu_);
    settingsPath_ = std::move(path);
}

void WallpaperService::setYieldWatchersForTest(std::unique_ptr<YieldWatchers> watchers) {
    std::lock_guard<std::mutex> lock(mu_);
    yieldWatchers_ = std::move(watchers);
    testWatcherInjected_ = true;
}

void WallpaperService::setSystemHoldForTest(HoldReason reason, bool active) {
    if (reason == HoldReason::ManualPause) return;  // 手动暂停走 toggleManualPause
    applySystemReason(reason, active);
}

void WallpaperService::setFdaProbeForTest(FdaProbe probe) {
    std::lock_guard<std::mutex> lock(mu_);
    fdaProbe_ = std::move(probe);
    fdaAlertGate_.reset();  // 注入新探测 = 重新武装（用例可重复验「只提示一次」）
}

void WallpaperService::dismissFdaAlert() {
    std::lock_guard<std::mutex> lock(mu_);
    snapshot_.fdaAlert = false;
    // 闸已在 start 时消耗——dismiss 只清可见位；再次 start-stop 是新一次启动才重新武装。
}

// ---------------- watcher 事件入口 ----------------

void WallpaperService::applySystemReason(HoldReason reason, bool active) {
    if (reason == HoldReason::ManualPause) return;  // 手动暂停不走系统原因通道
    std::lock_guard<std::mutex> lock(mu_);
    if (!started_) return;  // stop 竞态下晚到的 watcher 事件安全丢弃
    const float position = playerPositionLocked();
    if (!arbiter_.setSystemReason(reason, active, position)) return;  // 幂等
    applyHoldDecisionLocked(nowLocked());
}

void WallpaperService::pollYieldWatchersLocked() {
    if (yieldWatchers_ == nullptr) return;
    // 被动轮询 1s 一拍（4 × 250ms tick 分频）。
    //
    // 为什么是 1s 而不是每拍：全屏有事件驱动的平台（macOS：Space 切换 / 应用激活
    // 失活）已能即时响应，轮询只兜「最大化·还原」这类不产生事件的动作；每 250ms
    // 枚举一次全窗口列表（CGWindowListCopyWindowInfo / EnumWindows）在窗口多的
    // 桌面上是纯浪费。1s 是「盖满屏 1 秒内让路」的响应上限，视觉上无感。
    //
    // Windows 没有全屏事件源，1s 是它唯一的响应上限——仍满足需求「秒级响应」。
    ++yieldPollCounter_;
    if (yieldPollCounter_ < 4) return;
    yieldPollCounter_ = 0;
    const float position = playerPositionLocked();
    const bool fullscreen = yieldWatchers_->pollFullscreenOtherProcess();
    if (arbiter_.setSystemReason(HoldReason::Fullscreen, fullscreen, position)) {
        applyHoldDecisionLocked(nowLocked());
    }
    // 电池：查询本身就是秒级足够（GetSystemPowerStatus / IOPSCopyPowerSourcesInfo），
    // 与全屏同频 1s。
    const bool onBattery = yieldWatchers_->pollOnBattery();
    if (arbiter_.setSystemReason(HoldReason::Battery, onBattery, position)) {
        applyHoldDecisionLocked(nowLocked());
    }
    // 锁屏兜底（bug#498）：macOS 只靠分布式通知，解锁通知丢失或早于会话字典翻转时
    // ScreenLocked 位会永久挂着（播放不恢复、文案停在「屏幕已锁定」）。平台能采样时
    // 每秒复核一次；不能采样（Windows WTS 可靠）返回 false，行为不变。
    bool lockedNow = false;
    if (yieldWatchers_->pollScreenLocked(&lockedNow) &&
        arbiter_.setSystemReason(HoldReason::ScreenLocked, lockedNow, position)) {
        applyHoldDecisionLocked(nowLocked());
    }
}

void WallpaperService::handleDisplayChanged() {
    std::lock_guard<std::mutex> lock(mu_);
    if (!started_) return;
    // 无宿主（测试装配 / 宿主启动失败）：没有可重定位的窗口，安全 no-op。
    if (!hostStarted_ || host_ == nullptr) return;
    std::string error;
    host_->rebuild(&error);  // 有界（宿主内部 3s 超时），期间持 mu_——宿主线程不取 mu_
    if (!error.empty()) {
        snapshot_.playbackError = error;
        LOG_WARN("壁纸: 换屏重建失败: " + error);
        return;
    }
    // videoChild 句柄已随重建更换：mpv 必须停掉后用新句柄重启、重装当前项
    //（loadItemLocked 内部按 arbiter 当前状态先置暂停，不闪现播放）。
    if (playerRunning_) {
        {
            std::lock_guard<std::mutex> playerLock(playerMu_);
            if (player_) player_->stop();
        }
        playerRunning_ = false;
    }
    const std::optional<std::string> current = rotation_.currentPath();
    if (current.has_value()) loadItemLocked(*current, nowLocked());
}

// ---------------- 内部实现 ----------------

void WallpaperService::requestScanLocked() {
    if (!started_) return;
    if (!scanThread_.joinable()) {
        // 扫描线程创建失败（极少数系统错误）：不能把快照永远停在「扫描中」。
        scanGeneration_.fetch_add(1, std::memory_order_relaxed);
        scanRequested_.store(false);
        snapshot_.scanning = false;
        scanningGeneration_ = 0;
        return;
    }
    const std::uint64_t nextGen =
        scanGeneration_.fetch_add(1, std::memory_order_relaxed) + 1;
    const std::string folder = currentFolderLocked();
    if (folder.empty()) {
        scanRequested_.store(false);
        snapshot_.scanning = false;
        scanningGeneration_ = 0;
        snapshot_.availability = Availability::FolderUnconfigured;
        stopPlaybackLocked();
        return;
    }
    // 请求-代配对（方案 a：保留 bool）：同一等待窗口内的多次请求合并到最新 generation，
    // scanningGeneration_ 同步绑定到 nextGen，保证旧轮被取代退场时只清自身、不误清新轮，
    // 而 scanLoop 立刻消费 scanRequested_ 续跑最新代次。
    const bool wasScanning = snapshot_.scanning;
    scanRequested_.store(true);
    snapshot_.scanning = true;
    scanningGeneration_ = nextGen;
    // 看门狗按「scanning 连续为真」计时：只在由假转真时记起点，在飞扫描期间叠加的请求不续期。
    if (!wasScanning) scanStartedAt_ = nowLocked();
    scanWaitCv_.notify_one();
}

void WallpaperService::clearScanningIfCurrentLocked(std::uint64_t generation) {
    if (scanningGeneration_ == generation) {
        snapshot_.scanning = false;
        scanningGeneration_ = 0;
    }
}

void WallpaperService::finishSupersededScanLocked(std::uint64_t generation) {
    const std::uint64_t currentGen = scanGeneration_.load();
    clearScanningIfCurrentLocked(generation);
    if (!stopRequested_.load() && currentGen != generation) {
        LOG_INFO("壁纸服务: 扫描被取代 old_gen=" + std::to_string(generation) +
                 " new_gen=" + std::to_string(currentGen));
    }
}

void WallpaperService::finishSupersededScan(std::uint64_t generation) {
    std::lock_guard<std::mutex> lock(mu_);
    finishSupersededScanLocked(generation);
}

void WallpaperService::checkScanWatchdogLocked(RotationClock::time_point now) {
    if (!snapshot_.scanning) return;
    if (now < scanStartedAt_) return;  // 防测试时钟回拨误触
    const auto elapsed = now - scanStartedAt_;
    if (elapsed < kScanWatchdogTimeout) return;

    const std::uint64_t staleGen = scanningGeneration_;
    const std::uint64_t nextGen =
        scanGeneration_.fetch_add(1, std::memory_order_relaxed) + 1;
    // 不动 scanRequested_：仍挂起的较新请求是用户最新意图，旧轮作废退场后照常消费，不丢一轮。
    snapshot_.scanning = false;
    scanningGeneration_ = 0;
    const auto elapsedSec =
        std::chrono::duration_cast<std::chrono::seconds>(elapsed).count();
    LOG_WARN("壁纸服务: 扫描超时看门狗触发 stale_gen=" + std::to_string(staleGen) +
             " next_gen=" + std::to_string(nextGen) +
             " elapsed_s=" + std::to_string(elapsedSec) +
             " folder=" + currentFolderLocked());
}

void WallpaperService::scanLoop() {
    std::unique_lock<std::mutex> waitLock(scanWaitMutex_);
    while (!stopRequested_.load()) {
        scanWaitCv_.wait_for(waitLock, std::chrono::milliseconds(100), [this] {
            return stopRequested_.load() || scanRequested_.load();
        });
        if (stopRequested_.load()) break;
        if (!scanRequested_.load()) continue;

        std::uint64_t generation = 0;
        try {
            std::string folder;
            WallpaperKind kind = WallpaperKind::Video;
            int minPixels = 3686400;
            {
                std::lock_guard<std::mutex> lock(mu_);
                if (!scanRequested_.exchange(false)) continue;
                generation = scanGeneration_.load();
                kind = settings_.kind;
                folder = currentFolderLocked();
                minPixels = settings_.imageMinPixels;
                if (folder.empty()) {
                    clearScanningIfCurrentLocked(generation);
                    snapshot_.availability = Availability::FolderUnconfigured;
                    stopPlaybackLocked();
                    continue;
                }
                // 看门狗清位后仍挂起的请求被消费：本轮重新持有 scanning（否则扫描在跑而快照显示空闲）。
                if (!snapshot_.scanning) {
                    snapshot_.scanning = true;
                    scanningGeneration_ = generation;
                    scanStartedAt_ = nowLocked();
                }
            }

            const auto scanStartWall = std::chrono::steady_clock::now();
            LOG_INFO("壁纸服务: 扫描开始 gen=" + std::to_string(generation) +
                     " folder=" + folder);

            const auto shouldCancel = [this, generation] {
                return stopRequested_.load() || scanGeneration_.load() != generation;
            };
            // 生产尺寸探针（Windows = WIC 头解码；其它平台 stub 恒 unknown 不过滤）。
            const ImageSizeProbe sizeProbe = [](const std::string& image) {
                return probeImageSize(image);
            };

            std::size_t resultCount = 0;
            if (kind == WallpaperKind::Video) {
                VideoScanResult result;
                if (videoScanner_) {
                    result = videoScanner_(folder);
                } else {
                    result = scanVideoLibrary(folder, kLibraryEntryCap, shouldCancel);
                }
                if (stopRequested_.load() || scanGeneration_.load() != generation) {
                    finishSupersededScan(generation);
                    continue;
                }
                // 混合池：同目录图片与视频平等入池（空视频纯图片目录也可轮换）。
                ImageScanResult imageResult;
                if (imageScanner_) {
                    imageResult = imageScanner_(folder, minPixels);
                } else {
                    imageResult = scanImageLibrary(folder, minPixels, kLibraryEntryCap,
                                                   shouldCancel, sizeProbe);
                }
                if (stopRequested_.load() || scanGeneration_.load() != generation) {
                    finishSupersededScan(generation);
                    continue;
                }
                {
                    std::lock_guard<std::mutex> lock(mu_);
                    if (stopRequested_.load() || scanGeneration_.load() != generation) {
                        finishSupersededScanLocked(generation);
                        continue;
                    }
                    applyVideoScanLocked(result, imageResult);
                }
                resultCount = result.files.size() + imageResult.files.size();
            } else {
                ImageScanResult result;
                if (imageScanner_) {
                    result = imageScanner_(folder, minPixels);
                } else {
                    result = scanImageLibrary(folder, minPixels, kLibraryEntryCap,
                                              shouldCancel, sizeProbe);
                }
                if (stopRequested_.load() || scanGeneration_.load() != generation) {
                    finishSupersededScan(generation);
                    continue;
                }
                {
                    std::lock_guard<std::mutex> lock(mu_);
                    if (stopRequested_.load() || scanGeneration_.load() != generation) {
                        finishSupersededScanLocked(generation);
                        continue;
                    }
                    applyImageScanLocked(result);
                }
                resultCount = result.files.size();
            }

            const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::steady_clock::now() - scanStartWall)
                                       .count();
            LOG_INFO("壁纸服务: 扫描完成 gen=" + std::to_string(generation) +
                     " elapsed_ms=" + std::to_string(elapsedMs) +
                     " items=" + std::to_string(resultCount));
        } catch (const std::exception& error) {
            // 单次扫描异常不能让工作线程 terminate（注入扫描器/内存分配都可能抛）。
            LOG_ERROR(std::string("壁纸服务: 扫描线程异常: ") + error.what());
            std::lock_guard<std::mutex> lock(mu_);
            if (generation != 0) {
                clearScanningIfCurrentLocked(generation);
            } else if (!scanRequested_.load()) {
                snapshot_.scanning = false;
                scanningGeneration_ = 0;
            }
        } catch (...) {
            LOG_ERROR("壁纸服务: 扫描线程未知异常");
            std::lock_guard<std::mutex> lock(mu_);
            if (generation != 0) {
                clearScanningIfCurrentLocked(generation);
            } else if (!scanRequested_.load()) {
                snapshot_.scanning = false;
                scanningGeneration_ = 0;
            }
        }
    }
}

void WallpaperService::tickLoop() {
    std::unique_lock<std::mutex> waitLock(tickWaitMutex_);
    while (!stopRequested_.load()) {
        tickWaitCv_.wait_for(waitLock, std::chrono::milliseconds(250));
        if (stopRequested_.load()) break;

        try {
            std::lock_guard<std::mutex> lock(mu_);
            if (!started_) continue;
            pollPlayerErrorLocked();
            // 让路轮询与扫描看门狗必须在轮换 early-continue 之前：暂停态/首次扫描未开播时
            // 仍要盯住条件解除与超时兜底。
            pollYieldWatchersLocked();
            const RotationClock::time_point now = nowLocked();
            checkScanWatchdogLocked(now);
            if (!rotation_.isRunning() || rotation_.isPaused()) continue;
            const std::optional<std::string> path = rotation_.tick(now);
            if (path.has_value()) loadItemLocked(*path, now);
        } catch (const std::exception& error) {
            LOG_ERROR(std::string("壁纸服务: 计时线程异常: ") + error.what());
        } catch (...) {
            LOG_ERROR("壁纸服务: 计时线程未知异常");
        }
    }
}

void WallpaperService::applyVideoScanLocked(const VideoScanResult& video,
                                            const ImageScanResult& images) {
    snapshot_.videoCount = static_cast<int>(video.files.size());
    snapshot_.poolImageCount = static_cast<int>(images.files.size());
    // bug#637：截断位只取「本轮是否撞到上限」，任一段命中即整轮如实标注。
    snapshot_.hitEntryCap = video.hitEntryCap || images.hitEntryCap;
    snapshot_.scanning = false;
    scanningGeneration_ = 0;
    snapshot_.availability =
        evaluateAvailability(true, video.status,
                             snapshot_.videoCount + snapshot_.poolImageCount);
    if (snapshot_.availability != Availability::Playing) {
        stopPlaybackLocked();
        return;
    }
    if (hostStarted_ && host_ != nullptr) {
        std::string error;
        if (!host_->show(&error)) {
            snapshot_.playbackError = error.empty() ? "显示壁纸宿主失败" : error;
            LOG_WARN("壁纸: " + snapshot_.playbackError);
        }
    }
    // 池内视频与图片平等参与：合并后全局字典序，与两类扫描器各自的排序口径一致。
    std::vector<std::string> pool = video.files;
    pool.insert(pool.end(), images.files.begin(), images.files.end());
    std::sort(pool.begin(), pool.end());
    activateItemsLocked(std::move(pool), nowLocked());
}

void WallpaperService::applyImageScanLocked(const ImageScanResult& result) {
    snapshot_.imageTotal = result.total;
    snapshot_.imagePassing = result.passing;
    snapshot_.imageFiltered = result.filtered;
    snapshot_.poolImageCount = result.total;
    snapshot_.scanning = false;
    snapshot_.hitEntryCap = result.hitEntryCap;
    scanningGeneration_ = 0;
    snapshot_.availability = evaluateAvailability(true, result.status, result.passing);
    if (snapshot_.availability != Availability::Playing) {
        stopPlaybackLocked();
        return;
    }
    // 图片来源真播放：宿主显示与视频来源同路径（启动即 hold 时等扫描结果再显示）。
    if (hostStarted_ && host_ != nullptr) {
        std::string error;
        if (!host_->show(&error)) {
            snapshot_.playbackError = error.empty() ? "显示壁纸宿主失败" : error;
            LOG_WARN("壁纸: " + snapshot_.playbackError);
        }
    }
    activateItemsLocked(result.files, nowLocked());
}

void WallpaperService::activateItemsLocked(std::vector<std::string> items,
                                           RotationClock::time_point now) {
    if (!rotation_.isRunning()) {
        rotation_.setItems(std::move(items));
        const std::optional<std::string> first = rotation_.start(now);
        if (first.has_value()) {
            loadItemLocked(*first, now);
        } else {
            applyHoldDecisionLocked(now);
        }
        return;
    }
    if (!rotation_.refreshItems(std::move(items))) {
        const std::optional<std::string> first = rotation_.start(now);
        if (first.has_value()) loadItemLocked(*first, now);
        return;
    }
    // 重扫保留当前与剩余：只重新落一次暂停/恢复决策（暂停时冻结、解禁时恢复）。
    applyHoldDecisionLocked(now);
}

void WallpaperService::stopPlaybackLocked() {
    // 必须清空清单：只停运行态的话，next()/旧命令仍能把上一来源/已删除的条目装载回来。
    rotation_.setItems({});
    currentItemImage_ = false;
    snapshot_.currentItemImage = false;
    arbiter_.invalidateResumeAnchor();
    {
        std::lock_guard<std::mutex> playerLock(playerMu_);
        if (player_) player_->stop();
    }
    playerRunning_ = false;
    if (hostStarted_ && host_ != nullptr) host_->hide();
}

void WallpaperService::loadItemLocked(const std::string& path,
                                      RotationClock::time_point now,
                                      LoadOrigin origin) {
    // 新片可能可用即清零连续失败计数与错误行（bug#633）：错误行只表达当前态，
    // 好项装载成功时红行不得常驻。
    arbiter_.invalidateResumeAnchor();
    if (origin != LoadOrigin::RetryAfterError) {
        errorStreak_ = 0;
        snapshot_.playbackError.clear();
    }
    const bool held = arbiter_.held();
    // 契约：图片项同样走 loadfile（spawn 已全局 --image-display-duration=inf，
    // 常驻由 mpv 保证，换片只由轮换驱动）；position/seek/续播仅对视频项有意义。
    const bool imageItem = isImageFilePath(path);
    currentItemImage_ = imageItem;
    // UI 图片态只对 Video 来源（混合池）置位；Image 来源沿用单张/轮播既有语义。
    snapshot_.currentItemImage = imageItem && settings_.kind == WallpaperKind::Video;
    ensurePlayerStartedLocked();
    // 单循环续播：启动后首次装载的条目若与上次退出时相同，seek 回原位置（仅视频）。
    const bool resume = !imageItem && settings_.kind == WallpaperKind::Video &&
                        settings_.mode == PlayMode::LoopSingle &&
                        !settings_.lastPlayedPath.empty() &&
                        settings_.lastPlayedPath == path &&
                        settings_.lastPlayedPosition > 0.0;
    {
        std::lock_guard<std::mutex> playerLock(playerMu_);
        if (player_) {
            player_->pause(held);
            player_->load(path);
            if (resume) {
                player_->seek(static_cast<float>(settings_.lastPlayedPosition));
                settings_.lastPlayedPath.clear();
                settings_.lastPlayedPosition = 0.0;
            }
        }
    }
    if (held) rotation_.pause(now);
}

void WallpaperService::ensurePlayerStartedLocked() {
    if (playerRunning_ || !hostStarted_ || host_ == nullptr || player_ == nullptr) return;
    const HostHandle handle = host_->handle();
    if (handle.videoChild == nullptr) return;
    {
        std::lock_guard<std::mutex> playerLock(playerMu_);
        player_->start(reinterpret_cast<std::uintptr_t>(handle.videoChild));
    }
    playerRunning_ = true;
}


void WallpaperService::pollPlayerErrorLocked() {
    std::string error;
    {
        std::lock_guard<std::mutex> playerLock(playerMu_);
        if (player_ == nullptr || !player_->takeError(&error)) return;
    }
    snapshot_.playbackError = error;
    // bug#633：多项池坏项超过池大小仍在原地打转时停推进——计数封顶后只留一次告警
    //（错误行已可见），不再每拍「取错→推进→装载」空烧 CPU 与日志。
    ++errorStreak_;
    const int poolSize = static_cast<int>(rotation_.itemCount());
    if (errorStreak_ > poolSize) return;
    // 单项池封顶后用户仍可能按「下一个」（装同一条坏文件）：照样告警，与多项池区分。
    // 坏项不能卡死轮换：可播态且池内多于一项时推进到下一项并装载。单项池不推进
    // （重复装载同一条会每 250ms 重试同一坏文件）；错误行已留给 UI 复现原因。
    if (started_ && snapshot_.availability == Availability::Playing &&
        rotation_.itemCount() > 1) {
        const RotationClock::time_point now = nowLocked();
        const std::optional<std::string> next = rotation_.advanceNow(now);
        if (next.has_value()) loadItemLocked(*next, now, LoadOrigin::RetryAfterError);
    }
}

void WallpaperService::saveResumeLocked() {
    if (settings_.kind != WallpaperKind::Video) return;
    if (settings_.mode != PlayMode::LoopSingle) return;
    const std::optional<std::string> current = rotation_.currentPath();
    if (!current.has_value()) return;
    settings_.lastPlayedPath = *current;
    settings_.lastPlayedPosition = static_cast<double>(playerPositionLocked());
    persistLocked();
}

void WallpaperService::applyHoldDecisionLocked(RotationClock::time_point now) {
    if (arbiter_.held()) {
        rotation_.pause(now);
        std::lock_guard<std::mutex> playerLock(playerMu_);
        if (player_) player_->pause(true);
        return;
    }
    rotation_.resume(now);
    float seekSeconds = 0.0f;
    const bool shouldSeek = arbiter_.takeResumeSeek(&seekSeconds);
    std::lock_guard<std::mutex> playerLock(playerMu_);
    if (player_ == nullptr) return;
    // 图片项 position 恒 0 → 锚点无意义，seek 必须是安全 no-op。
    if (shouldSeek && !currentItemImage_) player_->seek(seekSeconds);
    player_->pause(false);
}

float WallpaperService::playerPositionLocked() {
    // 契约：图片态 position 查询恒 0 且不报错（mpv 静图无 time-pos 语义，不触碰播放器）。
    if (currentItemImage_) return 0.0f;
    std::lock_guard<std::mutex> playerLock(playerMu_);
    if (player_ == nullptr) return 0.0f;
    return player_->positionSec();
}

void WallpaperService::applySettingsToPlayerLocked() {
    std::lock_guard<std::mutex> playerLock(playerMu_);
    if (player_ == nullptr) return;
    player_->setRate(settings_.rate);
    player_->setVolume(settings_.volume);
    player_->setMute(settings_.muted);
    player_->setVideoMemCache(settings_.videoMemCache);
    player_->setImageFit(settings_.imageFit);
}

void WallpaperService::persistLocked() {
    const core::Result<void> result = saveWallpaperSettings(settingsPath_, settings_);
    if (result.isFail()) {
        LOG_WARN("壁纸设置保存失败: " + result.errorMessage());
    }
}

} // namespace module::wallpaper