// 壁纸服务骨架：状态快照 + 命令 + 后台扫描/计时线程 + 让路决策。
//
// 线程模型（需求 §3.3）：
//   - UI 主线程只调命令与 snapshot()；两者都线程安全，不直接碰扫描/播放。
//   - 扫描线程：懒唤醒的单工作线程，同一时刻只有一个扫描在跑；每次请求递增 generation，
//     旧代次结果直接丢弃（防旧扫描覆盖新目录）。
//   - 计时线程：250ms 一拍，只在 mu_ 内推进轮换并发出装载命令。
//   - stop() 置停止标志 + 唤醒两个线程后 join；扫描函数每个目录条目检查取消，join 有界
//     到「一条目录条目」的处理时间。
//   - 锁顺序固定：mu_ → playerMu_。playerMu_ 内不得回调本类任何加 mu_ 的方法。
//
// 本批边界：让路 watcher 全接线（P3b）——锁屏/电池/全屏/换屏四路事件经
// YieldWatchers（platform 层，测试可注入假实现）实时喂入仲裁器；换屏广播触发
// WorkerW 宿主重建。生产装配 = WorkerW 宿主 + mpv 播放器 + 真 watcher；
// 注入测试播放器时**不建桌面宿主、不 spawn mpv、不启动 watcher**（单测不碰真桌面）。
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "module_wallpaper/core/arbiter.h"
#include "module_wallpaper/core/fda_alert.h"
#include "module_wallpaper/core/image_library.h"
#include "module_wallpaper/core/model.h"
#include "module_wallpaper/core/rotation.h"
#include "module_wallpaper/core/settings.h"
#include "module_wallpaper/core/video_library.h"
#include "module_wallpaper/platform/player_backend.h"
#include "module_wallpaper/platform/wallpaper_host.h"
#include "module_wallpaper/platform/yield_watchers.h"
#include "platform/file_trash.h"  // 移废纸篓平台能力（need356 B1）

namespace module::wallpaper {

// UI 批次唯一消费结构（签名冻结，字段语义见行内注释）。
struct WallpaperSnapshot {
    WallpaperKind kind = WallpaperKind::Video;
    Availability availability = Availability::FolderUnconfigured;
    std::string folderPath;  // 当前来源目录（空 = 未配置）
    bool scanning = false;   // true = 有一轮扫描在跑且未被取代
    int videoCount = 0;
    int imageTotal = 0;    // 扩展名命中总数（档位过滤前）
    int imagePassing = 0;  // 过滤后入池数（≥ 档位线 + 尺寸未知者）；来源扫描才有意义
    int imageFiltered = 0; // 被档位线滤掉的数（imageTotal - imagePassing）
    PlayMode mode = PlayMode::LoopSingle;
    int rotationIntervalSec = 300;
    bool paused = false;        // true = 手动暂停或系统让路（不区分来源）
    bool manualPaused = false;  // 手动暂停位为真即 true，可与 systemHolds 并存
    HoldReasonSet systemHolds = 0;  // 只含系统原因，永不含 ManualPause 位
    float rate = 1.0f;
    float volume = 1.0f;
    bool muted = false;
    bool pauseOnBattery = false;
    bool videoMemCache = false;  // 视频缓存到内存开关（need:311）
    int imageMinPixels = 3686400;
    ImageFit imageFit = ImageFit::Fill;
    int secondsUntilRotation = -1;  // -1 = 不轮换
    float rotationProgress = 0.0f;  // 0..1
    std::string statusTitle;        // presentation 生成，UI 不拼文案
    std::string statusSubtitle;
    std::string modeLabel;
    std::string countdownLabel;
    // 宿主/mpv 后台失败的最近原因（中文，可直接展示；空 = 无错误）。
    // 纯追加字段：Batch1 既有字段语义不变。
    std::string playbackError;
    // 纯追加字段（图片进轮换池批次）：rotation_.itemCount() 的快照（视频+图片混合池）。
    int poolCount = 0;
    // 混合池中图片条数；Image 来源恒等于 imageTotal。UI 副题按池构成分派文案。
    int poolImageCount = 0;
    // 当前装载的轮换项是图片（仅 Video 来源的混合池置位；Image 来源沿用单张/轮播语义）。
    // 为真时 mpv 对该 item 无 pause/seek 语义，UI 停用暂停控件、倒计时照常。
    bool currentItemImage = false;
    // 纯追加字段（need356 删除确认弹窗）：当前轮换项的文件名（空 = 无当前项）。
    // 仅供弹窗展示；删除执行时服务重新取当前项，不信任本快照。
    std::string currentItemFileName;
    // ── 纯追加字段（从花見导入批次）──
    // 导入进行中：UI 置灰按钮防重入。
    bool importing = false;
    // 最近一次导入的进度（done/total；未在导入时 total=0）。
    int importDone = 0;
    int importTotal = 0;
    // 最近一次导入的摘要文案（空 = 从未跑过）。中文、可直接展示。
    std::string importSummary;
    // 最近一次导入因花見目录无权限被拒（TCC）：UI 据此弹「打开系统设置」弹窗。
    bool importNoAccess = false;
    // ── 纯追加字段（bug#634 完全磁盘访问授权失效提示）──
    // 「从花見导入…」发起时探测判定 FDA 对当前二进制失效（ad-hoc 签名覆盖安装后旧
    // 授权条目失效）。只在命中且闸放行时置真，UI 弹一次引导后经 dismissFdaAlert() 清零。
    bool fdaAlert = false;
    // ── 纯追加字段（bug#637 扫描入口上限）──
    // 最近一轮扫描撞 kLibraryEntryCap 被静默截断：UI 统计行须如实标注，
    // 不得让用户以为「目录里就这么多」。
    bool hitEntryCap = false;
};

class WallpaperService {
public:
    WallpaperService();
    ~WallpaperService();
    WallpaperService(const WallpaperService&) = delete;
    WallpaperService& operator=(const WallpaperService&) = delete;

    // 幂等：重复 start/stop 不重复建线程、不重复扫描。
    void start();
    void stop();

    // 扫描看门狗阈值：单轮扫描持续超此值强制收尾并作废旧代次，避免 UI 永久锁死在「扫描中」。
    static constexpr std::chrono::seconds kScanWatchdogTimeout{120};

    WallpaperSnapshot snapshot() const;

    // 服务是否已 start 且未 stop（need242 托盘组显隐判据；只读，mu_ 内读）。
    bool isRunning() const;

    void setKind(WallpaperKind kind);
    void setMode(PlayMode mode);
    void setRotationIntervalSec(int seconds);
    void setRate(float rate);
    void setVolume(float volume);
    void setMuted(bool muted);
    void setPauseOnBattery(bool pauseOnBattery);
    // 视频缓存到内存开关：持久化 + 即时生效（重装当前视频项并回原位置）。
    void setVideoMemCache(bool videoMemCache);
    void setImageMinPixels(int minPixels);
    void setImageFit(ImageFit fit);

    // 规范化 + 校验路径后写入当前来源目录并持久化。失败填 error（中文、可直接展示），返回 false。
    bool selectFolder(const std::string& path, std::string* error);

    void rescan();
    // 「从花見导入…」：后台线程跑，完成后自动重扫。是否可用由平台能力决定
    // （不支持的平台此函数是 no-op 且不置 importing）。
    void importFromHanami();
    // 平台是否提供「从花見导入」（macOS 装配为 true；其它平台 false）。
    static bool hanamiImportAvailable();
    // bug#634：用户关掉 FDA 失效提示（UI 出口）。只清可见位，不重新武装闸
    //（同一进程内不再弹）。探测已改为「从花見导入…」发起时才做（checkFdaAlert），
    // 本函数语义不变。
    void dismissFdaAlert();
    // bug#634：用户发起「从花見导入…」时探一次 FDA 依赖路径——命中才提示（闸每进程
    // 最多放行一次）。放在动作入口而非启动期：未用花見的用户不该被无关的权限警告拦。
    void checkFdaAlert();
    void toggleManualPause();
    void next();

    // ---- 删除当前素材（need356 F-03~F-06）----
    // outcome 直通托盘桥的 toast 分档；NoCurrent = 无当前项（静默，不投失败提示）。
    enum class DeleteCurrentOutcome {
        Deleted,
        NoCurrent,
        NotFound,
        PermissionDenied,
        TrashUnavailable,
        Busy,
    };
    // 阻塞（文件 stat + 移废纸篓 IO）。调用方不得持 mu_；生产由 requestDeleteCurrent()
    // 的后台线程调用，headless 测试直接调用（无并发，确定性）。
    // 顺序：先切走/停播（释放播放器对文件的独占）→ 再移废纸篓；失败回滚原项。
    DeleteCurrentOutcome deleteCurrentItem();
    // UI 线程入口：起 deleteThread_ 异步跑 deleteCurrentItem（结果经桥结果队列回主线程）。
    void requestDeleteCurrent();
    // 删除结果出口（need356 F-04）：worker 以本回调把 (ok, fileName, failureKind) 交给
    // app 层桥的结果队列（main.cpp 注入 &app::wallpaper_delete::postResult）。
    // 本模块不直连 app 层头/符号：保持 devdesk_module_wallpaper 可独立链接。
    using DeleteResultHandler = std::function<void(bool, const std::string&, int)>;
    void setDeleteResultHandler(DeleteResultHandler handler);

    // ---- 测试缝（仅测试用，生产代码不得调用）----
    // 扫描器/玩家/时钟必须在 start() **之前**注入：扫描线程无锁读取 scanner/clock，
    // start 后再替换属数据竞争（本批不为测试缝加锁）。
    // setPlayerForTest 同时把服务切到「无桌面装配」：不建 WorkerW 宿主、不 spawn mpv。
    using VideoScanner = std::function<VideoScanResult(const std::string& folder)>;
    using ImageScanner = std::function<ImageScanResult(const std::string& folder, int minPixels)>;
    using Clock = std::function<RotationClock::time_point()>;

    void setVideoScannerForTest(VideoScanner scanner);
    void setImageScannerForTest(ImageScanner scanner);
    void setPlayerForTest(std::unique_ptr<PlayerBackend> player);
    // 注入假宿主（记录 show/hide）：仅用于验证「池==1 删除失败回滚要重显宿主」。
    // 注入后 start() 也会启动它（testHostInjected_），生产装配不受影响。
    void setHostForTest(std::unique_ptr<WallpaperHost> host);
    void setClockForTest(Clock clock);
    void setSettingsPathForTest(std::string path);
    // 注入假让路 watcher（替代 createYieldWatchers 的平台实现）。必须在 start() 之前
    // 调用：start 时才装回调并启动 watcher（注入播放器 = 测试装配，真 watcher 不启动）。
    void setYieldWatchersForTest(std::unique_ptr<YieldWatchers> watchers);
    // 注入一个系统让路原因（等价于 watcher 事件回调；用于不注入 watcher 的老用例）。
    void setSystemHoldForTest(HoldReason reason, bool active);
    // 注入假 trash mover（默认 = platform::file_trash::moveToTrash）。
    using TrashMover = std::function<platform::file_trash::TrashOutcome(const std::string&)>;
    void setTrashMoverForTest(TrashMover mover);
    // join 删除线程（有界等待）；超时返回 false 由调用方断言。
    bool waitDeleteIdleForTest(int timeoutMs);
    // bug#634：注入 FDA 失效探测（默认 = importer::detectFullDiskAccessBroken）。
    // 必须在 start() 之前注入；探测只在「从花見导入…」发起时跑一次（checkFdaAlert）。
    using FdaProbe = std::function<bool()>;
    void setFdaProbeForTest(FdaProbe probe);

private:
    RotationClock::time_point nowLocked() const;
    std::string currentFolderLocked() const;
    void requestScanLocked();
    // 仅当本轮仍是 snapshot_.scanning 的持有者时清零（不误清新一轮）。mu_ 内调用。
    void clearScanningIfCurrentLocked(std::uint64_t generation);
    // 扫描被新代次取代或停机时统一收尾并记录 INFO 日志。
    void finishSupersededScan(std::uint64_t generation);
    void finishSupersededScanLocked(std::uint64_t generation);
    // tickLoop 看门狗：scanning 持续超 kScanWatchdogTimeout 时强制清位并作废旧代次。mu_ 内调用。
    void checkScanWatchdogLocked(RotationClock::time_point now);
    void scanLoop();
    void tickLoop();

    // watcher 事件入口（事件回调与轮询共用）：喂 arbiter，状态真变才落暂停/恢复决策。
    // 任意线程可入（watcher 线程 / tick 线程）；未 start 时 no-op。
    void applySystemReason(HoldReason reason, bool active);
    // 换屏广播：重建 WorkerW 宿主并用新句柄重装当前项。无宿主（测试装配/宿主失败）no-op。
    void handleDisplayChanged();
    // tickLoop 周期轮询：全屏与电池统一每 4 拍（≈1s）一次。mu_ 内调用。
    void pollYieldWatchersLocked();

    // 视频来源扫描落库：池 = 视频 + 同目录图片（混合池），videoCount 只计视频。
    void applyVideoScanLocked(const VideoScanResult& video, const ImageScanResult& images);
    void applyImageScanLocked(const ImageScanResult& result);
    void activateItemsLocked(std::vector<std::string> items,
                             RotationClock::time_point now);
    void stopPlaybackLocked();

    // 装载来源：错误行/失败计数只在非「失败后自动重试」时装载清零（见 cpp 定义处）。
    enum class LoadOrigin { Initial, RotationTick, RetryAfterError, ManualOrDelete };

    void loadItemLocked(const std::string& path, RotationClock::time_point now,
                        LoadOrigin origin = LoadOrigin::Initial);
    // deleteCurrentItem 的内部形态：顺带交出实际删除的项文件名（供结果 toast）。
    DeleteCurrentOutcome deleteCurrentItem(std::string* outFileName);    void applyHoldDecisionLocked(RotationClock::time_point now);
    float playerPositionLocked();
    void applySettingsToPlayerLocked();
    void ensurePlayerStartedLocked();
    void pollPlayerErrorLocked();
    void saveResumeLocked();
    void persistLocked();

    mutable std::mutex mu_;
    mutable std::mutex playerMu_;
    std::unique_ptr<PlayerBackend> player_;
    std::unique_ptr<WallpaperHost> host_;
    bool hostStarted_ = false;      // 真实宿主线程已建立
    bool playerRunning_ = false;    // mpv 进程已启动（stopPlayback 后置 false）
    bool testPlayerInjected_ = false;  // 注入测试播放器 = 无桌面装配
    bool testHostInjected_ = false;    // 注入假宿主：start() 也启动它（只记 show/hide）

    VideoScanner videoScanner_;
    ImageScanner imageScanner_;
    Clock clock_;
    std::string settingsPath_;
    std::unique_ptr<YieldWatchers> yieldWatchers_;
    bool testWatcherInjected_ = false;  // 显式注入假 watcher：测试装配下也要接线启动
    int errorStreak_ = 0;       // 连续失败计数（达池大小后停推进；新片/重启清零）
    int yieldPollCounter_ = 0;  // 被动轮询分频（4 拍 = 1s；全屏与电池同频）

    WallpaperSettings settings_;
    WallpaperSnapshot snapshot_;
    RotationController rotation_;
    HoldArbiter arbiter_;

    bool currentItemImage_ = false;  // 仅 mu_ 内读写；当前轮换项为图片（见 snapshot 注释）

    bool started_ = false;
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> scanRequested_{false};
    std::atomic<std::uint64_t> scanGeneration_{0};
    // 正在持有 snapshot_.scanning 的代次（仅 mu_ 内读写，0 = 无活跃扫描）。
    // 复核被取代时只清本轮、不误清后发起的新一轮。
    std::uint64_t scanningGeneration_ = 0;
    // scanning 连续为真的起点（由假转真时记，叠加请求不续期；仅 mu_ 内读写，供看门狗判超时）。
    RotationClock::time_point scanStartedAt_{};

    std::mutex scanWaitMutex_;
    std::condition_variable scanWaitCv_;
    std::thread scanThread_;

    std::mutex tickWaitMutex_;
    std::condition_variable tickWaitCv_;
    std::thread tickThread_;

    // 从花見导入线程：join 在 stop() 里（与扫描/计时线程同纪律）。
    std::thread importThread_;
    std::atomic<bool> importCancel_{false};

    // 删除线程（need356）：同上纪律，stop() 一并 join。
    std::thread deleteThread_;
    // 默认 = platform::file_trash::moveToTrash；测试注入假 mover（不碰真实废纸篓）。
    TrashMover trashMover_;
    // 最近一次删除的 outcome（requestDeleteCurrent 的异步线程写、waitDeleteIdleForTest 读）。
    std::atomic<int> lastDeleteOutcome_{-1};
    // 删除进行中闩（防重入）：主线程只做 CAS 不做 join——删除含秒级 IO，
    // 主线程 join 会冻结窗口。线程本身由 stop() 收尸。
    std::atomic<bool> deleteInProgress_{false};
    // 删除结果出口（见 setDeleteResultHandler）；空 = 结果不可见（headless 直调用例）。
    DeleteResultHandler deleteResultHandler_;
    // debt#276：FDA 失效探测（默认平台实现；start() 内一次性调用）。
    FdaProbe fdaProbe_;
    // 启动探测节流闸：每次启动最多放行一次提示（探测为假不消耗）。
    FdaAlertGate fdaAlertGate_;
};

} // namespace module::wallpaper