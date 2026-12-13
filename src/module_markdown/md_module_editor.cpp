// Markdown 模块·编辑器块（MarkdownModule 成员函数定义）：编辑列 / 键盘流接线 /
// 文本变更 / 标签栏 / 状态栏 / 标签增删筛选 / 自动保存与落盘。
// 拆分第一步（抽编译单元）产物：类定义在 markdown_module_internal.h，
// 本文件只承载成员函数体，纯代码搬移，逻辑与签名零变化。

#include "markdown_module_internal.h"

#include "core/app_config.h"  // appconfig::set（字号偏好落库，池163）
#include <core/platform/platform.h>  // requestUiUpdate（查找条重绘）

#include <components/button.h>  // 字号步进对（need161）

#include <utility>  // std::move（check-std-includes：不靠传递包含）
#include <algorithm>  // std::min（替换全部后的光标钳制）
#include <cstdio>   // std::snprintf（查找命中计数）

namespace module::markdown {

void MarkdownModule::drawEditorColumn(eui::Ui& ui,
                      float bodyH,
                      float midW,
                      const core::theme::Tokens& t,
                      const components::theme::ThemeColorTokens& componentTheme) {
    // 布局语义与耦合点见 drawTreeColumn 注释。
    // 池128：input 全透明依附列壳——组件默认 surface 底/边/阴影全撤，
    // focus 态 = 绿边（主色）+ primarySoftBg 浅染底；default 态边界只留
    // 下方 1px 底线（下方手画），radius 6。
    components::InputStyle inputStyle(componentTheme);
    inputStyle.background = eui::Color{0.0f, 0.0f, 0.0f, 0.0f};
    inputStyle.focused = t.colors.primarySoftBg;
    inputStyle.border = eui::Color{0.0f, 0.0f, 0.0f, 0.0f};
    inputStyle.focusBorder = t.colors.primary;
    inputStyle.radius = 6.0f;
    inputStyle.shadow = core::Shadow{};
    drawTextColumnChrome(
        ui, "md.editor", bodyH, midW, t,
        componentTheme, tabBandInset(), [&](const TextColumnGeometry& g) {
            // 查找/替换条（2026-11-27）：打开时压到编辑器顶部，正文区让出高度。
            const float findBarH =
                findOpen_ ? (findReplaceMode_ ? 72.0f : 38.0f) : 0.0f;
            // 1px 底边线（池128）：default 态唯一边界指示；focus 时组件绿边
            // 同位覆盖（后画者在上），失焦回到底线。
            ui.rect("md.editor.input.baseline")
                .position(g.x, g.y + g.h - 1.0f)
                .size(g.w, 1.0f)
                .color(t.colors.borderDefault)
                .build();
            components::input(ui, kEditorInputId)
                .position(g.x, g.y + findBarH)
                .size(g.w, g.h - findBarH)
                .value(editorText_)
                .placeholder("在这里写 Markdown…")
                .multiline(true)
                .scrollbar(true)
                .fontSize(mdEditorFontSize())
                .inset(10.0f)
                .theme(componentTheme)
                .style(inputStyle)
                // focus 过渡 120ms 缓出（设计 §6 新增面标准档）
                .transition(120.0f, core::Ease::OutCubic)
                .onChange([this](const std::string& v) {
                    // 输入更新内存缓冲；落盘走防抖（见 flushEditorIfIdle）
                    onEditorTextChanged(v);
                })
                // 聚焦时先于内置处理收到按键，返回 true = 拦截。
                .onKeyEvent([this, &ui](const eui::KeyEvent& event) {
                    return handleEditorKey(ui, event);
                })
                // 行级高亮（styled-runs）：回调只给行文本/行首偏移，围栏状态需全文 → 从
                // InputState 取 display 文本（IME 期间是 preedit 快照，字节偏移不会错位）。
                .lineStyles([this, &ui](const std::string& lineText,
                                        int lineStartByte, int lineNo) {
                    (void)lineNo;
                    using InputState =
                        components::input_detail::InputModel::InputState;
                    auto& st = ui.state<InputState>(kEditorInputId);
                    auto runs = highlighter_.runsForLine(
                        st.preedit ? st.preedit->text : st.text, lineText,
                        lineStartByte);
                    if (!findOpen_ || findHits_.empty()) return runs;
                    const auto& tNow = core::theme::current();
                    const ui_kit::text_find::FindHit* curHit =
                        findCur_ < findHits_.size() ? &findHits_[findCur_]
                                                    : nullptr;
                    return ui_kit::text_find::mergeRuns(
                        runs, findHits_, curHit, lineText,
                        static_cast<size_t>(lineStartByte), tNow.colors.primary,
                        tNow.colors.errorText, true);
                })
                // 输入框右键菜单直挂 input（onContextMenu），坐标经统一换算（窗口 → 页面坐标）。
                .onContextMenu([this](const eui::PointerEvent& ev,
                                      const eui::Rect&) {
                    const core::MenuAnchor a =
                        menuAnchorForPointerInPage(ev);
                    editorCtxX_ = a.x;
                    editorCtxY_ = a.y;
                    editorCtxOpen_ = true;
                })
                .build();
            if (findOpen_) drawFindBar(ui, g, t, componentTheme);
        });
}

bool MarkdownModule::handleEditorKey(eui::Ui& ui, const eui::KeyEvent& event) {
    using InputState = components::input_detail::InputModel::InputState;
    if (!event.isDown()) return false;
    auto& st = ui.state<InputState>(kEditorInputId);
    // IME 预编辑中不拦截（Ctrl 类修饰键 IME 也可能用）
    if (!st.compositionText.empty()) return false;

    EditBuffer buf{st.text, st.cursor, st.selectionStart, st.selectionEnd};
    const bool shortcut = event.modifiers.shortcut();
    const bool plain = !shortcut && !event.modifiers.shift &&
                       !event.modifiers.alt && !event.modifiers.super;
    bool handled = false;
    if (shortcut && !event.modifiers.shift && !event.modifiers.alt) {
        if (event.key == eui::InputKey::F) {
            findOpen_ = true;
            findReplaceMode_ = false;
            findFocusPending_ = true;
            refreshFindHits();
            ::core::platform::requestUiUpdate();
            return true;
        }
        if (event.key == eui::InputKey::H) {
            findOpen_ = true;
            findReplaceMode_ = true;
            findFocusPending_ = true;
            refreshFindHits();
            ::core::platform::requestUiUpdate();
            return true;
        }
    }
    if (findOpen_ && event.key == eui::InputKey::Escape) {
        findOpen_ = false;
        findHits_.clear();
        findCur_ = ui_kit::text_find::kFindNoHit;
        findFocusPending_ = false;
        ui.requestFocus(kEditorInputHitId);  // bug603：关条还焦编辑器
        ::core::platform::requestUiUpdate();
        return true;
    }
    if (event.key == eui::InputKey::Tab && !shortcut && !event.modifiers.alt) {
        if (!applyTabTable(buf, event.modifiers.shift)) {
            applyTab(buf, event.modifiers.shift);
        }
        handled = true;
    } else if (event.key == eui::InputKey::Enter && plain) {
        handled = applyEnterList(buf);
    } else if (shortcut && !event.modifiers.shift && !event.modifiers.alt) {
        if (event.key == eui::InputKey::B) {
            applyWrapAround(buf, "**");
            handled = true;
        } else if (event.key == eui::InputKey::I) {
            applyWrapAround(buf, "*");
            handled = true;
        } else if (event.key == eui::InputKey::K) {
            applyLinkSkeleton(buf);
            handled = true;
        }
    }
    if (!handled) return false;
    commitEditBuffer(ui, buf);
    return true;
}

void MarkdownModule::commitEditBuffer(eui::Ui& ui, EditBuffer& buf) {
    using InputState = components::input_detail::InputModel::InputState;
    auto& st = ui.state<InputState>(kEditorInputId);
    if (buf.text == st.text) {
        // 纯光标/选区移动：只更新位置，不进 undo / 不 bump revision / 不打脏。
        if (buf.cursor == st.cursor && buf.selStart == st.selectionStart &&
            buf.selEnd == st.selectionEnd) {
            return;
        }
        st.cursor = buf.cursor;
        st.selectionStart = buf.selStart;
        st.selectionEnd = buf.selEnd;
        st.hasPreferredCursorX = false;
        st.followCaret = true;
        return;
    }
    components::input_detail::InputModel::pushUndoState(st);
    st.text = std::move(buf.text);
    ++st.textRevision;
    st.cursor = buf.cursor;
    st.selectionStart = buf.selStart;
    st.selectionEnd = buf.selEnd;
    st.hasPreferredCursorX = false;
    st.followCaret = true;  // 编辑后滚到光标（同内置行为）
    onEditorTextChanged(st.text);
}

// bug605②：编辑器右键「全选 / 剪切 / 复制 / 粘贴」。写回走 commitEditBuffer
// 同一条链（undo 栈 / textRevision / onChange → onEditorTextChanged 打脏）。
// 只在 buf 快照上改文本：直接改 st 会让 commitEditBuffer 走「纯选区移动」快路
//（buf.text == st.text）→ onChange 不触发 → editorText_ 不更新，下一帧受控
// .value() 把文本改回原样。
void MarkdownModule::editorClipboardAction(eui::Ui& ui, int action) {
    using InputState = components::input_detail::InputModel::InputState;
    auto& st = ui.state<InputState>(kEditorInputId);
    if (action == 0) {  // 全选
        EditBuffer buf{st.text, st.cursor, st.selectionStart, st.selectionEnd};
        buf.selStart = 0;
        buf.selEnd = buf.cursor = static_cast<int>(buf.text.size());
        commitEditBuffer(ui, buf);
        return;
    }
    if (action == 1 || action == 2) {  // 剪切 / 复制
        if (st.selectionStart == st.selectionEnd) return;
        const auto range = components::input_detail::InputModel::selectionRange(st);
        core::window::setClipboardText(
            st.text.substr(static_cast<size_t>(range.first),
                           static_cast<size_t>(range.second - range.first)));
        if (action == 2) return;  // 复制不动文本
        EditBuffer buf{st.text, st.cursor, st.selectionStart, st.selectionEnd};
        buf.text.erase(static_cast<size_t>(range.first),
                       static_cast<size_t>(range.second - range.first));
        buf.cursor = range.first;
        buf.selStart = buf.selEnd = range.first;
        commitEditBuffer(ui, buf);
        return;
    }
    if (action == 3) {  // 粘贴
        const std::string clip = core::window::clipboardText(nullptr);
        if (clip.empty()) return;
        EditBuffer buf{st.text, st.cursor, st.selectionStart, st.selectionEnd};
        const auto range = components::input_detail::InputModel::selectionRange(st);
        if (range.first != range.second) {
            buf.text.erase(static_cast<size_t>(range.first),
                           static_cast<size_t>(range.second - range.first));
        }
        const int at = range.first != range.second ? range.first : buf.cursor;
        buf.text.insert(static_cast<size_t>(at), clip);
        buf.cursor = at + static_cast<int>(clip.size());
        buf.selStart = buf.selEnd = buf.cursor;
        commitEditBuffer(ui, buf);
    }
}

void MarkdownModule::onEditorTextChanged(const std::string& v) {
    setEditorText(v);
    editorDirty_ = true;
    outlineDirty_ = true;
    lastEditAt_ = std::chrono::steady_clock::now();
}

void MarkdownModule::setEditorText(const std::string& v) {
    if (editorText_ == v) return;
    editorText_ = v;
    ++editorTextRev_;
    previewTextHash_ = std::hash<std::string>{}(editorText_);
    // 块模型：唯一文本写点顺带 update（同文零重算），编辑只脏受影响块。
    // 分块重算耗时记录式日志（无硬断言，扫日志复核）；零重算路径不打。
    const auto tSeg0 = std::chrono::steady_clock::now();
    const MdBlockUpdate upd = blockModel_.update(editorText_);
    const auto tSeg1 = std::chrono::steady_clock::now();
    if (upd.changed) {
        char msBuf[32];
        std::snprintf(msBuf, sizeof(msBuf), "%.2f",
                      std::chrono::duration<double, std::milli>(tSeg1 - tSeg0)
                          .count());
        LOG_DEBUG("[live] segment n=" +
                  std::to_string(blockModel_.blocks().size()) + " ms=" + msBuf +
                  " dirty=[" + std::to_string(upd.dirtyFirst) + "," +
                  std::to_string(upd.dirtyLast) + "], 复用 " +
                  std::to_string(upd.reused) + " 块");
    }
}

void MarkdownModule::drawTagBar(eui::Ui& ui,
                float x,
                float y,
                float w,
                const core::theme::Tokens& t,
                const components::theme::ThemeColorTokens& componentTheme,
                float tipBoundsW,
                float tipBoundsH) {
    const float h = 24.0f;
    const float fs = 11.0f;
    float cx = x;
    size_t shown = 0;
    for (size_t i = 0; i < currentTags_.size(); ++i) {
        const std::string& name = currentTags_[i];
        const std::string id = "md.tags.chip." + std::to_string(i);
        const float chipW = 10.0f + estimateTextWidth(name, fs) + 26.0f;
        // 留「+N」计数 chip 的位置（至少 2 个隐藏才画得下）；都放不下就停止
        const size_t hidden = currentTags_.size() - i;
        const float moreW = 10.0f + estimateTextWidth("+" + std::to_string(hidden), fs) + 10.0f;
        if (cx + chipW + (hidden > 1 ? moreW + 6.0f : 0.0f) > x + w) break;
        ++shown;
        ui.stack(id)
            .position(cx, y)
            .size(chipW, h)
            .content([&] {
                ui.rect(id + ".bg")
                    .size(chipW, h)
                    .color(t.colors.hover)
                    .radius(t.sizes.radiusSmall)
                    .build();
                ui.text(id + ".name")
                    .position(10.0f, 0.0f)
                    .size(std::max(0.0f, chipW - 30.0f), h)
                    .text(name)
                    .fontSize(fs)
                    .lineHeight(h)
                    // 文本盒 == 胶囊高，须显式垂直居中（缺它 ink 从行框顶沿起排 → 字偏上）
                    .verticalAlign(eui::VerticalAlign::Center)
                    .color(t.colors.primary)
                    .fontWeight(600)
                    .build();
                // × 删除热区（底色同 chip 不额外可见）
                ui.rect(id + ".del")
                    .position(chipW - 24.0f, 0.0f)
                    .size(24.0f, h)
                    .color(t.colors.hover)
                    .hoverColor(t.colors.primarySoftBg)
                    .radius(t.sizes.radiusSmall)
                    .onClick([this, name] { removeTag(name); })
                    .build();
                ui.text(id + ".x")
                    .position(chipW - 24.0f, 0.0f)
                    .size(24.0f, h)
                    .text("×")
                    .fontSize(fs)
                    .lineHeight(h)
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    // 文本盒 == 热区高，须显式垂直居中
                    .verticalAlign(eui::VerticalAlign::Center)
                    .color(t.colors.primary)
                    .build();
            })
            .build();
        cx += chipW + 6.0f;
    }
    // bug614③：装不下的标签不再静默消失——末尾画「+N」计数 chip，hover tooltip
    // 列全量标签名（显示名 = 索引序，与实际标签一一对应）。
    if (shown < currentTags_.size()) {
        const size_t hidden = currentTags_.size() - shown;
        const std::string label = "+" + std::to_string(hidden);
        const float moreW = 10.0f + estimateTextWidth(label, fs) + 10.0f;
        const std::string id = "md.tags.more";
        // bug622①：tooltip 锚点在此绘制处直报（noteBrandTile 先例）——列壳内
        // compose 期 ui.find 读 frame 恒为零（EUI 布局在 compose 后跑），旧实现在
        // 列壳 build 后 find+原点换算恒得 (0,0)，气泡钉在页角。
        const float anchorX = cx + moreW * 0.5f;
        const float anchorY = y + h * 0.5f;
        ui.stack(id)
            .position(cx, y)
            .size(moreW, h)
            .content([&] {
                ui.rect(id + ".bg")
                    .size(moreW, h)
                    .color(t.colors.hover)
                    .hoverColor(t.colors.primarySoftBg)
                    .radius(t.sizes.radiusSmall)
                    .build();
                ui.text(id + ".name")
                    .position(0.0f, 0.0f)
                    .size(moreW, h)
                    .text(label)
                    .fontSize(fs)
                    .lineHeight(h)
                    .horizontalAlign(eui::HorizontalAlign::Center)
                    .verticalAlign(eui::VerticalAlign::Center)
                    .color(t.colors.textTertiary)
                    .build();
            })
            .build();
        // tooltip 组件自身 ignoreLayout，画在列壳 stack 内不占流内槽位（bug149）。
        drawTagOverflowTip(ui, joinTagNames(currentTags_), anchorX, anchorY,
                           tipBoundsW, tipBoundsH, componentTheme);
        cx += moreW + 6.0f;
    }
    // 内置添加输入（§3.3.4：从红点加号改为输入框内置「添加标签」入口）。
    // 回车提交（onEnter 已接 commitAddTag）；移除独立 addbtn 按钮。
    const float inW = 120.0f;
    if (cx + inW <= x + w) {
        components::input(ui, "md.tags.add")
            .position(cx, y)
            .size(inW, h)
            .value(tagInput_)
            .placeholder("添加标签")
            .fontSize(fs)
            .inset(8.0f)
            .theme(componentTheme)
            .onChange([this](const std::string& v) { tagInput_ = v; })
            .onEnter([this] { commitAddTag(); })
            .onCancel([this] { tagInput_.clear(); })
            .build();
    }
}

// bug614③：chip 溢出提示。坐标由调用方在绘制处直报（见 drawTagBar）；
// tooltip 组件自身 ignoreLayout，画在列壳 stack 内不占槽位。
void MarkdownModule::drawTagOverflowTip(eui::Ui& ui, const std::string& joined,
                            float anchorX, float anchorY, float boundsW,
                            float boundsH,
                            const components::theme::ThemeColorTokens& ct) {
    components::tooltip(ui, "md.tags.more.tip")
        .theme(ct)
        .source("md.tags.more.bg")
        .value(joined)
        .anchor(anchorX, anchorY)
        .bounds(boundsW, boundsH)
        .minWidth(120.0f)
        .maxWidth(320.0f)
        .zIndex(40)
        .build();
}

void MarkdownModule::drawStatusBar(eui::Ui& ui, float x, float y, float w,
                                   const core::theme::Tokens& t,
                                   const components::theme::ThemeColorTokens& componentTheme) {
    // 池128：状态条不再自铺半透小卡——透明铺列壳底，只留顶部 1px 分割线
    ui.rect("md.status.divider")
        .position(x, y)
        .size(w, 1.0f)
        .color(t.colors.borderDefault)
        .build();

    std::string left = "未选择笔记";
    eui::Color leftColor = t.colors.textTertiary;
    if (!currentPath_.empty()) {
        const std::string name = fs::path(currentPath_).filename().string();
        if (saveFailed_) {
            left = name + "  ✕ 保存失败，自动重试中";
            leftColor = t.colors.errorText;
        } else if (editorDirty_) {
            left = name + "  ● 未保存";
            // UAT3 T1：未保存圆点改用 wechat 警示红（旧注释称「wechat 无对应槽」
            // 有误——warningRed #FA5151 即警示档），暖橙黄退出 md 页主体。
            leftColor = t.colors.errorText;
        } else {
            left = name + "  ✓ 已保存 " + formatSaveTime(lastSavedAt_);
            leftColor = t.colors.primary;  // 保存成功 = 绿
        }
    }
    // 行:列 · N 字 · N 篇笔记（列/字数按 UTF-8 码点计）
    std::string right;
    if (!currentPath_.empty()) {
        // (行, 列, 字数) 按 (修订, 光标, mode) 缓存，未变帧直接复用。实时态光标权威 =
        // liveCursorByte_、文本 = 整篇 editorText_（活动 input 只持块局部文本）。
        const auto& st = ui.state<components::input_detail::InputModel::InputState>(kEditorInputId);
        const std::string* text = &st.text;
        size_t cursor = static_cast<size_t>(st.cursor);
        if (mode_ == ViewMode::Live) {
            text = &editorText_;
            cursor = std::min(liveCursorByte_, editorText_.size());
        }
        if (statusCacheRev_ != editorTextRev_ ||
            statusCacheCursor_ != cursor ||
            statusCacheMode_ != static_cast<int>(mode_)) {
            const int line = byteOffsetToLine(*text, cursor);
            const size_t lineStart = lineStartOffset(*text, line);
            const int col = static_cast<int>(utf8Length(
                text->substr(lineStart, cursor - lineStart))) + 1;
            statusCacheLine_ = line;
            statusCacheCol_ = col;
            statusCacheChars_ = utf8Length(*text);
            statusCacheRev_ = editorTextRev_;
            statusCacheCursor_ = cursor;
            statusCacheMode_ = static_cast<int>(mode_);
        }
        right = std::to_string(statusCacheLine_ + 1) + ":" +
                std::to_string(statusCacheCol_) + " · " +
                std::to_string(statusCacheChars_) + " 字";
    }
    if (service_ != nullptr) {
        if (!right.empty()) right += " · ";
        right += std::to_string(notes_.size()) + " 篇笔记";
    }
    const int curPx = static_cast<int>(core::theme::editorFontSize() + 0.5f);

    // bug602：窄列两段降级（判据 = 列宽 w）。约束：保存态三态在任意 >= 最小窗宽
    // 1000 的布局下必须可见（节点在、宽 >0、落列内）。
    const bool fontFolded = w < kStatusFontFoldW;
    const bool posFolded = w < kStatusPosFoldW;
    if (!fontFolded) editorFontDdOpen_ = false;

    if (!fontFolded) {
        // 档位1：现状布局——左框右缘 = 右串左缘留 24px 间距。右端预算 = 24(边距)
        // + 字号控件区(30 label + 6 + dd 96) + 8 + 右串 220（池163：右端加字号
        // 设置后左框收口，极窄列钳 0 防负宽文本盒）。
        const float statusLeftW = std::max(0.0f, w - 24.0f - 220.0f - 8.0f -
                                                     120.0f - 24.0f);
        drawStatusSaveText(ui, x + 24.0f, y, statusLeftW, left, leftColor, t);
        ui.text("md.status.pos")
            .position(x + w - 24.0f - 220.0f - 8.0f - 30.0f - 6.0f - 96.0f, y)
            .size(220.0f, core::theme::scaled(22.0f))
            .text(right)
            .fontSize(core::theme::scaled(12.0f))
            .lineHeight(core::theme::scaled(22.0f))
            .horizontalAlign(eui::HorizontalAlign::Right)
            // 文本盒 == 状态栏底高，须显式垂直居中
            .verticalAlign(eui::VerticalAlign::Center)
            .color(t.colors.textTertiary)
            .build();
        // 字号步进（need161）：右端「字号 label + A- / 当前px / A+」，复用池163 的
        // editorFontSize 通道与落库键；步长 1px，域 [12,24]，边界按钮 disabled。
        const bool atMin = curPx <= kEditorFontMinPx;
        const bool atMax = curPx >= kEditorFontMaxPx;
        constexpr float kStepBtnW = 24.0f;
        constexpr float kStepValW = 28.0f;
        // 右缘排布（右→左）：margin24 | A+ 24 | gap4 | 值 28 | gap4 | A- 24 | gap6 | label 30
        const float plusX = x + w - 24.0f - kStepBtnW;
        const float valX = plusX - 4.0f - kStepValW;
        const float minusX = valX - 4.0f - kStepBtnW;
        const float labelW = 30.0f;
        ui.text("md.status.font.label")
            .position(minusX - 6.0f - labelW, y)
            .size(labelW, core::theme::scaled(22.0f))
            .text("字号")
            .fontSize(core::theme::scaled(12.0f))
            .lineHeight(core::theme::scaled(22.0f))
            .horizontalAlign(eui::HorizontalAlign::Right)
            .verticalAlign(eui::VerticalAlign::Center)
            .color(t.colors.textTertiary)
            .build();
        components::button(ui, "md.status.fontminus")
            .position(minusX, y)
            .size(kStepBtnW, 22.0f)
            .text("A-")
            .fontSize(core::theme::scaled(12.0f))
            .theme(componentTheme, components::ButtonVariant::Ghost)
            .disabled(atMin)
            .onClick([this] { stepEditorFontSize(-1); })
            .build();
        ui.text("md.status.fontval")
            .position(valX, y)
            .size(kStepValW, core::theme::scaled(22.0f))
            .text(std::to_string(curPx))
            .fontSize(core::theme::scaled(12.0f))
            .lineHeight(core::theme::scaled(22.0f))
            .horizontalAlign(eui::HorizontalAlign::Center)
            .verticalAlign(eui::VerticalAlign::Center)
            .color(t.colors.textTertiary)
            .build();
        components::button(ui, "md.status.fontplus")
            .position(plusX, y)
            .size(kStepBtnW, 22.0f)
            .text("A+")
            .fontSize(core::theme::scaled(12.0f))
            .theme(componentTheme, components::ButtonVariant::Ghost)
            .disabled(atMax)
            .onClick([this] { stepEditorFontSize(+1); })
            .build();
        return;
    }

    // 档位2/3：右端「Aa」字号弹层（既有 dropdown 组件，openUp 防窗口底缘裁切）。
    constexpr float kMargin = 8.0f;
    constexpr float kFontDdW = 96.0f;
    const float ddX = x + w - kMargin - kFontDdW;
    ui.stack("md.status.fontdd.wrap")
        .position(ddX, y)
        .size(kFontDdW, core::theme::scaled(22.0f))
        .content([&] {
            components::dropdown(ui, "md.status.fontdd")
                .size(kFontDdW, core::theme::scaled(22.0f))
                .items(mdFontSizeItems())
                .selected(curPx - kEditorFontMinPx)
                .placeholder("Aa")
                .theme(componentTheme)
                .openUp(true)
                .open(editorFontDdOpen_)
                .onOpenChange([this](bool v) { editorFontDdOpen_ = v; })
                .onChange([this](int idx) {
                    if (idx < 0) return;
                    applyEditorFontSizePx(kEditorFontMinPx + idx,
                                          "（页内弹层直选）");
                })
                .build();
        })
        .build();

    if (!posFolded) {
        // 档位2：保存 + 行:列 + Aa 弹层（行:列仍并列，仅字号块收折）。
        constexpr float kPosW = 180.0f;
        const float posX = ddX - kMargin - kPosW;
        const float saveL = x + kMargin;
        const float saveW = std::max(0.0f, posX - kMargin - saveL);
        drawStatusSaveText(ui, saveL, y, saveW, left, leftColor, t);
        ui.text("md.status.pos")
            .position(posX, y)
            .size(kPosW, core::theme::scaled(22.0f))
            .text(right)
            .fontSize(core::theme::scaled(12.0f))
            .lineHeight(core::theme::scaled(22.0f))
            .horizontalAlign(eui::HorizontalAlign::Right)
            .verticalAlign(eui::VerticalAlign::Center)
            .color(t.colors.textTertiary)
            .build();
        return;
    }

    // 档位3：只留保存态单行，行:列进保存态 tooltip（hover 可见，不建 pos 节点）。
    const float saveL = x + kMargin;
    const float saveW = std::max(0.0f, ddX - kMargin - saveL);
    drawStatusSaveText(ui, saveL, y, saveW, left, leftColor, t);
    if (!right.empty()) {
        components::tooltip(ui, "md.status.save.tip")
            .theme(componentTheme)
            .source("md.status.save")
            .value(right)
            .anchor(saveL + saveW * 0.5f, y + core::theme::scaled(11.0f))
            .bounds(w, core::theme::scaled(22.0f))
            .minWidth(120.0f)
            .maxWidth(240.0f)
            .zIndex(40)
            .build();
    }
}

// 保存态文本（bug602 三档布局共用）：超长文件名单行省略号；显式 maxWidth 是
// 生效前提（==0 时 runtime 回退 frame.width，DSL 按 maxWidth 走，两条路会分叉）；
// clip 兜底绘制范围。
void MarkdownModule::drawStatusSaveText(eui::Ui& ui, float x, float y, float w,
                                        const std::string& text,
                                        const eui::Color& color,
                                        const core::theme::Tokens& t) {
    ui.text("md.status.save")
        .position(x, y)
        .size(w, core::theme::scaled(22.0f))
        .maxWidth(w)
        .overflow(core::TextOverflow::Ellipsis)
        .clip()
        .text(text)
        .fontSize(core::theme::scaled(12.0f))
        .lineHeight(core::theme::scaled(22.0f))
        // 文本盒 == 状态栏底高，须显式垂直居中
        .verticalAlign(eui::VerticalAlign::Center)
        .color(color)
        .build();
}

// need161：±1px 步进写入 core::theme 通道（mdEditorFontSize 链全端即时生效）+
// 落库复用 settings 的 editorFontSize 键（saveEditorFontSizePref；下一次启动
// 由 settings onStart 通道加载链取回）。钳 [kEditorFontMinPx, kEditorFontMaxPx]；
// 边界处重复步进（按钮已 disabled，此为兜底）零写入零落库零日志。
void MarkdownModule::stepEditorFontSize(int delta) {
    const int cur = static_cast<int>(core::theme::editorFontSize() + 0.5f);
    applyEditorFontSizePx(cur + delta, "（页内步进）");
}

// bug602：绝对值设字号（弹层直选档）。与步进同一条写通道 + 落库链，等值早退。
void MarkdownModule::applyEditorFontSizePx(int px, const char* reason) {
    if (px < kEditorFontMinPx) px = kEditorFontMinPx;
    if (px > kEditorFontMaxPx) px = kEditorFontMaxPx;
    const int cur = static_cast<int>(core::theme::editorFontSize() + 0.5f);
    if (px == cur) return;
    ::core::theme::setEditorFontSize(static_cast<float>(px));
    if (auto r = saveEditorFontSizePref(::core::appDatabase(), px); r.isFail()) {
        LOG_ERROR(std::string("Markdown: 字号偏好落库失败: ") + r.errorMessage());
    }
    LOG_INFO("Markdown: 编辑器字号 → " + std::to_string(px) + "px" + reason);
}

void MarkdownModule::refreshTags() {
    if (!service_) {
        allTags_.clear();
        return;
    }
    auto r = service_->listAllTags();
    if (r.isOk()) {
        allTags_ = std::move(r.value());
    } else {
        LOG_WARN("加载标签失败: " + r.errorMessage());
    }
    // 筛选标签已无笔记引用 → 自动取消筛选
    if (!tagFilter_.empty()) {
        bool found = false;
        for (const auto& tc : allTags_) {
            if (tc.name == tagFilter_) {
                found = true;
                break;
            }
        }
        if (!found) tagFilter_.clear();
    }
}

void MarkdownModule::toggleTagFilter(const std::string& name) {
    tagFilter_ = (tagFilter_ == name) ? std::string() : name;
    refreshList();
    LOG_INFO("标签筛选: " + (tagFilter_.empty() ? "(无)" : tagFilter_));
}

core::Result<void> MarkdownModule::writeTags(const std::vector<std::string>& tags) {
    auto r = service_->setTags(currentPath_, tags);
    if (r.isOk()) core::event::bus().emit(core::event::kMdTagsChanged);
    return r;
}

void MarkdownModule::commitAddTag() {
    if (!service_ || currentPath_.empty()) return;
    std::string name = tagInput_;
    while (!name.empty() &&
           (name.front() == ' ' || name.front() == '\t')) {
        name.erase(name.begin());
    }
    while (!name.empty() &&
           (name.back() == ' ' || name.back() == '\t' ||
            name.back() == '\r' || name.back() == '\n')) {
        name.pop_back();
    }
    tagInput_.clear();
    if (name.empty()) return;
    for (const auto& existing : currentTags_) {
        if (existing == name) return;  // 已有，不重复
    }
    currentTags_.push_back(name);
    auto r = writeTags(currentTags_);
    if (r.isFail()) {
        currentTags_.pop_back();
        LOG_ERROR("添加标签失败 " + name + ": " + r.errorMessage());
        showToast("添加标签失败", r.errorMessage(), true);
        return;
    }
    refreshTags();
    showToast("已添加标签", name, false);
    LOG_INFO("添加标签 " + name + " → " + currentPath_);
}

void MarkdownModule::removeTag(const std::string& name) {
    if (!service_ || currentPath_.empty()) return;
    std::vector<std::string> next;
    for (const auto& tg : currentTags_) {
        if (tg != name) next.push_back(tg);
    }
    if (next.size() == currentTags_.size()) return;
    auto r = writeTags(next);
    if (r.isFail()) {
        LOG_ERROR("删除标签失败 " + name + ": " + r.errorMessage());
        showToast("删除标签失败", r.errorMessage(), true);
        return;
    }
    currentTags_ = std::move(next);
    refreshTags();
    refreshList();  // 筛选标签可能随删除失效，树要同步
    showToast("已删除标签", name, false);
    LOG_INFO("删除标签 " + name + " ← " + currentPath_);
}

void MarkdownModule::flushEditorIfIdle() {
    if (conflictOpen_) return;
    if (!editorDirty_) return;
    const auto now = std::chrono::steady_clock::now();
    const auto idleMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                            now - lastEditAt_).count();
    if (idleMs < kAutoSaveDelayMs) return;
    const auto sinceAttemptMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    now - lastSaveAttemptAt_).count();
    if (sinceAttemptMs < saveBackoffMs_) return;
    lastSaveAttemptAt_ = now;
    saveEditor();
}

void MarkdownModule::saveEditor() {
    if (!service_ || currentPath_.empty()) return;
    if (editorText_ == lastSavedText_) {
        editorDirty_ = false;
        saveFailed_ = false;
        return;
    }
    auto r = service_->write(currentPath_, editorText_);
    if (r.isFail()) {
        LOG_ERROR("保存笔记失败 " + currentPath_ + ": " + r.errorMessage());
        saveFailed_ = true;
        // 500ms → 1s → 2s → … 封顶 60s
        saveBackoffMs_ = (saveBackoffMs_ == 0)
            ? 500 : std::min(saveBackoffMs_ * 2, kMaxSaveBackoffMs);
        // 失败重试期间只在无 toast 展示时弹一次
        if (!toast_.open) {
            showToast("保存失败",
                      "「" + currentPath_ + "」" + r.errorMessage() +
                          "，已自动重试",
                      true);
        }
        return;
    }
    lastSavedText_ = editorText_;
    editorDirty_ = false;
    saveFailed_ = false;
    saveBackoffMs_ = 0;
    lastSavedAt_ = std::time(nullptr);
    syncCurrentMtime();  // 自己写盘后推进 mtime 基准（避免误报外部修改）
    // 写盘成功 = 本地版本已在磁盘上 —— 若冲突 toast 还开着，它的另一半答案
    //（「重载磁盘版本」）会把刚保存的内容再丢掉，选项与现实不符：此刻等价于用户
    // 选了「保留本地」（✕ 关闭那条），立刻收掉。自动链路（flushEditorIfIdle）
    // 在 conflictOpen_ 时根本不写，所以只有显式保存路径（Ctrl+S / 切换笔记 /
    // 退出模块）会走到这里 —— 外部版本仍可从笔记 git 历史 / 远端找回。
    if (conflictOpen_) resolveConflict(false);
    core::event::bus().emit(core::event::kMdSaved);
    // 写盘成功 → 触发 git 自动提交（节流判定在 onFileSaved 内，<5 分钟不重复）
    if (noteGit_) {
        noteGit_->onFileSaved(lastSavedAt_);
    }
}

void MarkdownModule::syncCurrentMtime() {
    if (currentPath_.empty()) {
        lastKnownMtime_ = 0;
        return;
    }
    auto m = service_->fileMtime(currentPath_);
    lastKnownMtime_ = m.isOk() ? m.value() : -1;
}

void MarkdownModule::refreshFindHits()  {
    if (findQuery_.empty()) {
        findHits_.clear();
    } else {
        findHits_ = ui_kit::text_find::findAll(
            editorText_, findQuery_, ui_kit::text_find::FindOptions{});
    }
    findCur_ = ui_kit::text_find::kFindNoHit;
}

void MarkdownModule::findSelectHit(eui::Ui& ui, size_t hitIndex)  {
    if (hitIndex >= findHits_.size()) return;
    using InputState = components::input_detail::InputModel::InputState;
    auto& st = ui.state<InputState>(kEditorInputId);
    const auto& hit = findHits_[hitIndex];
    st.selectionStart = static_cast<int>(hit.start);
    st.selectionEnd = static_cast<int>(hit.end);
    st.cursor = static_cast<int>(hit.end);
    findCur_ = hitIndex;
    ::core::platform::requestUiUpdate();
}

void MarkdownModule::replaceFindOne(eui::Ui& ui)  {
    if (findCur_ >= findHits_.size()) return;
    const auto r = ui_kit::text_find::replaceOneAt(
        editorText_, findHits_[findCur_], findReplaceText_, findQuery_,
        ui_kit::text_find::FindOptions{});
    onEditorTextChanged(r.text);
    using InputState = components::input_detail::InputModel::InputState;
    auto& st = ui.state<InputState>(kEditorInputId);
    st.cursor = static_cast<int>(r.cursor);
    st.selectionStart = static_cast<int>(r.selStart);
    st.selectionEnd = static_cast<int>(r.selEnd);
    refreshFindHits();
    // 替换后落到下一处（按 replaceOneAt 已锁的落点）
    for (size_t i = 0; i < findHits_.size(); ++i) {
        if (findHits_[i].start == r.selStart) {
            findCur_ = i;
            break;
        }
    }
    ::core::platform::requestUiUpdate();
}

void MarkdownModule::replaceFindAllNow(eui::Ui& ui)  {
    if (findQuery_.empty()) return;
    const auto r = ui_kit::text_find::replaceAll(
        editorText_, findQuery_, findReplaceText_,
        ui_kit::text_find::FindOptions{});
    if (r.count == 0) return;
    onEditorTextChanged(r.text);
    using InputState = components::input_detail::InputModel::InputState;
    auto& st = ui.state<InputState>(kEditorInputId);
    const int size = static_cast<int>(r.text.size());
    const int cursor = std::min(st.cursor >= 0 ? st.cursor : 0, size);
    st.cursor = cursor;
    st.selectionStart = cursor;
    st.selectionEnd = cursor;
    refreshFindHits();
    ::core::platform::requestUiUpdate();
}

void MarkdownModule::drawFindBar(
    eui::Ui& ui, const TextColumnGeometry& g, const core::theme::Tokens& t,
    const components::theme::ThemeColorTokens& comp)  {
    // bug603：开条当帧聚焦查找框（Ctrl+F/H 置位，帧末消费，须与开条同帧）
    if (findFocusPending_) {
        findFocusPending_ = false;
        ui.requestFocus("md.find.query.hit");
    }
    const float barH = findReplaceMode_ ? 72.0f : 38.0f;
    ui.rect("md.find.bar")
        .position(g.x, g.y)
        .size(g.w, barH)
        .color(t.colors.primarySoftBg)
        .border(1.0f, t.colors.borderDefault)
        .build();

    components::InputStyle style(comp);
    style.background = eui::Color{0.0f, 0.0f, 0.0f, 0.0f};
    style.focused = t.colors.primarySoftBg;
    style.border = t.colors.borderDefault;
    style.focusBorder = t.colors.primary;
    style.radius = 6.0f;
    style.shadow = core::Shadow{};

    const auto closeFind = [this, &ui]() {
        findOpen_ = false;
        findHits_.clear();
        findCur_ = ui_kit::text_find::kFindNoHit;
        findFocusPending_ = false;
        ui.requestFocus(kEditorInputHitId);  // bug603：关条还焦编辑器
        ::core::platform::requestUiUpdate();
    };

    components::input(ui, "md.find.query")
        .position(g.x + 8.0f, g.y + 5.0f)
        .size(210.0f, 28.0f)
        .value(findQuery_)
        .placeholder("查找")
        .fontSize(12.0f)
        .inset(5.0f)
        .theme(comp)
        .style(style)
        .onChange([this](const std::string& v) {
            findQuery_ = v;
            refreshFindHits();
            ::core::platform::requestUiUpdate();
        })
        .onKeyEvent([this, &ui, closeFind](const eui::KeyEvent& ev) {
            if (!ev.isDown()) return false;
            if (ev.key == eui::InputKey::Enter) {
                if (findHits_.empty()) return true;
                const size_t n = findHits_.size();
                const size_t next =
                    ev.modifiers.shift
                        ? (findCur_ == ui_kit::text_find::kFindNoHit
                               ? n - 1
                               : (findCur_ + n - 1) % n)
                        : (findCur_ == ui_kit::text_find::kFindNoHit
                               ? 0
                               : (findCur_ + 1) % n);
                findSelectHit(ui, next);
                return true;
            }
            if (ev.key == eui::InputKey::Escape) {
                closeFind();
                return true;
            }
            return false;
        })
        .build();

    char countBuf[32];
    if (findHits_.empty()) {
        std::snprintf(countBuf, sizeof countBuf, "0/0");
    } else {
        std::snprintf(countBuf, sizeof countBuf, "%zu/%zu",
                      findCur_ < findHits_.size() ? findCur_ + 1 : 0,
                      findHits_.size());
    }
    ui.text("md.find.count")
        .position(g.x + 226.0f, g.y + 5.0f)
        .size(56.0f, 28.0f)
        .text(countBuf)
        .fontSize(11.0f)
        .lineHeight(28.0f)
        .verticalAlign(eui::VerticalAlign::Center)
        .color(findHits_.empty() ? t.colors.textTertiary
                                 : t.colors.textSecondary)
        .build();

    auto barButton = [&](const char* id, const char* label, float x, float w,
                         std::function<void()> onClick) {
        components::button(ui, id)
            .theme(comp, false)
            .position(x, g.y + 7.0f)
            .size(w, 24.0f)
            .text(label)
            .fontSize(11.0f)
            .onClick(std::move(onClick))
            .build();
    };
    barButton("md.find.prev", "上一处", g.x + 286.0f, 50.0f,
              [this, &ui] {
                  if (findHits_.empty()) return;
                  const size_t n = findHits_.size();
                  findSelectHit(ui, findCur_ == ui_kit::text_find::kFindNoHit
                                        ? n - 1
                                        : (findCur_ + n - 1) % n);
              });
    barButton("md.find.next", "下一处", g.x + 340.0f, 50.0f,
              [this, &ui] {
                  if (findHits_.empty()) return;
                  const size_t n = findHits_.size();
                  findSelectHit(ui, findCur_ == ui_kit::text_find::kFindNoHit
                                        ? 0
                                        : (findCur_ + 1) % n);
              });
    barButton("md.find.close", "×", g.x + g.w - 34.0f, 26.0f, [closeFind] {
        closeFind();
    });

    if (!findReplaceMode_) return;
    components::input(ui, "md.find.replace")
        .position(g.x + 8.0f, g.y + 39.0f)
        .size(210.0f, 28.0f)
        .value(findReplaceText_)
        .placeholder("替换为")
        .fontSize(12.0f)
        .inset(5.0f)
        .theme(comp)
        .style(style)
        .onChange([this](const std::string& v) {
            findReplaceText_ = v;
        })
        .build();
    components::button(ui, "md.find.replaceOne")
        .theme(comp, false)
        .position(g.x + 226.0f, g.y + 41.0f)
        .size(56.0f, 24.0f)
        .text("替换")
        .fontSize(11.0f)
        .disabled(findCur_ >= findHits_.size())
        .onClick([this, &ui] { replaceFindOne(ui); })
        .build();
    components::button(ui, "md.find.replaceAll")
        .theme(comp, false)
        .position(g.x + 288.0f, g.y + 41.0f)
        .size(76.0f, 24.0f)
        .text("全部替换")
        .fontSize(11.0f)
        .disabled(findHits_.empty())
        .onClick([this, &ui] { replaceFindAllNow(ui); })
        .build();
}

} // namespace module::markdown
