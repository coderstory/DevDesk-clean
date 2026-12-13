// Markdown 模块·菜单轮询块（MarkdownModule 成员函数定义）：新建/删除/重命名弹窗、
// 右键菜单、磁盘轮询与外部修改冲突处理。
// 拆分第一步（抽编译单元）产物：类定义在 markdown_module_internal.h，
// 本文件只承载成员函数体，纯代码搬移，逻辑与签名零变化。

#include "markdown_module_internal.h"
#include <eui/dsl_layout.h>

#include <ui_kit/dialog_shell.h>  // bug165：新建笔记弹窗迁标准壳（need156）
#include <core/window/window_backend.h>  // bug547：预览复制 setClipboardText

#include <iterator>  // std::distance（check-std-includes：不靠传递包含）
#include <utility>  // std::move（check-std-includes：不靠传递包含）

namespace module::markdown {

void MarkdownModule::drawNewNoteDialog(eui::Ui& ui,
                       const eui::Screen& screen,
                       const core::theme::Tokens& t,
                       const components::theme::ThemeColorTokens& componentTheme) {
    (void)componentTheme;  // 壳与内容统一吃 wechat 令牌（页面暖橙 componentTheme 只喂页面主体）
    // M-1（UAT2 一审）：弹窗内控件统一 wechat 皮肤；页面暖橙 componentTheme
    // 有意只喂页面主体（compose/drawHeader 两处页面变量），popup 控件就地取 wechat 令牌。
    const auto wcTheme = core::theme::componentTokensWeChat(t);

    // bug165（need156 弹窗规范）：旧 DialogFrame 自排壳退役，迁标准壳
    // drawDialogShell（36b1f602 同 release 试点）：宽五档 Wide 640、头区分隔线 +
    // 底区细线 + 右锚按钮对、内容区 y=69 起；遮罩语义单一出口（components::dialog
    // 内置 backdrop）。节点 id 不变（.title/.input/.error/.confirm/.cancel/.panel/
    // .backdrop），测试面零迁移。
    ui_kit::DialogShellSpec shell;
    shell.id = "md.dialog.new";
    shell.width = ui_kit::DialogWidth::Wide;
    shell.height = 256.0f;
    shell.open = newNoteOpen_;
    shell.onOpenChange = [this](bool v) { newNoteOpen_ = v; };
    shell.title = "新建笔记";
    shell.cancel = {"取消", [this] { newNoteOpen_ = false; }};
    shell.confirm = {"创建", [this, &ui] { commitNewNote(ui); }};

    // bug604：开弹窗当帧聚焦名字框（requestFocus 帧末消费，目标须已在当帧树中）；
    // 关窗复位，重开再聚焦。只发一次，避免抢走用户移到别处的焦点。
    if (newNoteOpen_ && !newNoteFocusSeeded_) {
        newNoteFocusSeeded_ = true;
        ui.requestFocus("md.dialog.new.input.hit");
    }
    if (!newNoteOpen_) newNoteFocusSeeded_ = false;

    ui_kit::drawDialogShell(ui, screen, shell, t, wcTheme,
                            [&](const ui_kit::DialogContentArea& area) {
            const float x0 = area.x;      // 24：内容区内边距（规范 §3.2）
            const float innerW = area.w;  // w-48
            const float yBase = area.y;   // 69：内容区顶

            // 提示行用就地判据而非 newItemParentDir()（后者每帧 WARN 刷屏）
            const std::string newNoteParent =
                dirExistsOnDisk(newItemTargetDir_) ? newItemTargetDir_ : std::string();
            ui_kit::drawDialogText(ui, "md.dialog.new.hint", innerW + 2.0f * x0,
                                   "保存到：" +
                                       (newNoteParent.empty()
                                            ? std::string("根目录")
                                            : newNoteParent) +
                                       " · 名字可带子目录，如 工作/周会.md",
                                   t.sizes.fontSizeSmall, t.colors.textTertiary,
                                   {.y = yBase, .height = 18.0f, .lineHeight = 18.0f});

            components::input(ui, "md.dialog.new.input")
                .position(x0, yBase + 26.0f)
                .size(innerW, 44.0f)
                .value(newNoteName_)
                .placeholder("笔记名，可用 / 分文件夹，如 工作/周会")
                .fontSize(t.sizes.fontSizeBody)
                .theme(wcTheme)
                .onChange([this](const std::string& v) {
                    newNoteName_ = v;
                    newNoteError_.clear();  // 错误随下一次输入清除
                })
                .onEnter([this, &ui] { commitNewNote(ui); })
                // Esc=取消（关弹窗不落盘，同「取消」按钮）
                .onCancel([this] { newNoteOpen_ = false; })
                .build();

            // 内嵌红字错误行（校验/创建失败不走 toast）
            ui_kit::drawDialogText(ui, "md.dialog.new.error", innerW + 2.0f * x0,
                                   newNoteError_, 12.0f, t.colors.errorText,
                                   {.y = yBase + 76.0f, .height = 18.0f,
                                    .lineHeight = 18.0f, .skipIfEmpty = true});
    });
}

void MarkdownModule::drawNewFolderDialog(eui::Ui& ui,
                         const eui::Screen& screen,
                         const core::theme::Tokens& t,
                         const components::theme::ThemeColorTokens& componentTheme) {
    // M-1（UAT2 一审）：弹窗内控件（下拉/输入框）统一 wechat 皮肤。
    const auto wcTheme = core::theme::componentTokensWeChat(t);

    // 父目录候选：根目录 + 磁盘上每一级目录
    const auto candidates = folderParentCandidates();
    std::vector<std::string> parents;
    parents.reserve(candidates.size());
    for (const auto& c : candidates) parents.push_back(c.first);
    // 已不在候选 → 0 = 根目录（显示 == 行为）
    const int parentIdx = folderParentIndexFor(candidates, newFolderParentDir_);

    // need156：迁标准弹窗壳。高 320 保持（≥240 不抬），内容区实高 h−158=162，
    // 六段行距按内容区收紧（末尾错误行落在呼吸隙上方，不压底区细线）。
    ui_kit::DialogShellSpec shell;
    shell.id = "md.dialog.newfolder";
    shell.width = ui_kit::DialogWidth::Standard;
    shell.height = 320.0f;
    shell.open = newFolderOpen_;
    shell.title = "新建文件夹";
    shell.cancel = {"取消", [this] { newFolderOpen_ = false; }};
    shell.confirm = {"创建", [this] { commitNewFolder(); }};
    shell.onOpenChange = [this](bool v) {
        newFolderOpen_ = v;
        if (!v) newFolderParentOpen_ = false;  // 关弹窗顺手收下拉
    };

    // bug604：同新建笔记弹窗——开当帧聚焦文件夹名框，关窗复位
    if (newFolderOpen_ && !newFolderFocusSeeded_) {
        newFolderFocusSeeded_ = true;
        ui.requestFocus("md.dialog.newfolder.input.hit");
    }
    if (!newFolderOpen_) newFolderFocusSeeded_ = false;

    ui_kit::drawDialogShell(ui, screen, shell, t, wcTheme,
                            [&](const ui_kit::DialogContentArea& area) {
            // 文本行沿用 drawDialogText 的 dialogWidth 口径：宽 = 传入值 − 48 = area.w
            const float textW = area.w + ui_kit::kDialogBodyInsetX;

            // 提示行带上实际落点（= 当前上级目录），避免「显示 A 建到 B」。
            ui_kit::drawDialogText(ui, "md.dialog.newfolder.hint", textW,
                                   "创建在：" +
                                       parents[static_cast<size_t>(parentIdx)] +
                                       "/ · 空文件夹也会显示在树里",
                                   t.sizes.fontSizeSmall, t.colors.textTertiary,
                                   {.y = area.y, .height = 18.0f, .lineHeight = 18.0f});

            ui_kit::drawDialogText(ui, "md.dialog.newfolder.parent.label", textW, "父目录",
                                   12.0f, t.colors.textTertiary,
                                   {.y = area.y + 20.0f, .height = 16.0f,
                                    .lineHeight = 16.0f});

            // 下拉弹层自带 zIndex=20，包一层定位 stack 即可（随弹窗内容区平移）
            ui.stack("md.dialog.newfolder.parent")
                .position(area.x, area.y + 36.0f)
                .size(area.w, 40.0f)
                .content([&] {
                    components::dropdown(ui, "md.dialog.newfolder.parent.dd")
                        .size(area.w, 40.0f)
                        .items(parents)
                        .selected(parentIdx)
                        .placeholder("根目录")
                        .theme(wcTheme)
                        .open(newFolderParentOpen_)
                        .onOpenChange(
                            [this](bool v) { newFolderParentOpen_ = v; })
                        // 命中即按当帧候选的路径落状态（capture by value），列表后续变化不影响本次选择
                        .onChange([this, candidates](int idx) {
                            if (idx < 0 ||
                                static_cast<size_t>(idx) >= candidates.size()) {
                                return;
                            }
                            newFolderParentDir_ = candidates[static_cast<size_t>(idx)].second;
                        })
                        .build();
                })
                .build();

            ui_kit::drawDialogText(ui, "md.dialog.newfolder.name.label", textW, "文件夹名",
                                   12.0f, t.colors.textTertiary,
                                   {.y = area.y + 80.0f, .height = 16.0f,
                                    .lineHeight = 16.0f});

            components::input(ui, "md.dialog.newfolder.input")
                .position(area.x, area.y + 96.0f)
                .size(area.w, 44.0f)
                .value(newFolderName_)
                .placeholder("文件夹名，如 工作")
                .fontSize(t.sizes.fontSizeBody)
                .theme(wcTheme)
                .onChange([this](const std::string& v) {
                    newFolderName_ = v;
                    newFolderError_.clear();  // 错误随下一次输入清除
                })
                .onEnter([this] { commitNewFolder(); })
                // Esc=取消
                .onCancel([this] { newFolderOpen_ = false; })
                .build();

            // 内嵌红字错误行，同新建笔记弹窗
            ui_kit::drawDialogText(ui, "md.dialog.newfolder.error", textW, newFolderError_,
                                   12.0f, t.colors.errorText,
                                   {.y = area.y + 142.0f, .height = 18.0f,
                                    .lineHeight = 18.0f, .skipIfEmpty = true});
    });
}

void MarkdownModule::setPollIntervalMs(int64_t ms) {
    if (ms <= 0) return;
    pollIntervalMs_ = ms;
    if (service_) service_->setPollIntervalMsForTest(ms);
}

void MarkdownModule::pollDiskChangesIfDue() {
    if (!service_) return;

    // bug402/403：磁盘比对 + rescan 已整体挪到 MarkdownService 后台巡检线程，
    // 本帧只消费「索引有变化」标记 → 刷列表（用户路径零遍历，稳态帧零成本）。
    if (service_->consumeIndexDirty()) {
        listError_.clear();
        refreshList();
        checkCurrentNoteOnDisk();  // watcher 事件后即时外部修改检测（stat 级）
    }

    // 当前笔记的外部修改 / 删除检测：stat 级，保留节流周期
    const auto now = std::chrono::steady_clock::now();
    const auto sinceMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             now - lastPollAt_).count();
    if (sinceMs < pollIntervalMs_) return;
    lastPollAt_ = now;
    checkCurrentNoteOnDisk();
}

void MarkdownModule::checkCurrentNoteOnDisk() {
    if (currentPath_.empty() || conflictOpen_) return;
    auto m = service_->fileMtime(currentPath_);
    if (m.isFail()) {
        // 文件被外部删除：lastKnownMtime_ = -1 做已知缺失标记（防重复 toast）
        if (lastKnownMtime_ == -1) return;
        lastKnownMtime_ = -1;
        if (!editorDirty_) {
            currentPath_.clear();
            setEditorText(std::string());
            lastSavedText_.clear();
            outlineDirty_ = true;
            activeOutlineIdx_ = -1;
            saveViewState();  // 已删笔记不该在下次启动被恢复
            showToast("笔记已被删除", "当前笔记已从磁盘移除", true);
        } else {
            // 有未保存编辑：write() 会重建文件，提示一次即可
            showToast("笔记已被外部删除",
                      "保留的本地编辑会在保存时重新创建该文件", true);
        }
        return;
    }
    if (m.value() > lastKnownMtime_) {
        if (!editorDirty_) {
            // 无本地改动：静默重载
            reloadCurrentNote(true);
        } else {
            // 有未保存编辑：弹「重载 / 保留本地」选择（只弹一次）
            conflictOpen_ = true;
        }
    }
}

void MarkdownModule::reloadCurrentNote(bool silent) {
    auto r = service_->read(currentPath_);
    if (r.isFail()) {
        if (!silent) {
            showToast("重载失败", r.errorMessage(), true);
        }
        return;
    }
    // 步骤 1（setEditorText 之前）：记下活动块内容身份五元组
    struct CapturedBlock {
        bool valid = false;
        MdBlockKind kind = MdBlockKind::Paragraph;
        uint64_t hash = 0;
        int stableId = -1;
        size_t start = 0;
        size_t local = 0;   // 块内字节偏移（步骤 3 重定位要写回锚）
    } captured;
    if (mode_ == ViewMode::Live && liveCursorValid_ &&
        !blockModel_.blocks().empty()) {
        const size_t idx = mdLiveActiveBlockIndex(blockModel_, liveCursorByte_);
        const MdBlock& b = blockModel_.blocks()[idx];
        captured = {true, b.kind, b.hash, b.stableId, b.start,
                    mdLiveBlockLocalOffset(b, liveCursorByte_)};
    }
    setEditorText(r.value());
    // 步骤 3（setEditorText 之后、resetLiveUndoBaseline 之前）：两分支都
    // 显式写 liveCursorByte_，撤销基线才读到重定位后的字节。
    if (captured.valid) {
        const std::vector<MdBlock>& bs = blockModel_.blocks();
        const size_t newIdx =
            mdFindBlockByContent(bs, captured.kind, captured.hash,
                                 captured.stableId, captured.start);
        if (newIdx != std::string::npos) {
            // 命中：liveCursorByte_ = 新块起点 + 块内光标（钳进块长）。
            // liveInputStateFresh_ 与 liveFocusPending_ 成对（释放清焦点须同帧补发）。
            const MdBlock& nb = bs[newIdx];
            const size_t len = nb.end > nb.start ? nb.end - nb.start : 0;
            liveActiveBlock_ = newIdx;
            liveInputStart_ = nb.start;
            liveCursorByte_ = nb.start + std::min(captured.local, len);
            liveCursorValid_ = true;
            liveInputStateFresh_ = true;
            liveFocusPending_ = true;
        } else {
            // 零命中：内容被删改消失 / 文档变空。钳位到旧光标对应新块（保守选择）；
            // 文档变空时 blocks()[0] 越界，单列分支归零。
            if (bs.empty()) {
                liveActiveBlock_ = 0;
                liveInputStart_ = 0;
                liveCursorByte_ = 0;
            } else {
                const size_t clamped =
                    std::min(liveCursorByte_, blockModel_.text().size());
                liveActiveBlock_ = blockModel_.blockIndexAt(clamped);
                liveInputStart_ = bs[liveActiveBlock_].start;
                liveCursorByte_ = clamped;
            }
            liveCursorValid_ = true;
            liveInputStateFresh_ = true;
            liveFocusPending_ = true;
        }
    }
    // 外部重载 = 撤销基线换代（不换代时 Ctrl+Z 会把外部改动整篇盖回本地旧版）
    if (mode_ == ViewMode::Live) {
        resetLiveUndoBaseline();
    } else {
        liveUndoSeeded_ = false;
    }
    lastSavedText_ = editorText_;
    editorDirty_ = false;
    outlineDirty_ = true;
    activeOutlineIdx_ = -1;
    syncCurrentMtime();
    if (mode_ == ViewMode::Preview) syncPreviewOnEnter_ = true;
    if (silent) {
        // 静默重载必须弹 toast（屏幕内容变了）；冲突路径不弹
        //（action 点击后 toast 必关，立刻再弹会被 onDismiss 连带清掉）。
        showToast("检测到外部修改，已自动重载", currentPath_, false);
    }
    LOG_INFO("重载笔记: " + currentPath_);
}

void MarkdownModule::resolveConflict(bool reloadFromDisk) {
    conflictOpen_ = false;
    if (reloadFromDisk) {
        // 重载本身即可见反馈（action 点击后 toast 必关，立刻再弹会被清掉）
        reloadCurrentNote(false);
    } else {
        // 保留本地：基准 mtime 推到磁盘当前值，未保存编辑走自动保存链路
        syncCurrentMtime();
        LOG_INFO("冲突处理：保留本地编辑 " + currentPath_);
    }
}

void MarkdownModule::openFileContextMenu(const std::string& relPath, const eui::PointerEvent& ev) {
    ctxMenuPath_ = relPath;
    const core::MenuAnchor anchor = menuAnchorForPointerInPage(ev);
    ctxMenuX_ = anchor.x;
    ctxMenuY_ = anchor.y;
    ctxMenuOpen_ = true;
}

void MarkdownModule::openDirContextMenu(const std::string& relPath, const eui::PointerEvent& ev) {
    dirCtxPath_ = relPath;
    dirCtxRoot_ = relPath.empty();  // E1-b：根组行（路径 ""）也持合法菜单
    const core::MenuAnchor anchor = menuAnchorForPointerInPage(ev);
    ctxMenuX_ = anchor.x;
    ctxMenuY_ = anchor.y;
    dirCtxOpen_ = true;
}

void MarkdownModule::drawNoteContextMenu(eui::Ui& ui,
                         const eui::Screen& screen,
                         const core::theme::Tokens& t,
                         const components::theme::ThemeColorTokens& componentTheme) {
    // M-1（UAT2 一审）：右键菜单属 popup，统一 wechat 皮肤；页面暖橙
    // componentTheme 只喂页面主体。
    const auto wcTheme = core::theme::componentTokensWeChat(t);
// 无右键目标时跳过 build 并强制置关：否则组件不渲染 dismiss 层，
// 点击外部无处触发 onOpenChange(false)。
    if (ctxMenuPath_.empty()) {
        ctxMenuOpen_ = false;
        return;
    }
    components::contextMenu(ui, "md.ctx")
        .open(ctxMenuOpen_)
        .screen(screen.width, screen.height)
        .position(ctxMenuX_, ctxMenuY_)
        .autoWidth()  // 宽度按最宽项自适应
        .items({"重命名", "删除笔记"})
        .theme(wcTheme)
        .onSelect([this](int index) {
            if (index == 0) {
                renameOpen_ = true;
                renameTargetPath_ = ctxMenuPath_;
                renameInput_ = ctxMenuPath_;  // 预填相对路径（含文件夹）
                renameError_.clear();         // 打开清残留错误
            } else if (index == 1) {
                deleteConfirmOpen_ = true;
                deleteTargetPath_ = ctxMenuPath_;
            }
        })
        .onOpenChange([this](bool v) { ctxMenuOpen_ = v; })
        .build();
}

void MarkdownModule::drawFolderContextMenu(eui::Ui& ui,
                            const eui::Screen& screen,
                            const core::theme::Tokens& t,
                            const components::theme::ThemeColorTokens& componentTheme) {
    // 与笔记右键菜单同款 wechat 皮肤；两菜单互斥（笔记菜单开着时强制关目录菜单）
    const auto wcTheme = core::theme::componentTokensWeChat(t);
    if (ctxMenuOpen_) {
        dirCtxOpen_ = false;
        return;
    }
    // E1-b（need297 批次E）：根组行右键（dirCtxPath_="" 且 dirCtxRoot_）= 合法菜单，
    // 仅「新建子目录」——根不能重命名/删除，新建子笔记走树顶既有按钮；非根且路径
    // 空 = 无右键目标，强制置关（不 build 则无 dismiss 层，点击外部无处关闭）
    if (dirCtxPath_.empty() && !dirCtxRoot_) {
        dirCtxOpen_ = false;
        return;
    }
    const bool rootCtx = dirCtxPath_.empty();
    components::contextMenu(ui, "md.dir.ctx")
        .open(dirCtxOpen_)
        .screen(screen.width, screen.height)
        .position(ctxMenuX_, ctxMenuY_)
        .autoWidth()  // 宽度按最宽项自适应
        .items(rootCtx ? std::vector<std::string>{"新建子目录"}
                       : std::vector<std::string>{"新建子目录", "新建子笔记",
                                                  "重命名", "删除"})
        .theme(wcTheme)
        .onSelect([this](int index) {
            if (index == 0) {
                // 新建子目录：弹窗的上级目录预置为右键的文件夹，并展开它
                collapsedDirs_.erase(dirCtxPath_);
                ++treeRowsCollapsedRev_;  // 行模型缓存失效（展开）
                newFolderOpen_ = true;
                newFolderName_.clear();
                newFolderError_.clear();
                newFolderParentDir_ = dirCtxPath_;
                newFolderParentOpen_ = false;
            } else if (index == 1) {
                // 新建子笔记：新建落点改到右键的文件夹，并展开它
                collapsedDirs_.erase(dirCtxPath_);
                ++treeRowsCollapsedRev_;  // 行模型缓存失效（展开）
                newItemTargetDir_ = dirCtxPath_;
                selectDir(dirCtxPath_);
                openNewNoteDialog();
            } else if (index == 2) {
                dirRenameOpen_ = true;
                dirRenameTargetPath_ = dirCtxPath_;
                // 同级改名：预填文件夹名本身（不含父路径，含 / 会报错）
                const size_t slash = dirCtxPath_.rfind('/');
                dirRenameInput_ =
                    slash == std::string::npos
                        ? dirCtxPath_
                        : dirCtxPath_.substr(slash + 1);
                dirRenameError_.clear();  // 打开清残留错误
            } else if (index == 3) {
                // 删除判定：递归数 .md；非空 → 明确提示不静默，空 → 确认弹窗
                if (!service_) return;
                auto cnt = service_->folderNoteCount(dirCtxPath_);
                if (cnt.isFail()) {
                    showToast("删除失败",
                              "「" + dirCtxPath_ + "」" + cnt.errorMessage(),
                              true);
                    return;
                }
                if (cnt.value() > 0) {
                    showToast("不能删除",
                              "文件夹「" + dirCtxPath_ + "」内有 " +
                                  std::to_string(cnt.value()) + " 篇笔记",
                              true);
                    return;
                }
                dirDeleteConfirmOpen_ = true;
                dirDeleteTargetPath_ = dirCtxPath_;
            }
        })
        .onOpenChange([this](bool v) { dirCtxOpen_ = v; })
        .build();
}

std::vector<components::ContextMenuItem> MarkdownModule::buildTableMenuItems() {
    std::vector<components::ContextMenuItem> rowItems;
    for (int r = 1; r <= 6; ++r) {
        std::vector<components::ContextMenuItem> colItems;
        for (int c = 1; c <= 8; ++c) {
            colItems.emplace_back(std::to_string(c) + " 列");
        }
        rowItems.emplace_back(std::to_string(r) + " 行", std::move(colItems));
    }
    std::vector<components::ContextMenuItem> items;
    items.emplace_back("插入表格", std::move(rowItems));
    return items;
}

void MarkdownModule::drawEditorContextMenu(eui::Ui& ui,
                           const eui::Screen& screen,
                           const core::theme::Tokens& t,
                           const components::theme::ThemeColorTokens& componentTheme) {
    // M-1（UAT2 一审）：编辑器右键菜单属 popup，统一 wechat 皮肤。
    const auto wcTheme = core::theme::componentTokensWeChat(t);
    // 只在打开时构建（关闭态无覆盖层残留）
    if (!editorCtxOpen_) return;
    // bug605②：标准文本编辑动作 + 分隔线 + 插入表格级联。文本动作的 action
    // 自带 &ui 捕获（item.action 在 onClick 时同步调用，与 onSelectPath 同帧）。
    std::vector<components::ContextMenuItem> items;
    const char* labels[] = {"全选", "剪切", "复制", "粘贴"};
    for (int i = 0; i < 4; ++i) {
        items.emplace_back(labels[i],
                           [this, &ui, i] { editorClipboardAction(ui, i); });
    }
    items.emplace_back(components::ContextMenuItem::separatorItem());
    auto tableItems = buildTableMenuItems();
    items.insert(items.end(), std::make_move_iterator(tableItems.begin()),
                 std::make_move_iterator(tableItems.end()));
    components::contextMenu(ui, "md.editor.ctx")
        .open(editorCtxOpen_)
        .screen(screen.width, screen.height)
        .position(editorCtxX_, editorCtxY_)
        .autoWidth()  // 宽度按最宽项自适应
        .items(std::move(items))
        .theme(wcTheme)
        .onSelectPath([this, &ui](const std::vector<int>& path) {
            // path = [5(插入表格), 行下标, 列下标]（0-3 文本 + 4 分隔 → 表格在 5）
            if (path.size() == 3 && path[0] == 5) {
                insertTableAtCursor(ui, path[1] + 1, path[2] + 1);
            }
        })
        .onOpenChange([this](bool v) { editorCtxOpen_ = v; })
        .build();
}

// need550：预览复制单点（右键菜单 / 拖选松手 / Ctrl+C 共用本路径）。
// setClipboardText 无返回值 → 留痕（回读校验空口，notepad 先例）。
void MarkdownModule::copyPreviewText(const std::string& text,
                                     const std::string& what) {
    if (text.empty()) return;
    core::window::setClipboardText(text);
    LOG_INFO("预览复制: " + what + " " + std::to_string(text.size()) + " 字节");
    showToast("已复制到剪贴板", what, false);
}

// bug547：预览区渲染文本无选区 API（框架 selection 面仅 components::input），
// 复制契约 = 块右键菜单（本段 / 全文 Markdown 源文）。右键块源文在开菜单时
// 快照，菜单选择复制快照（开菜单期间文档可能被外部重载，快照语义更稳）。
void MarkdownModule::openPreviewContextMenu(size_t blockIndex,
                            const components::MouseEvent& ev) {
    if (blockModel_.text() != editorText_) blockModel_.update(editorText_);
    const auto& blocks = blockModel_.blocks();
    if (blockIndex >= blocks.size()) return;
    const MdBlock& b = blocks[blockIndex];
    previewCtxText_ = editorText_.substr(b.start, b.end - b.start);
    if (previewCtxText_.empty()) return;
    // 指针逻辑坐标（窗口系）→ 页面坐标（同 menuAnchorForPointerInPage 口径）
    const ::core::Router* router = ::core::appRouter();
    const core::MenuAnchor a = ::core::menuAnchorForPointer(
        ev.globalX, ev.globalY, router ? router->pageOriginX() : 0.0f, 0.0f,
        1.0f);
    previewCtxX_ = a.x;
    previewCtxY_ = a.y;
    previewCtxOpen_ = true;
}

void MarkdownModule::drawPreviewContextMenu(
                           eui::Ui& ui,
                           const eui::Screen& screen,
                           const core::theme::Tokens& t,
                           const components::theme::ThemeColorTokens& componentTheme) {
    (void)componentTheme;  // popup 统一 wechat 皮肤（同编辑器菜单口径）
    if (!previewCtxOpen_) return;
    const auto wcTheme = core::theme::componentTokensWeChat(t);
    components::contextMenu(ui, "md.preview.ctx")
        .open(previewCtxOpen_)
        .screen(screen.width, screen.height)
        .position(previewCtxX_, previewCtxY_)
        .autoWidth()
        .items(std::vector<std::string>{"复制本段", "复制全文"})
        .theme(wcTheme)
        .onSelect([this](int index) {
            const std::string text =
                index == 0 ? previewCtxText_ : editorText_;
            copyPreviewText(text, index == 0 ? "本段 Markdown 源文"
                                             : "全文 Markdown 源文");
        })
        .onOpenChange([this](bool v) { previewCtxOpen_ = v; })
        .build();
}

void MarkdownModule::insertTableAtCursor(eui::Ui& ui, int rows, int cols) {
    using InputState = components::input_detail::InputModel::InputState;
    if (!service_ || currentPath_.empty()) return;
    if (ui.find(kEditorInputHitId) == nullptr) return;  // 预览态无编辑器
    auto& st = ui.state<InputState>(kEditorInputId);
    EditBuffer buf{st.text, st.cursor, st.selectionStart, st.selectionEnd};
    module::markdown::applyInsertTable(buf, rows, cols);
    commitEditBuffer(ui, buf);
    ui.requestFocus(kEditorInputHitId);
}

void MarkdownModule::drawDeleteDialog(eui::Ui& ui,
                      const eui::Screen& screen,
                      const core::theme::Tokens& t,
                      const components::theme::ThemeColorTokens& componentTheme) {
    // need156：迁标准弹窗壳；高 200 低于下限 → 按规范 §3.4 抬到 240。
    // 确认钮走壳危险变体（原 DangerThemed，语义同源）。
    const auto wcTheme = core::theme::componentTokensWeChat(t);
    ui_kit::DialogShellSpec shell;
    shell.id = "md.dialog.del";
    shell.width = ui_kit::DialogWidth::Standard;
    shell.height = 240.0f;
    shell.open = deleteConfirmOpen_;
    shell.title = "删除笔记";
    shell.dangerConfirm = true;
    shell.cancel = {"取消", [this] { deleteConfirmOpen_ = false; }};
    shell.confirm = {"删除", [this] { doDeleteNote(); }};
    shell.onOpenChange = [this](bool v) { deleteConfirmOpen_ = v; };

    ui_kit::drawDialogShell(ui, screen, shell, t, wcTheme,
                            [&](const ui_kit::DialogContentArea& area) {
            // 文本行沿用 drawDialogText 的 dialogWidth 口径：宽 = 传入值 − 48 = area.w
            ui_kit::drawDialogText(
                ui, "md.dialog.del.body", area.w + ui_kit::kDialogBodyInsetX,
                "将删除笔记「" + deleteTargetPath_ + "」及其磁盘文件，不可恢复。",
                t.sizes.fontSizeBody - 1.0f, t.colors.textSecondary,
                {.y = area.y, .height = 40.0f, .lineHeight = 20.0f, .wrap = true});
    });
}

void MarkdownModule::drawRenameDialog(eui::Ui& ui,
                      const eui::Screen& screen,
                      const core::theme::Tokens& t,
                      const components::theme::ThemeColorTokens& componentTheme) {
    // M-1（UAT2 一审）：同类的第七处——重命名弹窗输入框此前也漏吃页面暖橙，
    // 逐处 Read 核对 popup 控件时补上（frame/buttons 本已是 wechat）。
    const auto wcTheme = core::theme::componentTokensWeChat(t);

    // need156：迁标准弹窗壳；高 220 低于下限 → 抬到 240（内容区实高 h−158=82）。
    ui_kit::DialogShellSpec shell;
    shell.id = "md.dialog.rename";
    shell.width = ui_kit::DialogWidth::Standard;
    shell.height = 240.0f;
    shell.open = renameOpen_;
    shell.title = "重命名笔记";
    shell.cancel = {"取消", [this] { renameOpen_ = false; }};
    shell.confirm = {"重命名", [this] { commitRenameNote(); }};
    shell.onOpenChange = [this](bool v) { renameOpen_ = v; };

    // bug604：开弹窗当帧聚焦重命名输入框，关窗复位
    if (renameOpen_ && !renameFocusSeeded_) {
        renameFocusSeeded_ = true;
        ui.requestFocus("md.dialog.rename.input.hit");
    }
    if (!renameOpen_) renameFocusSeeded_ = false;

    ui_kit::drawDialogShell(ui, screen, shell, t, wcTheme,
                            [&](const ui_kit::DialogContentArea& area) {
            // 文本行沿用 drawDialogText 的 dialogWidth 口径：宽 = 传入值 − 48 = area.w
            const float textW = area.w + ui_kit::kDialogBodyInsetX;
            ui_kit::drawDialogText(ui, "md.dialog.rename.hint", textW,
                                   "相对笔记目录；填「工作/新名」可同时移动。"
                                   "笔记一律以 .md 结尾：不写会自动补上",
                                   t.sizes.fontSizeSmall, t.colors.textTertiary,
                                   {.y = area.y, .height = 18.0f, .lineHeight = 18.0f});
            components::input(ui, "md.dialog.rename.input")
                .position(area.x, area.y + 20.0f)
                .size(area.w, 44.0f)
                .value(renameInput_)
                .placeholder("新名字或新路径")
                .fontSize(t.sizes.fontSizeBody)
                .theme(wcTheme)
                .onChange([this](const std::string& v) {
                    renameInput_ = v;
                    renameError_.clear();  // 错误随下一次输入清除
                })
                .onEnter([this] { commitRenameNote(); })
                // Esc=取消（关弹窗不改名）
                .onCancel([this] { renameOpen_ = false; })
                .build();
            // 校验/落盘失败内嵌红字，弹窗保持打开让用户改输入
            ui_kit::drawDialogText(ui, "md.dialog.rename.error", textW, renameError_,
                                   12.0f, t.colors.errorText,
                                   {.y = area.y + 64.0f, .height = 18.0f,
                                    .lineHeight = 18.0f, .skipIfEmpty = true});
    });
}

void MarkdownModule::doDeleteNote() {
    const std::string path = deleteTargetPath_;
    deleteConfirmOpen_ = false;
    deleteTargetPath_.clear();
    if (!service_ || path.empty()) return;
    auto r = service_->remove(path);
    if (r.isFail()) {
        LOG_ERROR("删除笔记失败 " + path + ": " + r.errorMessage());
        showToast("删除失败", "「" + path + "」" + r.errorMessage(), true);
        return;
    }
    // bug605③：wasCurrent / idx 必须在「清空 currentPath_ + erase」之前取——
    // 清空后再比 `currentPath_ == path` 恒 false，邻 tab 永不激活（编辑区留空态）。
    const bool wasCurrent = (currentPath_ == path);
    const auto it = std::find(openNotes_.begin(), openNotes_.end(), path);
    const size_t idx =
        it != openNotes_.end()
            ? static_cast<size_t>(std::distance(openNotes_.begin(), it))
            : 0;
    // 删的是当前笔记 → 清空编辑器并清 dirty：文件已不存在，未保存编辑作废，
    // 不做「删了又写回去」的复活。
    if (wasCurrent) {
        currentPath_.clear();
        setEditorText(std::string());
        lastSavedText_.clear();
        editorDirty_ = false;
        saveFailed_ = false;
        saveViewState();  // 删的是当前笔记 → 视图状态同步清空
        saveBackoffMs_ = 0;
        outlineDirty_ = true;
        activeOutlineIdx_ = -1;
        currentTags_.clear();
        lastKnownMtime_ = 0;
        conflictOpen_ = false;
    }
    // 删的是当前笔记且还有别的 tab 时，按 closeTab 同款规则激活邻 tab
    //（同下标 = 原右邻；右缘 = 末个 = 原左邻）。否则 tab 条还在、编辑区却回空态，
    // 呈「有 tab 没打开」的矛盾态。
    if (it != openNotes_.end()) openNotes_.erase(it);
    if (wasCurrent && !openNotes_.empty()) {
        openNote(openNotes_[std::min(idx, openNotes_.size() - 1)]);
    }
    refreshList();
    showToast("已删除笔记", fs::path(path).filename().string(), false);
    LOG_INFO("已删除笔记: " + path);
    core::event::bus().emit(core::event::kMdDeleted);
}

void MarkdownModule::commitRenameNote() {
    std::string target = renameInput_;
    while (!target.empty() && (target.front() == ' ' || target.front() == '\t')) {
        target.erase(target.begin());
    }
    while (!target.empty() &&
           (target.back() == ' ' || target.back() == '\t' ||
            target.back() == '\r' || target.back() == '\n')) {
        target.pop_back();
    }
    if (target.empty()) {
        // 空名内嵌红字（统一各弹窗校验反馈），弹窗保持打开让用户重填
        renameError_ = "新名字不能为空";
        return;
    }
    if (!service_ || renameTargetPath_.empty()) {
        renameOpen_ = false;
        return;
    }
    if (!MarkdownService::isSafeNewNotePath(target)) {
        renameError_ =
            "名称不合法：不支持绝对路径、盘符（如 C:）或 ..，请用相对路径";
        return;  // 弹窗保持打开让用户改
    }
    if (const std::string policyErr = MarkdownService::noteNamePolicyError(target);
        !policyErr.empty()) {
        renameError_ = policyErr;  // E1-d：保留名/长度预检（弹窗保持打开让用户改）
        return;
    }
    // 扩展名只在 service 层规范化，且是追加而非替换 ——
    // 索引/树/搜索只认 .md，替换会静默丢用户敲进去的字符。
    auto r = service_->rename(renameTargetPath_, target);
    if (r.isFail()) {
        LOG_ERROR("重命名笔记失败 " + renameTargetPath_ + " → " + target +
                  ": " + r.errorMessage());
        renameError_ = "重命名失败：" + r.errorMessage();
        return;
    }
    const std::string oldPath = renameTargetPath_;
    const std::string newPath = r.value();
    renameOpen_ = false;
    renameTargetPath_.clear();
    renameInput_.clear();
    renameError_.clear();
    if (currentPath_ == oldPath) {
        // 编辑器继续跟随（未保存编辑的自动保存写到新路径）
        currentPath_ = newPath;
        syncCurrentMtime();
        saveViewState();  // 重命名后恢复新路径
    }
    // 方案 A：标签页列表中的旧路径也同步重命名为新路径
    for (auto& p : openNotes_) {
        if (p == oldPath) p = newPath;
    }
    refreshList();
    showToast("已重命名", newPath, false);
    LOG_INFO("重命名笔记: " + oldPath + " → " + newPath);
    core::event::bus().emit(core::event::kMdRenamed);
}

void MarkdownModule::drawFolderDeleteDialog(eui::Ui& ui,
                             const eui::Screen& screen,
                             const core::theme::Tokens& t,
                             const components::theme::ThemeColorTokens& componentTheme) {
    // need156：迁标准弹窗壳（原复用的笔记删除弹窗同款基建）；高 200 低于下限 →
    // 抬到 240。确认钮走壳危险变体（原 DangerThemed）。
    const auto wcTheme = core::theme::componentTokensWeChat(t);
    ui_kit::DialogShellSpec shell;
    shell.id = "md.dialog.deldir";
    shell.width = ui_kit::DialogWidth::Standard;
    shell.height = 240.0f;
    shell.open = dirDeleteConfirmOpen_;
    shell.title = "删除文件夹";
    shell.dangerConfirm = true;
    shell.cancel = {"取消", [this] { dirDeleteConfirmOpen_ = false; }};
    shell.confirm = {"删除", [this] { doDeleteFolder(); }};
    shell.onOpenChange = [this](bool v) { dirDeleteConfirmOpen_ = v; };

    ui_kit::drawDialogShell(ui, screen, shell, t, wcTheme,
                            [&](const ui_kit::DialogContentArea& area) {
            // 文本行沿用 drawDialogText 的 dialogWidth 口径：宽 = 传入值 − 48 = area.w
            ui_kit::drawDialogText(
                ui, "md.dialog.deldir.body", area.w + ui_kit::kDialogBodyInsetX,
                "将删除文件夹「" + dirDeleteTargetPath_ + "」及其全部子文件夹，不可恢复。",
                t.sizes.fontSizeBody - 1.0f, t.colors.textSecondary,
                {.y = area.y, .height = 40.0f, .lineHeight = 20.0f, .wrap = true});
    });
}

void MarkdownModule::drawFolderRenameDialog(eui::Ui& ui,
                             const eui::Screen& screen,
                             const core::theme::Tokens& t,
                             const components::theme::ThemeColorTokens& componentTheme) {
    // 复用笔记重命名弹窗同款基建；差异只在标题/提示/同级改名校验
    const auto wcTheme = core::theme::componentTokensWeChat(t);

    // need156：迁标准弹窗壳；高 220 低于下限 → 抬到 240（内容区实高 h−158=82）。
    ui_kit::DialogShellSpec shell;
    shell.id = "md.dialog.renamedir";
    shell.width = ui_kit::DialogWidth::Standard;
    shell.height = 240.0f;
    shell.open = dirRenameOpen_;
    shell.title = "重命名文件夹";
    shell.cancel = {"取消", [this] { dirRenameOpen_ = false; }};
    shell.confirm = {"重命名", [this] { commitRenameFolder(); }};
    shell.onOpenChange = [this](bool v) { dirRenameOpen_ = v; };

    // bug604：开弹窗当帧聚焦文件夹重命名输入框，关窗复位
    if (dirRenameOpen_ && !dirRenameFocusSeeded_) {
        dirRenameFocusSeeded_ = true;
        ui.requestFocus("md.dialog.renamedir.input.hit");
    }
    if (!dirRenameOpen_) dirRenameFocusSeeded_ = false;

    ui_kit::drawDialogShell(ui, screen, shell, t, wcTheme,
                            [&](const ui_kit::DialogContentArea& area) {
            // 文本行沿用 drawDialogText 的 dialogWidth 口径：宽 = 传入值 − 48 = area.w
            const float textW = area.w + ui_kit::kDialogBodyInsetX;
            ui_kit::drawDialogText(ui, "md.dialog.renamedir.hint", textW,
                                   "同级改名：只改文件夹名，新名不能包含 /",
                                   t.sizes.fontSizeSmall, t.colors.textTertiary,
                                   {.y = area.y, .height = 18.0f, .lineHeight = 18.0f});
            components::input(ui, "md.dialog.renamedir.input")
                .position(area.x, area.y + 20.0f)
                .size(area.w, 44.0f)
                .value(dirRenameInput_)
                .placeholder("新文件夹名")
                .fontSize(t.sizes.fontSizeBody)
                .theme(wcTheme)
                .onChange([this](const std::string& v) {
                    dirRenameInput_ = v;
                    dirRenameError_.clear();  // 错误随下一次输入清除
                })
                .onEnter([this] { commitRenameFolder(); })
                // Esc=取消（关弹窗不改名）
                .onCancel([this] { dirRenameOpen_ = false; })
                .build();
            // 校验/落盘失败内嵌红字，弹窗保持打开让用户改输入
            ui_kit::drawDialogText(ui, "md.dialog.renamedir.error", textW, dirRenameError_,
                                   12.0f, t.colors.errorText,
                                   {.y = area.y + 64.0f, .height = 18.0f,
                                    .lineHeight = 18.0f, .skipIfEmpty = true});
    });
}

void MarkdownModule::doDeleteFolder() {
    const std::string path = dirDeleteTargetPath_;
    dirDeleteConfirmOpen_ = false;
    dirDeleteTargetPath_.clear();
    if (!service_ || path.empty()) return;
    auto r = service_->deleteFolder(path);
    if (r.isFail()) {
        LOG_ERROR("删除文件夹失败 " + path + ": " + r.errorMessage());
        showToast("删除失败", "「" + path + "」" + r.errorMessage(), true);
        return;
    }
    // 选中目录/新建落点若在被删子树内 → 复位到根目录（落点保持有效）。
    // selectedDir_ 的状态语义不变，只做失效兜底。
    if (selectedDir_ == path || selectedDir_.rfind(path + "/", 0) == 0) {
        selectDir("");
    }
    refreshList();
    showToast("已删除文件夹", path, false);
    LOG_INFO("已删除文件夹: " + path);
}

void MarkdownModule::commitRenameFolder() {
    std::string target = dirRenameInput_;
    while (!target.empty() && (target.front() == ' ' || target.front() == '\t')) {
        target.erase(target.begin());
    }
    while (!target.empty() &&
           (target.back() == ' ' || target.back() == '\t' ||
            target.back() == '\r' || target.back() == '\n')) {
        target.pop_back();
    }
    if (target.empty()) {
        dirRenameError_ = "新名字不能为空";
        return;
    }
    if (!service_) {
        dirRenameOpen_ = false;
        return;
    }
    if (dirRenameTargetPath_.empty()) {
        // 根目录不能重命名（服务层同文案兜底）：内嵌红字提示，不静默关弹窗——
        // 用户动作必须有反馈（与删除路径的 toast「根目录不能删除」口径一致）
        dirRenameError_ = "根目录不能重命名";
        return;
    }
    if (target.find('/') != std::string::npos) {
        // 同级改名的界面侧校验（service 层同规则兜底）
        dirRenameError_ = "文件夹只支持同级改名，新名不能包含 /";
        return;  // 弹窗保持打开让用户改
    }
    if (!MarkdownService::isSafeNewNotePath(target)) {
        dirRenameError_ =
            "名称不合法：不支持绝对路径、盘符（如 C:）或 ..";
        return;
    }
    if (const std::string policyErr = MarkdownService::noteNamePolicyError(target);
        !policyErr.empty()) {
        dirRenameError_ = policyErr;  // E1-d：保留名/长度预检（弹窗保持打开让用户改）
        return;
    }
    const std::string oldPath = dirRenameTargetPath_;
    auto r = service_->renameFolder(oldPath, target);
    if (r.isFail()) {
        LOG_ERROR("重命名文件夹失败 " + oldPath + " → " + target + ": " +
                  r.errorMessage());
        dirRenameError_ = "重命名失败：" + r.errorMessage();
        return;  // 弹窗保持打开让用户改
    }
    const std::string newPath = r.value();
    dirRenameOpen_ = false;
    dirRenameTargetPath_.clear();
    dirRenameInput_.clear();
    dirRenameError_.clear();
    // 笔记路径随目录名变化 → 索引以磁盘为准对齐（旧路径行被 rescan 剪掉）
    auto rs = service_->rescan();
    if (rs.isFail()) {
        LOG_ERROR("文件夹重命名后 rescan 失败: " + rs.errorMessage());
    }
    // 选中目录/新建落点若在被改名子树内 → 跟随新路径（状态语义不变）
    if (selectedDir_ == oldPath || selectedDir_.rfind(oldPath + "/", 0) == 0) {
        selectDir(newPath + selectedDir_.substr(oldPath.size()));
    }
    refreshList();
    showToast("已重命名", newPath, false);
    LOG_INFO("重命名文件夹: " + oldPath + " → " + newPath);
    core::event::bus().emit(core::event::kMdRenamed);
}

} // namespace module::markdown
