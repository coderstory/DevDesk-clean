// Markdown 模块·预览块（MarkdownModule 成员函数定义）：预览列 / 块流 / 实时态
// 单输入编辑 / 大纲面板 / 同步滚动 / 块级 undo-redo。
// 拆分第一步（抽编译单元）产物：类定义在 markdown_module_internal.h，
// 本文件只承载成员函数体，纯代码搬移，逻辑与签名零变化。

#include <ui_kit/density.h>  // need534：平台布局密度档
#include "markdown_module_internal.h"

#include <algorithm>  // std::clamp / std::min（need550 选区反查与矩形裁剪）
#include <cmath>    // std::floor（区间→rect 行切分）
#include <cstdio>   // std::snprintf（bug514 折叠提示文案 / 帧耗时日志）
#include <utility>  // std::move（check-std-includes：不靠传递包含）

namespace module::markdown {

namespace {

// need550：显示码点 → 字节偏移（UTF-8 lead byte 步进 + 钳位串尾；
// notepadSelCpToByte 同式）。码点切片天然不产 CJK/emoji 半字。
size_t mdSelCpToByte(const std::string& text, size_t cp) {
    size_t i = 0;
    for (size_t done = 0; done < cp && i < text.size(); ++done) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        i += std::min<size_t>(c >= 0xF0U ? 4 : c >= 0xE0U ? 3 : c >= 0xC0U ? 2 : 1,
                              text.size() - i);
    }
    return i;
}

// 阅读序归一 [cp0, cp1)；空选区（锚 = 焦）返回 false。
bool mdSelNormalized(size_t anchorCp, size_t focusCp, size_t* cp0, size_t* cp1) {
    if (anchorCp == focusCp) return false;
    *cp0 = std::min(anchorCp, focusCp);
    *cp1 = std::max(anchorCp, focusCp);
    return true;
}

}  // namespace

void MarkdownModule::drawOutlinePanel(eui::Ui& ui,
                      const eui::Screen& screen,
                      const core::theme::Tokens& t,
                      const components::theme::ThemeColorTokens& componentTheme) {
    if (!outlineOpen_) return;
    // need534：页级内边距改走平台密度档（mac 32 不变 / Windows 24 紧凑）。
    const float pad = ui_kit::density::pageInsetV();
    const float panelW = 264.0f;
    const float x = screen.width - pad - panelW;
    const float y = pad + ui_kit::density::headerH() + t.sizes.spacingLarge;
    // bug164：高度内容驱动，上限 = 原满高档（2026-10-25 批G：底补 32 下距与
    // 主体对齐——修前三态恒满高 681，空/少内容也占满整列）。
    const float panelMaxH = screen.height - pad - ui_kit::density::headerH() -
                            t.sizes.spacingLarge - pad;
    float panelContentH = 0.0f;
    if (outline_.empty()) {
        // 空态收最小：提示文案行数（未开笔记 1 行 / 有笔记无标题 2 行）+ 底距
        const int emptyLines = currentPath_.empty() ? 1 : 2;
        panelContentH = 52.0f + static_cast<float>(emptyLines) * 18.0f + 16.0f;
    } else {
        // 标题区 44 + 行高 30×条数 + 底距 16
        panelContentH = 44.0f +
                        static_cast<float>(outline_.size()) * 30.0f + 16.0f;
    }
    const float panelH = std::min(panelMaxH, panelContentH);

    ui.stack("md.outline.panel")
        .position(x, y)
        .size(panelW, panelH)
        .zIndex(10)
        .content([&] {
            // UAT3 T1：大纲浮面板原为暖橙 surfaceElevated 米色底（米黄根源之一），
            // 随页面主体整体 wechat 化——白卡底 + 一级分割线边框 + wechat 文字档。
            ui.rect("md.outline.panel.bg")
                .size(panelW, panelH)
                .color(ui_kit::cardSurface(t))
                .radius(t.sizes.radiusLarge)
                .border(1.0f, t.colors.borderDefault)
                .build();
            ui.text("md.outline.panel.title")
                .position(16.0f, 10.0f)
                .size(120.0f, core::theme::scaled(24.0f))
                .text("大纲")
                .fontSize(t.sizes.fontSizeBody)
                .lineHeight(core::theme::scaled(24.0f))
                .fontWeight(600)  // 面板标题档 600（need322 字重豁免名单：700→600 随迁）
                .color(t.colors.textPrimary)
                .build();
            components::button(ui, "md.outline.panel.close")
                .position(panelW - 44.0f, 8.0f)
                .size(32.0f, 28.0f)
                .text("✕")
                .fontSize(t.sizes.fontSizeSmall)
                .theme(componentTheme, false)
                .textColor(t.colors.textSecondary)
                .radius(t.sizes.radiusSmall)
                .onClick([this] { outlineOpen_ = false; })
                .build();

            if (outline_.empty()) {
                ui.text("md.outline.panel.empty")
                    .position(16.0f, 52.0f)
                    .size(panelW - 32.0f, core::theme::scaled(60.0f))
                    .text(currentPath_.empty() ? "先打开一篇笔记"
                                               : "没有标题\n用 # 开始一行即可加入大纲")
                    .fontSize(t.sizes.fontSizeSmall)
                    .lineHeight(core::theme::scaled(18.0f))
                    .wrap()
                    .color(t.colors.textTertiary)
                    .build();
                return;
            }

            // 当前节：光标行所在的上一个标题
            const int active = activeOutlineIndex(ui);

            size_t outlineKey = 0;
            for (const auto& h : outline_) {
                outlineKey = outlineKey * 1315423911u +
                             std::hash<std::string>{}(h.title) +
                             static_cast<size_t>(h.level);
            }
            components::scrollView(ui, "md.outline.scroll")
                .position(8.0f, 44.0f)
                .size(panelW - 16.0f, std::max(0.0f, panelH - 52.0f))
                .gap(0.0f)
                .step(40.0f)
                .theme(componentTheme)
                .contentKey("md.outline.scroll." + std::to_string(outlineKey))
                .content([&](eui::Ui& inner, float contentWidth,
                             float viewportHeight) {
                    (void)viewportHeight;
                    const float rowW = std::min(contentWidth, panelW - 16.0f);
                    for (size_t i = 0; i < outline_.size(); ++i) {
                        const MdHeading& h = outline_[i];
                        const std::string id =
                            "md.outline.item." + std::to_string(i);
                        const bool current = static_cast<int>(i) == active;
                        inner.stack(id)
                            .size(rowW, 30.0f)
                            .content([&] {
                                // UAT3 T1：行底/悬停/文字全部 wechat 化
                                //（选中 = 浅灰 selectedBg + 绿字，未选 = 白卡底 + 一级文字）
                                inner.rect(id + ".row")
                                    .size(rowW, 30.0f)
                                    .color(current ? t.colors.primarySoftBg
                                                   : ui_kit::cardSurface(t))
                                    .hoverColor(t.colors.hover)
                                    .radius(t.sizes.radiusSmall)
                                    .onClick([this, i, &ui, componentTheme] {
                                        jumpToHeading(ui, i, componentTheme);
                                    })
                                    .build();
                                inner.text(id + ".label")
                                    .position(12.0f + static_cast<float>(h.level - 1) * 14.0f,
                                              0.0f)
                                    .size(std::max(0.0f, rowW - 20.0f -
                                                   static_cast<float>(h.level - 1) * 14.0f),
                                          core::theme::scaled(30.0f))
                                    .text(h.title.empty() ? "(无标题)" : h.title)
                                    .fontSize(t.sizes.fontSizeSmall)
                                    .lineHeight(core::theme::scaled(30.0f))
                                    .verticalAlign(eui::VerticalAlign::Center)
                                    .color(current ? t.colors.primary
                                                   : t.colors.textPrimary)
                                    .fontWeight(current ? 600 : 400)
                                    .build();
                            })
                            .build();
                    }
                })
                .build();
        })
        .build();
}

void MarkdownModule::drawPreviewColumn(eui::Ui& ui,
                       float bodyH,
                       float midW,
                       const core::theme::Tokens& t,
                       const components::theme::ThemeColorTokens& componentTheme,
                       float gap) {
    (void)gap;
    // 池130：纯预览态 tab 带压在本列顶上（与 tab 同 x/宽），Split 态 tab 只压编辑列
    const float topInset = (mode_ == ViewMode::Preview) ? tabBandInset() : 0.0f;
    ui.stack("md.preview").size(midW, bodyH).content([&] {
        // 池128 单层玻璃壳（与编辑列同款三件套，见 drawGlassShell）；壳常驻——
        // 空态也铺（编辑列壳常驻同口径，空态也有画布边界；旧 .bg 列底亦恒画）
        {
            const float shellH = std::max(0.0f, bodyH - topInset);
            drawGlassShell(ui, "md.preview.shell", 0.0f, topInset, midW,
                           shellH, t);
        }

        float pvX = 20.0f;
        float pvW = midW - 40.0f;
        // 阅读态列宽随列宽自适应（2026-11-11 用户拍板：废 760 定宽阅读列，
        // 全屏/最大化后正文须铺满列宽，池 bug#4；Split 态本就无 clamp，两态同径）
        const float pvY = topInset + 16.0f;
        const float pvH = std::max(0.0f, bodyH - pvY - 16.0f);

        if (currentPath_.empty()) {
            ui.text("md.preview.hint")
                .position(pvX, pvY)
                .size(pvW, core::theme::scaled(40.0f))
                .text("选择笔记后在这里看到渲染结果")
                .fontSize(t.sizes.fontSizeBody)
                .lineHeight(core::theme::scaled(20.0f))
                .color(t.colors.textTertiary)
                .build();
            return;
        }

        const components::MarkdownStyle style =
            scaledPreviewStyle(componentTheme);
        // bug514：本帧物化判定先于任何显示域查询（选区矩形 / 命中反查 / 折叠提示都
        // 读 previewTruncated_/previewMaterializedBytes_）；同修订幂等零成本。
        ensurePreviewMaterialized();

        // 滚动位置来源：Split = 跟随时同步编辑区、手滚后取记账值；Preview = previewOffset_
        float scrollOffset = previewOffset_;
        if (mode_ == ViewMode::Split) {
            // bug546：编辑区 verticalScroll 变化（滚动 / 光标跟随 / 打开新笔记）
            // → 恢复跟随；手滚接管态不被每帧回推覆盖（旧实现每帧
            // ui.setScrollOffset 把滚轮位移单帧弹回 = 预览窗不能滚动）。
            const auto& st =
                ui.state<components::input_detail::InputModel::InputState>(
                    kEditorInputId);
            if (st.verticalScroll != splitEditorScrollSeen_) {
                splitEditorScrollSeen_ = st.verticalScroll;
                splitPreviewFollow_ = true;
            }
            scrollOffset = splitPreviewFollow_
                               ? computeSyncOffset(ui, pvW, pvH, style)
                               : splitPreviewOffset_;
        } else if (syncPreviewOnEnter_) {
            previewOffset_ = computeSyncOffset(ui, pvW, pvH, style);
            scrollOffset = previewOffset_;
            syncPreviewOnEnter_ = false;
        }

        auto scroll = components::scrollView(ui, "md.preview.scroll")
            .position(pvX, pvY)
            .size(pvW, pvH)
            .gap(t.sizes.spacing)
            .step(56.0f)
            .theme(componentTheme)
            .offset(scrollOffset)
            .contentKey("md.preview.scroll." + currentPath_ + "." +
                        std::to_string(previewTextHash_))
            // bug546：裁剪型内容（blockVisible 视口裁剪）必须随滚动重排——
            // 滚轮只改运行时偏移，不开则滚出 overscan 后新暴露区无元素（白板）。
            .composeOnScrollOffsetChange(true);
        // 池369：滚动总高供给缝（bug259-C 同款）——几何表同源供高，跳过
        // scrollview 整篇 scratch 测量 pass（长文档每次键变更全量建元 + layout，
        // 秒级卡顿主根因之一）。高度缓存职责由 provider 接管，contentKey 仅余
        // MeasureCache state id 语义。
        scroll.contentHeightProvider(
            [this, style](float contentWidth, float /*viewportHeight*/) {
                rebuildSyncMap(contentWidth, style);
                return syncMap_.totalHeight();
            });
        if (mode_ == ViewMode::Preview) {
            // 仅预览态允许手动滚动（滚轮写回 previewOffset_）
            scroll.onChange([this](float v) { previewOffset_ = v; });
        } else if (mode_ == ViewMode::Split) {
            // bug546：双栏同样接受滚轮/拖滚动条——记账并脱离编辑区跟随。
            // 程序化同步走 .offset() 声明值跳变（框架 syncOwnedScrollState：
            // declared 变才跳且不发 onChange），回调只可能是真实用户手势。
            scroll.onChange([this](float v) {
                splitPreviewOffset_ = v;
                splitPreviewFollow_ = false;
            });
        }
        scroll.content([&](eui::Ui& inner, float contentWidth, float viewportHeight) {
                lastPvContentWidth_ = contentWidth;  // 供同步滚动 estimateHeight 用
                // 池369：视口裁剪（bug259-C 查看器同款口径）——只建视口附近块
                //（上 1 屏 / 下 2 屏余量，向下滚动是主阅读方向多留防快滚露白）。
                // 几何 = 同源估计表（渲染核 absY 定位），屏外块本就不可见，
                // 渲染结果不变。scrollOffset 用本帧回写值（滚轮事件先于 compose 落账）。
                const float cullVh = std::max(viewportHeight, 480.0f);
                const float cullTop = scrollOffset - cullVh;
                const float cullBottom = scrollOffset + cullVh * 2.0f;
                BlockFlowHooks hooks;
                hooks.blockVisible = [this, cullTop, cullBottom](size_t k) {
                    const float top = syncMap_.blockTopY(k);
                    return top + syncMap_.blockHeight(k) >= cullTop &&
                           top <= cullBottom;
                };
                // bug547：渲染文本无选区 API（框架 selection 面仅 components::input），
                // 复制契约走块右键菜单（复制本段/全文 Markdown 源文）。
                hooks.onBlockContextMenu =
                    [this](size_t k, const components::MouseEvent& ev) {
                        openPreviewContextMenu(k, ev);
                    };
                // need550：拖选三件（Preview/Split 同通路；Live 不注册，编辑区
                // 行为零变化）。坐标 = 块包裹局部；反查快照取本帧渲染同源值。
                previewSelStyle_ = style;
                previewSelWidth_ = contentWidth;
                hooks.onBlockPress =
                    [this](size_t k, const components::MouseEvent& ev) {
                        previewSelPress(k, ev);
                    };
                hooks.onBlockDrag =
                    [this](size_t k, const components::MouseEvent& ev) {
                        previewSelDrag(k, ev);
                    };
                hooks.onBlockRelease =
                    [this](size_t k, const components::MouseEvent& ev) {
                        previewSelRelease(k, ev);
                    };
                // 选区高亮：文档系矩形（与渲染同源的整篇显示码点域）先按本帧一次
                // 算出，再在 afterHitOverlay 里按块裁剪成块局部坐标绘制——半透明
                // 叠在文字上，不消费命中。rev 不符（Split 编辑过）即视为无选区。
                // bug514：显示域取预览渲染域（截断时 = 前缀文本），避免整篇物化。
                std::vector<MdHitRect> selRects;
                size_t selCp0 = 0, selCp1 = 0;
                if (previewSelHasText_ && previewSelRev_ == editorTextRev_ &&
                    mdSelNormalized(previewSelAnchorCp_, previewSelFocusCp_,
                                    &selCp0, &selCp1)) {
                    for (const auto& hr :
                         components::MarkdownBuilder::
                             hitRectsForDisplayRangeDoc(previewRenderText(),
                                                        contentWidth, style,
                                                        selCp0, selCp1)) {
                        selRects.push_back(MdHitRect{hr.x, hr.y, hr.w, hr.h});
                    }
                }
                if (!selRects.empty()) {
                    const auto& th = core::theme::current();
                    const eui::Color selFill = components::theme::withAlpha(
                        th.colors.info, th.isDark ? 0.22f : 0.16f);
                    hooks.afterHitOverlay = [this, &selRects, selFill](
                                                eui::Ui& inner, size_t k,
                                                const std::string& hitId) {
                        const float top = syncMap_.blockTopY(k);
                        const float bottom = top + syncMap_.blockHeight(k);
                        size_t i = 0;
                        for (const MdHitRect& r : selRects) {
                            const float y0 = std::max(r.y, top);
                            const float y1 = std::min(r.y + r.h, bottom);
                            if (y1 <= y0 || r.w <= 0.0f) continue;
                            inner.rect(hitId + ".sel." + std::to_string(i++))
                                .position(r.x, y0 - top)
                                .size(r.w, y1 - y0)
                                .color(selFill)
                                .build();
                        }
                    };
                }
                // 逐块渲染与实时态共用 drawBlockFlow；点击定位要写模块 Ui，
                // 故闭包捕获外层 ui。裁剪注入点见上（blockVisible）。
                drawBlockFlow(inner, contentWidth, t, style, "md.preview",
                              [this, &ui](size_t k, float y) {
                                  handlePreviewBlockClick(ui, k, y);
                              },
                              hooks);
            })
            .build();
        // 直写实例 offset 只在纯预览态（滚轮已同值回写，push 幂等）。双栏不推：
        // 同步落地由 .offset(scrollOffset) 声明值跳变负责（declared 变才跳），
        // 每帧 setScrollOffset 会在手滚帧把滚轮位移弹回同步值（bug546 根因）。
        if (mode_ == ViewMode::Preview) {
            ui.setScrollOffset("md.preview.scroll", scrollOffset);
        }
        // bug514：物化被截断 → 列底叠一条提示（说明预览只显示前缀、全文仍在
        // 编辑区）。绝对定位在滚动区之上、列内右下，不占滚动内容高度。
        if (previewTruncated_) {
            const float noticeH = 40.0f;
            const float noticeW = std::min(pvW, 460.0f);
            const float noticeX = pvX + (pvW - noticeW) * 0.5f;
            const float noticeY = pvY + pvH - noticeH - 12.0f;
            ui.stack("md.preview.trunc")
                .position(noticeX, noticeY)
                .size(noticeW, noticeH)
                .zIndex(11)
                .content([&] {
                    ui.rect("md.preview.trunc.bg")
                        .size(noticeW, noticeH)
                        .color(ui_kit::cardSurface(t))
                        .radius(t.sizes.radiusSmall)
                        .border(1.0f, t.colors.borderDefault)
                        .build();
                    char buf[256];
                    std::snprintf(
                        buf, sizeof(buf),
                        "笔记较大，预览仅显示前 %zu KB（全文共 %zu KB）；"
                        "编辑区仍为完整全文",
                        previewMaterializedBytes_ / 1024,
                        editorText_.size() / 1024);
                    ui.text("md.preview.trunc.text")
                        .position(12.0f, 10.0f)
                        .size(noticeW - 24.0f, core::theme::scaled(20.0f))
                        .text(buf)
                        .fontSize(t.sizes.fontSizeSmall)
                        .lineHeight(core::theme::scaled(20.0f))
                        .color(t.colors.textSecondary)
                        .build();
                })
                .build();
        }
    }).build();
}

// ─── need550 预览拖选（移植 need345 记事本选区）────────────────────────
std::string mdPreviewSelectionText(const std::string& source, size_t anchorCp,
                                   size_t focusCp) {
    size_t cp0 = 0, cp1 = 0;
    if (!mdSelNormalized(anchorCp, focusCp, &cp0, &cp1)) return {};
    const std::string display = components::MarkdownBuilder::displayTextOf(source);
    const size_t begin = mdSelCpToByte(display, cp0);
    const size_t end = mdSelCpToByte(display, cp1);
    if (begin >= end) return {};
    return display.substr(begin, end - begin);
}

// 指针（块包裹局部）→ 整篇显示码点：y 抬到文档系（syncMap_ 块顶几何与逐块
// 渲染同源）——负 y 不钳：拖过块顶 = 向上跨块扩焦，显示域按最近块兜底；
// x 钳渲染宽（notepadSelHitCp 同式，横向出界即行首/行尾）。
size_t MarkdownModule::previewSelHitCp(size_t blockIndex,
                                       const components::MouseEvent& ev) const {
    if (previewSelWidth_ <= 1.0f) return 0;
    // bug514：反查域与渲染域同源（截断时 = 前缀文本），防止把整篇 displayText 物化。
    const auto hit = components::MarkdownBuilder::displayCpForPoint(
        previewRenderText(), previewSelWidth_, previewSelStyle_,
        std::clamp(ev.x, 0.0f, previewSelWidth_),
        syncMap_.blockTopY(blockIndex) + ev.y);
    return hit.ok ? hit.cp : 0;
}

// 按下：清旧选区并落锚点（简单点击 = 空选区；Split 下 onTap 跳编辑区不受影响——
// 拖动超过阈值后 mouseArea 抑制 click）。
void MarkdownModule::previewSelPress(size_t blockIndex,
                                     const components::MouseEvent& ev) {
    previewSelDragging_ = true;
    previewSelHasText_ = false;
    previewSelRev_ = editorTextRev_;
    previewSelAnchorCp_ = previewSelFocusCp_ = previewSelHitCp(blockIndex, ev);
}

// 拖动：焦点实时跟随（非空即实时高亮；矩形层 compose 每帧按选区态画）。
void MarkdownModule::previewSelDrag(size_t blockIndex,
                                    const components::MouseEvent& ev) {
    if (!previewSelDragging_) return;
    previewSelFocusCp_ = previewSelHitCp(blockIndex, ev);
    previewSelHasText_ = previewSelAnchorCp_ != previewSelFocusCp_ &&
                         previewSelRev_ == editorTextRev_;
}

// 抬起：非空选区 = 保留高亮 + 选中即复制（记事本口径）；空选区只清零不写剪贴板。
// Split 下编辑区聚焦时 Ctrl+C 归编辑器，自动复制是双栏侧唯一的复制通道。
void MarkdownModule::previewSelRelease(size_t blockIndex,
                                       const components::MouseEvent& ev) {
    if (!previewSelDragging_) return;  // 无在途按压的释放（异常时序）不动作
    previewSelDragging_ = false;
    previewSelFocusCp_ = previewSelHitCp(blockIndex, ev);
    previewSelHasText_ = previewSelAnchorCp_ != previewSelFocusCp_ &&
                         previewSelRev_ == editorTextRev_;
    if (previewSelHasText_) {
        copyPreviewText(previewSelText(), "预览选区文本");
    }
}

std::string MarkdownModule::previewSelText() const {
    // bug514：选择域与渲染域同源（截断时 = 前缀文本，不物化整篇 displayText）。
    return mdPreviewSelectionText(previewRenderText(), previewSelAnchorCp_,
                                  previewSelFocusCp_);
}

void MarkdownModule::drawBlockFlow(eui::Ui& ui,
                   float contentWidth,
                   const core::theme::Tokens& t,
                   const components::MarkdownStyle& style,
                   const std::string& prefix,
                   const std::function<void(size_t, float)>& onBlockTap,
                   const BlockFlowHooks& hooks) {
    if (blockModel_.text() != editorText_) {
        blockModel_.update(editorText_);  // 防御：理论不可达
    }
    // bug514：块域按预算取前缀（Live 态全文，Preview/Split 前缀）。块源码直接从
    // 整篇 editorText_ 取：前缀块区间索引整篇（无前缀文本拷贝），与几何表同源。
    const std::vector<MdBlock>& docBlocks = previewRenderBlocks();
    // 几何表重建留在委托侧（键控用编辑器成员态 editorTextRev_）；
    // Preview/Live 态是唯一重建点，渲染核只读表值。
    rebuildSyncMap(contentWidth, style);
    MdBlockFlowDeps deps{
        docBlocks,
        editorText_,
        previewCodeCache_,
        syncMap_,
        previewHover_,
        [this](eui::Ui& codeUi, const std::string& partId,
               const MdPreviewCodeHighlight& hl, float w,
               const components::MarkdownStyle& st, bool hov,
               const eui::Color& tint) {
            drawPreviewCodeBlock(codeUi, partId, hl, w, st, hov, tint);
        },
        &mermaidCache_,
        [this](eui::Ui& mmdUi, const std::string& partId,
               const MdMermaidEntry& entry, float w,
               const components::MarkdownStyle& st, bool hov,
               const eui::Color& tint) {
            drawMermaidBlock(mmdUi, partId, entry, w, st, hov, tint);
        }};
    mdDrawBlockFlowCore(ui, contentWidth, t, style, prefix, onBlockTap, deps,
                        hooks);
}

// ─── 块流渲染核（U2 抽核）──────────────────────────────────────────────
// 自 MarkdownModule::drawBlockFlow 原样平移：状态全部来自 deps/hooks 显式参数，
// 渲染决策与顺序同编辑器时代逐行一致（行为守卫 = md_module_blockflow_hook_contrast）。
void mdDrawBlockFlowCore(eui::Ui& ui,
                         float contentWidth,
                         const core::theme::Tokens& t,
                         const components::MarkdownStyle& style,
                         const std::string& prefix,
                         const std::function<void(size_t, float)>& onBlockTap,
                         const MdBlockFlowDeps& deps,
                         const BlockFlowHooks& hooks) {
    // 色表注入（每帧）：主题切换时缓存旧色条目自动作废
    deps.codeCache.setColors(mdHighlightColors(t));
    const auto& blocks = deps.blocks;
    std::vector<int> activeCodeIds;  // 本帧 CodeFence 块，供缓存回收
    // UAT3 T1：块 hover 底衬随页面主体 wechat 化（浅灰，同 surfaceHover 口径）。
    const eui::Color hoverTint = t.colors.hover;
    // 视口裁剪（bug259-C）：blockVisible 在位 = 裁剪模式，根容器改【绝对定位
    // stack】（高 = 几何表 totalHeight，与 scrollview contentHeightProvider 同源），
    // 可见块包裹按 blockTopY(k) 定 y——流式 column 下跳块会让后续可见块上移、
    // 与滚动总高脱钩（几何表与实际渲染错位），绝对定位保证裁剪后几何不变。
    // 默认（无钩子）路径保持流式 column 零行为变化（预览/编辑器）。
    const bool culledFlow = hooks.blockVisible != nullptr;
    // 单块渲染（含查询缝发射）；absY = 裁剪模式下包裹按几何表 topY 绝对定位。
    auto renderBlock = [&](size_t k, bool absY) {
        const MdBlock& b = blocks[k];
                const bool hovered = deps.hover.hovered(b.stableId);
                const float hk = deps.syncMap.blockHeight(k);
                // 包裹高默认取几何表 H_k，注入点可覆盖：实时态活动块改取 input
                // 贴合高（源码行数与渲染高不等，用 H_k 会切成输入框内部滚动）。
                const float wrapH =
                    hooks.wrapHeight ? hooks.wrapHeight(k, b, hk, contentWidth)
                                     : hk;
                // 逐块交互包裹
                // 上游无逐块命中/指针事件，这里给每块包固定高 stack：hover 底衬最下、
                // 内容居中、透明 MouseArea 覆盖层最上；透明 mouseArea 不劫持滚动。
                const std::string wrapId =
                    prefix + ".blk." + std::to_string(b.stableId);
                auto wrap = ui.stack(wrapId)
                    .width(contentWidth)
                    .height(wrapH);
                if (absY) {
                    wrap.y(deps.syncMap.blockTopY(k));
                }
                wrap.content([&] {
                        // hover 底衬（CodeFence bg 不透明，走混色参数由块自身呈现）
                        ui.rect(wrapId + ".hl")
                            .size(contentWidth, wrapH)
                            .radius(style.radius)
                            .color(hovered
                                       ? hoverTint
                                       : eui::Color{0.0f, 0.0f, 0.0f, 0.0f})
                            .build();
                        // 注入点：视图态可自绘本块内容（返回 true = 已画，跳过下方渲染通路）。
                        bool contentDrawn =
                            hooks.drawContent &&
                            hooks.drawContent(ui, k, b, wrapId, contentWidth,
                                              wrapH);
                        // mermaid 分流（need559）：lang==mermaid 且 flowchart
                        // parse+layout 成功 → 图自绘；非 mermaid / 失败 / 非
                        // flowchart（erDiagram、sequence、gantt 等）→ 落到下方
                        // 高亮路径（降级 = 回原路，现有行为零回归）。
                        if (!contentDrawn &&
                            b.kind == MdBlockKind::CodeFence &&
                            deps.mermaidCache && deps.drawMermaidBlock) {
                            const MdMermaidStyle mStyle = mdMermaidStyleFor(style, t);
                            const MdMermaidEntry* m = mdMermaidCachedEntry(
                                *deps.mermaidCache, b, deps.docText, mStyle);
                            if (m && m->status == MdMermaidStatus::Ok) {
                                activeCodeIds.push_back(b.stableId);
                                deps.drawMermaidBlock(ui, wrapId + ".mmd", *m,
                                                      contentWidth, style,
                                                      hovered, hoverTint);
                                contentDrawn = true;
                            }
                        }
                        if (!contentDrawn &&
                            b.kind == MdBlockKind::CodeFence &&
                            deps.drawCodeBlock) {
                            // CodeFence 自绘：上游代码块单色且不暴露预解析注入。
                            // 未变块命中 (stableId, hash) 缓存零重算。
                            const MdPreviewCodeHighlight* hl =
                                deps.codeCache.get(b.stableId, b.hash);
                            if (!hl) {
                                MdPreviewCodeHighlight fresh =
                                    mdPreviewCodeHighlight(
                                        deps.docText.substr(
                                            b.start, b.end - b.start),
                                        mdHighlightColors(t));
                                if (fresh.ok) {
                                    deps.codeCache.put(
                                        b.stableId, b.hash, std::move(fresh));
                                    hl = deps.codeCache.get(b.stableId,
                                                            b.hash);
                                }
                            }
                            if (hl) {
                                activeCodeIds.push_back(b.stableId);
                                deps.drawCodeBlock(ui, wrapId + ".code", *hl,
                                                   contentWidth, style,
                                                   hovered, hoverTint);
                                contentDrawn = true;
                            }
                        }
                        if (!contentDrawn) {
                            components::markdown(
                                ui,
                                prefix + ".block." +
                                    std::to_string(b.stableId))
                                .markdown(deps.docText.substr(
                                    b.start, b.end - b.start))
                                .width(contentWidth)
                                .wrapContentHeight()
                                .style(style)
                                .build();
                        }
                        // 「区间→rect」查询缝：内容（含文本度量）已建，块局部
                        // 坐标此时可解析。矩形在真实 inline 布局上反解（渲染同源
                        // 零漂移，bug259-G），区间口径 = 显示文本码点；纵向钳到块
                        // 包裹内。
                        if (hooks.pendingRangeQuery && hooks.onRangeRect) {
                            const std::string btext =
                                deps.docText.substr(b.start, b.end - b.start);
                            for (const MdRangeSpan& span :
                                 hooks.pendingRangeQuery(k)) {
                                for (const auto& hr :
                                     components::MarkdownBuilder::
                                         hitRectsForDisplayRange(
                                             btext, contentWidth, style,
                                             span.begin, span.end)) {
                                    MdHitRect r{hr.x, hr.y, hr.w, hr.h};
                                    if (r.y + r.h > wrapH) {
                                        r.h = std::max(0.0f, wrapH - r.y);
                                    }
                                    // 纵向钳制后可能剩 0 高（块尾残条）：
                                    // 不回吐，避免 afterHitOverlay 画隐形占位
                                    // 矩形（复核 P3；w<=0 同理不回吐）。
                                    if (r.h > 0.0f && r.w > 0.0f) {
                                        hooks.onRangeRect(k, span, r);
                                    }
                                }
                            }
                        }
                        // 透明 hit 覆盖层；onTap 的 y 为区域局部坐标，反查回编辑器行
                        auto hit =
                            components::mouseArea(ui, wrapId + ".hit")
                                .size(contentWidth, wrapH);
                        if (onBlockTap) {
                            hit.onTap([onBlockTap, k](
                                          const components::MouseEvent& ev) {
                                onBlockTap(k, static_cast<float>(ev.y));
                            });
                        }
                        // 块指针缝（need264 文本拖选）：回调按值拷贝（构建期后
                        // 派发，禁引用栈上 hooks——internal.h 注释）；注册态光标
                        // 改 IBeam（文本选择示能；编辑器不注册保持 Hand 原样）。
                        if (hooks.onBlockPress) {
                            hit.cursor(core::CursorShape::IBeam);
                            hit.onPress(
                                [fn = hooks.onBlockPress,
                                 k](const components::MouseEvent& ev) {
                                    fn(k, ev);
                                });
                        }
                        if (hooks.onBlockDrag) {
                            hit.onDrag(
                                [fn = hooks.onBlockDrag,
                                 k](const components::MouseEvent& ev) {
                                    fn(k, ev);
                                });
                        }
                        if (hooks.onBlockRelease) {
                            hit.onRelease(
                                [fn = hooks.onBlockRelease,
                                 k](const components::MouseEvent& ev) {
                                    fn(k, ev);
                                });
                        }
                        // bug547 预览右键（块源文复制菜单）；坐标 = 块包裹局部，
                        // 菜单锚点由回调换算到页面坐标。
                        if (hooks.onBlockContextMenu) {
                            hit.onContextMenu(
                                [fn = hooks.onBlockContextMenu,
                                 k](const components::MouseEvent& ev) {
                                    fn(k, ev);
                                });
                        }
                        // onHover 回调是帧后事件（构建期已返回），禁引用捕获
                        // 栈上 deps——按值捕 hover 状态指针（所指对象 = 调用方
                        // 成员态，寿命覆盖 lambda），原 [this, sid] 等价形态。
                        hit.onHover([hv = &deps.hover,
                                     sid = b.stableId](bool h) {
                               if (h) hv->enter(sid);
                               else hv->leave(sid);
                           })
                            .build();
                        // 注入点收尾：实时态活动块在此关覆盖层命中，
                        // 否则覆盖层（命中取最上层）会抢走 input 的点击与焦点。
                        if (hooks.afterHitOverlay) {
                            hooks.afterHitOverlay(ui, k, wrapId + ".hit");
                        }
                    })
                    .build();
    };
    if (culledFlow) {
        ui.stack(prefix + ".blocks")
            .width(contentWidth)
            .height(deps.syncMap.totalHeight())
            .content([&] {
                for (size_t k = 0; k < blocks.size(); ++k) {
                    if (!hooks.blockVisible(k)) {
                        continue;
                    }
                    renderBlock(k, /*absY=*/true);
                }
            })
            .build();
    } else {
        ui.column(prefix + ".blocks")
            .width(contentWidth)
            .gap(style.blockGap)
            .content([&] {
                for (size_t k = 0; k < blocks.size(); ++k) {
                    renderBlock(k, /*absY=*/false);
                }
            })
            .build();
    }
    // 代码高亮缓存回收（复核 P1 硬门，bug259-C）：默认路径全量建元，帧帧活跃集
    // 完整，「本帧不活跃即删」正确；culled 模式屏外块不进活跃集，逐帧 prune 会
    // 把滚出视口的代码块高亮删掉 → 每次重入视口重跑 md4c+tokenize（滚动复卡，
    // 直接对冲裁剪收益）。裁剪模式跳过 prune：文档内容不可变（hash 键守卫），
    // 缓存上界 = 全文档代码块数，会话内有界；setColors 主题切换仍整表作废。
    if (!culledFlow) {
        deps.codeCache.pruneActive(activeCodeIds);
        if (deps.mermaidCache) {
            deps.mermaidCache->pruneActive(activeCodeIds);  // 同款回收语义
        }
    }
}

int MarkdownModule::liveCaretDisplayLine(const MdBlock& b, const std::string& blockText,
                         int local, float textWidth, float fontSize) {
    if (liveCaret_.stableId == b.stableId && liveCaret_.hash == b.hash &&
        liveCaret_.local == local && liveCaret_.width == textWidth &&
        liveCaret_.fontSize == fontSize) {
        return liveCaret_.line;
    }
    using InputModel = components::input_detail::InputModel;
    const auto lines = InputModel::measureLines(blockText, kLiveInputFontFamily,
                                                fontSize, textWidth);
    liveCaret_ = LiveCaretMemo{
        b.stableId, b.hash, local, textWidth, fontSize,
        InputModel::lineIndexFor(lines, local)};
    return liveCaret_.line;
}

void MarkdownModule::liveScrollFollowMaybe(eui::Ui& ui, const MdBlock& b,
                           const std::string& blockText, int localCursor,
                           float contentWidth, float viewportH) {
    if (!liveFollow_) return;                       // 用户滚动后：不干预
    if (viewportH <= 0.0f || contentWidth <= 0.0f) return;
    const float fontSize = mdEditorFontSize();
    const float textWidth =
        std::max(0.0f, contentWidth - kLiveInputInset * 2.0f);
    const float lineH = fontSize * kInputLineHeightFactor;
    const size_t local =
        localCursor <= 0
            ? 0
            : std::min(static_cast<size_t>(localCursor), blockText.size());
    const int caretLine = liveCaretDisplayLine(
        b, blockText, static_cast<int>(local), textWidth, fontSize);
    const float caretDocY = syncMap_.blockTopY(liveActiveBlock_) +
                            kLiveInputInset +
                            static_cast<float>(caretLine) * lineH;
    const MdLiveFollowDecision d = mdLiveFollowOffset(
        caretDocY, viewportH, liveScrollY_, liveMaxOffset_);
    if (!d.pull || d.offset == liveScrollY_) return;   // no-op 抑制
    liveScrollY_ = d.offset;
    // 程序化来源标记：onChange 凭它区分跟随落地与用户滚轮（回写不关 liveFollow_）；
    // 同帧消费，漏清由 drawLiveColumn 开头清零兜底。
    liveProgrammaticScroll_ = true;
    ui.setScrollOffset("md.live.scroll", d.offset);
    LOG_DEBUG("[live] follow: prog=1 applied offset=" +
              std::to_string(d.offset));
    LOG_DEBUG("[live] follow pull: caret=" + std::to_string(caretDocY) +
              " block=" + std::to_string(liveActiveBlock_) +
              " line=" + std::to_string(caretLine) +
              " offset=" + std::to_string(d.offset) + " viewport=" +
              std::to_string(viewportH) + " max=" +
              std::to_string(liveMaxOffset_));
}

void MarkdownModule::drawLiveColumn(eui::Ui& ui,
                    float bodyH,
                    float midW,
                    const core::theme::Tokens& t,
                    const components::theme::ThemeColorTokens& componentTheme) {
    // 整列 compose 耗时日志（DEBUG 级）
    const auto tCompose0 = std::chrono::steady_clock::now();
    // 程序化标记漏清在下帧开头清零（残留会把用户滚轮误判成程序化来源）。
    liveProgrammaticScroll_ = false;
    // 列壳与编辑态共用同一实现；两态都不钳列宽：正文列 = 栏宽 − 2×8px 留白。
    // 池130：tab 带压在本列（实时态单栏，与 tab 同 x/宽）顶上。
    drawTextColumnChrome(
        ui, "md.live", bodyH, midW, t, componentTheme, tabBandInset(),
        [&](const TextColumnGeometry& g) {
            const components::MarkdownStyle style =
                scaledPreviewStyle(componentTheme);
            // 输入框状态换代（释放点）
            // enterLiveState 置位，本帧先释放再建 input；释放会清焦点，
            // 必须与 liveFocusPending_ 同帧补发配对。id 落在被释放前缀下
            // 会每次切块清焦点 + 清 InputState。
            if (liveInputStateFresh_) {
                liveInputStateFresh_ = false;
                ui.releaseStateScope(kLiveInputId);
                LOG_DEBUG("[live] release scope=md.live.input");
            }
            // 活动块锚（文档字节偏移）
            // 进实时态以编辑器文档光标为初始锚；此后每帧跟着活动 input 真实光标推进。
            LiveBlockCtx live;
            live.theme = &componentTheme;
            bool hasActive = false;
            if (!blockModel_.blocks().empty()) {
                const std::vector<MdBlock>& bs = blockModel_.blocks();
                const auto& lst = ui.state<
                    components::input_detail::InputModel::InputState>(
                    kLiveInputId);
                if (!liveCursorValid_) {
                    const auto& ed = ui.state<
                        components::input_detail::InputModel::InputState>(
                        kEditorInputId);
                    liveCursorByte_ =
                        ed.cursor > 0 ? static_cast<size_t>(ed.cursor) : 0;
                    liveCursorValid_ = true;
                    liveActiveBlock_ =
                        mdLiveActiveBlockIndex(blockModel_, liveCursorByte_);
                    // 本帧 input 尚未与本块同步，基准取块起点；真实落点由换文本帧反向写入。
                    liveInputStart_ = bs[liveActiveBlock_].start;
                    resetLiveUndoBaseline();
                } else if (liveCaretPending_) {
                    // 本帧锚由 setLiveCursor 显式定下；此刻 input 光标还是上一块
                    // 局部坐标，拿它反推会错位，本帧跳过重推。
                } else if (!mdLiveCompositionFrozen(lst.compositionText)) {
                    // 锚必须跟着真实光标走（文档字节 = 输入框文本起点 + 块内光标），
                    // 冻结在进态旧值会让重切后光标跳块首。
                    // 基准取上一帧的 liveInputStart_（重切后文本可跨块）。
                    const size_t local =
                        lst.cursor > 0 ? static_cast<size_t>(lst.cursor) : 0;
                    liveCursorByte_ = liveInputStart_ + local;
                    liveActiveBlock_ =
                        mdLiveActiveBlockIndex(blockModel_, liveCursorByte_);
                    liveInputStart_ = bs[liveActiveBlock_].start;
                }
                // caret 变了 = 一次光标事件（打字 / 方向键 / 点进输入框）→ 恢复跟随；
                // 用户滚轮已关掉它。
                if (lst.cursor != liveCursorSeen_) {
                    liveCursorSeen_ = lst.cursor;
                    liveFollow_ = true;
                }
                // 跟随判定 + 落地须在 scrollView build 之后（见 liveScrollFollowMaybe）。
                live.activeBlock = liveActiveBlock_;
                hasActive = true;
            }
            // 实时态块级特判经注入点传入
            // 活动块 = 源码态 input：wrapHeight 改贴合高、drawContent 改由 input
            // 呈现、afterHitOverlay 关掉覆盖层命中；非活动块走默认路。
            BlockFlowHooks hooks;
            // 单块高度上限：贴合高超过视口 0.7 倍时封顶（封顶后 input 内部滚动，
            // 外层滚轮在该块成死区）。liveInputCapped_ 供 over 探针区分预期与回归。
            // 池369：贴合高改由 applyLiveGeometryOverride 每帧统一计算（几何表
            // 覆盖同值同源），钩只读结果——原钩内独立计算与几何表合一，杜绝漂移。
            hooks.wrapHeight = [this, &live](size_t k, const MdBlock& b,
                                             float geometryHeight,
                                             float contentWidth) {
                (void)b;
                (void)contentWidth;
                if (k != live.activeBlock) return geometryHeight;
                return liveActiveWrapH_;
            };
            hooks.drawContent = [this, &live, &style](
                                    eui::Ui& inner, size_t k,
                                    const MdBlock& b,
                                    const std::string& wrapId,
                                    float contentWidth,
                                    float wrapHeight) {
                if (k != live.activeBlock) return false;
                drawLiveInputBlock(inner, b, liveBlockText(b), wrapId,
                                   contentWidth, wrapHeight, style, live);
                return true;  // 已画：跳过下方渲染通路
            };
            // 不捕获 this：clang -Wunused-lambda-capture（GCC 不报）。
            hooks.afterHitOverlay = [&live](eui::Ui& inner, size_t k,
                                                  const std::string& hitId) {
                if (k != live.activeBlock) return;
                if (auto* hitEl = inner.find(hitId)) {
                    hitEl->hitTestMode = core::dsl::HitTestMode::None;
                }
            };
            // 单一滚动权威 = 本 scrollView；活动块 input 内容贴合不吃滚轮
            components::scrollView(ui, "md.live.scroll")
                .position(g.x, g.y)
                .size(g.w, g.h)
                .gap(t.sizes.spacing)
                .step(56.0f)
                .theme(componentTheme)
                .offset(liveScrollY_)
            // contentKey 不用：实态点击切块会换 key → scrollView 视为全新内容 → 滚动归零。
            // 若用 contentKey 带 activeBlockStableId，cache 只在点击帧 miss；不带则
            // cache 永久返回旧活动块高度、maxOffset 永误。
            // 池369修正（原「每帧实量 O(blocks) 可忽略」假设被实测推翻——60KB 文档
            // 实量 = 整篇 scratch 建元 + layout，单帧 5-13s）：滚动总高改几何表供给
            //（bug259-C 同款供给缝），同源估计 + 活动块贴合覆盖，总高与真实排版一致。
            // 规则性注释：实时模式点击不得重建编辑器子树 / id 必须稳定，否则滚动重置。
            .contentHeightProvider(
                [this, style, capVh = g.h](float contentWidth,
                                           float /*viewportHeight*/) {
                    rebuildSyncMap(contentWidth, style);
                    applyLiveGeometryOverride(contentWidth, capVh);
                    return syncMap_.totalHeight();
                })
            .onChange([this](float v) {
                    // 程序化来源（跟随落地 echo）：只记账、不关跟随
                    if (liveProgrammaticScroll_) {
                        liveProgrammaticScroll_ = false;
                        liveScrollY_ = v;
                        return;
                    }
                    // 用户滚动：记账 + 关跟随（直到下一次光标事件）
                    liveScrollY_ = v;
                    liveFollow_ = false;
                    LOG_DEBUG("[live] follow: wheel disarmed");
                })
                .content([&](eui::Ui& inner, float contentWidth, float viewportHeight) {
                    // 跟随判据的排版宽（滞后一帧，窗口缩放时才变）
                    liveContentWidth_ = contentWidth;
                    // 池369：几何覆盖先于建元（渲染核绝对定位流读表在先；
                    // provider 已同参算过一次，此处幂等重算 = 宽度键定版对齐）。
                    rebuildSyncMap(contentWidth, style);
                    applyLiveGeometryOverride(contentWidth, g.h);
                    // 池369：视口裁剪（bug259-C 查看器同款口径）——只建视口附近
                    // 块；活动块恒建（input 滚出视口也不拆：焦点/打字/跟随依赖）。
                    // liveScrollY_ 用本帧推送值（滚轮事件先于 compose 落账）。
                    const float cullVh = std::max(viewportHeight, 480.0f);
                    const float cullTop = liveScrollY_ - cullVh;
                    const float cullBottom = liveScrollY_ + cullVh * 2.0f;
                    hooks.blockVisible = [this, cullTop, cullBottom](size_t k) {
                        if (k == liveActiveBlock_) return true;
                        const float top = syncMap_.blockTopY(k);
                        return top + syncMap_.blockHeight(k) >= cullTop &&
                               top <= cullBottom;
                    };
                    drawBlockFlow(inner, contentWidth, t, style, "md.live",
                                  [this, &ui](size_t k, float y) {
                                      handleLiveBlockClick(ui, k, y);
                                  },
                                  hooks);
                })
                .build();
            // 按框架声明值回读钳位：内容变矮时记账值随之收敛
            if (const auto* svEl = ui.find("md.live.scroll")) {
                liveMaxOffset_ = svEl->scrollMaxOffset;
                liveScrollY_ = svEl->scrollOffset;
            }
            // 跟随判定 + 落地须在 scrollView build + 回读钳位之后。评估守卫：
            // 组字在飞不评、liveCaretPending_ 帧不评、几何表滞后一帧（跨块错位下帧自纠）。
            if (liveFollow_ && !liveCaretPending_ &&
                liveActiveBlock_ < blockModel_.blocks().size()) {
                const auto& lstFollow = ui.state<
                    components::input_detail::InputModel::InputState>(
                    kLiveInputId);
                if (!mdLiveCompositionFrozen(lstFollow.compositionText)) {
                    const MdBlock& ab =
                        blockModel_.blocks()[liveActiveBlock_];
                    liveScrollFollowMaybe(ui, ab, liveBlockText(ab),
                                          lstFollow.cursor,
                                          liveContentWidth_, g.h);
                }
            }
            // 写光标一次性请求已消费，帧末清位（下帧锚由真实光标重推，写了也是同值）。
            liveCaretPending_ = false;

            // 进实时态首帧同帧补发 requestFocus（目标须已在当帧树中），只发
            // <input id>.hit（组件按 .hit 判聚焦，发基 id 会不画 caret）。
            if (liveFocusPending_) {
                liveFocusPending_ = false;
                if (hasActive) ui.requestFocus(kLiveInputHitId);
            }
            // 整列 compose 耗时日志（含 scrollView 测量 pass）
            const auto tCompose1 = std::chrono::steady_clock::now();
            char msBuf[32];
            std::snprintf(msBuf, sizeof(msBuf), "%.2f",
                          std::chrono::duration<double, std::milli>(
                              tCompose1 - tCompose0)
                              .count());
            LOG_DEBUG(std::string("[live] frame compose ms=") + msBuf);
        });
}

void MarkdownModule::drawPreviewCodeBlock(eui::Ui& ui,
                          const std::string& partId,
                          const MdPreviewCodeHighlight& hl,
                          float contentWidth,
                          const components::MarkdownStyle& style,
                          bool hovered,
                          const eui::Color& hoverTint) {
    const float textWidth =
        std::max(0.0f, contentWidth - style.codePadding * 2.0f);
    const float textHeight = components::detail::estimateMarkdownTextHeight(
        hl.displayText, textWidth, style.codeSize, style.codeSize + 6.0f);
    const float blockHeight = textHeight + style.codePadding * 2.0f;
    ui.stack(partId)
        .width(contentWidth)
        .height(blockHeight)
        .content([&] {
            ui.rect(partId + ".bg")
                .size(contentWidth, blockHeight)
                .color(hovered
                           ? mdHoverMix(style.codeBackground, hoverTint, 0.5f)
                           : style.codeBackground)
                .radius(style.radius)
                .build();
            ui.text(partId + ".text")
                .x(style.codePadding)
                .y(style.codePadding)
                .width(textWidth)
                .height(textHeight)
                .text(hl.displayText)
                .fontFamily(style.codeFontFamily)
                .fontSize(style.codeSize)
                .lineHeight(style.codeSize + 6.0f)
                .wrap()
                .color(style.codeText)
                .runs(hl.runs)
                .build();
        })
        .build();
}

// need559：mermaid 块自绘薄委托——几何/命令重放细节全部在 md_mermaid_render.cpp，
// 成员层只做注入（MdBlockFlowDeps.drawMermaidBlock）。
void MarkdownModule::drawMermaidBlock(eui::Ui& ui,
                          const std::string& partId,
                          const MdMermaidEntry& entry,
                          float contentWidth,
                          const components::MarkdownStyle& style,
                          bool hovered,
                          const eui::Color& hoverTint) {
    mdMermaidDrawBlock(ui, partId, entry, contentWidth, style, hovered, hoverTint);
}

std::string MarkdownModule::liveBlockText(const MdBlock& b) const {
    return blockModel_.text().substr(b.start, b.end - b.start);
}

float MarkdownModule::liveFitHeight(const MdBlock& b, const std::string& blockText,
                    float contentWidth) {
    const float fontSize = mdEditorFontSize();
    const float textWidth =
        std::max(0.0f, contentWidth - kLiveInputInset * 2.0f);
    if (liveHeight_.stableId == b.stableId && liveHeight_.hash == b.hash &&
        liveHeight_.width == textWidth && liveHeight_.fontSize == fontSize) {
        return liveHeight_.height;
    }
    const MdLiveLineCountFn lineCount =
        [fontSize](const std::string& text, float width) {
            using InputModel = components::input_detail::InputModel;
            return static_cast<int>(
                InputModel::measureLines(text, kLiveInputFontFamily, fontSize,
                                         width).size());
        };
    liveHeight_ = LiveHeightMemo{b.stableId, b.hash, textWidth, fontSize,
                                 mdLiveInputHeight(blockText, textWidth,
                                                   fontSize, kLiveInputInset,
                                                   lineCount)};
    return liveHeight_.height;
}

float MarkdownModule::applyLiveGeometryOverride(float contentWidth,
                                                float capViewportH) {
    liveActiveWrapH_ = 0.0f;
    const std::vector<MdBlock>& bs = blockModel_.blocks();
    if (liveActiveBlock_ >= bs.size()) {
        syncMap_.clearBlockOverride();   // 无活动块：清残留覆盖（几何回估计）
        return 0.0f;
    }
    const MdBlock& b = bs[liveActiveBlock_];
    const float fit = liveFitHeight(b, liveBlockText(b), contentWidth);
    const float h = mdLiveCappedInputHeight(fit, capViewportH);
    liveInputCapped_ = h < fit;
    if (liveInputCapped_) {
        LOG_DEBUG("[live] input cap fit=" + std::to_string(fit) + " h=" +
                  std::to_string(h) + " viewport=" +
                  std::to_string(capViewportH) +
                  " stableId=" + std::to_string(b.stableId));
    }
    liveActiveWrapH_ = h;
    // 池369：几何表覆盖 = 贴合（含封顶）高——绝对定位裁剪流下活动块与其后
    // 块的间距与流式布局逐项一致（估计高 ≠ 贴合高时不重叠/不留缝）。
    syncMap_.overrideBlockHeight(liveActiveBlock_, h);
    return h;
}

void MarkdownModule::syncDocumentFromLiveInput(const std::string& blockText) {
    const std::vector<MdBlock>& blocks = blockModel_.blocks();
    if (liveActiveBlock_ >= blocks.size()) return;   // 防御：无块不写
    const size_t start = blocks[liveActiveBlock_].start;
    const size_t end = blocks[liveActiveBlock_].end;
    const std::string& doc = blockModel_.text();
    if (start > end || end > doc.size()) return;
    // 拼装须在 onEditorTextChanged 之前完成：它进 setEditorText →
    // blockModel_.update，blocks/doc 引用随即失效。
    std::string next;
    next.reserve(doc.size() + blockText.size());
    next.append(doc, 0, start);
    next.append(blockText);
    next.append(doc, end, std::string::npos);
    // 撤销快照须在写文档之前推（= 本次编辑前的那一版）
    pushLiveUndoSnapshot();
    onEditorTextChanged(next);
}

void MarkdownModule::drawLiveInputBlock(eui::Ui& ui,
                        const MdBlock& b,
                        const std::string& blockText,
                        const std::string& wrapId,
                        float contentWidth,
                        float fitHeight,
                        const components::MarkdownStyle& style,
                        const LiveBlockCtx& live) {
    using InputState = components::input_detail::InputModel::InputState;
    InputState& st = ui.state<InputState>(kLiveInputId);
    // 换文本帧：input 走「外部改值」把光标搬到新文本末尾，须在 build 之后
    // 反向写正确落点（早写会被 build 内重载覆盖）。
    const bool swapped = (st.text != blockText);
    components::input(ui, kLiveInputId)
        .position(0.0f, 0.0f)
        .size(contentWidth, fitHeight)
        .value(blockText)
        .placeholder("")  // 活动块恒有源码（空文档无块 = 不建 input）
        .multiline(true)
        .fontSize(mdEditorFontSize())
        .inset(kLiveInputInset)
        .theme(*live.theme)
        .onChange([this](const std::string& v) { syncDocumentFromLiveInput(v); })
        // 块内编辑键 + 块边界键，passthrough 先于内置（返回 true 即拦截）。
        .onKeyEvent([this, &ui](const eui::KeyEvent& event) {
            return handleLiveKey(ui, event);
        })
        // 失焦提交（语义见 commitLiveInputOnBlur）：焦点离开活动 input 时收口。
        .onFocus([this, &ui](bool focused) {
            if (!focused) commitLiveInputOnBlur(ui);
        })
        // 实时态行级高亮：独立实例 liveHighlighter_ 喂块文本（runs 以块首为原点）；
        // 与编辑态混用（交替喂整篇/块文本）会抖动围栏缓存。
        .lineStyles([this, &ui](const std::string& lineText,
                                int lineStartByte, int lineNo) {
            (void)lineNo;
            using InputState =
                components::input_detail::InputModel::InputState;
            auto& st = ui.state<InputState>(kLiveInputId);
            return liveHighlighter_.runsForLine(
                st.preedit ? st.preedit->text : st.text, lineText,
                lineStartByte);
        })
        .build();
    // 写光标两条来路（都在 build 之后）：swapped（换文本帧）/
    // liveCaretPending_（同块定位帧，文本未变须显式写）。
    if (swapped || liveCaretPending_) {
        st.cursor =
            static_cast<int>(mdLiveBlockLocalOffset(b, liveCursorByte_));
        st.selectionStart = st.cursor;
        st.selectionEnd = st.cursor;
        st.dragAnchor = st.cursor;
        st.hasPreferredCursorX = false;
        st.followCaret = true;     // 落点即目标（贴合高度下框内无滚动）
        st.verticalScroll = 0.0f;  // 切块/定位帧清上一块的滚动残余
        st.horizontalScroll = 0.0f;
    }
    // 失焦提交安全判据：输入框文本 == 当前块源。外部重载/撤销换代帧
    // 不满足，故不会把旧文本灌回新文档。
    if (st.text == blockText) liveSyncedRev_ = editorTextRev_;

    // 活动块边框：主色半透明 1px + 透明填充，不参与命中测试
    ui.rect(wrapId + ".frame")
        .size(contentWidth, fitHeight)
        .radius(style.radius)
        .color(eui::Color{0.0f, 0.0f, 0.0f, 0.0f})
        .border(1.0f, components::theme::withAlpha(
                         live.theme->primary, kLiveActiveFrameAlpha))
        .build();
    // 记录式校验：活动 input 应内容贴合（无内部滚动条）。框架不暴露
    // maxVerticalScroll，用「是否注册滚轮处理器」做 0/1 探针。
    const auto* hit = ui.find(kLiveInputHitId);
    const int over = (hit != nullptr && hit->onScroll) ? 1 : 0;
    if (over > 0) {
        if (liveInputCapped_) {
            LOG_DEBUG("[live] input over=1（封顶块内滚动，预期）stableId=" +
                      std::to_string(b.stableId) +
                      " h=" + std::to_string(fitHeight));
        } else {
            LOG_WARN("[live] input over=1 活动块高度未贴合（应 0）: stableId=" +
                     std::to_string(b.stableId) +
                     " 声明高=" + std::to_string(fitHeight));
        }
    } else {
        LOG_DEBUG("[live] input over=0");
    }
}

void MarkdownModule::setLiveCursor(size_t docByte, const char* reason) {
    const size_t size = editorText_.size();
    liveCursorByte_ = docByte < size ? docByte : size;
    liveCursorValid_ = true;
    const std::vector<MdBlock>& bs = blockModel_.blocks();
    if (!bs.empty()) {
        liveActiveBlock_ = mdLiveActiveBlockIndex(blockModel_, liveCursorByte_);
        liveInputStart_ = bs[liveActiveBlock_].start;
        // 块切换前关掉撤销合并组：否则「切走又切回同一块」会并成一次撤销。
        // 只关组不推条目（多推会多出空撤销中间站并作废 redo 链）。
        if (liveUndoSeeded_ && liveActiveBlock_ != liveUndoBlock_) {
            liveUndo_.markBoundary();
            liveUndoBlock_ = liveActiveBlock_;
        }
    }
    liveCaretPending_ = true;
    liveFocusPending_ = true;
    // 定位即跟随。本帧不评估（input 光标还是上一块局部坐标），下一帧按真实落点判一次。
    liveFollow_ = true;
    LOG_DEBUG(std::string("[live] setLiveCursor(") + reason + ") byte=" +
              std::to_string(liveCursorByte_) + " block=" +
              std::to_string(liveActiveBlock_));
}

void MarkdownModule::handleLiveBlockClick(eui::Ui& ui, size_t blockIndex, float localY) {
    if (mode_ != ViewMode::Live || editorText_.empty()) return;
    using InputState = components::input_detail::InputModel::InputState;
    if (mdLiveCompositionFrozen(
            ui.state<InputState>(kLiveInputId).compositionText)) {
        liveFocusPending_ = true;
        LOG_DEBUG("[live] 组字中拒绝切块: 块#" + std::to_string(blockIndex));
        return;
    }
    const MdPreviewJump jump = mdResolvePreviewJump(
        editorText_, blockModel_.blocks(), syncMap_, blockIndex, localY);
    if (!jump.ok) return;
    setLiveCursor(jump.cursorByte, "点击渲染块");
    LOG_INFO("实时态块点击: 块#" + std::to_string(jump.blockIndex) +
             " stableId=" + std::to_string(jump.stableId) +
             " → 文档字节 " + std::to_string(jump.cursorByte) + "（行 " +
             std::to_string(jump.targetLine + 1) + "）");
}

void MarkdownModule::commitLiveInputOnBlur(eui::Ui& ui) {
    using InputState = components::input_detail::InputModel::InputState;
    InputState& st = ui.state<InputState>(kLiveInputId);
    if (mdLiveCompositionFrozen(st.compositionText)) {
        st.compositionText.clear();
        ++st.compositionRevision;
        LOG_DEBUG("[live] 失焦清组字");
    }
    const std::vector<MdBlock>& bs = blockModel_.blocks();
    if (liveActiveBlock_ >= bs.size()) return;
    if (st.text.empty() || liveSyncedRev_ != editorTextRev_) return;
    if (st.text == liveBlockText(bs[liveActiveBlock_])) return;   // 无未提交内容
    const std::string pending = st.text;   // 取副本：上行会换掉 blockModel_ 内部文本
    LOG_DEBUG("[live] 失焦提交未上行文本 len=" + std::to_string(pending.size()));
    syncDocumentFromLiveInput(pending);
}

bool MarkdownModule::handleLiveKey(eui::Ui& ui, const eui::KeyEvent& event) {
    using InputState = components::input_detail::InputModel::InputState;
    if (mode_ != ViewMode::Live) return false;
    if (!event.isDown()) return false;   // 释放/重复：内置只认按下（同 handleEditorKey）
    InputState& st = ui.state<InputState>(kLiveInputId);
    if (mdLiveCompositionFrozen(st.compositionText)) return false;

    const bool shortcut = event.modifiers.shortcut();
    const bool alt = event.modifiers.alt;
    const bool plain = !shortcut && !event.modifiers.shift && !alt &&
                       !event.modifiers.super;

    // 撤销 / 重做走模块层快照栈，无论有无可用快照一律消费（交回内置会走
    // framework per-instance 栈，存块局部文本，单输入下跨块混叠）。
    if (shortcut && !alt) {
        const bool redoKey = event.key == eui::InputKey::Y ||
                             (event.key == eui::InputKey::Z &&
                              event.modifiers.shift);
        if (redoKey) {
            applyLiveRedo();
            return true;
        }
        if (event.key == eui::InputKey::Z) {
            applyLiveUndo();
            return true;
        }
    }

    // 块内按键：与编辑态同一批纯函数
    EditBuffer buf{st.text, st.cursor, st.selectionStart, st.selectionEnd};
    bool handled = false;
    if (event.key == eui::InputKey::Tab && !shortcut && !alt) {
        if (!applyTabTable(buf, event.modifiers.shift)) {
            applyTab(buf, event.modifiers.shift);
        }
        handled = true;
    } else if (event.key == eui::InputKey::Enter && plain) {
        handled = applyEnterList(buf);   // 列表行续行；其余交回内置插 '\n'
    } else if (shortcut && !event.modifiers.shift && !alt) {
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
    if (handled) {
        commitLiveEditBuffer(ui, buf);
        return true;
    }

    // 块边界键：文档字节偏移 = 输入框文本起点 + 块内光标；
    // 带 Ctrl/Alt/Super 的其它组合一律不碰。
    if (shortcut || alt || event.modifiers.super) return false;
    const std::vector<MdBlock>& blocks = blockModel_.blocks();
    if (blocks.empty()) return false;
    const size_t local = st.cursor > 0 ? static_cast<size_t>(st.cursor) : 0;
    const size_t docByte = liveInputStart_ + local;
    const bool hasSelection = st.selectionStart != st.selectionEnd;

    if (event.key == eui::InputKey::Up || event.key == eui::InputKey::Down) {
        // Shift+↑↓ 与块内选区照旧（跨块选区不做）
        if (event.modifiers.shift || hasSelection) return false;
        const int dir = (event.key == eui::InputKey::Up) ? -1 : 1;
        const size_t target =
            mdLiveVerticalBlockTarget(editorText_, blocks, docByte, dir);
        if (target == kMdLiveNoConsume) return false;   // 首块 ↑ / 末块 ↓：内置
        setLiveCursor(target, dir < 0 ? "跨块上移" : "跨块下移");
        LOG_DEBUG(std::string("[live] 跨块") + (dir < 0 ? "上移" : "下移") +
                  " byte=" + std::to_string(docByte) + " → " +
                  std::to_string(target));
        return true;
    }
    if (event.key == eui::InputKey::Backspace || event.key == eui::InputKey::Delete) {
        if (hasSelection) return false;   // 块内选区删除交回内置
        MdLiveBoundaryEdit edit;
        const int dir = (event.key == eui::InputKey::Backspace) ? -1 : 1;
        if (!mdLiveBoundaryEdit(editorText_, blocks, docByte, dir, edit)) {
            return false;   // 不在块边界 / 首块退格 / 文末删除 / 普通字符删除
        }
        applyLiveBoundaryEdit(edit, dir < 0 ? "块首退格" : "块尾删除");
        return true;
    }
    return false;
}

void MarkdownModule::commitLiveEditBuffer(eui::Ui& ui, EditBuffer& buf) {
    using InputState = components::input_detail::InputModel::InputState;
    InputState& st = ui.state<InputState>(kLiveInputId);
    if (buf.text == st.text) {
        // 纯光标/选区移动：只更新位置，不进 undo / 不 bump 修订号。
        if (buf.cursor == st.cursor && buf.selStart == st.selectionStart &&
            buf.selEnd == st.selectionEnd) {
            return;
        }
        st.cursor = buf.cursor;
        st.selectionStart = buf.selStart;
        st.selectionEnd = buf.selEnd;
        st.dragAnchor = buf.cursor;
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
    st.dragAnchor = buf.cursor;
    st.hasPreferredCursorX = false;
    st.followCaret = true;
    syncDocumentFromLiveInput(st.text);
}

void MarkdownModule::applyLiveBoundaryEdit(const MdLiveBoundaryEdit& edit, const char* reason) {
    if (edit.eraseEnd <= edit.eraseStart || edit.eraseEnd > editorText_.size()) {
        return;
    }
    std::string next = editorText_;
    next.erase(edit.eraseStart, edit.eraseEnd - edit.eraseStart);
    pushLiveUndoSnapshot();   // 快照 = 改之前的那一版
    onEditorTextChanged(next);
    setLiveCursor(edit.cursor, reason);
    LOG_INFO(std::string("实时态边界键(") + reason + "): 删 [" +
             std::to_string(edit.eraseStart) + "," +
             std::to_string(edit.eraseEnd) + ") 光标 " +
             std::to_string(edit.cursor));
}

void MarkdownModule::pushLiveUndoSnapshot() {
    if (!liveUndoSeeded_) return;   // 基线未就位（空文档 / 尚未进实时态）
    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now().time_since_epoch())
                              .count();
    const size_t capBefore = liveUndo_.capacity();
    liveUndo_.push(editorText_, liveCursorByte_,
                   liveActiveBlock_ == liveUndoBlock_, nowMs);
    liveUndoBlock_ = liveActiveBlock_;
    if (liveUndo_.capacity() != capBefore) {
        // 文档 > 2MB 时撤销栈降级；只在档位切换那一次记日志
        LOG_WARN("[live] 撤销栈降级：文档 " + std::to_string(editorText_.size()) +
                 " 字节 > 2MB，容量 " + std::to_string(capBefore) + " → " +
                 std::to_string(liveUndo_.capacity()));
    }
}

void MarkdownModule::applyLiveUndo() {
    std::string text = editorText_;
    size_t cursor = liveCursorByte_;
    if (!liveUndo_.undo(text, cursor)) {
        LOG_DEBUG("[live] Ctrl+Z: 无可撤销快照");
        return;
    }
    LOG_INFO("实时态撤销: " + std::to_string(editorText_.size()) + " → " +
             std::to_string(text.size()) + " 字节, 光标 " + std::to_string(cursor));
    onEditorTextChanged(text);
    setLiveCursor(cursor, "撤销");
}

void MarkdownModule::applyLiveRedo() {
    std::string text = editorText_;
    size_t cursor = liveCursorByte_;
    if (!liveUndo_.redo(text, cursor)) {
        LOG_DEBUG("[live] Ctrl+Y: 无可重做快照");
        return;
    }
    LOG_INFO("实时态重做: " + std::to_string(editorText_.size()) + " → " +
             std::to_string(text.size()) + " 字节, 光标 " + std::to_string(cursor));
    onEditorTextChanged(text);
    setLiveCursor(cursor, "重做");
}

void MarkdownModule::resetLiveUndoBaseline() {
    liveUndo_.reset(editorText_, liveCursorByte_);
    liveUndoBlock_ = mdLiveActiveBlockIndex(blockModel_, liveCursorByte_);
    liveUndoSeeded_ = true;
}

float MarkdownModule::computeSyncOffset(eui::Ui& ui,
                        float pvW,
                        float pvH,
                        const components::MarkdownStyle& style) {
    if (editorText_.empty()) return 0.0f;
    const auto& st = ui.state<components::input_detail::InputModel::InputState>(kEditorInputId);
    const float topLine =
        st.verticalScroll /
        (mdEditorFontSize() * kInputLineHeightFactor);
    const float width = lastPvContentWidth_ > 0.0f ? lastPvContentWidth_ : pvW;
    rebuildSyncMap(width, style);
    const float y = syncMap_.previewYForEditorLine(topLine);
    return std::max(0.0f, y - pvH * 0.2f);
}

void MarkdownModule::rebuildSyncMap(float width, const components::MarkdownStyle& style) {
    if (blockModel_.text() != editorText_) {
        blockModel_.update(editorText_);  // 防御：理论不可达（同预览路径）
    }
    // 池369：实时态的活动块贴合覆盖只属于实时帧——非实时帧进任何 rebuild 路径
    //（含缓存命中的零操作早退）都先复位，防泄漏进双栏/预览几何（那里块高=估计）。
    if (mode_ != ViewMode::Live) {
        syncMap_.clearBlockOverride();
    }
    // bug514：预览几何表只覆盖物化前缀（Live 态仍是全文）。块高与预览布局同源。
    // 块源码直接从整篇 editorText_ 取：前缀块区间本就索引整篇（无额外拷贝，2MB
    // 前缀副本只在显示域路径按需构建），几何结果与按前缀文本测高逐项一致。
    const std::vector<MdBlock>& docBlocks = previewRenderBlocks();
    syncMap_.rebuild(
        editorText_, docBlocks, editorTextRev_, width,
        style.blockGap,
        [this, width, &style](const MdBlock& b) {
            // mermaid 块高 = 图高（与渲染重放同用 mdMermaidBlockHeight，同源
            // 零漂移）；这里首次触发 parse+layout 入缓存，渲染核只读命中。
            // 非 mermaid / 失败块维持上游估计（降级路径高度与原行为一致）。
            if (b.kind == MdBlockKind::CodeFence) {
                const MdMermaidStyle mStyle =
                    mdMermaidStyleFor(style, core::theme::current());
                const MdMermaidEntry* m = mdMermaidCachedEntry(
                    mermaidCache_, b, editorText_, mStyle);
                if (m && m->status == MdMermaidStatus::Ok) {
                    return mdMermaidBlockHeight(*m, width, style);
                }
            }
            return components::MarkdownBuilder::estimateHeight(
                editorText_.substr(b.start, b.end - b.start), width, style);
        });
}

// bug514：预览单次物化上限（治 ≥7MB 笔记整篇物化 → RSS 244MB 平台期）。根因不是
// 堆泄漏，而是整篇 MarkdownDocument 展开体反复 malloc/free 后大块不归还 OS
//（vmmap Malloc Large (empty) 85–98MB）。预算内物化前缀，超出折叠成一条提示；
// 编辑区仍持全文，保存/搜索/全文复制不受影响。按 editorTextRev_ 缓存：同修订
// 跨帧零成本，编辑后才重算（前缀扫描 O(前缀块数)，与文档长度解耦）。
void MarkdownModule::ensurePreviewMaterialized() {
    if (previewMaterializedRev_ == editorTextRev_) return;  // 同修订零成本
    previewMaterializedRev_ = editorTextRev_;
    if (blockModel_.text() != editorText_) {
        blockModel_.update(editorText_);  // 防御：理论不可达（setEditorText 已更新）
    }
    const MdPreviewMaterialization mat = mdPreviewMaterializePrefix(
        editorText_, blockModel_.blocks(), kPreviewMaterializeMaxBytes,
        kPreviewMaterializeMaxBlocks);
    previewTruncated_ = mat.truncated;
    previewMaterializedBytes_ = mat.bytes;
    if (mat.truncated) {
        previewBlocks_ = mat.blocks;  // 前缀块副本（只读渲染用，stableId 沿用）
        LOG_INFO("预览物化上限: 文档 " + std::to_string(editorText_.size()) +
                 " 字节 → 只物化前缀 " +
                 std::to_string(previewMaterializedBytes_) + " 字节 / " +
                 std::to_string(previewBlocks_.size()) + " 块（其余折叠）");
    } else {
        previewBlocks_.clear();
    }
    previewPrefixText_.clear();  // 显示域副本懒构建（见 previewRenderText）
    previewDisplayTextRev_ = ~0ull;
}

const std::vector<MdBlock>& MarkdownModule::previewRenderBlocks() {
    if (mode_ == ViewMode::Live) return blockModel_.blocks();  // 实时态不设上限
    ensurePreviewMaterialized();
    return previewTruncated_ ? previewBlocks_ : blockModel_.blocks();
}

const std::string& MarkdownModule::previewRenderText() const {
    // Live 态 / 未截断 = 整篇引用（零额外拷贝）。截断 = 前缀副本：仅「显示域」
    // 路径（选区矩形 / 命中反查 / 选区取文）需要它把显示码点域钳在前缀内，
    // 避免整篇 displayText 物化；懒构建 + 按修订缓存（一次点击/拖选付一次）。
    // const 语义：显示域查询不该触发物化判定——物化状态由本帧渲染先行写入；
    // 若修订未物化（理论上不可达），退回整篇（安全侧，绝不物化错误前缀）。
    if (mode_ == ViewMode::Live) return editorText_;
    if (previewMaterializedRev_ != editorTextRev_) return editorText_;
    if (!previewTruncated_) return editorText_;
    if (previewDisplayTextRev_ != editorTextRev_) {
        previewPrefixText_.assign(editorText_, 0, previewMaterializedBytes_);
        previewDisplayTextRev_ = editorTextRev_;
    }
    return previewPrefixText_;
}

void MarkdownModule::handlePreviewBlockClick(eui::Ui& ui, size_t blockIndex, float localY) {
    if (mode_ == ViewMode::Preview || editorText_.empty()) return;
    const std::vector<MdBlock>& clickBlocks = previewRenderBlocks();
    const MdPreviewJump jump = mdResolvePreviewJump(
        editorText_, clickBlocks, syncMap_, blockIndex, localY);
    if (!jump.ok) return;
    auto& st =
        ui.state<components::input_detail::InputModel::InputState>(kEditorInputId);
    st.cursor = static_cast<int>(jump.cursorByte);
    st.selectionStart = st.cursor;
    st.selectionEnd = st.cursor;
    st.dragAnchor = st.cursor;
    st.hasPreferredCursorX = false;
    st.followCaret = true;
    ui.requestFocus(kEditorInputHitId);  // 帧末消费（Runtime 机制，同回车聚焦）
    LOG_INFO("预览块点击: 块#" + std::to_string(jump.blockIndex) +
             " stableId=" + std::to_string(jump.stableId) +
             " kind=" +
             mdBlockKindName(clickBlocks[jump.blockIndex].kind) +
             " → 编辑器行 " + std::to_string(jump.targetLine + 1));
}

int MarkdownModule::activeOutlineIndex(eui::Ui& ui) {
    if (outline_.empty()) return -1;
    int line;
    if (mode_ == ViewMode::Preview) {
        return activeOutlineIdx_;
    }
    if (mode_ == ViewMode::Live) {
        line = byteOffsetToLine(editorText_, liveCursorByte_);
    } else {
        const auto& st = ui.state<components::input_detail::InputModel::InputState>(kEditorInputId);
        line = byteOffsetToLine(st.text, static_cast<size_t>(st.cursor));
    }
    int idx = -1;
    for (size_t i = 0; i < outline_.size(); ++i) {
        if (outline_[i].lineNo <= line) idx = static_cast<int>(i);
        else break;
    }
    return idx;
}

void MarkdownModule::jumpToHeading(eui::Ui& ui, size_t outlineIndex,
                   const components::theme::ThemeColorTokens& componentTheme) {
    if (outlineIndex >= outline_.size()) return;
    const MdHeading& h = outline_[outlineIndex];
    activeOutlineIdx_ = static_cast<int>(outlineIndex);
    if (mode_ == ViewMode::Preview) {
        // bug514：预览只物化前缀；标题在前缀之外 → 滚到前缀底（而非把 0..byteOffset
        // 整段 reparse 物化，那正是要避免的整篇物化路径）。
        if (previewRenderBlocks().empty() ||
            (previewTruncated_ && h.byteOffset > previewMaterializedBytes_)) {
            previewOffset_ = syncMap_.totalHeight();
            syncPreviewOnEnter_ = false;
            return;
        }
        const float width = lastPvContentWidth_;
        // 标题在前缀内（上面已挡住越界）：直接量整篇 [0,byteOffset)，与预览物化
        // 同源（前缀块区间索引整篇），不触发显示域前缀副本的懒构建。
        previewOffset_ = components::MarkdownBuilder::estimateHeight(
            editorText_.substr(0, h.byteOffset), width,
            scaledPreviewStyle(componentTheme));
        syncPreviewOnEnter_ = false;
        return;
    }
    // 实时态唯一文档级光标写点 = setLiveCursor（写 kEditorInputId 是死写：
    // 该输入不在帧树，且绕过换块/写块内光标/补发聚焦整条链路）。
    if (mode_ == ViewMode::Live) {
        setLiveCursor(h.byteOffset, "大纲跳转");
        return;
    }
    auto& st = ui.state<components::input_detail::InputModel::InputState>(kEditorInputId);
    st.cursor = static_cast<int>(h.byteOffset);
    st.selectionStart = st.cursor;
    st.selectionEnd = st.cursor;
    st.dragAnchor = st.cursor;
    st.hasPreferredCursorX = false;
    st.followCaret = true;
}

// bug514：预览物化预算实测（声明/理由见 markdown_module_test_seam.h）。只读、
// 无副作用；须在渲染过一帧预览后调用（物化缓存按 editorTextRev_ 懒算）。
// static_cast 前提同 mdSetPollIntervalMsForTest：入口只来自 create_markdown_module()。
void mdPreviewMaterializationForTest(::core::Module* mod, int64_t* bytesOut,
                                     bool* truncatedOut,
                                     int64_t* blockCountOut) {
    if (mod == nullptr) return;
    auto* self = static_cast<MarkdownModule*>(mod);
    self->ensurePreviewMaterialized();  // 保证判定与帧内同源（同修订幂等）
    if (bytesOut != nullptr) {
        *bytesOut = static_cast<int64_t>(self->previewMaterializedBytes_);
    }
    if (truncatedOut != nullptr) *truncatedOut = self->previewTruncated_;
    if (blockCountOut != nullptr) {
        *blockCountOut =
            static_cast<int64_t>(self->previewRenderBlocks().size());
    }
}

} // namespace module::markdown
