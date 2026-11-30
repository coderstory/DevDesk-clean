// tests/test_modules/test_memory_admin.cpp — need260 记忆修剪/管理：列举虚拟化有界 /
// 单删 / 批删 / 全清强确认（纯函数 + 假检索器）。
#include "doctest.h"
#include <cstdint>  // std::int64_t（直接使用即显式 include，std include 守卫）
#include <string>
#include <vector>
#include "module_memory/panel/memory_admin.h"
namespace admin = module::memory::memory_admin;
namespace gw = module::memory::gateway;
namespace {
class FakeStore : public gw::IMemoryRetriever {  // 条目表 + 删除记账（零网络）
public:
    std::vector<gw::MemoryListItem> items;
    std::vector<std::string> deleted;
    bool listFails = false;
    using Hits = core::Result<std::vector<gw::MemoryHit>>;
    using Lists = core::Result<std::vector<gw::MemoryListItem>>;
    Hits search(const std::string&, int, int) override { return Hits::ok({}); }
    core::Result<std::string> addDirect(const std::string&) override { return core::Result<std::string>::ok({}); }
    core::Result<std::int64_t> getMemoryVersion(const std::string&) override { return core::Result<std::int64_t>::ok(0); }
    Lists listAll(int, int) override {
        return listFails ? Lists::fail(core::ErrorCode::NetworkUnreachable, "不可达") : Lists::ok(items);
    }
    core::Result<void> setMemoryForgotten(const std::string& id, bool forgotten) override {
        if (!forgotten) return core::Result<void>::fail(core::ErrorCode::NotImplemented, "不可逆");
        for (auto it = items.begin(); it != items.end(); ++it)
            if (it->id == id) { items.erase(it); deleted.push_back(id); return core::Result<void>::ok(); }
        return core::Result<void>::fail(core::ErrorCode::NotFound, "不存在");
    }
};
std::vector<gw::MemoryListItem> makeItems(int n) {
    std::vector<gw::MemoryListItem> out;
    for (int i = 0; i < n; ++i) out.push_back({"id-" + std::to_string(i), "正文", 1700000000 + i});
    return out;
}
}  // namespace

REGISTER_TEST(memory_admin_list_bounded, "memory need260: 列举虚拟窗口有界（大库只建视口行）", {
    const float pitch = admin::kRowPitch;
    const auto r0 = admin::visibleRowRange(10000, 0.0f, 480.0f, pitch);
    DOCTEST_CHECK_EQ(r0.first, static_cast<std::size_t>(0));
    DOCTEST_CHECK_MESSAGE(r0.second <= 20, "视口 480px / 行距 54px 只应建十余行");
    const auto mid = admin::visibleRowRange(10000, 3000.0f * pitch, 480.0f, pitch);
    DOCTEST_CHECK_MESSAGE(mid.second - mid.first <= 20 && mid.first < mid.second, "滚动后规模不变");
    DOCTEST_CHECK(admin::visibleRowRange(40, 10000.0f * pitch, 480.0f, pitch).second <= 40);
    return true;
})

REGISTER_TEST(memory_admin_single_delete, "memory need260: 单条删除走 delete_memory", {
    FakeStore s;
    s.items = makeItems(3);
    auto r = admin::deleteMemories(s, {"id-1"});
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_EQ(r.value(), 1);
    DOCTEST_CHECK(s.deleted.size() == 1 && s.deleted.front() == "id-1");
    DOCTEST_CHECK_EQ(static_cast<int>(s.items.size()), 2);
    DOCTEST_CHECK(admin::deleteMemories(s, {"no-such-id"}).isFail());  // fail-closed
    return true;
})

REGISTER_TEST(memory_admin_batch_delete, "memory need260: 批量删除且部分失败不中断", {
    FakeStore s;
    s.items = makeItems(4);
    auto r = admin::deleteMemories(s, {"id-0", "id-2", "ghost"});
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_EQ(r.value(), 2);  // 两条命中，ghost 记失败
    DOCTEST_CHECK(s.items.size() == 2 && s.items[0].id == "id-1" && s.items[1].id == "id-3");
    return true;
})

REGISTER_TEST(memory_admin_wipe_requires_confirm, "memory need260: 全清须逐字「清除」才武装", {
    DOCTEST_CHECK(!admin::wipeArmed("") && !admin::wipeArmed("清") && !admin::wipeArmed("清除 "));
    DOCTEST_CHECK(admin::wipeArmed("清除"));
    FakeStore s;
    s.items = makeItems(5);
    auto r = admin::deleteAll(s);  // 列举 + 逐条删
    DOCTEST_REQUIRE(r.isOk());
    DOCTEST_CHECK_EQ(r.value(), 5);
    DOCTEST_CHECK_MESSAGE(s.items.empty(), "引擎清单应被清空");
    FakeStore down;
    down.listFails = true;
    DOCTEST_CHECK(admin::deleteAll(down).isFail());  // 列举失败不静默清一半
    return true;
})
