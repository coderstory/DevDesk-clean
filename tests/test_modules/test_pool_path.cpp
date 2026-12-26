// 组 1 路径解析序（resolvePoolDb）UT-PATH-01..17（原 11 已删）。
#include "doctest.h"
#include "test_support.h"

#include "module_pool/pool_project_store.h"
#include "platform/git/git_paths.h"

#include <filesystem>
#include <fstream>
#include <string>
#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using module::pool::LocalFailKind;
using module::pool::resolvePoolDb;

namespace {

struct Proj {
    test_support::TempDir dir;
    explicit Proj(const std::string& tag) : dir(tag, "devdesk_pool_path_") {}
    std::string u8() const { return platform::git::pathToUtf8(dir.path); }
    void writeCfg(const std::string& text) const {
        fs::create_directories(dir.path / ".claude");
        std::ofstream o(dir.path / ".claude" / "devflow.json", std::ios::binary | std::ios::trunc);
        o << text;
    }
    void makeDefaultDb() const { touchDb(dir.path / "docs" / "pool" / "pool.db"); }
    static void touchDb(const fs::path& db) {
        fs::create_directories(db.parent_path());
        std::ofstream o(db, std::ios::binary | std::ios::trunc);
        o << "x";
    }
    std::string absDb(const fs::path& rel) const {
        return platform::git::pathToUtf8(fs::absolute(dir.path / rel).lexically_normal());
    }
};

enum class PermCaseResult { Skip, NoPermission, Other };

PermCaseResult runPermissionCase(Proj& p) {
#if defined(_WIN32)
    (void)p;
    return PermCaseResult::Skip;  // Windows 无 POSIX chmod 权限语义
#else
    if (geteuid() == 0) return PermCaseResult::Skip;  // POSIX root 不受权限位约束
    Proj::touchDb(p.dir.path / "docs" / "pool" / "pool.db");
    fs::permissions(p.dir.path / "docs" / "pool" / "pool.db", fs::perms::none);
    const auto r = resolvePoolDb(p.u8());
    fs::permissions(p.dir.path / "docs" / "pool" / "pool.db", fs::perms::owner_all);
    return r.fail == LocalFailKind::NoPermission ? PermCaseResult::NoPermission : PermCaseResult::Other;
#endif
}

} // namespace

REGISTER_TEST(ut_path_01, "UT-PATH-01 绝对 poolDir → 返回该库绝对路径", {
    Proj p("p01");
    fs::path poolx = p.dir.path / "poolx";
    Proj::touchDb(poolx / "pool.db");
    p.writeCfg("{\"poolDir\":\"" + platform::git::pathToUtf8(fs::absolute(poolx)) + "\"}");
    const auto r = resolvePoolDb(p.u8());
    DOCTEST_CHECK(r.ok());
    DOCTEST_CHECK_EQ(r.dbPath, platform::git::pathToUtf8(fs::absolute(poolx / "pool.db").lexically_normal()));
    return true;
})

REGISTER_TEST(ut_path_02, "UT-PATH-02 相对 poolDir 拼项目根", {
    Proj p("p02");
    Proj::touchDb(p.dir.path / "custom" / "pool" / "pool.db");
    p.writeCfg("{\"poolDir\":\"custom/pool\"}");
    const auto r = resolvePoolDb(p.u8());
    DOCTEST_CHECK(r.ok());
    DOCTEST_CHECK_EQ(r.dbPath, p.absDb("custom/pool/pool.db"));
    return true;
})

REGISTER_TEST(ut_path_03, "UT-PATH-03 无 devflow.json 回退缺省 docs/pool", {
    Proj p("p03");
    p.makeDefaultDb();
    const auto r = resolvePoolDb(p.u8());
    DOCTEST_CHECK(r.ok());
    DOCTEST_CHECK_EQ(r.dbPath, p.absDb("docs/pool/pool.db"));
    return true;
})

REGISTER_TEST(ut_path_04, "UT-PATH-04 坏 JSON 回退缺省", {
    Proj p("p04");
    p.makeDefaultDb();
    p.writeCfg("{");
    const auto r = resolvePoolDb(p.u8());
    DOCTEST_CHECK(r.ok());
    DOCTEST_CHECK_EQ(r.dbPath, p.absDb("docs/pool/pool.db"));
    return true;
})

REGISTER_TEST(ut_path_05, "UT-PATH-05 非对象 JSON 回退缺省", {
    Proj p("p05");
    p.makeDefaultDb();
    p.writeCfg("[]");
    const auto r = resolvePoolDb(p.u8());
    DOCTEST_CHECK(r.ok());
    DOCTEST_CHECK_EQ(r.dbPath, p.absDb("docs/pool/pool.db"));
    return true;
})

REGISTER_TEST(ut_path_06, "UT-PATH-06 缺 poolDir 键回退缺省", {
    Proj p("p06");
    p.makeDefaultDb();
    p.writeCfg("{\"x\":1}");
    const auto r = resolvePoolDb(p.u8());
    DOCTEST_CHECK(r.ok());
    DOCTEST_CHECK_EQ(r.dbPath, p.absDb("docs/pool/pool.db"));
    return true;
})

REGISTER_TEST(ut_path_07, "UT-PATH-07 空串回退缺省", {
    Proj p("p07");
    p.makeDefaultDb();
    p.writeCfg("{\"poolDir\":\"\"}");
    const auto r = resolvePoolDb(p.u8());
    DOCTEST_CHECK(r.ok());
    DOCTEST_CHECK_EQ(r.dbPath, p.absDb("docs/pool/pool.db"));
    return true;
})

REGISTER_TEST(ut_path_08, "UT-PATH-08 纯空白 trim 后回退缺省", {
    Proj p("p08");
    p.makeDefaultDb();
    p.writeCfg("{\"poolDir\":\"   \"}");
    const auto r = resolvePoolDb(p.u8());
    DOCTEST_CHECK(r.ok());
    DOCTEST_CHECK_EQ(r.dbPath, p.absDb("docs/pool/pool.db"));
    return true;
})

REGISTER_TEST(ut_path_09, "UT-PATH-09 非字符串 poolDir 回退缺省", {
    Proj p("p09");
    p.makeDefaultDb();
    for (const char* cfg : {"{\"poolDir\":123}", "{\"poolDir\":null}", "{\"poolDir\":true}"}) {
        p.writeCfg(cfg);
        const auto r = resolvePoolDb(p.u8());
        DOCTEST_CHECK(r.ok());
        DOCTEST_CHECK_EQ(r.dbPath, p.absDb("docs/pool/pool.db"));
    }
    return true;
})

REGISTER_TEST(ut_path_10, "UT-PATH-10 先 trim 再拼根", {
    Proj p("p10");
    Proj::touchDb(p.dir.path / "custom" / "pool" / "pool.db");
    p.writeCfg("{\"poolDir\":\"  custom/pool  \"}");
    const auto r = resolvePoolDb(p.u8());
    DOCTEST_CHECK(r.ok());
    DOCTEST_CHECK_EQ(r.dbPath, p.absDb("custom/pool/pool.db"));
    return true;
})

REGISTER_TEST(ut_path_12, "UT-PATH-12 缺 pool.db → 无池库文件", {
    Proj p("p12");
    fs::create_directories(p.dir.path / "docs" / "pool");
    const auto r = resolvePoolDb(p.u8());
    DOCTEST_CHECK(r.fail == LocalFailKind::DbMissing);
    return true;
})

REGISTER_TEST(ut_path_13, "UT-PATH-13 根目录不存在 → 目录不存在", {
    Proj p("p13");
    const fs::path gone = p.dir.path / "nope";
    const auto r = resolvePoolDb(platform::git::pathToUtf8(gone));
    DOCTEST_CHECK(r.fail == LocalFailKind::DirMissing);
    return true;
})

REGISTER_TEST(ut_path_14, "UT-PATH-14 库文件不可读 → 无权限读取（POSIX 非 root；Windows/root skip）", {
    Proj p("p14");
    const auto r = runPermissionCase(p);
    if (r == PermCaseResult::Skip) DOCTEST_SKIP("Windows 无 POSIX chmod / POSIX root 不受权限位约束");
    DOCTEST_CHECK(r == PermCaseResult::NoPermission);
    return true;
})

REGISTER_TEST(ut_path_15, "UT-PATH-15 根含 ./../尾分隔 → 先绝对化+lexically_normal", {
    Proj p("p15");
    Proj::touchDb(p.dir.path / "custom" / "pool" / "pool.db");
    fs::create_directories(p.dir.path / "sub");
    p.writeCfg("{\"poolDir\":\"custom/pool\"}");
    const std::string raw = p.u8() + "/sub/../.";
    const auto r = resolvePoolDb(raw);
    DOCTEST_CHECK(r.ok());
    DOCTEST_CHECK_EQ(r.dbPath, p.absDb("custom/pool/pool.db"));
    DOCTEST_CHECK(r.dbPath.find("/./") == std::string::npos);
    DOCTEST_CHECK(r.dbPath.find("/../") == std::string::npos);
    // 相对根：临时切 cwd 后仍返回绝对路径
    const fs::path saved = fs::current_path();
    fs::current_path(p.dir.path);
    const auto rel = resolvePoolDb(".");
    fs::current_path(saved);
    DOCTEST_CHECK(rel.ok());
    DOCTEST_CHECK_EQ(rel.dbPath, p.absDb("custom/pool/pool.db"));
    return true;
})

REGISTER_TEST(ut_path_16, "UT-PATH-16 devflow.json 是目录 → 按配置缺失回退缺省", {
    Proj p("p16");
    fs::create_directories(p.dir.path / ".claude" / "devflow.json");
    p.makeDefaultDb();
    const auto r = resolvePoolDb(p.u8());
    DOCTEST_CHECK(r.ok());
    DOCTEST_CHECK_EQ(r.dbPath, p.absDb("docs/pool/pool.db"));
    return true;
})

REGISTER_TEST(ut_path_17, "UT-PATH-17 poolDir 拼出普通文件 → 无池库文件", {
    Proj p("p17");
    const fs::path afile = p.dir.path / "afile";
    {
        std::ofstream o(afile, std::ios::binary | std::ios::trunc);
        o << "x";
    }
    p.writeCfg("{\"poolDir\":\"afile\"}");
    const auto r = resolvePoolDb(p.u8());
    DOCTEST_CHECK(r.fail == LocalFailKind::DbMissing);
    return true;
})