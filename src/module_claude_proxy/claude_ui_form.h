// src/module_claude_proxy/claude_ui_form.h
// 新建/编辑 Profile 表单弹窗 + 删除确认弹窗 + 表单状态机（打开 / 预填 /
// 序列化 / 提交）；状态机只读改写 FormState，无隐藏状态。
// 提交后的标脏 / 选中 / toast 经 FormSubmitHooks 显式传入，避免表单单元反向依赖列表状态。
#pragma once

#include "claude_service.h"
#include "claude_ui_state.h"
#include "provider_config.h"

#include <components/theme.h>
#include <core/theme.h>
#include <eui/dsl_base.h>

#include <cstdint>
#include <functional>
#include <string>

namespace module::claude {

// 表单提交 / 导入的回调（compose 每帧装配；toast 与模块状态留在模块侧）
struct FormSubmitHooks {
    std::function<void(const std::string& title, const std::string& msg,
                       bool isError)> toast;
    std::function<void()> markDataDirty;         // 写操作标脏
    std::function<void(int64_t id)> selectProfile;  // 新建成功后的选中态
    // 导入可用性预检（仅新建路径）：返回 true = 已受理（后台验证中，表单保持
    // 打开、formPrechecking_=true，结果由模块 harvest 回写：通过→自动建，
    // 失败→formError_）；返回 false = 缝未接（无服务），走直建旧路径
    std::function<bool(FormState& f)> importPrecheck;
};

// 表单状态机
void openCreateForm(FormState& f);
void openEditForm(FormState& f, const Profile& p);
// 表单 → models_config / extra_env JSON（全空 = 空串，保持「未配置」语义）；
// 失败写 f.formError_ 并返回 false
bool serializeFormData(FormState& f, std::string* modelsJson, std::string* envJson);
// 导入预填（need332④）：ImportedConfig → 表单字段（URL/key/槽位/env/认证字段）；
// 只覆盖导入文本带证据的字段，调用前先 openCreateForm 清空（同旧粘贴导入语义）
void applyImportedToForm(FormState& f, const ImportedConfig& imp);
void submitForm(FormState& f, const FormSubmitHooks& hooks);
// 预检通过后的实际建库段（submitForm 新建分支与模块 harvest 共用；成功关表单）
bool createProfileFromForm(FormState& f, const FormSubmitHooks& hooks);

// 绘制
// 新建/编辑表单弹窗。
void drawProfileFormDialog(eui::Ui& ui, const eui::Screen& screen,
                           const core::theme::Tokens& t,
                           const components::theme::ThemeColorTokens& themeTokens,
                           FormState& f, const FormSubmitHooks& hooks);

// 删除确认弹窗（确认后回调模块执行真删除）
void drawDeleteConfirmDialog(eui::Ui& ui, const eui::Screen& screen,
                             const core::theme::Tokens& t,
                             const components::theme::ThemeColorTokens& themeTokens,
                             FormState& f,
                             const std::function<void(int64_t id)>& onConfirmDelete);

} // namespace module::claude
