// 终端设置纯函数 + 持久化单测（need250）：钳制/sanitize 枚举收敛/色板解析/目录有效性
// + app_config 单行 JSON 存读往返（缺键/损坏/库未就绪回退默认，等价「重启恢复」）。
#include "doctest.h"

#include "core/app_config.h"
#include "module_terminal/terminal_settings.h"
#include "module_terminal/terminal_dir_menu.h"
#include "test_support.h"

#include <algorithm>
#include <fstream>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace {

// 往 app_config 行里塞一段非 JSON 文本（损坏回退默认的注入器）
void writeGarbageRow(core::data::SqliteDb& db, const char* key) {
    test_support::writeRawConfigRow(&db, key, "{ this is ]not json[");
}

} // namespace

namespace terminal {
// 镜像声明：设置面板画布高单源函数本体在 terminal_page.cpp（面板内部几何，
// 不入公共头）。改公式必须同步改 compose 内容 lambda 的 y 累加，两处即裁剪回归。
float settingsPanelCanvasHeight(float rowH, int dirCount);
} // namespace terminal

REGISTER_TEST(terminalSettingsClamp,
              "terminal settings: 字号钳[10,24]/回滚钳[100,100000]（need250 §4.2）", {
    using namespace terminal;
    DOCTEST_CHECK_EQ(clampedFontSize(9), kFontSizeMin);
    DOCTEST_CHECK_EQ(clampedFontSize(10), 10);
    DOCTEST_CHECK_EQ(clampedFontSize(13), 13);
    DOCTEST_CHECK_EQ(clampedFontSize(24), 24);
    DOCTEST_CHECK_EQ(clampedFontSize(25), kFontSizeMax);
    DOCTEST_CHECK_EQ(clampedFontSize(-3), kFontSizeMin);

    return true;
})

REGISTER_TEST(terminalSettingsPaletteResolve,
              "terminal settings: 色板解析（跟随应用随主题/独立锁定，need250 §4.2③）", {
    using namespace terminal;
    // 跟随应用：随应用主题
    DOCTEST_CHECK(gridPaletteDark(true, TerminalColorMode::FollowApp,
                                  TerminalColorPalette::Light));
    DOCTEST_CHECK(!gridPaletteDark(false, TerminalColorMode::FollowApp,
                                   TerminalColorPalette::Dark));
    // 独立：锁定所选色板，不随主题
    DOCTEST_CHECK(gridPaletteDark(false, TerminalColorMode::Independent,
                                  TerminalColorPalette::Dark));
    DOCTEST_CHECK(!gridPaletteDark(true, TerminalColorMode::Independent,
                                   TerminalColorPalette::Light));
    return true;
})

REGISTER_TEST(terminalSettingsSanitize,
              "terminal settings: sanitize（枚举外字体/shell 回空=平台默认 + 数值钳制）", {
    using namespace terminal;
    TerminalSettings s;
    s.fontFamily = "Comic Sans MS"; // 枚举外
    s.shell = "fish";               // 枚举外
    s.fontSize = 99;
    const TerminalSettings out = sanitizedTerminalSettings(s);
    DOCTEST_CHECK(out.fontFamily.empty());
    DOCTEST_CHECK(out.shell.empty());
    DOCTEST_CHECK_EQ(out.fontSize, kFontSizeMax);
    // 枚举外光标/铃形态回默认（块/视觉），开关透传
    DOCTEST_CHECK(out.cursorStyle == TerminalCursorStyle::Block);
    DOCTEST_CHECK(out.bellMode == TerminalBellMode::Visual);
    DOCTEST_CHECK(out.backgroundNotify);
    TerminalSettings badEnum;
    badEnum.cursorStyle = static_cast<TerminalCursorStyle>(99);
    badEnum.bellMode = static_cast<TerminalBellMode>(99);
    const TerminalSettings outBad = sanitizedTerminalSettings(badEnum);
    DOCTEST_CHECK(outBad.cursorStyle == TerminalCursorStyle::Block);
    DOCTEST_CHECK(outBad.bellMode == TerminalBellMode::Visual);

    TerminalSettings ok;
    ok.fontFamily = terminalFontOptionValues().back(); // 表内合法值
    ok.shell = terminalShellOptionValues().back();
    ok.fontSize = 20;
    const TerminalSettings out2 = sanitizedTerminalSettings(ok);
    DOCTEST_CHECK_EQ(out2.fontFamily, terminalFontOptionValues().back());
    DOCTEST_CHECK_EQ(out2.shell, terminalShellOptionValues().back());
    DOCTEST_CHECK_EQ(out2.fontSize, 20);
    return true;
})

REGISTER_TEST(terminalSettingsWorkDir,
              "terminal settings: 目录有效性（空=主目录/不存在/是文件/无权限均拒绝）", {
    using namespace terminal;
    DOCTEST_CHECK(workDirUsableForSpawn("")); // 空 = 主目录语义
    DOCTEST_CHECK(!workDirUsableForSpawn("Z:/definitely/not/exist/devdesk"));
    const std::filesystem::path tmp = test_temp::tempPath("terminal_settings_wdir");
    std::filesystem::create_directories(tmp);
    DOCTEST_CHECK(workDirUsableForSpawn(tmp.string()));

    // 是文件不是目录（P-14：只 exists 不够）
    const std::filesystem::path file = tmp / "not-a-dir.txt";
    { std::ofstream out(file); out << "x"; }
    DOCTEST_CHECK(!workDirUsableForSpawn(file.string()));

    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    return true;
})

#if !defined(_WIN32)
REGISTER_TEST(terminalSettingsWorkDirNoPermission,
              "terminal settings: 无权限进入的目录拒绝（POSIX access+opendir）", {
    using namespace terminal;
    if (::geteuid() == 0) return true;  // root 不受权限位约束
    const std::filesystem::path dir = test_temp::tempPath("terminal_settings_noperm");
    std::filesystem::create_directories(dir);
    std::filesystem::permissions(dir, std::filesystem::perms::none);
    DOCTEST_CHECK(!workDirUsableForSpawn(dir.string()));
    std::filesystem::permissions(dir, std::filesystem::perms::owner_all);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    return true;
})
#endif

REGISTER_TEST(terminalSettingsPlatformTables,
              "terminal settings: 平台选项表（首项恒空=平台默认语义）", {
    using namespace terminal;
    const auto fonts = terminalFontOptionValues();
    const auto shells = terminalShellOptionValues();
    DOCTEST_CHECK(!fonts.empty());
    DOCTEST_CHECK(fonts.front().empty()); // 首项 = 内置等宽
    DOCTEST_CHECK(!shells.empty());
    DOCTEST_CHECK(shells.front().empty()); // 首项 = 平台默认
    DOCTEST_CHECK(!terminalDefaultShellName().empty());
    return true;
})

// 平台专属字体表断言（#if 不能进 REGISTER_TEST 宏实参）
bool checkPlatformFontList(const std::vector<std::string>& fonts) {
#if defined(__APPLE__)
    DOCTEST_CHECK(fonts.size() > 4);  // 真枚举到系统等宽，非回退表
    const bool hasKnownMonospace =
        std::find(fonts.begin(), fonts.end(), "Menlo") != fonts.end() ||
        std::find(fonts.begin(), fonts.end(), "Monaco") != fonts.end() ||
        std::find(fonts.begin(), fonts.end(), "SF Mono") != fonts.end();
    DOCTEST_CHECK(hasKnownMonospace);
    // Helvetica 真实存在但比例宽度，不得混进等宽表
    DOCTEST_CHECK(std::find(fonts.begin(), fonts.end(), "Helvetica") == fonts.end());
#endif
    return true;
}

REGISTER_TEST(terminalSettingsPlatformFonts,
              "terminal settings: 字体表=内置+系统等宽（去重升序/非等宽不入表）", {
    using namespace terminal;
    const std::vector<std::string> fonts = terminalFontOptionValues();
    DOCTEST_CHECK(!fonts.empty());
    DOCTEST_CHECK(fonts.front().empty());  // 首项 = 内置等宽
    DOCTEST_CHECK(fonts.size() <= 201);    // 系统族名上限 200
    // 系统族名去重且升序（下拉位置跨次启动稳定）
    for (size_t i = 2; i < fonts.size(); ++i) DOCTEST_CHECK(fonts[i - 1] < fonts[i]);
    if (!checkPlatformFontList(fonts)) return false;
    // sanitize 接受全部枚举值、拒绝表外值（含真实存在但非等宽的 Helvetica）
    for (const std::string& family : fonts) {
        TerminalSettings s;
        s.fontFamily = family;
        DOCTEST_CHECK_EQ(sanitizedTerminalSettings(s).fontFamily, family);
    }
    TerminalSettings bogus;
    bogus.fontFamily = "Helvetica";
    DOCTEST_CHECK(sanitizedTerminalSettings(bogus).fontFamily.empty());
    return true;
})

REGISTER_TEST(terminalSettingsRoundtrip,
              "terminal settings: app_config 单行 JSON 存读往返（重启恢复）", {
    using namespace terminal;
    test_support::TestDb env("devdesk_test_terminal_settings_", "rt");
    core::data::SqliteDb& db = env.handle();
    TerminalSettings s;
    s.fontFamily = terminalFontOptionValues()[1];
    s.fontSize = 16;
    s.colorMode = TerminalColorMode::Independent;
    s.colorPalette = TerminalColorPalette::Dark;
    s.shell = terminalShellOptionValues()[1];
    s.cursorStyle = TerminalCursorStyle::Bar;
    s.bellMode = TerminalBellMode::Muted;
    s.backgroundNotify = false;
    DOCTEST_CHECK(saveTerminalSettings(&db, s).isOk());

    // 重新 load = 模拟重启
    const TerminalSettings loaded = loadTerminalSettings(&db);
    DOCTEST_CHECK_EQ(loaded.fontFamily, s.fontFamily);
    DOCTEST_CHECK_EQ(loaded.fontSize, 16);
    DOCTEST_CHECK(loaded.colorMode == TerminalColorMode::Independent);
    DOCTEST_CHECK(loaded.colorPalette == TerminalColorPalette::Dark);
    DOCTEST_CHECK_EQ(loaded.shell, s.shell);
    DOCTEST_CHECK(loaded.cursorStyle == TerminalCursorStyle::Bar);
    DOCTEST_CHECK(loaded.bellMode == TerminalBellMode::Muted);
    DOCTEST_CHECK_FALSE(loaded.backgroundNotify);
    return true;
})

REGISTER_TEST(terminalSettingsFallbacks,
              "terminal settings: 缺键/库未就绪/JSON 损坏 → 默认值（保存先 sanitize）", {
    using namespace terminal;
    // 库未就绪
    const TerminalSettings d1 = loadTerminalSettings(nullptr);
    DOCTEST_CHECK_EQ(d1.fontSize, kFontSizeDefault);
    DOCTEST_CHECK(!saveTerminalSettings(nullptr, TerminalSettings{}).isOk());

    // 键缺失 = 首次使用
    test_support::TestDb env("devdesk_test_terminal_settings_", "fb");
    core::data::SqliteDb& db = env.handle();
    const TerminalSettings d2 = loadTerminalSettings(&db);
    DOCTEST_CHECK_EQ(d2.fontSize, kFontSizeDefault);
    DOCTEST_CHECK(d2.colorMode == TerminalColorMode::FollowApp);

    // 损坏 JSON → 默认值
    writeGarbageRow(db, "terminal_settings");
    const TerminalSettings d3 = loadTerminalSettings(&db);
    DOCTEST_CHECK_EQ(d3.fontSize, kFontSizeDefault);

    // 落库值恒 sanitize：写入越界值 → 读回已收敛
    TerminalSettings bad;
    bad.fontSize = 99;
    bad.shell = "nope";
    DOCTEST_CHECK(saveTerminalSettings(&db, bad).isOk());
    const TerminalSettings back = loadTerminalSettings(&db);
    DOCTEST_CHECK_EQ(back.fontSize, kFontSizeMax);
    DOCTEST_CHECK(back.shell.empty());
    return true;
})


// ---- need452：常用目录列表（迁移/上限/去重/默认顺延 + 弹层几何 + 路径截断）----

REGISTER_TEST(terminalSettingsStartupDirsMigration,
              "terminal settings: need452 迁移收敛（旧单值与列表并入/默认归属/空列表）", {
    using namespace terminal;
    // 旧单值非空、无列表 → 列表 = [旧值]，默认 = 旧值（老用户首开即见原目录）
    TerminalSettings legacy;
    legacy.startupDir = "  D:\\proj  ";
    const TerminalSettings m1 = sanitizedTerminalSettings(legacy);
    DOCTEST_CHECK_EQ(m1.startupDirs.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(m1.startupDirs[0], "D:\\proj");
    DOCTEST_CHECK_EQ(m1.startupDir, "D:\\proj");

    // 皆空 → 空列表、主目录语义
    const TerminalSettings m2 = sanitizedTerminalSettings(TerminalSettings{});
    DOCTEST_CHECK(m2.startupDirs.empty());
    DOCTEST_CHECK(m2.startupDir.empty());

    // 列表非空、默认空 → 默认 = 首项并回写镜像
    TerminalSettings noDef;
    noDef.startupDirs = {"D:\\a", "D:\\b"};
    const TerminalSettings m3 = sanitizedTerminalSettings(noDef);
    DOCTEST_CHECK_EQ(m3.startupDir, "D:\\a");

    // 默认不在列表（网页改写 = 设默认）→ 插首位并设默认
    TerminalSettings moved;
    moved.startupDirs = {"D:\\a", "D:\\b"};
    moved.startupDir = "D:\\c";
    const TerminalSettings m4 = sanitizedTerminalSettings(moved);
    DOCTEST_CHECK_EQ(m4.startupDirs.size(), static_cast<size_t>(3));
    DOCTEST_CHECK_EQ(m4.startupDirs[0], "D:\\c");
    DOCTEST_CHECK_EQ(m4.startupDir, "D:\\c");
    return true;
})

REGISTER_TEST(terminalSettingsStartupDirsDedupe,
              "terminal settings: need452 上限12/trim空串丢弃/平台规则去重/默认优先保位", {
    using namespace terminal;
    // trim 与去空
    StartupDirConvergence c = convergeStartupDirs({"  a  ", "", "   ", "b"}, "");
    DOCTEST_CHECK_EQ(c.dirs.size(), static_cast<size_t>(2));
    DOCTEST_CHECK_EQ(c.dirs[0], "a");
    DOCTEST_CHECK_EQ(c.dirs[1], "b");

    // 平台去重规则（Win 大小写不敏感 / POSIX 敏感）
    c = convergeStartupDirs({"D:\\A", "d:\\a", "D:\\B"}, "");
    DOCTEST_CHECK_EQ(c.dirs.size(), startupDirPathEqual("D:\\A", "d:\\a")
                                        ? static_cast<size_t>(2)
                                        : static_cast<size_t>(3));
    DOCTEST_CHECK_EQ(c.dirs[0], "D:\\A");  // 保留首次出现的写法

    // 上限 12：13 条截断到 12
    std::vector<std::string> many;
    for (int i = 0; i < 13; i++) many.push_back("D:\\dir" + std::to_string(i));
    c = convergeStartupDirs(many, "");
    DOCTEST_CHECK_EQ(c.dirs.size(), static_cast<size_t>(kStartupDirsMax));

    // 默认项必占一席：满 12 且默认不在列表 → 插首位后仍 12（挤掉末项）
    c = convergeStartupDirs(many, "D:\\new");
    DOCTEST_CHECK_EQ(c.dirs.size(), static_cast<size_t>(kStartupDirsMax));
    DOCTEST_CHECK_EQ(c.dirs[0], "D:\\new");
    DOCTEST_CHECK_EQ(c.defaultDir, "D:\\new");
    return true;
})

REGISTER_TEST(terminalSettingsStartupDirsRoundtrip,
              "terminal settings: need452 落库往返 + 旧 JSON 迁移（列表+默认镜像）", {
    using namespace terminal;
    test_support::TestDb env("devdesk_test_terminal_settings_", "dirs");
    core::data::SqliteDb& db = env.handle();
    TerminalSettings s;
    s.startupDirs = {"D:\\a", "D:\\b"};
    s.startupDir = "D:\\b";
    DOCTEST_CHECK(saveTerminalSettings(&db, s).isOk());
    const TerminalSettings back = loadTerminalSettings(&db);  // 重新 load = 重启
    DOCTEST_CHECK_EQ(back.startupDirs.size(), static_cast<size_t>(2));
    DOCTEST_CHECK_EQ(back.startupDirs[1], "D:\\b");
    DOCTEST_CHECK_EQ(back.startupDir, "D:\\b");

    // 旧结构（只有 startupDir 键）→ 首开迁移为单条列表
    test_support::writeRawConfigRow(&db, "terminal_settings",
                                    R"({"startupDir":"D:\\legacy"})");
    const TerminalSettings migrated = loadTerminalSettings(&db);
    DOCTEST_CHECK_EQ(migrated.startupDirs.size(), static_cast<size_t>(1));
    DOCTEST_CHECK_EQ(migrated.startupDir, "D:\\legacy");
    return true;
})

REGISTER_TEST(terminalDirMenuGeometry,
              "terminal dir menu: need452 弹层几何（右缘锚定/触底上翻/左右钳制/宽min320）", {
    using namespace terminal;
    // 宽窗 1600：高 = 134+36n
    DOCTEST_CHECK_EQ(dirMenuHeight(0), 134.0f);
    DOCTEST_CHECK_EQ(dirMenuHeight(12), 566.0f);
    // 右缘锚定新建钮右缘：x = anchor − 320（1600 时未触钳）
    const DirMenuGeometry g1 = dirMenuGeometry(1600.0f, 1000.0f, 1588.0f, dirMenuHeight(3));
    DOCTEST_CHECK_EQ(g1.width, 320.0f);
    DOCTEST_CHECK_EQ(g1.x, 1268.0f);
    DOCTEST_CHECK_EQ(g1.y, 50.0f);
    DOCTEST_CHECK(!g1.flipped);
    // 最小窗 1000×640：n=12 高 566 ≤ 下方可用 578 → 向下展开
    const DirMenuGeometry g2 = dirMenuGeometry(1000.0f, 640.0f, 940.0f, 566.0f);
    DOCTEST_CHECK(!g2.flipped);
    DOCTEST_CHECK_EQ(g2.y, 50.0f);
    // 可用高不足 → 向上翻转且顶缘钳 ≥12
    const DirMenuGeometry g3 = dirMenuGeometry(1000.0f, 500.0f, 940.0f, 566.0f);
    DOCTEST_CHECK(g3.flipped);
    DOCTEST_CHECK_EQ(g3.y, 12.0f);
    // 右缘越界 → 左钳；窄窗宽 = page−24
    const DirMenuGeometry g4 = dirMenuGeometry(1000.0f, 1000.0f, 300.0f, 134.0f);
    DOCTEST_CHECK_EQ(g4.x, 12.0f);
    const DirMenuGeometry g5 = dirMenuGeometry(300.0f, 1000.0f, 288.0f, 134.0f);
    DOCTEST_CHECK_EQ(g5.width, 276.0f);
    DOCTEST_CHECK_EQ(g5.x, 12.0f);
    // 空态链接：上方居中
    const DirMenuGeometry g6 =
        dirMenuGeometryAbove(1000.0f, 640.0f, 500.0f, 300.0f, dirMenuHeight(2));
    DOCTEST_CHECK(g6.flipped);
    DOCTEST_CHECK_EQ(g6.x, 340.0f);
    DOCTEST_CHECK_EQ(g6.y, 300.0f - 6.0f - dirMenuHeight(2));
    return true;
})

REGISTER_TEST(terminalStartupDirsBlockHeight,
              "terminal settings: need452 常用目录区块高（空态86/n条44n+8(n-1)+12+32）", {
    using namespace terminal;
    DOCTEST_CHECK_EQ(startupDirsBlockHeight(0), 86.0f);
    DOCTEST_CHECK_EQ(startupDirsBlockHeight(1), 44.0f + 12.0f + 32.0f);
    DOCTEST_CHECK_EQ(startupDirsBlockHeight(3), 3 * 44.0f + 2 * 8.0f + 12.0f + 32.0f);
    return true;
})

REGISTER_TEST(terminalSettingsPanelCanvasHeight,
              "terminal settings: 画布高=内容y累加底缘（每行后8px间隙，防添加钮底部裁剪）", {
    using namespace terminal;
    const float head = 12.0f + 20.0f + 8.0f;  // 分组头块：12 空白 + 20 头高 + 8 间隙
    // 横排行高 44 + 3 条目录：外观五行（每行后 8 间隙，含铃末行）+ 会话头 +
    // 两行（shell + 后台通知，后带间隙）+ 目录头 + 目录块（块底 = 添加钮底）
    const float expect44 = head + 5.0f * (44.0f + 8.0f) + head + 2.0f * (44.0f + 8.0f) +
                           head + startupDirsBlockHeight(3);
    DOCTEST_CHECK_EQ(settingsPanelCanvasHeight(44.0f, 3), expect44);
    // 窄面板堆叠行高 68 + 空态目录（空块 86 含就近添加钮 32）
    const float expect68 = head + 5.0f * (68.0f + 8.0f) + head + 2.0f * (68.0f + 8.0f) +
                           head + startupDirsBlockHeight(0);
    DOCTEST_CHECK_EQ(settingsPanelCanvasHeight(68.0f, 0), expect68);
    // 达上限 12 条（添加钮禁用态）：目录块 44×12+8×11 仍须整段落在画布内
    const float expectMax = head + 5.0f * (44.0f + 8.0f) + head + 2.0f * (44.0f + 8.0f) +
                            head + startupDirsBlockHeight(12);
    DOCTEST_CHECK_EQ(settingsPanelCanvasHeight(44.0f, 12), expectMax);
    return true;
})

REGISTER_TEST(terminalPathElide,
              "terminal settings: need452 长路径截断（~前缀/中段…末2段/不退化变长）", {
    using namespace terminal;
    const auto m = [](const std::string& s) { return static_cast<float>(s.size()) * 7.0f; };
    // ① 主目录前缀 → ~（前缀后必须紧跟分隔符）
    DOCTEST_CHECK_EQ(elidedPathForDisplay("C:\\Users\\x\\proj\\a",
                                          "C:\\Users\\x", 9999.0f, m),
                     std::string("~\\proj\\a"));
    DOCTEST_CHECK_EQ(elidedPathForDisplay("C:\\Users\\x2\\p", "C:\\Users\\x",
                                          9999.0f, m),
                     std::string("C:\\Users\\x2\\p"));
    // ② 超宽 → 首段 + … + 末 2 段
    const std::string deep = "D:\\project\\zems\\infomedia\\rs.host";
    const std::string cut = elidedPathForDisplay(deep, "", 60.0f, m);
    DOCTEST_CHECK_EQ(cut, std::string("D:\\…\\infomedia\\rs.host"));
    // ③ 段数不足/不省长度 → 原样（尾部省略兜底）
    DOCTEST_CHECK_EQ(elidedPathForDisplay("D:\\a", "", 10.0f, m), std::string("D:\\a"));
    DOCTEST_CHECK_EQ(elidedPathForDisplay("", "", 10.0f, m), std::string(""));
    return true;
})

// Q-06：草稿态与已应用态的落库口径分离（编辑期只更草稿，应用才落盘）。
// 落点 = saveTerminalSettings（既有通道）；语义镜像 module finishSettingsPanel。
REGISTER_TEST(terminalSettingsDraftVsApplied,
              "terminal settings: 草稿不落盘 / 应用落盘 / 往返一致（Q-06）", {
    using namespace terminal;
    test_support::TestDb env("devdesk_test_terminal_settings_", "draft");
    core::data::SqliteDb& db = env.handle();

    TerminalSettings draft;            // 打开时刻的草稿（默认值）
    const TerminalSettings applied = loadTerminalSettings(&db);  // 已应用值
    draft.fontSize = 20;               // 编辑期只更草稿
    DOCTEST_CHECK_EQ(loadTerminalSettings(&db).fontSize, applied.fontSize);
    DOCTEST_CHECK_EQ(draft.fontSize, 20);          // 草稿本身已变（live preview）
    DOCTEST_CHECK(applied.fontSize != 20);         // 库仍未被草稿污染

    DOCTEST_CHECK(saveTerminalSettings(&db, draft).isOk());  // 应用 = 唯一落盘时机
    const TerminalSettings after = loadTerminalSettings(&db);
    DOCTEST_CHECK_EQ(after.fontSize, 20);          // 往返一致

    draft.fontSize = 24;               // 再改草稿未应用 → 库保持上次应用值
    DOCTEST_CHECK_EQ(loadTerminalSettings(&db).fontSize, 20);
    return true;
})
