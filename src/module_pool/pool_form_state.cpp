#include "module_pool/pool_form_state.h"

#include "module_pool/pool_view_state.h"

namespace module::pool {

namespace {
std::string trimmed(const std::string& v) {
    const auto b = v.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    const auto e = v.find_last_not_of(" \t\r\n");
    return v.substr(b, e - b + 1);
}
} // namespace

bool formOwnerRequired(const std::string& pool) { return pool != "temp"; }

void formSetPool(FormState& s, const std::string& pool) {
    s.pool = pool;
    s.poolError = false;
    s.poolErrorText.clear();
    if (pool == "temp") {
        s.ownerError = false;
        s.ownerErrorText.clear();
        if (s.focusedField == "owner") s.focusedField.clear();
    }
}

void formValidate(FormState& s) {
    s.poolError = false;
    s.titleError = false;
    s.priorityError = false;
    s.ownerError = false;
    s.poolErrorText.clear();
    s.titleErrorText.clear();
    s.priorityErrorText.clear();
    s.ownerErrorText.clear();
    s.focusedField.clear();
    s.validationPassed = true;
    // 字段序：①池种 ②标题 ③优先级 ④负责人；首错聚焦
    if (s.pool != "need" && s.pool != "bug" && s.pool != "debt" && s.pool != "temp") {
        s.poolError = true;
        s.poolErrorText = kFormPoolRequiredText;
        s.validationPassed = false;
        s.focusedField = "pool";
    }
    if (trimmed(s.title).empty()) {
        s.titleError = true;
        s.titleErrorText = kFormTitleRequiredText;
        s.validationPassed = false;
        if (s.focusedField.empty()) s.focusedField = "title";
    }
    if (s.priority != "P0" && s.priority != "P1" && s.priority != "P2" && s.priority != "P3") {
        s.priorityError = true;
        s.priorityErrorText = kFormPriorityRequiredText;
        s.validationPassed = false;
        if (s.focusedField.empty()) s.focusedField = "priority";
    }
    if (formOwnerRequired(s.pool) && trimmed(s.owner).empty()) {
        s.ownerError = true;
        s.ownerErrorText = kFormOwnerRequiredText;
        s.validationPassed = false;
        if (s.focusedField.empty()) s.focusedField = "owner";
    }
}

IterBar iterBarFromPayload(const platform::json::JsonObject& payload) {
    IterBar bar;
    const auto cur = payload.get("current");
    if (!cur.isObject()) {
        bar.kind = IterBarKind::OrangeNoCurrent;
        bar.text = "当前没有可用的迭代，新增条目将无法提交";
        return bar;
    }
    const auto o = cur.asObject();
    const auto name = platform::json::getIfString(o, "name").value_or("");
    const auto state = platform::json::getIfString(o, "state").value_or("");
    const auto endAt = platform::json::getIfString(o, "end_at").value_or("");
    bar.name = name;
    bar.endAt = endAt;
    if (state == "当前") {
        bar.kind = IterBarKind::GreenCurrent;
        bar.text = "当前迭代：" + name;
    } else {
        bar.kind = IterBarKind::OrangeExpired;
        bar.text = "当前迭代已过期：" + name + "（结束日 " + (endAt.empty() ? "无" : endAt) + "）";
    }
    return bar;
}

platform::json::JsonValue formPoolAddArgs(const FormState& s) {
    // 与查询配方同源：poolAddArgs 已含 owner 省略（temp）/allow_expired=0 口径
    return poolAddArgs(s.pool, trimmed(s.title), s.priority, trimmed(s.owner), s.detail);
}

FormSubmitError formSubmitError(const std::string& codeOrEmpty, const std::string& raw,
                                const IterBar& iter, bool timedOut, bool readOnlyRejected) {
    FormSubmitError e;
    if (codeOrEmpty == "ITERATION_REQUIRED") {
        e.primary = "这个项目当前没有可用的迭代，暂时不能新增条目。";
        e.guide = "请先用池工具新建一个当前迭代，再回来重试。";
        e.action = "刷新迭代";
        return e;
    }
    if (codeOrEmpty == "ITERATION_EXPIRED") {
        const std::string name = !iter.name.empty() ? iter.name : std::string("当前迭代");
        const std::string endAt = !iter.endAt.empty() ? iter.endAt : std::string("无");
        e.primary = "当前迭代已经过期（" + name + "，结束日 " + endAt + "）。";
        e.guide = "请在池工具里开一个新迭代，或命令行显式允许写入过期迭代（界面不提供该选项）。";
        e.action = "刷新迭代";
        return e;
    }
    if (timedOut) {
        e.primary = "写入超时（10 秒），结果未知";
        e.guide = "先点刷新确认是否已写入，再决定是否重试；不自动重试，保留输入，弹窗不关。";
        e.action = "刷新";
        return e;
    }
    if (readOnlyRejected) {
        e.primary = "这个项目的池库当前不可写。";
        e.guide = raw;
        e.action.clear();
        return e;
    }
    e.primary = "提交失败：" + raw;
    e.guide = raw;
    e.action.clear();
    return e;
}

} // namespace module::pool