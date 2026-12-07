#pragma once

#include "components/layout.h"

#include "components/scroll.h"
#include "core/dsl.h"
#include "eui/signal.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace components {

/** @brief 按内容测量的滚动视图声明构建器；借用 Ui，build 将配置转换为本次界面节点。 */
class ScrollViewBuilder : public ComponentLayout<ScrollViewBuilder> {
public:
    /** @brief 借用 Ui 并保存稳定 id；构建器不拥有 Ui，二者仅在当前组合阶段使用。 */
    ScrollViewBuilder(core::dsl::Ui& ui, std::string id)
        : ui_(ui), id_(std::move(id)) {}

    /** @brief 指定相对父容器的横向逻辑坐标；流式布局仍由父容器定位。 */
    ScrollViewBuilder& x(float value) { x_ = value; hasX_ = true; return *this; }
    /** @brief 指定相对父容器的纵向逻辑坐标；流式布局仍由父容器定位。 */
    ScrollViewBuilder& y(float value) { y_ = value; hasY_ = true; return *this; }
    /** @brief 指定逻辑坐标；Stack 中覆盖自动对齐位置。 */
    ScrollViewBuilder& position(float xValue, float yValue) {
        x_ = xValue;
        y_ = yValue;
        hasX_ = true;
        hasY_ = true;
        return *this;
    }
    ScrollViewBuilder& size(float width, float height) { width_ = width; height_ = height; return *this; }
    ScrollViewBuilder& offset(float value) { offset_ = std::max(0.0f, value); return *this; }
    ScrollViewBuilder& bind(eui::Signal<float>& signal) {
        offset(signal.get());
        onChange([&signal](float value) { signal.set(value); });
        return *this;
    }
    ScrollViewBuilder& gap(float value) { gap_ = std::max(0.0f, value); return *this; }
    ScrollViewBuilder& step(float value) { step_ = std::max(1.0f, value); return *this; }
    ScrollViewBuilder& scrollbarWidth(float value) { scrollbarWidth_ = std::max(0.0f, value); return *this; }
    ScrollViewBuilder& scrollbarGap(float value) { scrollbarGap_ = std::max(0.0f, value); return *this; }
    // UAT6 K 批：覆盖式滚动条——不占内容宽，悬浮绘于内容右侧
    ScrollViewBuilder& scrollbarOverlay(bool v = true) { scrollbarOverlay_ = v; return *this; }
    ScrollViewBuilder& zIndex(int value) { zIndex_ = value; return *this; }
    ScrollViewBuilder& style(const ScrollStyle& value) { scrollStyle_ = value; return *this; }
    ScrollViewBuilder& theme(const theme::ThemeColorTokens& tokens) {
        scrollStyle_ = ScrollStyle(tokens);
        metrics_ = tokens.metrics;
        tokens_ = tokens;
        return *this;
    }
    ScrollViewBuilder& contentKey(std::string value) { contentKey_ = std::move(value); return *this; }
    // bug399：滚动偏移变化时请求重排（opt-in，转发 root 的同名 DSL 方法 dsl.h）。
    // 裁剪/虚拟化型内容（visibleRange 视口裁剪、virtualmasonry 式只建可见块）必须
    // 开启：滚轮只改运行时偏移、不自然触发重排，不开时裁剪范围冻结在末次
    // compose 的滚动值，滚出内容侧内建 overscan 后新暴露区只剩空包装 = 白板。
    // 默认 false —— 既有 46 个 scrollView 调用方（整篇常驻内容）行为不变。
    ScrollViewBuilder& composeOnScrollOffsetChange(bool value = true) {
        composeOnScrollOffsetChange_ = value;
        return *this;
    }
    ScrollViewBuilder& transition(const core::Transition& value) { transition_ = value; return *this; }
    ScrollViewBuilder& transition(float duration, core::Ease ease = core::Ease::OutCubic) {
        transition_ = core::Transition::make(duration, ease);
        return *this;
    }
    ScrollViewBuilder& onChange(std::function<void(float)> callback) {
        onChange_ = std::move(callback);
        return *this;
    }

    // 内容高供给缝：非空时以「调用方几何表」直接给内容总高，跳过整篇 scratch
    // 测量 pass（长文档逐帧全量构建 + layout 成本 O(文档)，bug259-C 的主根因）。
    // 调用方必须与渲染同源（同一测量函数同一宽度），否则滚动区与真实排版高度
    // 不一致（底不到顶/提前到底）。参数 = 本帧 (contentWidth, viewportHeight)；
    // 首次以 scrollview 全宽调用（滚动条占位未定），滚动条出现后以减去占位的
    // contentWidth 再调一次——两次都应走调用方缓存。
    ScrollViewBuilder& contentHeightProvider(
        std::function<float(float contentWidth, float viewportHeight)> fn) {
        contentHeightFn_ = std::move(fn);
        return *this;
    }

    template <typename ComposeFn>
    ScrollViewBuilder& content(ComposeFn&& compose) {
        content_ = std::forward<ComposeFn>(compose);
        return *this;
    }

    void build() {
        MeasureCache* cache = contentKey_.empty() && !contentHeightFn_
            ? nullptr : &ui_.state<MeasureCache>(id_ + ".measure");
        const float initialContentHeight = contentHeightFn_
            ? contentHeightFn_(width_, height_)
            : (contentKey_.empty()
                ? measureContentHeight(width_, height_)
                : cachedContentHeight(*cache, width_, height_));
        const bool scrollable = initialContentHeight > height_;
        const float scrollbarWidth = scrollbarWidth_ >= 0.0f ? scrollbarWidth_ : metrics_.control.scrollbar;
        const float scrollbarGap = scrollbarGap_ >= 0.0f ? scrollbarGap_ : metrics_.spacing.section;
        // UAT6 K 批覆盖式：内容宽取全宽，滚动条悬浮右侧不占位
        const float scrollWidth = scrollable ? scrollbarWidth : 0.0f;
        const float scrollGap = (scrollable && !scrollbarOverlay_) ? scrollbarGap : 0.0f;
        const float contentWidth = scrollbarOverlay_
            ? std::max(0.0f, width_)
            : std::max(0.0f, width_ - scrollWidth - scrollGap);
        const float contentHeight = scrollable
            ? (contentHeightFn_ ? contentHeightFn_(contentWidth, height_)
                : (contentKey_.empty() ? measureContentHeight(contentWidth, height_) : cachedContentHeight(*cache, contentWidth, height_)))
            : initialContentHeight;
        const float maxOffset = std::max(0.0f, contentHeight - height_);
        const float currentOffset = std::clamp(offset_, 0.0f, maxOffset);
        const std::function<void(float)> onChange = onChange_;
        const float scrollStep = step_ > 0.0f ? step_ : metrics_.spacing.overlay;

        auto root = layoutRoot(ui_.stack(id_))
            .size(width_, height_)
            .zIndex(zIndex_)
            .clip()
            .composeOnScrollOffsetChange(composeOnScroll_)
            .scrollState(id_, currentOffset, maxOffset, scrollStep)
            .composeOnScrollOffsetChange(composeOnScrollOffsetChange_)
            .onScrollOffsetChanged(onChange);
        if (hasX_) {
            root.x(x_);
        }
        if (hasY_) {
            root.y(y_);
        }
        root.content([&] {
                ui_.column(id_ + ".content")
                    .width(contentWidth)
                    .height(core::SizeValue::wrapContent())
                    .gap(gap_)
                    .scrollContentFrom(id_)
                    .content([&] {
                        if (content_) {
                            content_(ui_, contentWidth, height_);
                        }
                    })
                    .build();

                if (scrollable) {
                    components::scroll(ui_, id_ + ".scroll")
                        .theme(tokens_)
                        .style(scrollStyle_)
                        .scrollStateId(id_)
                        .x(std::max(0.0f, width_ - scrollWidth))
                        .size(scrollWidth, height_)
                        .viewport(height_)
                        .content(contentHeight)
                        .offset(currentOffset)
                        .step(scrollStep)
                        .zIndex(zIndex_ + 1)
                        .transition(transition_)
                        .build();
                }
            })
            .build();
    }

private:
    struct MeasureCache {
        struct Entry {
            float width = -1.0f;
            float viewportHeight = -1.0f;
            float gap = -1.0f;
            float height = 0.0f;
            std::string contentKey;
        };

        std::vector<Entry> entries;
    };

    float cachedContentHeight(MeasureCache& cache, float contentWidth, float viewportHeight) const {
        for (const MeasureCache::Entry& entry : cache.entries) {
            if (closeEnough(entry.width, contentWidth) &&
                closeEnough(entry.viewportHeight, viewportHeight) &&
                closeEnough(entry.gap, gap_) &&
                entry.contentKey == contentKey_) {
                return entry.height;
            }
        }

        const float height = measureContentHeight(contentWidth, viewportHeight);
        if (cache.entries.size() >= 4) {
            cache.entries.erase(cache.entries.begin());
        }
        cache.entries.push_back({contentWidth, viewportHeight, gap_, height, contentKey_});
        return height;
    }

    static bool closeEnough(float left, float right) {
        return std::fabs(left - right) <= 0.5f;
    }

    float measureContentHeight(float contentWidth, float viewportHeight) const {
        if (!content_) {
            return viewportHeight;
        }

        core::dsl::Ui measureUi;
        measureUi.begin(id_ + ".measure");
        measureUi.column("content")
            .width(contentWidth)
            .height(core::SizeValue::wrapContent())
            .gap(gap_)
            .content([&] {
                content_(measureUi, contentWidth, viewportHeight);
            })
            .build();
        measureUi.end();
        measureUi.layout(contentWidth, 0.0f);
        const core::dsl::Element* content = measureUi.find("content");
        if (content == nullptr) {
            return viewportHeight;
        }
        return std::max(viewportHeight, content->frame.height);
    }

    core::dsl::Ui& ui_;
    std::string id_;
    ScrollStyle scrollStyle_;
    theme::ThemeMetricTokens metrics_;
    theme::ThemeColorTokens tokens_ = theme::dark();
    core::Transition transition_ = core::Transition::make(0.12f, core::Ease::OutCubic);
    std::function<void(float)> onChange_;
    std::function<void(core::dsl::Ui&, float, float)> content_;
    std::string contentKey_;
    float width_ = 320.0f;
    float height_ = 220.0f;
    float offset_ = 0.0f;
    bool composeOnScroll_ = false;
    float gap_ = 0.0f;
    float step_ = 0.0f;
    std::function<float(float contentWidth, float viewportHeight)> contentHeightFn_;
    float scrollbarWidth_ = -1.0f;
    float scrollbarGap_ = -1.0f;
    bool scrollbarOverlay_ = false;  // UAT6 K 批覆盖式悬浮滚动条
    bool composeOnScrollOffsetChange_ = false;  // bug399 裁剪型内容滚动触发重排（opt-in）
    float x_ = 0.0f;
    float y_ = 0.0f;
    bool hasX_ = false;
    bool hasY_ = false;
    int zIndex_ = 0;
};

/** @brief 创建按内容测量的滚动视图构建器；id 在页面作用域内需唯一且跨帧稳定。 */
inline ScrollViewBuilder scrollView(core::dsl::Ui& ui, const std::string& id) {
    return ScrollViewBuilder(ui, id);
}

} // namespace components
