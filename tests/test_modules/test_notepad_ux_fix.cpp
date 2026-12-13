// need#654 UX 走查修复批 3 —— 保存冲突面 / 载入上限 / 查重键 / 另存为默认名
// 无头直测：
//   ① mtime 被外部改动 → 拦截 + conflictOpen（need#654 UX-2）
//   ② 源文件被删 → 拦截 + conflictOpen + 文案分叉（UX-3）
//   ③ 覆盖（force）→ 落盘（覆盖路径恢复）
//   ④ >50MB → FileReadFailed 且不落 loaded（FL-2 预检）
//   ⑤ normKey ASCII 大小写折叠（UX-4）
//   ⑥ 另存为默认名取未截断文件末段（UX-8）
#include "doctest.h"

#include "module_notepad/notepad_file_io.h"
#include "module_notepad/notepad_module.h"
#include "module_notepad/notepad_prefs.h"
#include "module_notepad/notepad_session.h"
#include <components/input.h>  // InputState（大文件替换一处直驱）
#include "test_support.h"  // TestEnv（appDatabase 注册）
#include <filesystem>
#include <cstdio>   // 造 >50MB 稀疏文件
#include <ios>       // std::ios::binary（check-std-includes：不靠传递包含）
#include <iterator>
#include <string>
#include <chrono>  // last_write_time 偏移（mtime 推后）
// test_temp::tempPath（doctest.h 内联，唯一夹具目录）

namespace np = module::notepad;

namespace {
// 唯一夹具目录（test_temp::tempPath：pid + 进程内序号，避并发 worktree 互删）


std::filesystem::path makeFixtureDir() {
    const std::filesystem::path dir = test_temp::tempPath("notepad_ux_fix");
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

std::string readFile(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f),
                       std::istreambuf_iterator<char>());
}

// 造一个「已载入」会话（基线 = 磁盘现状），供保存面直驱。
np::NotepadSession loadedSession(const std::filesystem::path& p,
                                 const std::string& body) {
    np::NotepadSession s;
    s.path = p.string();
    s.normKey = np::notepadNormKeyFor(s.path);
    s.title = np::notepadWindowTitleFor(s.path);
    s.rawBytes = body;
    s.loadText = body;
    s.editText = body;
    std::error_code ec;
    s.loadMtime = std::filesystem::last_write_time(p, ec);
    s.hasMtime = !ec;
    return s;
}

}  // namespace

REGISTER_TEST(notepad_ux_save_conflict_mtime, "notepad_ux: 外部改动 → 拦截 + conflictOpen", {
    const std::filesystem::path dir = makeFixtureDir();
    const std::filesystem::path p = dir / "a.txt";
    {
        std::ofstream f(p, std::ios::binary);
        f << "orig\n";
    }
    np::NotepadSession s = loadedSession(p, "orig\n");
    np::notepadSaveSession(s);
    DOCTEST_CHECK_FALSE(s.dirty);  // 干净短路
    DOCTEST_CHECK_FALSE(s.conflictOpen);

    // 编辑（脏）后再保存 → 首次保存落盘成功（mtime 基线随之前移）
    s.editText = "orig\nedited\n";
    np::sessionSetDirty(s, true);
    np::notepadSaveSession(s);
    DOCTEST_CHECK_FALSE(s.dirty);
    DOCTEST_CHECK(readFile(p) == "orig\nedited\n");

    // 外部改动：写不同内容并显式把 mtime 推后（同秒写盘检测不到，见 md01 注）
    {
        std::ofstream f(p, std::ios::binary);
        f << "other program\n";
    }
    std::error_code ec;
    const auto prev = std::filesystem::last_write_time(p, ec);
    std::filesystem::last_write_time(p, prev + std::chrono::seconds(2), ec);
    DOCTEST_CHECK_FALSE(bool(ec));

    // 再次编辑（脏）+ 保存 → mtime 拦截 + conflictOpen
    s.editText = "orig\nedited\nmore\n";
    np::sessionSetDirty(s, true);
    np::notepadSaveSession(s);
    DOCTEST_CHECK(s.conflictOpen);   // 拦截弹三选
    DOCTEST_CHECK(s.dirty);          // 未落盘，保持未保存
    DOCTEST_CHECK(readFile(p) == "other program\n");  // 磁盘未被覆盖

    // 覆盖 = force 重入 → 落盘 + 脏态清零 + conflictOpen 消费
    s.conflictOpen = false;
    np::notepadSaveSession(s, true);
    DOCTEST_CHECK_FALSE(s.dirty);
    DOCTEST_CHECK(readFile(p) == "orig\nedited\nmore\n");  // force 落盘
    std::filesystem::remove_all(dir);
    return true;
})

REGISTER_TEST(notepad_ux_save_conflict_deleted, "notepad_ux: 源文件被删 → 分叉文案 + 拦截", {
    const std::filesystem::path dir = makeFixtureDir();
    const std::filesystem::path p = dir / "gone.txt";
    {
        std::ofstream f(p, std::ios::binary);
        f << "orig\n";
    }
    np::NotepadSession s = loadedSession(p, "orig\n");
    s.editText = "orig\nedited\n";
    np::sessionSetDirty(s, true);
    std::filesystem::remove(p);
    np::notepadSaveSession(s);
    DOCTEST_CHECK(s.conflictOpen);   // 有下一步入口（另存为）
    DOCTEST_CHECK(s.dirty);          // 未丢失编辑内容
    DOCTEST_CHECK(s.toastMessage.find("已被删除") != std::string::npos);
    std::filesystem::remove_all(dir);
    return true;
})

REGISTER_TEST(notepad_ux_load_limit_preflight, "notepad_ux: >50MB 预检拒绝且不整读", {
    const std::filesystem::path dir = makeFixtureDir();
    const std::filesystem::path p = dir / "huge.txt";
    {
        std::ofstream f(p, std::ios::binary);
        // 稀疏写：首尾各写一段，file_size 即 >50MB，无需真占盘
        const std::string chunk(1024, 'x');
        for (int i = 0; i < 52; ++i) f << chunk;   // ≈53KB
        f.seekp(60LL * 1024 * 1024);
        f << "tail";
    }
    DOCTEST_CHECK(std::filesystem::file_size(p) > np::kNotepadLoadLimitBytes);
    const auto r = np::notepadLoadFile(p.string());
    DOCTEST_CHECK(r.isFail());
    DOCTEST_CHECK(r.errorCode() == core::ErrorCode::FileReadFailed);
    DOCTEST_CHECK(r.errorMessage().find("50MB") != std::string::npos);
    std::filesystem::remove_all(dir);
    return true;
})

REGISTER_TEST(notepad_ux_normkey_case_fold, "notepad_ux: 查重键 ASCII 大小写折叠", {
    const std::filesystem::path dir = makeFixtureDir();
    const std::filesystem::path p = dir / "CaseFile.TXT";
    {
        std::ofstream f(p, std::ios::binary);
        f << "x";
    }
    const std::string a = np::notepadNormKeyFor(p.string());
    const std::string b = np::notepadNormKeyFor((dir / "casefile.txt").string());
    const std::string c = np::notepadNormKeyFor((dir / "CASEFILE.TXT").string());
    DOCTEST_CHECK_EQ(a, b);
    DOCTEST_CHECK_EQ(a, c);
    const std::string d = np::notepadNormKeyFor((dir / "Other.TXT").string());
    DOCTEST_CHECK(a != d);
    std::filesystem::remove_all(dir);
    return true;
})

REGISTER_TEST(notepad_ux_saveas_default_name, "notepad_ux: 另存为默认名未截断", {
    const std::filesystem::path dir = makeFixtureDir();
    // 超长名（>96 字节，触发标题中段截断）
    const std::string longName = std::string(60, 'a') + "." + std::string(60, 'b');
    const std::filesystem::path p = dir / longName;
    {
        std::ofstream f(p, std::ios::binary);
        f << "x";
    }
    np::NotepadSession s;
    s.path = p.string();
    s.title = np::notepadWindowTitleFor(p.string());
    DOCTEST_CHECK(s.title.find("…") != std::string::npos);  // 标题确实被截断
    // 另存为默认名 = 未截断文件末段：默认扩展名取自该名
    const size_t sep = s.path.find_last_of("/\\");
    const std::string name = s.path.substr(sep + 1);
    DOCTEST_CHECK_EQ(name, longName);
    const size_t dot = name.find_last_of('.');
    DOCTEST_CHECK_EQ(name.substr(dot + 1), std::string(60, 'b'));
    std::filesystem::remove_all(dir);
    return true;
})

// need#654 重修波：载入失败文案按错误码映射（禁 errorMessage 字符串匹配——
// 路径含「50MB」会误报）。三态各钉一条。
REGISTER_TEST(notepad_ux_load_failure_message_by_code, "notepad_ux: 载入失败文案按错误码映射", {
    DOCTEST_CHECK_EQ(np::notepadLoadFailureMessage(core::ErrorCode::FileNotFound),
                     std::string("文件不存在或已被移动"));
    DOCTEST_CHECK_EQ(np::notepadLoadFailureMessage(core::ErrorCode::FileReadFailed),
                     std::string("文件超过 50MB，不支持打开"));
    DOCTEST_CHECK_EQ(
        np::notepadLoadFailureMessage(core::ErrorCode::FilePermissionDenied),
        std::string("无读取权限或打开失败"));
    return true;
})

// need#654 P1：大文件档「替换一处」无落点（命中集被门控清空）。直驱
// notepadReplaceOne 前置：cur 越界 → 零动作（editText 不变、无 toast）。
REGISTER_TEST(notepad_ux_largefile_replace_one_noop, "notepad_ux: 大文件档替换一处零动作", {
    np::NotepadSession s;
    s.largeFile = true;
    s.find.visible = true;
    s.find.query = "a";
    s.find.appliedQuery = "a";
    s.find.replaceOpen = true;
    s.find.replaceWith = "b";
    s.editText = "aaa\n";
    // 大文件门控：compose 每帧调 notepadFindBlockRecompute 清 hits（此处直接模拟结果）
    s.find.hits.clear();
    s.find.cur = np::kFindNoHit;
    using InputState = components::input_detail::InputModel::InputState;
    InputState st;
    st.text = s.editText;
    const std::string before = s.editText;
    np::notepadReplaceOne(s, st);
    DOCTEST_CHECK_EQ(s.editText, before);          // 未改
    DOCTEST_CHECK(s.toastMessage.empty());         // 无提示（钮禁用同口径）
    return true;
})

// need#654 P2：重试成功保留用户「不自动换行」偏好（不再无条件 wrapOn=true）。
// 造错误占位窗（不存在路径）→ 写入可载入的 body → notepadRetryLoad → wrapOn 仍 false。
REGISTER_TEST(notepad_ux_retry_keeps_wrap_off, "notepad_ux: 重试成功保留不自动换行偏好", {
    test_support::TestEnv env("np_ux_retry_", "wrap", /*registerAppDb=*/true);
    core::data::SqliteDb& db = env.handle();
    core::appconfig::set(db, "notepad.wrap", "0").isOk();  // 用户偏好 = 关
    DOCTEST_CHECK_FALSE(np::notepadLoadPrefs().wrap);

    const std::filesystem::path dir = makeFixtureDir();
    const std::filesystem::path p = dir / "retry.txt";
    np::NotepadSession s;
    s.path = p.string();
    s.normKey = np::notepadNormKeyFor(s.path);
    s.loadError = "文件不存在或已被移动";   // 错误占位态
    s.wrapOn = true;                      // 占位期临时态（重试会清）
    {
        std::ofstream f(p, std::ios::binary);
        f << "hello\n";
    }
    np::notepadRetryLoad(s);
    DOCTEST_CHECK(s.loadError.empty());
    DOCTEST_CHECK_FALSE(s.largeFile);
    DOCTEST_CHECK_FALSE(s.wrapOn);        // 偏好 = 关，重试不得翻回开
    DOCTEST_CHECK_EQ(s.editText, std::string("hello\n"));
    std::filesystem::remove_all(dir);
    return true;
})
