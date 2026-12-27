// markdown 视图状态跨会话持久化 —— 本机专属 core::ui_view_state 表（模块名 "markdown"）。
// 模块隔离：落在中立层 ui_view_state 表，不进 module_settings，谁都不依赖谁。
#pragma once

#include <string>
#include <vector>

#include "core/result.h"
#include "core/sqlite_db.h"

namespace module::markdown {

// 展开态目录树宽（need#22 拖拽拉伸）：用户设定值，持久化 int 像素；
// 缺键 = 默认 224（= kTreePanelWidth），越界钳制到 min/max。
inline constexpr int kTreePanelWidthMin = 200;
inline constexpr int kTreePanelWidthMax = 420;
inline constexpr int kTreePanelWidthDefault = 224;

// 本机表里的模块名（测试拼写与实现同源）
inline constexpr const char* kMarkdownViewStateModule = "markdown";

// 用户重启后恢复的各项：选中笔记 / 四态视图 / 收起的目录 / 目录树选中目录 /
// 面板折叠态（UAT2 F批）/ 展开态树宽（need#22）。
struct MarkdownViewState {
    std::string lastPath;                    // 打开的笔记（POSIX 相对路径，空 = 无）
    // ViewMode：0=Edit 1=Split 2=Preview 3=Live（越界 → 0；Live 为追加，免迁移）。
    int mode = 0;
    std::vector<std::string> collapsedDirs;  // 已收起的目录（POSIX 相对路径，各层同表）
    // 目录树的当前选中目录（POSIX 相对路径；"" = 根目录行，合法值）。新建条目父
    // 目录由它派生，故须跨会话记住，否则重启后新条目又散回根目录。
    std::string selectedDir;
    // 目录树面板是否折叠（true = 16px 细边）。bool 无非法域，sanitized() 原样
    // 透传；旧格式缺该键 = 默认展开（false），免迁移。
    bool treePanelCollapsed = false;
    // 展开态目录树宽（逻辑 px，拖拽分隔条设定；sanitized 钳 [200, 420]）。
    // 折叠态不参与（折叠树宽恒 0），展开/收起动画目标取本值。
    int treePanelWidth = kTreePanelWidthDefault;
    // 树行双击=预览态的一次性提示已读位（need#560 Q-10a）：已提示过的笔记路径。
    // 无非法域（POSIX 相对路径，sanitized 拒 ".."），旧格式缺键 = 空，免迁移。
    std::vector<std::string> previewHintDone;
};

// 视图状态读写（不抛异常；键缺失 / 值损坏回退默认值）。db 允许为 nullptr，
// 但那不是「没配置」而是「库未就绪」：save() 返回 fail，load() 回退并打 LOG_ERROR。
class MarkdownViewStateStore {
public:
    explicit MarkdownViewStateStore(core::data::SqliteDb* db);

    MarkdownViewState load() const;

    // 与 load() 同源，把「库未就绪 / 表不存在 / 值损坏」如实报出来
    core::Result<MarkdownViewState> loadChecked() const;

    core::Result<void> save(const MarkdownViewState& st) const;

    // 净化：mode 钳进合法枚举域；含 ".." 的路径丢弃（防穿越）
    static MarkdownViewState sanitized(const MarkdownViewState& st);

private:
    core::data::SqliteDb* db_ = nullptr;
};

// 编辑器字号偏好落库（池163）：写 settings 的 editorFontSize 键（含 settings
// 键命名空间前缀的全键，同一键单通道；键归属 settings 域，md 页内字号设置为
// 第二写者，不新增第二键）。值 = 十进制整数文本，与 settings_config save 的
// makeInt 序列化同形（SettingsStore::load().editorFontSize 可直读）。
// db 为 nullptr = 库未就绪，返回 fail。
core::Result<void> saveEditorFontSizePref(core::data::SqliteDb* db, int px);

} // namespace module::markdown
