// 新增条目表单纯逻辑（B3）：本地四项校验、临时池联动、迭代说明条、提交失败映射。
#pragma once

#include <string>

#include "platform/json.h"

namespace module::pool {

constexpr const char* kFormPoolRequiredText = "请选择池种";
constexpr const char* kFormTitleRequiredText = "标题不能为空";
constexpr const char* kFormPriorityRequiredText = "请选择优先级";
constexpr const char* kFormOwnerRequiredText = "负责人不能为空";
constexpr const char* kTempOwnerHintText = "留空时工具记为 temp";
constexpr const char* kStatusNoteText = "写入后状态为「在池」";

struct FormState {
    std::string pool;
    std::string title;
    std::string priority;
    std::string owner;
    std::string detail;
    bool poolError = false;
    bool titleError = false;
    bool priorityError = false;
    bool ownerError = false;
    std::string poolErrorText, titleErrorText, priorityErrorText, ownerErrorText;
    std::string focusedField;  // 首错聚焦字段名：pool/title/priority/owner
    bool submitting = false;
    bool validationPassed = false;
};

bool formOwnerRequired(const std::string& pool);
void formSetPool(FormState& s, const std::string& pool);
void formValidate(FormState& s);  // 更新四项错误与首错聚焦；不触工具

enum class IterBarKind { GreenCurrent, OrangeNoCurrent, OrangeExpired };
struct IterBar {
    IterBarKind kind = IterBarKind::OrangeNoCurrent;
    std::string text;
    std::string name;  // 原始 current.name（禁从展示串反解）
    std::string endAt; // 原始 current.end_at
};
// 输入 iteration_list 回包（读 current.name/state/end_at）；缺省按无当前处理
IterBar iterBarFromPayload(const platform::json::JsonObject& payload);

platform::json::JsonValue formPoolAddArgs(const FormState& s);

struct FormSubmitError {
    std::string primary;
    std::string guide;
    std::string action;   // 空 = 无操作按钮；"刷新迭代" / "刷新"
    bool closable = true;
};
// 写提交失败 → 表单顶部红条（PRD §7.1/§7.3）
FormSubmitError formSubmitError(const std::string& codeOrEmpty, const std::string& raw,
                                const IterBar& iter, bool timedOut, bool readOnlyRejected);

} // namespace module::pool