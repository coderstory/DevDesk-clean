// memory_module_modals.cpp
// 从 memory_module.cpp 拆出（2026-10-31）：四个弹窗——编辑、掩码、清空、向导。

#include "memory_module_internal.h"

#include <core/window/window_backend.h>  // setClipboardText（need298 矩阵 M12 复制全文）
#include <ui_kit/dialog_shell.h>

#include "module_memory/panel/memory_admin.h"

namespace module::memory {

void MemoryModule::composeEditDialog(eui::Ui& ui, const eui::Screen& screen,
                                     const core::theme::Tokens& t,
                                     const components::theme::ThemeColorTokens& ct) {
    if (editingId_.empty()) return;
    // need156：壳改走标准弹窗壳（头区分隔线 + 底区细线 + 右锚按钮对）；内容区
    // 自 y=69 起，按钮归底区（旧 .go 主钮 → 壳 .confirm，节点语义同源）。
    ui_kit::DialogShellSpec shell;
    shell.id = "memory.dialog.edit";
    shell.width = ui_kit::DialogWidth::Standard;
    // need531：内容驱动高（原定高 240）：提示 20 + 隙 8 + 输入 40 = 68
    shell.contentHeightProvider = ui_kit::dialogAutoHeight(68.0f);
    shell.open = true;
    shell.title = "编辑后接受";
    shell.cancel = {"取消", [this] { editingId_.clear(); }};
    shell.confirm = {"接受", [this] {
        const std::string id = editingId_;
        const std::string text = editText_;
        editingId_.clear();
        auto r = panel_.editThenAccept(id, text);
        if (r.isFail()) {
            showToast("未能执行", r.errorMessage(), true);
        } else {
            showToast("已接受", "编辑后的记忆已执行");
        }
    }};
    shell.onOpenChange = [this](bool v) {
        if (!v) editingId_.clear();
    };
    ui_kit::drawDialogShell(ui, screen, shell, t, ct,
                            [&](const ui_kit::DialogContentArea& area) {
        ui.text("memory.dialog.edit.hint")
            .position(area.x, area.y)
            .size(area.w, core::theme::scaled(20.0f))
            .text("修改记忆正文后接受；引擎将按新正文执行。")
            .fontSize(core::theme::scaled(12.0f))
            .lineHeight(core::theme::scaled(20.0f))
            .color(t.colors.textSecondary)
            .build();
        components::input(ui, "memory.dialog.edit.input")
            .position(area.x, area.y + 28.0f)
            .size(area.w, 40.0f)
            .value(editText_)
            .placeholder("记忆正文")
            .fontSize(core::theme::scaled(14.0f))
            .theme(ct)
            .onChange([this](const std::string& v) { editText_ = v; })
            .onCancel([this] { editingId_.clear(); })
            .build();
    });
}

void MemoryModule::composeMaskModal(eui::Ui& ui, const eui::Screen& screen,
                                    const core::theme::Tokens& t,
                                    const components::theme::ThemeColorTokens& ct) {
    if (!maskModalOpen_) return;
    // need156：壳改走标准弹窗壳；确认钮走壳危险变体（原 Danger 级，语义同源）。
    // need531：内容驱动高（原定高 240）——正文实占 64。
    ui_kit::DialogShellSpec shell;
    shell.id = "memory.dialog.mask";
    shell.width = ui_kit::DialogWidth::Standard;
    shell.contentHeightProvider = ui_kit::dialogAutoHeight(64.0f);
    shell.open = true;
    shell.title = "确认关闭脱敏？";
    shell.dangerConfirm = true;
    shell.cancel = {"取消", [this] { maskModalOpen_ = false; }};
    shell.confirm = {"仍要关闭", [this] {
        maskModalOpen_ = false;
        panel_.setSanitizeEnabled(false);
        showToast("脱敏已关闭", "内容将原样出机，用完请尽快重新开启", true);
    }};
    shell.onOpenChange = [this](bool v) {
        if (!v) maskModalOpen_ = false;
    };
    ui_kit::drawDialogShell(ui, screen, shell, t, ct,
                            [&](const ui_kit::DialogContentArea& area) {
        // 设计稿逐字文案（mask-modal）
        ui.text("memory.dialog.mask.body")
            .position(area.x, area.y)
            .size(area.w, core::theme::scaled(64.0f))
            .wrap()
            .text("关闭后，密钥/手机号等敏感信息将原样发送给云端大模型。"
                  "仅建议临时排查时使用，用完请及时重新开启。")
            .fontSize(core::theme::scaled(13.0f))
            .lineHeight(core::theme::scaled(20.0f))
            .color(t.colors.textSecondary)
            .build();
    });
}

void MemoryModule::composeClearModal(eui::Ui& ui, const eui::Screen& screen,
                                     const core::theme::Tokens& t,
                                     const components::theme::ThemeColorTokens& ct) {
    if (!clearModalOpen_) return;
    const auto snap = panel_.snapshot();
    // need156：壳改走标准弹窗壳；输入校验未武装（未输入「清除」）时主钮禁用
    //（规范 §4.3），武装后走壳危险变体。280 = 原 260 抬高：正文 64 + 输入 40
    // 在壳内容区（h−158）内放不下。
    const bool armed = clearInput_ == "清除";
    ui_kit::DialogShellSpec shell;
    shell.id = "memory.dialog.clear";
    shell.width = ui_kit::DialogWidth::Standard;
    shell.height = 280.0f;
    shell.open = true;
    shell.title = "清除全部记忆？";
    shell.dangerConfirm = true;
    shell.cancel = {"取消", [this] { clearModalOpen_ = false; }};
    shell.confirm.label = "确认清除";
    shell.confirm.enabled = armed;
    shell.confirm.onClick = [this, armed] {
        if (!armed) return;
        clearModalOpen_ = false;
        auto r = panel_.clearAllOwnStores();
        if (r.isFail()) {
            showToast("清除失败", r.errorMessage(), true);
        } else {
            showToast("已清除", "面板库已清空（引擎侧记忆不在本操作范围）", true);
        }
    };
    shell.onOpenChange = [this](bool v) {
        if (!v) clearModalOpen_ = false;
    };
    ui_kit::drawDialogShell(ui, screen, shell, t, ct,
                            [&](const ui_kit::DialogContentArea& area) {
        ui.text("memory.dialog.clear.body")
            .position(area.x, area.y)
            .size(area.w, core::theme::scaled(64.0f))
            .wrap()
            .text("将删除本机面板库全部 " +
                  std::to_string(snap->proposalTotal) +
                  " 条提案记录与全部消耗账面，操作不可恢复。"
                  "如确定，请在下方输入「清除」二字。")
            .fontSize(core::theme::scaled(13.0f))
            .lineHeight(core::theme::scaled(20.0f))
            .color(t.colors.textSecondary)
            .build();
        components::input(ui, "memory.dialog.clear.input")
            .position(area.x, area.y + 72.0f)
            .size(area.w, 40.0f)
            .value(clearInput_)
            .placeholder("输入：清除")
            .fontSize(core::theme::scaled(14.0f))
            .theme(ct)
            .onChange([this](const std::string& v) { clearInput_ = v; })
            .onCancel([this] { clearModalOpen_ = false; })
            .build();
    });
}

void MemoryModule::composeWizardModal(eui::Ui& ui, const eui::Screen& screen,
                                      const core::theme::Tokens& t,
                                      const components::theme::ThemeColorTokens& ct) {
    if (!wizardOpen_) return;
    panel_.refresh(true);  // 向导打开期间快步刷新，步骤文案跟着引擎状态走
    const auto snap = panel_.snapshot();
    const auto es = snap->engine;
    const auto state = es.state;
    const bool installing = state == TelememEngine::State::Preparing;
    const bool canStart = !installing && state != TelememEngine::State::Running;
    // need156：壳改走标准弹窗壳；原「关闭」/「开始安装 / 重试」两钮归底区
    // （.cancel / .confirm），内容区自 area.y=69 起、相对原 y=56 基线平移。
    ui_kit::DialogShellSpec shell;
    shell.id = "memory.dialog.wizard";
    shell.width = ui_kit::DialogWidth::Standard;
    shell.height = 348.0f;  // need:202：三步→四步，320+一行行距 28（设计 §9 裁定）
    shell.open = true;
    shell.title = "首次安装向导";
    shell.cancel = {"关闭", [this] { wizardOpen_ = false; }};
    shell.confirm.label =
        installing ? "安装中…"
                   : (state == TelememEngine::State::Running ? "重新运行安装检查"
                                                            : "开始安装 / 重试");
    shell.confirm.enabled = canStart;
    shell.confirm.onClick = [] { TelememEngine::global().startAsync(); };
    shell.onOpenChange = [this](bool v) {
        if (!v) wizardOpen_ = false;
    };
    ui_kit::drawDialogShell(ui, screen, shell, t, ct,
                            [&](const ui_kit::DialogContentArea& area) {
        // 步骤清单：检测 → venv+pip → 拉起 → 完成/失败（状态真接 TelememEngine）
        auto stepRow = [&](const char* id, float ry, const char* name,
                           const std::string& status, eui::Color color) {
            ui.text(std::string(id) + ".name")
                .position(area.x, area.y + ry)
                .size(180.0f, core::theme::scaled(22.0f))
                .text(name)
                .fontSize(core::theme::scaled(13.0f))
                .lineHeight(core::theme::scaled(22.0f))
                .fontWeight(600)
                .color(t.colors.textPrimary)
                .build();
            ui.text(std::string(id) + ".status")
                .position(area.x + 190.0f, area.y + ry)
                .size(area.w - 190.0f, core::theme::scaled(22.0f))
                .text(status)
                .fontSize(core::theme::scaled(12.0f))
                .lineHeight(core::theme::scaled(22.0f))
                .color(color)
                .build();
        };
        const auto pendingColor = t.colors.textTertiary;
        const auto okColor = t.colors.success;
        const auto doingColor = t.colors.warning;
        const auto failColor = t.colors.errorText;
        const bool idleLike = state == TelememEngine::State::Idle ||
                              state == TelememEngine::State::Stopped ||
                              state == TelememEngine::State::Failed;
        stepRow("memory.dialog.wizard.s1", 0.0f, "① Python 3.10~3.13",
                es.pythonFound
                    ? ("已检测（" + es.pythonVersion + "）")
                    : std::string(idleLike ? "未检测到——安装后重试" : "检测中…"),
                es.pythonFound
                    ? okColor
                    : (state == TelememEngine::State::Preparing ? doingColor
                                                                : failColor));
        stepRow("memory.dialog.wizard.s2", 28.0f, "② venv + pip 安装",
                state == TelememEngine::State::Preparing
                    ? (es.detail.empty() ? std::string("进行中…") : es.detail)
                    : (state == TelememEngine::State::Running
                           ? std::string("完成")
                           : std::string(idleLike ? "待开始" : "进行中…")),
                state == TelememEngine::State::Preparing
                    ? doingColor
                    : (state == TelememEngine::State::Running ? okColor
                                                              : pendingColor));
        // need:202 F-04：③ = embedding 本机包（四态映射设计 §4，文案/色槽见设计 §2.2）
        const std::string embedStatus = wizardEmbedStatusText(es);
        eui::Color embedColor = pendingColor;
        using ES = TelememEngine::EmbedState;
        switch (es.embedState) {
            case ES::Ready: embedColor = okColor; break;
            case ES::Downloading: embedColor = doingColor; break;
            case ES::Failed: embedColor = failColor; break;
            case ES::NeedDownload:
            case ES::Unknown: embedColor = pendingColor; break;
        }
        stepRow("memory.dialog.wizard.s3", 56.0f, "③ embedding 本机包",
                embedStatus, embedColor);
        // ④ 引擎拉起与健康检查（原③顺延；拉起/健康失败显红，设计 §6）
        const char* s4Status =
            state == TelememEngine::State::Running
                ? "运行中（127.0.0.1:8421）"
                : (state == TelememEngine::State::Failed ? "失败（见下方说明）"
                                                         : (idleLike ? "待开始"
                                                                     : "进行中…"));
        const auto s4Color =
            state == TelememEngine::State::Running
                ? okColor
                : (state == TelememEngine::State::Failed
                       ? failColor
                       : (state == TelememEngine::State::Preparing ? doingColor
                                                                   : pendingColor));
        stepRow("memory.dialog.wizard.s4", 84.0f, "④ 引擎拉起与健康检查",
                s4Status, s4Color);
        // 完成态 / 失败态 / 引导态（内容区相对原 y=176 基线平移）
        if (state == TelememEngine::State::Running) {
            ui.text("memory.dialog.wizard.done")
                .position(area.x, area.y + 120.0f)
                .size(area.w, core::theme::scaled(44.0f))
                .wrap()
                .text("安装完成，记忆引擎已在后台运行。关掉本向导即可正常使用。")
                .fontSize(core::theme::scaled(13.0f))
                .lineHeight(core::theme::scaled(20.0f))
                .color(okColor)
                .build();
        } else if (state == TelememEngine::State::Failed) {
            ui.text("memory.dialog.wizard.fail")
                .position(area.x, area.y + 120.0f)
                .size(area.w, core::theme::scaled(60.0f))
                .wrap()
                .text("安装失败：" + es.detail + "（可点「开始安装 / 重试」再跑一轮）")
                .fontSize(core::theme::scaled(13.0f))
                .lineHeight(core::theme::scaled(20.0f))
                .color(failColor)
                .build();
        } else {
            ui.text("memory.dialog.wizard.intro")
                .position(area.x, area.y + 120.0f)
                .size(area.w, core::theme::scaled(44.0f))
                .wrap()
                .text("本向导将检测 Python、创建虚拟环境并安装 telemem，"
                      "检查 embedding 本机包（llama-server + 模型）就位，"
                      "全程只写数据目录。")
                .fontSize(core::theme::scaled(13.0f))
                .lineHeight(core::theme::scaled(20.0f))
                .color(t.colors.textSecondary)
                .build();
        }
    });
}

// need:181（设计 §2.6）：引擎详情弹窗（#156 Standard 档）——说明文案 /
// 版本 / Python / 语义档 / 数据目录五段信息从状态带移入；语义档缺失行
// warning 加粗（异常态在弹窗内可见）；主操作（启停）留在状态带不进弹窗。
void MemoryModule::composeEngineDetailModal(eui::Ui& ui, const eui::Screen& screen,
                                            const core::theme::Tokens& t,
                                            const components::theme::ThemeColorTokens& ct) {
    if (!engineDetailOpen_) return;
    const auto snap = panel_.snapshot();
    const auto es = snap->engine;
    // need156：壳改走标准弹窗壳；「关闭」归底区 .cancel，内容区自 area.y=69 起
    //（原 y=56 基线整体 +13 平移，行距不变）。
    ui_kit::DialogShellSpec shell;
    shell.id = "memory.dialog.engine";
    shell.width = ui_kit::DialogWidth::Standard;
    shell.height = 372.0f;
    shell.open = true;
    shell.title = "telemem 记忆引擎";
    shell.cancel = {"关闭", [this] { engineDetailOpen_ = false; }};
    // need298 矩阵 M17：未安装态「首次安装向导」走壳新增左槽 thirdAction（按钮行
    // 左缘锚定、与右锚组同基线），删除原 area.y+h+33 手工偏移 hack（壳布局
    // 一改即错位）。
    const bool uninstalled = !es.embedReady || es.llamaMissing || !es.pythonFound;
    if (uninstalled) {
        shell.thirdAction = {"首次安装向导", [this] {
                                 engineDetailOpen_ = false;
                                 wizardOpen_ = true;
                                 TelememEngine::global().refreshEmbedProbe();
                             }};
    }
    shell.onOpenChange = [this](bool v) {
        if (!v) engineDetailOpen_ = false;
    };
    ui_kit::drawDialogShell(ui, screen, shell, t, ct,
                            [&](const ui_kit::DialogContentArea& area) {
        ui.text("memory.dialog.engine.desc")
            .position(area.x, area.y)
            .size(area.w, core::theme::scaled(40.0f))
            .wrap()
            .text(es.detail.empty()
                      ? std::string("它替 Claude 记住你的偏好和项目背景，聊天时自动带上，"
                                    "不用每次重复交代。")
                      : es.detail)
            .fontSize(core::theme::scaled(13.0f))
            .lineHeight(core::theme::scaled(19.0f))
            .color(es.state == TelememEngine::State::Failed ? t.colors.errorText
                                                            : t.colors.textSecondary)
            .build();
        // 分组行：标签 12 textTertiary + 值 12.5 textSecondary；语义档缺失 = warning 600
        auto row = [&](const std::string& id, float ry, const std::string& k,
                       const std::string& v, bool warnValue) {
            ui.text(id + ".k")
                .position(area.x, area.y + ry)
                .size(90.0f, core::theme::scaled(20.0f))
                .text(k)
                .fontSize(core::theme::scaled(12.0f))
                .lineHeight(core::theme::scaled(20.0f))
                .color(t.colors.textTertiary)
                .build();
            ui.text(id + ".v")
                .position(area.x + 90.0f, area.y + ry)
                .size(area.w - 90.0f, core::theme::scaled(20.0f))
                .text(v)
                .fontSize(core::theme::scaled(12.5f))
                .lineHeight(core::theme::scaled(20.0f))
                .fontWeight(warnValue ? 600 : 400)
                .color(warnValue ? t.colors.warning : t.colors.textSecondary)
                .build();
        };
        float ry = 48.0f;
        row("memory.dialog.engine.ver", ry, "版本", "v1.10.1", false);
        ry += core::theme::scaled(24.0f);
        row("memory.dialog.engine.python", ry, "Python",
            engineStatusPythonLine(es), false);
        ry += core::theme::scaled(24.0f);
        const std::string embedLine = engineStatusEmbedLine(es);
        row("memory.dialog.engine.embed", ry, "语义档",
            embedLine.empty() ? std::string("待引擎启动后就绪") : embedLine,
            es.llamaMissing);
        ry += core::theme::scaled(24.0f);
        row("memory.dialog.engine.dir", ry, "数据目录",
            truncateByAdvance(engine::memoryDataDir().generic_string(),
                              area.w - 90.0f - core::theme::scaled(12.5f),
                              core::theme::scaled(12.5f)),
            false);
        ry += core::theme::scaled(28.0f);
        // need:380 B-4：「跑评测」自主控台健康格并入详情弹窗（能力保留、入口收敛）。
        // 触发线读数一行（未评测 / 当前 pct% 达标或低于升级线）+ 右侧 96×28 按钮；
        // 引擎非 Running 或评测中禁用（IMP-114-5 同口径）。
        const int pct = snap->lastEval.recallPct;
        const int threshold = snap->settings.recallThresholdPct;
        const bool hasEval = pct >= 0;
        const bool below = hasEval && pct < threshold;
        const std::string evalLine =
            !hasEval
                ? "未评测 · 跑一轮出数"
                : ("当前 " + std::to_string(pct) + "%（升级线 " +
                   std::to_string(threshold) + "%）· " +
                   (below ? "低于升级线" : "达标"));
        row("memory.dialog.engine.eval", ry, "触发线", evalLine,
            below);
        const bool running = panel_.evalRunning();
        const bool clickable =
            !running && es.state == TelememEngine::State::Running;
        ui_kit::ButtonOptions runOpts;
        if (clickable) {
            runOpts.onClick = [this] {
                auto r = panel_.startEvalAsync();
                if (r.isFail()) {
                    showToast("评测未启动", r.errorMessage(), true);
                } else {
                    showToast("评测已启动",
                              "冻结 15 查询转测引擎检索（本机 embedding，零 API 费）");
                }
            };
        } else {
            runOpts.hasTextColorOverride = true;
            runOpts.textColorOverride = t.colors.textDisabled;
        }
        runOpts.hasBorderColor = true;
        runOpts.borderColor = t.colors.borderDefault;
        ui_kit::button(ui, "memory.dialog.engine.eval.run",
                       running ? "评测中…" : "跑评测",
                       ui_kit::ButtonLevel::Secondary,
                       area.x + area.w - 96.0f - 14.0f,
                       ry - core::theme::scaled(4.0f), 96.0f, 28.0f, t,
                       runOpts);
        // 未安装态「首次安装向导」已上移至壳 thirdAction 左槽（矩阵 M17，见上方 spec）。
    });
}

// need:183：审核卡「查看全文」只读弹窗。need298 矩阵 M12：原 multiline input 可打字
// 可删字但无 onChange——编辑静默丢失，交互语义自相矛盾；改只读 text 块 +
// 内滚（wrapContent 自测高），「复制全文」占壳主钮槽（setClipboardText，
// 同 agent_module_dialogs 先例），复制后弹窗不关。编辑通路仍走「编辑后接受」。
void MemoryModule::composeFullTextDialog(eui::Ui& ui, const eui::Screen& screen,
                                         const core::theme::Tokens& t,
                                         const components::theme::ThemeColorTokens& ct) {
    if (!textDialogOpen_) return;
    ui_kit::DialogShellSpec shell;
    shell.id = "memory.dialog.fulltext";
    shell.width = ui_kit::DialogWidth::Standard;
    shell.height = 420.0f;
    shell.open = true;
    shell.title = textDialogTitle_.empty() ? "提案全文" : textDialogTitle_;
    shell.cancel = {"关闭", [this] { textDialogOpen_ = false; }};
    shell.confirm = {"复制全文", [this] {
                         core::window::setClipboardText(textDialogBody_);
                         showToast("已复制", "提案全文已进剪贴板");
                     }};
    shell.onOpenChange = [this](bool v) {
        if (!v) textDialogOpen_ = false;
    };
    ui_kit::drawDialogShell(ui, screen, shell, t, ct,
                            [&](const ui_kit::DialogContentArea& area) {
                                components::scrollView(
                                    ui, "memory.dialog.fulltext.scroll")
                                    .position(area.x, area.y)
                                    .size(area.w, std::max(0.0f, area.h))
                                    .step(60.0f)
                                    .theme(ct)
                                    .contentKey(
                                        "memory.dialog.fulltext.scroll.w" +
                                        std::to_string(
                                            static_cast<int>(area.w)))
                                    .content([&](eui::Ui& inner, float cw,
                                                 float) {
                                        inner.text("memory.dialog.fulltext.body")
                                            .position(0.0f, 0.0f)
                                            .width(cw)
                                            .height(core::SizeValue::wrapContent())
                                            .wrap()
                                            .text(textDialogBody_)
                                            .fontSize(core::theme::scaled(13.0f))
                                            .lineHeight(core::theme::scaled(20.0f))
                                            .color(t.colors.textPrimary)
                                            .build();
                                    })
                                    .build();
                            });
}

// ── need260：记忆修剪/管理（列举 + 单删/批删/全清强确认）——全走既有引擎缝
//（listAll = get_memories，setMemoryForgotten = delete_memory），列举虚拟化。
void MemoryModule::refreshMemoryAdminList() {
    gateway::TelememHttpRetriever engine;
    auto items = engine.listAll(10000, 10000);
    memorySel_.clear();
    memoryAdminError_ = items.isFail() ? items.errorMessage() : std::string();
    memoryItems_.clear();
    if (items.isOk()) memoryItems_ = std::move(items.value());
}
// 单删 / 批删 / 全清共用：删完必刷新清单（选中集合随之清空）
void MemoryModule::runMemoryDelete(const std::vector<std::string>& ids, bool wipeAll) {
    gateway::TelememHttpRetriever engine;
    auto r = wipeAll ? memory_admin::deleteAll(engine)
                     : memory_admin::deleteMemories(engine, ids);
    showToast(r.isFail() ? "删除失败" : "已删除",
              r.isFail() ? r.errorMessage() : std::to_string(r.value()) + " 条记忆已删除（不可恢复）",
              r.isFail());
    refreshMemoryAdminList();
}
namespace {
void drawMemoryAdminRow(eui::Ui& ui, const core::theme::Tokens& t,
                        const gateway::MemoryListItem& it, const std::string& id,
                        float cw, float rowH, bool checked,
                        std::function<void()> onToggle, std::function<void()> onDel) {
    const float pickY = (rowH - 18.0f) * 0.5f, textW = std::max(60.0f, cw - 196.0f);
    ui_kit::cardPanel(ui, id + ".bg", 0.0f, 0.0f, cw, rowH, t.sizes.radiusSmall, t);
    ui.rect(id + ".pick").position(12.0f, pickY).size(18.0f, 18.0f).radius(t.sizes.radiusSmall)
        .color(checked ? t.colors.primary : t.colors.surface).onClick(std::move(onToggle))
        .border(1.0f, checked ? t.colors.primary : t.colors.borderDefault).build();
    ui.text(id + ".text").position(40.0f, 0.0f).size(textW, rowH).lineHeight(rowH)
        .text(truncateByAdvance(it.text, textW, core::theme::scaled(12.5f)))
        .fontSize(core::theme::scaled(12.5f)).verticalAlign(eui::VerticalAlign::Center)
        .color(t.colors.textPrimary).build();
    ui_kit::button(ui, id + ".del", "删除", ui_kit::ButtonLevel::Text, cw - 88.0f,
                   (rowH - 28.0f) * 0.5f, 76.0f, 28.0f, t, {std::move(onDel)});  // 单条删除
}
}  // namespace
void MemoryModule::composeMemoryAdminModal(eui::Ui& ui, const eui::Screen& screen,
                                           const core::theme::Tokens& t,
                                           const components::theme::ThemeColorTokens& ct) {
    if (!memoryAdminOpen_) return;
    const int count = static_cast<int>(memoryItems_.size());
    ui_kit::DialogShellSpec shell;
    shell.id = "memory.dialog.admin";
    shell.width = ui_kit::DialogWidth::Wide;
    shell.height = 480.0f;
    shell.open = true;
    shell.title = "管理记忆（" + std::to_string(count) + " 条）";
    shell.cancel = {"关闭", [this] { memoryAdminOpen_ = false; }};
    shell.confirm = {"删除所选", [this] {  // 选中集合 = 批删入口（单选同路径）
        runMemoryDelete({memorySel_.begin(), memorySel_.end()}, false);
    }};
    shell.confirm.enabled = !memorySel_.empty();
    shell.thirdAction = {"全清", [this] { memoryWipeInput_.clear(); memoryWipeOpen_ = true; }};
    shell.dangerThird = true;  // 全清走强确认弹层，不直接删
    shell.onOpenChange = [this](bool v) { if (!v) memoryAdminOpen_ = false; };
    ui_kit::drawDialogShell(ui, screen, shell, t, ct, [&](const ui_kit::DialogContentArea& a) {
        if (!memoryAdminError_.empty() || count == 0) {
            ui.text("memory.dialog.admin.empty").position(a.x, a.y).size(a.w, 48.0f).wrap()
                .text(memoryAdminError_.empty() ? std::string("引擎里暂无记忆")
                                               : "列举失败：" + memoryAdminError_)
                .fontSize(core::theme::scaled(12.0f)).lineHeight(core::theme::scaled(20.0f))
                .color(memoryAdminError_.empty() ? t.colors.textSecondary : t.colors.errorText)
                .build();
            return;
        }
        // 虚拟列表：占位撑全高，只建可见窗口行（同 md 树 visibleTreeRowRange）
        using core::theme::scaled;  // 本块行距/行高的缩放口径统一
        const float pitch = scaled(memory_admin::kRowPitch), rowH = scaled(memory_admin::kRowHeight);
        const float bodyH = static_cast<float>(count) * pitch - scaled(memory_admin::kRowGap);
        components::scrollView(ui, "memory.dialog.admin.scroll")
            .position(a.x, a.y).size(a.w, a.h).step(60.0f).theme(ct)
            .gap(scaled(memory_admin::kRowGap)).offset(memoryAdminScroll_)
            .composeOnScrollOffsetChange().onChange([this](float v) { memoryAdminScroll_ = v; })
            .contentHeightProvider([bodyH](float, float) { return bodyH; })
            .content([&](eui::Ui& inner, float cw, float vh) {
                inner.stack("memory.dialog.admin.vspacer").size(cw, bodyH).build();
                const auto range = memory_admin::visibleRowRange(
                    memoryItems_.size(), memoryAdminScroll_, vh, pitch);
                for (std::size_t i = range.first; i < range.second; ++i) {
                    const auto& it = memoryItems_[i];
                    const std::string id = "memory.dialog.admin.row." + std::to_string(i);
                    const bool checked = memorySel_.count(it.id) > 0;
                    inner.stack("memory.dialog.admin.slot." + std::to_string(i))
                        .position(0.0f, static_cast<float>(i) * pitch)
                        .ignoreLayout().size(cw, rowH).content([&] {
                            drawMemoryAdminRow(inner, t, it, id, cw, rowH, checked,
                                [this, mid = it.id, checked] {
                                    if (checked) memorySel_.erase(mid);
                                    else memorySel_.insert(mid);
                                },
                                [this, mid = it.id] { runMemoryDelete({mid}, false); });
                        }).build();
                }
            }).build();
    });
    if (!memoryWipeOpen_) return;  // 全清强确认：二次弹层 + 逐字「清除」才武装
    const bool armed = memory_admin::wipeArmed(memoryWipeInput_);
    ui_kit::DialogShellSpec wipe;
    wipe.id = "memory.dialog.wipe";
    wipe.width = ui_kit::DialogWidth::Compact;
    wipe.height = 290.0f;
    wipe.open = true;
    wipe.zIndex = 1200;  // 叠在管理弹层之上
    wipe.title = "删除全部记忆？";
    wipe.dangerConfirm = true;
    wipe.cancel = {"取消", [this] { memoryWipeOpen_ = false; }};
    wipe.confirm = {"确认全部删除", [this, armed] {
        if (!armed) return;
        memoryWipeOpen_ = false;
        runMemoryDelete({}, true);
    }, armed};
    wipe.onOpenChange = [this](bool v) { if (!v) memoryWipeOpen_ = false; };
    ui_kit::drawDialogShell(ui, screen, wipe, t, ct, [&](const ui_kit::DialogContentArea& a) {
        ui.text("memory.dialog.wipe.body").position(a.x, a.y).size(a.w, core::theme::scaled(64.0f))
            .wrap().text("将删除引擎中全部 " + std::to_string(memoryItems_.size()) +
                         " 条记忆，操作不可恢复。如确定，请在下方输入「清除」二字。")
            .fontSize(core::theme::scaled(13.0f)).lineHeight(core::theme::scaled(20.0f))
            .color(t.colors.textSecondary).build();
        components::input(ui, "memory.dialog.wipe.input").position(a.x, a.y + 72.0f)
            .size(a.w, 40.0f).value(memoryWipeInput_).placeholder("输入：清除")
            .fontSize(core::theme::scaled(14.0f)).theme(ct)
            .onChange([this](const std::string& v) { memoryWipeInput_ = v; })
            .onCancel([this] { memoryWipeOpen_ = false; }).build();
    });
}

} // namespace module::memory