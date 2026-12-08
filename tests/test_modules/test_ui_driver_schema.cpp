// 债-18 UI 驱动入口：driver_schema.h 无头单测（正例 + 负例矩阵）。
// 只 include 底层头（零 probe_harness 依赖——probe_harness 拖 png.h / GL loader /
// GLFW 窗口设施，本目标链接集没有 PNG 目标，混编排头即编译失败）。
#include "doctest.h"
#include "ui_driver/driver_schema.h"

#include "platform/json.h"

using namespace ui_drive;

namespace {

// 走完 parse 且成功取值；失败时把错误文案塞进 err 供断言
bool parseOk(const std::string& text, Scene* out, std::string* err = nullptr) {
    auto r = parseScene(text);
    if (r.isOk()) {
        if (out) *out = std::move(r.value());
        return true;
    }
    if (err) *err = r.errorMessage();
    std::cerr << "[uidrv/schema] parse 失败: " << r.errorMessage() << "\n";
    return false;
}

} // namespace

REGISTER_TEST(uiDriverSchemaPositiveFullScene, "uidrv/schema: 全字段正例解析", {
    const std::string text = R"({
        "version": 1,
        "settings": {
            "defaultWaitTimeoutMs": 2500,
            "failureStrategy": "keep-going",
            "window": {"width": 800, "height": 600},
            "seed": {"config": {"app.": {"enabledModules": ["todo"]}}}
        },
        "steps": [
            {"type": "click", "id": "todo.btn.add", "button": "left",
             "force": false, "readback": true, "_comment": "新建任务"},
            {"type": "type", "text": "缴费", "id": "app.input"},
            {"type": "key", "name": "Ctrl+S", "id": "app.input"},
            {"type": "scroll", "dx": 0, "dy": -3, "id": "todo.root"},
            {"type": "drag", "from": "a", "to": "b", "steps": 6},
            {"type": "wait", "until": "exists", "id": "todo.item.x", "timeoutMs": 900},
            {"type": "wait", "until": "text", "op": "equals", "text": "缴费"},
            {"type": "wait", "ms": 400},
            {"type": "assert", "check": "text", "id": "todo.h1", "op": "contains", "text": "任务"},
            {"type": "assert", "check": "geometry", "id": "todo.root", "op": "within-window"},
            {"type": "screenshot", "path": "out.png"},
            {"type": "dump", "path": "ids.txt"}
        ]
    })";
    Scene scene;
    if (!parseOk(text, &scene)) return false;
    DOCTEST_CHECK_EQ(scene.settings.defaultWaitTimeoutMs, 2500);
    DOCTEST_CHECK(scene.settings.keepGoing);
    DOCTEST_CHECK_EQ(scene.settings.windowWidth, 800);
    DOCTEST_CHECK_EQ(scene.settings.windowHeight, 600);
    DOCTEST_CHECK_EQ(scene.settings.seedConfigs.size(), std::size_t(1));
    DOCTEST_CHECK_EQ(scene.settings.seedConfigs[0].first, std::string("app."));
    DOCTEST_CHECK(scene.settings.seedConfigs[0].second.find("enabledModules") != std::string::npos);
    DOCTEST_CHECK_EQ(scene.steps.size(), std::size_t(12));
    DOCTEST_CHECK_EQ(scene.steps[0].type, std::string("click"));
    DOCTEST_CHECK_EQ(scene.steps[0].id, std::string("todo.btn.add"));
    DOCTEST_CHECK_EQ(scene.steps[0].button, std::string("left"));
    DOCTEST_CHECK_FALSE(scene.steps[0].force);
    DOCTEST_CHECK(scene.steps[0].readback);
    DOCTEST_CHECK_EQ(scene.steps[0].comment, std::string("新建任务"));
    DOCTEST_CHECK_EQ(scene.steps[2].keyName, std::string("Ctrl+S"));
    // need242：type/key 的 id = 注入前聚焦目标（终端页捕获层必需）
    DOCTEST_CHECK_EQ(scene.steps[1].id, std::string("app.input"));
    DOCTEST_CHECK_EQ(scene.steps[2].id, std::string("app.input"));
    DOCTEST_CHECK_EQ(scene.steps[5].timeoutMs, 900);
    DOCTEST_CHECK_EQ(scene.steps[7].ms, 400);
    DOCTEST_CHECK_EQ(scene.steps[9].op, std::string("within-window"));
    return true;
})

REGISTER_TEST(uiDriverSchemaDefaults, "uidrv/schema: 缺省值（settings 省略 / op 省略 contains）", {
    Scene scene;
    if (!parseOk(R"({"version":1,"steps":[{"type":"assert","check":"text","text":"x"}]})", &scene))
        return false;
    DOCTEST_CHECK_EQ(scene.settings.defaultWaitTimeoutMs, 5000);
    DOCTEST_CHECK_FALSE(scene.settings.keepGoing);
    DOCTEST_CHECK_EQ(scene.settings.windowWidth, 1200);
    DOCTEST_CHECK_EQ(scene.steps[0].op, std::string());  // op 省略 = contains（F-03）
    // wait 存在类缺省 timeoutMs=0（执行期用 settings 默认）
    Scene waitScene;
    if (!parseOk(R"({"version":1,"steps":[{"type":"wait","until":"exists","id":"a"}]})", &waitScene))
        return false;
    DOCTEST_CHECK_EQ(waitScene.steps[0].timeoutMs, 0);
    return true;
})

// 解析拒绝矩阵：每条 = 一段非法场景 JSON + 期望错误文案须含的子串（空 = 不查文案）。
// 原 missing/wrong version、未知顶层键/步骤 type、0 步、字段类型错/缺字段/互斥、
// 白名单 7 条同形用例合并；每行判据原样保留。
REGISTER_TEST(uiDriverSchemaRejectMatrix,
              "uidrv/schema: 非法场景拒绝矩阵（版本/键/类型/互斥/白名单/空步骤）", {
    struct Row {
        const char* json;
        const char* mustContain1;
        const char* mustContain2;
    };
    const Row rows[] = {
        {R"({"steps":[{"type":"wait","ms":100}]})", "version", nullptr},
        {R"({"version":2,"steps":[{"type":"wait","ms":100}]})", "仅支持 1", nullptr},
        {R"({"version":1,"step":[1],"steps":[{"type":"wait","ms":50}]})", "step", "steps"},
        {R"({"version":1,"steps":[{"type":"clicks","id":"a"}]})", "clicks", "click"},
        {R"({"version":1,"steps":[]})", "场景无步骤", nullptr},
        {R"({"version":1,"steps":[{"type":3}]})", "type", nullptr},
        {R"({"version":1,"steps":[{"type":"click"}]})", "id", nullptr},
        {R"({"version":1,"steps":[{"type":"click","id":"a","point":[1,2]}]})", "互斥", nullptr},
        {R"({"version":1,"steps":[{"type":"click","point":[1]}]})", nullptr, nullptr},
        {R"({"version":1,"steps":[{"type":"assert","check":"size"}]})", "exists", nullptr},
        {R"({"version":1,"steps":[{"type":"key","name":"Ente"}]})", "Enter", nullptr},
        {R"({"version":1,"steps":[{"type":"wait"}]})", nullptr, nullptr},
        {R"({"version":1,"steps":[{"type":"click","id":"a","text":"b"}]})", "text", nullptr},
    };
    for (const Row& row : rows) {
        std::string err;
        DOCTEST_REQUIRE(!parseOk(row.json, nullptr, &err));
        if (row.mustContain1) {
            DOCTEST_CHECK_MESSAGE(err.find(row.mustContain1) != std::string::npos,
                                  row.json);
        }
        if (row.mustContain2) {
            DOCTEST_CHECK_MESSAGE(err.find(row.mustContain2) != std::string::npos,
                                  row.json);
        }
    }
    return true;
})

REGISTER_TEST(uiDriverSchemaParseErrorLine, "uidrv/schema: 坏 JSON 报行号（platform::json ParseDiag 透出）", {
    // 第 2 行是坏点（bytePos 落在第一行换行之后）
    const std::string text = "{\n  \"version\": 1,\n  \"steps\": [BAD}\n}";
    std::string err;
    DOCTEST_CHECK_FALSE(parseOk(text, nullptr, &err));
    DOCTEST_CHECK(err.find("第 3 行") != std::string::npos);
    DOCTEST_CHECK(err.find("yyjson:") != std::string::npos);
    // ParseDiag 直接断言（bytePos / msg 非零非空）
    platform::json::ParseDiag diag;
    auto r = platform::json::parse(text, &diag);
    DOCTEST_CHECK(r.isFail());
    DOCTEST_CHECK(diag.bytePos > 0);
    DOCTEST_CHECK_FALSE(diag.msg.empty());
    // 单参 parse 委托后行为不变（同样失败，Result 链文案与旧口径一致）
    auto r2 = platform::json::parse(text);
    DOCTEST_CHECK(r2.isFail());
    DOCTEST_CHECK(r2.errorMessage().find("JSON 解析失败") != std::string::npos);
    return true;
})

REGISTER_TEST(uiDriverSchemaLoadMissingFile, "uidrv/schema: 文件不存在退出码 2 档错误", {
    auto r = loadSceneFile("/nonexistent/uidrv-scene-absent.json");
    DOCTEST_CHECK(r.isFail());
    DOCTEST_CHECK(r.errorMessage().find("场景文件不存在") != std::string::npos);
    return true;
})

REGISTER_TEST(uiDriverSchemaWaitSkipExitAndNonEmpty, "uidrv/schema: wait.skipExit=77 与 op=nonempty（宿主限制跳过语义）", {
    // 正例：nonempty 无需 text；skipExit=77 合法
    Scene okScene;
    if (!parseOk(R"({"version":1,"steps":[
        {"type":"wait","until":"text","op":"nonempty","timeoutMs":60000,"skipExit":77}
    ]})", &okScene)) return false;
    DOCTEST_CHECK_EQ(okScene.steps[0].skipExit, 77);
    // 负例：skipExit 非 77 值拒绝
    std::string err;
    DOCTEST_CHECK_FALSE(parseOk(R"({"version":1,"steps":[
        {"type":"wait","until":"exists","id":"a","skipExit":1}
    ]})", nullptr, &err));
    DOCTEST_CHECK(err.find("skipExit") != std::string::npos);
    // 负例：skipExit 搭配固定 ms 等待（无超时语义）拒绝
    err.clear();
    DOCTEST_CHECK_FALSE(parseOk(R"({"version":1,"steps":[
        {"type":"wait","ms":400,"skipExit":77}
    ]})", nullptr, &err));
    DOCTEST_CHECK(err.find("until") != std::string::npos);
    // 负例：op=nonempty 之外的未知 op 照旧拒绝
    err.clear();
    DOCTEST_CHECK_FALSE(parseOk(R"({"version":1,"steps":[
        {"type":"wait","until":"text","op":"startswith","text":"x"}
    ]})", nullptr, &err));
    DOCTEST_CHECK(err.find("op") != std::string::npos);
    // contains/equals 缺 text 照旧拒绝（nonempty 是唯一豁免）
    err.clear();
    DOCTEST_CHECK_FALSE(parseOk(R"({"version":1,"steps":[
        {"type":"wait","until":"text"}
    ]})", nullptr, &err));
    DOCTEST_CHECK(err.find("text") != std::string::npos);
    return true;
})

// need319：assert/wait 的 equals + 显式空串（清场判据）放行；缺 text 字段与
// contains 空串仍拦（后者恒真无意义）。
REGISTER_TEST(uiDriverSchemaEmptyEqualsText, "uidrv/schema: equals 空串断言/等待（清场判据）", {
    // 正例：assert equals text="" 定点 → 合法
    Scene scene;
    if (!parseOk(R"({"version":1,"steps":[
        {"type":"assert","check":"text","id":"app.form.field","op":"equals","text":""}
    ]})", &scene)) return false;
    DOCTEST_CHECK_EQ(scene.steps.size(), std::size_t(1));
    DOCTEST_CHECK_EQ(scene.steps[0].op, std::string("equals"));
    DOCTEST_CHECK(scene.steps[0].text.empty());
    // 正例：wait equals text="" 定点 → 合法
    Scene waitScene;
    if (!parseOk(R"({"version":1,"steps":[
        {"type":"wait","until":"text","id":"app.form.field","op":"equals","text":""}
    ]})", &waitScene)) return false;
    DOCTEST_CHECK(waitScene.steps[0].text.empty());

    // 负例①：缺 text 字段照旧拦（显式空串才有意图）
    std::string err;
    DOCTEST_CHECK_FALSE(parseOk(R"({"version":1,"steps":[
        {"type":"assert","check":"text","id":"app.form.field","op":"equals"}
    ]})", nullptr, &err));
    DOCTEST_CHECK(err.find("text") != std::string::npos);
    // 负例②：contains + 空串（恒真）拦
    err.clear();
    DOCTEST_CHECK_FALSE(parseOk(R"({"version":1,"steps":[
        {"type":"assert","check":"text","id":"app.form.field","text":""}
    ]})", nullptr, &err));
    DOCTEST_CHECK(err.find("equals") != std::string::npos);
    // 负例③：空串判据缺 id（全页扫描恒真）拦
    err.clear();
    DOCTEST_CHECK_FALSE(parseOk(R"({"version":1,"steps":[
        {"type":"assert","check":"text","op":"equals","text":""}
    ]})", nullptr, &err));
    DOCTEST_CHECK(err.find("id") != std::string::npos);
    // 负例④：wait 空串判据缺 id 同样拦
    err.clear();
    DOCTEST_CHECK_FALSE(parseOk(R"({"version":1,"steps":[
        {"type":"wait","until":"text","op":"equals","text":""}
    ]})", nullptr, &err));
    DOCTEST_CHECK(err.find("id") != std::string::npos);
    return true;
})
