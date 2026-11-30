// tests/test_core/test_db_backup.cpp
// core::dbmaint：在线备份（need#387 每小时备份的唯一实现）/ quick_check 损坏检测 / 滚动清理。
// need#386 已删启动一次性备份与损坏自动还原链（覆盖用例见本文件末尾的「能力不存在」断言）。
#include "doctest.h"
#include "test_support.h"

#include "core/db_backup.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <sqlite3.h>

namespace {

const std::string kPrefix = "db_backup_";

// 造一个「根本不是库」的 NOTADB 坏文件（开库即失败的那类损坏）。
// 「页头合法但内容烂」的 CORRUPT 类见 corruptInteriorPage——两种损坏路径分开注入
void writeGarbageFile(const std::filesystem::path& p) {
    test_support::writeTextFile(p, "this is definitely not a sqlite database 1234567890");
}

// 造一个「页头合法但内部页烂」的 CORRUPT 库：与 writeGarbageFile 的 NOTADB 相对，
// 覆盖真页损坏路径——文件能当库打开（头 16 字节完好），quick_check 在遍历 b-tree
// 时发现页结构损坏，返回非 "ok" 首行（而非开库即失败）。
// 做法：合法库写入跨多页的数据 → 篡改第 2 页页头（页类型/指针字节），
// 页 1（文件头 + sqlite_master）不动，保证「开得开、check 不过」
bool corruptInteriorPage(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    if (!f) return false;
    const std::streamsize size = f.tellg();
    if (size < 4096 * 2) return false;  // 至少两页，第 2 页才存在
    std::vector<char> buf(static_cast<size_t>(size));
    f.seekg(0);
    if (!f.read(buf.data(), size)) return false;
    f.close();
    // 覆盖第 2 页前 100 字节：b-tree 页头（页类型/首单元格偏移/单元格数/右指针）必在其中，
    // 任何合法页型（2/5/10/13）都被破坏 → quick_check 必检出不一致
    for (int i = 0; i < 100; ++i) buf[4096 + i] = static_cast<char>(0xA7);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(buf.data(), size);
    return out.good();
}

// 用裸 sqlite3 连接数 sqlite_master 行数（>0 = 库可读且有表）；RAII 关闭
int countSqliteMasterRows(const std::filesystem::path& p, bool* ok) {
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(p.string().c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        *ok = false;
        return -1;
    }
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT count(*) FROM sqlite_master", -1, &stmt, nullptr) != SQLITE_OK) {
        sqlite3_finalize(stmt);
        sqlite3_close(db);
        *ok = false;
        return -1;
    }
    int n = -1;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        n = sqlite3_column_int(stmt, 0);
        *ok = true;
    } else {
        *ok = false;
    }
    sqlite3_finalize(stmt);
    sqlite3_close(db);
    return n;
}

int countFilesWithPrefix(const std::filesystem::path& dir, const std::string& prefix) {
    int n = 0;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end;
         it.increment(ec)) {
        if (it->path().filename().string().compare(0, prefix.size(), prefix) == 0) {
            ++n;
        }
    }
    return n;
}

} // namespace

// ---------- 备份成功：文件存在、库可读有表 ----------

REGISTER_TEST(db_backup_create_produces_readable_db,
               "db_backup: createBackup 产出可读库（有表）", {
    test_support::TestDb tdb(kPrefix, "create");
    auto r = core::dbmaint::createBackup(tdb.path);
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_REQUIRE(std::filesystem::exists(r.value()));
    bool ok = false;
    const int tables = countSqliteMasterRows(r.value(), &ok);
    DOCTEST_CHECK(ok);
    DOCTEST_CHECK(tables > 0);
    return true;
})

// ---------- 滚动删除：7 份假备份 → 只剩最新 5 份 ----------

REGISTER_TEST(db_backup_prune_keeps_newest_five,
               "db_backup: pruneFilesWithPrefix 7 份假备份 → 剩最新 5 份", {
    test_support::TempDir dir(kPrefix + "prune");
    const std::string prefix = "devdesk.db.backup-";
    for (int i = 0; i < 7; ++i) {
        std::string name = prefix + "2026010" + std::to_string(i + 1) + "-000000";
        test_support::writeTextFile(dir.path / name, "fake");
    }
    auto r = core::dbmaint::pruneFilesWithPrefix(dir.path, prefix, 5);
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_EQ(r.value(), 2);
    DOCTEST_CHECK_EQ(countFilesWithPrefix(dir.path, prefix), 5);
    // 最新的两份 06/07 在，最旧的 01/02 没了（字典序 = 时间序）
    DOCTEST_CHECK(std::filesystem::exists(dir.path / (prefix + "20260106-000000")));
    DOCTEST_CHECK(std::filesystem::exists(dir.path / (prefix + "20260107-000000")));
    DOCTEST_CHECK(!std::filesystem::exists(dir.path / (prefix + "20260101-000000")));
    DOCTEST_CHECK(!std::filesystem::exists(dir.path / (prefix + "20260102-000000")));
    return true;
})

// createBackup 全链滚动：目录里已有 5 份假备份 → 备份后恰好 5 份（最旧假备份被顶掉）
REGISTER_TEST(db_backup_create_rolls_to_five,
               "db_backup: createBackup 在 5 份存量下滚动到 5 份", {
    test_support::TestDb tdb(kPrefix, "roll");
    const std::string prefix = tdb.path.filename().string() + ".backup-";
    const std::filesystem::path dir = tdb.path.parent_path();
    for (int i = 0; i < 5; ++i) {
        std::string name = prefix + "2026010" + std::to_string(i + 1) + "-000000";
        test_support::writeTextFile(dir / name, "fake");
    }
    auto r = core::dbmaint::createBackup(tdb.path, 5);
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_EQ(countFilesWithPrefix(dir, prefix), 5);
    // 假备份最旧的 01 被顶掉，本次真备份（时间戳 ≥ 2026…）在内
    DOCTEST_CHECK(!std::filesystem::exists(dir / (prefix + "20260101-000000")));
    DOCTEST_CHECK_EQ(r.value().filename().string().compare(0, prefix.size(), prefix), 0);
    return true;
})

// ---------- quick_check 判损坏 ----------

REGISTER_TEST(db_backup_quick_check_detects_garbage,
               "db_backup: quickCheckOk 对垃圾文件判 false，对正常库判 true", {
    test_support::TempDir dir(kPrefix + "qc");
    const std::filesystem::path bad = dir.file("bad.db");
    writeGarbageFile(bad);
    auto badR = core::dbmaint::quickCheckOk(bad);
    DOCTEST_REQUIRE(badR.isOk());
    DOCTEST_CHECK(!badR.value());

    test_support::TestDb tdb(kPrefix, "qc_ok");
    auto goodR = core::dbmaint::quickCheckOk(tdb.path);
    DOCTEST_REQUIRE(goodR.isOk());
    DOCTEST_CHECK(goodR.value());
    return true;
})

// ---------- 无备份分支 ----------

REGISTER_TEST(db_backup_latest_backup_none_when_absent,
               "db_backup: 无备份时 latestBackup 返回 nullopt", {
    test_support::TestDb tdb(kPrefix, "nobackup");
    auto r = core::dbmaint::latestBackup(tdb.path);
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK(!r.value().has_value());
    return true;
})

REGISTER_TEST(db_backup_latest_backup_picks_newest,
               "db_backup: 多份备份时 latestBackup 取字典序最大者", {
    test_support::TestDb tdb(kPrefix, "latest");
    const std::string prefix = tdb.path.filename().string() + ".backup-";
    test_support::writeTextFile(tdb.path.parent_path() / (prefix + "20260101-000000"), "old");
    test_support::writeTextFile(tdb.path.parent_path() / (prefix + "20260304-050607"), "new");
    auto r = core::dbmaint::latestBackup(tdb.path);
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_REQUIRE(r.value().has_value());
    DOCTEST_CHECK_EQ(r.value()->filename().string(), prefix + "20260304-050607");
    return true;
})

// ---------- 备份失败不炸（Result fail，绝不异常） ----------

REGISTER_TEST(db_backup_failure_returns_fail_not_throw,
               "db_backup: 对不存在的库 createBackup 返回 fail 不炸", {
    test_support::TempDir dir(kPrefix + "fail");
    const std::filesystem::path missing = dir.file("missing.db");
    auto r = core::dbmaint::createBackup(missing);
    DOCTEST_CHECK(r.isFail());
    return true;
})

// ---------- 瞬态错误（BUSY）不触发损坏判定（MINOR-B：fail ≠ ok(false)） ----------
// 注入方式：rollback-journal 模式库被另一连接 BEGIN EXCLUSIVE 锁住，
// quickCheckOk 自开连接 prepare 时拿到 SQLITE_BUSY——fail 而不是 ok(false)。
// 调用方（main.cpp）据此按「打开失败」报错，而不是误报「数据库损坏」。

REGISTER_TEST(db_backup_busy_lock_is_not_corruption,
               "db_backup: BUSY 锁库 → quickCheckOk fail（检查失败），不判损坏", {
    const std::filesystem::path dbPath = test_support::tempDbPath(kPrefix, "busy");
    std::error_code ec;
    std::filesystem::remove(dbPath, ec);
    // 造一个非 WAL（默认 rollback journal）的合法库——WAL 下读不受写锁阻塞，注不出 BUSY
    sqlite3* maker = nullptr;
    DOCTEST_REQUIRE(sqlite3_open_v2(dbPath.string().c_str(), &maker,
                                    SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                                    nullptr) == SQLITE_OK);
    DOCTEST_REQUIRE(sqlite3_exec(maker, "CREATE TABLE t(v TEXT);", nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(maker);

    sqlite3* locker = nullptr;
    DOCTEST_REQUIRE(sqlite3_open_v2(dbPath.string().c_str(), &locker,
                                    SQLITE_OPEN_READWRITE, nullptr) == SQLITE_OK);
    sqlite3_busy_timeout(locker, 0);
    DOCTEST_REQUIRE(sqlite3_exec(locker, "BEGIN EXCLUSIVE;", nullptr, nullptr, nullptr) == SQLITE_OK);

    auto qc = core::dbmaint::quickCheckOk(dbPath);
    // 瞬态错误：isFail（检查失败），绝不能是 ok(false)（损坏）——损坏会被启动期报成「库已损坏」
    DOCTEST_CHECK(qc.isFail());
    DOCTEST_CHECK(!qc.isOk());

    sqlite3_exec(locker, "ROLLBACK;", nullptr, nullptr, nullptr);
    sqlite3_close(locker);
    // 解锁后同一文件判 ok —— 证明上面的 fail 是瞬态锁导致、不是文件本身坏
    auto qcAfter = core::dbmaint::quickCheckOk(dbPath);
    DOCTEST_REQUIRE(qcAfter.isOk());
    DOCTEST_CHECK(qcAfter.value());
    std::filesystem::remove(dbPath, ec);
    return true;
})

// ---------- CORRUPT 类损坏：页头合法、内部页烂（与 NOTADB 垃圾相对的真页损坏路径） ----------

REGISTER_TEST(db_backup_quick_check_detects_corrupt_page,
               "db_backup: quickCheckOk 对「页头合法但内部页烂」判 false（不 fail）", {
    const std::filesystem::path dbPath = test_support::tempDbPath(kPrefix, "corrupt");
    std::error_code ec;
    std::filesystem::remove(dbPath, ec);
    {
        // 造多页库：单行小表只占 1 页，篡改第 2 页前先把页「喂」出来
        auto r = core::Database::open(dbPath);
        DOCTEST_REQUIRE(r.isOk());
        core::Database db(std::move(r.value()));
        DOCTEST_REQUIRE(db.db().exec("CREATE TABLE t(v TEXT)").isOk());
        for (int i = 0; i < 200; ++i) {
            DOCTEST_REQUIRE(db.db().exec(
                "INSERT INTO t VALUES ('" + std::to_string(i) +
                "-0123456789012345678901234567890123456789')").isOk());
        }
    }
    DOCTEST_REQUIRE(corruptInteriorPage(dbPath));
    // 页头合法 → 库能打开、quick_check 能执行（isOk）；真页损坏 → 首行非 "ok"（value false）。
    // 不允许 isFail：瞬态 IO 误注入或损坏口径回退都会以 fail 形态暴露在此
    auto qc = core::dbmaint::quickCheckOk(dbPath);
    DOCTEST_REQUIRE(qc.isOk());
    DOCTEST_CHECK(!qc.value());
    std::filesystem::remove(dbPath, ec);
    return true;
})


// ---------- need#386：被删能力必须不复存在 ----------
// 老板 2026-11-22 令「没有备份」＝删启动一次性备份 + 删损坏自动还原链。
// 删除的钉子是**声明本身**：db_backup.h 不再声明 performStartupBackupOnce /
// resetStartupBackupLatchForTests / restoreFromBackup，任何调用点直接编译失败。
// 本用例只确认保留面（need#387 依赖的在线备份）仍在且可用。
REGISTER_TEST(db_backup_no_startup_backup_or_restore,
               "db_backup: 只剩在线备份（need#386 已删启动备份与自动还原）", {
    test_support::TestDb tdb(kPrefix, "still_online");
    auto bak = core::dbmaint::createBackup(tdb.path);
    DOCTEST_REQUIRE(bak.isOk());
    DOCTEST_CHECK(std::filesystem::exists(bak.value()));
    // latestBackup 仍可列举（need#387 的恢复点可见性），但不参与任何自动恢复
    auto latest = core::dbmaint::latestBackup(tdb.path);
    DOCTEST_REQUIRE(latest.isOk());
    DOCTEST_CHECK(latest.value().has_value());
    return true;
})
