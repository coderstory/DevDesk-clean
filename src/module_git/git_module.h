// Git 管理器模块（只读 v1，need:7）：Router 页面模块生命周期持有者。
#pragma once

#include <memory>

#include "core/module_interface.h"
#include "core/theme.h"
#include "git_page_controller.h"
#include "git_worker.h"
#include "platform/file_watcher.h"

namespace module::git {

class GitModule : public ::core::Module {
public:
    GitModule();
    ~GitModule() override;

    ::core::PageId pageId() const override { return ::core::PageId::Git; }
    // need563 显示名与注册表同源（侧栏行标签走本 getter、托盘走表列，两处必须同值）
    std::string displayName() const override { return "变更管理"; }
    std::string shortName() const override { return "变更管理"; }
    std::string iconGlyph() const override { return "\xEF\x84\xA6"; }  // U+F126 fa-code-branch

    void compose(eui::Ui& ui, const eui::Screen& screen) override;
    // bug#610⑧：页面级键盘（↑/↓ 移动选中文件行；Esc 收下拉/清过滤）
    bool onKeyEvent(const eui::KeyEvent& event) override;

    // onStart：worker 线程 + watcher 挂载 + 会话恢复（git CLI 后端无库级全局初始化）
    void onStart() override;
    // onStop：watcher 停（join）→ worker join；顺序不可反
    void onStop() override;

    // 供 app 装配桥（git_open_bridge）跨模块请求打开目录
    void openRepo(const std::string& repoPathUtf8);

private:
    void mountWatcher();  // 以 controller 当前 watch 根挂 watcher（300ms debounce）

    // 声明序：worker_ 在 controller_ 之前析构会 dangling——控制器持有其裸指针
    // 且析构要停它；故 worker_ 声明在前（后构造、先析构安全），controller_ 后。
    std::unique_ptr<GitWorker> worker_;
    std::unique_ptr<GitPageController> controller_;
    std::unique_ptr<::platform::FileWatcher> watcher_;
};

} // namespace module::git
