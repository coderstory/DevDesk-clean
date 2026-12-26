// 新增条目弹窗渲染（B3）：字段序/必填/红边/红字/首错聚焦标记/迭代条/临时池说明/提交红条。
#pragma once

#include <functional>

#include <eui/dsl.h>

#include "core/theme.h"
#include "module_pool/pool_form_state.h"
#include "module_pool/pool_view_state.h"

namespace module::pool {

struct DialogRenderModel {
    FormState form;
    IterBar iterBar;
    FormSubmitError error;
    bool hasError = false;
};

struct DialogCallbacks {
    std::function<void(const std::string&)> onPool;
    std::function<void(const std::string&)> onPriority;
    std::function<void(const std::string&)> onTitle;
    std::function<void(const std::string&)> onOwner;
    std::function<void(const std::string&)> onDetail;
    std::function<void()> onSubmit;
    std::function<void()> onCancel;
    std::function<void()> onCloseError;
    std::function<void()> onErrorAction;
};

void composeDialog(eui::Ui& ui, const core::theme::Tokens& t, float pageW, float pageH,
                   float dialogW, const DialogRenderModel& model, const DialogCallbacks& cb);

} // namespace module::pool