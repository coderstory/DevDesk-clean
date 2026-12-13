// 表单弹窗（三页）+ 删除确认弹窗 + 表单状态机；状态经 FormState 引用显式入参。
#include "claude_ui_form.h"

#include "claude_ui_logic.h"
#include "env_var_hints.h"
#include "platform/credential_protection.h"
#include "provider_config.h"

#include <core/render/text.h>   // TextPrimitive：状态槽按真实排版行数定高（bug625）
#include <components/button.h>
#include <components/dropdown.h>
#include <components/input.h>
#include <components/tabs.h>
#include <components/tooltip.h>
#include <components/virtuallist.h>
#include <ui_kit/dialog_form.h>
#include <ui_kit/dialog_shell.h>
#include <ui_kit/wtab.h>

#include <algorithm>
#include <cmath>     // std::lround（check-std-includes：不靠传递包含）
#include <map>
#include <string>
#include <vector>

namespace module::claude {

namespace {

// 认证字段下拉选项（顺序必须与 AuthField 枚举一致：Both/Bearer/ApiKey）
constexpr const char* kAuthFieldLabels[] = {
    "双发（默认）", "只发 Authorization: Bearer", "只发 x-api-key"};
constexpr int kAuthFieldCount = 3;

// formError_ 统一写入点：全部写入点必须走这两个 helper。
void setFormError(FormState& f, const std::string& msg) {
    f.formError_ = msg;
}

void clearFormError(FormState& f) {
    f.formError_.clear();
}

} // namespace

// 表单状态槽（预检进度 / 失败原因）统一写入点：行数是同一块几何的单一来源——
// 盒高与 wrap 测量共用，禁一处改另一处不改（窄窗实测红字被底沿裁切）。
constexpr float kStatusSlotX = 28.0f;
constexpr float kStatusLineH = 18.0f;

int formStatusLines(const std::string& text, float width) {
    if (text.empty()) return 0;
    core::TextStyle style;
    style.text = text;
    style.fontSize = core::theme::scaled(12.0f);
    style.lineHeight = core::theme::scaled(kStatusLineH);
    style.maxWidth = width;
    style.wrap = true;
    const float h = core::TextPrimitive::measureTextSize(style).y;
    return std::max(1, static_cast<int>(std::lround(
                          h / core::theme::scaled(kStatusLineH))));
}

// 槽位底固定贴内容区底沿（相对栈原点 h−121），高度随行数上增；各行 y 由底沿
// 反推。全项目文本盒皆不 clip，不抬高盒就画到分隔线上（wrap 只保证盒内折行）。
void drawFormStatusText(eui::Ui& ui, float w, float stackBottom,
                        const std::string& text, const eui::Color& color) {
    if (text.empty()) return;
    const float width = w - 56.0f;
    const int lines = std::max(1, formStatusLines(text, width));
    // .height 传未缩放基准（drawDialogText 内部再 scaled 一次，双乘会虚胖 ~30%）
    const float height = static_cast<float>(lines) * kStatusLineH;
    ui_kit::drawDialogText(ui, "claude.dialog.form.error", w, text,
                           12.0f, color,
                           {.x = kStatusSlotX,
                            // y 走 scaled 口径反推底沿；盒高随行数：只给一行会裁掉第二行
                            .y = stackBottom - height * core::theme::fontScale(),
                            .width = width,
                            .height = height,
                            .lineHeight = kStatusLineH,
                            .wrap = true,
                            .skipIfEmpty = true});
}

void openCreateForm(FormState& f) {
    f.formEditId_ = 0;   // 0 = 新建
    f.formTab_ = 0;
    f.formName_.clear();
    f.formUrl_.clear();
    f.formKey_.clear();
    clearFormError(f);
    f.formKeyHint_.clear();
    f.formModels_ = ModelsConfig{};
    f.formEnvRows_.clear();
    f.formAuthField_ = AuthField::Both;
    f.formAuthFieldOpen_ = false;
    f.formPrechecking_ = false;
    f.formOpen_ = true;
}

void openEditForm(FormState& f, const Profile& p) {
    f.formEditId_ = p.id;
    f.formTab_ = 0;
    f.formName_ = p.name;
    f.formUrl_ = p.baseUrl;
    f.formKey_.clear();   // 留空 = 不换 key（updateProfile 语义）
    clearFormError(f);
    f.formKeyHint_ = p.apiKeyHint;
    // 槽位：models_config（空 / 非法 JSON → 全空槽位）
    f.formModels_ = effectiveModelsConfig(p.modelsConfigJson);
    // 认证字段：编辑必须回显现状，否则用户误以为是默认值、一保存即覆盖
    f.formAuthField_ = authFieldFromText(p.authField);
    f.formAuthFieldOpen_ = false;
    f.formPrechecking_ = false;   // 预检仅挂在新建路径，开编辑顺手清残留
    // env 行：非法 JSON 读路径容错为空表
    f.formEnvRows_.clear();
    auto ee = parseExtraEnv(p.extraEnvJson);
    if (ee.isOk()) {
        for (const auto& [k, v] : ee.value()) {
            f.formEnvRows_.emplace_back(k, v);
        }
    }
    f.formOpen_ = true;
}


// 表单 → models_config / extra_env JSON（全空 = 空串，保持「未配置」语义）
bool serializeFormData(FormState& f, std::string* modelsJson, std::string* envJson) {
    bool anySlot = false;
    for (const auto& meta : modelSlotTable()) {   // 槽位表派生
        const ModelSlot& s = f.formModels_.*meta.slot;
        if (!s.model.empty() || !s.name.empty()) { anySlot = true; break; }
    }
    if (anySlot) {
        // 保存前归一（就地改写）：支持 1M 的规范成 [1M]，不支持的强制剥离，其余原样
        normalizeOneMMarkers(f.formModels_);
        auto r = serializeModelsConfig(f.formModels_);
        if (r.isFail()) {
            setFormError(f, "模型配置序列化失败: " + r.errorMessage());
            return false;
        }
        *modelsJson = r.value();
    }
    std::map<std::string, std::string> envMap;   // 空键行跳过
    for (const auto& row : f.formEnvRows_) {
        if (row.first.empty()) continue;
        envMap[row.first] = row.second;   // 同名后行胜（map 语义）
    }
    if (!envMap.empty()) {
        auto r = serializeExtraEnv(envMap);
        if (r.isFail()) {
            setFormError(f, "env 序列化失败: " + r.errorMessage());
            return false;
        }
        *envJson = r.value();
    }
    return true;
}

// 预检通过后的实际建库段（submitForm 新建分支与模块预检收割共用同一入口，防双源漂移）。
// 成功 = 关表单 + 选中 + toast，返回 true。
bool createProfileFromForm(FormState& f, const FormSubmitHooks& hooks) {
    ClaudeService* svc = ClaudeService::global();
    if (!svc) {
        setFormError(f, "服务未就绪（ClaudeService 未注册）");
        return false;
    }
    hooks.markDataDirty();   // 写操作前即标脏（失败也不伤，下帧重查）
    if (f.formName_.empty() || f.formUrl_.empty()) {
        setFormError(f, "名称和 Base URL 不能为空");
        return false;
    }
    std::string modelsJson;
    std::string envJson;
    if (!serializeFormData(f, &modelsJson, &envJson)) return false;
    if (f.formKey_.empty()) {
        setFormError(f, "新建 Profile 必须填写 API Key");
        return false;
    }
    // activateIfNoneActive=true：无激活 Profile 时自动激活这条；已有激活不抢占
    auto r = svc->createProfile(f.formName_, f.formUrl_, f.formKey_,
                                f.formModels_.def.model, /*activateIfNoneActive=*/true,
                                authFieldToText(f.formAuthField_));
    if (r.isFail()) {
        setFormError(f, r.errorMessage());
        return false;
    }
    // createProfile 无槽位/env 参数，二段补写
    if (!modelsJson.empty() || !envJson.empty()) {
        Profile p = r.value();
        p.model = f.formModels_.def.model;
        p.modelsConfigJson = modelsJson;
        p.extraEnvJson = envJson;
        auto u = svc->updateProfile(p);
        if (u.isFail()) {
            setFormError(f, "已创建，但模型/env 写入失败: " +
                              u.errorMessage());
            return false;
        }
    }
    f.formOpen_ = false;
    f.formPrechecking_ = false;
    hooks.selectProfile(r.value().id);
    // 按是否自动激活分文案（只说「已保存」会让用户以为点「启动代理」就能用）
    if (r.value().isActive) {
        hooks.toast("已创建并启用",
                    "Profile「" + f.formName_ + "」已设为激活（ACTIVE）",
                    false);
    } else {
        hooks.toast("已保存",
                    "右键该 Profile 选择『设为当前』使其生效",
                    false);
    }
    return true;
}

// 导入预填（need332④）：98c7c17e 删「导入配置」时丢失的表单回填段，按现
// FormState 直写（无粘贴中间态）。语义：空值不覆盖（openCreateForm 已清空）。
void applyImportedToForm(FormState& f, const ImportedConfig& imp) {
    if (!imp.baseUrl.empty()) f.formUrl_ = imp.baseUrl;
    if (!imp.authToken.empty()) f.formKey_ = imp.authToken;
    for (const auto& meta : modelSlotTable()) {
        const ModelSlot& src = imp.models.*meta.slot;
        (f.formModels_.*meta.slot).model = src.model;
        (f.formModels_.*meta.slot).name = src.name;
    }
    f.formEnvRows_.clear();
    f.formEnvRows_.assign(imp.extraEnv.begin(), imp.extraEnv.end());
    f.formEnvScroll_ = 0.0f;
    if (!imp.authFieldFromEnv.empty()) {
        f.formAuthField_ = authFieldFromText(imp.authFieldFromEnv);
    }
}

void submitForm(FormState& f, const FormSubmitHooks& hooks) {
    if (f.formPrechecking_) return;   // 预检进行中：确认钮/Ctrl+S 重复提交无操作
    ClaudeService* svc = ClaudeService::global();
    if (!svc) {
        setFormError(f, "服务未就绪（ClaudeService 未注册）");
        return;
    }
    hooks.markDataDirty();   // 写操作前即标脏（失败也不伤，下帧重查）
    if (f.formName_.empty() || f.formUrl_.empty()) {
        setFormError(f, "名称和 Base URL 不能为空");
        return;
    }
    std::string modelsJson;
    std::string envJson;
    if (!serializeFormData(f, &modelsJson, &envJson)) return;

    if (f.formEditId_ == 0) {
        if (f.formKey_.empty()) {
            setFormError(f, "新建 Profile 必须填写 API Key");
            return;
        }
        // 导入可用性预检（need185）：新建即导入——连不上/凭证无效/接口不存在一律
        // 挡在库外，失败原因写 formError_（红字可见，禁静默）。缝未接（hook 空）
        // = 旧直建路径（既有测试与降级形态兼容）。
        if (hooks.importPrecheck && hooks.importPrecheck(f)) {
            f.formPrechecking_ = true;   // 受理：结果经模块 harvest 回写本表单
            f.formError_.clear();
            return;
        }
        (void)createProfileFromForm(f, hooks);
    } else {
        // 编辑：先取现有行（保留凭据/片段绑定），再覆盖表单值
        auto got = svc->getProfile(f.formEditId_);
        if (got.isFail()) {
            setFormError(f, got.errorMessage());
            return;
        }
        Profile p = std::move(got).value();
        p.name = f.formName_;
        p.baseUrl = f.formUrl_;
        p.model = f.formModels_.def.model;   // model 列与 default 槽位同步
        p.modelsConfigJson = modelsJson;
        p.extraEnvJson = envJson;
        p.apiKeyPlain = f.formKey_;   // 空 = 不换 key
        p.authField = authFieldToText(f.formAuthField_);
        auto r = svc->updateProfile(p);
        if (r.isFail()) {
            setFormError(f, r.errorMessage());
            return;
        }
        f.formOpen_ = false;
        hooks.toast("已保存", "Profile「" + f.formName_ + "」已更新", false);
    }
}

namespace {

void drawFormBasicTab(eui::Ui& ui, float w,
                      const core::theme::Tokens& t,
                      const components::theme::ThemeColorTokens& themeTokens,
                      bool isEdit, FormState& f) {
    // UAT5：还原「名称」「认证字段」各占一整行全宽纵排（UAT3 双列 344 被用户推翻）；
    // 行节奏沿用 cols2 前布局（label 18 + 输入 40，段距 12/8），弹高四页统一 600。
    ui.text("claude.form.basic.name.label")
        .position(28.0f, 104.0f).size(w - 56.0f, core::theme::scaled(16.0f))
        .text("名称").fontSize(core::theme::scaled(11.0f)).lineHeight(core::theme::scaled(16.0f))
        .color(t.colors.textTertiary).build();
    components::input(ui, "claude.dialog.form.name")
        .position(28.0f, 122.0f).size(w - 56.0f, 40.0f)
        .value(f.formName_).placeholder("例如：官方 / 中转 A")
        .fontSize(core::theme::scaled(14.0f)).theme(themeTokens)
        .onChange([fp = &f](const std::string& v) { fp->formName_ = v; })
        .onCancel([fp = &f] { fp->formOpen_ = false; })  // Esc=取消（关表单不提交，各输入框统一）
        .build();

    ui.text("claude.form.basic.url.label")
        .position(28.0f, 174.0f).size(w - 56.0f, core::theme::scaled(16.0f))
        .text("Base URL").fontSize(core::theme::scaled(11.0f)).lineHeight(core::theme::scaled(16.0f))
        .color(t.colors.textTertiary).build();
    components::input(ui, "claude.dialog.form.url")
        .position(28.0f, 192.0f).size(w - 56.0f, 40.0f)
        .value(f.formUrl_).placeholder("https://api.anthropic.com")
        .fontSize(core::theme::scaled(14.0f)).theme(themeTokens)
        .onChange([fp = &f](const std::string& v) { fp->formUrl_ = v; })
        .onCancel([fp = &f] { fp->formOpen_ = false; })  // Esc=取消
        .build();

    ui.text("claude.form.basic.key.label")
        .position(28.0f, 244.0f).size(w - 56.0f, core::theme::scaled(16.0f))
        .text("API Key（" + std::string(platform::credential::protectionDescription()) + "）")
        .fontSize(core::theme::scaled(11.0f)).lineHeight(core::theme::scaled(16.0f))
        .color(t.colors.textTertiary).build();
    const std::string keyPlaceholder = isEdit
        ? ("留空 = 保持现有 Key（" + f.formKeyHint_ + "）")
        : std::string("sk-ant-...");
    components::input(ui, "claude.dialog.form.key")
        .position(28.0f, 262.0f).size(w - 56.0f, 40.0f)
        .value(f.formKey_).placeholder(keyPlaceholder)
        .fontSize(core::theme::scaled(14.0f)).theme(themeTokens)
        .onChange([fp = &f](const std::string& v) { fp->formKey_ = v; })
        .onCancel([fp = &f] { fp->formOpen_ = false; })  // Esc=取消
        .build();

    // 认证字段（鉴权头三态）独占一行：标签在上、说明降到下一行（bug627④：
    // 原标签与说明同行同字号同色，视觉权重相同，说明紧贴下拉框易被误读成下拉说明）。
    ui.text("claude.form.basic.authfield.label")
        .position(28.0f, 314.0f).size(w - 56.0f, core::theme::scaled(16.0f))
        .text("认证字段").fontSize(core::theme::scaled(12.0f)).lineHeight(core::theme::scaled(16.0f))
        .color(t.colors.textSecondary).build();
    ui.text("claude.form.basic.authfield.hint")
        .position(28.0f, 330.0f).size(w - 56.0f, core::theme::scaled(14.0f))
        .text("网关只接受一种鉴权头时切换；默认两种都发")
        .fontSize(core::theme::scaled(11.0f)).lineHeight(core::theme::scaled(14.0f))
        .color(t.colors.textTertiary).build();
    ui.stack("claude.form.basic.authfield.ddwrap")
        .position(28.0f, 346.0f)
        .size(w - 56.0f, 40.0f)
        .content([&] {
            components::dropdown(ui, "claude.dialog.form.authfield.dd")
                .size(w - 56.0f, 40.0f)
                .theme(themeTokens)
                .items(std::vector<std::string>(
                    kAuthFieldLabels, kAuthFieldLabels + kAuthFieldCount))
                .selected(static_cast<int>(f.formAuthField_))
                .open(f.formAuthFieldOpen_)
                .onOpenChange([fp = &f](bool v) { fp->formAuthFieldOpen_ = v; })
                .onChange([fp = &f](int idx) {
                    fp->formAuthField_ = static_cast<AuthField>(
                        std::clamp(idx, 0, kAuthFieldCount - 1));
                })
                .build();
        })
        .build();

    // 预检/错误状态槽（need185）：底贴内容区底沿、高随文案行数——长原因（404 人话）
    // 折两行时原固定 36 高盒只画得出上半行，窄窗被分隔线切断（bug625）。
    if (f.formPrechecking_) {
        drawFormStatusText(ui, w, 419.0f,
                           "正在验证可用性（连通性/凭证，最长 5 秒）…通过后自动创建",
                           t.colors.info);
    } else if (!f.formError_.empty()) {
        drawFormStatusText(ui, w, 419.0f, f.formError_, t.colors.errorText);
    }
}

void drawFormModelsTab(eui::Ui& ui, float w,
                       const core::theme::Tokens& t,
                       const components::theme::ThemeColorTokens& themeTokens,
                       FormState& f) {
    const auto slotTable = modelSlotTable();

    ui.text("claude.form.slots.h.slot")
        .position(28.0f, 104.0f).size(110.0f, core::theme::scaled(14.0f))
        .text("槽位").fontSize(core::theme::scaled(11.0f)).lineHeight(core::theme::scaled(14.0f))
        .color(t.colors.textTertiary).build();
    ui.text("claude.form.slots.h.model")
        .position(150.0f, 104.0f).size(330.0f, core::theme::scaled(14.0f))
        .text("上游模型名（发往上游）").fontSize(core::theme::scaled(11.0f)).lineHeight(core::theme::scaled(14.0f))
        .color(t.colors.textTertiary).build();
    ui.text("claude.form.slots.h.name")
        .position(492.0f, 104.0f).size(240.0f, core::theme::scaled(14.0f))
        .text("显示名（CC 界面）").fontSize(core::theme::scaled(11.0f)).lineHeight(core::theme::scaled(14.0f))
        .color(t.colors.textTertiary).build();

    for (size_t i = 0; i < slotTable.size(); ++i) {
        // 行距 52→48（need332⑥ 顺手）：槽位表现有 6 行，末行底 402，给底部
        // hint 槽（h−121=419）让出净空——52 档末行底 422 与 hint 压 3px。
        const float y = 126.0f + static_cast<float>(i) * 48.0f;
        const auto& row = slotTable[i];
        const ModelSlot& slot = f.formModels_.*row.slot;
        const std::string idx = std::to_string(i);
        ui.text("claude.form.slot.label." + idx)
            .position(28.0f, y + 10.0f).size(110.0f, core::theme::scaled(16.0f))
            .text(row.formLabel).fontSize(core::theme::scaled(12.0f)).lineHeight(core::theme::scaled(16.0f))
            .color(t.colors.textSecondary).build();
        components::input(ui, "claude.form.slot." + idx + ".model")
            .position(150.0f, y).size(330.0f, 36.0f)
            .value(slot.model).placeholder("fangzhou/glm-5.3[1M]")
            .fontSize(core::theme::scaled(13.0f)).theme(themeTokens)
            .onChange([fp = &f, m = row.slot](const std::string& v) {
                (fp->formModels_.*m).model = v;
            })
            .onCancel([fp = &f] { fp->formOpen_ = false; })  // Esc=取消
            .build();
        // 显示名留空 → placeholder 显示派生预览
        const std::string derived = deriveDisplayName(slot.model);
        components::input(ui, "claude.form.slot." + idx + ".name")
            .position(492.0f, y).size(240.0f, 36.0f)
            .value(slot.name)
            .placeholder(derived.empty() ? "（自动派生）" : derived)
            .fontSize(core::theme::scaled(13.0f)).theme(themeTokens)
            .onChange([fp = &f, m = row.slot](const std::string& v) {
                (fp->formModels_.*m).name = v;
            })
            .onCancel([fp = &f] { fp->formOpen_ = false; })  // Esc=取消
            .build();
    }

    // need332⑥：两条提示从网格下方（原 330/348）移到弹窗底部 hint 区——画在
    // drawProfileFormDialog 的底区状态槽（h−121），空闲时显示、报错时让位。
}

// 环境变量页（键值编辑器）；行进 virtualList 滚动视口（need332①⑦）：输入 32 高
//（原 40 收紧，对齐 #195/#219 全站行密度）+ 8px 行距；行数超视口滚动而非裁切，
// 原「仅显示前 5 项」上限与溢出提示随之取消（全部行都在视口内可滚达）。
void drawFormEnvTab(eui::Ui& ui, float w,
                    const core::theme::Tokens& t,
                    const components::theme::ThemeColorTokens& themeTokens,
                    FormState& f) {
    constexpr float kRowH = 32.0f;
    constexpr float kRowGap = 8.0f;
    constexpr float kRowPitch = kRowH + kRowGap;

    ui.text("claude.form.env.label")
        .position(28.0f, 96.0f).size(348.0f, core::theme::scaled(16.0f))
        .text("额外环境变量（原样写入 settings.json env 块）")
        .fontSize(core::theme::scaled(11.0f)).lineHeight(core::theme::scaled(16.0f))
        .color(t.colors.textTertiary).build();

    if (!f.formEnvRows_.empty()) {
        components::virtualList(ui, "claude.form.env.scroll")
            .position(28.0f, 116.0f)
            .size(w - 56.0f, 232.0f)   // 视口 ~5.8 行，底部留「添加」按钮带
            .itemCount(static_cast<int64_t>(f.formEnvRows_.size()))
            .rowHeight(kRowPitch)
            .step(kRowPitch)
            .overscanViewports(1.0f)
            .theme(themeTokens)
            .offset(f.formEnvScroll_)
            .onChange([fp = &f](float v) { fp->formEnvScroll_ = v; })
            .row([&](eui::Ui& inner, const std::string& rowId,
                     int64_t index, float contentWidth,
                     float rowHeight) {
                (void)rowId;
                (void)rowHeight;
                const auto i = static_cast<size_t>(index);
                if (i >= f.formEnvRows_.size()) return;
                const std::string idx = std::to_string(i);
                components::input(inner, "claude.form.env.row." + idx + ".key")
                    .position(0.0f, 0.0f).size(220.0f, kRowH)
                    .value(f.formEnvRows_[i].first).placeholder("ENV_KEY")
                    .fontSize(core::theme::scaled(12.0f)).theme(themeTokens)
                    .onChange([fp = &f, i](const std::string& v) {
                        fp->formEnvRows_[i].first = v;
                    })
                    .onCancel([fp = &f] { fp->formOpen_ = false; })  // Esc=取消
                    .build();
                // 变量名识别：已知→hover 说明 tooltip；未知且非空→红边框（仍可导入，解析侧已放开键名校验）
                if (const char* hint = envVarHint(f.formEnvRows_[i].first)) {
                    components::tooltip(inner, "claude.form.env.row." + idx + ".tip")
                        .source("claude.form.env.row." + idx + ".key.hit")
                        .value(hint)
                        .anchor(110.0f, kRowH * 0.5f)
                        .bounds(w, 420.0f)
                        .theme(themeTokens)
                        .zIndex(60)
                        .build();
                } else if (!f.formEnvRows_[i].first.empty()) {
                    inner.rect("claude.form.env.row." + idx + ".key.unknown")
                        .position(0.0f, 0.0f).size(220.0f, kRowH)
                        .color(eui::Color{0.0f, 0.0f, 0.0f, 0.0f})
                        .border(1.0f, t.colors.error)
                        .radius(t.sizes.radiusSmall)
                        .build();
                }
                components::input(inner, "claude.form.env.row." + idx + ".value")
                    .position(230.0f, 0.0f).size(contentWidth - 274.0f, kRowH)
                    .value(f.formEnvRows_[i].second).placeholder("值（字符串）")
                    .fontSize(core::theme::scaled(12.0f)).theme(themeTokens)
                    .onChange([fp = &f, i](const std::string& v) {
                        fp->formEnvRows_[i].second = v;
                    })
                    .onCancel([fp = &f] { fp->formOpen_ = false; })  // Esc=取消
                    .build();
                // S2.1 Danger Ghost：浅红底（error 20%）+ 红字，无实心红块；hover 红底白字由
                // ButtonVariant::Danger 默认实现（EUI-NEO button.h）。
                components::button(inner, "claude.form.env.row." + idx + ".del",
                                   components::ButtonVariant::Danger)
                    .position(contentWidth - 32.0f, 0.0f).size(32.0f, kRowH)
                    .icon(0xF00D)  // fa-xmark
                    .fontSize(core::theme::scaled(13.0f))
                    .theme(themeTokens)
                    .onClick([fp = &f, i] {
                        if (i < fp->formEnvRows_.size()) {
                            fp->formEnvRows_.erase(fp->formEnvRows_.begin() +
                                                   static_cast<long>(i));
                        }
                    })
                    .build();
            })
            .build();
    }

    // S3.9 #4：「+ 添加变量」Outline 次按钮 32px 高。y=356：滚动视口 116+232=348
    // 底 + 8px；再往下 h−121 是状态/错误行带，不冲突。
    components::button(ui, "claude.form.env.add", components::ButtonVariant::Outline)
        .position(28.0f, 356.0f).size(120.0f, 32.0f)
        .text("+ 添加变量").fontSize(core::theme::scaled(12.0f))
        .theme(themeTokens)
        .onClick([fp = &f] { fp->formEnvRows_.emplace_back(); })
        .build();
}

} // namespace

void drawProfileFormDialog(eui::Ui& ui, const eui::Screen& screen,
                           const core::theme::Tokens& t,
                           const components::theme::ThemeColorTokens& themeTokens,
                           FormState& f,
                           const FormSubmitHooks& hooks) {
    const float w = ui_kit::dialogWidthPx(ui_kit::DialogWidth::Form);
    // UAT6 O 批：最小窗 1000×640（页高 600）下弹窗 600 恒高填满全页、按钮出框；
// 540 档（600−60 余量）使弹窗在最小窗下不溢出、仍有呼吸区。三 tab 高度仍统一。
const float h = 540.0f;
    const bool isEdit = (f.formEditId_ != 0);

    // need156：壳改走标准弹窗壳（头区分隔线 + 底区细线 + 右锚按钮对）。内容区自
    // y=69 起（原 tab 行 y=52，整体 +17 平移）：tab 行与三页内容包进 body stack
    // 按原坐标系平移（stack 子元素相对栈原点定位，同 authfield ddwrap 用法），
    // 栈内行布局字面量零改动。
    ui_kit::DialogShellSpec shell;
    shell.id = "claude.dialog.form";
    shell.width = ui_kit::DialogWidth::Form;
    shell.height = h;
    shell.open = f.formOpen_;
    shell.title = isEdit ? "编辑 Profile" : "新建 Profile";
    shell.cancel = {"取消", [fp = &f] { fp->formOpen_ = false; }};
    // bug624：预检期间确认钮禁用（壳按 enabled 决定挂不挂 onClick），文案同步为
    // 「验证中…」——原态可点但 submitForm 静默 return，慢网络下感知卡死。
    shell.confirm.label =
        isEdit ? "保存" : (f.formPrechecking_ ? "验证中…" : "创建");
    shell.confirm.enabled = !f.formPrechecking_;
    shell.confirm.onClick = [fp = &f, hooks] { submitForm(*fp, hooks); };
    shell.onOpenChange = [fp = &f](bool v) { fp->formOpen_ = v; };

    ui_kit::drawDialogShell(ui, screen, shell, t, themeTokens,
                            [&](const ui_kit::DialogContentArea& area) {
        ui.stack("claude.dialog.form.body")
            .position(0.0f, area.y - 52.0f)
            .size(w, h - (area.y - 52.0f))
            .content([&] {
            // S3.10 弹窗级小 Tab：36 高/11.2 字；need#501（2026-11-24 翻案）定稿 B 底部下划线式
            {
                const char* kTabLabels[] = {"基础信息", "模型配置", "环境变量"};
                const float kTabW[] = {88.0f, 88.0f, 88.0f};
                constexpr float kTabH = ui_kit::kWtabSmallHeight;
                constexpr float kTabGap = 4.0f;
                constexpr float kTabY = 52.0f;
                float xPos = 28.0f;
                for (int i = 0; i < 3; ++i) {
                    ui_kit::wtab(ui, "claude.form.tabs." + std::to_string(i),
                                 kTabLabels[i], f.formTab_ == i, xPos, kTabY,
                                 kTabW[i], kTabH, t,
                                 [fp = &f, idx = i] { fp->formTab_ = idx; },
                                 ui_kit::kWtabSmallFontSize);
                    xPos += kTabW[i] + kTabGap;
                }
            }

            if (f.formTab_ == 0) {
                drawFormBasicTab(ui, w, t, themeTokens, isEdit, f);
            } else if (f.formTab_ == 1) {
                drawFormModelsTab(ui, w, t, themeTokens, f);
            } else {
                drawFormEnvTab(ui, w, t, themeTokens, f);
            }

            // 预检进度/错误（基础页之外也要看得到：预检期间允许停在模型/env 页）；
            // h−121 = 栈内坐标。bug625：与基础页同一行数口径，原固定 18 高画两行原因
            // 必被分隔线切断；模型页空闲时该槽让给页提示（need332⑥）。
            if (f.formTab_ != 0) {
                const std::string statusLine = f.formPrechecking_
                    ? std::string("正在验证可用性（连通性/凭证，最长 5 秒）…")
                    : f.formError_;
                const eui::Color statusColor = f.formPrechecking_
                    ? t.colors.info : t.colors.errorText;
                if (!statusLine.empty()) {
                    drawFormStatusText(ui, w, h - 121.0f, statusLine, statusColor);
                } else if (f.formTab_ == 1) {
                    drawFormStatusText(ui, w, h - 121.0f,
                        "显示名留空=剥除模型名 [1M]/[200K] 标记；槽位留空=不写入"
                        "该 env 键（用内置映射）",
                        t.colors.textTertiary);
                }
            }
            })
            .build();
    });
}

void drawDeleteConfirmDialog(eui::Ui& ui, const eui::Screen& screen,
                             const core::theme::Tokens& t,
                             const components::theme::ThemeColorTokens& themeTokens,
                             FormState& f,
                             const std::function<void(int64_t id)>& onConfirmDelete) {
    const float w = ui_kit::dialogWidthPx(ui_kit::DialogWidth::Compact);
    // need156：壳改走标准弹窗壳；190 低于壳最小 240 抬到下限（规范 §3.4），
    // 确认删除走壳危险变体（原 DangerSoft 级，语义同源）。
    const float h = 240.0f;

    ui_kit::DialogShellSpec shell;
    shell.id = "claude.dialog.delete";
    shell.width = ui_kit::DialogWidth::Compact;
    shell.height = h;
    shell.open = f.deleteConfirmOpen_;
    shell.title = "确认删除？";
    shell.dangerConfirm = true;
    shell.cancel = {"取消", [fp = &f] { fp->deleteConfirmOpen_ = false; }};
    shell.confirm = {"确认删除", [fp = &f, onConfirmDelete] {
        const int64_t id = fp->deleteTargetId_;
        fp->deleteConfirmOpen_ = false;
        onConfirmDelete(id);
    }};
    shell.onOpenChange = [fp = &f](bool v) { fp->deleteConfirmOpen_ = v; };

    ui_kit::drawDialogShell(ui, screen, shell, t, themeTokens,
                            [&](const ui_kit::DialogContentArea& area) {
            // 文本 wrap + 高 60：长 Profile 名换行，避免 EUI 文本不裁剪被画出右缘
            ui_kit::drawDialogText(
                ui, "claude.dialog.delete.msg", w,
                "将删除 Profile「" + f.deleteTargetName_ +
                    "」及其保存的 API Key，不可恢复。",
                t.sizes.fontSizeSmall, t.colors.textSecondary,
                {.y = area.y, .height = 60.0f, .lineHeight = 20.0f,
                 .wrap = true});
    });
}

} // namespace module::claude
