#include "git_module.h"

#include <chrono>
#include <utility>
#include <vector>

#include "core/logging.h"
#include "git_views.h"
#include "platform/git/git_paths.h"

namespace module::git {

GitModule::GitModule()
    : worker_(std::make_unique<GitWorker>()),
      controller_(std::make_unique<GitPageController>(worker_.get())) {
    // F-13：开仓/切仓后重挂 watcher（换 watch 根），并回报可用性（false →
    // 控制器降级 2s 轮询 status）
    controller_->setRepoChangeCallback(
        [this](const std::string&) { mountWatcher(); });
}

GitModule::~GitModule() = default;

void GitModule::mountWatcher() {
    if (watcher_ != nullptr) {
        watcher_->stop();  // 幂等；换根重挂
    }
    const std::string root = controller_->watchRoot();
    if (root.empty()) {
        controller_->setWatcherActive(false);
        return;
    }
    watcher_ = std::make_unique<::platform::FileWatcher>();
    // debounce 300ms（技术方案 §2.2：watcher 侧吸收突发，刷新侧另有 1s 节流）
    const auto started = watcher_->start(
        ::platform::git::utf8ToPath(root),
        [c = controller_.get()](std::vector<::platform::FileWatchEvent> events) {
            c->onWatchEvents(std::move(events));
        },
        std::chrono::milliseconds(300));
    const bool active = started.isOk() && watcher_->active();
    controller_->setWatcherActive(active);
    if (!active) {
        LOG_WARN("GitModule: FileWatcher 不可用，降级 2s 轮询 status（仅模块可见时）");
    }
}

void GitModule::onStart() {
    worker_->start();
    controller_->onStart();
    mountWatcher();
}

void GitModule::onStop() {
    if (watcher_ != nullptr) {
        watcher_->stop();  // join：先于 controller 析构/停用，回调不悬垂
        watcher_.reset();
    }
    controller_->onStop();
    worker_->stop();  // join：保证闭包不触碰已析构的 controller
}

void GitModule::compose(eui::Ui& ui, const eui::Screen& screen) {
    composeGitPage(ui, screen, *controller_, core::theme::current());
}

bool GitModule::onKeyEvent(const eui::KeyEvent& event) {
    if (event.action != eui::KeyAction::Press &&
        event.action != eui::KeyAction::Repeat) {
        return false;
    }
    if (event.key == eui::InputKey::Escape) {
        if (controller_->repoDropdownVisible()) {
            controller_->closeRepoDropdown();
            return true;
        }
        if (!controller_->filterDraft().empty()) {
            controller_->clearFilter();
            return true;
        }
        return false;
    }
    if (event.key == eui::InputKey::Down) return controller_->moveSelection(1);
    if (event.key == eui::InputKey::Up) return controller_->moveSelection(-1);
    return false;
}

void GitModule::openRepo(const std::string& repoPathUtf8) {
    if (controller_ != nullptr) {
        controller_->openRepoPath(repoPathUtf8);
    }
}

} // namespace module::git

extern "C" ::core::Module* create_git_module() {
    return new module::git::GitModule();
}
