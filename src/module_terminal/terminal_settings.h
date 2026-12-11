// 终端设置模型 + 持久化（need250 设计 §4.3 字段面；落库口径 = md_view_state 同款：
// module 自管 app_config 单行 JSON（键 terminal_settings），不经 SettingsStore——
// module 间零依赖，settings_config 零接触）。空 shell = 平台默认、空 workDir = 用户
// 主目录、空 fontFamily = 内置等宽，是三条持久化契约的「空值语义」。
// 纯函数（钳制/sanitize/色板解析）doctest 直测。
#pragma once

#include <string>
#include <vector>

#include "core/result.h"
#include "core/sqlite_db.h"

namespace terminal {

enum class TerminalColorMode {
    FollowApp,    // 网格 ANSI 表随应用主题切（现状行为）
    Independent,  // 锁定所选色板不随主题
};

enum class TerminalColorPalette { Light, Dark };

// 光标形态（自有设置，不依赖引擎）：块 / 竖线 / 下划线。
enum class TerminalCursorStyle { Block, Bar, Underline };

// 铃模式：视觉闪烁 / 系统声音 / 静音。
enum class TerminalBellMode { Visual, Sound, Muted };

// 设计契约值（§4.2/§4.3）
constexpr int kFontSizeMin = 10;
constexpr int kFontSizeMax = 24;
constexpr int kFontSizeDefault = 13;
// C-4（need380 wave5-c）：启动目录/回滚行数/光标样式/闪烁 四项 UI 已砍，行为固定
// 默认（workDir=""=主目录、scrollback=1000、块形+闪烁）；会话链只余 shell 一项可配。
constexpr int kScrollbackDefault = 1000;
// need#452：常用目录上限（设计 §4.1/§9），超出截断（保默认项）。
constexpr int kStartupDirsMax = 12;

struct TerminalSettings {
    std::string fontFamily = "";  // "" = 内置等宽（v2 字体栈方案 A）
    int fontSize = kFontSizeDefault;
    TerminalColorMode colorMode = TerminalColorMode::FollowApp;
    TerminalColorPalette colorPalette = TerminalColorPalette::Light;
    std::string shell = "";       // "" = 平台默认（win=pwsh 链 / mac=zsh 链）
    // 网页服务监听端口（P2-8 持久化）：0 = 未设置（默认 7878）；1024-65535 有效。
    int webPort = 0;
    // 新会话启动目录 = 常用目录的**默认镜像**（need#452 契约）：恒 ∈ startupDirs，
    // 列表空时 ""。旧读取方/网页端零改动。spawn 时非空不可用 → 启动失败（不静默回退）；
    // 保存不校验（快捷方式契约，设计 §9）。
    std::string startupDir = "";
    // 常用目录（0–12，按添加顺序；trim 后非空、平台规则去重）。管理入口 = 设置面板。
    std::vector<std::string> startupDirs;
    TerminalCursorStyle cursorStyle = TerminalCursorStyle::Block;
    TerminalBellMode bellMode = TerminalBellMode::Visual;
    // 后台会话完成（进程自然退出）时发系统通知。
    bool backgroundNotify = true;
};

// ---- 纯函数（doctest 直测） ----

int clampedFontSize(int value);


// 网格 ANSI 表取哪套：跟随应用=随主题；独立=锁所选色板。供 grid compose 的
// darkTheme 参数（ansiIndexedColor 双表选择），渲染零新面。
bool gridPaletteDark(bool appDark, TerminalColorMode mode, TerminalColorPalette palette);

// 新会话 spawn 前的目录有效性：空 = 主目录语义（有效）；非空须存在 + 是目录 + 可进入
//（POSIX access+opendir / Windows GetFileAttributesW+CreateFileW）。调用方据此拒绝保存 /
// 启动失败，不再静默回退主目录（PRD P-14）。
bool workDirUsableForSpawn(const std::string& dir);

// 平台缝：目录可进入判定（已假定存在且是目录；空 = false）。POSIX/Win 各一套。
bool canEnterDirectory(const std::string& dir);

// 越界收敛 + 枚举外值回默认 + 字体/shell 枚举外回空（平台默认语义）。load 与 UI 写入共用。
TerminalSettings sanitizedTerminalSettings(const TerminalSettings& settings);

// need#452 迁移/收敛纯函数（设计 §2.3，load 与写入共用唯一收敛点）：trim、去空、
// 平台规则去重、截 kStartupDirsMax；defaultDir 非空且不在列表 → 插首位并设默认，
// 空 → 取首项；列表空且 defaultDir 空 → 双空（主目录语义）。
struct StartupDirConvergence {
    std::vector<std::string> dirs;
    std::string defaultDir;
};
StartupDirConvergence convergeStartupDirs(std::vector<std::string> dirs,
                                          std::string defaultDir);

// 平台缝：常用目录去重/默认归属的比较规则（Win 大小写不敏感，POSIX 敏感）。
bool startupDirPathEqual(const std::string& a, const std::string& b);

// ---- 平台选项表（terminal_settings_platform_win.cpp / _posix.cpp 各一套） ----

// 字体下拉取值表（首项恒 ""=内置等宽）。
std::vector<std::string> terminalFontOptionValues();

// shell 下拉取值表（首项恒 ""=平台默认）。
std::vector<std::string> terminalShellOptionValues();

// 平台默认 shell 名（展示「默认（pwsh）」/「默认（zsh）」用）。
std::string terminalDefaultShellName();

// ---- 持久化（app_config 单行 JSON，键 terminal_settings） ----

// db 为空 / 键缺失 / JSON 损坏 → 默认值（损坏记 LOG_ERROR）。
TerminalSettings loadTerminalSettings(core::data::SqliteDb* db);

// db 为空 → fail；写入前 sanitize（落库值恒合法）。
core::Result<void> saveTerminalSettings(core::data::SqliteDb* db,
                                        const TerminalSettings& settings);

} // namespace terminal
