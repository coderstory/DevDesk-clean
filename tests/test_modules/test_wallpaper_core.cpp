// 壁纸模块 P2 纯逻辑 + P4 服务骨架契约（需求 §5/§8/§9）。
//
// 每条用例注明防的事故；REGISTER_TEST 描述串必须含 ASCII "wallpaper"（--filter 只认 ASCII）。
// 跨文件前提：
//   - 本文件只测纯逻辑与服务骨架，不测 Win32/mpv/WorkerW（平台实现由探针覆盖）。
//   - 图片像素档过滤已落地：过滤逻辑经 ImageSizeProbe 注入假探针做跨平台确定性
//     测试；平台探针本体（WIC/stub）的 unknown 语义由探针与实现保证。
//   - 服务测试注入假扫描器/假玩家/假 watcher/临时设置路径，不读写用户真实数据根。
#include "doctest.h"
#include "test_support.h"

#include "module_wallpaper/core/arbiter.h"
#include "module_wallpaper/core/availability.h"
#include "module_wallpaper/core/fda_alert.h"
#include "module_wallpaper/core/folder_policy.h"
#include "module_wallpaper/core/image_library.h"
#include "module_wallpaper/core/presentation.h"
#include "module_wallpaper/core/rotation.h"
#include "module_wallpaper/core/settings.h"
#include "module_wallpaper/core/video_cache.h"
#include "module_wallpaper/core/video_library.h"
#include "module_wallpaper/platform/player_backend.h"
#include "module_wallpaper/platform/yield_watchers.h"
#include "module_wallpaper/wallpaper_service.h"

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <system_error>
#include <vector>

namespace {

namespace wp = module::wallpaper;
namespace fs = std::filesystem;

void writeTextFile(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

std::set<std::string> fileNames(const std::vector<std::string>& paths) {
    std::set<std::string> names;
    for (const std::string& path : paths) names.insert(fs::path(path).filename().string());
    return names;
}

// 轮询等待快照满足条件；超时返回最后一次快照，由调用方断言（helper 内不用 DOCTEST 宏，
// 宏会 return false 到 helper 而不是用例体）。
wp::WallpaperSnapshot waitForSnapshot(
    const wp::WallpaperService& service,
    const std::function<bool(const wp::WallpaperSnapshot&)>& predicate,
    int timeoutMs = 4000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        wp::WallpaperSnapshot snapshot = service.snapshot();
        if (predicate(snapshot)) return snapshot;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return service.snapshot();
}

// 可控阻塞扫描闸（bug#531 复现与时序编排用）：每次扫描进入后登记序号并等待放行。
struct BlockingScanGate {
    std::mutex mu;
    std::condition_variable cv;
    int entered = 0;
    int allowed = 0;

    void waitGate() {
        std::unique_lock<std::mutex> lock(mu);
        const int ticket = ++entered;
        cv.notify_all();
        cv.wait(lock, [this, ticket] { return allowed >= ticket; });
    }

    bool waitEntered(int target, int timeoutMs = 4000) {
        std::unique_lock<std::mutex> lock(mu);
        return cv.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                           [this, target] { return entered >= target; });
    }

    void release(int upTo) {
        {
            std::lock_guard<std::mutex> lock(mu);
            if (upTo > allowed) allowed = upTo;
        }
        cv.notify_all();
    }

    void releaseAll() { release(1000000); }
};

// 析构时自动放行闸门：确保任何 DOCTEST_REQUIRE 提前返回都不卡死 service.stop() 的 join。
struct ScanGateGuard {
    BlockingScanGate& gate;
    ~ScanGateGuard() { gate.releaseAll(); }
};

bool hasPlayerCall(const wp::NullPlayerBackend& player, const std::string& op) {
    for (const wp::NullPlayerBackend::Call& call : player.calls()) {
        if (call.op == op) return true;
    }
    return false;
}

int playerCallCount(const wp::NullPlayerBackend& player, const std::string& op) {
    int count = 0;
    for (const wp::NullPlayerBackend::Call& call : player.calls()) {
        if (call.op == op) ++count;
    }
    return count;
}

bool hasPauseCall(const wp::NullPlayerBackend& player, bool paused) {
    for (const wp::NullPlayerBackend::Call& call : player.calls()) {
        if (call.op == "pause" && call.flag == paused) return true;
    }
    return false;
}

bool hasSeekCall(const wp::NullPlayerBackend& player, float seconds) {
    for (const wp::NullPlayerBackend::Call& call : player.calls()) {
        if (call.op == "seek" && std::fabs(call.number - static_cast<double>(seconds)) < 0.01) {
            return true;
        }
    }
    return false;
}

std::string loadedPath(const wp::NullPlayerBackend& player) {
    for (const wp::NullPlayerBackend::Call& call : player.calls()) {
        if (call.op == "load") return call.path;
    }
    return {};
}

// 可注入播放错误的假播放器（bug#633）：只记 load 次数并持有单槽错误——takeError
// 取走后清空，与服务生产链（每拍 poll 一次）同语义。NullPlayerBackend 是 final，
// 故直接实现 PlayerBackend。
class ErroringPlayer final : public wp::PlayerBackend {
public:
    void start(std::uintptr_t) override {}
    void load(const std::string& path) override {
        std::lock_guard<std::mutex> lock(mu_);
        loads_.push_back(path);
    }
    void pause(bool) override {}
    void seek(float) override {}
    void setRate(float) override {}
    void setVolume(float) override {}
    void setMute(bool) override {}
    void stop() override {}
    float positionSec() const override { return 0.0f; }
    bool takeError(std::string* error) override {
        std::lock_guard<std::mutex> lock(mu_);
        if (!error_.has_value()) return false;
        if (error != nullptr) *error = *error_;
        error_.reset();
        return true;
    }

    void failNext(const std::string& message) {
        std::lock_guard<std::mutex> lock(mu_);
        error_ = message;
    }
    void clearLoads() {
        std::lock_guard<std::mutex> lock(mu_);
        loads_.clear();
    }
    int loadCount() const {
        std::lock_guard<std::mutex> lock(mu_);
        return static_cast<int>(loads_.size());
    }
    std::string lastLoadedName() const {
        std::lock_guard<std::mutex> lock(mu_);
        if (loads_.empty()) return {};
        return fs::path(loads_.back()).filename().string();
    }

private:
    mutable std::mutex mu_;
    std::vector<std::string> loads_;
    std::optional<std::string> error_;
};

// 假让路 watcher：事件通道手动点火（模拟 WTS 回调），轮询通道读原子开关
//（模拟 GetSystemPowerStatus / EnumWindows 的瞬时状态）。
class FakeYieldWatchers final : public wp::YieldWatchers {
public:
    void setHoldCallback(HoldCallback callback) override { hold_ = std::move(callback); }
    void setDisplayChangedCallback(DisplayChangedCallback callback) override {
        display_ = std::move(callback);
    }
    bool start(std::string* error) override {
        if (error != nullptr) *error = "fake";
        started_ = true;
        return true;
    }
    void stop() override { stopped_ = true; }
    bool pollOnBattery() override { return onBattery_.load(); }
    bool pollFullscreenOtherProcess() override { return fullscreen_.load(); }
    // 锁屏采样通道（bug#498 兜底）：flags 关闭时返回 false（模拟无采样平台，
    // 例如 Windows——只信可靠的事件通道）；打开后返回 locked_ 现值。
    bool pollScreenLocked(bool* locked) override {
        if (!sampleLock_.load()) return false;
        if (locked != nullptr) *locked = locked_.load();
        return true;
    }

    void fireHold(wp::HoldReason reason, bool active) {
        if (hold_) hold_(reason, active);
    }
    void fireDisplayChanged() {
        if (display_) display_();
    }
    void setBattery(bool on) { onBattery_.store(on); }
    void setFullscreen(bool on) { fullscreen_.store(on); }
    // 采样通道开关 + 采样值（bug#498：模拟 macOS 会话字典的真实锁屏态）。
    void setScreenLockedSamplingEnabled(bool enabled) { sampleLock_.store(enabled); }
    void setScreenLockedSample(bool locked) { locked_.store(locked); }
    bool started() const { return started_; }
    bool stopped() const { return stopped_; }

private:
    HoldCallback hold_;
    DisplayChangedCallback display_;
    std::atomic<bool> onBattery_{false};
    std::atomic<bool> fullscreen_{false};
    std::atomic<bool> sampleLock_{false};
    std::atomic<bool> locked_{false};
    bool started_ = false;
    bool stopped_ = false;
};

} // namespace

// 防：默认值与 §8 脱钩 / 原子写往返丢字段 / 损坏 JSON 崩溃 / 未知枚举把模块带进非法状态 /
// 数值越界直传播放器 / 空白路径被当成「已配置」。
REGISTER_TEST(wallpaper_core_settings, "wallpaper core: settings 默认值/往返/损坏/越界/空目录", {
    test_support::TempDir dir("wallpaper_settings");

    const wp::WallpaperSettings defaults = wp::defaultWallpaperSettings();
    DOCTEST_CHECK(defaults.kind == wp::WallpaperKind::Video);
    DOCTEST_CHECK_EQ(defaults.sourceFolder, std::string());
    DOCTEST_CHECK_EQ(defaults.imageFolderPath, std::string());
    DOCTEST_CHECK_EQ(defaults.rate, 1.0f);
    DOCTEST_CHECK_EQ(defaults.volume, 1.0f);
    DOCTEST_CHECK_FALSE(defaults.muted);
    DOCTEST_CHECK(defaults.mode == wp::PlayMode::LoopSingle);
    DOCTEST_CHECK_EQ(defaults.rotationIntervalSec, 300);
    DOCTEST_CHECK_FALSE(defaults.pauseOnBattery);
    DOCTEST_CHECK_FALSE(defaults.videoMemCache);  // need:311 默认关（D1）
    DOCTEST_CHECK_EQ(defaults.imageMinPixels, 3686400);
    DOCTEST_CHECK(defaults.imageFit == wp::ImageFit::Fill);

    const fs::path settingsPath = dir.path / "nested" / "deep" / "settings.json";
    wp::WallpaperSettings settings = defaults;
    settings.kind = wp::WallpaperKind::Image;
    settings.sourceFolder = (dir.path / "videos").string();
    settings.imageFolderPath = (dir.path / "images").string();
    settings.rate = 1.25f;
    settings.volume = 0.4f;
    settings.muted = true;
    settings.mode = wp::PlayMode::Shuffle;
    settings.rotationIntervalSec = 900;
    settings.pauseOnBattery = true;
    settings.videoMemCache = true;
    settings.imageMinPixels = 8294400;
    settings.imageFit = wp::ImageFit::Tile;
    settings.lastPlayedPath = "D:/wallpapers/a.mp4";
    settings.lastPlayedPosition = 12.5;
    settings.lastImagePath = "D:/wallpapers/a.png";

    const core::Result<void> saved = wp::saveWallpaperSettings(settingsPath, settings);
    DOCTEST_CHECK(saved.isOk());
    DOCTEST_CHECK(fs::exists(settingsPath));

    const wp::WallpaperSettings loaded = wp::loadWallpaperSettings(settingsPath);
    DOCTEST_CHECK(loaded.kind == wp::WallpaperKind::Image);
    DOCTEST_CHECK_EQ(wp::folder_policy::normalizeFolderPath(loaded.sourceFolder),
                     wp::folder_policy::normalizeFolderPath(settings.sourceFolder));
    DOCTEST_CHECK_EQ(wp::folder_policy::normalizeFolderPath(loaded.imageFolderPath),
                     wp::folder_policy::normalizeFolderPath(settings.imageFolderPath));
    DOCTEST_CHECK_EQ(loaded.rate, 1.25f);
    DOCTEST_CHECK_EQ(loaded.volume, 0.4f);
    DOCTEST_CHECK(loaded.muted);
    DOCTEST_CHECK(loaded.mode == wp::PlayMode::Shuffle);
    DOCTEST_CHECK_EQ(loaded.rotationIntervalSec, 900);
    DOCTEST_CHECK(loaded.pauseOnBattery);
    DOCTEST_CHECK(loaded.videoMemCache);  // need:311 往返
    DOCTEST_CHECK_EQ(loaded.imageMinPixels, 8294400);
    DOCTEST_CHECK(loaded.imageFit == wp::ImageFit::Tile);
    DOCTEST_CHECK_EQ(loaded.lastPlayedPath, settings.lastPlayedPath);
    DOCTEST_CHECK_EQ(loaded.lastPlayedPosition, 12.5);
    DOCTEST_CHECK_EQ(loaded.lastImagePath, settings.lastImagePath);

    // 损坏 JSON 回默认（不崩、不抛）。
    const fs::path corruptPath = dir.path / "corrupt.json";
    writeTextFile(corruptPath, "{not json");
    const wp::WallpaperSettings corrupt = wp::loadWallpaperSettings(corruptPath);
    DOCTEST_CHECK(corrupt.kind == wp::WallpaperKind::Video);
    DOCTEST_CHECK_EQ(corrupt.rotationIntervalSec, 300);

    // 未知枚举收敛 + 数值 clamp + 空白路径 = 未配置。
    const fs::path weirdPath = dir.path / "weird.json";
    writeTextFile(weirdPath,
                  "{\"wallpaperKind\":\"poster\",\"playMode\":\"nonsense\",\"imageFit\":\"wide\","
                  "\"rate\":9.0,\"volume\":-1.0,\"rotationInterval\":7,\"imageMinPixels\":0,"
                  "\"sourceFolder\":\"   \"}");
    const wp::WallpaperSettings weird = wp::loadWallpaperSettings(weirdPath);
    DOCTEST_CHECK(weird.kind == wp::WallpaperKind::Video);
    DOCTEST_CHECK(weird.mode == wp::PlayMode::LoopSingle);
    DOCTEST_CHECK(weird.imageFit == wp::ImageFit::Fill);
    DOCTEST_CHECK_EQ(weird.rate, 2.0f);
    DOCTEST_CHECK_EQ(weird.volume, 0.0f);
    DOCTEST_CHECK_EQ(weird.rotationIntervalSec, 300);
    DOCTEST_CHECK_EQ(weird.imageMinPixels, 3686400);
    DOCTEST_CHECK_FALSE(wp::folder_policy::isFolderConfigured(weird.sourceFolder));
    return true;
})

// 防：三模式推进错乱 / 洗牌一轮重复 / 暂停没冻结剩余 / refresh 把当前片打断 /
// 间隔允许值被绕过进到播放器。
REGISTER_TEST(wallpaper_core_rotation, "wallpaper core: rotation 三模式/洗牌/暂停冻结/refresh/吸附", {
    using Clock = wp::RotationClock;
    const Clock::time_point base = Clock::time_point(std::chrono::seconds(10000));

    // 列表循环：a→b→c→a。
    wp::RotationController list(7);
    list.setItems({"a", "b", "c"});
    list.setMode(wp::PlayMode::LoopList);
    DOCTEST_CHECK_EQ(list.start(base).value(), std::string("a"));
    DOCTEST_CHECK_EQ(list.advanceNow(base).value(), std::string("b"));
    DOCTEST_CHECK_EQ(list.advanceNow(base).value(), std::string("c"));
    DOCTEST_CHECK_EQ(list.advanceNow(base).value(), std::string("a"));

    // 单循环：到点不重新装载；用户「下一个」才换片。
    wp::RotationController single(1);
    single.setItems({"a", "b", "c"});
    single.setMode(wp::PlayMode::LoopSingle);
    DOCTEST_CHECK_EQ(single.start(base).value(), std::string("a"));
    DOCTEST_CHECK_FALSE(single.tick(base + std::chrono::seconds(300)).has_value());
    DOCTEST_CHECK_EQ(single.currentPath().value(), std::string("a"));
    DOCTEST_CHECK_EQ(single.advanceNow(base).value(), std::string("b"));
    DOCTEST_CHECK_EQ(single.secondsUntilNextRotation(base), -1);

    // 洗牌：一轮内不重复（3 条 = start + 2 次 advance 恰好覆盖全集）。
    wp::RotationController shuffle(42);
    shuffle.setItems({"a", "b", "c"});
    shuffle.setMode(wp::PlayMode::Shuffle);
    std::set<std::string> drawn;
    drawn.insert(shuffle.start(base).value());
    for (int index = 0; index < 2; ++index) {
        const auto next = shuffle.advanceNow(base);
        DOCTEST_REQUIRE(next.has_value());
        drawn.insert(*next);
    }
    DOCTEST_CHECK_EQ(drawn.size(), static_cast<std::size_t>(3));

    // 暂停冻结剩余、恢复续走。
    wp::RotationController paused(3);
    paused.setItems({"a", "b"});
    paused.setMode(wp::PlayMode::LoopList);
    DOCTEST_CHECK_EQ(paused.start(base).value(), std::string("a"));
    paused.pause(base + std::chrono::seconds(120));
    DOCTEST_CHECK_EQ(paused.secondsUntilNextRotation(base + std::chrono::seconds(1000)), 180);
    DOCTEST_CHECK(std::fabs(paused.progress(base + std::chrono::seconds(1000)) -
                            (static_cast<float>(120) / 300.0f)) < 0.001f);
    paused.resume(base + std::chrono::seconds(1000));
    DOCTEST_CHECK_EQ(paused.secondsUntilNextRotation(base + std::chrono::seconds(1000)), 180);
    DOCTEST_CHECK_FALSE(
        paused.tick(base + std::chrono::seconds(1179)).has_value());
    DOCTEST_CHECK_EQ(paused.tick(base + std::chrono::seconds(1180)).value(),
                     std::string("b"));

    // refresh 保留当前与剩余计时。
    wp::RotationController refresh(5);
    refresh.setItems({"a", "b", "c"});
    refresh.setMode(wp::PlayMode::LoopList);
    refresh.start(base);
    refresh.advanceNow(base);
    const int beforeRefresh = refresh.secondsUntilNextRotation(base + std::chrono::seconds(10));
    DOCTEST_CHECK(refresh.refreshItems({"x", "b", "y"}));
    DOCTEST_CHECK_EQ(refresh.currentPath().value(), std::string("b"));
    DOCTEST_CHECK_EQ(refresh.secondsUntilNextRotation(base + std::chrono::seconds(10)),
                     beforeRefresh);
    DOCTEST_CHECK_FALSE(refresh.refreshItems({"x", "y"}));
    DOCTEST_CHECK_FALSE(refresh.isRunning());

    // 间隔吸附：非法回默认，非档位就近吸附。
    DOCTEST_CHECK_EQ(wp::snapRotationIntervalSec(299), 300);
    DOCTEST_CHECK_EQ(wp::snapRotationIntervalSec(450), 300);
    DOCTEST_CHECK_EQ(wp::snapRotationIntervalSec(480), 600);
    DOCTEST_CHECK_EQ(wp::snapRotationIntervalSec(3300), 3600);
    DOCTEST_CHECK_EQ(wp::snapRotationIntervalSec(0), 300);
    DOCTEST_CHECK_EQ(wp::snapRotationIntervalSec(-5), 300);
    DOCTEST_CHECK_EQ(wp::snapRotationIntervalSec(7200), 7200);
    return true;
})

// 防：删除失败回滚（need356 F-04）用不上定位 API / focusPath 定位错项 / 洗牌袋不失效
// 导致下一拍跳到删除前清单洗出的旧项。
REGISTER_TEST(wallpaper_rotation_focus_path_restores_previous,
              "wallpaper core: rotation focusPath 回滚定位/路径不存在/洗牌袋失效", {
    using Clock = wp::RotationClock;
    const Clock::time_point base = Clock::time_point(std::chrono::seconds(30000));

    // 列表循环：切到 b 后回滚定位回 a，计时按新起点重排。
    wp::RotationController list(11);
    list.setItems({"a", "b", "c"});
    list.setMode(wp::PlayMode::LoopList);
    DOCTEST_CHECK_EQ(list.start(base).value(), std::string("a"));
    DOCTEST_CHECK_EQ(list.advanceNow(base).value(), std::string("b"));
    DOCTEST_CHECK(list.focusPath("a", base + std::chrono::seconds(10)));
    DOCTEST_CHECK_EQ(list.currentPath().value(), std::string("a"));
    // 重排后剩余 = 完整间隔（不是接着 b 的剩余）
    DOCTEST_CHECK_EQ(list.secondsUntilNextRotation(base + std::chrono::seconds(10)), 300);

    // 路径不存在 → false，当前项不变（调用方放弃回滚）。
    DOCTEST_CHECK_FALSE(list.focusPath("zzz", base + std::chrono::seconds(20)));
    DOCTEST_CHECK_EQ(list.currentPath().value(), std::string("a"));

    // 洗牌：focusPath 必须清空洗牌袋（下一拍重新洗一轮，而不是接着旧袋游标走）。
    // ⚠ 不断言「下一拍不会是 c」：洗牌模式重新洗后 c 排在最前是合法结果，且
    // std::shuffle 的序列依赖标准库实现（macOS libc++ 与 Windows MinGW libstdc++
    // 结果不同）——按具体项断言会变成平台相关的假绿/假红（CI 44857988863 实证：
    // 同一用例 macOS 绿、Windows 红）。真正要锁的是「袋被重建」这个契约：
    // 回滚后连推 items 数那么多拍，各项恰好抽到一次。
    wp::RotationController shuffle(42);
    shuffle.setItems({"a", "b", "c"});
    shuffle.setMode(wp::PlayMode::Shuffle);
    DOCTEST_CHECK(shuffle.start(base).has_value());
    DOCTEST_CHECK(shuffle.focusPath("c", base + std::chrono::seconds(10)));
    DOCTEST_CHECK_EQ(shuffle.currentPath().value(), std::string("c"));
    // 袋已重建：接下来 3 拍必须把 {a,b,c} 各抽到恰好一次（任何重复/遗漏都说明
    // 旧袋残留或重建失败）。
    std::set<std::string> drawn;
    for (int index = 0; index < 3; ++index) {
        const auto next = shuffle.advanceNow(base + std::chrono::seconds(10));
        DOCTEST_REQUIRE(next.has_value());
        drawn.insert(*next);
    }
    DOCTEST_CHECK_EQ(drawn.size(), static_cast<std::size_t>(3));
    DOCTEST_CHECK_EQ(drawn.count("a"), static_cast<std::size_t>(1));
    DOCTEST_CHECK_EQ(drawn.count("b"), static_cast<std::size_t>(1));
    DOCTEST_CHECK_EQ(drawn.count("c"), static_cast<std::size_t>(1));
    return true;
})

// 防：删除成功后已删项仍留在轮换清单里被 tick/「下一个」重新装载（桌面黑屏）。
// dropItem 必须真把它摘掉，且下标不越界、清单空时退出运行态。
REGISTER_TEST(wallpaper_rotation_drop_item_after_delete,
              "wallpaper core: rotation dropItem 摘掉已删项且不越界", {
    using Clock = wp::RotationClock;
    const Clock::time_point base = Clock::time_point(std::chrono::seconds(40000));

    wp::RotationController list(7);
    list.setItems({"a", "b", "c"});
    list.setMode(wp::PlayMode::LoopList);
    DOCTEST_REQUIRE_EQ(list.start(base).value(), std::string("a"));
    DOCTEST_CHECK(list.dropItem("a"));
    DOCTEST_CHECK_EQ(list.itemCount(), static_cast<std::size_t>(2));
    // 之后无论怎么推进都不许再出现 a（这是本用例的核心：已删项不得被 tick 重装）
    for (int index = 0; index < 4; ++index) {
        const auto next = list.advanceNow(base + std::chrono::seconds(10));
        DOCTEST_REQUIRE(next.has_value());
        DOCTEST_CHECK(*next != std::string("a"));
    }
    // 幂等：已摘掉的再摘返回 false，不崩
    DOCTEST_CHECK_FALSE(list.dropItem("a"));
    // 摘空 → 退出运行态
    DOCTEST_CHECK(list.dropItem("b"));
    DOCTEST_CHECK(list.dropItem("c"));
    DOCTEST_CHECK_EQ(list.itemCount(), static_cast<std::size_t>(0));
    DOCTEST_CHECK_FALSE(list.isRunning());
    return true;
})

// 防：图片进混合池后破坏既有选择模型——列表循环跨类型按字典序轮转 / LoopSingle 到点
// 必须停在图片项（tick 不产生装载）、手动 next 才跨过图片 / 洗牌一轮不重复 /
// 空视频纯图片清单与普通清单同语义。
REGISTER_TEST(wallpaper_core_rotation_mixed_pool,
              "wallpaper core: rotation 混合池（视频+图片）三模式与 LoopSingle 图片行为", {
    using Clock = wp::RotationClock;
    const Clock::time_point base = Clock::time_point(std::chrono::seconds(20000));

    // 列表循环跨类型平等参与：a.mp4 → b.png → c.mp4 → a.mp4。
    wp::RotationController list(7);
    list.setItems({"a.mp4", "b.png", "c.mp4"});
    list.setMode(wp::PlayMode::LoopList);
    DOCTEST_CHECK_EQ(list.start(base).value(), std::string("a.mp4"));
    DOCTEST_CHECK_EQ(list.advanceNow(base).value(), std::string("b.png"));
    DOCTEST_CHECK_EQ(list.advanceNow(base).value(), std::string("c.mp4"));
    DOCTEST_CHECK_EQ(list.advanceNow(base).value(), std::string("a.mp4"));

    // LoopSingle 图片行为：首项是图片 → 到点不推进不装载；手动「下一个」才跨回视频。
    wp::RotationController single(1);
    single.setItems({"a.png", "b.mp4"});
    single.setMode(wp::PlayMode::LoopSingle);
    DOCTEST_CHECK_EQ(single.start(base).value(), std::string("a.png"));
    DOCTEST_CHECK_FALSE(single.tick(base + std::chrono::seconds(300)).has_value());
    DOCTEST_CHECK_EQ(single.currentPath().value(), std::string("a.png"));
    DOCTEST_CHECK_EQ(single.secondsUntilNextRotation(base + std::chrono::seconds(300)), -1);
    DOCTEST_CHECK_EQ(single.advanceNow(base + std::chrono::seconds(300)).value(),
                     std::string("b.mp4"));

    // 洗牌：混合池一轮内不重复。
    wp::RotationController shuffle(42);
    shuffle.setItems({"a.mp4", "b.png", "c.jpg", "d.mp4"});
    shuffle.setMode(wp::PlayMode::Shuffle);
    std::set<std::string> drawn;
    drawn.insert(shuffle.start(base).value());
    for (int index = 0; index < 3; ++index) {
        const auto next = shuffle.advanceNow(base);
        DOCTEST_REQUIRE(next.has_value());
        drawn.insert(*next);
    }
    DOCTEST_CHECK_EQ(drawn.size(), static_cast<std::size_t>(4));

    // 空视频纯图片清单：列表循环到点换图，与普通清单同语义。
    wp::RotationController imagesOnly(3);
    imagesOnly.setItems({"i1.jpg", "i2.png"});
    imagesOnly.setMode(wp::PlayMode::LoopList);
    DOCTEST_CHECK_EQ(imagesOnly.start(base).value(), std::string("i1.jpg"));
    DOCTEST_CHECK_EQ(imagesOnly.tick(base + std::chrono::seconds(300)).value(),
                     std::string("i2.png"));
    DOCTEST_CHECK_EQ(imagesOnly.secondsUntilNextRotation(base + std::chrono::seconds(300)), 300);
    return true;
})

// 防：多原因互相覆盖 / 锚点在暂停期间被重写 / 幂等 set 重复 seek /
// 手动暂停被算进系统原因（UI 会错误显示原因 chip）/ 电池开关关闭仍让路。
REGISTER_TEST(wallpaper_core_arbiter, "wallpaper core: arbiter 并集/锚点/幂等/手动暂停独立/电池门控", {
    wp::HoldArbiter arbiter;
    DOCTEST_CHECK(arbiter.shouldPlay());

    DOCTEST_CHECK(arbiter.setSystemReason(wp::HoldReason::Fullscreen, true, 12.0f));
    DOCTEST_CHECK(arbiter.setSystemReason(wp::HoldReason::ScreenLocked, true, 99.0f));
    const wp::HoldReasonSet both = wp::holdReasonBit(wp::HoldReason::Fullscreen) |
                                   wp::holdReasonBit(wp::HoldReason::ScreenLocked);
    DOCTEST_CHECK_EQ(arbiter.systemHolds(), both);
    DOCTEST_CHECK_FALSE(arbiter.shouldPlay());

    // 幂等：重复置位不重写锚点。
    DOCTEST_CHECK_FALSE(arbiter.setSystemReason(wp::HoldReason::Fullscreen, true, 42.0f));
    DOCTEST_CHECK_EQ(arbiter.anchorSec(), 12.0f);

    // 解除一个原因仍被另一个原因拦住，不产生 seek。
    DOCTEST_CHECK(arbiter.setSystemReason(wp::HoldReason::Fullscreen, false, 0.0f));
    float seekSeconds = -1.0f;
    DOCTEST_CHECK_FALSE(arbiter.takeResumeSeek(&seekSeconds));
    DOCTEST_CHECK_FALSE(arbiter.shouldPlay());

    // 全部解除才 seek 回锚点，且只消费一次。
    DOCTEST_CHECK(arbiter.setSystemReason(wp::HoldReason::ScreenLocked, false, 0.0f));
    DOCTEST_CHECK(arbiter.takeResumeSeek(&seekSeconds));
    DOCTEST_CHECK_EQ(seekSeconds, 12.0f);
    DOCTEST_CHECK_FALSE(arbiter.takeResumeSeek(&seekSeconds));

    // 手动暂停：参与暂停判定，但不产生系统原因。
    wp::HoldArbiter manual;
    DOCTEST_CHECK(manual.setManualPause(true, 5.0f));
    DOCTEST_CHECK(manual.held());
    DOCTEST_CHECK(manual.manuallyPaused());
    DOCTEST_CHECK_EQ(manual.systemHolds(), static_cast<wp::HoldReasonSet>(0));
    DOCTEST_CHECK_FALSE(manual.setManualPause(true, 8.0f));
    DOCTEST_CHECK_EQ(manual.anchorSec(), 5.0f);
    DOCTEST_CHECK(manual.setManualPause(false, 0.0f));
    DOCTEST_CHECK_FALSE(manual.held());
    DOCTEST_CHECK(manual.takeResumeSeek(&seekSeconds));
    DOCTEST_CHECK_EQ(seekSeconds, 5.0f);

    // 电池门控。
    wp::HoldArbiter battery;
    DOCTEST_CHECK_FALSE(battery.setSystemReason(wp::HoldReason::Battery, true, 3.0f));
    DOCTEST_CHECK_EQ(battery.systemHolds(), static_cast<wp::HoldReasonSet>(0));
    battery.setPauseOnBattery(true);
    DOCTEST_CHECK(battery.setSystemReason(wp::HoldReason::Battery, true, 3.0f));
    DOCTEST_CHECK(battery.held());
    battery.setPauseOnBattery(false);  // 关闭瞬间移除已存在的电池位
    DOCTEST_CHECK_FALSE(battery.held());
    DOCTEST_CHECK(battery.takeResumeSeek(&seekSeconds));
    DOCTEST_CHECK_EQ(seekSeconds, 3.0f);
    return true;
})

// 防：watcher 全接线后四路原因叠加/部分解除/解除顺序错乱——UI 原因集合与恢复
// seek 时机漂移（锚点必须只在第一路写入、seek 只在全解除时产生一次、电池门控
// 与其它位共存时关门只摘电池位）。
REGISTER_TEST(wallpaper_core_arbiter_matrix,
              "wallpaper core: arbiter 四路组合矩阵（叠加/部分解除/单次 seek/电池门控共存）", {
    float seek = -1.0f;

    // 四路同时压上：锚点只在第一路写入，重复事件不覆盖。
    wp::HoldArbiter four;
    four.setPauseOnBattery(true);
    DOCTEST_CHECK(four.setSystemReason(wp::HoldReason::Fullscreen, true, 10.0f));
    DOCTEST_CHECK(four.setSystemReason(wp::HoldReason::Battery, true, 20.0f));
    DOCTEST_CHECK(four.setSystemReason(wp::HoldReason::ScreenLocked, true, 30.0f));
    DOCTEST_CHECK(four.setSystemReason(wp::HoldReason::DisplayAsleep, true, 40.0f));
    const wp::HoldReasonSet allFour =
        wp::holdReasonBit(wp::HoldReason::Fullscreen) |
        wp::holdReasonBit(wp::HoldReason::ScreenLocked) |
        wp::holdReasonBit(wp::HoldReason::DisplayAsleep) |
        wp::holdReasonBit(wp::HoldReason::Battery);
    DOCTEST_CHECK_EQ(four.systemHolds(), allFour);
    DOCTEST_CHECK_FALSE(four.shouldPlay());
    DOCTEST_CHECK_EQ(four.anchorSec(), 10.0f);

    // 子集解除仍被其余原因拦住，不产生 seek。
    DOCTEST_CHECK(four.setSystemReason(wp::HoldReason::Fullscreen, false, 0.0f));
    DOCTEST_CHECK(four.setSystemReason(wp::HoldReason::Battery, false, 0.0f));
    DOCTEST_CHECK_FALSE(four.takeResumeSeek(&seek));
    DOCTEST_CHECK_FALSE(four.shouldPlay());
    DOCTEST_CHECK_EQ(four.systemHolds(),
                     wp::holdReasonBit(wp::HoldReason::ScreenLocked) |
                         wp::holdReasonBit(wp::HoldReason::DisplayAsleep));

    // 全解除才产生一次 seek，目标 = 首锚点。
    DOCTEST_CHECK(four.setSystemReason(wp::HoldReason::ScreenLocked, false, 0.0f));
    DOCTEST_CHECK_FALSE(four.shouldPlay());
    DOCTEST_CHECK(four.setSystemReason(wp::HoldReason::DisplayAsleep, false, 0.0f));
    DOCTEST_CHECK(four.shouldPlay());
    DOCTEST_CHECK(four.takeResumeSeek(&seek));
    DOCTEST_CHECK_EQ(seek, 10.0f);
    DOCTEST_CHECK_FALSE(four.takeResumeSeek(&seek));

    // 解除顺序不影响语义：先解除的不是锚点来源位时，锚点保持首次值。
    wp::HoldArbiter order;
    order.setPauseOnBattery(true);
    DOCTEST_CHECK(order.setSystemReason(wp::HoldReason::Battery, true, 5.0f));
    DOCTEST_CHECK(order.setSystemReason(wp::HoldReason::Fullscreen, true, 9.0f));
    DOCTEST_CHECK(order.setSystemReason(wp::HoldReason::Battery, false, 0.0f));
    DOCTEST_CHECK_FALSE(order.shouldPlay());  // 全屏仍拦
    DOCTEST_CHECK_EQ(order.anchorSec(), 5.0f);
    DOCTEST_CHECK(order.setSystemReason(wp::HoldReason::Fullscreen, false, 0.0f));
    DOCTEST_CHECK(order.takeResumeSeek(&seek));
    DOCTEST_CHECK_EQ(seek, 5.0f);

    // 电池门控与其它位共存：关门只摘电池位，不解除整体暂停、不产生 seek。
    wp::HoldArbiter coexist;
    coexist.setPauseOnBattery(true);
    DOCTEST_CHECK(coexist.setSystemReason(wp::HoldReason::Battery, true, 7.0f));
    DOCTEST_CHECK(coexist.setSystemReason(wp::HoldReason::ScreenLocked, true, 8.0f));
    coexist.setPauseOnBattery(false);
    DOCTEST_CHECK_EQ(coexist.systemHolds(),
                     wp::holdReasonBit(wp::HoldReason::ScreenLocked));
    DOCTEST_CHECK_FALSE(coexist.shouldPlay());
    DOCTEST_CHECK_FALSE(coexist.takeResumeSeek(&seek));
    DOCTEST_CHECK(coexist.setSystemReason(wp::HoldReason::ScreenLocked, false, 0.0f));
    DOCTEST_CHECK(coexist.takeResumeSeek(&seek));
    DOCTEST_CHECK_EQ(seek, 7.0f);
    return true;
})

// 防：四态判定把「未配置」和「目录不在」混淆 / 0 条被当成可播。
REGISTER_TEST(wallpaper_core_availability, "wallpaper core: availability 空路径/不存在/0 可播/可用", {
    using wp::Availability;
    using wp::LibraryScanStatus;
    DOCTEST_CHECK(wp::evaluateAvailability(false, LibraryScanStatus::Ok, 5) ==
                  Availability::FolderUnconfigured);
    DOCTEST_CHECK(wp::evaluateAvailability(false, LibraryScanStatus::Missing, 0) ==
                  Availability::FolderUnconfigured);
    DOCTEST_CHECK(wp::evaluateAvailability(true, LibraryScanStatus::Missing, 0) ==
                  Availability::FolderMissing);
    DOCTEST_CHECK(wp::evaluateAvailability(true, LibraryScanStatus::Unreadable, 0) ==
                  Availability::FolderMissing);
    DOCTEST_CHECK(wp::evaluateAvailability(true, LibraryScanStatus::Ok, 0) ==
                  Availability::NoPlayableVideos);
    DOCTEST_CHECK(wp::evaluateAvailability(true, LibraryScanStatus::Ok, 2) ==
                  Availability::Playing);
    DOCTEST_CHECK(wp::shouldShowWallpaper(Availability::Playing));
    DOCTEST_CHECK_FALSE(wp::shouldShowWallpaper(Availability::NoPlayableVideos));
    return true;
})

// 防：扩展名白名单漏大小写 / 递归漏子目录 / 隐藏文件混入 / 符号链接把目录带出根 /
// 入口上限失效导致超大目录卡死 UI。
REGISTER_TEST(wallpaper_core_video_library, "wallpaper core: video_library 扩展名/递归/隐藏/符号链接/上限", {
    test_support::TempDir dir("wallpaper_video_library");
    const fs::path root = dir.path / "library";
    fs::create_directories(root / "sub");
    fs::create_directories(root / ".hidden_dir");
    writeTextFile(root / "a.mp4", "x");
    writeTextFile(root / "b.MOV", "x");
    writeTextFile(root / "c.m4v", "x");
    writeTextFile(root / "d.mkv", "x");
    writeTextFile(root / "sub" / "e.mp4", "x");
    writeTextFile(root / ".hidden.mp4", "x");
    writeTextFile(root / ".hidden_dir" / "f.mp4", "x");

    std::error_code linkError;
    fs::create_symlink(root / "a.mp4", root / "link.mp4", linkError);
    const bool symlinkCreated = !linkError;

    const wp::VideoScanResult result = wp::scanVideoLibrary(root);
    DOCTEST_CHECK(result.status == wp::LibraryScanStatus::Ok);
    const std::set<std::string> names = fileNames(result.files);
    DOCTEST_CHECK(names.count("a.mp4") == 1);
    DOCTEST_CHECK(names.count("b.MOV") == 1);
    DOCTEST_CHECK(names.count("c.m4v") == 1);
    DOCTEST_CHECK(names.count("e.mp4") == 1);
    DOCTEST_CHECK(names.count("d.mkv") == 0);
    DOCTEST_CHECK(names.count(".hidden.mp4") == 0);
    DOCTEST_CHECK(names.count("f.mp4") == 0);
    DOCTEST_CHECK_EQ(result.files.size(), static_cast<std::size_t>(4));
    DOCTEST_CHECK_EQ(result.extensionRejected, static_cast<std::size_t>(1));
    if (symlinkCreated) {
        DOCTEST_CHECK(names.count("link.mp4") == 0);
        DOCTEST_CHECK(result.skippedSymlinks >= static_cast<std::size_t>(1));
    } else {
        std::cout << "[SKIP] wallpaper symlink case (create_symlink denied)\n";
    }

    // 入口上限：cap=3 时最多处理 3 个目录条目。
    const fs::path capped = dir.path / "capped";
    fs::create_directories(capped);
    for (int index = 0; index < 5; ++index) {
        writeTextFile(capped / ("v" + std::to_string(index) + ".mp4"), "x");
    }
    const wp::VideoScanResult cappedResult = wp::scanVideoLibrary(capped, 3);
    DOCTEST_CHECK(cappedResult.hitEntryCap);
    DOCTEST_CHECK_EQ(cappedResult.files.size(), static_cast<std::size_t>(3));

    DOCTEST_CHECK(wp::scanVideoLibrary(dir.path / "does-not-exist").status ==
                  wp::LibraryScanStatus::Missing);
    DOCTEST_CHECK(wp::scanVideoLibrary(root / "a.mp4").status ==
                  wp::LibraryScanStatus::Unreadable);
    return true;
})

// 防：图片扩展名白名单错 / 统计三格口径漂移 / 无探针注入时误过滤（core 直调
// 默认不过滤，生产路径才由 service 注入平台探针）。
REGISTER_TEST(wallpaper_core_image_library, "wallpaper core: image_library 扩展名/递归/统计/隐藏", {
    test_support::TempDir dir("wallpaper_image_library");
    const fs::path root = dir.path / "library";
    fs::create_directories(root / "sub");
    fs::create_directories(root / ".hidden_dir");
    writeTextFile(root / "a.jpg", "x");
    writeTextFile(root / "b.JPEG", "x");
    writeTextFile(root / "c.png", "x");
    writeTextFile(root / "d.webp", "x");
    writeTextFile(root / "e.heic", "x");
    writeTextFile(root / "f.gif", "x");
    writeTextFile(root / "sub" / "g.jpg", "x");
    writeTextFile(root / ".secret.png", "x");
    writeTextFile(root / ".hidden_dir" / "h.png", "x");

    const wp::ImageScanResult result = wp::scanImageLibrary(root, 8294400);
    DOCTEST_CHECK(result.status == wp::LibraryScanStatus::Ok);
    const std::set<std::string> names = fileNames(result.files);
    DOCTEST_CHECK(names.count("a.jpg") == 1);
    DOCTEST_CHECK(names.count("b.JPEG") == 1);
    DOCTEST_CHECK(names.count("c.png") == 1);
    DOCTEST_CHECK(names.count("d.webp") == 1);
    DOCTEST_CHECK(names.count("e.heic") == 1);
    DOCTEST_CHECK(names.count("g.jpg") == 1);
    DOCTEST_CHECK(names.count("f.gif") == 0);
    DOCTEST_CHECK(names.count(".secret.png") == 0);
    DOCTEST_CHECK(names.count("h.png") == 0);
    DOCTEST_CHECK_EQ(result.total, 6);
    DOCTEST_CHECK_EQ(result.passing, 6);  // 无探针注入：passing 恒等于 total（不过滤）
    DOCTEST_CHECK_EQ(result.filtered, 0);
    DOCTEST_CHECK_EQ(result.extensionRejected, static_cast<std::size_t>(1));
    return true;
})

// 防：像素档过滤逻辑漂移——unknown 语义（解码失败不过滤，宁滥勿缺）/ 档位线
// 恰好过线按 ≥ / 过滤只影响 passing 不动 total / files 只含 passing /
// minPixels<=0 关闭过滤。探针用夹具自带的 IHDR 解析（跨平台确定），等价于
// 平台层 WIC 的成功/失败两态。
REGISTER_TEST(wallpaper_core_image_filter,
              "wallpaper core: image_library 像素档过滤（假探针 unknown 不过滤/档位分流/计数三格）", {
    test_support::TempDir dir("wallpaper_image_filter");
    const fs::path root = dir.path / "library";
    fs::create_directories(root / "sub");
    test_support::writeMinimalPng(root / "small.png", 64, 64);       // 4,096 px
    test_support::writeMinimalPng(root / "big.png", 2560, 1440);     // 3,686,400 px（恰 2K 档）
    test_support::writeMinimalPng(root / "sub" / "tiny.jpg", 10, 10);
    test_support::writeMinimalPng(root / "opaque.webp", 1920, 1080); // 2,073,600 px（恰 1080P 档）
    test_support::writeTextFile(root / "broken.png", "not a png at all");

    const auto headerProbe = [](const std::string& path) -> wp::ProbedImageSize {
        std::ifstream in(path, std::ios::binary);
        if (!in) return {};
        unsigned char head[24] = {};
        in.read(reinterpret_cast<char*>(head), static_cast<std::streamsize>(sizeof(head)));
        if (in.gcount() < 24) return {};
        static const unsigned char kSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
        for (int i = 0; i < 8; ++i) {
            if (head[i] != kSig[i]) return {};  // 签名不符 = unknown（WIC 拒开同语义）
        }
        const auto be32 = [&head](int offset) {
            return static_cast<int>((static_cast<unsigned>(head[offset]) << 24) |
                                    (static_cast<unsigned>(head[offset + 1]) << 16) |
                                    (static_cast<unsigned>(head[offset + 2]) << 8) |
                                    static_cast<unsigned>(head[offset + 3]));
        };
        wp::ProbedImageSize size;
        size.known = true;
        size.width = be32(16);
        size.height = be32(20);
        return size;
    };

    // 2K 档：big 恰好过线（≥）；small/tiny/opaque 被滤；broken unknown 不过滤。
    const wp::ImageScanResult at2K =
        wp::scanImageLibrary(root, 3686400, 1000, {}, headerProbe);
    DOCTEST_CHECK(at2K.status == wp::LibraryScanStatus::Ok);
    const std::set<std::string> names2K = fileNames(at2K.files);
    DOCTEST_CHECK(names2K.count("big.png") == 1);
    DOCTEST_CHECK(names2K.count("broken.png") == 1);
    DOCTEST_CHECK(names2K.count("small.png") == 0);
    DOCTEST_CHECK(names2K.count("tiny.jpg") == 0);
    DOCTEST_CHECK(names2K.count("opaque.webp") == 0);
    DOCTEST_CHECK_EQ(at2K.total, 5);
    DOCTEST_CHECK_EQ(at2K.passing, 2);
    DOCTEST_CHECK_EQ(at2K.filtered, 3);

    // 1080P 档：opaque 恰好过线（≥），big 仍在池。
    const wp::ImageScanResult at1080 =
        wp::scanImageLibrary(root, 2073600, 1000, {}, headerProbe);
    DOCTEST_CHECK_EQ(at1080.passing, 3);
    DOCTEST_CHECK_EQ(at1080.filtered, 2);
    const std::set<std::string> names1080 = fileNames(at1080.files);
    DOCTEST_CHECK(names1080.count("opaque.webp") == 1);
    DOCTEST_CHECK(names1080.count("big.png") == 1);

    // minPixels <= 0：过滤关闭，探针不调用（passing == total）。
    const wp::ImageScanResult unfiltered =
        wp::scanImageLibrary(root, 0, 1000, {}, headerProbe);
    DOCTEST_CHECK_EQ(unfiltered.total, 5);
    DOCTEST_CHECK_EQ(unfiltered.passing, 5);
    DOCTEST_CHECK_EQ(unfiltered.filtered, 0);
    DOCTEST_CHECK_EQ(unfiltered.files.size(), static_cast<std::size_t>(5));
    return true;
})

// 防：UI 文案两套来源不一致 / 间隔 60 分钟显示成「60 分钟」/ 暂停仍显示倒计时 /
// 手动暂停错误显示原因 / 文案里漏进文件名。
REGISTER_TEST(wallpaper_core_presentation, "wallpaper core: presentation 标签/格式/倒计时/空态/无文件名", {
    using namespace module::wallpaper::presentation;

    DOCTEST_CHECK_EQ(playModeLabel(wp::PlayMode::LoopSingle, wp::WallpaperKind::Video),
                     std::string("单循环"));
    DOCTEST_CHECK_EQ(playModeLabel(wp::PlayMode::LoopList, wp::WallpaperKind::Video),
                     std::string("列表循环"));
    DOCTEST_CHECK_EQ(playModeLabel(wp::PlayMode::Shuffle, wp::WallpaperKind::Video),
                     std::string("随机"));
    DOCTEST_CHECK_EQ(playModeLabel(wp::PlayMode::LoopSingle, wp::WallpaperKind::Image),
                     std::string("单张不变"));
    DOCTEST_CHECK_EQ(playModeLabel(wp::PlayMode::LoopList, wp::WallpaperKind::Image),
                     std::string("顺序轮播"));
    DOCTEST_CHECK_EQ(playModeLabel(wp::PlayMode::Shuffle, wp::WallpaperKind::Image),
                     std::string("随机轮播"));

    DOCTEST_CHECK_EQ(rotationIntervalLabel(300), std::string("5 分钟"));
    DOCTEST_CHECK_EQ(rotationIntervalLabel(600), std::string("10 分钟"));
    DOCTEST_CHECK_EQ(rotationIntervalLabel(3600), std::string("1 小时"));
    DOCTEST_CHECK_EQ(rotationIntervalLabel(7200), std::string("2 小时"));
    DOCTEST_CHECK_EQ(rotationIntervalLabel(299), std::string("5 分钟"));

    DOCTEST_CHECK_EQ(rateLabel(1.0f), std::string("1.00×"));
    DOCTEST_CHECK_EQ(rateLabel(0.1f), std::string("0.50×"));
    DOCTEST_CHECK_EQ(rateLabel(3.0f), std::string("2.00×"));
    DOCTEST_CHECK_EQ(volumeLabel(0.42f), std::string("42%"));
    DOCTEST_CHECK_EQ(volumeLabel(1.2f), std::string("100%"));

    DOCTEST_CHECK_EQ(countdownLabel(wp::WallpaperKind::Video, wp::PlayMode::LoopList, false, 272),
                     std::string("距下次换片 04:32"));
    DOCTEST_CHECK_EQ(countdownLabel(wp::WallpaperKind::Image, wp::PlayMode::Shuffle, false, 8),
                     std::string("距下次换图 00:08"));
    DOCTEST_CHECK_EQ(countdownLabel(wp::WallpaperKind::Video, wp::PlayMode::LoopSingle, false, -1),
                     std::string("不轮换"));
    DOCTEST_CHECK_EQ(countdownLabel(wp::WallpaperKind::Video, wp::PlayMode::LoopList, true, 180),
                     std::string("等待恢复"));

    // 空态三变体关键句。
    const auto unconfigured = emptyStateCopy(wp::Availability::FolderUnconfigured,
                                             wp::WallpaperKind::Video);
    DOCTEST_REQUIRE(unconfigured.has_value());
    DOCTEST_CHECK_EQ(unconfigured->title, std::string("还没有设置壁纸文件夹"));
    DOCTEST_CHECK_EQ(unconfigured->primaryAction, std::string("选择文件夹…"));
    DOCTEST_CHECK_EQ(unconfigured->secondaryAction, std::string("重新扫描"));
    const auto missing = emptyStateCopy(wp::Availability::FolderMissing, wp::WallpaperKind::Image);
    DOCTEST_REQUIRE(missing.has_value());
    DOCTEST_CHECK_EQ(missing->title, std::string("壁纸文件夹找不到了"));
    DOCTEST_CHECK_EQ(missing->primaryAction, std::string("重新选择…"));
    DOCTEST_CHECK_EQ(missing->secondaryAction, std::string("重新扫描"));
    const auto emptyVideo = emptyStateCopy(wp::Availability::NoPlayableVideos,
                                           wp::WallpaperKind::Video);
    DOCTEST_REQUIRE(emptyVideo.has_value());
    DOCTEST_CHECK_EQ(emptyVideo->title, std::string("这个文件夹里没有能播的视频"));
    DOCTEST_CHECK_EQ(emptyVideo->primaryAction, std::string("更换文件夹"));
    DOCTEST_CHECK_EQ(emptyVideo->secondaryAction, std::string("重新扫描"));
    DOCTEST_CHECK(emptyVideo->reason.find("转码") == std::string::npos);
    const auto emptyImage = emptyStateCopy(wp::Availability::NoPlayableVideos,
                                           wp::WallpaperKind::Image);
    DOCTEST_REQUIRE(emptyImage.has_value());
    DOCTEST_CHECK_EQ(emptyImage->title, std::string("没有符合条件的图片"));
    DOCTEST_CHECK_EQ(emptyImage->primaryAction, std::string("更换文件夹"));
    // 档位过滤已落地：空态如实说明档位口径（F1 反转——旧「后续版本」口径回潮即红）。
    DOCTEST_CHECK(emptyImage->reason.find("低于分辨率档位") != std::string::npos);
    DOCTEST_CHECK(emptyImage->reason.find("后续版本") == std::string::npos);
    // 未配置的图片变体标题必须按来源分派（不能复用视频文案）。
    const auto unconfiguredImage = emptyStateCopy(wp::Availability::FolderUnconfigured,
                                                  wp::WallpaperKind::Image);
    DOCTEST_REQUIRE(unconfiguredImage.has_value());
    DOCTEST_CHECK_EQ(unconfiguredImage->title, std::string("还没有设置图片文件夹"));
    DOCTEST_CHECK_FALSE(emptyStateCopy(wp::Availability::Playing, wp::WallpaperKind::Video)
                            .has_value());

    // 状态标题/副题与原因拼接。
    wp::presentation::StatusInput playing;
    playing.kind = wp::WallpaperKind::Video;
    playing.availability = wp::Availability::Playing;
    playing.mode = wp::PlayMode::LoopList;
    playing.itemCount = 12;
    playing.rotationIntervalSec = 600;
    DOCTEST_CHECK_EQ(statusTitle(playing), std::string("正在播放 · 列表循环"));
    DOCTEST_CHECK_EQ(statusSubtitle(playing), std::string("12 个视频 · 每 10 分钟换一个"));
    playing.kind = wp::WallpaperKind::Image;
    playing.mode = wp::PlayMode::LoopSingle;
    playing.itemCount = 3;
    DOCTEST_CHECK_EQ(statusTitle(playing), std::string("正在显示 · 单张不变"));
    DOCTEST_CHECK_EQ(statusSubtitle(playing), std::string("3 张图片 · 单张不变"));

    wp::presentation::StatusInput manualPaused = playing;
    manualPaused.paused = true;
    manualPaused.manualPaused = true;
    DOCTEST_CHECK_EQ(statusTitle(manualPaused), std::string("已暂停"));
    DOCTEST_CHECK_EQ(statusSubtitle(manualPaused), std::string("点『继续』恢复播放。"));

    wp::presentation::StatusInput held = playing;
    held.paused = true;
    held.systemHolds = wp::holdReasonBit(wp::HoldReason::Fullscreen) |
                       wp::holdReasonBit(wp::HoldReason::ScreenLocked);
    DOCTEST_CHECK_EQ(statusTitle(held),
                     std::string("已暂停 · 检测到全屏/最大化窗口、屏幕已锁定"));
    DOCTEST_CHECK_EQ(statusSubtitle(held),
                     std::string("条件解除后自动续播，不会从头开始。"));

    // 手动暂停位混进 systemHolds 时不产生原因文案（防 UI 错误 chip）。
    DOCTEST_CHECK_EQ(holdReasonsLabel(wp::holdReasonBit(wp::HoldReason::ManualPause)),
                     std::string());

    DOCTEST_CHECK_EQ(libraryCountLabel(wp::WallpaperKind::Video, 2), std::string("2 个视频"));
    DOCTEST_CHECK_EQ(libraryCountLabel(wp::WallpaperKind::Image, 3), std::string("3 张可用图片"));

    // 文案不含文件名（本模块所有文案函数都不接收路径；这里锁住产出形状）。
    const std::string all = statusTitle(playing) + statusSubtitle(playing) +
                            countdownLabel(wp::WallpaperKind::Image, wp::PlayMode::Shuffle,
                                           false, 60) +
                            unconfigured->reason;
    DOCTEST_CHECK(all.find(".mp4") == std::string::npos);
    DOCTEST_CHECK(all.find(".png") == std::string::npos);
    return true;
})

// 防（need:311 F2/F3/F5/F6）：缓存判定矩阵——开关 × 文件大小 × 视频/图片；
// 512MB 边界含边界值；超限/未知大小回落且给中文原因。删掉判定里的任一分支本用例即红。
REGISTER_TEST(wallpaper_core_video_mem_cache_decision,
              "wallpaper core: 视频内存缓存判定（开关×大小×图片，512MB 边界/回落原因）", {
    namespace vc = wp;
    using wp::decideVideoMemCache;
    using wp::kVideoMemCacheLimitBytes;
    const std::uint64_t limit = kVideoMemCacheLimitBytes;
    DOCTEST_CHECK_EQ(limit, 512ull * 1024ull * 1024ull);

    // 关：一律直读，原因「开关关闭」。
    DOCTEST_CHECK_FALSE(decideVideoMemCache(false, true, true, 1024).useMemory);
    DOCTEST_CHECK_EQ(decideVideoMemCache(false, true, true, 1024).reason,
                     std::string("开关关闭"));
    // 图片条目恒不缓存（F6）。
    DOCTEST_CHECK_FALSE(decideVideoMemCache(true, false, true, 1024).useMemory);
    DOCTEST_CHECK_EQ(decideVideoMemCache(true, false, true, 1024).reason,
                     std::string("非视频条目"));
    // stat 失败：回落 + 原因。
    DOCTEST_CHECK_FALSE(decideVideoMemCache(true, true, false, 0).useMemory);
    DOCTEST_CHECK_EQ(decideVideoMemCache(true, true, false, 0).reason,
                     std::string("无法读取文件大小"));
    // 上限边界：恰好 512MB 缓存；+1 字节回落（D2「超限忽略」）。
    const wp::VideoMemCacheDecision atLimit = decideVideoMemCache(true, true, true, limit);
    DOCTEST_CHECK(atLimit.useMemory);
    DOCTEST_CHECK_EQ(atLimit.fileBytes, limit);
    DOCTEST_CHECK(atLimit.reason.empty());
    const wp::VideoMemCacheDecision overLimit =
        decideVideoMemCache(true, true, true, limit + 1);
    DOCTEST_CHECK_FALSE(overLimit.useMemory);
    DOCTEST_CHECK_EQ(overLimit.reason, std::string("文件超过 512MB 上限"));

    // 扩展名白名单与扫描器同口径（mp4/mov/m4v，大小写不敏感）。
    DOCTEST_CHECK(vc::isVideoFilePath("C:/a/b.MP4"));
    DOCTEST_CHECK(vc::isVideoFilePath("C:/a/b.mov"));
    DOCTEST_CHECK(vc::isVideoFilePath("C:/a/b.m4v"));
    DOCTEST_CHECK_FALSE(vc::isVideoFilePath("C:/a/b.jpg"));
    DOCTEST_CHECK_FALSE(vc::isVideoFilePath("C:/a/b"));

    // stat 探针：真实临时文件大小；不存在/空路径返回 false。
    test_support::TempDir dir("wallpaper_video_cache");
    const fs::path known = dir.path / "clip.mp4";
    writeTextFile(known, std::string(4096, 'x'));
    std::uint64_t bytes = 0;
    DOCTEST_CHECK(vc::queryFileSizeBytes(known.string(), &bytes));
    DOCTEST_CHECK_EQ(bytes, static_cast<std::uint64_t>(4096));
    DOCTEST_CHECK_FALSE(vc::queryFileSizeBytes((dir.path / "missing.mp4").string(), &bytes));
    DOCTEST_CHECK_FALSE(vc::queryFileSizeBytes("", &bytes));
    return true;
})

// 防：服务 start 后扫描结果没进快照 / 选目录不持久化 / rescan 丢设置 /
// stop 不收线程 / 手动暂停与系统让路在快照里混为一谈 / 来源切换沿用旧清单。
REGISTER_TEST(wallpaper_core_service, "wallpaper core: service start/扫描/选目录持久化/暂停/stop", {
    test_support::TempDir dir("wallpaper_service");
    const fs::path settingsPath = dir.path / "wallpaper" / "settings.json";
    const fs::path videoRoot = dir.path / "videos";
    const fs::path imageRoot = dir.path / "images";
    fs::create_directories(videoRoot);
    fs::create_directories(imageRoot);

    auto player = std::make_unique<wp::NullPlayerBackend>();
    wp::NullPlayerBackend* playerRaw = player.get();

    wp::WallpaperService service;
    service.setSettingsPathForTest(settingsPath.string());
    service.setVideoScannerForTest([](const std::string& folder) {
        wp::VideoScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        result.files = {(fs::path(folder) / "a.mp4").make_preferred().string(),
                        (fs::path(folder) / "b.mp4").make_preferred().string()};
        return result;
    });
    // 图片段只喂图片来源：Video 来源现在是混合池（视频+图片），本用例的视频段
    // 断言针对纯视频目录，混合池语义由 wallpaper_core_service_mixed_pool 覆盖。
    service.setImageScannerForTest([&imageRoot](const std::string& folder, int minPixels) {
        (void)minPixels;
        wp::ImageScanResult result;
        if (wp::folder_policy::normalizeFolderPath(folder) !=
            wp::folder_policy::normalizeFolderPath(imageRoot.string())) {
            return result;  // 视频目录无图片：混合池只含视频
        }
        result.status = wp::LibraryScanStatus::Ok;
        result.files = {(fs::path(folder) / "a.jpg").make_preferred().string(),
                        (fs::path(folder) / "b.jpg").make_preferred().string(),
                        (fs::path(folder) / "c.png").make_preferred().string()};
        result.total = 3;
        result.passing = 3;
        result.filtered = 0;
        return result;
    });
    service.setPlayerForTest(std::move(player));

    service.start();
    std::string error;
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(videoRoot.string(), &error),
                            "selectFolder 失败: " + error);

    wp::WallpaperSnapshot snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_CHECK(snapshot.availability == wp::Availability::Playing);
    DOCTEST_CHECK_EQ(snapshot.videoCount, 2);
    DOCTEST_CHECK_EQ(snapshot.kind, wp::WallpaperKind::Video);
    DOCTEST_CHECK_EQ(wp::folder_policy::normalizeFolderPath(snapshot.folderPath),
                     wp::folder_policy::normalizeFolderPath(videoRoot.string()));
    DOCTEST_CHECK_EQ(snapshot.modeLabel, std::string("单循环"));
    DOCTEST_CHECK_EQ(snapshot.statusTitle, std::string("正在播放 · 单循环"));
    DOCTEST_CHECK_EQ(snapshot.statusSubtitle, std::string("2 个视频 · 单循环播放"));
    DOCTEST_CHECK_FALSE(snapshot.paused);
    DOCTEST_CHECK(hasPlayerCall(*playerRaw, "load"));
    DOCTEST_CHECK_EQ(fs::path(loadedPath(*playerRaw)).filename().string(), std::string("a.mp4"));

    // 选目录已持久化；默认其余设置不变。
    wp::WallpaperSettings stored = wp::loadWallpaperSettings(settingsPath);
    DOCTEST_CHECK_EQ(wp::folder_policy::normalizeFolderPath(wp::folderForKind(
                         stored, wp::WallpaperKind::Video)),
                     wp::folder_policy::normalizeFolderPath(videoRoot.string()));
    DOCTEST_CHECK(stored.mode == wp::PlayMode::LoopSingle);

    // rescan 不丢设置，且扫描完成状态回到 playing。
    service.setMode(wp::PlayMode::LoopList);
    service.setRate(1.25f);
    service.rescan();
    DOCTEST_CHECK(service.snapshot().scanning);
    snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_CHECK_EQ(snapshot.videoCount, 2);
    DOCTEST_CHECK_EQ(snapshot.modeLabel, std::string("列表循环"));
    DOCTEST_CHECK_EQ(snapshot.statusSubtitle,
                     std::string("2 个视频 · 每 5 分钟换一个"));
    stored = wp::loadWallpaperSettings(settingsPath);
    DOCTEST_CHECK(stored.mode == wp::PlayMode::LoopList);
    DOCTEST_CHECK_EQ(stored.rate, 1.25f);

    // 系统让路与手动暂停分离：系统原因进 systemHolds，手动暂停不进。
    service.setSystemHoldForTest(wp::HoldReason::Fullscreen, true);
    snapshot = service.snapshot();
    DOCTEST_CHECK(snapshot.paused);
    DOCTEST_CHECK_FALSE(snapshot.manualPaused);
    DOCTEST_CHECK_EQ(snapshot.systemHolds, wp::holdReasonBit(wp::HoldReason::Fullscreen));
    DOCTEST_CHECK(snapshot.statusTitle.find("已暂停 · 检测到全屏") != std::string::npos);
    DOCTEST_CHECK_EQ(snapshot.countdownLabel, std::string("等待恢复"));
    service.setSystemHoldForTest(wp::HoldReason::Fullscreen, false);
    DOCTEST_CHECK_FALSE(service.snapshot().paused);

    service.toggleManualPause();
    snapshot = service.snapshot();
    DOCTEST_CHECK(snapshot.paused);
    DOCTEST_CHECK(snapshot.manualPaused);
    DOCTEST_CHECK_EQ(snapshot.systemHolds, static_cast<wp::HoldReasonSet>(0));
    DOCTEST_CHECK_EQ(snapshot.statusTitle, std::string("已暂停"));
    service.toggleManualPause();
    snapshot = service.snapshot();
    DOCTEST_CHECK_FALSE(snapshot.paused);
    DOCTEST_CHECK_FALSE(snapshot.manualPaused);

    // 来源切换 = 新一轮：图片统计进入快照，视频计数保留上一次结果。
    service.setMode(wp::PlayMode::LoopSingle);  // 单张不变便于断言图片模式文案
    service.setKind(wp::WallpaperKind::Image);
    DOCTEST_CHECK(service.snapshot().kind == wp::WallpaperKind::Image);
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(imageRoot.string(), &error),
                            "图片 selectFolder 失败: " + error);
    snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_CHECK(snapshot.availability == wp::Availability::Playing);
    DOCTEST_CHECK_EQ(snapshot.imageTotal, 3);
    DOCTEST_CHECK_EQ(snapshot.imagePassing, 3);
    DOCTEST_CHECK_EQ(snapshot.imageFiltered, 0);
    DOCTEST_CHECK_EQ(snapshot.modeLabel, std::string("单张不变"));
    DOCTEST_CHECK_EQ(snapshot.statusTitle, std::string("正在显示 · 单张不变"));
    DOCTEST_CHECK_EQ(snapshot.statusSubtitle, std::string("3 张图片 · 单张不变"));
    stored = wp::loadWallpaperSettings(settingsPath);
    DOCTEST_CHECK(stored.kind == wp::WallpaperKind::Image);
    DOCTEST_CHECK_EQ(wp::folder_policy::normalizeFolderPath(stored.imageFolderPath),
                     wp::folder_policy::normalizeFolderPath(imageRoot.string()));

    // stop 有界返回 + 幂等。
    const auto stopStarted = std::chrono::steady_clock::now();
    service.stop();
    const auto stopElapsed = std::chrono::steady_clock::now() - stopStarted;
    DOCTEST_CHECK(stopElapsed < std::chrono::seconds(3));
    // 防（审计 F-7）：停止链必须真的到达播放器——删掉 stopPlaybackLocked 里的
    // player_->stop() 时本断言红。
    DOCTEST_CHECK(hasPlayerCall(*playerRaw, "stop"));
    service.stop();
    return true;
})

// 防（审计 F-2/F-7）：空态/目录缺失后旧轮换清单仍被 next() 装载——P3 接 mpv 后会播放已删除
// 或上一来源的文件；播放态下 next 必须仍能正常换片。
REGISTER_TEST(wallpaper_core_service_next_guard,
              "wallpaper core: service next 守卫（播放推进 / 空扫描与缺目录不产生 load）", {
    test_support::TempDir dir("wallpaper_service_next");
    const fs::path settingsPath = dir.path / "wallpaper" / "settings.json";
    const fs::path videoRoot = dir.path / "videos";
    fs::create_directories(videoRoot);

    // 0 = 两个文件；1 = 空目录；2 = 目录缺失。扫描器只读原子量（不在 start 后替换 scanner）。
    std::atomic<int> scanMode{0};

    auto player = std::make_unique<wp::NullPlayerBackend>();
    wp::NullPlayerBackend* playerRaw = player.get();

    wp::WallpaperService service;
    service.setSettingsPathForTest(settingsPath.string());
    service.setVideoScannerForTest([&scanMode](const std::string& folder) {
        wp::VideoScanResult result;
        const int mode = scanMode.load();
        if (mode == 2) {
            result.status = wp::LibraryScanStatus::Missing;
            return result;
        }
        result.status = wp::LibraryScanStatus::Ok;
        if (mode == 0) {
            result.files = {(fs::path(folder) / "a.mp4").string(),
                            (fs::path(folder) / "b.mp4").string()};
        }
        return result;
    });
    service.setPlayerForTest(std::move(player));

    service.start();
    std::string error;
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(videoRoot.string(), &error),
                            "selectFolder 失败: " + error);
    wp::WallpaperSnapshot snapshot = waitForSnapshot(
        service, [](const wp::WallpaperSnapshot& s) {
            return !s.scanning && s.availability == wp::Availability::Playing;
        });
    DOCTEST_CHECK_EQ(snapshot.availability, wp::Availability::Playing);

    // 播放态：next 正常推进并产生一次 load。
    playerRaw->clearCalls();
    service.next();
    DOCTEST_CHECK_EQ(playerCallCount(*playerRaw, "load"), 1);
    DOCTEST_CHECK_EQ(fs::path(loadedPath(*playerRaw)).filename().string(), std::string("b.mp4"));

    // 空扫描：清单必须清空，next 不能再产生 load。
    scanMode.store(1);
    service.rescan();
    snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::NoPlayableVideos;
    });
    DOCTEST_CHECK(snapshot.availability == wp::Availability::NoPlayableVideos);
    DOCTEST_CHECK_EQ(snapshot.videoCount, 0);
    playerRaw->clearCalls();
    service.next();
    DOCTEST_CHECK_EQ(playerCallCount(*playerRaw, "load"), 0);

    // 目录缺失：同样不得装载旧条目。
    scanMode.store(2);
    service.rescan();
    snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::FolderMissing;
    });
    DOCTEST_CHECK(snapshot.availability == wp::Availability::FolderMissing);
    playerRaw->clearCalls();
    service.next();
    DOCTEST_CHECK_EQ(playerCallCount(*playerRaw, "load"), 0);

    service.stop();
    return true;
})

// 防（bug#633）：播放器后台报错后 UI 无任何提示且损坏项卡死轮换——状态卡要能读到
// playbackError，且池内多于一项时服务须推进到下一项（单项池不推进，避免每拍重试坏文件）。
REGISTER_TEST(wallpaper_core_service_playback_error_surfaces_and_advances,
              "wallpaper core: 播放错误写快照并在多项池推进下一项（单项不重试）", {
    test_support::TempDir dir("wallpaper_service_error");
    const fs::path settingsPath = dir.path / "wallpaper" / "settings.json";
    const fs::path videoRoot = dir.path / "videos";
    fs::create_directories(videoRoot);

    auto player = std::make_unique<ErroringPlayer>();
    ErroringPlayer* playerRaw = player.get();
    // 0 = 两项；1 = 单项（验证单项池不因错误反复重试）。
    std::atomic<int> scanMode{0};

    wp::WallpaperService service;
    service.setSettingsPathForTest(settingsPath.string());
    service.setVideoScannerForTest([&videoRoot, &scanMode](const std::string&) {
        wp::VideoScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        result.files = {(videoRoot / "a.mp4").string()};
        if (scanMode.load() == 0) {
            result.files.push_back((videoRoot / "b.mp4").string());
        }
        return result;
    });
    service.setPlayerForTest(std::move(player));

    service.start();
    std::string error;
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(videoRoot.string(), &error),
                            "selectFolder 失败: " + error);
    wp::WallpaperSnapshot snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_REQUIRE(snapshot.availability == wp::Availability::Playing);
    const std::string firstLoaded = playerRaw->lastLoadedName();

    // ① 多项池：注入一次错误 → 快照出现错误文本 + 轮换推进到另一项并发出 load。
    playerRaw->clearLoads();
    playerRaw->failNext("解码失败: 文件已损坏");
    snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.playbackError.empty();
    });
    DOCTEST_CHECK_EQ(snapshot.playbackError, std::string("解码失败: 文件已损坏"));
    DOCTEST_CHECK_EQ(playerRaw->loadCount(), 1);
    DOCTEST_CHECK_NE(firstLoaded, playerRaw->lastLoadedName());  // 不是重复装载同一条坏文件

    // ② 单项池：缩到一项后注入错误，服务不得反复重试同一文件（零 load）。
    scanMode.store(1);
    service.rescan();
    snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_REQUIRE(snapshot.availability == wp::Availability::Playing);
    playerRaw->clearLoads();
    playerRaw->failNext("解码失败: 仅剩一项");
    snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return s.playbackError == "解码失败: 仅剩一项";
    });
    DOCTEST_CHECK_EQ(snapshot.playbackError, std::string("解码失败: 仅剩一项"));
    DOCTEST_CHECK_EQ(playerRaw->loadCount(), 0);

    service.stop();
    return true;
})

// 防（bug#633 P1）：多项池全坏时错误轮询每拍「取错→推进→装载」无限循环——
// 连续失败达到池大小后须停推进、不再产生 load 与告警；好项出现即清零计数，用户手动「下一个」不受上限约束。
REGISTER_TEST(wallpaper_multipool_all_bad_backoff,
              "wallpaper core: 多项池全坏达池大小停推进，好项清零且手动下一个不卡", {
    test_support::TempDir dir("wallpaper_multipool_bad");
    const fs::path settingsPath = dir.path / "wallpaper" / "settings.json";
    const fs::path videoRoot = dir.path / "videos";
    fs::create_directories(videoRoot);

    auto player = std::make_unique<ErroringPlayer>();
    ErroringPlayer* playerRaw = player.get();
    // 始终两项（坏池）：循环清单使每次推进都能换到另一条路径，真出现无上限打转。
    wp::WallpaperService service;
    service.setSettingsPathForTest(settingsPath.string());
    service.setVideoScannerForTest([&videoRoot](const std::string&) {
        wp::VideoScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        result.files = {(videoRoot / "a.mp4").string(), (videoRoot / "b.mp4").string()};
        return result;
    });
    service.setImageScannerForTest([](const std::string&, int) {
        return wp::ImageScanResult{};
    });
    service.setPlayerForTest(std::move(player));

    service.start();
    std::string error;
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(videoRoot.string(), &error),
                            "selectFolder 失败: " + error);
    wp::WallpaperSnapshot snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_REQUIRE(snapshot.availability == wp::Availability::Playing);
    DOCTEST_CHECK_EQ(snapshot.poolCount, 2);

    // 前 2 次错误各推进一次，第 3 次封顶（多项池 itemCount=2）。
    playerRaw->clearLoads();
    for (int round = 0; round < 2; ++round) {
        playerRaw->failNext("解码失败: 坏项 " + std::to_string(round));
        snapshot = waitForSnapshot(service, [&](const wp::WallpaperSnapshot& s) {
            return s.playbackError == "解码失败: 坏项 " + std::to_string(round);
        });
        DOCTEST_CHECK_EQ(snapshot.playbackError,
                         "解码失败: 坏项 " + std::to_string(round));
    }
    const int loadsAtCap = playerRaw->loadCount();
    DOCTEST_CHECK_EQ(loadsAtCap, 2);  // 恰好两次错误推进后封顶

    // 封顶时停在推进链末次装载的项（清零前取，供手动出口对照）。
    const std::string frozenName = playerRaw->lastLoadedName();
    DOCTEST_CHECK_FALSE(frozenName.empty());

    // 封顶后：再灌错误只刷新错误行，不再推进/装载（load 数与末次路径都不动）。
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));  // 跨多拍 tick
    playerRaw->clearLoads();
    playerRaw->failNext("解码失败: 已封顶");
    snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return s.playbackError == "解码失败: 已封顶";
    });
    DOCTEST_CHECK_EQ(snapshot.playbackError, std::string("解码失败: 已封顶"));
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));  // 多拍 tick 兜底
    DOCTEST_CHECK_EQ(playerRaw->loadCount(), 0);                   // 无新装载

    // 手动出口不被上限卡死：不依赖自动推进也能换片。
    service.next();
    const std::string manualName = playerRaw->lastLoadedName();
    DOCTEST_CHECK_NE(manualName, frozenName);
    DOCTEST_CHECK_EQ(playerRaw->loadCount(), 1);

    // 好项清零：此后坏项可重新逐条推进（上限是「连续失败」，不是终身锁）。
    playerRaw->clearLoads();
    playerRaw->failNext("解码失败: 清零后首错");
    snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return s.playbackError == "解码失败: 清零后首错";
    });
    DOCTEST_CHECK_EQ(snapshot.playbackError, std::string("解码失败: 清零后首错"));
    DOCTEST_CHECK_EQ(playerRaw->loadCount(), 1);
    service.stop();
    return true;
})

REGISTER_TEST(wallpaper_core_service_mixed_pool,
              "wallpaper core: service 混合池/纯图片目录可轮换/图片态 position=0 与 seek no-op", {
    test_support::TempDir dir("wallpaper_service_mixed");
    const fs::path settingsPath = dir.path / "wallpaper" / "settings.json";
    const fs::path videoRoot = dir.path / "videos";
    fs::create_directories(videoRoot);

    // 0 = 视频+图片混合（2 视频 + 1 图）；1 = 纯图片（视频扫描空 + 2 图）。
    std::atomic<int> mixMode{0};

    auto player = std::make_unique<wp::NullPlayerBackend>();
    wp::NullPlayerBackend* playerRaw = player.get();

    wp::WallpaperService service;
    service.setSettingsPathForTest(settingsPath.string());
    service.setVideoScannerForTest([&mixMode](const std::string& folder) {
        wp::VideoScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        if (mixMode.load() == 0) {
            result.files = {(fs::path(folder) / "a.mp4").string(),
                            (fs::path(folder) / "b.mp4").string()};
        }
        return result;
    });
    service.setImageScannerForTest([&mixMode](const std::string& folder, int minPixels) {
        (void)minPixels;
        wp::ImageScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        result.filtered = 0;
        if (mixMode.load() == 0) {
            result.files = {(fs::path(folder) / "c.png").string()};
            result.total = 1;
            result.passing = 1;
        } else {
            result.files = {(fs::path(folder) / "i1.jpg").string(),
                            (fs::path(folder) / "i2.png").string()};
            result.total = 2;
            result.passing = 2;
        }
        return result;
    });
    service.setPlayerForTest(std::move(player));

    service.start();
    std::string error;
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(videoRoot.string(), &error),
                            "selectFolder 失败: " + error);

    // ── 混合池：视频与图片平等入池，副题按池构成分派 ──
    wp::WallpaperSnapshot snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_CHECK_EQ(snapshot.videoCount, 2);
    DOCTEST_CHECK_EQ(snapshot.poolCount, 3);
    DOCTEST_CHECK_EQ(snapshot.poolImageCount, 1);
    DOCTEST_CHECK_EQ(snapshot.statusTitle, std::string("正在播放 · 单循环"));
    DOCTEST_CHECK_EQ(snapshot.statusSubtitle,
                     std::string("2 个视频 · 1 张图片 · 单循环播放"));
    DOCTEST_CHECK_FALSE(snapshot.currentItemImage);
    DOCTEST_CHECK_EQ(fs::path(loadedPath(*playerRaw)).filename().string(), std::string("a.mp4"));

    // 列表循环手动推进跨类型：b.mp4 → c.png；图片项置位 + 标题点名静图。
    service.setMode(wp::PlayMode::LoopList);
    playerRaw->clearCalls();
    service.next();
    DOCTEST_CHECK_EQ(fs::path(loadedPath(*playerRaw)).filename().string(), std::string("b.mp4"));
    service.next();
    snapshot = service.snapshot();
    std::string lastLoad;
    for (const wp::NullPlayerBackend::Call& call : playerRaw->calls()) {
        if (call.op == "load") lastLoad = call.path;  // loadedPath 取首条，这里要最新一条
    }
    DOCTEST_CHECK_EQ(fs::path(lastLoad).filename().string(), std::string("c.png"));
    DOCTEST_CHECK(snapshot.currentItemImage);
    DOCTEST_CHECK_EQ(snapshot.statusTitle, std::string("正在显示 · 静态图片"));
    DOCTEST_CHECK_EQ(snapshot.statusSubtitle,
                     std::string("2 个视频 · 1 张图片 · 每 5 分钟换一个"));

    // 图片态 position 恒 0：手动暂停写不下视频锚点，解禁不产生 seek（静图安全 no-op）。
    playerRaw->setPositionForTest(37.5f);
    service.toggleManualPause();
    DOCTEST_CHECK(service.snapshot().paused);
    service.toggleManualPause();
    DOCTEST_CHECK_FALSE(service.snapshot().paused);
    DOCTEST_CHECK_EQ(playerCallCount(*playerRaw, "seek"), 0);
    DOCTEST_CHECK(hasPauseCall(*playerRaw, true));
    DOCTEST_CHECK(hasPauseCall(*playerRaw, false));

    // ── 空视频纯图片目录：仍 Playing 且可轮换 ──
    mixMode.store(1);
    service.rescan();
    snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_CHECK_EQ(snapshot.availability, wp::Availability::Playing);
    DOCTEST_CHECK_EQ(snapshot.videoCount, 0);
    DOCTEST_CHECK_EQ(snapshot.poolCount, 2);
    DOCTEST_CHECK_EQ(snapshot.poolImageCount, 2);
    std::string pureImageLoad;
    for (const wp::NullPlayerBackend::Call& call : playerRaw->calls()) {
        if (call.op == "load") pureImageLoad = call.path;  // 重扫后最新一次装载
    }
    DOCTEST_CHECK_EQ(fs::path(pureImageLoad).filename().string(), std::string("i1.jpg"));
    DOCTEST_CHECK(snapshot.currentItemImage);
    DOCTEST_CHECK_EQ(snapshot.statusSubtitle,
                     std::string("2 张图片 · 每 5 分钟换一张"));

    service.stop();
    DOCTEST_CHECK(hasPlayerCall(*playerRaw, "stop"));
    return true;
})

// 防（审计 F-7/§9.3）：让路解除时没有 seek 回锚点（P3 会表现为解禁后从头播）。
REGISTER_TEST(wallpaper_core_service_hold_seek,
              "wallpaper core: service 让路释放 seek 回锚点并恢复播放", {
    test_support::TempDir dir("wallpaper_service_hold");
    const fs::path settingsPath = dir.path / "wallpaper" / "settings.json";
    const fs::path videoRoot = dir.path / "videos";
    fs::create_directories(videoRoot);

    auto player = std::make_unique<wp::NullPlayerBackend>();
    wp::NullPlayerBackend* playerRaw = player.get();

    wp::WallpaperService service;
    service.setSettingsPathForTest(settingsPath.string());
    service.setVideoScannerForTest([&videoRoot](const std::string&) {
        wp::VideoScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        result.files = {(videoRoot / "a.mp4").string(), (videoRoot / "b.mp4").string()};
        return result;
    });
    service.setPlayerForTest(std::move(player));

    service.start();
    std::string error;
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(videoRoot.string(), &error),
                            "selectFolder 失败: " + error);
    waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });

    playerRaw->clearCalls();
    playerRaw->setPositionForTest(37.5f);
    service.setSystemHoldForTest(wp::HoldReason::Fullscreen, true);
    DOCTEST_CHECK(service.snapshot().paused);
    DOCTEST_CHECK(hasPauseCall(*playerRaw, true));

    service.setSystemHoldForTest(wp::HoldReason::Fullscreen, false);
    DOCTEST_CHECK_FALSE(service.snapshot().paused);
    DOCTEST_CHECK(hasSeekCall(*playerRaw, 37.5f));
    DOCTEST_CHECK(hasPauseCall(*playerRaw, false));
    DOCTEST_CHECK_EQ(playerCallCount(*playerRaw, "load"), 0);  // 释放不重新装载

    service.stop();
    return true;
})

// 防：watcher 全接线的服务侧裁决路径——事件/轮询两通道的状态变化必须落成
// pause/seek 命令序列与快照原因集合；电池豁免开关即时生效且不受持续上报影响；
// stop 必须真的停掉 watcher；测试装配下换屏回调安全 no-op（无宿主不报错）。
REGISTER_TEST(wallpaper_core_service_yield_watchers,
              "wallpaper core: service 让路 watcher 接线（锁屏事件/电池与全屏轮询/电池豁免/换屏 no-op）", {
    test_support::TempDir dir("wallpaper_service_yield");
    const fs::path settingsPath = dir.path / "wallpaper" / "settings.json";
    const fs::path videoRoot = dir.path / "videos";
    fs::create_directories(videoRoot);

    auto player = std::make_unique<wp::NullPlayerBackend>();
    wp::NullPlayerBackend* playerRaw = player.get();
    auto watchers = std::make_unique<FakeYieldWatchers>();
    FakeYieldWatchers* watchersRaw = watchers.get();

    wp::WallpaperService service;
    service.setSettingsPathForTest(settingsPath.string());
    service.setVideoScannerForTest([&videoRoot](const std::string&) {
        wp::VideoScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        result.files = {(videoRoot / "a.mp4").string()};
        return result;
    });
    service.setYieldWatchersForTest(std::move(watchers));
    service.setPlayerForTest(std::move(player));

    service.start();
    std::string error;
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(videoRoot.string(), &error),
                            "selectFolder 失败: " + error);
    waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_CHECK(watchersRaw->started());

    // ① 锁屏事件通道：fire → 暂停 + 原因集合；解锁 → 恢复 + seek 回锚点。
    playerRaw->clearCalls();
    playerRaw->setPositionForTest(11.0f);
    watchersRaw->fireHold(wp::HoldReason::ScreenLocked, true);
    wp::WallpaperSnapshot snapshot = waitForSnapshot(
        service, [](const wp::WallpaperSnapshot& s) { return s.paused; });
    DOCTEST_CHECK(snapshot.paused);
    DOCTEST_CHECK(snapshot.systemHolds == wp::holdReasonBit(wp::HoldReason::ScreenLocked));
    DOCTEST_CHECK(hasPauseCall(*playerRaw, true));
    watchersRaw->fireHold(wp::HoldReason::ScreenLocked, false);
    snapshot = waitForSnapshot(service,
                               [](const wp::WallpaperSnapshot& s) { return !s.paused; });
    DOCTEST_CHECK_FALSE(snapshot.paused);
    DOCTEST_CHECK_EQ(snapshot.systemHolds, static_cast<wp::HoldReasonSet>(0));
    DOCTEST_CHECK(hasSeekCall(*playerRaw, 11.0f));
    DOCTEST_CHECK(hasPauseCall(*playerRaw, false));

    // ② 全屏轮询通道：置位 → 1s 轮询窗口内暂停（waitForSnapshot 4s 预算内）；
    //    复位 → 恢复。被动轮询统一 1s 一拍。
    playerRaw->clearCalls();
    playerRaw->setPositionForTest(21.0f);
    watchersRaw->setFullscreen(true);
    snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return s.paused &&
               s.systemHolds == wp::holdReasonBit(wp::HoldReason::Fullscreen);
    });
    DOCTEST_CHECK(snapshot.paused);
    watchersRaw->setFullscreen(false);
    snapshot = waitForSnapshot(service,
                               [](const wp::WallpaperSnapshot& s) { return !s.paused; });
    DOCTEST_CHECK_FALSE(snapshot.paused);
    DOCTEST_CHECK(hasSeekCall(*playerRaw, 21.0f));

    // ③ 电池轮询通道 + 豁免开关：默认门控关闭时电池上报不让路；开门控后电池位
    // 生效 → 暂停；关开关 → 立即恢复（watcher 仍上报电池也不让路）；重开开关 →
    // 下一拍电池位回来（契约：开门不主动置位，等下一帧轮询）。
    watchersRaw->setBattery(true);
    // 门控关时必须持续不让路。等一个完整轮询窗口（>1s）再断言，否则可能在
    // 轮询尚未执行时就把「还没跑」误判成「跑过了也不让路」。
    std::this_thread::sleep_for(std::chrono::milliseconds(1300));
    DOCTEST_CHECK_FALSE(service.snapshot().paused);  // 门控关：持续上报也不让路
    service.setPauseOnBattery(true);
    wp::WallpaperSnapshot batterySnap = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return s.paused && s.systemHolds == wp::holdReasonBit(wp::HoldReason::Battery);
    });
    DOCTEST_CHECK(batterySnap.paused);
    DOCTEST_CHECK(batterySnap.pauseOnBattery);
    service.setPauseOnBattery(false);
    batterySnap = waitForSnapshot(
        service, [](const wp::WallpaperSnapshot& s) { return !s.paused; });
    DOCTEST_CHECK_FALSE(batterySnap.paused);
    DOCTEST_CHECK_EQ(batterySnap.systemHolds, static_cast<wp::HoldReasonSet>(0));
    service.setPauseOnBattery(true);
    batterySnap = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return s.paused && s.systemHolds == wp::holdReasonBit(wp::HoldReason::Battery);
    });
    DOCTEST_CHECK(batterySnap.paused);
    watchersRaw->setBattery(false);
    batterySnap = waitForSnapshot(
        service, [](const wp::WallpaperSnapshot& s) { return !s.paused; });
    DOCTEST_CHECK_FALSE(batterySnap.paused);

    // ④ 换屏回调：测试装配无宿主 → 安全 no-op（不报错、不影响播放态与暂停态）。
    const std::string errorBefore = service.snapshot().playbackError;
    watchersRaw->fireDisplayChanged();
    snapshot = service.snapshot();
    DOCTEST_CHECK_EQ(snapshot.playbackError, errorBefore);
    DOCTEST_CHECK_FALSE(snapshot.paused);

    // ⑤ stop 停 watcher：fake 记录 stopped，重复 stop 幂等。
    service.stop();
    service.stop();
    DOCTEST_CHECK(watchersRaw->stopped());
    return true;
})

// 防（bug#498）：macOS 锁屏为**纯事件**驱动——解锁分布式通知一旦丢失、或早于会话
// 字典 CGSSessionScreenIsLocked 翻转而被误读成「仍在锁」，ScreenLocked 位永久挂着：
// 壁纸停在最后一帧、界面停留在「已暂停 · 屏幕已锁定」，只能手动重播。
// 本用例钉住轮询兜底：平台能采样锁屏态时，600ms~1s 轮询窗口内必须自行恢复播放并
// 把文案翻回播放中（两向断言：播放恢复 + 状态文案正确）。
REGISTER_TEST(wallpaper_core_service_screen_unlock_falls_back_to_polling,
              "wallpaper core: 解锁通知丢失时锁屏位靠轮询兜底解除并恢复播放", {
    test_support::TempDir dir("wallpaper_service_unlock_poll");
    const fs::path settingsPath = dir.path / "wallpaper" / "settings.json";
    const fs::path videoRoot = dir.path / "videos";
    fs::create_directories(videoRoot);

    auto player = std::make_unique<wp::NullPlayerBackend>();
    wp::NullPlayerBackend* playerRaw = player.get();
    auto watchers = std::make_unique<FakeYieldWatchers>();
    FakeYieldWatchers* watchersRaw = watchers.get();

    wp::WallpaperService service;
    service.setSettingsPathForTest(settingsPath.string());
    service.setVideoScannerForTest([&videoRoot](const std::string&) {
        wp::VideoScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        result.files = {(videoRoot / "a.mp4").string()};
        return result;
    });
    service.setYieldWatchersForTest(std::move(watchers));
    service.setPlayerForTest(std::move(player));

    service.start();
    std::string error;
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(videoRoot.string(), &error),
                            "selectFolder 失败: " + error);
    wp::WallpaperSnapshot snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_REQUIRE(snapshot.availability == wp::Availability::Playing);

    // 平台采样通道打开（macOS 语义：会话字典可读）。
    watchersRaw->setScreenLockedSamplingEnabled(true);

    // ① 锁屏：事件到达 + 采样读到「已锁」→ 暂停 + 原因位 + 文案。
    playerRaw->clearCalls();
    playerRaw->setPositionForTest(11.0f);
    watchersRaw->setScreenLockedSample(true);
    watchersRaw->fireHold(wp::HoldReason::ScreenLocked, true);
    snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return s.paused &&
               s.systemHolds == wp::holdReasonBit(wp::HoldReason::ScreenLocked);
    });
    DOCTEST_CHECK(snapshot.paused);
    DOCTEST_CHECK_EQ(snapshot.statusTitle, std::string("已暂停 · 屏幕已锁定"));
    DOCTEST_CHECK(hasPauseCall(*playerRaw, true));

    // ② 解锁但**通知丢失**：只把会话字典翻成「未锁」，不再投递 unlock 事件。
    //    轮询兜底必须在 1s 拍 + 抖动内把位清掉并恢复播放（验收：2s 内）。
    playerRaw->clearCalls();
    watchersRaw->setScreenLockedSample(false);
    snapshot = waitForSnapshot(
        service, [](const wp::WallpaperSnapshot& s) { return !s.paused; },
        /*timeoutMs=*/2500);
    DOCTEST_CHECK_FALSE(snapshot.paused);
    DOCTEST_CHECK_EQ(snapshot.systemHolds, static_cast<wp::HoldReasonSet>(0));
    // 播放恢复：pause(false) + 回锚点 seek（断点续播语义）。
    DOCTEST_CHECK(hasPauseCall(*playerRaw, false));
    DOCTEST_CHECK(hasSeekCall(*playerRaw, 11.0f));
    // 文案同步：不再显示「屏幕已锁定」，回到播放中。
    DOCTEST_CHECK_EQ(snapshot.statusTitle, std::string("正在播放 · 单循环"));

    // ③ 反向：事件先到但会话字典尚未翻转（解锁瞬间的陈旧读）——事件把位置成
    //    「已锁」后，采样随后翻成「未锁」，同样必须自愈。
    playerRaw->clearCalls();
    playerRaw->setPositionForTest(23.0f);
    watchersRaw->setScreenLockedSample(true);
    watchersRaw->fireHold(wp::HoldReason::ScreenLocked, true);
    snapshot = waitForSnapshot(service,
                               [](const wp::WallpaperSnapshot& s) { return s.paused; });
    DOCTEST_REQUIRE(snapshot.paused);
    watchersRaw->setScreenLockedSample(false);
    snapshot = waitForSnapshot(
        service, [](const wp::WallpaperSnapshot& s) { return !s.paused; },
        /*timeoutMs=*/2500);
    DOCTEST_CHECK_FALSE(snapshot.paused);
    DOCTEST_CHECK_EQ(snapshot.statusTitle, std::string("正在播放 · 单循环"));
    DOCTEST_CHECK(hasSeekCall(*playerRaw, 23.0f));

    service.stop();
    return true;
})

// 防（bug#498 边界）：采样通道缺席的平台（Windows WTS 事件可靠）必须维持原状——
// 只信事件，不得因缺采样而自行解除 ScreenLocked 位或反复抖动。
REGISTER_TEST(wallpaper_core_service_screen_lock_event_only_without_sampling,
              "wallpaper core: 无锁屏采样通道的平台维持纯事件驱动（不让位自愈误伤）", {
    test_support::TempDir dir("wallpaper_service_unlock_event_only");
    const fs::path settingsPath = dir.path / "wallpaper" / "settings.json";
    const fs::path videoRoot = dir.path / "videos";
    fs::create_directories(videoRoot);

    auto player = std::make_unique<wp::NullPlayerBackend>();
    wp::NullPlayerBackend* playerRaw = player.get();
    auto watchers = std::make_unique<FakeYieldWatchers>();
    FakeYieldWatchers* watchersRaw = watchers.get();

    wp::WallpaperService service;
    service.setSettingsPathForTest(settingsPath.string());
    service.setVideoScannerForTest([&videoRoot](const std::string&) {
        wp::VideoScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        result.files = {(videoRoot / "a.mp4").string()};
        return result;
    });
    service.setYieldWatchersForTest(std::move(watchers));
    service.setPlayerForTest(std::move(player));

    service.start();
    std::string error;
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(videoRoot.string(), &error),
                            "selectFolder 失败: " + error);
    wp::WallpaperSnapshot snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_REQUIRE(snapshot.availability == wp::Availability::Playing);

    // 采样通道保持关闭（pollScreenLocked 返回 false = 无此通道）。
    playerRaw->clearCalls();
    playerRaw->setPositionForTest(7.0f);
    watchersRaw->fireHold(wp::HoldReason::ScreenLocked, true);
    snapshot = waitForSnapshot(service,
                               [](const wp::WallpaperSnapshot& s) { return s.paused; });
    DOCTEST_REQUIRE(snapshot.paused);

    // 越过两个完整轮询窗口（>1s）：无采样时不得自行解除。
    std::this_thread::sleep_for(std::chrono::milliseconds(1300));
    snapshot = service.snapshot();
    DOCTEST_CHECK(snapshot.paused);
    DOCTEST_CHECK(snapshot.systemHolds == wp::holdReasonBit(wp::HoldReason::ScreenLocked));

    // 事件解除仍即时恢复（原事件通道不受影响）。
    watchersRaw->fireHold(wp::HoldReason::ScreenLocked, false);
    snapshot = waitForSnapshot(
        service, [](const wp::WallpaperSnapshot& s) { return !s.paused; });
    DOCTEST_CHECK_FALSE(snapshot.paused);
    DOCTEST_CHECK(hasSeekCall(*playerRaw, 7.0f));

    service.stop();
    return true;
})

// 防（need:311 F4/F6）：开关切换持久化且即时重装当前视频项回原位置；图片项不因
// 开关切换重装；默认关闭时装载链路与现状一致（回归锚）。
REGISTER_TEST(wallpaper_core_service_video_mem_cache_switch,
              "wallpaper core: 视频缓存开关持久化 + 视频项即时重装回位置 + 图片项零影响", {
    test_support::TempDir dir("wallpaper_service_cache_switch");
    const fs::path settingsPath = dir.path / "wallpaper" / "settings.json";
    const fs::path videoRoot = dir.path / "videos";
    const fs::path imageRoot = dir.path / "images";
    fs::create_directories(videoRoot);
    fs::create_directories(imageRoot);
    for (const char* name : {"a.mp4", "b.mp4"}) {
        writeTextFile(videoRoot / name, "x");
    }
    for (const char* name : {"a.jpg", "b.jpg"}) {
        writeTextFile(imageRoot / name, "x");
    }

    auto player = std::make_unique<wp::NullPlayerBackend>();
    wp::NullPlayerBackend* playerRaw = player.get();

    wp::WallpaperService service;
    service.setSettingsPathForTest(settingsPath.string());
    service.setVideoScannerForTest([](const std::string& folder) {
        wp::VideoScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        result.files = {(fs::path(folder) / "a.mp4").string(),
                        (fs::path(folder) / "b.mp4").string()};
        return result;
    });
    service.setImageScannerForTest([&imageRoot](const std::string& folder, int minPixels) {
        (void)minPixels;
        wp::ImageScanResult result;
        if (wp::folder_policy::normalizeFolderPath(folder) !=
            wp::folder_policy::normalizeFolderPath(imageRoot.string())) {
            return result;
        }
        result.status = wp::LibraryScanStatus::Ok;
        result.files = {(fs::path(folder) / "a.jpg").string(),
                        (fs::path(folder) / "b.jpg").string()};
        result.total = 2;
        result.passing = 2;
        return result;
    });
    service.setPlayerForTest(std::move(player));
    service.start();
    std::string error;
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(videoRoot.string(), &error),
                            "selectFolder 失败: " + error);
    wp::WallpaperSnapshot snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_REQUIRE(snapshot.availability == wp::Availability::Playing);
    DOCTEST_CHECK_FALSE(snapshot.videoMemCache);  // 默认关
    const int loadsBefore = playerCallCount(*playerRaw, "load");

    // 开关打开：持久化 + 当前视频项重装一次（新设定在下次 load 生效）。
    service.setVideoMemCache(true);
    snapshot = service.snapshot();
    DOCTEST_CHECK(snapshot.videoMemCache);
    const wp::WallpaperSettings stored = wp::loadWallpaperSettings(settingsPath);
    DOCTEST_CHECK(stored.videoMemCache);
    const int loadsAfterOn = playerCallCount(*playerRaw, "load");
    DOCTEST_CHECK_MESSAGE(loadsAfterOn == loadsBefore + 1,
                          "开关打开应重装当前视频项（load 次数 " +
                              std::to_string(loadsBefore) + " → " +
                              std::to_string(loadsAfterOn) + "）");

    // 开关关闭：再重装一次回到直读。
    service.setVideoMemCache(false);
    DOCTEST_CHECK_FALSE(service.snapshot().videoMemCache);
    DOCTEST_CHECK_EQ(playerCallCount(*playerRaw, "load"), loadsAfterOn + 1);

    // 图片项：开关切换不重装（F6）。切到图片来源并装载第一张。
    service.setKind(wp::WallpaperKind::Image);
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(imageRoot.string(), &error),
                            "图片 selectFolder 失败: " + error);
    snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_REQUIRE(snapshot.availability == wp::Availability::Playing);
    const int loadsBeforeImageSwitch = playerCallCount(*playerRaw, "load");
    service.setVideoMemCache(true);
    DOCTEST_CHECK_EQ(playerCallCount(*playerRaw, "load"), loadsBeforeImageSwitch);
    service.stop();
    return true;
})

// ── debt#276：完全磁盘访问（FDA）授权失效提示节流 ──
// 防：覆盖安装换二进制后 ad-hoc 签名身份变，TCC 旧授权条目对当前副本失效
//（列表看着已授权、实际 EPERM）。启动探测命中必须**每次启动最多提示一次**——
// 每帧重弹就把引导变成骚扰；探测为假不能消耗机会（否则真失效那次就不提示了）。
REGISTER_TEST(wallpaper_core_fda_alert_gate,
              "wallpaper core: FDA 提示节流闸（探测假不消耗/命中一次即锁/重置重武装）", {
    wp::FdaAlertGate gate;
    DOCTEST_CHECK(gate.armed());
    // 探测为假：不放行、不消耗闸。
    DOCTEST_CHECK_FALSE(gate.promptFor(false));
    DOCTEST_CHECK(gate.armed());
    // 命中：放行一次、然后锁死（同一次启动内再命中也不放行）。
    DOCTEST_CHECK(gate.promptFor(true));
    DOCTEST_CHECK_FALSE(gate.armed());
    DOCTEST_CHECK_FALSE(gate.promptFor(true));
    DOCTEST_CHECK_FALSE(gate.promptFor(false));
    // 重新武装（= 下次进程启动 / 测试注入新探测）后可再放行一次。
    gate.reset();
    DOCTEST_CHECK(gate.armed());
    DOCTEST_CHECK(gate.promptFor(true));
    DOCTEST_CHECK_FALSE(gate.promptFor(true));
    return true;
})

REGISTER_TEST(wallpaper_core_service_fda_alert_once,
              "wallpaper core: FDA 失效提示只在导入动作探测且命中一次（启动不探/可 dismiss）", {
    test_support::TempDir dir("wallpaper_fda_alert");
    const fs::path settingsPath = dir.path / "wallpaper" / "settings.json";

    int probeCalls = 0;
    wp::WallpaperService service;
    service.setSettingsPathForTest(settingsPath.string());
    service.setPlayerForTest(std::make_unique<wp::NullPlayerBackend>());
    // 注入恒「失效」探测（不碰真实 TCC）。
    service.setFdaProbeForTest([&probeCalls] {
        ++probeCalls;
        return true;
    });

    service.start();
    DOCTEST_CHECK_EQ(probeCalls, 0);  // bug#634：启动期不再探（首屏不被权限警告拦）
    DOCTEST_CHECK_FALSE(service.snapshot().fdaAlert);

    // 点「从花見导入…」才探并命中置位（闸消耗一次）。
    service.checkFdaAlert();
    DOCTEST_CHECK_EQ(probeCalls, 1);
    DOCTEST_CHECK(service.snapshot().fdaAlert);
    service.checkFdaAlert();
    DOCTEST_CHECK_EQ(probeCalls, 2);
    DOCTEST_CHECK(service.snapshot().fdaAlert);

    // dismiss 清可见位；闸已消耗——同进程内再点导入也不再弹。
    service.dismissFdaAlert();
    DOCTEST_CHECK_FALSE(service.snapshot().fdaAlert);
    service.checkFdaAlert();
    DOCTEST_CHECK_FALSE(service.snapshot().fdaAlert);
    service.stop();

    // 干净服务：探测为假时永不置位（宁漏勿扰）。
    wp::WallpaperService clean;
    clean.setSettingsPathForTest((dir.path / "w2.json").string());
    clean.setPlayerForTest(std::make_unique<wp::NullPlayerBackend>());
    clean.setFdaProbeForTest([] { return false; });
    clean.start();
    clean.checkFdaAlert();
    DOCTEST_CHECK_FALSE(clean.snapshot().fdaAlert);
    clean.stop();
    return true;
})

// 防（bug#531 时序 1）：视频段扫描阻塞中再选目录，旧轮被取代退场时不得误清新轮 scanning，
// 且最终 scanning 回到 false、快照与播放器均落到最新目录。
REGISTER_TEST(wallpaper_core_service_scan_superseded_video_stage,
              "wallpaper core: bug#531 扫描进行中再选目录（视频段被取代）不卡 scanning 且落最新结果", {
    test_support::TempDir dir("wallpaper_scan_superseded_video");
    const fs::path settingsPath = dir.path / "wallpaper" / "settings.json";
    const fs::path dirA = dir.path / "videos_a";
    const fs::path dirB = dir.path / "videos_b";
    fs::create_directories(dirA);
    fs::create_directories(dirB);

    const std::string normA = wp::folder_policy::normalizeFolderPath(dirA.string());
    const std::string normB = wp::folder_policy::normalizeFolderPath(dirB.string());

    BlockingScanGate videoGate;
    auto player = std::make_unique<wp::NullPlayerBackend>();
    wp::NullPlayerBackend* playerRaw = player.get();

    wp::WallpaperService service;
    ScanGateGuard releaseGate{videoGate};
    service.setSettingsPathForTest(settingsPath.string());
    service.setPlayerForTest(std::move(player));
    service.setVideoScannerForTest([&videoGate, normA](const std::string& folder) {
        videoGate.waitGate();
        wp::VideoScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        if (wp::folder_policy::normalizeFolderPath(folder) == normA) {
            result.files = {(fs::path(folder) / "a1.mp4").make_preferred().string()};
        } else {
            result.files = {(fs::path(folder) / "b1.mp4").make_preferred().string(),
                            (fs::path(folder) / "b2.mp4").make_preferred().string(),
                            (fs::path(folder) / "b3.mp4").make_preferred().string()};
        }
        return result;
    });
    service.setImageScannerForTest([](const std::string&, int) {
        return wp::ImageScanResult{};
    });

    service.start();
    std::string error;
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(dirA.string(), &error),
                            "selectFolder A 失败: " + error);
    DOCTEST_REQUIRE(videoGate.waitEntered(1));
    DOCTEST_CHECK(service.snapshot().scanning);

    // 轮次 1 仍阻塞在视频段时切换目录到 B：触发新代次请求。
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(dirB.string(), &error),
                            "selectFolder B 失败: " + error);
    videoGate.release(1);

    // 轮次 1 退场后轮次 2 进入扫描：此时 scanning 必须保持 true（旧轮不得误清新轮）。
    DOCTEST_REQUIRE(videoGate.waitEntered(2));
    DOCTEST_CHECK(service.snapshot().scanning);

    videoGate.release(2);
    const wp::WallpaperSnapshot snapshot = waitForSnapshot(
        service, [](const wp::WallpaperSnapshot& s) {
            return !s.scanning && s.availability == wp::Availability::Playing;
        });
    DOCTEST_CHECK_FALSE(snapshot.scanning);
    DOCTEST_CHECK(snapshot.availability == wp::Availability::Playing);
    DOCTEST_CHECK_EQ(wp::folder_policy::normalizeFolderPath(snapshot.folderPath), normB);
    DOCTEST_CHECK_EQ(snapshot.videoCount, 3);
    DOCTEST_CHECK_EQ(fs::path(loadedPath(*playerRaw)).filename().string(), std::string("b1.mp4"));
    service.stop();
    return true;
})

// 防（bug#531 时序 2）：混合池视频段已完成、阻塞在图片段时连续触发 rescan + 多次选目录
//（A -> B -> C 合并请求），旧轮在图片段复核处被取代后不卡 scanning，结果落到最新目录 C。
REGISTER_TEST(wallpaper_core_service_scan_superseded_image_stage_coalesced,
              "wallpaper core: bug#531 混合池图片段被多次请求合并取代后不卡 scanning 且落最新目录", {
    test_support::TempDir dir("wallpaper_scan_superseded_img_stage");
    const fs::path settingsPath = dir.path / "wallpaper" / "settings.json";
    const fs::path dirA = dir.path / "mix_a";
    const fs::path dirB = dir.path / "mix_b";
    const fs::path dirC = dir.path / "mix_c";
    fs::create_directories(dirA);
    fs::create_directories(dirB);
    fs::create_directories(dirC);

    const std::string normA = wp::folder_policy::normalizeFolderPath(dirA.string());
    const std::string normC = wp::folder_policy::normalizeFolderPath(dirC.string());

    BlockingScanGate imageGate;
    wp::WallpaperService service;
    ScanGateGuard releaseGate{imageGate};
    service.setSettingsPathForTest(settingsPath.string());
    service.setPlayerForTest(std::make_unique<wp::NullPlayerBackend>());
    service.setVideoScannerForTest([normA, normC](const std::string& folder) {
        wp::VideoScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        const std::string norm = wp::folder_policy::normalizeFolderPath(folder);
        if (norm == normA) {
            result.files = {(fs::path(folder) / "a.mp4").make_preferred().string()};
        } else if (norm == normC) {
            result.files = {(fs::path(folder) / "c1.mp4").make_preferred().string(),
                            (fs::path(folder) / "c2.mp4").make_preferred().string()};
        } else {
            result.files = {(fs::path(folder) / "b.mp4").make_preferred().string()};
        }
        return result;
    });
    service.setImageScannerForTest([&imageGate, normC](const std::string& folder, int) {
        imageGate.waitGate();
        wp::ImageScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        if (wp::folder_policy::normalizeFolderPath(folder) == normC) {
            result.files = {(fs::path(folder) / "c_pic.jpg").make_preferred().string()};
            result.total = 1;
            result.passing = 1;
        }
        return result;
    });

    service.start();
    std::string error;
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(dirA.string(), &error),
                            "selectFolder A 失败: " + error);
    DOCTEST_REQUIRE(imageGate.waitEntered(1));
    DOCTEST_CHECK(service.snapshot().scanning);

    // 在混合池图片段阻塞期间连续发起多次扫描请求（合并窗口内 A -> B -> C）。
    service.rescan();
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(dirB.string(), &error),
                            "selectFolder B 失败: " + error);
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(dirC.string(), &error),
                            "selectFolder C 失败: " + error);
    DOCTEST_CHECK(service.snapshot().scanning);

    imageGate.releaseAll();
    const wp::WallpaperSnapshot snapshot = waitForSnapshot(
        service, [&normC](const wp::WallpaperSnapshot& s) {
            return !s.scanning && s.availability == wp::Availability::Playing &&
                   wp::folder_policy::normalizeFolderPath(s.folderPath) == normC;
        });
    DOCTEST_CHECK_FALSE(snapshot.scanning);
    DOCTEST_CHECK(snapshot.availability == wp::Availability::Playing);
    DOCTEST_CHECK_EQ(wp::folder_policy::normalizeFolderPath(snapshot.folderPath), normC);
    DOCTEST_CHECK_EQ(snapshot.videoCount, 2);
    DOCTEST_CHECK_EQ(snapshot.poolImageCount, 1);
    DOCTEST_CHECK_EQ(snapshot.poolCount, 3);
    service.stop();
    return true;
})

// 防（bug#531 时序 3）：纯图片模式阻塞中再次 rescan 被新代次取代不卡 scanning，
// 且扫描进行中 stop() 停机后不残留 scanning == true。
REGISTER_TEST(wallpaper_core_service_scan_superseded_image_mode_and_stop,
              "wallpaper core: bug#531 图片模式被取代不卡 scanning 且 stop 中断不残留", {
    test_support::TempDir dir("wallpaper_scan_superseded_image_mode");
    const fs::path settingsPath = dir.path / "wallpaper" / "settings.json";
    const fs::path imgDir = dir.path / "images";
    fs::create_directories(imgDir);

    BlockingScanGate imageGate;
    std::atomic<int> imageCalls{0};  // 先于 service 声明：析构晚于扫描线程
    wp::WallpaperService service;
    ScanGateGuard releaseGate{imageGate};
    service.setSettingsPathForTest(settingsPath.string());
    service.setPlayerForTest(std::make_unique<wp::NullPlayerBackend>());
    service.setImageScannerForTest([&imageGate, &imageCalls](const std::string& folder, int) {
        wp::ImageScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        result.total = 5;
        if (++imageCalls == 1) {
            // 首轮：5 张全过（将被取代丢弃）。
            result.files = {(fs::path(folder) / "p1.png").make_preferred().string(),
                            (fs::path(folder) / "p2.png").make_preferred().string(),
                            (fs::path(folder) / "p3.png").make_preferred().string(),
                            (fs::path(folder) / "p4.png").make_preferred().string(),
                            (fs::path(folder) / "p5.png").make_preferred().string()};
            result.passing = 5;
        } else {
            // 后续轮：仅 2 张过档（最新请求的结果）。
            result.files = {(fs::path(folder) / "k1.png").make_preferred().string(),
                            (fs::path(folder) / "k2.png").make_preferred().string()};
            result.passing = 2;
        }
        result.filtered = result.total - result.passing;
        imageGate.waitGate();
        return result;
    });

    service.start();
    service.setKind(wp::WallpaperKind::Image);
    std::string error;
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(imgDir.string(), &error),
                            "selectFolder images 失败: " + error);
    DOCTEST_REQUIRE(imageGate.waitEntered(1));
    DOCTEST_CHECK(service.snapshot().scanning);

    // 扫描阻塞中再次请求（等价用户点「重新扫描」）：新代次取代旧轮。
    service.rescan();
    imageGate.release(1);

    DOCTEST_REQUIRE(imageGate.waitEntered(2));
    DOCTEST_CHECK(service.snapshot().scanning);

    imageGate.release(2);
    const wp::WallpaperSnapshot snapshot = waitForSnapshot(
        service, [](const wp::WallpaperSnapshot& s) {
            return !s.scanning && s.availability == wp::Availability::Playing;
        });
    DOCTEST_CHECK_FALSE(snapshot.scanning);
    DOCTEST_CHECK_EQ(snapshot.imagePassing, 2);
    DOCTEST_CHECK_EQ(snapshot.imageFiltered, 3);

    // 时序 3b：扫描阻塞中 stop()，停机后 scanning 必须为 false。
    service.rescan();
    DOCTEST_REQUIRE(imageGate.waitEntered(3));
    DOCTEST_CHECK(service.snapshot().scanning);
    std::thread unblocker([&imageGate] {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        imageGate.releaseAll();
    });
    service.stop();
    unblocker.join();
    DOCTEST_CHECK_FALSE(service.snapshot().scanning);
    return true;
})

// 防（bug#531 看门狗）：真实磁盘/远端挂载扫描长时间卡死时，tickLoop 看门狗超过
// kScanWatchdogTimeout 后强制清 scanning 并作废旧代次；旧扫描事后返回不得覆盖快照，
// 用户仍可重新触发扫描并正常恢复。
REGISTER_TEST(wallpaper_core_service_scan_watchdog_recovers_stuck_scan,
              "wallpaper core: bug#531 扫描超时看门狗清 scanning 作废旧轮且允许重扫", {
    test_support::TempDir dir("wallpaper_scan_watchdog");
    const fs::path settingsPath = dir.path / "wallpaper" / "settings.json";
    const fs::path videoRoot = dir.path / "videos";
    fs::create_directories(videoRoot);

    const wp::RotationClock::time_point baseTime = wp::RotationClock::now();
    std::atomic<std::int64_t> fakeSeconds{0};
    std::atomic<int> videoCalls{0};
    std::atomic<bool> firstScanExited{false};
    BlockingScanGate videoGate;

    wp::WallpaperService service;
    ScanGateGuard releaseGate{videoGate};
    service.setSettingsPathForTest(settingsPath.string());
    service.setPlayerForTest(std::make_unique<wp::NullPlayerBackend>());
    service.setClockForTest([baseTime, &fakeSeconds] {
        return baseTime + std::chrono::seconds(fakeSeconds.load());
    });
    service.setVideoScannerForTest(
        [&videoGate, &videoCalls, &firstScanExited](const std::string& folder) {
            const int call = ++videoCalls;
            wp::VideoScanResult result;
            result.status = wp::LibraryScanStatus::Ok;
            if (call == 1) {
                videoGate.waitGate();
                result.files = {(fs::path(folder) / "stale.mp4").make_preferred().string()};
                firstScanExited.store(true);
                return result;
            }
            result.files = {(fs::path(folder) / "fresh1.mp4").make_preferred().string(),
                            (fs::path(folder) / "fresh2.mp4").make_preferred().string()};
            return result;
        });
    service.setImageScannerForTest([](const std::string&, int) {
        return wp::ImageScanResult{};
    });

    service.start();
    std::string error;
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(videoRoot.string(), &error),
                            "selectFolder 失败: " + error);
    DOCTEST_REQUIRE(videoGate.waitEntered(1));
    DOCTEST_CHECK(service.snapshot().scanning);

    // 低于阈值（119s）：看门狗不得误触。
    fakeSeconds.store(wp::WallpaperService::kScanWatchdogTimeout.count() - 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(350));
    DOCTEST_CHECK(service.snapshot().scanning);

    // 超过阈值（121s）：看门狗在下一拍（250ms）清 scanning 并递增代次。
    fakeSeconds.store(wp::WallpaperService::kScanWatchdogTimeout.count() + 1);
    wp::WallpaperSnapshot snapshot = waitForSnapshot(
        service, [](const wp::WallpaperSnapshot& s) { return !s.scanning; }, 2000);
    DOCTEST_CHECK_FALSE(snapshot.scanning);

    // 放行卡住的旧扫描：因代次已被看门狗作废，其结果不得落入快照。
    videoGate.releaseAll();
    const auto exitDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
    while (!firstScanExited.load() && std::chrono::steady_clock::now() < exitDeadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    DOCTEST_REQUIRE(firstScanExited.load());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    snapshot = service.snapshot();
    DOCTEST_CHECK_FALSE(snapshot.scanning);
    DOCTEST_CHECK_EQ(snapshot.videoCount, 0);
    DOCTEST_CHECK(snapshot.availability != wp::Availability::Playing);

    // 看门狗释放后用户再次重扫：应正常完成并播放最新结果。
    service.rescan();
    snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_CHECK_FALSE(snapshot.scanning);
    DOCTEST_CHECK(snapshot.availability == wp::Availability::Playing);
    DOCTEST_CHECK_EQ(snapshot.videoCount, 2);
    service.stop();
    return true;
})

// 防（bug#531 回归）：正常视频/图片扫描流程与单次扫描异常恢复均不受新收尾逻辑影响。
REGISTER_TEST(wallpaper_core_service_scan_normal_and_exception_recovery,
              "wallpaper core: bug#531 正常视频/图片扫描与扫描异常恢复不受影响", {
    test_support::TempDir dir("wallpaper_scan_normal");
    const fs::path settingsPath = dir.path / "wallpaper" / "settings.json";
    const fs::path videoRoot = dir.path / "videos";
    const fs::path imageRoot = dir.path / "images";
    fs::create_directories(videoRoot);
    fs::create_directories(imageRoot);

    std::atomic<int> videoCalls{0};
    std::atomic<int> imageCalls{0};
    std::atomic<bool> throwNextImageScan{false};

    wp::WallpaperService service;
    service.setSettingsPathForTest(settingsPath.string());
    service.setPlayerForTest(std::make_unique<wp::NullPlayerBackend>());
    service.setVideoScannerForTest([&videoCalls](const std::string& folder) {
        ++videoCalls;
        wp::VideoScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        result.files = {(fs::path(folder) / "v1.mp4").make_preferred().string(),
                        (fs::path(folder) / "v2.mp4").make_preferred().string()};
        return result;
    });
    service.setImageScannerForTest(
        [&imageCalls, &throwNextImageScan, &imageRoot](const std::string& folder, int) {
            ++imageCalls;
            if (throwNextImageScan.exchange(false)) {
                throw std::runtime_error("simulated scan failure");
            }
        wp::ImageScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        if (wp::folder_policy::normalizeFolderPath(folder) ==
            wp::folder_policy::normalizeFolderPath(imageRoot.string())) {
            result.files = {(fs::path(folder) / "i1.jpg").make_preferred().string(),
                            (fs::path(folder) / "i2.png").make_preferred().string()};
            result.total = 2;
            result.passing = 2;
        } else {
            result.files = {(fs::path(folder) / "mix.jpg").make_preferred().string()};
            result.total = 1;
            result.passing = 1;
        }
        return result;
    });

    service.start();
    std::string error;
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(videoRoot.string(), &error),
                            "selectFolder video 失败: " + error);
    wp::WallpaperSnapshot snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_CHECK_FALSE(snapshot.scanning);
    DOCTEST_CHECK_EQ(snapshot.videoCount, 2);
    DOCTEST_CHECK_EQ(snapshot.poolImageCount, 1);
    DOCTEST_CHECK_EQ(snapshot.poolCount, 3);

    service.rescan();
    snapshot = waitForSnapshot(service, [&videoCalls](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing && videoCalls.load() >= 2;
    });
    DOCTEST_CHECK_FALSE(snapshot.scanning);
    DOCTEST_CHECK_EQ(snapshot.videoCount, 2);

    // 切图片模式正常扫描 + 抛异常后 scanning 仍能正确清零并允许重扫恢复。
    service.setKind(wp::WallpaperKind::Image);
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(imageRoot.string(), &error),
                            "selectFolder image 失败: " + error);
    snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_CHECK_FALSE(snapshot.scanning);
    DOCTEST_CHECK_EQ(snapshot.imagePassing, 2);

    throwNextImageScan.store(true);
    const int callsBeforeThrow = imageCalls.load();
    service.rescan();
    snapshot = waitForSnapshot(service, [&throwNextImageScan, &imageCalls, callsBeforeThrow](
                                            const wp::WallpaperSnapshot& s) {
        return !s.scanning && !throwNextImageScan.load() && imageCalls.load() > callsBeforeThrow;
    });
    DOCTEST_CHECK_FALSE(snapshot.scanning);
    DOCTEST_CHECK_FALSE(throwNextImageScan.load());

    const int callsBeforeRecover = imageCalls.load();
    service.rescan();
    snapshot = waitForSnapshot(service, [&imageCalls, callsBeforeRecover](
                                            const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing &&
               imageCalls.load() > callsBeforeRecover;
    });
    DOCTEST_CHECK_FALSE(snapshot.scanning);
    DOCTEST_CHECK_EQ(snapshot.imagePassing, 2);
    DOCTEST_CHECK(imageCalls.load() > callsBeforeRecover);
    service.stop();
    return true;
})

// 防（bug#637）：扫描撞 kLibraryEntryCap 被静默截断——快照必须落 hitEntryCap，
// UI 才有口径如实标注「仅统计前 N 项」；漏字段时统计就是失实数字。
REGISTER_TEST(wallpaper_core_service_scan_hit_entry_cap,
              "wallpaper core: bug#637 扫描撞入口上限落 hitEntryCap（视频/图片来源都覆盖）", {
    test_support::TempDir dir("wallpaper_scan_cap");
    const fs::path settingsPath = dir.path / "wallpaper" / "settings.json";
    const fs::path videoRoot = dir.path / "videos";
    const fs::path imageRoot = dir.path / "images";
    fs::create_directories(videoRoot);
    fs::create_directories(imageRoot);

    wp::WallpaperService service;
    service.setSettingsPathForTest(settingsPath.string());
    service.setPlayerForTest(std::make_unique<wp::NullPlayerBackend>());
    // 混合池：视频段未撞、图片段撞 → 整轮必须标注。
    service.setVideoScannerForTest([](const std::string& folder) {
        wp::VideoScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        result.files = {(fs::path(folder) / "v.mp4").make_preferred().string()};
        return result;
    });
    service.setImageScannerForTest([](const std::string& folder, int) {
        wp::ImageScanResult result;
        result.status = wp::LibraryScanStatus::Ok;
        result.files = {(fs::path(folder) / "i.jpg").make_preferred().string()};
        result.total = 1;
        result.passing = 1;
        result.hitEntryCap = true;
        return result;
    });

    service.start();
    std::string error;
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(videoRoot.string(), &error),
                            "selectFolder 失败: " + error);
    wp::WallpaperSnapshot snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_CHECK(snapshot.hitEntryCap);

    // 图片来源同字段。
    service.setKind(wp::WallpaperKind::Image);
    DOCTEST_REQUIRE_MESSAGE(service.selectFolder(imageRoot.string(), &error),
                            "图片 selectFolder 失败: " + error);
    snapshot = waitForSnapshot(service, [](const wp::WallpaperSnapshot& s) {
        return !s.scanning && s.availability == wp::Availability::Playing;
    });
    DOCTEST_CHECK(snapshot.hitEntryCap);
    service.stop();
    return true;
})
