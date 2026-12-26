#include "pool_tool_client.h"

#include "pool_platform.h"
#include "platform/git/git_paths.h"
#include "platform/terminal_launch.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace module::pool {

namespace {

namespace fs = std::filesystem;
using platform::json::JsonObject;
using platform::json::JsonValue;

constexpr size_t kDiagLimit = 512;
constexpr int kProbeFirstMs = 2000;
constexpr int kProbeRetryMs = 4000;
constexpr int kReadMs = 5000;
constexpr int kWriteMs = 10000;

std::string truncateDiag(const std::string& s) {
    if (s.size() <= kDiagLimit) return s;
    return s.substr(0, kDiagLimit) + "…";
}

std::string reasonFor(ErrorCategory cat, const ErrorParams& p) {
    if (!p.raw.empty()) return p.raw;
    switch (cat) {
        case ErrorCategory::ProcessError:
            return p.diagnostic.empty() ? "进程执行失败" : ("进程错误：" + truncateDiag(p.diagnostic));
        case ErrorCategory::ProtocolError:
            return p.diagnostic.empty() ? "协议错误" : ("协议错误：" + truncateDiag(p.diagnostic));
        case ErrorCategory::PythonMissing:
            return "池工具不可用：没有找到可用的 Python 3.9 及以上运行环境";
        case ErrorCategory::PluginToolMissing:
        case ErrorCategory::ToolStartupFailed:
            return "池工具不可用：插件中缺少池工具文件或版本不匹配";
        case ErrorCategory::ProbeTimeout:
            return "池工具不可用：工具启动或探测超时";
        case ErrorCategory::DbMissingDegraded:
            return "池工具不可用：没有找到这个项目的池库文件";
        case ErrorCategory::ReadTimeout:
            return "读取超时，请重试";
        case ErrorCategory::LocalDirMissing:
            return "找不到这个目录，可能已移动或删除";
        case ErrorCategory::LocalDbMissing:
            return "这个项目还没有池库（未初始化），请先用池工具初始化";
        case ErrorCategory::LocalNoPermission:
            return "没有权限读取这个目录或池库";
        case ErrorCategory::ToolResultError:
            return p.raw.empty() ? p.diagnostic : p.raw;
        default:
            return p.raw.empty() ? p.diagnostic : p.raw;
    }
}

ErrorView makeView(ErrorKey key, const char* anchor, const char* carrier, const char* action,
                   std::string primary, std::string guide, bool closeable = true,
                   const char* secondary = "") {
    ErrorView v;
    v.key = key;
    v.prdAnchor = anchor;
    v.carrier = carrier;
    v.action = action;
    v.secondaryAction = secondary;
    v.primary = std::move(primary);
    v.guide = std::move(guide);
    v.closeable = closeable;
    return v;
}

ErrorView degradedView(ErrorCategory cat, ErrorKey key, const char* anchor, const char* action) {
    // §7.2 工具降级行（主句/引导）
    struct Row {
        const char* main;
        const char* guide;
    };
    Row row{"", ""};
    switch (cat) {
        case ErrorCategory::PythonMissing:
            row = {"池工具不可用：没有找到可用的 Python 3.9 及以上运行环境",
                   "无法读取或新增；请安装 Python 3.9 及以上后重试，最近项目仍可浏览。"};
            break;
        case ErrorCategory::PluginToolMissing:
            row = {"池工具不可用：插件中缺少池工具文件或版本不匹配", "请升级插件后重试。"};
            break;
        case ErrorCategory::DbMissingDegraded:
            row = {"池工具不可用：没有找到这个项目的池库文件",
                   "请先用池工具初始化该项目，再重试。"};
            break;
        case ErrorCategory::ProbeTimeout:
            row = {"池工具不可用：工具启动或探测超时", "可重试；不自动循环重启。"};
            break;
        default:
            break;
    }
    return makeView(key, anchor, "pageErrorBar", action, row.main, row.guide);
}

ErrorView firstOpenView(ErrorCategory cat, const ErrorParams& p) {
    return makeView(ErrorKey::FirstOpenFailed, "PRD §7.4 首次打开/恢复失败", "emptyErrorBar",
                    "重试", "无法打开 " + p.projectName + "：" + reasonFor(cat, p),
                    "最近项目仍可浏览与清理；不更新 lastProjectPath。");
}

} // namespace

ErrorView mapError(ErrorCategory category, ErrorScene scene, const ErrorParams& p) {
    const std::string raw = p.raw.empty() ? p.diagnostic : p.raw;
    if (scene == ErrorScene::Switch) {
        return makeView(ErrorKey::SwitchFailed, "PRD §7.4 切换失败", "pageErrorBar", "重试",
                        "切换到 " + p.targetName + " 失败：" + reasonFor(category, p),
                        "已保留当前项目；不更新上次项目记录。", true, "取消");
    }
    if (scene == ErrorScene::RefreshFailed) {
        return makeView(ErrorKey::RefreshFailed, "PRD §7.4 刷新失败", "pageErrorBar", "重试",
                        "刷新失败：" + reasonFor(category, p), "保留当前已显示内容。");
    }
    switch (category) {
        case ErrorCategory::LocalDirMissing:
            return makeView(ErrorKey::LocalDirMissing, "PRD §7.4 目录不存在", "emptyErrorBar",
                            "重新选择", "找不到这个目录，可能已移动或删除", "重新选一个项目目录。");
        case ErrorCategory::LocalDbMissing:
            return makeView(ErrorKey::LocalDbMissing, "PRD §7.4 无池库文件", "emptyErrorBar",
                            "重新选择", "这个项目还没有池库（未初始化），请先用池工具初始化",
                            "按 `poolDir` 解析后的池目录下未找到 `pool.db`；不迁移。");
        case ErrorCategory::LocalNoPermission:
            return makeView(ErrorKey::LocalNoPermission, "PRD §7.4 无权限读取", "emptyErrorBar",
                            "重新选择", "没有权限读取这个目录或池库",
                            "检查目录与池库文件权限后重选。");
        case ErrorCategory::PythonMissing:
            if (scene == ErrorScene::FirstOpen) return firstOpenView(category, p);
            return degradedView(category, ErrorKey::PythonMissing, "PRD §7.2 工具降级 · python 缺失",
                                "重试");
        case ErrorCategory::PluginToolMissing:
        case ErrorCategory::ToolStartupFailed:
            if (scene == ErrorScene::FirstOpen) return firstOpenView(category, p);
            return degradedView(category, ErrorKey::PluginToolMissing,
                                "PRD §7.2 工具降级 · 插件工具缺失", "重试");
        case ErrorCategory::ProbeTimeout:
            if (scene == ErrorScene::FirstOpen) return firstOpenView(category, p);
            return degradedView(category, ErrorKey::ProbeTimeout,
                                "PRD §7.2 工具降级 · 启动或探测超时", "重试");
        case ErrorCategory::DbMissingDegraded:
            return degradedView(category, ErrorKey::DbMissingDegraded,
                                "PRD §7.2 工具降级 · 池库缺失", "重试");
        case ErrorCategory::ReadTimeout: {
            const char* carrier = scene == ErrorScene::FirstOpen ? "emptyErrorBar" : "pageErrorBar";
            return makeView(ErrorKey::ReadTimeout, "PRD §7.4 运行中读取超时", carrier, "重试",
                            "读取超时，请重试", "保留当前已显示内容与界面状态。");
        }
        case ErrorCategory::WriteTimeout:
            return makeView(ErrorKey::WriteTimeout, "PRD §7.3 写入超时（10 秒）", "formErrorBar",
                            "刷新", "写入超时（10 秒），结果未知",
                            "先点刷新确认是否已写入，再决定是否重试；不自动重试，保留输入，弹窗不关。");
        case ErrorCategory::ReadonlyRejected:
            return makeView(ErrorKey::ReadonlyRejected, "PRD §7.3 只读拒绝", "formErrorBar", "",
                            "这个项目的池库当前不可写。", raw);
        case ErrorCategory::DbNotInitialized:
            return makeView(ErrorKey::DbNotInitialized, "PRD §7.4 DB_NOT_INITIALIZED",
                            "emptyErrorBar", "重新选择",
                            "库文件存在但还没有结构，先用一次写工具或初始化",
                            "不迁移、不展示半截列表。");
        case ErrorCategory::DbVersionMismatch:
            return makeView(ErrorKey::DbVersionMismatch, "PRD §7.4 DB_VERSION_MISMATCH",
                            "emptyErrorBar", "重新选择",
                            "这个项目的池库版本较旧（v1 需升级），请先用池工具升级，本模块不会自动改库",
                            "不迁移、不展示半截列表。");
        case ErrorCategory::DbTooOld:
            return makeView(ErrorKey::DbTooOld, "PRD §7.4 DB_TOO_OLD", "emptyErrorBar", "重新选择",
                            "池库版本过旧，请升级插件或池工具后用池工具升级",
                            "不迁移、不展示半截列表。");
        case ErrorCategory::DbNewerThanPlugin:
            return makeView(ErrorKey::DbNewerThanPlugin, "PRD §7.4 DB_NEWER_THAN_PLUGIN",
                            "emptyErrorBar", "重新选择",
                            "池库版本比当前插件新，请升级插件后再用", "不迁移、不展示半截列表。");
        case ErrorCategory::IterationRequired:
            return makeView(ErrorKey::IterationRequired, "PRD §7.1 ITERATION_REQUIRED", "formErrorBar",
                            "刷新迭代", "这个项目当前没有可用的迭代，暂时不能新增条目。",
                            "请先用池工具新建一个当前迭代，再回来重试。");
        case ErrorCategory::IterationExpired:
            return makeView(ErrorKey::IterationExpired, "PRD §7.1 ITERATION_EXPIRED", "formErrorBar",
                            "刷新迭代",
                            "当前迭代已经过期（" + p.iterationName + "，结束日 " + p.iterationEnd +
                                "）。",
                            "请在池工具里开一个新迭代，或命令行显式允许写入过期迭代（界面不提供该选项）。");
        case ErrorCategory::ProcessError:
        case ErrorCategory::ProtocolError:
        case ErrorCategory::ToolResultError:
        case ErrorCategory::None:
        default:
            break;
    }

    // 按场景落 §7.4/§7.1 兜底或特定行（OpenedRefresh 的四类降级已由前置 switch 覆盖）。
    if (scene == ErrorScene::FirstOpen) {
        return firstOpenView(category, p);
    }
    if (scene == ErrorScene::IdDirect) {
        return makeView(ErrorKey::EntryNotFound, "PRD §7.4 条目不存在或已删除", "detailError",
                        "返回", "读取失败：条目 #" + std::to_string(p.needId) + " 不存在或已删除",
                        "不展示详情与关联、不写缓存。");
    }
    if (scene == ErrorScene::Write) {
        if (category == ErrorCategory::ReadTimeout || category == ErrorCategory::WriteTimeout)
            return mapError(ErrorCategory::WriteTimeout, scene, p);
        if (category == ErrorCategory::ReadonlyRejected)
            return mapError(ErrorCategory::ReadonlyRejected, scene, p);
        if (category == ErrorCategory::DbMissingDegraded)
            return makeView(ErrorKey::OtherWrite, "PRD §7.1 兜底", "formErrorBar", "",
                            "提交失败：" + raw, "原样透出工具原文，不造替身文案。");
        return makeView(ErrorKey::OtherWrite, "PRD §7.1 兜底", "formErrorBar", "",
                        "提交失败：" + (raw.empty() ? std::string("未知错误") : raw),
                        "原样透出工具原文，不造替身文案。");
    }
    // 运行中读 / 其它
    return makeView(ErrorKey::OtherRead, "PRD §7.4 列表/详情其它读错误", "pageErrorBar", "重试",
                    "读取失败：" + (raw.empty() ? std::string("未知错误") : raw),
                    "原样透出工具原文。");
}

long timeoutMsFor(TimeoutClass cls) {
    switch (cls) {
        case TimeoutClass::Probe: return kProbeFirstMs;
        case TimeoutClass::Read: return kReadMs;
        case TimeoutClass::Write: return kWriteMs;
    }
    return kReadMs;
}

// ---- 插件目录发现 ----

const std::vector<std::string>& pluginClosureFiles() {
    static const std::vector<std::string> files = {
        "tools/pool_mcp.py",     "tools/pool_contract.py", "tools/pool_common.py",
        "tools/pool_ops.py",     "tools/pool_docs.py",     "tools/pool_schema.py",
        "tools/pool_report.py",  "tools/pool_health.py",   "tools/pool_state.py",
    };
    return files;
}

bool hasPluginClosure(const fs::path& pluginDir, std::string* missing) {
    std::error_code ec;
    for (const auto& rel : pluginClosureFiles()) {
        const fs::path p = pluginDir / platform::git::utf8ToPath(rel);
        if (!fs::is_regular_file(p, ec)) {
            if (missing != nullptr) *missing = rel;
            return false;
        }
    }
    return true;
}

namespace {

std::string updatedKey(const JsonValue& v) {
    if (v.isString()) return v.asString();
    if (v.isNumber()) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%020lld", static_cast<long long>(v.asInt()));
        return buf;
    }
    return {};
}

PluginDirResult fromDir(const fs::path& dir) {
    PluginDirResult out;
    std::string missing;
    if (!hasPluginClosure(dir, &missing)) {
        out.diagnostic = "缺少插件工具文件：" + platform::git::pathToUtf8(dir) + "/" + missing;
        return out;
    }
    out.ok = true;
    out.pluginDir = platform::git::pathToUtf8(dir);
    out.mcpScriptAbs = platform::git::pathToUtf8(dir / platform::git::utf8ToPath("tools/pool_mcp.py"));
    return out;
}

} // namespace

PluginDirResult discoverPluginDirIn(const std::string& homeDir) {
    PluginDirResult out;
    const fs::path home = platform::git::utf8ToPath(homeDir);
    const fs::path installJson = home / ".omp" / "plugins" / "installed_plugins.json";
    std::error_code ec;

    // 主路：installed_plugins.json → plugins["devflow@dev-zcode-plugins"]（数组，取 lastUpdated 最新）
    if (fs::is_regular_file(installJson, ec)) {
        std::string text;
        {
            std::ifstream in(installJson, std::ios::binary);
            if (in.good()) {
                text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            }
        }
        auto parsed = platform::json::parse(text);
        if (parsed.isOk() && parsed.value().isObject()) {
            const auto plugins = parsed.value().asObject().get("plugins");
            if (plugins.isObject()) {
                const auto entry = plugins.asObject().get("devflow@dev-zcode-plugins");
                std::string bestPath;
                std::string bestKey;
                auto take = [&](const JsonObject& obj) {
                    const auto ip = platform::json::getIfString(obj, "installPath");
                    if (!ip || ip->empty()) return;
                    const std::string key = updatedKey(obj.get("lastUpdated"));
                    if (bestPath.empty() || key > bestKey) {
                        bestKey = key;
                        bestPath = *ip;
                    }
                };
                if (entry.isArray()) {
                    for (int i = 0; i < entry.size(); ++i) {
                        const auto e = entry[i];
                        if (e.isObject()) take(e.asObject());
                    }
                } else if (entry.isObject()) {
                    take(entry.asObject());
                }
                if (!bestPath.empty()) {
                    return fromDir(platform::git::utf8ToPath(bestPath));
                }
            }
        }
        out.diagnostic = "installed_plugins.json 缺失/不可解析或缺 devflow 条目";
    }

    // 回退：缓存目录前缀匹配 + last_write_time 最新，并列取字典序最大。
    const fs::path cacheRoot = home / ".omp" / "plugins" / "cache" / "plugins";
    std::error_code listEc;
    fs::directory_iterator it(cacheRoot, listEc);
    if (listEc) {
        if (out.diagnostic.empty()) out.diagnostic = "未找到插件缓存目录：" + platform::git::pathToUtf8(cacheRoot);
        return out;
    }
    const std::string prefix = "dev-zcode-plugins___devflow___";
    fs::path best;
    fs::file_time_type bestTime{};
    bool hasBest = false;
    for (const auto& ent : it) {
        std::error_code entEc;
        if (!ent.is_directory(entEc)) continue;
        const std::string name = platform::git::pathToUtf8(ent.path().filename());
        if (name.rfind(prefix, 0) != 0) continue;
        const auto wt = fs::last_write_time(ent.path(), entEc);
        if (entEc) continue;
        if (!hasBest || wt > bestTime || (wt == bestTime && name > platform::git::pathToUtf8(best.filename()))) {
            best = ent.path();
            bestTime = wt;
            hasBest = true;
        }
    }
    if (!hasBest) {
        out.diagnostic = "缓存目录未找到 devflow 插件";
        return out;
    }
    return fromDir(best);
}

PluginDirResult discoverPluginDir() {
    return discoverPluginDirIn(platform::terminal::homeDir());
}

// ---- Python 探测 ----

ProbeOutcome probePython(platform::ProcessRunner runner,
                         const std::vector<std::vector<std::string>>& candidates) {
    ProbeOutcome out;
    bool hadTimeout = false;
    const std::string probeCode = "import sqlite3,sys;sys.exit(0 if sys.version_info>=(3,9) else 3)";
    auto usable = [](const core::Result<platform::ProcessResult>& r) {
        return r.isOk() && !r.value().timedOut && r.value().exitCode == 0;
    };
    for (const auto& cand : candidates) {
        std::vector<std::string> argv = cand;
        argv.push_back("-c");
        argv.push_back(probeCode);
        auto first = runner(argv, "", "", kProbeFirstMs);
        if (usable(first)) {
            out.pythonArgv = cand;
            return out;
        }
        const bool timedOut = first.isOk() && first.value().timedOut;
        if (timedOut) {
            hadTimeout = true;
            auto retry = runner(argv, "", "", kProbeRetryMs);
            if (usable(retry)) {
                out.pythonArgv = cand;
                return out;
            }
            if (retry.isOk() && retry.value().timedOut) {
                out.diagnostic += "候选探测超时；";
            } else if (retry.isFail()) {
                out.diagnostic += truncateDiag(retry.errorMessage()) + "；";
            }
            continue;
        }
        if (first.isFail()) {
            out.diagnostic += truncateDiag(first.errorMessage()) + "；";
        } else {
            out.diagnostic += "退出码=" + std::to_string(first.value().exitCode) + "；";
        }
    }
    out.category = hadTimeout ? ErrorCategory::ProbeTimeout : ErrorCategory::PythonMissing;
    return out;
}

// ---- 通道客户端 ----

PoolToolClient::PoolToolClient(platform::ProcessRunner runner, std::string absPoolDb)
    : runner_(std::move(runner)), poolDbAbs_(std::move(absPoolDb)) {}

void PoolToolClient::setRuntime(PoolRuntime runtime) { runtime_ = std::move(runtime); }

std::string PoolToolClient::bootstrapCode() {
    return "import os,sys,runpy;os.environ['POOL_DB']=sys.argv[1];s=sys.argv[2];"
           "sys.path.insert(0,os.path.dirname(s));sys.argv=[s];"
           "runpy.run_path(s,run_name='__main__')";
}

std::vector<std::string> PoolToolClient::buildArgv(const PoolRuntime& runtime,
                                                   const std::string& absPoolDb) {
    std::vector<std::string> argv = runtime.pythonArgv;
    argv.push_back("-u");
    argv.push_back("-c");
    argv.push_back(bootstrapCode());
    argv.push_back(absPoolDb);
    argv.push_back(runtime.mcpScriptAbs);
    return argv;
}

std::string PoolToolClient::buildStdin(const std::string& tool, const JsonValue& args) {
    std::string argsText;
    auto ser = platform::json::stringify(args.isObject() ? args : JsonValue(JsonObject()));
    argsText = ser.isOk() ? ser.value() : "{}";
    const auto toolSer = platform::json::stringify(platform::json::makeString(tool));
    std::string toolText = toolSer.isOk() ? toolSer.value() : std::string("\"\"");
    std::string out;
    out += "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\","
           "\"params\":{\"protocolVersion\":\"2024-11-05\"}}\n";
    out += "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":";
    out += toolText;
    out += ",\"arguments\":";
    out += argsText;
    out += "}}\n";
    return out;
}

CallResult PoolToolClient::call(const std::string& tool, const JsonValue& args,
                                TimeoutClass cls) {
    CallResult out;
    const auto argv = buildArgv(runtime_, poolDbAbs_);
    const std::string stdinText = buildStdin(tool, args);
    core::Result<platform::ProcessResult> res = core::Result<platform::ProcessResult>::fail(
        core::ErrorCode::Internal, "未执行");
    {
        std::lock_guard<std::mutex> lock(mu_);
        res = runner_(argv, stdinText, "", timeoutMsFor(cls));
    }
    if (res.isFail()) {
        out.error.category = ErrorCategory::ProcessError;
        out.error.raw = truncateDiag(res.errorMessage());
        out.error.diagnostic = out.error.raw;
        return out;
    }
    const auto& pr = res.value();
    const std::string diag = truncateDiag(pr.stderrText);

    // stdout 按行解析：找 id=1 / id=2 完整对象，未知 id/噪声行进诊断。
    bool hasInit = false;
    bool initError = false;
    bool initHasServerInfo = false;
    bool hasId2 = false;
    JsonObject initObj;
    JsonObject id2Obj;
    {
        std::size_t pos = 0;
        while (pos <= pr.stdoutText.size()) {
            const std::size_t nl = pr.stdoutText.find('\n', pos);
            const std::string line =
                nl == std::string::npos ? pr.stdoutText.substr(pos)
                                        : pr.stdoutText.substr(pos, nl - pos);
            if (!line.empty()) {
                auto parsed = platform::json::parse(line);
                if (parsed.isFail() || !parsed.value().isObject()) {
                    // 噪声行跳过，不参与 id 判定
                } else {
                    const auto obj = parsed.value().asObject();
                    const auto id = platform::json::getIfInt(obj, "id");
                    if (id && *id == 1) {
                        hasInit = true;
                        initObj = obj;
                    } else if (id && *id == 2) {
                        hasId2 = true;
                        id2Obj = obj;
                    }
                }
            }
            if (nl == std::string::npos) break;
            pos = nl + 1;
        }
    }

    auto timeoutCategory = [&]() {
        switch (cls) {
            case TimeoutClass::Probe: return ErrorCategory::ProbeTimeout;
            case TimeoutClass::Read: return ErrorCategory::ReadTimeout;
            case TimeoutClass::Write: return ErrorCategory::WriteTimeout;
        }
        return ErrorCategory::ReadTimeout;
    };
    if (pr.timedOut && !hasId2) {
        out.error.category = timeoutCategory();
        out.error.diagnostic = diag;
        return out;
    }
    if ((!pr.timedOut && pr.exitCode != 0) ||
        (pr.stdoutText.empty() && !pr.timedOut)) {
        out.error.category = ErrorCategory::ProcessError;
        out.error.diagnostic = diag;
        out.error.raw = diag;
        return out;
    }
    if (!hasId2) {
        out.error.category = ErrorCategory::ProtocolError;
        out.error.diagnostic = diag;
        return out;
    }
    if (id2Obj.has("error")) {
        out.error.category = ErrorCategory::ProtocolError;
        out.error.raw = truncateDiag(platform::json::stringify(id2Obj).valueOr(std::string()));
        out.error.diagnostic = diag;
        return out;
    }
    if (hasInit) {
        initError = initObj.has("error");
        const auto initResult = initObj.get("result");
        if (initResult.isObject()) {
            initHasServerInfo = initResult.asObject().has("serverInfo");
        }
    }
    if (hasInit && (initError || !initHasServerInfo)) {
        out.error.category = ErrorCategory::ToolStartupFailed;
        out.error.raw = "initialize 握手失败";
        out.error.diagnostic = diag;
        return out;
    }
    if (!hasInit) {
        out.error.category = ErrorCategory::ToolStartupFailed;
        out.error.raw = "缺少 initialize 响应";
        out.error.diagnostic = diag;
        return out;
    }

    const auto result = id2Obj.get("result");
    if (!result.isObject()) {
        out.error.category = ErrorCategory::ProtocolError;
        out.error.diagnostic = diag;
        return out;
    }
    const auto resultObj = result.asObject();
    const bool isError = platform::json::getIfBool(resultObj, "isError").value_or(false);
    std::string text;
    {
        const auto content = resultObj.get("content");
        if (content.isArray() && content.size() > 0) {
            const auto first = content[0];
            if (first.isObject()) {
                if (auto t = platform::json::getIfString(first.asObject(), "text")) text = *t;
            }
        }
    }
    if (text.empty()) {
        out.error.category = ErrorCategory::ProtocolError;
        out.error.diagnostic = diag;
        return out;
    }

    if (isError) {
        if (text.find("readonly database") != std::string::npos) {
            out.error.category = ErrorCategory::ReadonlyRejected;
            out.error.raw = truncateDiag(text);
        } else if (text.find("unable to open database file") != std::string::npos) {
            out.error.category = (cls == TimeoutClass::Write) ? ErrorCategory::ReadonlyRejected
                                                              : ErrorCategory::DbMissingDegraded;
            out.error.raw = truncateDiag(text);
        } else {
            out.error.category = ErrorCategory::ToolResultError;
            out.error.raw = truncateDiag(text);
        }
        out.error.diagnostic = diag;
        return out;
    }

    auto payloadParsed = platform::json::parse(text);
    if (payloadParsed.isFail() || !payloadParsed.value().isObject()) {
        out.error.category = ErrorCategory::ProtocolError;
        out.error.diagnostic = diag;
        return out;
    }
    const auto payloadObj = payloadParsed.value().asObject();
    const auto ok = platform::json::getIfBool(payloadObj, "ok");
    if (!ok || !*ok) {
        std::string code;
        if (auto c = platform::json::getIfString(payloadObj, "code")) code = *c;
        if (code == "DB_NOT_INITIALIZED") {
            out.error.category = ErrorCategory::DbNotInitialized;
        } else if (code == "DB_VERSION_MISMATCH") {
            out.error.category = ErrorCategory::DbVersionMismatch;
        } else if (code == "DB_TOO_OLD") {
            out.error.category = ErrorCategory::DbTooOld;
        } else if (code == "DB_NEWER_THAN_PLUGIN") {
            out.error.category = ErrorCategory::DbNewerThanPlugin;
        } else if (code == "ITERATION_REQUIRED") {
            out.error.category = ErrorCategory::IterationRequired;
        } else if (code == "ITERATION_EXPIRED") {
            out.error.category = ErrorCategory::IterationExpired;
        } else {
            out.error.category = ErrorCategory::ToolResultError;
        }
        std::string raw;
        if (auto e = platform::json::getIfString(payloadObj, "error")) raw = *e;
        else if (auto h = platform::json::getIfString(payloadObj, "hint")) raw = *h;
        else raw = truncateDiag(text);
        out.error.raw = raw;
        out.error.diagnostic = diag;
        return out;
    }

    out.ok = true;
    out.reply.payload = payloadParsed.value();
    if (cls == TimeoutClass::Write) {
        if (auto w = platform::json::getIfString(payloadObj, "warning")) out.reply.warning = *w;
    }
    return out;
}

} // namespace module::pool