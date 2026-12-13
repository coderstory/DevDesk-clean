// 壁纸页 UI 无头契约：播放/片库两页、来源与 Tab、四类状态、空态三变体、折叠组、
// 间隔禁用、图片专属卡、片库统计/扫描/目录缺失、1000×640 首屏无滚动条与几何数值。
//
// 每条用例注明防的事故；REGISTER_TEST 描述串必须含 ASCII "wallpaper"（--filter 只认 ASCII）。
// 跨文件前提（节点 id 以 wallpaper_ui.cpp 文件头为准）：
#include "doctest.h"
#include "test_support.h"

#include "core/render/text.h"
#include "core/theme.h"
#include "module_wallpaper/core/model.h"
#include "module_wallpaper/core/presentation.h"
#include "module_wallpaper/core/rotation.h"
#include "module_wallpaper/wallpaper_service.h"
#include "module_wallpaper/wallpaper_ui.h"

#include <algorithm>
#include <cctype>
#include <cmath>


namespace {

namespace wp = module::wallpaper;

using ::core::theme::Tokens;

// 真实页区：窗口 1600×1000 / 1000×640 减侧栏 208、自绘标题条 40（与
// test_settings.cpp 的 formflex 双档同口径）。
constexpr eui::Screen kPage1000x640{792.0f, 600.0f};
constexpr eui::Screen kPage1600x1000{1392.0f, 960.0f};

wp::WallpaperSnapshot makeSnapshot(wp::WallpaperKind kind,
                                   wp::Availability availability,
                                   wp::PlayMode mode = wp::PlayMode::LoopList,
                                   bool manualPaused = false,
                                   wp::HoldReasonSet systemHolds = 0) {
    wp::WallpaperSnapshot s;
    s.kind = kind;
    s.availability = availability;
    s.folderPath = availability == wp::Availability::FolderUnconfigured
                       ? std::string()
                       : (kind == wp::WallpaperKind::Image
                              ? std::string("D:\\Pictures\\Wallpapers")
                              : std::string("D:\\Wallpapers\\动态壁纸"));
    s.scanning = false;
    s.videoCount = 12;
    s.imageTotal = 24;
    s.imagePassing = 18;
    s.imageFiltered = 6;
    s.mode = mode;
    s.rotationIntervalSec = 600;
    s.manualPaused = manualPaused;
    s.systemHolds = systemHolds;
    s.paused = manualPaused || systemHolds != 0;
    s.rate = 1.0f;
    s.volume = 0.82f;
    s.muted = false;
    s.pauseOnBattery = false;
    s.imageMinPixels = 3686400;
    s.imageFit = wp::ImageFit::Fill;
    s.secondsUntilRotation =
        availability == wp::Availability::Playing ? 272 : -1;
    s.rotationProgress = 0.45f;

    wp::presentation::StatusInput in;
    in.kind = kind;
    in.availability = availability;
    in.mode = mode;
    in.paused = s.paused;
    in.manualPaused = s.manualPaused;
    in.systemHolds = s.systemHolds;
    in.itemCount = kind == wp::WallpaperKind::Video ? s.videoCount
                                                    : s.imagePassing;
    in.rotationIntervalSec = s.rotationIntervalSec;
    s.modeLabel = wp::presentation::playModeLabel(mode, kind);
    s.statusTitle = wp::presentation::statusTitle(in);
    s.statusSubtitle = wp::presentation::statusSubtitle(in);
    s.countdownLabel = wp::presentation::countdownLabel(kind, mode, s.paused,
                                                        s.secondsUntilRotation);
    return s;
}

void composeFrame(eui::Ui& ui, const eui::Screen& screen,
                  const wp::WallpaperSnapshot& snapshot,
                  const wp::UiActions& actions, wp::UiState& state) {
    ui.begin("wallpaper_ui_test");
    wp::composeWallpaperUi(ui, screen, snapshot, actions, state);
    ui.end();
    ui.layout(screen.width, screen.height);
}

bool fireClick(eui::Ui& ui, const std::string& id) {
    auto* element = ui.find(id);
    if (element == nullptr || !element->onClick) return false;
    element->onClick();
    return true;
}

std::string elementText(eui::Ui& ui, const std::string& id) {
    auto* element = ui.find(id);
    return element == nullptr ? std::string() : element->text;
}

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

// 只比 RGB：卡片表面透明度（cardFrame 0.92）由组件自身契约管，不在此重复钉。
bool sameColor(const eui::Color& a, const eui::Color& b) {
    return std::fabs(a.r - b.r) < 0.002f && std::fabs(a.g - b.g) < 0.002f &&
           std::fabs(a.b - b.b) < 0.002f;
}

float rightOf(const core::dsl::Element* element) {
    return element == nullptr ? 0.0f
                              : element->frame.x + element->frame.width;
}

// 全树遍历：用于「唯一来源分段」「不存在禁用入口」「所有元素不越界」这类整树断言。
void walkElements(const core::dsl::Element& element,
                  const std::function<void(const core::dsl::Element&)>& fn) {
    fn(element);
    for (const auto& child : element.children) {
        walkElements(*child, fn);
    }
}

void walkTree(const eui::Ui& ui,
              const std::function<void(const core::dsl::Element&)>& fn) {
    for (const auto& root : ui.roots()) {
        walkElements(*root, fn);
    }
}

// composeFrame 以 begin("wallpaper_ui_test") 组帧：element.id 存的是 resolveId
// 后的页面级全名，而 Ui::normalizeScopeId 为私有——这里等价剥页前缀还原模块内
// id，供整树计数 / 前缀豁免类断言使用。
std::string scopedId(const core::dsl::Element& element) {
    const std::string kPagePrefix = "wallpaper_ui_test.";
    if (element.id.rfind(kPagePrefix, 0) == 0) {
        return element.id.substr(kPagePrefix.size());
    }
    return element.id;
}

int countExactId(const eui::Ui& ui, const std::string& id) {
    int count = 0;
    walkTree(ui, [&](const core::dsl::Element& element) {
        if (scopedId(element) == id) ++count;
    });
    return count;
}

} // namespace

// 防：改动布局时把页面左右 padding / 卡内 padding / 卡距 / 圆角 / 字号改回近似值，
// 或让 1600×1000 首屏出现滚动条。
REGISTER_TEST(wallpaper_ui_geometry_1600,
              "wallpaper_ui: 1600×1000 页区几何逐值（padding 32/20、卡距 16、圆角 12、字号 24/15/14/12、按钮 40）", {
    const Tokens& t = ::core::theme::current();
    eui::Ui ui;
    wp::UiState state;
    const wp::WallpaperSnapshot snapshot =
        makeSnapshot(wp::WallpaperKind::Video, wp::Availability::Playing,
                     wp::PlayMode::LoopList);
    composeFrame(ui, kPage1600x1000, snapshot, {}, state);

    DOCTEST_REQUIRE_FIND(page, ui.find("wallpaper.page"));
    DOCTEST_CHECK_EQ(page->frame.width, 1392.0f);
    DOCTEST_CHECK_EQ(page->frame.height, 960.0f);

    DOCTEST_REQUIRE_FIND(title, ui.find("wallpaper.title"));
    DOCTEST_CHECK_EQ(title->text, std::string("动态壁纸"));
    DOCTEST_CHECK_EQ(title->fontSize, 24.0f);
    DOCTEST_CHECK_EQ(title->fontWeight, 600);  // need219 §2.1 页头 600（原 700 断言随 D1 同步）
    DOCTEST_CHECK_EQ(title->lineHeight, 40.0f);

    const auto* header = ui.find("wallpaper.header");
    const auto* tabs = ui.find("wallpaper.tabs");
    const auto* scroll = ui.find("wallpaper.scroll");
    DOCTEST_REQUIRE(header != nullptr);
    DOCTEST_REQUIRE(tabs != nullptr);
    DOCTEST_REQUIRE(scroll != nullptr);
    DOCTEST_CHECK_EQ(header->frame.height, 40.0f);
    DOCTEST_CHECK_EQ(tabs->frame.height, 40.0f);
    DOCTEST_CHECK_EQ(tabs->frame.y, 56.0f);          // 页头 40 + 间距 16
    DOCTEST_CHECK_EQ(scroll->frame.y, 112.0f);       // + Tab 40 + 间距 16
    DOCTEST_CHECK_EQ(scroll->frame.x, 32.0f);
    DOCTEST_CHECK_EQ(scroll->frame.width, 1328.0f);
    DOCTEST_CHECK_EQ(scroll->frame.height, 816.0f);  // 960 - 32 - 40 - 16 - 40 - 16
    DOCTEST_CHECK(ui.find("wallpaper.scroll.scroll") == nullptr);

    DOCTEST_REQUIRE_FIND(card, ui.find("wallpaper.card.status"));
    DOCTEST_CHECK_EQ(card->frame.x, 32.0f);
    DOCTEST_CHECK_EQ(card->frame.width, 1328.0f);
    DOCTEST_CHECK_EQ(rightOf(card), 1360.0f);        // 1392 - 32
    DOCTEST_CHECK_EQ(card->frame.height, 104.0f);

    DOCTEST_REQUIRE_FIND(cardBg, ui.find("wallpaper.card.status.bg"));
    DOCTEST_CHECK_EQ(cardBg->radius, t.sizes.radiusLarge);
    DOCTEST_CHECK_EQ(cardBg->border.width, 1.0f);
    DOCTEST_CHECK(sameColor(cardBg->color, t.colors.surface));
    DOCTEST_CHECK(cardBg->shadow.enabled);

    DOCTEST_REQUIRE_FIND(dot, ui.find("wallpaper.status.dot"));
    DOCTEST_CHECK_EQ(dot->frame.x - card->frame.x, 20.0f);  // 卡内 padding 20
    DOCTEST_CHECK_EQ(dot->frame.width, 8.0f);
    DOCTEST_CHECK(sameColor(dot->color, t.colors.success));

    DOCTEST_REQUIRE_FIND(statusTitle, ui.find("wallpaper.status.title"));
    DOCTEST_CHECK_EQ(statusTitle->text, snapshot.statusTitle);
    DOCTEST_CHECK_EQ(statusTitle->fontSize, 15.0f);
    DOCTEST_CHECK_EQ(statusTitle->fontWeight, 600);
    DOCTEST_REQUIRE_FIND(subtitle, ui.find("wallpaper.status.subtitle"));
    DOCTEST_CHECK_EQ(subtitle->text, snapshot.statusSubtitle);
    DOCTEST_CHECK_EQ(subtitle->fontSize, 14.0f);

    const auto* modeCard = ui.find("wallpaper.card.mode");
    const auto* intervalCard = ui.find("wallpaper.card.interval");
    DOCTEST_REQUIRE(modeCard != nullptr);
    DOCTEST_REQUIRE(intervalCard != nullptr);
    DOCTEST_CHECK_EQ(modeCard->frame.y - (card->frame.y + card->frame.height),
                     16.0f);
    DOCTEST_CHECK_EQ(modeCard->frame.width, 656.0f);   // (1328 - 16) / 2
    DOCTEST_CHECK_EQ(intervalCard->frame.x - rightOf(modeCard), 16.0f);
    DOCTEST_CHECK_EQ(rightOf(intervalCard), 1360.0f);
    DOCTEST_CHECK_EQ(modeCard->frame.height, 148.0f);

    DOCTEST_REQUIRE_FIND(modeTitle, ui.find("wallpaper.card.mode.title"));
    DOCTEST_CHECK_EQ(modeTitle->fontSize, 15.0f);
    DOCTEST_CHECK_EQ(modeTitle->fontWeight, 600);
    DOCTEST_REQUIRE_FIND(modeHint, ui.find("wallpaper.card.mode.hint"));
    DOCTEST_CHECK_EQ(modeHint->fontSize, 12.0f);

    const auto* pause = ui.find("wallpaper.status.pause");
    const auto* next = ui.find("wallpaper.status.next");
    DOCTEST_REQUIRE(pause != nullptr);
    DOCTEST_REQUIRE(next != nullptr);
    DOCTEST_CHECK_EQ(pause->frame.height, 40.0f);  // ui_kit::kButtonHeight
    DOCTEST_CHECK_EQ(next->frame.height, 40.0f);

    const auto* effects = ui.find("wallpaper.card.speed");
    const auto* holds = ui.find("wallpaper.card.holds");
    DOCTEST_REQUIRE(effects != nullptr);
    DOCTEST_REQUIRE(holds != nullptr);
    DOCTEST_CHECK_EQ(effects->frame.height, 56.0f);  // 默认收起
    DOCTEST_CHECK_EQ(holds->frame.height, 56.0f);
    DOCTEST_CHECK_EQ(effects->frame.y -
                         (modeCard->frame.y + modeCard->frame.height),
                     16.0f);
    DOCTEST_CHECK_EQ(holds->frame.y -
                         (effects->frame.y + effects->frame.height),
                     16.0f);
    return true;
})

// 防：最小窗（页区 792×600）首屏出现纵向滚动条（需求 §7.5，默认字号档口径；
// 130% 档显式允许滚动见 wallpaper_ui_fontscale_130_scroll），或卡片越出视口。
REGISTER_TEST(wallpaper_ui_min_window_no_scroll,
              "wallpaper_ui: 1000×640 页区 792×600 首屏零纵向滚动条（视频/图片、播放/片库/空态）", {
    struct Scenario {
        const char* name;
        wp::WallpaperKind kind;
        wp::Availability availability;
        wp::PlayMode mode;
        int tab;
    };
    const Scenario scenarios[] = {
        {"video-play", wp::WallpaperKind::Video, wp::Availability::Playing,
         wp::PlayMode::LoopSingle, 0},
        {"video-library", wp::WallpaperKind::Video, wp::Availability::Playing,
         wp::PlayMode::LoopList, 1},
        {"image-play", wp::WallpaperKind::Image, wp::Availability::Playing,
         wp::PlayMode::LoopList, 0},
        {"image-library", wp::WallpaperKind::Image, wp::Availability::Playing,
         wp::PlayMode::LoopList, 1},
        {"video-empty-play", wp::WallpaperKind::Video,
         wp::Availability::FolderUnconfigured, wp::PlayMode::LoopSingle, 0},
        {"video-empty-library", wp::WallpaperKind::Video,
         wp::Availability::FolderMissing, wp::PlayMode::LoopSingle, 1},
    };
    for (const Scenario& scenario : scenarios) {
        eui::Ui ui;
        wp::UiState state;
        state.tab = scenario.tab;
        const wp::WallpaperSnapshot snapshot = makeSnapshot(
            scenario.kind, scenario.availability, scenario.mode);
        composeFrame(ui, kPage1000x640, snapshot, {}, state);
        DOCTEST_CHECK_MESSAGE(ui.find("wallpaper.scroll") != nullptr,
                              std::string(scenario.name) +
                                  " 缺内容滚动视口");
        DOCTEST_CHECK_MESSAGE(ui.find("wallpaper.scroll.scroll") == nullptr,
                              std::string(scenario.name) +
                                  " 首屏不应出现纵向滚动条");
        // 所有可见卡片必须落在视口内（滚动视口顶 112、高 456）。
        DOCTEST_REQUIRE_FIND(scroll, ui.find("wallpaper.scroll"));
        const float viewportBottom = scroll->frame.y + scroll->frame.height;
        std::vector<std::string> cardIds;
        walkTree(ui, [&](const core::dsl::Element& element) {
            const std::string id = scopedId(element);
            if (id.rfind("wallpaper.card.", 0) == 0 &&
                id.find(".bg") == std::string::npos &&
                id.find(".title") == std::string::npos &&
                id.find(".hint") == std::string::npos) {
                cardIds.push_back(id);
            }
        });
        for (const std::string& id : cardIds) {
            DOCTEST_REQUIRE_FIND(element, ui.find(id));
            DOCTEST_CHECK_MESSAGE(element->frame.x >= 0.5f,
                                  std::string(scenario.name) + " " + id +
                                      " 左缘越界");
            DOCTEST_CHECK_MESSAGE(rightOf(element) <= 792.0f + 0.5f,
                                  std::string(scenario.name) + " " + id +
                                      " 右缘越界");
            DOCTEST_CHECK_MESSAGE(element->frame.y >= -0.5f &&
                                      element->frame.y + element->frame.height <=
                                          viewportBottom + 0.5f,
                                  std::string(scenario.name) + " " + id +
                                      " 纵向越界（视口底 " +
                                      std::to_string(viewportBottom) + "）");
        }
    }
    return true;
})

// 防：来源开关在片库重复出现（§7.4 明确「来源切换不在卡片里重复」）；切换来源后
// 页面不立刻换布局（草稿状态失效），以及 Tab 在两种状态下消失。
REGISTER_TEST(wallpaper_ui_sources_and_tabs,
              "wallpaper_ui: 来源分段只在页头且切换当帧换布局；播放/片库 Tab 两种来源都可见", {
    wp::UiState state;
    eui::Ui videoUi;
    const wp::WallpaperSnapshot video = makeSnapshot(
        wp::WallpaperKind::Video, wp::Availability::Playing,
        wp::PlayMode::LoopList);
    composeFrame(videoUi, kPage1000x640, video, {}, state);
    DOCTEST_CHECK_EQ(countExactId(videoUi, "wallpaper.source"), 1);
    const auto* header = videoUi.find("wallpaper.header");
    const auto* source = videoUi.find("wallpaper.source");
    DOCTEST_REQUIRE(header != nullptr);
    DOCTEST_REQUIRE(source != nullptr);
    DOCTEST_CHECK(source->frame.x >= header->frame.x &&
                  rightOf(source) <= rightOf(header) + 0.5f);
    const auto* sourceVideo = videoUi.find("wallpaper.source.video");
    const auto* sourceImage = videoUi.find("wallpaper.source.image");
    DOCTEST_REQUIRE(sourceVideo != nullptr);
    DOCTEST_REQUIRE(sourceImage != nullptr);
    DOCTEST_CHECK(sourceVideo->frame.x < sourceImage->frame.x);
    DOCTEST_CHECK_EQ(elementText(videoUi, "wallpaper.source.video.text"),
                     std::string("视频"));
    DOCTEST_CHECK_EQ(elementText(videoUi, "wallpaper.source.image.text"),
                     std::string("图片"));
    DOCTEST_CHECK(videoUi.find("wallpaper.tabs.0") != nullptr);
    DOCTEST_CHECK(videoUi.find("wallpaper.tabs.1") != nullptr);
    DOCTEST_CHECK_EQ(elementText(videoUi, "wallpaper.tabs.0.text"),
                     std::string("播放"));
    DOCTEST_CHECK_EQ(elementText(videoUi, "wallpaper.tabs.1.text"),
                     std::string("片库"));

    // 片库页页头与 Tab 仍可见；片库内部仅一处来源分段。
    DOCTEST_CHECK(fireClick(videoUi, "wallpaper.tabs.1.hit"));
    DOCTEST_CHECK_EQ(state.tab, 1);
    eui::Ui libraryUi;
    composeFrame(libraryUi, kPage1000x640, video, {}, state);
    DOCTEST_CHECK(libraryUi.find("wallpaper.header") != nullptr);
    DOCTEST_CHECK(libraryUi.find("wallpaper.tabs") != nullptr);
    DOCTEST_CHECK_EQ(countExactId(libraryUi, "wallpaper.source"), 1);
    DOCTEST_CHECK(libraryUi.find("wallpaper.card.status") == nullptr);
    DOCTEST_CHECK(libraryUi.find("wallpaper.card.folder") != nullptr);

    // 切换来源：动作被调用；同一帧（快照仍是视频）按草稿渲染成图片布局。
    wp::WallpaperKind requestedKind = wp::WallpaperKind::Video;
    wp::UiActions actions;
    actions.setKind = [&requestedKind](wp::WallpaperKind kind) {
        requestedKind = kind;
    };
    wp::UiState switchState;
    eui::Ui switchUi;
    composeFrame(switchUi, kPage1000x640, video, actions, switchState);
    DOCTEST_CHECK(fireClick(switchUi, "wallpaper.source.image"));
    DOCTEST_CHECK(requestedKind == wp::WallpaperKind::Image);
    DOCTEST_CHECK(switchState.kindDraft == wp::WallpaperKind::Image);
    // 快照仍是视频（服务下一帧才会变），UI 按草稿立即渲染图片布局。
    eui::Ui draftUi;
    composeFrame(draftUi, kPage1000x640, video, actions, switchState);
    DOCTEST_CHECK_EQ(elementText(draftUi, "wallpaper.card.mode.title"),
                     std::string("轮播方式"));
    DOCTEST_CHECK(draftUi.find("wallpaper.card.speed") == nullptr);
    return true;
})

// 防：四类状态串文案（手动暂停显示原因、系统让路漏原因、空态仍画状态卡、
// 播放/暂停的颜色与进度条条件错位）。状态标题/副题必须逐字等于快照字段。
REGISTER_TEST(wallpaper_ui_status_four_states,
              "wallpaper_ui: 四类状态（播放/手动暂停/系统让路/空态）文案严格取快照", {
    const Tokens& t = ::core::theme::current();
    {
        wp::UiState state;
        eui::Ui ui;
        const wp::WallpaperSnapshot snapshot = makeSnapshot(
            wp::WallpaperKind::Video, wp::Availability::Playing,
            wp::PlayMode::LoopList);
        composeFrame(ui, kPage1600x1000, snapshot, {}, state);
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.status.title"),
                         snapshot.statusTitle);
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.status.subtitle"),
                         snapshot.statusSubtitle);
        DOCTEST_CHECK(ui.find("wallpaper.status.reasons") == nullptr);
        DOCTEST_CHECK(ui.find("wallpaper.status.progress") != nullptr);
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.status.countdown"),
                         std::string("04:32"));
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.status.countdown.label"),
                         std::string("距下次换片"));
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.status.pause.text"),
                         std::string("暂停"));
        DOCTEST_REQUIRE_FIND(dot, ui.find("wallpaper.status.dot"));
        DOCTEST_CHECK(sameColor(dot->color, t.colors.success));
    }
    {
        wp::UiState state;
        eui::Ui ui;
        const wp::WallpaperSnapshot snapshot = makeSnapshot(
            wp::WallpaperKind::Video, wp::Availability::Playing,
            wp::PlayMode::LoopList, /*manualPaused=*/true);
        composeFrame(ui, kPage1600x1000, snapshot, {}, state);
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.status.title"),
                         std::string("已暂停"));
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.status.subtitle"),
                         std::string("点『继续』恢复播放。"));
        DOCTEST_CHECK(ui.find("wallpaper.status.reasons") == nullptr);
        DOCTEST_CHECK(ui.find("wallpaper.status.progress") == nullptr);
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.status.countdown"),
                         std::string("—"));
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.status.countdown.label"),
                         std::string("等待恢复"));
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.status.pause.text"),
                         std::string("继续"));
        DOCTEST_REQUIRE_FIND(dot, ui.find("wallpaper.status.dot"));
        DOCTEST_CHECK(sameColor(dot->color, t.colors.warning));
    }
    {
        wp::UiState state;
        eui::Ui ui;
        const wp::HoldReasonSet holds =
            wp::holdReasonBit(wp::HoldReason::Fullscreen) |
            wp::holdReasonBit(wp::HoldReason::ScreenLocked);
        const wp::WallpaperSnapshot snapshot = makeSnapshot(
            wp::WallpaperKind::Video, wp::Availability::Playing,
            wp::PlayMode::LoopList, /*manualPaused=*/false, holds);
        composeFrame(ui, kPage1600x1000, snapshot, {}, state);
        DOCTEST_REQUIRE_FIND(reasons, ui.find("wallpaper.status.reasons"));
        const std::string reasonsText =
            elementText(ui, "wallpaper.status.reasons.text");
        DOCTEST_CHECK(contains(reasonsText, "检测到全屏/最大化窗口"));
        DOCTEST_CHECK(contains(reasonsText, "屏幕已锁定"));
        DOCTEST_CHECK(contains(reasonsText, "、"));
        DOCTEST_CHECK(contains(elementText(ui, "wallpaper.status.title"),
                               "已暂停 · "));
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.status.countdown"),
                         std::string("—"));
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.status.countdown.label"),
                         std::string("等待恢复"));
        DOCTEST_CHECK(ui.find("wallpaper.status.progress") == nullptr);
    }
    {
        wp::UiState state;
        eui::Ui ui;
        const wp::WallpaperSnapshot snapshot = makeSnapshot(
            wp::WallpaperKind::Video, wp::Availability::FolderUnconfigured,
            wp::PlayMode::LoopSingle);
        composeFrame(ui, kPage1600x1000, snapshot, {}, state);
        DOCTEST_CHECK(ui.find("wallpaper.card.status") == nullptr);
        DOCTEST_REQUIRE_FIND(empty, ui.find("wallpaper.card.empty"));
        const auto copy =
            wp::presentation::emptyStateCopy(snapshot.availability,
                                             snapshot.kind);
        DOCTEST_REQUIRE(copy.has_value());
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.card.empty.title"),
                         copy->title);
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.empty.body"), copy->reason);
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.empty.primary.text"),
                         copy->primaryAction);
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.empty.secondary.text"),
                         copy->secondaryAction);
        DOCTEST_CHECK(ui.find("wallpaper.card.mode") == nullptr);
        DOCTEST_CHECK(ui.find("wallpaper.card.interval") == nullptr);
        DOCTEST_CHECK(ui.find("wallpaper.card.speed") == nullptr);
        DOCTEST_CHECK(ui.find("wallpaper.card.audio") == nullptr);
        DOCTEST_CHECK(ui.find("wallpaper.card.holds") != nullptr);
        DOCTEST_REQUIRE_FIND(primary, ui.find("wallpaper.empty.primary"));
        DOCTEST_CHECK_EQ(primary->frame.height, 40.0f);
    }
    return true;
})

// 防（bug#633）：服务端 playbackError 采到后 UI 零消费——状态卡须显示错误行（含原因文本），
// 无错误时整行不建、卡高不变；有错误行时卡高 +20 且右侧按钮仍按基础高度居中。
REGISTER_TEST(wallpaper_ui_status_playback_error_row,
              "wallpaper_ui: 状态卡消费 playbackError（有错误建 error 行并增高，无错误不建）", {
    const Tokens& t = ::core::theme::current();
    {
        wp::UiState state;
        eui::Ui ui;
        const wp::WallpaperSnapshot snapshot = makeSnapshot(
            wp::WallpaperKind::Video, wp::Availability::Playing,
            wp::PlayMode::LoopList);
        composeFrame(ui, kPage1600x1000, snapshot, {}, state);
        DOCTEST_CHECK(ui.find("wallpaper.status.error") == nullptr);
        DOCTEST_REQUIRE_FIND(card, ui.find("wallpaper.card.status"));
        DOCTEST_CHECK_EQ(card->frame.height, 104.0f);
    }
    {
        wp::UiState state;
        eui::Ui ui;
        wp::WallpaperSnapshot snapshot = makeSnapshot(
            wp::WallpaperKind::Video, wp::Availability::Playing,
            wp::PlayMode::LoopList);
        snapshot.playbackError = "解码失败: 文件已损坏";
        composeFrame(ui, kPage1600x1000, snapshot, {}, state);
        DOCTEST_REQUIRE_FIND(card, ui.find("wallpaper.card.status"));
        DOCTEST_CHECK_EQ(card->frame.height, 124.0f);  // 104 基础 + 20 错误行
        const std::string errorText = elementText(ui, "wallpaper.status.error");
        DOCTEST_CHECK(contains(errorText, "解码失败: 文件已损坏"));
        DOCTEST_REQUIRE_FIND(errorNode, ui.find("wallpaper.status.error"));
        DOCTEST_CHECK(sameColor(errorNode->textColor, t.colors.errorText));
        // 右侧按钮仍按基础高度居中：104 卡时 y = (104-40)/2 = 32。
        DOCTEST_REQUIRE_FIND(next, ui.find("wallpaper.status.next"));
        DOCTEST_CHECK_EQ(next->frame.y - card->frame.y, 32.0f);
    }
    {
        // 系统让路 × 错误行叠加档（bug#633 审计 P2）：卡高 = 140 基础（含原因 chip）+ 20
        // 错误行；错误行 y = 124（chip 底 76 + chip 高 44），右侧按钮仍按 140 基础居中。
        wp::UiState state;
        eui::Ui ui;
        wp::WallpaperSnapshot snapshot = makeSnapshot(
            wp::WallpaperKind::Video, wp::Availability::Playing,
            wp::PlayMode::LoopList, /*manualPaused=*/false,
            wp::holdReasonBit(wp::HoldReason::Fullscreen));
        snapshot.playbackError = "解码失败: 文件已损坏";
        composeFrame(ui, kPage1600x1000, snapshot, {}, state);
        DOCTEST_REQUIRE_FIND(card, ui.find("wallpaper.card.status"));
        DOCTEST_CHECK_EQ(card->frame.height, 160.0f);  // 系统让路 140 + 错误行 20
        DOCTEST_REQUIRE_FIND(errorNode, ui.find("wallpaper.status.error"));
        DOCTEST_CHECK_EQ(errorNode->frame.y - card->frame.y, 124.0f);
        // 错误行只向下追加：按钮仍按基础高度 140 居中（y = (140-40)/2 = 50），不被错误行挤动。
        DOCTEST_REQUIRE_FIND(next, ui.find("wallpaper.status.next"));
        DOCTEST_CHECK_EQ(next->frame.y - card->frame.y, 50.0f);
    }
    return true;
})

// 防：空态三变体文案混用（未配置/目录不存在/0 可播），或图片空态宣称已按像素档过滤。
REGISTER_TEST(wallpaper_ui_empty_variants,
              "wallpaper_ui: 空态三变体 × 视频/图片，文案逐字来自 presentation::emptyStateCopy", {
    const wp::Availability variants[] = {
        wp::Availability::FolderUnconfigured, wp::Availability::FolderMissing,
        wp::Availability::NoPlayableVideos};
    const wp::WallpaperKind kinds[] = {wp::WallpaperKind::Video,
                                       wp::WallpaperKind::Image};
    for (wp::Availability availability : variants) {
        for (wp::WallpaperKind kind : kinds) {
            wp::UiState state;
            eui::Ui ui;
            const wp::WallpaperSnapshot snapshot =
                makeSnapshot(kind, availability, wp::PlayMode::LoopSingle);
            composeFrame(ui, kPage1000x640, snapshot, {}, state);
            const auto copy =
                wp::presentation::emptyStateCopy(availability, kind);
            DOCTEST_REQUIRE(copy.has_value());
            DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.card.empty.title"),
                             copy->title);
            DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.empty.body"),
                             copy->reason);
            DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.empty.primary.text"),
                             copy->primaryAction);
            DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.empty.secondary.text"),
                             copy->secondaryAction);
            if (kind == wp::WallpaperKind::Image) {
                DOCTEST_CHECK(contains(
                    elementText(ui, "wallpaper.empty.support"), "jpg"));
            } else {
                DOCTEST_CHECK(contains(
                    elementText(ui, "wallpaper.empty.support"), "mp4"));
            }
        }
    }
    return true;
})

// 防：折叠组退化成单卡展开（速度与音频必须整组开合）、让路组与效果组联动、
// 默认展开、以及折叠状态被持久化（跨 UiState 重建仍收起是本条的反向锚）。
REGISTER_TEST(wallpaper_ui_fold_groups,
              "wallpaper_ui: 速度+音频共用折叠组（点任一标题整组开合）、让路独立、默认收起", {
    eui::Ui ui;
    wp::UiState state;
    const wp::WallpaperSnapshot snapshot = makeSnapshot(
        wp::WallpaperKind::Video, wp::Availability::Playing,
        wp::PlayMode::LoopList);
    composeFrame(ui, kPage1600x1000, snapshot, {}, state);
    DOCTEST_REQUIRE(ui.find("wallpaper.card.speed") != nullptr);
    DOCTEST_REQUIRE(ui.find("wallpaper.card.audio") != nullptr);
    DOCTEST_REQUIRE(ui.find("wallpaper.card.holds") != nullptr);
    DOCTEST_CHECK_EQ(ui.find("wallpaper.card.speed")->frame.height, 56.0f);
    DOCTEST_CHECK_EQ(ui.find("wallpaper.card.audio")->frame.height, 56.0f);
    DOCTEST_CHECK_EQ(ui.find("wallpaper.card.holds")->frame.height, 56.0f);
    DOCTEST_CHECK(ui.find("wallpaper.speed.slider") == nullptr);
    DOCTEST_CHECK(ui.find("wallpaper.audio.slider") == nullptr);
    DOCTEST_CHECK(ui.find("wallpaper.holds.reason.0") == nullptr);
    // need:311：收起态不建缓存行（首屏常驻行数不变）。
    DOCTEST_CHECK(ui.find("wallpaper.card.cache") == nullptr);

    DOCTEST_CHECK(fireClick(ui, "wallpaper.speed.title"));
    eui::Ui expandedUi;
    composeFrame(expandedUi, kPage1600x1000, snapshot, {}, state);
    DOCTEST_REQUIRE(expandedUi.find("wallpaper.card.speed") != nullptr);
    DOCTEST_REQUIRE(expandedUi.find("wallpaper.card.audio") != nullptr);
    DOCTEST_REQUIRE(expandedUi.find("wallpaper.card.holds") != nullptr);
    DOCTEST_CHECK_EQ(expandedUi.find("wallpaper.card.speed")->frame.height,
                     150.0f);
    DOCTEST_CHECK_EQ(expandedUi.find("wallpaper.card.audio")->frame.height,
                     150.0f);
    DOCTEST_CHECK(expandedUi.find("wallpaper.speed.slider") != nullptr);
    DOCTEST_CHECK(expandedUi.find("wallpaper.audio.slider") != nullptr);
    DOCTEST_CHECK(expandedUi.find("wallpaper.audio.mute.track") != nullptr);
    // need:311：效果组展开多出「视频缓存到内存」行（组高 222 = 150 + 16 + 56）。
    DOCTEST_CHECK_EQ(expandedUi.find("wallpaper.play.effects")->frame.height,
                     222.0f);
    DOCTEST_REQUIRE(expandedUi.find("wallpaper.card.cache") != nullptr);
    DOCTEST_CHECK_EQ(expandedUi.find("wallpaper.card.cache")->frame.height, 56.0f);
    DOCTEST_CHECK_EQ(expandedUi.find("wallpaper.card.cache")->frame.y,
                     expandedUi.find("wallpaper.card.speed")->frame.y +
                         expandedUi.find("wallpaper.card.speed")->frame.height +
                         16.0f);
    DOCTEST_CHECK(expandedUi.find("wallpaper.cache.track") != nullptr);
    DOCTEST_CHECK_EQ(
        expandedUi.find("wallpaper.card.holds")->frame.height, 56.0f);

    DOCTEST_CHECK(fireClick(expandedUi, "wallpaper.holds.title"));
    eui::Ui holdsUi;
    composeFrame(holdsUi, kPage1600x1000, snapshot, {}, state);
    DOCTEST_REQUIRE(holdsUi.find("wallpaper.card.holds") != nullptr);
    DOCTEST_CHECK_EQ(holdsUi.find("wallpaper.card.holds")->frame.height,
                     192.0f);
    for (int i = 0; i < 4; ++i) {
        DOCTEST_CHECK_MESSAGE(
            holdsUi.find("wallpaper.holds.reason." + std::to_string(i)) !=
                nullptr,
            "让路原因 chip " + std::to_string(i) + " 缺失");
    }
    DOCTEST_CHECK(holdsUi.find("wallpaper.holds.battery.track") != nullptr);
    DOCTEST_REQUIRE(holdsUi.find("wallpaper.card.speed") != nullptr);
    DOCTEST_CHECK_EQ(holdsUi.find("wallpaper.card.speed")->frame.height,
                     150.0f);

    // 点音频标题 → 整组收起；让路保持展开（互不联动）。
    DOCTEST_CHECK(fireClick(holdsUi, "wallpaper.audio.title"));
    eui::Ui collapsedUi;
    composeFrame(collapsedUi, kPage1600x1000, snapshot, {}, state);
    DOCTEST_REQUIRE(collapsedUi.find("wallpaper.card.speed") != nullptr);
    DOCTEST_REQUIRE(collapsedUi.find("wallpaper.card.audio") != nullptr);
    DOCTEST_REQUIRE(collapsedUi.find("wallpaper.card.holds") != nullptr);
    DOCTEST_CHECK_EQ(collapsedUi.find("wallpaper.card.speed")->frame.height,
                     56.0f);
    DOCTEST_CHECK_EQ(collapsedUi.find("wallpaper.card.audio")->frame.height,
                     56.0f);
    DOCTEST_CHECK(collapsedUi.find("wallpaper.speed.slider") == nullptr);
    DOCTEST_CHECK(collapsedUi.find("wallpaper.audio.slider") == nullptr);
    DOCTEST_CHECK_EQ(collapsedUi.find("wallpaper.card.holds")->frame.height,
                     192.0f);

    // 新会话状态 = 默认收起（不持久化）。
    wp::UiState freshState;
    eui::Ui freshUi;
    composeFrame(freshUi, kPage1600x1000, snapshot, {}, freshState);
    DOCTEST_REQUIRE(freshUi.find("wallpaper.card.speed") != nullptr);
    DOCTEST_REQUIRE(freshUi.find("wallpaper.card.holds") != nullptr);
    DOCTEST_CHECK_EQ(freshUi.find("wallpaper.card.speed")->frame.height,
                     56.0f);
    DOCTEST_CHECK_EQ(freshUi.find("wallpaper.card.holds")->frame.height,
                     56.0f);
    return true;
})

// 防：单循环 / 单张不变仍能改间隔（禁用失效）、遮罩被 dropdown 子树 z 序压制
// （审计 F2：存在性断言是假绿，必须钉 z 覆盖 + 遮罩帧覆盖字段 + 点击门闩）、
// 间隔档位与秒数映射错、模式标签串来源。
REGISTER_TEST(wallpaper_ui_interval_and_modes,
              "wallpaper_ui: 单循环/单张不变禁用间隔（遮罩 z 覆盖+阻断）；档位 5/10/15/30/60/120；模式标签随来源", {
    {
        wp::UiState state;
        eui::Ui ui;
        const wp::WallpaperSnapshot snapshot = makeSnapshot(
            wp::WallpaperKind::Video, wp::Availability::Playing,
            wp::PlayMode::LoopSingle);
        composeFrame(ui, kPage1600x1000, snapshot, {}, state);
        DOCTEST_CHECK(ui.find("wallpaper.interval.dropdown") != nullptr);
        const auto* mask = ui.find("wallpaper.interval.dropdown.disabled");
        const auto* dropdownRoot = ui.find("wallpaper.interval.dropdown");
        const auto* field = ui.find("wallpaper.interval.dropdown.field");
        DOCTEST_REQUIRE(mask != nullptr);
        DOCTEST_REQUIRE(dropdownRoot != nullptr);
        DOCTEST_REQUIRE(field != nullptr);
        // 变异敏感（审计 F3）：遮罩 zIndex 必须 > dropdown 根 stack 恒定档——
        // 否则字段子树按 subtreeMaxZIndex 后绘 + 先命中，遮罩不可见且点击穿透。
        // 回退 wallpaper_ui.cpp 的 zIndex(25) 本断言即红。
        DOCTEST_CHECK(mask->zIndex > dropdownRoot->zIndex);
        DOCTEST_CHECK(mask->interactive);  // blockPointer：命中先落遮罩
        // 遮罩帧必须完整盖住字段帧（视觉遮蔽 + 命中区域覆盖）。
        DOCTEST_CHECK(mask->frame.x <= field->frame.x + 0.5f);
        DOCTEST_CHECK(mask->frame.y <= field->frame.y + 0.5f);
        DOCTEST_CHECK(mask->frame.x + mask->frame.width >=
                      field->frame.x + field->frame.width - 0.5f);
        DOCTEST_CHECK(mask->frame.y + mask->frame.height >=
                      field->frame.y + field->frame.height - 0.5f);
        // 失效门闩：字段点击经 onOpenChange 也打不开弹层（state 停 false）。
        DOCTEST_CHECK(fireClick(ui, "wallpaper.interval.dropdown.field"));
        DOCTEST_CHECK_FALSE(state.intervalOpen);
        DOCTEST_CHECK(contains(
            elementText(ui, "wallpaper.card.interval.hint"), "间隔不可用"));
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.mode.0.text"),
                         std::string("单循环"));
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.mode.1.text"),
                         std::string("列表循环"));
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.mode.2.text"),
                         std::string("随机"));
    }
    {
        int requestedSeconds = 0;
        wp::UiActions actions;
        actions.setInterval = [&requestedSeconds](int seconds) {
            requestedSeconds = seconds;
        };
        wp::UiState state;
        eui::Ui ui;
        const wp::WallpaperSnapshot snapshot = makeSnapshot(
            wp::WallpaperKind::Video, wp::Availability::Playing,
            wp::PlayMode::LoopList);
        composeFrame(ui, kPage1600x1000, snapshot, actions, state);
        DOCTEST_CHECK(ui.find("wallpaper.interval.dropdown.disabled") == nullptr);
        DOCTEST_CHECK(contains(
            elementText(ui, "wallpaper.card.interval.hint"), "换片"));
        DOCTEST_CHECK_EQ(
            elementText(ui, "wallpaper.interval.dropdown.item.label.0"),
            std::string("5 分钟"));
        DOCTEST_CHECK_EQ(
            elementText(ui, "wallpaper.interval.dropdown.item.label.5"),
            std::string("2 小时"));
        // 真实开合流（审计 F3 缺口②）：field 点击 → onOpenChange → 下一帧 open
        //（弹层升 900 档）→ item 点击 → onChange + 关弹层。直点 item 绕过 open
        // 门的旧形态只是接线证明，不证明状态机。
        const auto* popupClosed =
            ui.find("wallpaper.interval.dropdown.popup");
        DOCTEST_REQUIRE(popupClosed != nullptr);
        DOCTEST_CHECK_EQ(popupClosed->zIndex, 0);  // 收起态弹层归 0
        DOCTEST_CHECK(fireClick(ui, "wallpaper.interval.dropdown.field"));
        DOCTEST_CHECK(state.intervalOpen);
        eui::Ui openUi;
        composeFrame(openUi, kPage1600x1000, snapshot, actions, state);
        DOCTEST_REQUIRE_FIND(popupOpen, openUi.find("wallpaper.interval.dropdown.popup"));
        DOCTEST_CHECK_EQ(popupOpen->zIndex, 900);  // 展开态弹层升 900
        DOCTEST_CHECK(fireClick(openUi, "wallpaper.interval.dropdown.item.3"));
        DOCTEST_CHECK_EQ(requestedSeconds, 1800);
        DOCTEST_CHECK_FALSE(state.intervalOpen);  // item 点击即收弹层
    }
    {
        wp::UiState state;
        eui::Ui ui;
        const wp::WallpaperSnapshot snapshot = makeSnapshot(
            wp::WallpaperKind::Image, wp::Availability::Playing,
            wp::PlayMode::LoopSingle);
        composeFrame(ui, kPage1600x1000, snapshot, {}, state);
        DOCTEST_CHECK(ui.find("wallpaper.interval.dropdown.disabled") != nullptr);
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.mode.0.text"),
                         std::string("单张不变"));
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.mode.1.text"),
                         std::string("顺序轮播"));
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.mode.2.text"),
                         std::string("随机轮播"));
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.card.mode.title"),
                         std::string("轮播方式"));
    }
    return true;
})

// 防：图片模式仍显示速度/音频、片库图片仍显示格式卡、分辨率/适配档位没接线。
REGISTER_TEST(wallpaper_ui_image_and_library_cards,
              "wallpaper_ui: 图片模式隐藏速度+音频；片库图片显示分辨率/适配卡并接线，视频显示格式卡", {
    int requestedPixels = 0;
    wp::ImageFit requestedFit = wp::ImageFit::Fill;
    wp::PlayMode requestedMode = wp::PlayMode::LoopSingle;
    wp::UiActions actions;
    actions.setImageMinPixels = [&requestedPixels](int pixels) {
        requestedPixels = pixels;
    };
    actions.setImageFit = [&requestedFit](wp::ImageFit fit) {
        requestedFit = fit;
    };
    actions.setMode = [&requestedMode](wp::PlayMode mode) {
        requestedMode = mode;
    };

    wp::UiState state;
    eui::Ui playUi;
    const wp::WallpaperSnapshot image = makeSnapshot(
        wp::WallpaperKind::Image, wp::Availability::Playing,
        wp::PlayMode::LoopSingle);
    composeFrame(playUi, kPage1600x1000, image, actions, state);
    DOCTEST_CHECK(playUi.find("wallpaper.card.speed") == nullptr);
    DOCTEST_CHECK(playUi.find("wallpaper.card.audio") == nullptr);
    DOCTEST_CHECK(playUi.find("wallpaper.card.mode") != nullptr);
    DOCTEST_CHECK(playUi.find("wallpaper.card.holds") != nullptr);
    DOCTEST_CHECK(fireClick(playUi, "wallpaper.mode.2"));
    DOCTEST_CHECK(requestedMode == wp::PlayMode::Shuffle);

    state.tab = 1;
    eui::Ui libraryUi;
    composeFrame(libraryUi, kPage1600x1000, image, actions, state);
    DOCTEST_CHECK(libraryUi.find("wallpaper.card.formats") == nullptr);
    DOCTEST_CHECK(libraryUi.find("wallpaper.card.resolution") != nullptr);
    DOCTEST_CHECK(libraryUi.find("wallpaper.card.fit") != nullptr);
    // 档位过滤已落地：参与 / 低于两格真数据（makeSnapshot: passing=18 / filtered=6）。
    DOCTEST_CHECK(libraryUi.find("wallpaper.folder.stat.passing") != nullptr);
    DOCTEST_CHECK(libraryUi.find("wallpaper.folder.stat.filtered") != nullptr);
    DOCTEST_CHECK(libraryUi.find("wallpaper.folder.stat.total") == nullptr);
    DOCTEST_CHECK(libraryUi.find("wallpaper.folder.stat.videos") == nullptr);
    DOCTEST_CHECK_EQ(elementText(libraryUi, "wallpaper.folder.stat.passing"),
                     std::string("18"));
    DOCTEST_CHECK_EQ(elementText(libraryUi, "wallpaper.folder.stat.passing.label"),
                     std::string("参与轮播"));
    DOCTEST_CHECK_EQ(elementText(libraryUi, "wallpaper.folder.stat.filtered"),
                     std::string("6"));
    DOCTEST_CHECK_EQ(elementText(libraryUi, "wallpaper.folder.stat.filtered.label"),
                     std::string("低于档位"));
    DOCTEST_CHECK(fireClick(libraryUi, "wallpaper.resolution.2"));
    DOCTEST_CHECK_EQ(requestedPixels, 8294400);
    DOCTEST_CHECK(fireClick(libraryUi, "wallpaper.fit.1"));
    DOCTEST_CHECK(requestedFit == wp::ImageFit::Fit);

    wp::WallpaperSnapshot fitted = image;
    fitted.imageFit = wp::ImageFit::Fit;
    eui::Ui fittedUi;
    composeFrame(fittedUi, kPage1600x1000, fitted, {}, state);
    DOCTEST_CHECK(contains(elementText(fittedUi, "wallpaper.card.fit.hint"),
                           "黑边"));

    // 视频片库：格式卡，无分辨率/适配。
    wp::UiState videoState;
    videoState.tab = 1;
    eui::Ui videoLibrary;
    const wp::WallpaperSnapshot video = makeSnapshot(
        wp::WallpaperKind::Video, wp::Availability::Playing,
        wp::PlayMode::LoopList);
    composeFrame(videoLibrary, kPage1600x1000, video, {}, videoState);
    DOCTEST_CHECK(videoLibrary.find("wallpaper.card.formats") != nullptr);
    DOCTEST_CHECK(videoLibrary.find("wallpaper.card.resolution") == nullptr);
    DOCTEST_CHECK(videoLibrary.find("wallpaper.card.fit") == nullptr);
    DOCTEST_CHECK_EQ(elementText(videoLibrary, "wallpaper.formats.chip.0.text"),
                     std::string(".mp4"));
    DOCTEST_CHECK_EQ(elementText(videoLibrary, "wallpaper.formats.chip.2.text"),
                     std::string(".m4v"));
    return true;
})

// 防：片库统计单位错（画「12」而非「12 个视频」）、扫描中仍显示统计/按钮可点、
// 目录缺失不提示、未配置路径画成 mono 路径。
REGISTER_TEST(wallpaper_ui_library_folder_states,
              "wallpaper_ui: 片库文件夹卡（统计/扫描禁用/目录缺失后缀/未配置占位/选择与重扫接线）", {
    int selectCalls = 0;
    int rescanCalls = 0;
    wp::UiActions actions;
    actions.selectFolder = [&selectCalls] { ++selectCalls; };
    actions.rescan = [&rescanCalls] { ++rescanCalls; };

    {
        wp::UiState state;
        state.tab = 1;
        wp::UiActions unconfiguredActions = actions;
        wp::WallpaperSnapshot snapshot = makeSnapshot(
            wp::WallpaperKind::Video, wp::Availability::FolderUnconfigured,
            wp::PlayMode::LoopSingle);
        snapshot.folderPath.clear();
        eui::Ui ui;
        composeFrame(ui, kPage1600x1000, snapshot, unconfiguredActions, state);
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.folder.path"),
                         std::string("还没有设置壁纸文件夹"));
        DOCTEST_CHECK(ui.find("wallpaper.folder.stat.videos") == nullptr);
        DOCTEST_CHECK(ui.find("wallpaper.folder.scanning") == nullptr);
        // bug#638②/③：未配置时重扫/导入是死按钮 —— 回调不接 + 遮罩存在。
        DOCTEST_CHECK(ui.find("wallpaper.folder.rescan.disabled") != nullptr);
        DOCTEST_REQUIRE_FIND(rescanBg, ui.find("wallpaper.folder.rescan.bg"));
        DOCTEST_CHECK_FALSE(static_cast<bool>(rescanBg->onClick));
        if (unconfiguredActions.importVideos) {
            DOCTEST_CHECK(ui.find("wallpaper.folder.import.disabled") != nullptr);
        }
    }

    {
        wp::UiState state;
        state.tab = 1;
        wp::UiActions liveActions = actions;
        const wp::WallpaperSnapshot snapshot = makeSnapshot(
            wp::WallpaperKind::Video, wp::Availability::Playing,
            wp::PlayMode::LoopList);
        eui::Ui ui;
        composeFrame(ui, kPage1600x1000, snapshot, liveActions, state);
        DOCTEST_CHECK(contains(elementText(ui, "wallpaper.folder.path"),
                               "D:\\Wallpapers"));
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.folder.stat.videos"),
                         std::string("12 个视频"));
        DOCTEST_CHECK(ui.find("wallpaper.folder.scanning") == nullptr);
        DOCTEST_CHECK(ui.find("wallpaper.folder.select.disabled") == nullptr);
        // bug#637：未撞上限时标注行不得出现（否则每轮都谎称截断）。
        DOCTEST_CHECK(ui.find("wallpaper.folder.stat.capnote") == nullptr);
        DOCTEST_CHECK(fireClick(ui, "wallpaper.folder.select.bg"));
        DOCTEST_CHECK(fireClick(ui, "wallpaper.folder.rescan.bg"));
        DOCTEST_CHECK_EQ(selectCalls, 1);
        DOCTEST_CHECK_EQ(rescanCalls, 1);
    }
    {
        wp::UiState state;
        state.tab = 1;
        wp::WallpaperSnapshot snapshot = makeSnapshot(
            wp::WallpaperKind::Video, wp::Availability::Playing,
            wp::PlayMode::LoopList);
        snapshot.scanning = true;
        eui::Ui ui;
        composeFrame(ui, kPage1600x1000, snapshot, actions, state);
        DOCTEST_CHECK(ui.find("wallpaper.folder.scanning") != nullptr);
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.folder.scanning.text"),
                         std::string("正在扫描…"));
        DOCTEST_CHECK(ui.find("wallpaper.folder.stat.videos") == nullptr);
        DOCTEST_CHECK(ui.find("wallpaper.folder.select.disabled") != nullptr);
        DOCTEST_CHECK(ui.find("wallpaper.folder.rescan.disabled") != nullptr);
        // bug#638④：扫描中导入钮同样遮罩（原实现只摘 onClick，外观与相邻钮矛盾）。
        wp::UiActions importActions = actions;
        importActions.importVideos = [] {};
        eui::Ui importUi;
        composeFrame(importUi, kPage1600x1000, snapshot, importActions, state);
        DOCTEST_CHECK(importUi.find("wallpaper.folder.import.disabled") != nullptr);
        DOCTEST_REQUIRE_FIND(selectBg, ui.find("wallpaper.folder.select.bg"));
        DOCTEST_CHECK_FALSE(static_cast<bool>(selectBg->onClick));
    }
    {
        wp::UiState state;
        state.tab = 1;
        const wp::WallpaperSnapshot snapshot = makeSnapshot(
            wp::WallpaperKind::Video, wp::Availability::FolderMissing,
            wp::PlayMode::LoopSingle);
        eui::Ui ui;
        composeFrame(ui, kPage1600x1000, snapshot, {}, state);
        DOCTEST_CHECK(contains(elementText(ui, "wallpaper.folder.path"),
                               "· 目录不见了"));
        DOCTEST_CHECK(ui.find("wallpaper.folder.stat.videos") == nullptr);
    }
    return true;
})

// 防（bug#637/#638②③④/#639①③④）：
//   - 片库撞扫描上限 → 统计行旁如实标注「仅统计前 N 项」，未撞不建；
//   - 未配置 / 扫描中 → 「重新扫描」「从花見导入」视觉+点击双断（遮罩 + 无回调）；
//   - 页头与侧栏同源、两处「选择文件夹…」动词一致。
REGISTER_TEST(wallpaper_ui_batch3_consistency,
              "wallpaper_ui: bug#636/637/638/639 合批（扫描口径/上限标注/失效钮/文案同源）", {
    const Tokens& t = ::core::theme::current();
    // #637：hitEntryCap 落快照后统计行必须带标注，未撞上限时不得出现。
    {
        wp::UiState state;
        state.tab = 1;
        wp::WallpaperSnapshot snapshot = makeSnapshot(
            wp::WallpaperKind::Video, wp::Availability::Playing,
            wp::PlayMode::LoopList);
        eui::Ui ui;
        composeFrame(ui, kPage1600x1000, snapshot, {}, state);
        DOCTEST_CHECK(ui.find("wallpaper.folder.stat.capnote") == nullptr);
        snapshot.hitEntryCap = true;
        eui::Ui cappedUi;
        composeFrame(cappedUi, kPage1600x1000, snapshot, {}, state);
        DOCTEST_REQUIRE(cappedUi.find("wallpaper.folder.stat.capnote") != nullptr);
        DOCTEST_CHECK(contains(elementText(cappedUi, "wallpaper.folder.stat.capnote"),
                               "已达扫描上限"));
        const auto* note = cappedUi.find("wallpaper.folder.stat.capnote");
        DOCTEST_REQUIRE(note != nullptr);
        DOCTEST_CHECK(sameColor(note->textColor, t.colors.warningText));
    }
    // #638③④：未配置时导入钮禁用遮罩存在且无回调；扫描中同禁。
    {
        int importCalls = 0;
        wp::UiActions actions;
        actions.importVideos = [&importCalls] { ++importCalls; };
        wp::WallpaperSnapshot snapshot = makeSnapshot(
            wp::WallpaperKind::Video, wp::Availability::FolderUnconfigured,
            wp::PlayMode::LoopSingle);
        snapshot.folderPath.clear();
        wp::UiState unconfiguredState;
        unconfiguredState.tab = 1;
        eui::Ui unconfiguredUi;
        composeFrame(unconfiguredUi, kPage1600x1000, snapshot, actions,
                     unconfiguredState);
        DOCTEST_CHECK(unconfiguredUi.find("wallpaper.folder.import.disabled") !=
                      nullptr);
        DOCTEST_REQUIRE_FIND_MUT(importBg,
                                 unconfiguredUi.find("wallpaper.folder.import.bg"));
        DOCTEST_CHECK_FALSE(static_cast<bool>(importBg->onClick));

        snapshot.scanning = true;
        wp::UiState scanningState;
        scanningState.tab = 1;
        eui::Ui scanningUi;
        composeFrame(scanningUi, kPage1600x1000, snapshot, actions, scanningState);
        DOCTEST_CHECK(scanningUi.find("wallpaper.folder.import.disabled") != nullptr);
        DOCTEST_REQUIRE_FIND_MUT(scanningImportBg,
                                 scanningUi.find("wallpaper.folder.import.bg"));
        DOCTEST_CHECK_FALSE(static_cast<bool>(scanningImportBg->onClick));
        DOCTEST_CHECK_EQ(importCalls, 0);
    }
    // #639③/④：页头「动态壁纸」与侧栏注册表同源；两处文件夹入口同动词。
    {
        wp::UiState state;
        eui::Ui ui;
        const wp::WallpaperSnapshot snapshot = makeSnapshot(
            wp::WallpaperKind::Video, wp::Availability::FolderUnconfigured,
            wp::PlayMode::LoopSingle);
        composeFrame(ui, kPage1600x1000, snapshot, {}, state);
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.title"), std::string("动态壁纸"));
        DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.empty.primary.text"),
                         std::string("选择文件夹…"));
        state.tab = 1;
        eui::Ui libraryUi;
        composeFrame(libraryUi, kPage1600x1000, snapshot, {}, state);
        DOCTEST_CHECK_EQ(elementText(libraryUi, "wallpaper.folder.select.text"),
                         std::string("选择文件夹…"));
    }
    return true;
})

// 防（bug#636/#638⑤）：扫描进行中（availability 未定）播放页不得谎称「还没有设置…」，
// 必须显式「正在扫描文件夹…」；扫描结束后回常规空态。跨页反馈链一致。
REGISTER_TEST(wallpaper_ui_empty_scanning_state,
              "wallpaper_ui: 扫描中播放页显式扫描口径（不谎称未配置/结束后回空态）", {
    // scanning=true + availability 仍 FolderUnconfigured：这是选完目录到扫描落定之间的真实帧。
    wp::WallpaperSnapshot snapshot = makeSnapshot(
        wp::WallpaperKind::Video, wp::Availability::FolderUnconfigured,
        wp::PlayMode::LoopSingle);
    snapshot.scanning = true;
    wp::UiState state;
    eui::Ui ui;
    composeFrame(ui, kPage1600x1000, snapshot, {}, state);
    DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.card.empty.title"),
                     std::string("正在扫描文件夹…"));
    DOCTEST_CHECK_FALSE(contains(elementText(ui, "wallpaper.empty.body"), "选一个文件夹"));

    // 扫描结束：availability 落定，回常规空态文案。
    snapshot.scanning = false;
    eui::Ui settledUi;
    composeFrame(settledUi, kPage1600x1000, snapshot, {}, state);
    DOCTEST_CHECK_EQ(elementText(settledUi, "wallpaper.card.empty.title"),
                     std::string("还没有设置壁纸文件夹"));
    return true;
})

// 防（bug200 症状①）：花見无权限 = 双原因文案 + 「打开系统设置」按钮（点击才开，
// 本层只经 UiActions 出口，不碰平台）；关闭一次驻留，新一轮导入重新武装。
REGISTER_TEST(wallpaper_ui_import_no_access_dialog,
              "wallpaper_ui: 花見无权限弹窗（双原因文案/打开系统设置按钮/关闭驻留）", {
    int openSettingsCalls = 0;
    wp::UiActions actions;
    actions.openPrivacySettings = [&openSettingsCalls] { ++openSettingsCalls; };
    wp::UiState state;
    state.tab = 1;
    wp::WallpaperSnapshot snapshot =
        makeSnapshot(wp::WallpaperKind::Video, wp::Availability::Playing);
    snapshot.importNoAccess = true;
    snapshot.importSummary = "花見目录存在但无法读取（未授予完全磁盘访问权限）";
    eui::Ui ui;
    composeFrame(ui, kPage1600x1000, snapshot, actions, state);
    DOCTEST_CHECK(ui.find("wallpaper.dialog.import.noaccess") != nullptr);
    const std::string body =
        elementText(ui, "wallpaper.dialog.import.noaccess.body");
    // 双原因都在（禁把无权限与未安装合并回一个原因——正是要修的点）。
    DOCTEST_CHECK_MESSAGE(contains(body, "未安装完整"), body);
    DOCTEST_CHECK_MESSAGE(contains(body, "完全磁盘访问"), body);
    // 打开系统设置 = 经 UiActions 出口（平台缝注入）。
    DOCTEST_REQUIRE_FIND_MUT(confirmEl, ui.find("wallpaper.dialog.import.noaccess.confirm.bg"));
    DOCTEST_REQUIRE(static_cast<bool>(confirmEl->onClick));
    confirmEl->onClick();
    DOCTEST_CHECK_EQ(openSettingsCalls, 1);
    // 关闭一次 → 驻留；同快照再组合不重置（不会每帧重弹）。
    DOCTEST_CHECK(fireClick(ui, "wallpaper.dialog.import.noaccess.cancel.bg"));
    DOCTEST_CHECK(state.importNoAccessDismissed);
    eui::Ui ui2;
    composeFrame(ui2, kPage1600x1000, snapshot, actions, state);
    DOCTEST_CHECK(state.importNoAccessDismissed);
    // 无权限解除（新一轮导入）→ 弹窗重新武装。
    snapshot.importNoAccess = false;
    eui::Ui ui3;
    composeFrame(ui3, kPage1600x1000, snapshot, actions, state);
    DOCTEST_CHECK_FALSE(state.importNoAccessDismissed);
    return true;
})

// 防（bug275）：弹窗 confirm 回调禁止引用捕获 compose 帧局部 UiActions——真机栈
//（2026-11-17 两份 .ips）：点「打开系统设置」→ Runtime::updateInteraction →
// drawImportNoAccessDialog::$_1::operator() → SIGSEGV。wallpaper_module.cpp 每帧
// 栈上构造 UiActions，帧返回即销毁；回调在下一次点击帧才被调用，[&actions] 即
// use-after-free。手法：UiActions 作用域内 compose 后拷出 confirm 回调，销毁
// UiActions、栈冲刷后触发——值捕获版计数照常 +1；引用捕获版读已死栈帧（CI ASan
// 档必红；裸构建靠冲刷大概率红）。
REGISTER_TEST(wallpaper_ui_no_access_confirm_outlives_actions,
              "wallpaper_ui: 无权限弹窗回调不引用已销毁 UiActions（bug275 生命周期）", {
    int openSettingsCalls = 0;
    wp::UiState state;
    state.tab = 1;
    wp::WallpaperSnapshot snapshot =
        makeSnapshot(wp::WallpaperKind::Video, wp::Availability::Playing);
    snapshot.importNoAccess = true;
    snapshot.importSummary = "花見目录存在但无法读取（未授予完全磁盘访问权限）";
    std::function<void()> savedConfirm;
    {
        wp::UiActions actions;
        actions.openPrivacySettings = [&openSettingsCalls] { ++openSettingsCalls; };
        eui::Ui ui;
        composeFrame(ui, kPage1600x1000, snapshot, actions, state);
        DOCTEST_REQUIRE_FIND_MUT(confirmEl, ui.find("wallpaper.dialog.import.noaccess.confirm.bg"));
        DOCTEST_REQUIRE(static_cast<bool>(confirmEl->onClick));
        savedConfirm = confirmEl->onClick;
    }
    // 冲刷已死 UiActions 所在栈区，让悬垂引用（若回归）指向被覆写的内存。
    volatile char scrub[8192];
    for (volatile char& b : scrub) b = static_cast<char>(0xAA);
    (void)scrub;
    if (savedConfirm) savedConfirm();
    DOCTEST_CHECK_EQ(openSettingsCalls, 1);
    return true;
})

// 防：壁纸页回潮出维护/转码/队列入口（需求 §7.4 明确没有）。删除入口是 bug#635 新增的
// need356 既有服务链落点（状态卡次级钮 + 确认窗），按 id 前缀显式豁免。
REGISTER_TEST(wallpaper_ui_no_maintenance_entry,
              "wallpaper_ui: 不出现维护/转码/队列入口（保留文件夹路径 + 选择/重扫）", {
    wp::UiState state;
    eui::Ui ui;
    const wp::WallpaperSnapshot snapshot = makeSnapshot(
        wp::WallpaperKind::Video, wp::Availability::Playing,
        wp::PlayMode::LoopList);
    composeFrame(ui, kPage1600x1000, snapshot, {}, state);
    state.tab = 1;
    eui::Ui libraryUi;
    composeFrame(libraryUi, kPage1600x1000, snapshot, {}, state);
    for (eui::Ui* target : {&ui, &libraryUi}) {
        // 断言宏展开含 return false，只允许出现在返回 bool 的用例体（doctest.h
        // 头注第 3 条）；void 遍历回调里违规先收集，出循环后由用例体统一断言。
        std::vector<std::string> violations;
        walkTree(*target, [&](const core::dsl::Element& element) {
            const std::string id = scopedId(element);
            const std::string lower = [&] {
                std::string out = id;
                std::transform(out.begin(), out.end(), out.begin(),
                               [](unsigned char c) {
                                   return static_cast<char>(std::tolower(c));
                               });
                return out;
            }();
            // bug#635：删除入口已交付（need356 服务链接线），豁免其 id / 文案。
            const bool deleteEntry = id.rfind("wallpaper.status.delete", 0) == 0 ||
                                     id.rfind("wallpaper.dialog.delete.confirm", 0) == 0;
            if (!deleteEntry &&
                (contains(lower, "delete") || contains(lower, "remove") ||
                 contains(lower, "maintain") || contains(lower, "queue") ||
                 contains(lower, "transcode"))) {
                violations.push_back("出现禁用入口 id: " + element.id);
            }
            if (!deleteEntry && (contains(element.text, "删除") ||
                contains(element.text, "维护") ||
                contains(element.text, "队列"))) {
                violations.push_back("出现禁用入口文案: " + element.text);
            }
            // 不显示文件名：所有文本里不应出现媒体扩展名（格式卡里的
            // ".mp4 / .mov / .m4v" 是格式说明而非文件名，单独放行 id 前缀）。
            if (id.rfind("wallpaper.formats.", 0) != 0 &&
                id.rfind("wallpaper.card.formats.", 0) != 0 &&
                id != "wallpaper.folder.hint" &&
                id != "wallpaper.card.formats.hint" &&
                id != "wallpaper.empty.support" &&
                id != "wallpaper.empty.body") {
                if (contains(element.text, ".mp4") ||
                    contains(element.text, ".mov") ||
                    contains(element.text, ".m4v")) {
                    violations.push_back("疑似显示文件名: " + element.text);
                }
            }
        });
        std::string joined;
        for (const auto& violation : violations) {
            if (!joined.empty()) joined += "; ";
            joined += violation;
        }
        DOCTEST_CHECK_MESSAGE(violations.empty(), joined);
    }
    return true;
})

// 防（F1 反转守卫）：像素档过滤已落地（image_library 注入尺寸探针、passing/
// filtered 真数据），UI 必须展示真实计数并如实宣称档位生效；旧「后续版本生效」
// 口径回潮、或复活已删除的 stat.total 格，本用例即红。
REGISTER_TEST(wallpaper_ui_filter_live,
              "wallpaper_ui: 片库图片档位过滤已落地（参与/低于两格真数据 + 档位文案如实宣称）", {
    wp::UiState state;
    state.tab = 1;
    const wp::WallpaperSnapshot snapshot = makeSnapshot(
        wp::WallpaperKind::Image, wp::Availability::Playing,
        wp::PlayMode::LoopList);
    eui::Ui ui;
    composeFrame(ui, kPage1600x1000, snapshot, {}, state);

    // 统计两格真数据断言：参与=18（accent）、低于档位=6；total 格已删。
    DOCTEST_CHECK(ui.find("wallpaper.folder.stat.passing") != nullptr);
    DOCTEST_CHECK(ui.find("wallpaper.folder.stat.filtered") != nullptr);
    DOCTEST_CHECK(ui.find("wallpaper.folder.stat.total") == nullptr);
    DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.folder.stat.passing"),
                     std::string("18"));
    DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.folder.stat.filtered"),
                     std::string("6"));

    // 全树文案哨兵：旧口径「后续版本」= 未落地的虚假宣称，禁止回潮。
    std::vector<std::string> violations;
    walkTree(ui, [&](const core::dsl::Element& element) {
        if (!element.text.empty() && contains(element.text, "后续版本")) {
            violations.push_back(element.text);
        }
    });
    std::string joined;
    for (const auto& violation : violations) {
        if (!joined.empty()) joined += "; ";
        joined += violation;
    }
    DOCTEST_CHECK_MESSAGE(violations.empty(),
                          "过滤已落地后仍出现「后续版本」旧口径: " + joined);

    // 档位文案如实宣称：低于档位不参与轮播（与 presentation::emptyStateCopy 同口径）。
    const std::string resolutionHintText =
        elementText(ui, "wallpaper.card.resolution.hint");
    DOCTEST_CHECK(contains(resolutionHintText, "不参与轮播"));
    DOCTEST_CHECK(contains(elementText(ui, "wallpaper.folder.hint"),
                           "低于分辨率档位"));
    return true;
})

// 防：让路折叠组的实时状态呈现——激活条件 chip 亮显（background 底）、未激活
// 压暗（surface 底）、折叠摘要优先显示「让路中」；数据源只有快照 systemHolds
//（watcher 喂入），UI 不得自己猜状态。
REGISTER_TEST(wallpaper_ui_holds_active_state,
              "wallpaper_ui: 让路激活条件亮显 + 摘要让路中 + 电池摘要随开关", {
    const auto& t = ::core::theme::current();
    wp::UiState state;
    state.holdsExpanded = true;

    // 无激活原因：四 chip 全压暗，摘要 = 电池开关文案。
    const wp::WallpaperSnapshot idle = makeSnapshot(
        wp::WallpaperKind::Video, wp::Availability::Playing,
        wp::PlayMode::LoopList);
    eui::Ui idleUi;
    composeFrame(idleUi, kPage1600x1000, idle, {}, state);
    DOCTEST_CHECK_EQ(elementText(idleUi, "wallpaper.holds.summary"),
                     std::string("电池供电时继续"));
    for (int i = 0; i < 4; ++i) {
        const auto* bg = idleUi.find("wallpaper.holds.reason." +
                                     std::to_string(i) + ".bg");
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_CHECK_MESSAGE(sameColor(bg->color, t.colors.surface),
                              "未激活 chip " + std::to_string(i) + " 应压暗");
    }

    // 全屏激活：chip.0 亮显（background 底），其余压暗；摘要 = 让路中。
    const wp::HoldReasonSet held =
        wp::holdReasonBit(wp::HoldReason::Fullscreen) |
        wp::holdReasonBit(wp::HoldReason::ScreenLocked);
    const wp::WallpaperSnapshot active = makeSnapshot(
        wp::WallpaperKind::Video, wp::Availability::Playing,
        wp::PlayMode::LoopList, /*manualPaused=*/false, held);
    eui::Ui activeUi;
    composeFrame(activeUi, kPage1600x1000, active, {}, state);
    DOCTEST_CHECK_EQ(elementText(activeUi, "wallpaper.holds.summary"),
                     std::string("让路中"));
    DOCTEST_REQUIRE_FIND(fullscreenBg, activeUi.find("wallpaper.holds.reason.0.bg"));
    DOCTEST_CHECK(sameColor(fullscreenBg->color, t.colors.background));
    DOCTEST_REQUIRE_FIND(sleepBg, activeUi.find("wallpaper.holds.reason.2.bg"));
    DOCTEST_CHECK(sameColor(sleepBg->color, t.colors.surface));

    // 电池开关翻起：无让路时摘要 = 电池供电时暂停。
    wp::WallpaperSnapshot batteryOn = idle;
    batteryOn.pauseOnBattery = true;
    eui::Ui batteryUi;
    composeFrame(batteryUi, kPage1600x1000, batteryOn, {}, state);
    DOCTEST_CHECK_EQ(elementText(batteryUi, "wallpaper.holds.summary"),
                     std::string("电池供电时暂停"));

    // QA-2 D2：未播放/未配置下不得常显「让路中」——watcher 在空态喂入的 holds
    // 非零，摘要必须回落实态词（仅「播放中且命中让路规则」才显「让路中」）。
    wp::WallpaperSnapshot unconfigured = idle;
    unconfigured.availability = wp::Availability::FolderUnconfigured;
    unconfigured.systemHolds = held;
    eui::Ui unconfiguredUi;
    composeFrame(unconfiguredUi, kPage1600x1000, unconfigured, {}, state);
    DOCTEST_CHECK_EQ(elementText(unconfiguredUi, "wallpaper.holds.summary"),
                     std::string("未配置"));

    wp::WallpaperSnapshot notPlaying = idle;
    notPlaying.availability = wp::Availability::NoPlayableVideos;
    notPlaying.systemHolds = held;
    eui::Ui notPlayingUi;
    composeFrame(notPlayingUi, kPage1600x1000, notPlaying, {}, state);
    DOCTEST_CHECK_EQ(elementText(notPlayingUi, "wallpaper.holds.summary"),
                     std::string("未播放"));
    // need310②：非播放态 chip 一律压暗——watcher 喂入的 holds 不代表正在让路，
    // 与摘要「未播放 / 文件夹不可用」并存时不得出现亮显 chip 造成矛盾读感。
    for (int i = 0; i < 4; ++i) {
        const auto* bg = notPlayingUi.find("wallpaper.holds.reason." +
                                           std::to_string(i) + ".bg");
        DOCTEST_REQUIRE(bg != nullptr);
        DOCTEST_CHECK_MESSAGE(sameColor(bg->color, t.colors.surface),
                              "非播放态 chip " + std::to_string(i) +
                                  " 应压暗（不看 systemHolds）");
    }
    // need310②：目录缺失折叠摘要用专词「文件夹不可用」（对齐空态卡口径），
    // 不再并进泛词「未播放」。
    wp::WallpaperSnapshot missing = idle;
    missing.availability = wp::Availability::FolderMissing;
    missing.systemHolds = held;
    eui::Ui missingUi;
    composeFrame(missingUi, kPage1600x1000, missing, {}, state);
    DOCTEST_CHECK_EQ(elementText(missingUi, "wallpaper.holds.summary"),
                     std::string("文件夹不可用"));
    return true;
})

// 防（审计 F6）："首屏无滚动条"只承诺默认字号档。130% 档卡片高随 roundFs 放大
//（内容 ≈521 > 456）必出滚动条——把真实行为钉成显式口径：改成"全档无滚动"的
// 优化或卡片高度公式改动都会在此红（数值断言钉 roundFs 换算）。
REGISTER_TEST(wallpaper_ui_fontscale_130_scroll,
              "wallpaper_ui: 130% 字号档 1000×640 首屏显式允许滚动（卡片高 135/192/73 同步缩放）", {
    ::core::theme::setFontScale(1.3f);
    wp::UiState state;
    const wp::WallpaperSnapshot snapshot = makeSnapshot(
        wp::WallpaperKind::Video, wp::Availability::Playing,
        wp::PlayMode::LoopList);
    eui::Ui ui;
    composeFrame(ui, kPage1000x640, snapshot, {}, state);
    DOCTEST_REQUIRE(ui.find("wallpaper.scroll") != nullptr);
    DOCTEST_CHECK_MESSAGE(ui.find("wallpaper.scroll.scroll") != nullptr,
                          "130% 档首屏应出现滚动条（显式口径：仅默认档承诺无滚动）");
    DOCTEST_REQUIRE_FIND(status, ui.find("wallpaper.card.status"));
    DOCTEST_CHECK_EQ(status->frame.height, 135.0f);  // round(104 × 1.3)
    DOCTEST_REQUIRE_FIND(modeCard, ui.find("wallpaper.card.mode"));
    DOCTEST_CHECK_EQ(modeCard->frame.height, 192.0f);  // round(148 × 1.3)
    DOCTEST_REQUIRE_FIND(effects, ui.find("wallpaper.card.speed"));
    DOCTEST_CHECK_EQ(effects->frame.height, 73.0f);  // round(56 × 1.3)
    ::core::theme::setFontScale(1.0f);  // 恢复默认档：不污染同进程后续用例
    return true;
})

// 防（need:311 F1/F6）：缓存开关行——效果组展开时出现且绑定快照布尔；点击回调带
// 新值；图片来源不出现该行（图片不缓存）；默认关。删掉 UI 行或接线断掉本用例即红。
REGISTER_TEST(wallpaper_ui_video_mem_cache_row,
              "wallpaper_ui: 视频缓存到内存行（展开态出现/开关绑快照/点击回调/图片来源无）", {
    wp::UiState state;
    state.effectsExpanded = true;
    bool lastToggle = true;
    wp::UiActions actions;
    actions.setVideoMemCache = [&lastToggle](bool on) { lastToggle = on; };

    const wp::WallpaperSnapshot snapshot = makeSnapshot(
        wp::WallpaperKind::Video, wp::Availability::Playing,
        wp::PlayMode::LoopList);
    DOCTEST_CHECK_FALSE(snapshot.videoMemCache);  // 默认关（D1）

    eui::Ui ui;
    composeFrame(ui, kPage1600x1000, snapshot, actions, state);
    DOCTEST_REQUIRE(ui.find("wallpaper.card.cache") != nullptr);
    DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.cache.title"),
                     std::string("视频缓存到内存"));
    DOCTEST_REQUIRE(ui.find("wallpaper.cache.track") != nullptr);
    // 关态滑块贴左：thumb.x 相对轨道 = padding。
    DOCTEST_REQUIRE(ui.find("wallpaper.cache.thumb") != nullptr);
    const auto* trackOff = ui.find("wallpaper.cache.track");
    const auto* thumbOff = ui.find("wallpaper.cache.thumb");
    DOCTEST_CHECK_EQ(thumbOff->frame.x - trackOff->frame.x, 2.0f);
    DOCTEST_CHECK_EQ(ui.find("wallpaper.cache.disabled"), nullptr);

    // 点击轨道 → 回调拿到 true。
    DOCTEST_CHECK(fireClick(ui, "wallpaper.cache.track"));
    DOCTEST_CHECK(lastToggle);

    // 快照开态：轨道变绿、滑块贴右。
    wp::WallpaperSnapshot onSnapshot = snapshot;
    onSnapshot.videoMemCache = true;
    eui::Ui onUi;
    composeFrame(onUi, kPage1600x1000, onSnapshot, actions, state);
    DOCTEST_REQUIRE(onUi.find("wallpaper.cache.thumb") != nullptr);
    const auto* trackOn = onUi.find("wallpaper.cache.track");
    const auto* thumbOn = onUi.find("wallpaper.cache.thumb");
    DOCTEST_CHECK(thumbOn->frame.x > thumbOff->frame.x);
    DOCTEST_CHECK(sameColor(trackOn->color, ::core::theme::current().colors.primary));

    // 图片来源：整行不存在（即便组展开）。
    const wp::WallpaperSnapshot image = makeSnapshot(
        wp::WallpaperKind::Image, wp::Availability::Playing,
        wp::PlayMode::LoopList);
    wp::UiState imageState;
    imageState.effectsExpanded = true;
    eui::Ui imageUi;
    composeFrame(imageUi, kPage1600x1000, image, actions, imageState);
    DOCTEST_CHECK(imageUi.find("wallpaper.card.cache") == nullptr);
    DOCTEST_CHECK(imageUi.find("wallpaper.cache.track") == nullptr);
    return true;
})

// 防（debt#276）：FDA 授权失效引导弹窗——命中快照才建；双动作（打开系统设置/知道了）
// 都经 UiActions 出口且都在点击后 dismiss；本层不碰平台。文案说明「覆盖安装后需删掉
// 重加」（bug275 口径），不得把原因写成「未安装」。
REGISTER_TEST(wallpaper_ui_fda_alert_dialog,
              "wallpaper_ui: FDA 授权失效引导弹窗（文案/打开系统设置/知道了即 dismiss）", {
    int openSettingsCalls = 0;
    int dismissCalls = 0;
    wp::UiActions actions;
    actions.openPrivacySettings = [&openSettingsCalls] { ++openSettingsCalls; };
    actions.dismissFdaAlert = [&dismissCalls] { ++dismissCalls; };
    wp::UiState state;
    state.tab = 1;
    wp::WallpaperSnapshot snapshot =
        makeSnapshot(wp::WallpaperKind::Video, wp::Availability::Playing);
    snapshot.fdaAlert = false;
    // 未命中：不建弹窗节点。
    {
        eui::Ui ui;
        composeFrame(ui, kPage1600x1000, snapshot, actions, state);
        DOCTEST_CHECK(ui.find("wallpaper.dialog.fda.expired") == nullptr);
    }
    // 命中：建弹窗 + 文案要点。
    snapshot.fdaAlert = true;
    eui::Ui ui;
    composeFrame(ui, kPage1600x1000, snapshot, actions, state);
    DOCTEST_CHECK(ui.find("wallpaper.dialog.fda.expired") != nullptr);
    const std::string body = elementText(ui, "wallpaper.dialog.fda.expired.body");
    DOCTEST_CHECK_MESSAGE(contains(body, "完全磁盘访问"), body);
    DOCTEST_CHECK_MESSAGE(contains(body, "重新添加"), body);  // 删掉重加口径
    // 「打开系统设置」= 经 UiActions 出口 + 同时 dismiss（点完不再重弹）。
    DOCTEST_REQUIRE(fireClick(ui, "wallpaper.dialog.fda.expired.confirm.bg"));
    DOCTEST_CHECK_EQ(openSettingsCalls, 1);
    DOCTEST_CHECK_EQ(dismissCalls, 1);
    // 「知道了」= 只 dismiss。
    eui::Ui ui2;
    composeFrame(ui2, kPage1600x1000, snapshot, actions, state);
    DOCTEST_REQUIRE(fireClick(ui2, "wallpaper.dialog.fda.expired.cancel.bg"));
    DOCTEST_CHECK_EQ(openSettingsCalls, 1);
    DOCTEST_CHECK_EQ(dismissCalls, 2);
    return true;
})

// 防（bug#635）：状态卡「删除」入口存在且只开确认窗；确认主钮才经 UiActions.deleteCurrent
// 走服务链，取消零副作用。破坏性操作无确认直接删 = 本用例红。
REGISTER_TEST(wallpaper_ui_delete_confirm_entry,
              "wallpaper_ui: 状态卡删除入口（点删除只开确认窗/确认才回调/取消零副作用）", {
    int deleteCalls = 0;
    wp::UiActions actions;
    actions.deleteCurrent = [&deleteCalls] { ++deleteCalls; };
    wp::UiState state;
    wp::WallpaperSnapshot snapshot = makeSnapshot(
        wp::WallpaperKind::Video, wp::Availability::Playing,
        wp::PlayMode::LoopList);
    // need665：确认弹窗不再展示文件名（快照字段仅服务内部用，UI 不引用）。
    eui::Ui ui;
    composeFrame(ui, kPage1600x1000, snapshot, actions, state);
    // 播放态才有入口；文案与位置（三钮右锚组内）。
    DOCTEST_REQUIRE_FIND(deleteBtn, ui.find("wallpaper.status.delete"));
    DOCTEST_CHECK_EQ(elementText(ui, "wallpaper.status.delete.text"),
                     std::string("删除"));
    // 确认窗在 open=false 时由壳跳过构建（同 import.noaccess 驻留口径）。
    // 点「删除」= 只开确认窗，不动服务链。
    DOCTEST_REQUIRE(fireClick(ui, "wallpaper.status.delete.bg"));
    DOCTEST_CHECK(state.deleteConfirmOpen);
    DOCTEST_CHECK_EQ(deleteCalls, 0);
    // need#665：确认弹窗不再展示文件名——快照带文件名，正文不得出现。
    snapshot.currentItemFileName = "示例视频.mp4";
    eui::Ui confirmUi;
    composeFrame(confirmUi, kPage1600x1000, snapshot, actions, state);
    DOCTEST_REQUIRE(confirmUi.find("wallpaper.dialog.delete.confirm") != nullptr);
    const std::string body =
        elementText(confirmUi, "wallpaper.dialog.delete.confirm.body");
    DOCTEST_CHECK_MESSAGE(!contains(body, snapshot.currentItemFileName), body);
    DOCTEST_CHECK_MESSAGE(contains(body, "废纸篓"), body);
    // 取消 = 关窗 + 零服务调用。
    DOCTEST_REQUIRE(fireClick(confirmUi, "wallpaper.dialog.delete.confirm.cancel.bg"));
    DOCTEST_CHECK_FALSE(state.deleteConfirmOpen);
    DOCTEST_CHECK_EQ(deleteCalls, 0);
    // 再开 → 确认 = 回调恰好一次 + 关窗。
    eui::Ui reopenUi;
    composeFrame(reopenUi, kPage1600x1000, snapshot, actions, state);
    state.deleteConfirmOpen = true;
    eui::Ui okUi;
    composeFrame(okUi, kPage1600x1000, snapshot, actions, state);
    DOCTEST_REQUIRE(fireClick(okUi, "wallpaper.dialog.delete.confirm.confirm.bg"));
    DOCTEST_CHECK_EQ(deleteCalls, 1);
    DOCTEST_CHECK_FALSE(state.deleteConfirmOpen);
    return true;
})
