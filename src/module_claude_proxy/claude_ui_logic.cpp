// 纯逻辑实现（可无头单测）。
#include "claude_ui_logic.h"

#include "platform/json.h"
#include "provider_config.h"

#include <utility>

namespace module::claude {

std::string humanizeNetworkError(core::ErrorCode code, const std::string& raw) {
    if (code == core::ErrorCode::NetworkTimeout) {
        return "请求超时（15 秒内没收到上游响应，检查网络或稍后重试）";
    }
    if (code == core::ErrorCode::NetworkTlsFailed) {
        return "TLS 握手失败（上游证书或 https 配置有问题）";
    }
    if (code == core::ErrorCode::NetworkUnreachable) {
        if (raw.find("resolve") != std::string::npos) {
            return "域名解析失败（DNS 找不到该地址，检查 Base URL 拼写）";
        }
        return "连不上上游（地址或端口不通，检查 Base URL 与本机网络）";
    }
    return raw;
}

std::string modelsSummary(const Profile& p) {
    const ModelsConfig mc = effectiveModelsConfig(p.modelsConfigJson);
    int configured = 0;
    for (const auto& meta : modelSlotTable()) {
        if (!(mc.*meta.slot).model.empty()) ++configured;
    }
    const std::string total = std::to_string(kModelSlotCount);
    if (mc.def.model.empty()) {
        return configured > 0
            ? ("（默认未配）· 槽位已配 " + std::to_string(configured) + "/" + total)
            : std::string("-");
    }
    // 显示层剥 [1M]（1M 状态由复选框表达）；摘要走 deriveDisplayName，存储值原样
    return "默认 " + deriveDisplayName(mc.def.model) + " · 槽位已配 " +
           std::to_string(configured) + "/" + total;
}

std::string buildProfileExportJson(const Profile& p,
                                   const std::string& keyPlaceholder) {
    // env 域：buildDirectEnv 直连管线同源复用，仅凭据换成占位值、
    // 不落盘只进剪贴板。
    const auto env = buildDirectEnv(p.baseUrl, keyPlaceholder, p.authField,
                                    p.modelsConfigJson, p.extraEnvJson);
    platform::json::JsonObject envObj;
    for (const auto& [k, v] : env) {
        envObj.set(k, platform::json::makeString(v));
    }
    platform::json::JsonObject root;
    root.set("env", platform::json::JsonValue(std::move(envObj)));
    auto text = platform::json::stringify(
        platform::json::JsonValue(std::move(root)), /*pretty=*/true);
    if (text.isFail()) {
        // 空串 = 失败信号（序列化失败理论不可达），调用方按失败走 toast
        return std::string();
    }
    return text.value();
}

} // namespace module::claude
