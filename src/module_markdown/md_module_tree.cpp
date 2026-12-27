// Markdown 模块·文件树块（MarkdownModule 成员函数定义）：目录树列 / 笔记标签条 /
// 边界把手 / 列表刷新 / 打开笔记 / 视图状态持久化 / 新建笔记与新建目录。
// 拆分第一步（抽编译单元）产物：类定义在 markdown_module_internal.h，
// 本文件只承载成员函数体，纯代码搬移，逻辑与签名零变化。

#include <ui_kit/density.h>  // need534：平台布局密度档
#include "markdown_module_internal.h"

#include <algorithm>
#include <cmath>   // std::lround（树宽落盘取整）
#include <iterator>  // std::distance（closeTab 激活右移；check-std-includes）
#include <utility>  // std::move / std::pair（check-std-includes：不靠传递包含）

#include <components/tooltip.h>

namespace module::markdown {

namespace {

// need401 #410：定高行列表的可见窗口（视口 + 上下各 3 行缓冲）。module_* 之间
// 不可互相依赖，故不能直接用 todo 看板的 virtualCardRange（todo_ui_logic.h），
// 此处按同一算法本地实现。
constexpr size_t kTreeVirtualBuffer = 3;

std::pair<size_t, size_t> visibleTreeRowRange(size_t count, float scrollOffset,
                                              float viewportH, float pitch) {
    if (count == 0 || !(pitch > 0.0f)) return {0, 0};
    const float offset = std::max(0.0f, scrollOffset);
    const size_t visibleFirst = static_cast<size_t>(offset / pitch);
    const size_t first =
        visibleFirst > kTreeVirtualBuffer ? visibleFirst - kTreeVirtualBuffer : 0;
    // 可视区末行（含）→ +1；再补下缓冲
    size_t last =
        static_cast<size_t>((offset + std::max(0.0f, viewportH)) / pitch) + 1 +
        kTreeVirtualBuffer;
    last = std::min(last, count);
    return {std::min(first, last), last};
}

} // namespace

void MarkdownModule::drawTreeHandle(eui::Ui& ui,
                    float pad,
                    float bodyH,
                    float sideW,
                    float gap,
                    const core::theme::Tokens& t) {
    // 把手在两端之间 lerp：sideW=展开宽时右贴树右缘（pad+宽-handleW），
    // sideW=0 时左贴编辑列左缘（pad+gap）；动画途中平滑过渡，无跳变。
    // need#22：展开宽可被分隔条拖拽改变，基准取 treePanelExpandedWidth_。
    const float baseW =
        treePanelExpandedWidth_ > 0.0f ? treePanelExpandedWidth_ : kTreePanelWidth;
    const float lerpT = std::clamp(sideW / baseW, 0.0f, 1.0f);
    const float handleX =
        (pad + gap) + (baseW - kTreeHandleW - gap) * lerpT;
    const float handleY = pad + ui_kit::density::headerH() + t.sizes.spacingLarge +
                          bodyH * 0.5f - kTreeHandleH * 0.5f;
    // 箭头方向在中点两侧各持一态，但点击只调 toggleTreePanel → 目标态反向；
    // 不依赖箭头方向判当前态。折半为分界：>半宽显示左箭头（收起语义），
    // <=半宽显示右箭头（展开语义），动画全程方向逐步翻转无突然跳动。
    const bool expanded = sideW > baseW * 0.5f;
    ui.stack("md.tree.handle")
        .position(handleX, handleY)
        .size(kTreeHandleW, kTreeHandleH)
        // zIndex 30（bug162，2026-11-07）：命中序按子树 zIndex 上界排序（EUI
        // dsl.h rebuildOrderedElements 逆序取最高），页内任一 closed dropdown
        // 字段栈自带 zIndex 20（EUI-NEO components/dropdown.h:124）把 md.root
        // 子树上界抬到 20 > 旧值 6 → 整页命中先于把手，把手与树滚动容器重叠的
        // 22px 点击全被滚动容器吃掉（把手中心实测命中 md.tree.scroll）。30 高于
        // 页内 dropdown 档 20 / tooltip 10 / 大纲 10，仍低于 dialog 1000 /
        // contextmenu 1050 / toast 1100（模态层照常盖住把手）。
        .zIndex(30)
        .content([&] {
            // UAT6 MDA：把手底——品牌绿底（wechat.primary #36D399），hover 加深
            const float hoverBrighter = 0.08f;
            ui.rect("md.tree.handle.bg")
                .size(kTreeHandleW, kTreeHandleH)
                .color(t.colors.primary)
                .hoverColor(eui::Color{
                    t.colors.primary.r + hoverBrighter,
                    t.colors.primary.g + hoverBrighter,
                    t.colors.primary.b + hoverBrighter,
                    1.0f})
                .radius(t.sizes.radiusSmall)  // 四角同圆（方案 A 门把手）
                .onClick([this] { toggleTreePanel(); })
                .build();
            // 箭头：展开态 = 左箭头（收起）F053，折叠态 = 右箭头（展开）F054——镜像对称
            ui.text("md.tree.handle.arrow")
                .size(kTreeHandleW, kTreeHandleH)
                .icon(expanded ? 0xF053u : 0xF054u)
                .fontSize(core::theme::scaled(kTreeHandleArrowSize))
                .lineHeight(kTreeHandleH)
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .color(t.colors.onPrimary)
                .build();
        })
        .build();
}

void MarkdownModule::drawTreeSplitter(eui::Ui& ui,
                    float pad,
                    float bodyH,
                    float sideW,
                    float gap,
                    float scale,
                    const core::theme::Tokens& t) {
    // 折叠态 / 展开起步未离 0 前不建元素（无树宽可调；折叠动画中随树宽缩没）。
    if (treePanelCollapsed_ || sideW <= kTreePanelSnapEps) return;
    // 热区贴满树右缘到正文左缘的 gap（用户直觉拖点=树右缘）；淡品牌条提示可拖。
    const float x = pad + sideW;
    const float w = std::max(gap, 4.0f);
    const float y = ui_kit::density::headerH() + 8.0f;  // 页头下缘 = 正文顶（同 tab 带 y）
    const float dragScale = scale > 0.0f ? scale : 1.0f;  // DragEvent 位移是物理 px
    ui.rect("md.tree.splitter")
        .position(x, y)
        .size(w, bodyH)
        // 低于边界把手 30（把手在树列右缘内侧 24px、不占 gap 热区），高于页内控件档（dropdown 20）。
        .zIndex(29)
        // 修前 alpha=0 完全透明 + 居中 10px 离树右缘 3px 死区 → 用户找不到/拖不到。
        .color(eui::Color{t.colors.primary.r, t.colors.primary.g, t.colors.primary.b, 0.10f})
        .hoverColor(eui::Color{t.colors.primary.r, t.colors.primary.g,
                               t.colors.primary.b, 0.30f})
        .cursor(eui::CursorShape::Hand)
        .onPress([this](const eui::PointerEvent&, const eui::Rect&) {
            treeDragStartW_ = treePanelExpandedWidth_;
        })
        .onDrag([this, dragScale](const core::dsl::DragEvent& e) {
            const float dx = static_cast<float>(e.totalX) / dragScale;
            const float w =
                std::clamp(treeDragStartW_ + dx, kTreePanelMinW, kTreePanelMaxW);
            treePanelExpandedWidth_ = w;
            treePanelWidth_ = w;  // 拖拽跟手：直接落位，不走折叠/展开 lerp
        })
        .onRelease([this](const eui::PointerEvent&, const eui::Rect&) {
            saveViewState();
        })
        .build();
}

void MarkdownModule::drawNoteTabBar(eui::Ui& ui,
                    float x,
                    float y,
                    float w,
                    const eui::Screen& screen,
                    const core::theme::Tokens& t,
                    const components::theme::ThemeColorTokens& componentTheme) {
    if (openNotes_.empty()) return;  // 无标签时不创建元素（池130：带高恒 kNoteTabBarH）
    if (!(w > 0.0f)) return;         // 极窄窗：无有效带宽，不建条带元素
    // 常规 tab：tab 边贴边成条带，相邻 1px 分隔线；选中 = 底部 2px 指示条
    // + 600 字重，底板与未选一致（统一浅底，无描边 / 圆角）。
    constexpr float kTabMinW = 96.0f;      // need501 §3.4 tab 宽档
    constexpr float kTabMaxW = 160.0f;
    constexpr float kIndH = 2.0f;          // 底部指示条高（need501 §5）
    constexpr float kIndInset = 8.0f;      // 指示条左右内缩（设计未定宽，取 §3.1 口径）
    constexpr float kIndRadius = 999.0f;   // 胶囊条
    constexpr float kDivW = 1.0f;          // 相邻 tab 分隔线（need501 §5 borderMuted）
    constexpr float kDivInset = 8.0f;
    constexpr float kCloseVisual = 16.0f;  // 关闭钮视觉区（need501 §3.4）
    constexpr float kCloseHot = 24.0f;     // 关闭钮热区 > 视觉区
    // bug601：溢出收纳触发器宽。多 tab 装不下时末尾「»」菜单接管被收纳 tab，
    // 避免 tab 与关闭钮跑出 band（实测关闭钮 x 超窗宽不可点）。
    constexpr float kOverflowW = 32.0f;

    const size_t n = openNotes_.size();
    const float nameFont = core::theme::scaled(13.0f);
    auto displayName = [](const std::string& path) {
        fs::path p(path);
        std::string name = p.filename().replace_extension("").string();
        if (name.empty()) name = path;
        return name;
    };
    // 自然宽：与既有口径一致（min(max(名字宽 + 42, kTabMinW), kTabMaxW)）。
    std::vector<float> natural(n);
    float sumNatural = 0.0f;
    for (size_t i = 0; i < n; ++i) {
        const float nameW = estimateTextWidth(displayName(openNotes_[i]), nameFont);
        natural[i] = std::min(kTabMaxW, std::max(kTabMinW, nameW + 42.0f));
        sumNatural += natural[i];
    }
    // bug601 收纳判据：先等分压缩（下限 kTabMinW）；等分仍低于下限 = 真装不下，
    // 末尾「»」收纳尾部 tab。仅 sumNatural > w 才压缩，常规少量 tab 保持自然宽。
    bool overflow = false;
    size_t visible = n;
    if (sumNatural > w) {
        if (w / static_cast<float>(n) >= kTabMinW) {
            visible = n;
        } else {
            overflow = true;
            const float budget = std::max(0.0f, w - kOverflowW);
            size_t maxVisible = static_cast<size_t>(budget / kTabMinW);
            if (maxVisible < 1) maxVisible = 1;
            if (maxVisible > n) maxVisible = n;
            visible = maxVisible;
        }
    }
    // 可见窗口跟随激活 tab：激活项被收纳时窗口平移，使其激活后必进可见区
    //（bug601 语义：菜单激活被收纳 tab 后关闭钮可达）。
    size_t activeIdx = 0;
    for (size_t i = 0; i < n; ++i) {
        if (openNotes_[i] == currentPath_) {
            activeIdx = i;
            break;
        }
    }
    size_t start = 0;
    if (overflow && activeIdx >= visible) {
        start = activeIdx + 1 - visible;
        if (start > n - visible) start = n - visible;
    }
    auto visibleWidth = [&](size_t i) -> float {
        if (overflow) return std::max(0.0f, w - kOverflowW) / static_cast<float>(visible);
        if (sumNatural <= w) return natural[i];
        return w / static_cast<float>(n);
    };

    ui.row("md.note.tabs")
        .position(x, y)
        .size(w, kNoteTabBarH)
        .gap(0.0f)  // 条带：tab 边贴边
        .content([&] {
            float cursor = 0.0f;  // 可见 tab 依次贴边累加的条带内 x
            // bug605①：截断 tab 的 tooltip 待条带作用域统一挂（坐标空间见下）
            std::vector<std::pair<size_t, float>> tips;
            for (size_t k = 0; k < visible; ++k) {
                const size_t i = start + k;
                const auto& path = openNotes_[i];
                bool active = (path == currentPath_);
                // 从路径取无扩展名的短名作 tab 标签
                const std::string name = displayName(path);
                // 估宽后钳位 + 超长省略号截断（need501 §3.4 label 截断）。
                // F3：估宽与渲染同基准 scaled(13)（曾 12 vs 13 失配，130% 档
                // 截断阈值失效压关闭钮——bug150 同坑）。
                const float tabW = visibleWidth(i);
                const std::string label =
                    truncateNoteLabel(name, tabW - 42.0f, nameFont);
                ui.stack("md.note.tab." + std::to_string(i))
                    .size(tabW, kNoteTabBarH)
                    .content([&] {
                        // 底板不全透明（老板令 2026-12-06）：统一浅底 + hover 槽底，
                        // 选中与未选同底，区分仍只靠指示条 + 字重
                        ui.rect("md.note.tab." + std::to_string(i) + ".bg")
                            .size(tabW, kNoteTabBarH)
                            .color(t.colors.surfaceElevated)
                            .hoverColor(t.colors.hover)
                            .onClick([this, path] {
                                if (path != currentPath_) openNote(path);
                            })
                            .build();
                        // 底部指示条（primaryText 槽胶囊条），贴 tab 底缘
                        if (active) {
                            ui.rect("md.note.tab." + std::to_string(i) + ".ind")
                                .position(kIndInset, kNoteTabBarH - kIndH)
                                .size(tabW - 2 * kIndInset, kIndH)
                                .color(t.colors.primaryText)
                                .radius(kIndRadius)
                                .build();
                        }
                        // 相邻 tab 1px 分隔线（i>0，条带内左缘）。x∈[0,1] 与左右
                        // 内缩 8 的底部指示条不相交，无需为其让位，保持上下对称内缩
                        if (i > 0) {
                            ui.rect("md.note.tab." + std::to_string(i) + ".div")
                                .position(0.0f, kDivInset)
                                .size(kDivW, kNoteTabBarH - 2 * kDivInset)
                                .color(t.colors.borderMuted)
                                .build();
                        }
                        // tab 名称（左 8，右留关闭钮区）
                        ui.text("md.note.tab." + std::to_string(i) + ".name")
                            .position(8.0f, 0.0f)
                            .size(tabW - 32.0f, kNoteTabBarH)
                            .text(label)
                            .fontSize(core::theme::scaled(13.0f))
                            .lineHeight(kNoteTabBarH)
                            .verticalAlign(eui::VerticalAlign::Center)
                            .color(active ? t.colors.accentText
                                          : t.colors.textSecondary)
                            .fontWeight(active ? 600 : 400)
                            .build();
                        // 截断时挂 tooltip（need501 §3.4：省略号 + tooltip）。
                        // bug605①：挂条带作用域（见本闭包尾部），坐标空间同条带
                        if (label != name) {
                            tips.emplace_back(i, cursor + tabW * 0.5f);
                        }
                        // 关闭钮：热区 24×24 > 视觉区 16×16（need501 §3.4），
                        // 点击只关 tab 不切换激活（need501 §3.5 独立 hit）
                        ui.stack("md.note.tab." + std::to_string(i) + ".close")
                            .position(tabW - 28.0f, (kNoteTabBarH - kCloseHot) * 0.5f)
                            .size(kCloseHot, kCloseHot)
                            .content([&] {
                                ui.rect("md.note.tab." + std::to_string(i) + ".close.bg")
                                    .size(24.0f, 24.0f)
                                    .color(eui::Color{0.0f, 0.0f, 0.0f, 0.0f})
                                    .hoverColor(t.colors.hover)
                                    .radius(t.sizes.radiusSmall)
                                    .onClick([this, path] { closeTab(path); })
                                    .build();
                                // bug150：热区 stack 24×24 与 hover rect 严格
                                // 重合；图标视觉盒 16×16 以整数偏移 (4,4) 内缩
                                // 居中（盒/行高不用 scaled()，非 100% 字号档
                                // 行盒溢出 stack → ink 中心漂移 12·(s-1) px，
                                // 130% 档实测偏 3.6px）；字号仍随档缩放，EUI
                                // 按 ink 盒居中，任意档视觉居中。
                                ui.text("md.note.tab." + std::to_string(i) + ".close.icon")
                                    .position(4.0f, 4.0f)
                                    .size(kCloseVisual, kCloseVisual)
                                    .text("\xC3\x97")  // ×
                                    .fontSize(core::theme::scaled(11.0f))
                                    .lineHeight(kCloseVisual)
                                    .horizontalAlign(eui::HorizontalAlign::Center)
                                    .verticalAlign(eui::VerticalAlign::Center)
                                    .color(components::theme::withOpacity(
                                        t.colors.textTertiary, 0.6f))
                                    .build();
                            })
                            .build();
                    })
                    .build();
                cursor += tabW;
            }
            if (overflow) {
                ui.stack("md.note.tabs.overflow")
                    .size(kOverflowW, kNoteTabBarH)
                    .content([&] {
                        ui.rect("md.note.tabs.overflow.bg")
                            .size(kOverflowW, kNoteTabBarH)
                            .color(t.colors.surfaceElevated)
                            .hoverColor(t.colors.hover)
                            .onClick([this, bx = x + cursor, by = y] {
                                tabOverflowX_ = bx;
                                tabOverflowY_ = by + kNoteTabBarH + 4.0f;
                                tabOverflowOpen_ = true;
                            })
                            .build();
                        ui.text("md.note.tabs.overflow.icon")
                            .size(kOverflowW, kNoteTabBarH)
                            .text("\xC2\xBB")  // »
                            .fontSize(core::theme::scaled(13.0f))
                            .lineHeight(kNoteTabBarH)
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            .verticalAlign(eui::VerticalAlign::Center)
                            .color(t.colors.textTertiary)
                            .build();
                    })
                    .build();
            }
            // bug605①：tooltip 必须在条带（md.note.tabs）作用域构建——它是普通
            // in-flow stack，挂进单个 tab 的 stack 后 frame 会再叠一层 tab 自身
            // 偏移（实测两长名 tab 的 tip 都按「band 宽钳到右缘 + tab 局部偏移」
            // 落位，指针尖不落悬停 tab）。挂条带层后 anchor/bounds 同为条带坐标，
            // tooltipX 直接是条带局部 x，指针尖 = anchor 落回该 tab 中心。
            for (const auto& [tabIdx, center] : tips) {
                const std::string tipName = displayName(openNotes_[tabIdx]);
                const std::string nameId =
                    "md.note.tab." + std::to_string(tabIdx) + ".name";
                components::tooltip(ui, nameId + ".tip")
                    .theme(componentTheme)
                    .source(nameId)
                    .value(tipName)
                    .anchor(center, kNoteTabBarH * 0.5f)
                    .bounds(w, kNoteTabBarH)
                    .minWidth(120.0f)
                    // 240 上限：两条长名 tip 同时悬停时，按 anchor 居中会把 tip 左缘
                    // 钳出首 tab 左界（中心落进邻 tab）——收窄即可各自落回本 tab。
                    .maxWidth(std::min(240.0f, std::max(160.0f, w * 0.6f)))
                    .zIndex(40)
                    .build();
            }
        })
        .build();

    // bug601：被收纳 tab 的溢出菜单（EUI-NEO contextmenu，非自研弹层）。
    // 菜单项点击 = openNote(path)（与点 tab 底板同链路）；选中后窗口跟随激活
    // 项平移，该 tab 必进可见区。无溢出时强制关菜单。
    if (overflow) {
        std::vector<components::ContextMenuItem> items;
        for (size_t i = 0; i < n; ++i) {
            if (i < start || i >= start + visible) {
                items.emplace_back(displayName(openNotes_[i]),
                                   [this, path = openNotes_[i]] { openNote(path); });
            }
        }
        components::contextMenu(ui, "md.tabs.overflow.menu")
            .open(tabOverflowOpen_)
            .screen(screen.width, screen.height)
            .position(tabOverflowX_, tabOverflowY_)
            .autoWidth()
            .items(std::move(items))
            .theme(componentTheme)
            .onOpenChange([this](bool v) { tabOverflowOpen_ = v; })
            .build();
    } else {
        tabOverflowOpen_ = false;
    }
}

void MarkdownModule::closeTab(const std::string& path) {
    auto it = std::find(openNotes_.begin(), openNotes_.end(), path);
    if (it == openNotes_.end()) return;
    // need501 §3.5：关闭激活 tab → 激活右移邻 tab（同下标=原右邻；右缘无=末个=原左邻）
    const auto idx = static_cast<std::size_t>(std::distance(openNotes_.begin(), it));
    // 关最后一个标签前先落盘：此前直接 clear + 置 dirty=false，防抖窗口内的键入
    // 与保存失败的内容被无声丢弃（「关个标签，写的东西没了」）。保存失败则保持
    // 标签与 dirty 不动，让用户看到状态栏失败提示再决定。
    const bool isLastTab = (openNotes_.size() == 1);
    if (path == currentPath_ && isLastTab && editorDirty_) {
        saveEditor();
        if (saveFailed_ || editorDirty_) {
            return;  // 落盘没成功：不关标签，避免静默丢稿
        }
    }
    openNotes_.erase(it);
    if (path == currentPath_) {
        if (!openNotes_.empty()) {
            openNote(openNotes_[std::min(idx, openNotes_.size() - 1)]);
        } else {
            currentPath_.clear();
            editorText_.clear();
            editorDirty_ = false;
            lastSavedText_.clear();
            outlineDirty_ = true;
            currentTags_.clear();
            tagInput_.clear();
        }
    }
}

void MarkdownModule::drawTreeColumn(eui::Ui& ui,
                    float bodyH,
                    float sideW,
                    const core::theme::Tokens& t,
                    const components::theme::ThemeColorTokens& componentTheme) {
    // 单 stack 列 = bg rect + 绝对定位内容；bg 与 stack 两侧尺寸必须精确重合，
    // 测试 md_tree_column_layout_semantics 锁定（错位会静默溢出）。
    // D-R3-3 b：完全收起时本列仍以 0 宽占位（保持 md.body 行间隙公式与右缘
    // 对齐不变），但不画 bg/内容——展开入口移交边界把手 drawTreeHandle。
    ui.stack("md.tree").size(sideW, bodyH).content([&] {
        if (sideW <= kTreePanelSnapEps) return;
        // 批M（2026-10-25 用户拍板：树/编辑同底辨识度低）：树区改浅灰面板
        // （hover 令牌 #F3F4F6，暗色 #353231），编辑/预览为白纸卡——灰底托纸卡分层。
        // 右侧 1px 分隔线保留。四角圆角（老板令 2026-12-06）。
        ui.rect("md.tree.bg")
            .size(sideW, bodyH)
            .color(t.colors.hover)
            .radius(t.sizes.radius)
            .build();
        ui.rect("md.tree.divider")
            .position(sideW - 1.0f, 0.0f)
            .size(1.0f, bodyH)
            .color(t.colors.hover)
            .build();
        // 收起中 / 展开动画未到门槛：只画面板壳（bg/divider），内容不画——
        // 窄板上搜索框/按钮的固定几何会破版；内容左锚定，展开末段自然滑入。
        if (treePanelCollapsed_ || sideW < kTreePanelContentMinW) return;
        // 方案 A：面板头只有标题——折叠钮已由边界把手接管（drawTreeHandle），
        // 头行 y 8..40；搜索框行 y 48，标签/列表基准同旧。
        ui.text("md.tree.head.title")
            .position(16.0f, 8.0f)
            .size(sideW - 32.0f, core::theme::scaled(32.0f))
            .text("目录")
            .fontSize(core::theme::scaled(kTreeFontSize))
            .lineHeight(core::theme::scaled(32.0f))
            .fontWeight(600)
            .verticalAlign(eui::VerticalAlign::Center)
            .color(t.colors.textPrimary)
            .build();
        // 搜索框 + 右侧两个图标按钮（+笔记/+文件夹，见下方）。
        const float searchW = sideW - 96.0f;  // 16 左 + 4 gap + 60 btns + 16 右
        components::input(ui, "md.search")
            .position(16.0f, 48.0f)
            .size(searchW, 40.0f)
            .value(searchQuery_)
            // 2026-11-01：固定宽度的输入框里，放大后的提示文字会溢出被裁
            // （130% 档 4 个汉字 ≈ 68px > 可用文本区 64px）。就地收敛文案，
            // 语义靠放大镜图标承载；字号仍随全局档缩放。
            .placeholder("搜索")
            .fontSize(core::theme::scaled(kTreeFontSize))
            .inset(32.0f)
            .theme(componentTheme)
            .onChange([this](const std::string& v) {
                searchQuery_ = v;
                refreshList();
            })
            .build();
        // bug614⑤：搜索框 40 高内的 18px 图标按行盒中线居中（原固定 y=59 在
        // 130% 档行盒变大后偏下）。lineHeight = 40 走 scaled（同 input 行盒）。
        ui.text("md.search.icon")
            .position(28.0f, 48.0f)
            .size(core::theme::scaled(18.0f), core::theme::scaled(40.0f))
            .icon(0xF002)  // fa-magnifying-glass
            .fontSize(core::theme::scaled(kTreeFontSize))
            .lineHeight(core::theme::scaled(40.0f))
            .horizontalAlign(eui::HorizontalAlign::Center)
            .verticalAlign(eui::VerticalAlign::Center)
            .color(t.colors.textTertiary)
            .build();
        // 清空按钮（补充项 §3.2.4）：搜索非空时显示「×」，点击清空。
        if (!searchQuery_.empty()) {
            ui.rect("md.search.clear")
                .position(16.0f + searchW - 28.0f, 48.0f)
                .size(28.0f, 40.0f)
                .color(eui::Color{0.0f, 0.0f, 0.0f, 0.0f})
                .hoverColor(t.colors.hover)
                .onClick([this] { clearSearchQuery(); })
                .build();
            ui.text("md.search.clear.icon")
                .position(16.0f + searchW - 28.0f, 48.0f)
                .size(28.0f, core::theme::scaled(40.0f))
                .text("×")
                .fontSize(core::theme::scaled(14.0f))
                .lineHeight(core::theme::scaled(40.0f))
                .horizontalAlign(eui::HorizontalAlign::Center)
                .verticalAlign(eui::VerticalAlign::Center)
                .color(t.colors.textTertiary)
                .build();
        }
        // +笔记 / +文件夹 图标按钮（从面板底部上移到搜索框右侧，§3.3.3）
        // 池129：两键统一 FA 字形去 emoji/文本割裂——plus 0xF067 + folder-plus
        // 0xF65E 成「新增」动词对仗；字号 14 走 scaled 口径（同树节点图标），
        // 按钮盒 28×40/y=48/btnX 不动。iconSize 须传 scaled 值（builder scale_=1）。
        const float btnX0 = sideW - 76.0f;
        const float btnX1 = sideW - 44.0f;
        components::button(ui, "md.tree.new")
            .position(btnX0, 48.0f)
            .size(28.0f, 40.0f)
            .icon(0xF067)  // fa-plus
            .iconSize(core::theme::scaled(14.0f))
            .theme(componentTheme, false)
            .iconColor(t.colors.textSecondary)
            .radius(t.sizes.radius)
            .onClick([this] { openNewNoteDialog(); })
            .build();
        components::button(ui, "md.tree.newfolder")
            .position(btnX1, 48.0f)
            .size(28.0f, 40.0f)
            .icon(0xF65E)  // fa-folder-plus
            .iconSize(core::theme::scaled(14.0f))
            .theme(componentTheme, false)
            .iconColor(t.colors.textSecondary)
            .radius(t.sizes.radius)
            .onClick([this] {
                newFolderOpen_ = true;
                newFolderName_.clear();
                newFolderError_.clear();
                newFolderParentDir_ = newItemParentDir();
                newFolderParentOpen_ = false;
            })
            .build();

        // D-R3-3 a：搜索框行高 40（y48..88），标签区下移保持 8px 呼吸
        const float tagY = 96.0f;
        float tagAreaH = 0.0f;
        if (!allTags_.empty()) {
            ui.text("md.tags.title")
                .position(16.0f, tagY)
                .size(sideW - 32.0f, core::theme::scaled(14.0f))
                .text("标签")
                .fontSize(core::theme::scaled(10.0f))
                .lineHeight(core::theme::scaled(14.0f))
                .fontWeight(600)
                .color(t.colors.textTertiary)
                .build();
            const float fs = 11.0f;
            const float rowH = 24.0f;
            // UAT2 F批：chip 左/右缘与面板 padding 16 对齐；间距 4→6
            float cx = 16.0f;
            float cy = tagY + 18.0f;
            int row = 0;
            for (size_t i = 0; i < allTags_.size(); ++i) {
                const auto& tc = allTags_[i];
                const std::string label =
                    tc.name + "·" + std::to_string(tc.noteCount);
                const std::string id = "md.tags.filter." + std::to_string(i);
                const float chipW = 16.0f + estimateTextWidth(label, fs);
                if (cx + chipW > sideW - 16.0f) {
                    cx = 16.0f;
                    cy += rowH + 6.0f;
                    if (++row >= 3) break;
                }
                const bool active = tagFilter_ == tc.name;
                ui.stack(id)
                    .position(cx, cy)
                    .size(chipW, rowH)
                    .content([&] {
                        ui.rect(id + ".bg")
                            .size(chipW, rowH)
                            .color(active ? t.colors.primary : t.colors.hover)
                            .hoverColor(t.colors.primarySoftBg)
                            .radius(t.sizes.radiusSmall)
                            .onClick([this, name = tc.name] {
                                toggleTagFilter(name);
                            })
                            .build();
                        ui.text(id + ".name")
                            .position(0.0f, 0.0f)
                            .size(chipW, rowH)
                            .text(label)
                            .fontSize(fs)
                            .lineHeight(rowH)
                            .horizontalAlign(eui::HorizontalAlign::Center)
                            // 文本盒 == 胶囊高，须显式垂直居中（缺它墨迹从行框顶起排）
                            .verticalAlign(eui::VerticalAlign::Center)
                            .color(active ? t.colors.onPrimary
                                          : t.colors.textSecondary)
                            .build();
                    })
                    .build();
                cx += chipW + 6.0f;
            }
            tagAreaH = 18.0f + static_cast<float>(row + 1) * (rowH + 6.0f);
        }

        // 搜索时树展平为命中文件列表；空搜索 = 二级目录树
        // D-R3-3 a：搜索框行下移后基准 68→100（保持与搜索框底 12px 呼吸）
        const float listY = 100.0f + tagAreaH;
        // 新建按钮已上移到搜索框右侧，底部不再预留按钮区——只留 16px 底 padding。
        const float listH = std::max(0.0f, bodyH - listY - 16.0f);

        if (!listError_.empty()) {
            ui.text("md.tree.error")
                .position(16.0f, listY + 8.0f)
                .size(sideW - 32.0f, core::theme::scaled(60.0f))
                .text("列表加载失败：\n" + listError_ +
                      "\n每 5 秒自动重试")
                .fontSize(t.sizes.fontSizeSmall)
                .lineHeight(core::theme::scaled(18.0f))
                .wrap()
                .color(t.colors.errorText)
                .build();
        } else if (notes_.empty()) {
            if (searchQuery_.empty() && tagFilter_.empty()) {
                drawTreeList(ui, listY, listH, sideW, t, componentTheme);
                // 有文件夹时只留树：提示行会压住第一个文件夹行，空文件夹本身就是内容
                if (allFolders_.empty()) {
                    ui.text("md.tree.empty")
                        .position(36.0f, listY + 40.0f)
                        .size(sideW - 48.0f, core::theme::scaled(40.0f))
                        // bug614①：入口语义对齐实际位置——「新建笔记」在页头
                        // 右上角，+ 在搜索框右侧，旧文案「点右上角 +」两处都不对。
                        .text("还没有笔记\n点上方「新建笔记」或搜索框右侧 + 开始")
                        .fontSize(t.sizes.fontSizeSmall)
                        .lineHeight(core::theme::scaled(18.0f))
                        .wrap()
                        .color(t.colors.textTertiary)
                        .build();
                }
            } else {
                // bug614②：无命中给出计数 + 「清除搜索」按钮（旧只有「没有匹配的
                // 笔记」一句，用户不知道筛掉了几篇、也不知道怎么退出筛选）。
                ui.text("md.tree.empty")
                    .position(16.0f, listY + 8.0f)
                    .size(sideW - 32.0f, core::theme::scaled(18.0f))
                    .text("没有匹配的笔记")
                    .fontSize(t.sizes.fontSizeSmall)
                    .lineHeight(core::theme::scaled(18.0f))
                    .wrap()
                    .color(t.colors.textTertiary)
                    .build();
                // bug614②：命中计数 + 「清除搜索」入口
                ui.text("md.tree.searchcount")
                    .position(16.0f, listY + 30.0f)
                    .size(sideW - 32.0f, core::theme::scaled(16.0f))
                    .text(std::to_string(searchHitCount_) + " 篇命中")
                    .fontSize(core::theme::scaled(10.0f))
                    .lineHeight(core::theme::scaled(16.0f))
                    .color(t.colors.textTertiary)
                    .build();
                components::button(ui, "md.tree.clearsearch")
                    .position(16.0f, listY + 52.0f)
                    .size(88.0f, 28.0f)
                    .text("清除搜索")
                    .fontSize(t.sizes.fontSizeSmall)
                    .theme(componentTheme, components::ButtonVariant::Ghost)
                    .textColor(t.colors.textSecondary)
                    .radius(t.sizes.radiusSmall)
                    .onClick([this] { clearSearchQuery(); })
                    .build();
            }
        } else if (!searchQuery_.empty()) {
            drawNoteList(ui, listY, listH, sideW, t, componentTheme);
        } else {
            drawTreeList(ui, listY, listH, sideW, t, componentTheme);
        }
        // bug614②：命中态在列表上方标一行「N 篇命中」（不占列表高度）。
        // 无命中态的计数与「清除搜索」按钮画在空态里（见上）。
        if (!searchQuery_.empty() && !notes_.empty() && listError_.empty()) {
            ui.text("md.tree.searchcount")
                .position(16.0f, listY - 18.0f)
                .size(sideW - 32.0f, core::theme::scaled(14.0f))
                .text(std::to_string(searchHitCount_) + " 篇命中")
                .fontSize(core::theme::scaled(10.0f))
                .lineHeight(core::theme::scaled(14.0f))
                .color(t.colors.textTertiary)
                .build();
        }
        // +笔记/+文件夹 已上移到搜索框右侧（见上方），底部不再有按钮。
    }).build();
}

void MarkdownModule::drawNoteList(eui::Ui& ui,
                  float listY,
                  float listH,
                  float sideW,
                  const core::theme::Tokens& t,
                  const components::theme::ThemeColorTokens& componentTheme) {
    const float rowW = sideW - 16.0f;
    constexpr float kRowGap = 4.0f;
    const float pitch = kTreeRowHeight + kRowGap;
    const size_t count = notes_.size();
    // need401 #410：只建可见窗口内的行（原逐条建满 N 行 = N 次 measure/layout，
    // 1200 笔记稳态 214ms → 目标 ≤50ms）。内容总高改由 contentHeightProvider
    // 精确供给（同款跳过整篇 scratch 测量），因此原「每帧对全量 path 做 hash 拼
    // contentKey」也一并去掉——contentKey 在 provider 存在时只剩测量缓存 id 语义。
    components::scrollView(ui, "md.tree.scroll")
        .position(8.0f, listY)
        .size(sideW - 16.0f, listH)
        .gap(kRowGap)  // UAT2 F批：行间留白 0→4
        .step(40.0f)
        .theme(componentTheme)
        .offset(treeScrollOffset_)
        // 裁剪型内容必须 opt-in：滚轮只改运行时偏移，不开则窗口冻结在末次 compose。
        .composeOnScrollOffsetChange()
        .onChange([this](float v) { treeScrollOffset_ = v; })
        .contentHeightProvider([count, pitch](float, float) {
            return count == 0 ? 0.0f
                              : static_cast<float>(count) * pitch - kRowGap;
        })
        .content([&](eui::Ui& inner, float contentWidth, float viewportHeight) {
            const float w = std::min(contentWidth, rowW);
            const auto range = visibleTreeRowRange(count, treeScrollOffset_,
                                                   viewportHeight, pitch);
            // 占位：唯一参与流式布局的子元素，撑出全量总高（滚动范围不随本帧
            // 构建多少行变化）；行按绝对槽位 overlay 落位（todo 看板同款）。
            if (count > 0) {
                inner.stack("md.tree.vspacer")
                    .size(contentWidth, static_cast<float>(count) * pitch - kRowGap)
                    .build();
            }
            for (size_t i = range.first; i < range.second; ++i) {
                const NoteMeta& n = notes_[i];
                const std::string path = noteDisplayPath(n);
                const std::string id = "md.tree.item." + std::to_string(i);
                inner.stack(id + ".slot")
                    .position(0.0f, static_cast<float>(i) * pitch)
                    .ignoreLayout()
                    .size(w, kTreeRowHeight)
                    .content([&] {
                        drawFileTreeItem(inner, id, w, t, 0xF15C,
                                         noteDisplayName(n),
                                         path == currentPath_, 0.0f,
                                         [this, path] { handleTreeRowClick(path); },
                                         [this, path](const eui::PointerEvent& ev,
                                                      const eui::Rect&) {
                                             openFileContextMenu(path, ev);
                                         }, searchQuery_);
                    })
                    .build();
            }
        })
        .build();
}

// bug548：修订号缓存（见 markdown_module_internal.h 成员注释）。折叠动画每帧 compose
// 都过这里；输入未变时不再重建全量行的 set/map 与字符串。
const std::vector<MdTreeRow>& MarkdownModule::treeRowsForCompose() {
    if (treeRowsCacheListRev_ == treeRowsListRev_ &&
        treeRowsCacheCollapsedRev_ == treeRowsCollapsedRev_) {
        return treeRowsCache_;
    }
    treeRowsCache_ = buildTreeRows(notes_, allFolders_, collapsedDirs_);
    treeRowsCacheListRev_ = treeRowsListRev_;
    treeRowsCacheCollapsedRev_ = treeRowsCollapsedRev_;
    ++treeRowsBuildCount_;  // 测试缝观测点（mdTreeRowsBuildCountForTest）
    return treeRowsCache_;
}

// 测试缝实现（声明与理由见 markdown_module_test_seam.h）。static_cast 前提同
// mdSetPollIntervalMsForTest：入口只来自 create_markdown_module()。
int64_t mdTreeRowsBuildCountForTest(::core::Module* mod) {
    if (mod == nullptr) return 0;
    return static_cast<int64_t>(
        static_cast<MarkdownModule*>(mod)->treeRowsBuildCount_);
}

void MarkdownModule::drawTreeList(eui::Ui& ui,
                  float listY,
                  float listH,
                  float sideW,
                  const core::theme::Tokens& t,
                  const components::theme::ThemeColorTokens& componentTheme) {
    // bug548：行模型走修订号缓存——输入未变时零重建（动画期逐帧 compose 亦然）。
    const std::vector<MdTreeRow>& rows = treeRowsForCompose();
    const float rowW = sideW - 16.0f;
    constexpr float kRowGap = 4.0f;
    const float pitch = kTreeRowHeight + kRowGap;
    const size_t count = rows.size();
    // need401 #410：树列表与搜索列表同款虚拟化（只建可见窗口行 + 精确内容高
    // provider；原逐行建满 + 每帧全量行 hash 是 1200 笔记 214ms 的构成项）。
    components::scrollView(ui, "md.tree.scroll")
        .position(8.0f, listY)
        .size(sideW - 16.0f, listH)
        .gap(kRowGap)  // UAT2 F批：行间留白 0→4
        .step(40.0f)
        .theme(componentTheme)
        .offset(treeScrollOffset_)
        .composeOnScrollOffsetChange()  // 裁剪型内容必须 opt-in（滚轮 → 重排窗口）
        .onChange([this](float v) { treeScrollOffset_ = v; })
        .contentHeightProvider([count, pitch](float, float) {
            return count == 0 ? 0.0f
                              : static_cast<float>(count) * pitch - kRowGap;
        })
        .content([&](eui::Ui& inner, float contentWidth, float viewportHeight) {
            const float w = std::min(contentWidth, rowW);
            const auto range = visibleTreeRowRange(count, treeScrollOffset_,
                                                   viewportHeight, pitch);
            // 占位撑全量总高；行按绝对槽位 overlay（下方原行体缩进保持不动）
            if (count > 0) {
                inner.stack("md.tree.vspacer")
                    .size(contentWidth, static_cast<float>(count) * pitch - kRowGap)
                    .build();
            }
            for (size_t i = range.first; i < range.second; ++i) {
                const MdTreeRow& r = rows[i];
                const std::string id = "md.tree.node." + std::to_string(i);
                inner.stack(id + ".slot")
                    .position(0.0f, static_cast<float>(i) * pitch)
                    .ignoreLayout()
                    .size(w, kTreeRowHeight)
                    .content([&] {
                if (r.isFolder) {
                    // 目录行：行体点击 = 选中目录，箭头命中区 = 收起/展开
                    //（命中取最上层兄弟，故命中区须叠在行体之上）。缩进每级 16px。
                    // H29：文件夹行不画选中视觉（无底色、无左侧绿竖线）——selectedDir_
                    // 仍是「新建笔记落点」状态锚与跨会话持久化状态，去的是视觉不是状态。
                    const float indent = static_cast<float>(r.depth) * 16.0f;
                    const bool expanded = collapsedDirs_.count(r.relPath) == 0;
                    inner.stack(id)
                        .size(w, kTreeRowHeight)
                        .content([&] {
                            inner.rect(id + ".row")
                                .size(w, kTreeRowHeight)
                                .color(eui::Color{0.0f, 0.0f, 0.0f, 0.0f})
                                .hoverColor(ui_kit::cardSurface(t))
                                .radius(t.sizes.radiusSmall)
                                .onClick([this, dir = r.relPath] { selectDir(dir); })
                                .onContextMenu([this, dir = r.relPath](
                                                   const eui::PointerEvent& ev,
                                                   const eui::Rect&) {
                                    openDirContextMenu(dir, ev);
                                })
                                .build();
                            // 展开/收起命中区（叠在行体之上，命中取最上层）。
                            // UAT2 F批：26→46（箭头+文件夹图标整区可点）+ hover
                            // 反馈（原全透明无提示；三态同款 app.sidebar.toggle）。
                            // 宽度止于名称区起点（46+indent）：命中取最上层兄弟，
                            // 再宽会把行体的 selectDir（点名称选中目录）整个吞掉。
                            inner.rect(id + ".toggle")
                                .position(indent, 0.0f)
                                .size(44.0f, kTreeRowHeight)
                                .states(eui::Color{0.0f, 0.0f, 0.0f, 0.0f},
                                        t.colors.hover,
                                        t.colors.primarySoftBg)
                                .radius(t.sizes.radiusSmall)
                                .onClick([this, dir = r.relPath] {
                                    if (collapsedDirs_.count(dir) != 0) {
                                        collapsedDirs_.erase(dir);
                                    } else {
                                        collapsedDirs_.insert(dir);
                                    }
                                    ++treeRowsCollapsedRev_;  // 行模型缓存失效
                                    saveViewState();  // 目录折叠跨会话记忆
                                })
                                // 右键菜单也接在命中区上：44px 区覆盖箭头+图标，
                                // 只在行体上接会漏掉整区右键
                                .onContextMenu([this, dir = r.relPath](
                                                   const eui::PointerEvent& ev,
                                                   const eui::Rect&) {
                                    openDirContextMenu(dir, ev);
                                })
                                .build();
                            // 几何字形（▾/▸）在正文 CJK 字体里没有对应字形，落成一个点，
                            // 必须走 Icon 字体码点；+2 是图标字形比同字号文字视觉小一档的补偿。
                            inner.text(id + ".arrow")
                                .position(0.0f + indent, 0.0f)
                                .size(16.0f, kTreeRowHeight)
                                .icon(expanded ? 0xF078u : 0xF054u)  // chevron-down / right
                                .fontSize(core::theme::scaled(kTreeArrowFontSize + 2.0f))
                                .lineHeight(kTreeRowHeight)
                                .horizontalAlign(eui::HorizontalAlign::Center)
                                .verticalAlign(eui::VerticalAlign::Center)
                                .color(t.colors.textTertiary)
                                .build();
                            inner.text(id + ".ficon")
                                .position(20.0f + indent, 0.0f)
                                .size(16.0f, kTreeRowHeight)
                                .icon(0xF07B)  // fa-folder
                                .fontSize(core::theme::scaled(kTreeFontSize))
                                .lineHeight(kTreeRowHeight)
                                .verticalAlign(eui::VerticalAlign::Center)
                                // H29：文件夹图标不随选中变色（与行底色/竖线同批去视觉）
                                .color(t.colors.textTertiary)
                                .build();
                            inner.text(id + ".name")
                                .position(44.0f + indent, 0.0f)
                                .size(std::max(0.0f, w - 52.0f - indent),
                                      kTreeRowHeight)
                                .text(r.name)
                                .fontSize(core::theme::scaled(kTreeFontSize))
                                .lineHeight(kTreeRowHeight)
                                .verticalAlign(eui::VerticalAlign::Center)
                                // 同文件行：深字（S2.5 primary 字冲突待裁决）
                                .color(t.colors.textPrimary)
                                .fontWeight(600)
                                .build();
                        })
                        .build();
                } else {
                    // 文件行缩进：16px 内边距基准 + (depth-1)*16 层级缩进（S2.5 列表水平内边距）
                    const float indent =
                        0.0f + static_cast<float>(std::max(0, r.depth - 1)) * 16.0f;
                    // 单击 = 打开（既有）；双击 = 切预览态 + 首次一次性提示
                    //（need#560 Q-10a）。双击判定 = 同一路径两次点击间隔 < 500ms
                    //（claude_ui_list 同款口径，跨机一致优先于系统档）。
                    drawFileTreeItem(inner, id, w, t, 0xF15C, r.name,
                                     r.relPath == currentPath_,
                                     indent,
                                     [this, path = r.relPath] { handleTreeRowClick(path); },
                                     [this, path = r.relPath](
                                         const eui::PointerEvent& ev,
                                         const eui::Rect&) {
                                         openFileContextMenu(path, ev);
                                     });
                }
                    })
                    .build();
            }
        })
        .build();
}

void MarkdownModule::openNewNoteDialog() {
    newNoteOpen_ = true;
    newNoteName_.clear();
    newNoteError_.clear();
}

void MarkdownModule::refreshList() {
    ++treeRowsListRev_;  // 行模型缓存失效（含下方所有早退路径）
    if (!service_) {
        notes_.clear();
        allFolders_.clear();
        allTags_.clear();
        searchHitCount_ = -1;  // 非搜索态（无服务 = 无列表）
        return;
    }
    // 磁盘全层目录实时枚举（含空目录），树据此显示空文件夹行
    if (auto fr = service_->listAllFolders(); fr.isOk()) {
        allFolders_ = std::set<std::string>(fr.value().begin(), fr.value().end());
    }
    auto r = searchQuery_.empty() ? service_->listAll()
                                  : service_->search(searchQuery_);
    if (r.isFail()) {
        LOG_ERROR("刷新笔记列表失败: " + r.errorMessage());
        showToast("笔记列表加载失败", r.errorMessage(), true);
        listError_ = r.errorMessage();
        notes_.clear();  // 不拿旧数据伪装成当前态
        searchHitCount_ = -1;
        return;
    }
    listError_.clear();
    notes_ = std::move(r.value());
    // 树只显示含当前筛选标签的笔记
    if (!tagFilter_.empty()) {
        auto fr = service_->notesWithTag(tagFilter_);
        if (fr.isOk()) {
            std::set<std::string> keep;
            for (const auto& n : fr.value()) {
                keep.insert(n.relativePath.generic_string());
            }
            notes_.erase(
                std::remove_if(notes_.begin(), notes_.end(),
                               [&](const NoteMeta& n) {
                                   return keep.count(
                                              n.relativePath.generic_string()) == 0;
                               }),
                notes_.end());
        } else {
            LOG_WARN("标签筛选失败: " + fr.errorMessage());
        }
    }
    // bug614②：命中计数 = 列表实际条数（标签筛选后），与画出的列表同源。
    // bug622 P1：判据 = 非筛选态（无搜索词且无标签筛选）才置 -1，否则标签筛选
    // 下 0 命中会显示「-1 篇命中」。
    searchHitCount_ = (searchQuery_.empty() && tagFilter_.empty())
                          ? -1
                          : static_cast<int>(notes_.size());
    refreshTags();
}

void MarkdownModule::openNote(const std::string& relPath) {
    saveEditor();
    // saveEditor 失败时 editorDirty_ 保持 true：还有未落盘改动就阻止切换并
    // 提示（保数据优先，改到别处会静默丢弃编辑）。
    if (editorDirty_) {
        showToast("有未保存的改动",
                  "「" + currentPath_ + "」保存失败，切换会丢失这些编辑；"
                  "请先处理保存问题或撤销改动",
                  true);
        return;
    }
    if (!service_) return;

    auto r = service_->read(relPath);
    if (r.isFail()) {
        LOG_ERROR("读取笔记失败 " + relPath + ": " + r.errorMessage());
        showToast("读取失败", "「" + relPath + "」" + r.errorMessage(), true);
        return;
    }
    currentPath_ = relPath;
    setEditorText(r.value());
    lastSavedText_ = editorText_;
    editorDirty_ = false;
    outlineDirty_ = true;
    activeOutlineIdx_ = -1;
    previewHover_.reset();  // 换笔记 = 块身份换代，旧 hover 作废
    // bug546：换笔记 → 双栏预览恢复跟编辑区（手滚记账值属旧文档坐标）
    splitPreviewFollow_ = true;
    // 换笔记 = 实时态状态群换代（见 enterLiveState）
    enterLiveState("换笔记");
    tagInput_.clear();  // 清掉上一篇残留的半截输入
    if (auto tr = service_->tagsForNote(relPath); tr.isOk()) {
        currentTags_ = std::move(tr.value());
    } else {
        currentTags_.clear();
    }
    syncCurrentMtime();  // 外部修改检测的 mtime 基准
    if (mode_ == ViewMode::Preview) syncPreviewOnEnter_ = true;
    // 新建条目的父目录跟随当前打开笔记的所在目录
    // 选中不级联：文件夹选中标记仅精确匹配，不因打开笔记而上溯选中父目录
    newItemTargetDir_ = parentDirOf(relPath);
    // 方案 A：维护已打开笔记标签页列表；重复打开时保持原位不重复追加
    auto it = std::find(openNotes_.begin(), openNotes_.end(), relPath);
    if (it == openNotes_.end()) {
        openNotes_.push_back(relPath);
    }
    saveViewState();  // 选中笔记跨会话记忆
    LOG_INFO("打开笔记: " + relPath);
}

// 树行点击（need#560 Q-10a）：单击 = 打开；同路径 500ms 内第二次 = 切预览态。
// 首次把某行双击成预览时弹一次性提示（已读位按路径落 md_view_state，跨会话不重弹）。
void MarkdownModule::handleTreeRowClick(const std::string& relPath) {
    const auto now = std::chrono::steady_clock::now();
    const bool isDouble =
        previewLastTapPath_ == relPath &&
        (now - previewLastTapAt_) < std::chrono::milliseconds(500);
    previewLastTapPath_ = relPath;
    previewLastTapAt_ = now;
    if (!isDouble) {
        openNote(relPath);
        return;
    }
    if (currentPath_ != relPath) openNote(relPath);
    if (mode_ != ViewMode::Preview) setMode(ViewMode::Preview);
    if (previewHintShownFor_ == relPath) return;
    previewHintShownFor_ = relPath;
    showToast("双击 = 预览",
              "Enter 或单击进入编辑；再双击其它笔记继续预览", false);
    saveViewState();  // 已读位随视图状态落库（下次启动不再提示这篇）
}

void MarkdownModule::loadViewState() {
    viewStore_ = std::make_unique<MarkdownViewStateStore>(::core::appDatabase());
    const MarkdownViewState st = viewStore_->load();
    for (const auto& p : st.previewHintDone) {
        if (!p.empty()) previewHintShownFor_ = p;  // 单槽：只记最近一篇
    }
    if (st.mode != static_cast<int>(mode_)) {
        // 直接赋值而非 setMode：启动期无需再落一次视图状态
        mode_ = static_cast<ViewMode>(st.mode);
        if (mode_ == ViewMode::Preview) syncPreviewOnEnter_ = true;
        if (mode_ == ViewMode::Live) enterLiveState("启动恢复视图");
    }
    collapsedDirs_.insert(st.collapsedDirs.begin(), st.collapsedDirs.end());
    ++treeRowsCollapsedRev_;  // 折叠集合变动 → 行模型缓存失效
    treePanelCollapsed_ = st.treePanelCollapsed;  // UAT2 F批：面板折叠态恢复
    // need#22：恢复用户拖拽设定的展开宽（sanitized 已钳制；默认 224）。
    treePanelExpandedWidth_ = static_cast<float>(st.treePanelWidth);
    // D-R3-3 c：启动即按折叠态把动画宽直接钉到目标（无起播动画，首帧即收敛）
    treePanelWidth_ = treePanelCollapsed_ ? 0.0f : treePanelExpandedWidth_;
    // 目录已被外部删除时不在此校验，由 newItemParentDir 兜底
    selectedDir_ = st.selectedDir;
    newItemTargetDir_ = selectedDir_;  // 启动时与选中态同步，后续由 openNote / selectDir 分别更新
    if (st.lastPath.empty()) return;
    const bool exists =
        std::any_of(notes_.begin(), notes_.end(),
                    [&](const NoteMeta& n) {
                        return n.relativePath.generic_string() == st.lastPath;
                    });
    if (!exists) {
        LOG_INFO("Markdown: 上次笔记已不存在，跳过恢复: " + st.lastPath);
        return;
    }
    openNote(st.lastPath);
    LOG_INFO("Markdown: 已恢复上次笔记: " + st.lastPath);
}

void MarkdownModule::saveViewState() const {
    if (!viewStore_) return;
    MarkdownViewState st;
    st.lastPath = currentPath_;
    st.mode = static_cast<int>(mode_);
    st.collapsedDirs.assign(collapsedDirs_.begin(), collapsedDirs_.end());
    st.selectedDir = selectedDir_;
    st.treePanelCollapsed = treePanelCollapsed_;
    st.treePanelWidth = static_cast<int>(std::lround(treePanelExpandedWidth_));
    st.previewHintDone = previewHintShownFor_.empty()
                             ? std::vector<std::string>{}
                             : std::vector<std::string>{previewHintShownFor_};
    auto r = viewStore_->save(st);
    if (r.isFail()) {
        LOG_WARN("Markdown: 视图状态落盘失败（不影响编辑）: " + r.errorMessage());
    }
}

void MarkdownModule::commitNewNote(eui::Ui& ui) {
    std::string name = newNoteName_;
    while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) {
        name.erase(name.begin());
    }
    while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) {
        name.pop_back();
    }
    // 空名提交 = 建「无标题笔记」撞名自动编号，不报错；显式命名撞名则直接打开。
    const bool defaultedName = name.empty();
    if (defaultedName) name = "无标题笔记";
    if (!service_) return;

    // 父目录 = 当前选中目录（失效时回根目录兜底）；名字可再带子路径，两者叠加。
    const std::string parent = newItemParentDir();

    // 路径安全校验（service 层有同规则兜底，这里给友好提示）
    std::string relPath = parent.empty() ? name : parent + "/" + name;
    if (!MarkdownService::isSafeNewNotePath(relPath)) {
        // 校验错误内嵌红字
        newNoteError_ =
            "笔记名不合法：不支持绝对路径、盘符（如 C:）或 ..，请用相对路径";
        return;
    }
    if (const std::string policyErr = MarkdownService::noteNamePolicyError(relPath);
        !policyErr.empty()) {
        newNoteError_ = policyErr;  // E1-d：保留名/长度预检（内嵌红字，弹窗保持打开）
        return;
    }

    // 无扩展名时补 .md（与 MarkdownService::create 一致）
    relPath = withMdExtension(relPath);

    // 显式命名已存在 → 直接打开；默认名走「永远新建」编号
    if (!defaultedName && service_->read(relPath).isOk()) {
        newNoteOpen_ = false;
        refreshList();
        openNote(relPath);
        showToast("笔记已存在", "已直接打开 " + relPath, false);
        if (currentPath_ == relPath) ui.requestFocus(kEditorInputHitId);
        return;
    }
    if (defaultedName) {
        // 默认名撞名 → 「无标题笔记 N.md」自动编号；只换文件名、保留父目录
        for (int i = 2; service_->fileMtime(relPath).isOk(); ++i) {
            if (i > 999) {
                newNoteError_ = "新建失败：同名无标题笔记过多，请手动命名";
                return;
            }
            const std::string numbered =
                "无标题笔记 " + std::to_string(i) + ".md";
            relPath = parent.empty() ? numbered : parent + "/" + numbered;
        }
    }

    auto r = service_->create(relPath);
    if (r.isFail()) {
        LOG_ERROR("新建笔记失败 " + relPath + ": " + r.errorMessage());
        newNoteError_ = "新建失败：" + r.errorMessage();
        return;
    }
    newNoteOpen_ = false;
    refreshList();
    openNote(relPath);
    showToast("已创建笔记", relPath, false);
    // 新建后自动 focus 编辑器（requestFocus 帧末消费）；
    // openNote 守卫失败（未保存改动阻塞切换）时不聚焦。
    if (currentPath_ == relPath) ui.requestFocus(kEditorInputHitId);
    LOG_INFO("新建笔记: " + relPath);
    core::event::bus().emit(core::event::kMdCreated);
}

std::string MarkdownModule::parentDirOf(const std::string& relPath) {
    const size_t slash = relPath.rfind('/');
    return slash == std::string::npos ? std::string() : relPath.substr(0, slash);
}

bool MarkdownModule::dirExistsOnDisk(const std::string& dir) const {
    return dir.empty() || allFolders_.count(dir) != 0;
}

std::string MarkdownModule::newItemParentDir() const {
    if (newItemTargetDir_.empty()) return std::string();          // 根目录
    if (dirExistsOnDisk(newItemTargetDir_)) return newItemTargetDir_;
    LOG_WARN("Markdown: 新建目标目录已不存在（外部删除？），回退到根目录: " +
             newItemTargetDir_);
    return std::string();                                         // 兜底
}

void MarkdownModule::selectDir(const std::string& dir) {
    if (selectedDir_ == dir) return;
    selectedDir_ = dir;
    newItemTargetDir_ = dir;
    saveViewState();
}

void MarkdownModule::toggleTreePanel() {
    treePanelCollapsed_ = !treePanelCollapsed_;
    saveViewState();
}

std::string MarkdownModule::withMdExtension(std::string name) {
    if (name.size() >= 3 && name.compare(name.size() - 3, 3, ".md") == 0) {
        return name;
    }
    return name + ".md";
}

std::vector<std::pair<std::string, std::string>> MarkdownModule::folderParentCandidates() const {
    std::vector<std::pair<std::string, std::string>> out;
    out.emplace_back("根目录", std::string());
    for (const auto& d : allFolders_) {
        if (d.empty()) continue;
        out.emplace_back(d, d);
    }
    return out;
}

int MarkdownModule::folderParentIndexFor(
    const std::vector<std::pair<std::string, std::string>>& candidates,
    const std::string& dir) {
    for (size_t i = 0; i < candidates.size(); ++i) {
        if (candidates[i].second == dir) return static_cast<int>(i);
    }
    return 0;
}

void MarkdownModule::commitNewFolder() {
    std::string name = newFolderName_;
    // 去掉首尾空白与多余的尾部 '/'
    while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) {
        name.erase(name.begin());
    }
    while (!name.empty() &&
           (name.back() == ' ' || name.back() == '\t' || name.back() == '/')) {
        name.pop_back();
    }
    if (name.empty()) {
        // 校验错误内嵌红字
        newFolderError_ = "文件夹名不能为空";
        return;
    }
    if (!service_) return;

    // 上级目录 = 存下的路径（非下标）+ 名字；路径不在清单 → 落回根目录并出声
    const auto candidates = folderParentCandidates();
    const std::string parent =
        candidates[static_cast<size_t>(folderParentIndexFor(candidates,
                                                           newFolderParentDir_))]
            .second;
    if (parent != newFolderParentDir_) {
        LOG_WARN("Markdown: 上级目录已不存在（外部删除？），改在根目录创建: " +
                 newFolderParentDir_);
    }
    const std::string relPath = parent.empty() ? name : parent + "/" + name;
    if (const std::string policyErr = MarkdownService::noteNamePolicyError(relPath);
        !policyErr.empty()) {
        newFolderError_ = policyErr;  // E1-d：保留名/长度预检（内嵌红字，弹窗保持打开）
        return;
    }

    auto r = service_->createFolder(relPath);
    if (r.isFail()) {
        LOG_ERROR("新建文件夹失败 " + relPath + ": " + r.errorMessage());
        newFolderError_ = "新建失败：" + r.errorMessage();
        return;
    }
    newFolderOpen_ = false;
    newFolderParentOpen_ = false;
    refreshList();  // listAllFolders 磁盘枚举 → 树里立即出现空文件夹行
    // 新建的目录 = 新的选中目录（接着「+ 笔记」即落在此夹）
    selectDir(relPath);
    showToast("已创建文件夹", relPath, false);
    LOG_INFO("新建文件夹: " + relPath);
}

} // namespace module::markdown
