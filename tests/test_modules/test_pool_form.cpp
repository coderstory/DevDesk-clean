// 组 8 表单本地校验四项 + 迭代条 + 提交链路 UT-FORM-01..11,14..17（B3）。
#include "doctest.h"
#include "test_support.h"

#include "module_pool/pool_form_state.h"
#include "module_pool/pool_page.h"
#include "module_pool/pool_project_store.h"
#include "module_pool/pool_tool_client.h"
#include "platform/git/git_paths.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace module::pool;

namespace {

std::string u8(const fs::path& p) { return platform::git::pathToUtf8(p); }

std::string jsonResp(const std::string& payload) {
    auto esc = platform::json::stringify(platform::json::makeString(payload));
    return "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"protocolVersion\":\"2024-11-05\","
           "\"serverInfo\":{\"name\":\"pool\"}}}\n"
           "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"isError\":false,\"content\":"
           "[{\"type\":\"text\",\"text\":" + esc.value() + "}]}}\n";
}

FormState validForm(const std::string& pool = "need") {
    FormState f;
    f.pool = pool;
    f.title = "新增测试条目";
    f.priority = "P1";
    f.owner = "alice";
    f.detail = "详情内容";
    return f;
}

platform::json::JsonObject iterPayload(const std::string& raw) {
    const auto p = platform::json::parse(raw);
    return p.value().asObject();
}

struct FormHarness {
    test_support::TempDir root;
    test_support::ScopedEnv dataRoot;
    std::string proj;
    std::string home;
    std::string iterPayloadStr = "{\"ok\":true,\"current\":null,\"rows\":[]}";
    std::string addPayloadStr = "{\"ok\":true,\"id\":42}";
    std::string addRawLine;  // 非空时模拟 isError
    std::string tracePayloadStr = "{\"ok\":true,\"need\":{\"id\":42,\"pool\":\"need\",\"title\":\"新增测试条目\",\"status\":\"在池\",\"priority\":\"P1\",\"owner\":\"alice\",\"detail\":\"d\",\"created\":\"c\",\"updated\":\"u\"},\"iteration\":null,\"events_total\":0,\"events\":[],\"bugs\":[],\"acceptance\":[],\"docs\":[],\"clues\":[]}";
    std::atomic<int> addCalls{0};
    std::atomic<int> traceCalls{0};
    std::vector<std::string> traceArgs;
    std::mutex mu;
    std::condition_variable cv;
    bool holdAdd = false;
    bool addEntered = false;
    bool addReleased = false;

    explicit FormHarness(const std::string& tag)
        : root(tag, "devdesk_pool_form_"),
          dataRoot("DEVDESK_DATA_ROOT", (root.path / "data").string().c_str()) {
        fs::create_directories(root.path / "data");
        proj = u8(root.path / "proj");
        fs::create_directories(root.path / "proj" / "docs" / "pool");
        {
            std::ofstream o(root.path / "proj" / "docs" / "pool" / "pool.db", std::ios::binary | std::ios::trunc);
            o << "x";
        }
        home = u8(root.path / "home");
        const fs::path plug = root.path / "plugin";
        for (const auto& rel : pluginClosureFiles()) {
            const fs::path f = plug / platform::git::utf8ToPath(rel);
            fs::create_directories(f.parent_path());
            std::ofstream o(f, std::ios::binary | std::ios::trunc);
            o << "# stub";
        }
        fs::create_directories(root.path / "home" / ".omp" / "plugins");
        std::ofstream ij(root.path / "home" / ".omp" / "plugins" / "installed_plugins.json",
                         std::ios::binary | std::ios::trunc);
        ij << "{\"version\":1,\"plugins\":{\"devflow@dev-zcode-plugins\":[{\"installPath\":\""
           << u8(fs::absolute(plug)) << "\",\"lastUpdated\":\"2026-01-01\"}]}}";
        PoolProjectMemory mem;
        mem.recentProjects = {proj};
        mem.lastProjectPath = proj;
        if (saveProjectMemory(mem).isFail()) throw std::runtime_error("save memory");
    }

    PoolPageOptions opts(bool sync = true) {
        PoolPageOptions o;
        o.homeDir = home;
        o.syncCalls = sync;
        o.runner = [this](const std::vector<std::string>& argv, const std::string& stdinText,
                          const std::string&, long) -> core::Result<platform::ProcessResult> {
            platform::ProcessResult pr;
            pr.exitCode = 0;
            if (argv.size() == 3 && argv[1] == "-c")
                return core::Result<platform::ProcessResult>::ok(pr);
            const std::string key = "\"name\":\"";
            const auto p = stdinText.find(key);
            const std::string tool =
                p == std::string::npos ? std::string()
                                       : stdinText.substr(p + key.size(),
                                                          stdinText.find('"', p + key.size()) - p - key.size());
            std::string payload = "{\"ok\":true}";
            if (tool == "iteration_list") {
                payload = iterPayloadStr;
            } else if (tool == "pool_search" || tool == "pool_fetch") {
                payload = "{\"ok\":true,\"rows\":[],\"total\":0,\"page\":1,\"page_size\":10,\"has_more\":false}";
            } else if (tool == "pool_add") {
                ++addCalls;
                if (holdAdd) {
                    std::unique_lock<std::mutex> lk(mu);
                    addEntered = true;
                    cv.notify_all();
                    cv.wait(lk, [&] { return addReleased; });
                }
                if (!addRawLine.empty()) {
                    pr.stdoutText = jsonResp(addRawLine);
                    return core::Result<platform::ProcessResult>::ok(pr);
                }
                payload = addPayloadStr;
            } else if (tool == "pool_trace") {
                ++traceCalls;
                {
                    std::lock_guard<std::mutex> lk(mu);
                    const auto ap = stdinText.find("\"arguments\":");
                    const auto ae = stdinText.find("}}", ap);
                    traceArgs.push_back(ap == std::string::npos
                                            ? std::string()
                                            : stdinText.substr(ap, ae - ap));
                }
                payload = tracePayloadStr;
            } else if (tool == "clue_fetch" || tool == "doc_list" || tool == "doc_search") {
                payload = "{\"ok\":true,\"rows\":[]}";
            }
            pr.stdoutText = jsonResp(payload);
            return core::Result<platform::ProcessResult>::ok(pr);
        };
        return o;
    }

    std::unique_ptr<PoolPage> readyPage(bool sync = true) {
        auto page = std::make_unique<PoolPage>(opts(sync));
        page->onPageEnter();
        if (!sync) {
            for (int i = 0; i < 400 && page->state() != PageState::Ready; ++i) {
                page->poll();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
        if (page->state() != PageState::Ready) throw std::runtime_error("not ready");
        return page;
    }
};

void fillValidViaApi(PoolPage& page, const std::string& pool) {
    page.openDialog();
    page.onFormPoolChange(pool);
    page.onFormTitleChange("新增测试条目");
    page.onFormPriorityChange("P1");
    page.onFormOwnerChange("alice");
    page.onFormDetailChange("详情内容");
}

} // namespace

REGISTER_TEST(ut_form_01, "UT-FORM-01 默认提交：池种字段错 + 首错聚焦池种", {
    FormState f;
    formValidate(f);
    DOCTEST_CHECK_FALSE(f.validationPassed);
    DOCTEST_CHECK(f.poolError);
    DOCTEST_CHECK_EQ(f.poolErrorText, std::string(kFormPoolRequiredText));
    DOCTEST_CHECK_EQ(f.focusedField, std::string("pool"));
    DOCTEST_CHECK_FALSE(f.poolErrorText.empty());
    return true;
})

REGISTER_TEST(ut_form_02, "UT-FORM-02 标题为空 → 标题字段错不提交", {
    FormState f = validForm();
    f.title.clear();
    formValidate(f);
    DOCTEST_CHECK_FALSE(f.validationPassed);
    DOCTEST_CHECK(f.titleError);
    DOCTEST_CHECK_EQ(f.focusedField, std::string("title"));
    return true;
})

REGISTER_TEST(ut_form_03, "UT-FORM-03 纯空白标题同等为空", {
    FormState f = validForm();
    f.title = "  \t ";
    formValidate(f);
    DOCTEST_CHECK_FALSE(f.validationPassed);
    DOCTEST_CHECK(f.titleError);
    return true;
})

REGISTER_TEST(ut_form_04, "UT-FORM-04 未选优先级 → 优先级字段错", {
    FormState f = validForm();
    f.priority.clear();
    formValidate(f);
    DOCTEST_CHECK_FALSE(f.validationPassed);
    DOCTEST_CHECK(f.priorityError);
    DOCTEST_CHECK_EQ(f.focusedField, std::string("priority"));
    return true;
})

REGISTER_TEST(ut_form_05, "UT-FORM-05 常规池三例负责人空/纯空白必填", {
    for (const char* pool : {"need", "bug", "debt"}) {
        for (const char* owner : {"", "  \t "}) {
            FormState f = validForm(pool);
            f.owner = owner;
            formValidate(f);
            DOCTEST_CHECK_FALSE(f.validationPassed);
            DOCTEST_CHECK(f.ownerError);
            DOCTEST_CHECK_EQ(f.focusedField, std::string("owner"));
        }
    }
    return true;
})

REGISTER_TEST(ut_form_06, "UT-FORM-06 临时池空负责人豁免且 payload 省略 owner", {
    FormState f = validForm("temp");
    f.owner.clear();
    formValidate(f);
    DOCTEST_CHECK(f.validationPassed);
    DOCTEST_CHECK_FALSE(f.ownerError);
    DOCTEST_CHECK_EQ(std::string(kTempOwnerHintText), std::string("留空时工具记为 temp"));
    const auto ser = platform::json::stringify(formPoolAddArgs(f));
    DOCTEST_REQUIRE(ser.isOk());
    DOCTEST_CHECK(ser.value().find("\"owner\"") == std::string::npos);
    DOCTEST_CHECK(ser.value().find("\"pool\":\"temp\"") != std::string::npos);
    // 常规池同样输入 → 负责人错误 + payload 也无 owner（但校验不通过不提交）
    FormState n = validForm("need");
    n.owner.clear();
    formValidate(n);
    DOCTEST_CHECK(n.ownerError);
    return true;
})

REGISTER_TEST(ut_form_07, "UT-FORM-07 四项全错按序 池种→标题→优先级→负责人", {
    FormState f;
    formValidate(f);
    DOCTEST_CHECK_EQ(f.focusedField, std::string("pool"));
    DOCTEST_CHECK(f.poolError && f.titleError && f.priorityError && f.ownerError);
    // 逐项修好后首错顺延
    f.pool = "need";
    formValidate(f);
    DOCTEST_CHECK_EQ(f.focusedField, std::string("title"));
    f.title = "t";
    formValidate(f);
    DOCTEST_CHECK_EQ(f.focusedField, std::string("priority"));
    f.priority = "P0";
    formValidate(f);
    DOCTEST_CHECK_EQ(f.focusedField, std::string("owner"));
    f.owner = "alice";
    formValidate(f);
    DOCTEST_CHECK(f.validationPassed);
    DOCTEST_CHECK(f.focusedField.empty());
    return true;
})

REGISTER_TEST(ut_form_08, "UT-FORM-08 本地校验失败不发工具调用", {
    FormHarness h("f08");
    auto page = h.readyPage();
    page->openDialog();
    page->submitForm();  // 空表单
    DOCTEST_CHECK_EQ(h.addCalls.load(), 0);
    DOCTEST_CHECK(page->dialogOpen());
    return true;
})

REGISTER_TEST(ut_form_09, "UT-FORM-09 current=当前 → 绿条显示迭代名", {
    const auto bar = iterBarFromPayload(iterPayload(
        "{\"ok\":true,\"current\":{\"name\":\"2026-12 终端修复\",\"state\":\"当前\",\"end_at\":\"\"},\"rows\":[]}"));
    DOCTEST_CHECK(bar.kind == IterBarKind::GreenCurrent);
    DOCTEST_CHECK(bar.text.find("2026-12 终端修复") != std::string::npos);
    return true;
})

REGISTER_TEST(ut_form_10, "UT-FORM-10 current=null → 橙条无迭代名", {
    const auto bar = iterBarFromPayload(iterPayload("{\"ok\":true,\"current\":null,\"rows\":[]}"));
    DOCTEST_CHECK(bar.kind == IterBarKind::OrangeNoCurrent);
    DOCTEST_CHECK(bar.text.find("没有可用的迭代") != std::string::npos);
    return true;
})

REGISTER_TEST(ut_form_11, "UT-FORM-11 过期迭代 → 橙条带名与结束日", {
    const auto bar = iterBarFromPayload(iterPayload(
        "{\"ok\":true,\"current\":{\"name\":\"2025-11 旧迭代\",\"state\":\"已过期\",\"end_at\":\"2025-11-30\"},\"rows\":[]}"));
    DOCTEST_CHECK(bar.kind == IterBarKind::OrangeExpired);
    DOCTEST_CHECK(bar.text.find("2025-11 旧迭代") != std::string::npos);
    DOCTEST_CHECK(bar.text.find("2025-11-30") != std::string::npos);
    // 未开始态并入橙条（判据统一）
    const auto bar2 = iterBarFromPayload(iterPayload(
        "{\"ok\":true,\"current\":{\"name\":\"2027-01 未开始\",\"state\":\"未开始\",\"end_at\":\"2027-01-31\"},\"rows\":[]}"));
    DOCTEST_CHECK(bar2.kind == IterBarKind::OrangeExpired);
    return true;
})

REGISTER_TEST(ut_form_14, "UT-FORM-14 temp 切回 need 负责人恢复必填", {
    FormState f = validForm("need");
    f.owner.clear();
    formSetPool(f, "temp");
    DOCTEST_CHECK_FALSE(formOwnerRequired(f.pool));
    formValidate(f);
    DOCTEST_CHECK(f.validationPassed);
    DOCTEST_CHECK_FALSE(f.ownerError);
    formSetPool(f, "need");
    DOCTEST_CHECK(formOwnerRequired(f.pool));
    formValidate(f);
    DOCTEST_CHECK_FALSE(f.validationPassed);
    DOCTEST_CHECK(f.ownerError);
    return true;
})

REGISTER_TEST(ut_form_15, "UT-FORM-15 成功链路：关弹窗+轻提示+直达详情+warning", {
    FormHarness h("f15");
    h.iterPayloadStr = "{\"ok\":true,\"current\":{\"name\":\"2026-12 测试迭代\",\"state\":\"当前\",\"end_at\":\"\"},\"rows\":[{\"name\":\"2026-12 测试迭代\"}]}";
    h.addPayloadStr = "{\"ok\":true,\"id\":42,\"warning\":\"同迭代有他人进行中\"}";
    auto page = h.readyPage();
    fillValidViaApi(*page, "need");
    page->submitForm();
    DOCTEST_CHECK_EQ(h.addCalls.load(), 1);
    DOCTEST_CHECK_FALSE(page->dialogOpen());
    DOCTEST_CHECK_EQ(page->toastText(), std::string("已新增 #42"));
    DOCTEST_CHECK(page->hasPageWarning());
    DOCTEST_CHECK_EQ(page->pageWarning(), std::string("同迭代有他人进行中"));
    DOCTEST_CHECK_EQ(h.traceCalls.load(), 1);
    DOCTEST_CHECK(h.traceArgs.back().find("\"id\":42") != std::string::npos);
    DOCTEST_CHECK(h.traceArgs.back().find("\"events_limit\":0") != std::string::npos);
    return true;
})

REGISTER_TEST(ut_form_16, "UT-FORM-16 失败保留输入，改输入再提交成功刷新结果", {
    FormHarness h("f16");
    h.addRawLine = "{\"ok\":false,\"code\":\"ITERATION_REQUIRED\",\"error\":\"no iter\"}";
    auto page = h.readyPage();
    fillValidViaApi(*page, "need");
    page->submitForm();
    DOCTEST_CHECK(page->dialogOpen());
    DOCTEST_CHECK(page->hasFormError());
    DOCTEST_CHECK_EQ(page->formError().action, std::string("刷新迭代"));
    DOCTEST_CHECK_EQ(page->formState().title, std::string("新增测试条目"));
    // 过期态同样映射 [刷新迭代] 且主句含迭代名/结束日
    h.iterPayloadStr = "{\"ok\":true,\"current\":{\"name\":\"2025-11 旧迭代\",\"state\":\"已过期\",\"end_at\":\"2025-11-30\"},\"rows\":[]}";
    page->refreshAll();
    page->onFormTitleChange("改后的标题");
    h.addRawLine = "{\"ok\":false,\"code\":\"ITERATION_EXPIRED\",\"error\":\"expired\"}";
    page->submitForm();
    DOCTEST_CHECK_EQ(page->formError().action, std::string("刷新迭代"));
    DOCTEST_CHECK(page->formError().primary.find("2025-11 旧迭代") != std::string::npos);
    DOCTEST_CHECK(page->formError().primary.find("2025-11-30") != std::string::npos);
    // 改输入后重试成功
    h.addRawLine.clear();
    h.addPayloadStr = "{\"ok\":true,\"id\":7}";
    page->onFormTitleChange("改后的标题");
    page->submitForm();
    DOCTEST_CHECK_FALSE(page->hasFormError());
    DOCTEST_CHECK_FALSE(page->dialogOpen());
    DOCTEST_CHECK_EQ(page->toastText(), std::string("已新增 #7"));
    return true;
})

REGISTER_TEST(ut_form_17, "UT-FORM-17 提交在途表单全禁（submitting=true）", {
    FormHarness h("f17");
    h.holdAdd = true;
    auto page = h.readyPage(false);
    fillValidViaApi(*page, "need");
    page->submitForm();
    {
        std::unique_lock<std::mutex> lk(h.mu);
        h.cv.wait_for(lk, std::chrono::seconds(2), [&] { return h.addEntered; });
    }
    DOCTEST_CHECK(page->formState().submitting);
    // 在途中改字段无效
    page->onFormTitleChange("试图改动");
    DOCTEST_CHECK_EQ(page->formState().title, std::string("新增测试条目"));
    {
        std::lock_guard<std::mutex> lk(h.mu);
        h.addReleased = true;
    }
    h.cv.notify_all();
    return true;
})

REGISTER_TEST(ut_form_18, "UT-FORM-18 多行详情：换行原样提交且必填校验不回归", {
    FormState f = validForm();
    f.detail = "第一行\n第二行\n\n第四行";
    formValidate(f);
    DOCTEST_CHECK(f.validationPassed);
    const auto ser = platform::json::stringify(formPoolAddArgs(f));
    DOCTEST_REQUIRE(ser.isOk());
    DOCTEST_CHECK(ser.value().find("\\n") != std::string::npos);
    DOCTEST_CHECK(ser.value().find('\n') == std::string::npos);
    const auto parsed = platform::json::parse(ser.value());
    DOCTEST_REQUIRE(parsed.isOk());
    DOCTEST_CHECK_EQ(platform::json::getIfString(parsed.value().asObject(), "detail").value_or(""),
                     std::string("第一行\n第二行\n\n第四行"));
    // 多行详情不顶替必填校验，首错仍按字段序
    FormState bad = validForm();
    bad.title.clear();
    bad.detail = "多行\n详情";
    formValidate(bad);
    DOCTEST_CHECK_FALSE(bad.validationPassed);
    DOCTEST_CHECK(bad.titleError);
    DOCTEST_CHECK_EQ(bad.focusedField, std::string("title"));
    // 空详情合法（可选字段）
    FormState empty = validForm();
    empty.detail.clear();
    formValidate(empty);
    DOCTEST_CHECK(empty.validationPassed);
    return true;
})

REGISTER_TEST(ut_form_19, "UT-FORM-19 新增弹窗详情多行回路：回填保留换行并提交", {
    FormHarness h("f19");
    auto page = h.readyPage();
    fillValidViaApi(*page, "need");
    page->onFormDetailChange("第一行\n第二行");
    DOCTEST_CHECK_EQ(page->formState().detail, std::string("第一行\n第二行"));
    page->submitForm();
    DOCTEST_CHECK_EQ(h.addCalls.load(), 1);
    DOCTEST_CHECK_FALSE(page->dialogOpen());
    return true;
})