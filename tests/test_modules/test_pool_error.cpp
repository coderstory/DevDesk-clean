// 组 3 错误映射全表 UT-ERR-01..24（纯函数 mapError）。
#include "doctest.h"

#include "module_pool/pool_tool_client.h"

#include <string>

using namespace module::pool;

namespace {
bool contains(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }
} // namespace

REGISTER_TEST(ut_err_01, "UT-ERR-01 本地目录不存在", {
    const auto v = mapError(ErrorCategory::LocalDirMissing, ErrorScene::FirstOpen);
    DOCTEST_CHECK(v.key == ErrorKey::LocalDirMissing);
    DOCTEST_CHECK(contains(v.prdAnchor, "§7.4 目录不存在"));
    DOCTEST_CHECK_EQ(std::string(v.carrier), std::string("emptyErrorBar"));
    DOCTEST_CHECK_EQ(std::string(v.action), std::string("重新选择"));
    return true;
})

REGISTER_TEST(ut_err_02, "UT-ERR-02 无池库文件", {
    const auto v = mapError(ErrorCategory::LocalDbMissing, ErrorScene::FirstOpen);
    DOCTEST_CHECK(v.key == ErrorKey::LocalDbMissing);
    DOCTEST_CHECK(contains(v.prdAnchor, "§7.4 无池库文件"));
    DOCTEST_CHECK_EQ(std::string(v.action), std::string("重新选择"));
    return true;
})

REGISTER_TEST(ut_err_03, "UT-ERR-03 无权限读取", {
    const auto v = mapError(ErrorCategory::LocalNoPermission, ErrorScene::FirstOpen);
    DOCTEST_CHECK(v.key == ErrorKey::LocalNoPermission);
    DOCTEST_CHECK(contains(v.prdAnchor, "§7.4 无权限读取"));
    DOCTEST_CHECK_EQ(std::string(v.action), std::string("重新选择"));
    return true;
})

REGISTER_TEST(ut_err_04, "UT-ERR-04 PythonMissing 首开 vs 已打开刷新", {
    ErrorParams p;
    p.projectName = "A";
    const auto first = mapError(ErrorCategory::PythonMissing, ErrorScene::FirstOpen, p);
    DOCTEST_CHECK(first.key == ErrorKey::FirstOpenFailed);
    DOCTEST_CHECK(contains(first.prdAnchor, "§7.4 首次打开/恢复失败"));
    DOCTEST_CHECK_EQ(std::string(first.action), std::string("重试"));
    DOCTEST_CHECK(contains(first.primary, "无法打开 A："));
    const auto opened = mapError(ErrorCategory::PythonMissing, ErrorScene::OpenedRefresh, p);
    DOCTEST_CHECK(opened.key == ErrorKey::PythonMissing);
    DOCTEST_CHECK(contains(opened.prdAnchor, "§7.2 工具降级 · python 缺失"));
    DOCTEST_CHECK_EQ(std::string(opened.carrier), std::string("pageErrorBar"));
    DOCTEST_CHECK_EQ(std::string(opened.action), std::string("重试"));
    return true;
})

REGISTER_TEST(ut_err_05, "UT-ERR-05 ToolMissing 首开 vs 已打开刷新", {
    ErrorParams p;
    p.projectName = "A";
    p.diagnostic = "查找路径：/home/.omp/plugins";
    const auto first = mapError(ErrorCategory::PluginToolMissing, ErrorScene::FirstOpen, p);
    DOCTEST_CHECK(first.key == ErrorKey::FirstOpenFailed);
    DOCTEST_CHECK(contains(first.prdAnchor, "§7.4 首次打开/恢复失败"));
    const auto opened = mapError(ErrorCategory::PluginToolMissing, ErrorScene::OpenedRefresh, p);
    DOCTEST_CHECK(opened.key == ErrorKey::PluginToolMissing);
    DOCTEST_CHECK(contains(opened.prdAnchor, "§7.2 工具降级 · 插件工具缺失"));
    DOCTEST_CHECK_EQ(std::string(opened.action), std::string("重试"));
    return true;
})

REGISTER_TEST(ut_err_06, "UT-ERR-06 ProbeTimeout 首开 vs 已打开刷新", {
    ErrorParams p;
    p.projectName = "A";
    const auto first = mapError(ErrorCategory::ProbeTimeout, ErrorScene::FirstOpen, p);
    DOCTEST_CHECK(first.key == ErrorKey::FirstOpenFailed);
    const auto opened = mapError(ErrorCategory::ProbeTimeout, ErrorScene::OpenedRefresh, p);
    DOCTEST_CHECK(opened.key == ErrorKey::ProbeTimeout);
    DOCTEST_CHECK(contains(opened.prdAnchor, "§7.2 工具降级 · 启动或探测超时"));
    DOCTEST_CHECK_EQ(std::string(opened.action), std::string("重试"));
    return true;
})

REGISTER_TEST(ut_err_07, "UT-ERR-07 已打开读 unable to open → 池库缺失降级", {
    const auto v = mapError(ErrorCategory::DbMissingDegraded, ErrorScene::OpenedRead);
    DOCTEST_CHECK(v.key == ErrorKey::DbMissingDegraded);
    DOCTEST_CHECK(contains(v.prdAnchor, "§7.2 工具降级 · 池库缺失"));
    DOCTEST_CHECK_EQ(std::string(v.carrier), std::string("pageErrorBar"));
    DOCTEST_CHECK_EQ(std::string(v.action), std::string("重试"));
    return true;
})

REGISTER_TEST(ut_err_08, "UT-ERR-08 DB_NOT_INITIALIZED", {
    const auto v = mapError(ErrorCategory::DbNotInitialized, ErrorScene::FirstOpen);
    DOCTEST_CHECK(v.key == ErrorKey::DbNotInitialized);
    DOCTEST_CHECK(contains(v.prdAnchor, "§7.4 DB_NOT_INITIALIZED"));
    DOCTEST_CHECK_EQ(std::string(v.action), std::string("重新选择"));
    DOCTEST_CHECK(contains(v.guide, "不迁移"));
    return true;
})

REGISTER_TEST(ut_err_09, "UT-ERR-09 DB_VERSION_MISMATCH", {
    const auto v = mapError(ErrorCategory::DbVersionMismatch, ErrorScene::FirstOpen);
    DOCTEST_CHECK(v.key == ErrorKey::DbVersionMismatch);
    DOCTEST_CHECK(contains(v.prdAnchor, "§7.4 DB_VERSION_MISMATCH"));
    DOCTEST_CHECK_EQ(std::string(v.action), std::string("重新选择"));
    return true;
})

REGISTER_TEST(ut_err_10, "UT-ERR-10 DB_TOO_OLD", {
    const auto v = mapError(ErrorCategory::DbTooOld, ErrorScene::FirstOpen);
    DOCTEST_CHECK(v.key == ErrorKey::DbTooOld);
    DOCTEST_CHECK(contains(v.prdAnchor, "§7.4 DB_TOO_OLD"));
    DOCTEST_CHECK_EQ(std::string(v.action), std::string("重新选择"));
    return true;
})

REGISTER_TEST(ut_err_11, "UT-ERR-11 DB_NEWER_THAN_PLUGIN", {
    const auto v = mapError(ErrorCategory::DbNewerThanPlugin, ErrorScene::FirstOpen);
    DOCTEST_CHECK(v.key == ErrorKey::DbNewerThanPlugin);
    DOCTEST_CHECK(contains(v.prdAnchor, "§7.4 DB_NEWER_THAN_PLUGIN"));
    DOCTEST_CHECK_EQ(std::string(v.action), std::string("重新选择"));
    return true;
})

REGISTER_TEST(ut_err_12, "UT-ERR-12 运行中读超时（已打开保留内容）", {
    const auto v = mapError(ErrorCategory::ReadTimeout, ErrorScene::OpenedRead);
    DOCTEST_CHECK(v.key == ErrorKey::ReadTimeout);
    DOCTEST_CHECK(contains(v.prdAnchor, "§7.4 运行中读取超时"));
    DOCTEST_CHECK_EQ(std::string(v.carrier), std::string("pageErrorBar"));
    DOCTEST_CHECK_EQ(v.primary, std::string("读取超时，请重试"));
    DOCTEST_CHECK_EQ(std::string(v.action), std::string("重试"));
    return true;
})

REGISTER_TEST(ut_err_13, "UT-ERR-13 首开首个 iteration_list 超时", {
    const auto v = mapError(ErrorCategory::ReadTimeout, ErrorScene::FirstOpen);
    DOCTEST_CHECK(v.key == ErrorKey::ReadTimeout);
    DOCTEST_CHECK_EQ(v.primary, std::string("读取超时，请重试"));
    DOCTEST_CHECK_EQ(std::string(v.action), std::string("重试"));
    DOCTEST_CHECK(v.key != ErrorKey::DbMissingDegraded);
    return true;
})

REGISTER_TEST(ut_err_14, "UT-ERR-14 写超时（10 秒）", {
    const auto v = mapError(ErrorCategory::WriteTimeout, ErrorScene::Write);
    DOCTEST_CHECK(v.key == ErrorKey::WriteTimeout);
    DOCTEST_CHECK(contains(v.prdAnchor, "§7.3 写入超时"));
    DOCTEST_CHECK_EQ(std::string(v.carrier), std::string("formErrorBar"));
    DOCTEST_CHECK_EQ(std::string(v.action), std::string("刷新"));
    DOCTEST_CHECK(contains(v.primary, "写入超时（10 秒），结果未知"));
    DOCTEST_CHECK(contains(v.guide, "不自动重试"));
    return true;
})

REGISTER_TEST(ut_err_15, "UT-ERR-15 写 readonly database", {
    ErrorParams p;
    p.raw = "sqlite3.OperationalError: attempt to write a readonly database";
    const auto v = mapError(ErrorCategory::ReadonlyRejected, ErrorScene::Write, p);
    DOCTEST_CHECK(v.key == ErrorKey::ReadonlyRejected);
    DOCTEST_CHECK(contains(v.prdAnchor, "§7.3 只读拒绝"));
    DOCTEST_CHECK_EQ(std::string(v.action), std::string(""));
    DOCTEST_CHECK(v.closeable);
    DOCTEST_CHECK_EQ(v.primary, std::string("这个项目的池库当前不可写。"));
    DOCTEST_CHECK_EQ(v.guide, p.raw);
    return true;
})

REGISTER_TEST(ut_err_16, "UT-ERR-16 写 unable to open 且本地读正常 → 只读拒绝", {
    const auto v = mapError(ErrorCategory::ReadonlyRejected, ErrorScene::Write);
    DOCTEST_CHECK(v.key == ErrorKey::ReadonlyRejected);
    return true;
})

REGISTER_TEST(ut_err_17, "UT-ERR-17 ITERATION_REQUIRED", {
    const auto v = mapError(ErrorCategory::IterationRequired, ErrorScene::Write);
    DOCTEST_CHECK(v.key == ErrorKey::IterationRequired);
    DOCTEST_CHECK(contains(v.prdAnchor, "§7.1 ITERATION_REQUIRED"));
    DOCTEST_CHECK_EQ(std::string(v.carrier), std::string("formErrorBar"));
    DOCTEST_CHECK_EQ(std::string(v.action), std::string("刷新迭代"));
    return true;
})

REGISTER_TEST(ut_err_18, "UT-ERR-18 ITERATION_EXPIRED 带迭代名与结束日", {
    ErrorParams p;
    p.iterationName = "2026-12 终端修复";
    p.iterationEnd = "2026-12-31";
    const auto v = mapError(ErrorCategory::IterationExpired, ErrorScene::Write, p);
    DOCTEST_CHECK(v.key == ErrorKey::IterationExpired);
    DOCTEST_CHECK(contains(v.prdAnchor, "§7.1 ITERATION_EXPIRED"));
    DOCTEST_CHECK(contains(v.primary, "2026-12 终端修复"));
    DOCTEST_CHECK(contains(v.primary, "2026-12-31"));
    DOCTEST_CHECK_EQ(std::string(v.action), std::string("刷新迭代"));
    return true;
})

REGISTER_TEST(ut_err_19, "UT-ERR-19 切换失败", {
    ErrorParams p;
    p.targetName = "B 项目";
    p.raw = "目录不存在";
    const auto v = mapError(ErrorCategory::LocalDirMissing, ErrorScene::Switch, p);
    DOCTEST_CHECK(v.key == ErrorKey::SwitchFailed);
    DOCTEST_CHECK(contains(v.prdAnchor, "§7.4 切换失败"));
    DOCTEST_CHECK_EQ(std::string(v.carrier), std::string("pageErrorBar"));
    DOCTEST_CHECK_EQ(std::string(v.action), std::string("重试"));
    DOCTEST_CHECK_EQ(std::string(v.secondaryAction), std::string("取消"));
    DOCTEST_CHECK_EQ(v.primary, std::string("切换到 B 项目 失败：目录不存在"));
    DOCTEST_CHECK(contains(v.guide, "不更新上次项目记录"));
    return true;
})

REGISTER_TEST(ut_err_20, "UT-ERR-20 首次打开/恢复失败（探测/进程/协议三类）", {
    ErrorParams probe;
    probe.projectName = "A";
    const auto v1 = mapError(ErrorCategory::ProbeTimeout, ErrorScene::FirstOpen, probe);
    DOCTEST_CHECK(v1.key == ErrorKey::FirstOpenFailed);
    DOCTEST_CHECK(contains(v1.prdAnchor, "§7.4 首次打开/恢复失败"));
    DOCTEST_CHECK(contains(v1.primary, "无法打开 A："));
    DOCTEST_CHECK_EQ(std::string(v1.action), std::string("重试"));

    ErrorParams proc;
    proc.projectName = "A";
    proc.diagnostic = "python 退出码 1";
    const auto v2 = mapError(ErrorCategory::ProcessError, ErrorScene::FirstOpen, proc);
    DOCTEST_CHECK(v2.key == ErrorKey::FirstOpenFailed);
    DOCTEST_CHECK(contains(v2.primary, "无法打开 A："));
    DOCTEST_CHECK(contains(v2.primary, "python 退出码 1"));

    ErrorParams proto;
    proto.projectName = "A";
    proto.diagnostic = "无 id=2 响应";
    const auto v3 = mapError(ErrorCategory::ProtocolError, ErrorScene::FirstOpen, proto);
    DOCTEST_CHECK(v3.key == ErrorKey::FirstOpenFailed);
    DOCTEST_CHECK(contains(v3.primary, "无 id=2 响应"));
    return true;
})

REGISTER_TEST(ut_err_21, "UT-ERR-21 刷新失败（已打开非探测）", {
    ErrorParams p;
    p.diagnostic = "boom";
    const auto v = mapError(ErrorCategory::ReadTimeout, ErrorScene::RefreshFailed, p);
    DOCTEST_CHECK(v.key == ErrorKey::RefreshFailed);
    DOCTEST_CHECK(contains(v.prdAnchor, "§7.4 刷新失败"));
    DOCTEST_CHECK_EQ(std::string(v.carrier), std::string("pageErrorBar"));
    DOCTEST_CHECK(contains(v.primary, "刷新失败："));
    DOCTEST_CHECK_EQ(std::string(v.action), std::string("重试"));
    return true;
})

REGISTER_TEST(ut_err_22, "UT-ERR-22 条目不存在或已删除（id=42）", {
    ErrorParams p;
    p.needId = 42;
    const auto v = mapError(ErrorCategory::ToolResultError, ErrorScene::IdDirect, p);
    DOCTEST_CHECK(v.key == ErrorKey::EntryNotFound);
    DOCTEST_CHECK(contains(v.prdAnchor, "§7.4 条目不存在或已删除"));
    DOCTEST_CHECK_EQ(std::string(v.carrier), std::string("detailError"));
    DOCTEST_CHECK_EQ(v.primary, std::string("读取失败：条目 #42 不存在或已删除"));
    DOCTEST_CHECK_EQ(std::string(v.action), std::string("返回"));
    return true;
})

REGISTER_TEST(ut_err_23, "UT-ERR-23 其它读错误（工具原文透出）", {
    ErrorParams p;
    p.raw = "boom";
    for (auto cat : {ErrorCategory::ToolResultError, ErrorCategory::ProcessError,
                     ErrorCategory::ProtocolError}) {
        const auto v = mapError(cat, ErrorScene::OpenedRead, p);
        DOCTEST_CHECK(v.key == ErrorKey::OtherRead);
        DOCTEST_CHECK(contains(v.prdAnchor, "§7.4 列表/详情其它读错误"));
        DOCTEST_CHECK_EQ(std::string(v.action), std::string("重试"));
        DOCTEST_CHECK(contains(v.primary, "boom"));
    }
    return true;
})

REGISTER_TEST(ut_err_24, "UT-ERR-24 其它写错误（工具原文透出）", {
    ErrorParams p;
    p.raw = "bad x";
    for (auto cat : {ErrorCategory::ToolResultError, ErrorCategory::ProcessError,
                     ErrorCategory::ProtocolError}) {
        const auto v = mapError(cat, ErrorScene::Write, p);
        DOCTEST_CHECK(v.key == ErrorKey::OtherWrite);
        DOCTEST_CHECK(contains(v.prdAnchor, "§7.1 兜底"));
        DOCTEST_CHECK_EQ(std::string(v.carrier), std::string("formErrorBar"));
        DOCTEST_CHECK_EQ(std::string(v.action), std::string(""));
        DOCTEST_CHECK(v.closeable);
        DOCTEST_CHECK(contains(v.primary, "bad x"));
    }
    return true;
})