// 组 11 布局公式 UT-LAYOUT-01..14（纯函数，归 pool_view_state）。
#include "doctest.h"

#include "module_pool/pool_view_state.h"

#include <algorithm>
#include <cmath>

namespace {
bool near(float a, float b) { return std::fabs(a - b) < 1e-3f; }
} // namespace

REGISTER_TEST(ut_layout_01, "UT-LAYOUT-01 round8 最近 8 倍数（中点向上）", {
    using module::pool::round8;
    DOCTEST_CHECK(near(round8(108.0f), 112.0f));
    DOCTEST_CHECK(near(round8(176.0f), 176.0f));
    DOCTEST_CHECK(near(round8(237.6f), 240.0f));
    DOCTEST_CHECK(near(round8(272.8f), 272.0f));
    DOCTEST_CHECK(near(round8(396.8f), 400.0f));
    DOCTEST_CHECK(near(round8(52.0f), 56.0f));
    DOCTEST_CHECK(near(round8(20.0f), 24.0f));
    return true;
})

REGISTER_TEST(ut_layout_02, "UT-LAYOUT-02 侧栏展开 200 窗 1000×640", {
    const auto m = module::pool::computeLayout(1000.0f, 640.0f, 200.0f);
    DOCTEST_CHECK(near(m.pageW, 800.0f));
    DOCTEST_CHECK(near(m.listW, 360.0f));
    DOCTEST_CHECK(near(m.detailW, 439.0f));
    DOCTEST_CHECK(near(m.searchW, 200.0f));
    DOCTEST_CHECK(near(m.iterW, 176.0f));
    DOCTEST_CHECK(near(m.ownerW, 104.0f));
    DOCTEST_CHECK(near(m.dialogW, 504.0f));
    return true;
})

REGISTER_TEST(ut_layout_03, "UT-LAYOUT-03 侧栏展开 200 窗 1280×720", {
    const auto m = module::pool::computeLayout(1280.0f, 720.0f, 200.0f);
    DOCTEST_CHECK(near(m.pageW, 1080.0f));
    DOCTEST_CHECK(near(m.listW, 360.0f));
    DOCTEST_CHECK(near(m.detailW, 719.0f));
    DOCTEST_CHECK(near(m.searchW, 240.0f));
    DOCTEST_CHECK(near(m.iterW, 240.0f));
    DOCTEST_CHECK(near(m.ownerW, 112.0f));
    DOCTEST_CHECK(near(m.dialogW, 640.0f));
    return true;
})

REGISTER_TEST(ut_layout_04, "UT-LAYOUT-04 侧栏展开 200 窗 1440×900", {
    const auto m = module::pool::computeLayout(1440.0f, 900.0f, 200.0f);
    DOCTEST_CHECK(near(m.pageW, 1240.0f));
    DOCTEST_CHECK(near(m.listW, 400.0f));
    DOCTEST_CHECK(near(m.detailW, 839.0f));
    DOCTEST_CHECK(near(m.searchW, 272.0f));
    DOCTEST_CHECK(near(m.iterW, 260.0f));
    DOCTEST_CHECK(near(m.ownerW, 120.0f));
    DOCTEST_CHECK(near(m.dialogW, 720.0f));
    return true;
})

REGISTER_TEST(ut_layout_05, "UT-LAYOUT-05 侧栏展开 200 窗 1920×1080", {
    const auto m = module::pool::computeLayout(1920.0f, 1080.0f, 200.0f);
    DOCTEST_CHECK(near(m.pageW, 1720.0f));
    DOCTEST_CHECK(near(m.listW, 480.0f));
    DOCTEST_CHECK(near(m.detailW, 1239.0f));
    DOCTEST_CHECK(near(m.searchW, 320.0f));
    DOCTEST_CHECK(near(m.iterW, 260.0f));
    DOCTEST_CHECK(near(m.ownerW, 120.0f));
    DOCTEST_CHECK(near(m.dialogW, 760.0f));
    return true;
})

REGISTER_TEST(ut_layout_06, "UT-LAYOUT-06 侧栏展开 200 窗 2560×1440", {
    const auto m = module::pool::computeLayout(2560.0f, 1440.0f, 200.0f);
    DOCTEST_CHECK(near(m.pageW, 2360.0f));
    DOCTEST_CHECK(near(m.listW, 480.0f));
    DOCTEST_CHECK(near(m.detailW, 1879.0f));
    DOCTEST_CHECK(near(m.searchW, 320.0f));
    DOCTEST_CHECK(near(m.iterW, 260.0f));
    DOCTEST_CHECK(near(m.ownerW, 120.0f));
    DOCTEST_CHECK(near(m.dialogW, 760.0f));
    return true;
})

REGISTER_TEST(ut_layout_07, "UT-LAYOUT-07 侧栏收起 72 窗 1000×640", {
    const auto m = module::pool::computeLayout(1000.0f, 640.0f, 72.0f);
    DOCTEST_CHECK(near(m.pageW, 928.0f));
    DOCTEST_CHECK(near(m.listW, 360.0f));
    DOCTEST_CHECK(near(m.detailW, 567.0f));
    return true;
})

REGISTER_TEST(ut_layout_08, "UT-LAYOUT-08 侧栏收起 72 窗 1440×900", {
    const auto m = module::pool::computeLayout(1440.0f, 900.0f, 72.0f);
    DOCTEST_CHECK(near(m.pageW, 1368.0f));
    DOCTEST_CHECK(near(m.listW, 440.0f));
    DOCTEST_CHECK(near(m.detailW, 927.0f));
    return true;
})

REGISTER_TEST(ut_layout_09, "UT-LAYOUT-09 dialogW 下界（窗 800 → 480）", {
    const auto m = module::pool::computeLayout(800.0f, 640.0f, 200.0f);
    DOCTEST_CHECK(near(m.dialogW, 480.0f));
    return true;
})

REGISTER_TEST(ut_layout_10, "UT-LAYOUT-10 R0 = 72+24T+24A 三档", {
    using module::pool::r0Height;
    DOCTEST_CHECK(near(r0Height(1, 2), 144.0f));
    DOCTEST_CHECK(near(r0Height(1, 5), 216.0f));
    DOCTEST_CHECK(near(r0Height(2, 5), 240.0f));
    return true;
})

REGISTER_TEST(ut_layout_11, "UT-LAYOUT-11 contentH 五档", {
    const float ys[] = {640.0f, 720.0f, 900.0f, 1080.0f, 1440.0f};
    const float exp[] = {520.0f, 600.0f, 780.0f, 960.0f, 1320.0f};
    for (int i = 0; i < 5; ++i) {
        const auto m = module::pool::computeLayout(1440.0f, ys[i], 200.0f);
        DOCTEST_CHECK(near(m.contentH, exp[i]));
    }
    return true;
})

REGISTER_TEST(ut_layout_12, "UT-LAYOUT-12 列表可视高（条目 −28−36；文档/线索 −28）", {
    const float ys[] = {640.0f, 720.0f, 900.0f, 1080.0f, 1440.0f};
    const float expE[] = {456.0f, 536.0f, 716.0f, 896.0f, 1256.0f};
    const float expD[] = {492.0f, 572.0f, 752.0f, 932.0f, 1292.0f};
    for (int i = 0; i < 5; ++i) {
        const auto m = module::pool::computeLayout(1440.0f, ys[i], 200.0f);
        DOCTEST_CHECK(near(m.entriesViewportH, expE[i]));
        DOCTEST_CHECK(near(m.docsViewportH, expD[i]));
    }
    return true;
})

REGISTER_TEST(ut_layout_13, "UT-LAYOUT-13 筛选栏整行加和与整行数", {
    using module::pool::computeLayout;
    using module::pool::filterRowWidth;
    const auto m1 = computeLayout(1000.0f, 640.0f, 200.0f);
    const float sum1 = filterRowWidth(m1.iterW, m1.ownerW);
    DOCTEST_CHECK(near(sum1, 712.0f));
    DOCTEST_CHECK(sum1 <= m1.pageW);
    const auto m2 = computeLayout(1440.0f, 900.0f, 200.0f);
    const float sum2 = filterRowWidth(m2.iterW, m2.ownerW);
    DOCTEST_CHECK(near(sum2, 812.0f));
    DOCTEST_CHECK(sum2 <= m2.pageW);
    // 最小窗整行：条目 456/64 → 7；文档 492/64 → 7；线索 492/96 → 5
    DOCTEST_CHECK_EQ(static_cast<int>(m1.entriesViewportH / module::pool::kRowHeightEntries), 7);
    DOCTEST_CHECK_EQ(static_cast<int>(m1.docsViewportH / module::pool::kRowHeightDocs), 7);
    DOCTEST_CHECK_EQ(static_cast<int>(m1.docsViewportH / module::pool::kRowHeightClues), 5);
    return true;
})

REGISTER_TEST(ut_layout_14, "UT-LAYOUT-14 最小窗 R1 高", {
    using module::pool::computeLayout;
    using module::pool::r0Height;
    const auto m = computeLayout(1000.0f, 640.0f, 200.0f, 1, 5);
    DOCTEST_CHECK(near(m.contentH - r0Height(2, 5), 280.0f));
    DOCTEST_CHECK(near(m.contentH - r0Height(1, 5), 304.0f));
    return true;
})

REGISTER_TEST(ut_layout_15, "UT-LAYOUT-15 窄窗筛选行收缩末位不溢出", {
    using namespace module::pool;
    auto lastRight = [](const LayoutMetrics& m) {
        const FilterRowWidths& f = m.filter;
        return kFilterPadX + f.pool + kFilterGap + f.status + kFilterGroupGap + f.iteration +
               kFilterGap + f.priority + kFilterGroupGap + f.owner;
    };
    const float narrowPageWs[] = {600.0f, 560.0f, 480.0f};
    for (float pageW : narrowPageWs) {
        const auto m = computeLayout(pageW + kSidebarExpandedW, 640.0f, kSidebarExpandedW);
        DOCTEST_CHECK(near(m.pageW, pageW));
        DOCTEST_CHECK(lastRight(m) <= pageW + 1e-3f);
        DOCTEST_CHECK(m.filter.pool > 0.0f);
        DOCTEST_CHECK(m.filter.owner > 0.0f);
        DOCTEST_CHECK(m.filter.owner < 104.0f);
    }
    const auto normal = computeLayout(1000.0f, 640.0f, 200.0f);
    DOCTEST_CHECK(near(normal.filter.pool, 120.0f));
    DOCTEST_CHECK(near(normal.filter.status, 136.0f));
    DOCTEST_CHECK(near(normal.filter.iteration, 176.0f));
    DOCTEST_CHECK(near(normal.filter.priority, 96.0f));
    DOCTEST_CHECK(near(normal.filter.owner, 104.0f));
    DOCTEST_CHECK(lastRight(normal) <= normal.pageW + 1e-3f);
    DOCTEST_CHECK(near(filterRowWidth(normal.iterW, normal.ownerW), 712.0f));
    const auto wide = computeLayout(1440.0f, 900.0f, 200.0f);
    DOCTEST_CHECK(near(wide.filter.iteration, 260.0f));
    DOCTEST_CHECK(near(wide.filter.owner, 120.0f));
    DOCTEST_CHECK(lastRight(wide) <= wide.pageW + 1e-3f);
    return true;
})

REGISTER_TEST(ut_layout_16, "UT-LAYOUT-16 弹层左缘：未越界锚左缘、越界右对齐控件右缘、钳 8", {
    using module::pool::popupLeft;
    // 未越界：保持控件左缘
    DOCTEST_CHECK(near(popupLeft(322.964f, 72.518f, 120.0f, 500.0f), 322.964f));
    // 越界（x+236=416 > 400-8）：右对齐控件右缘 = 180+80-236 = 24
    DOCTEST_CHECK(near(popupLeft(180.0f, 80.0f, 236.0f, 400.0f), 24.0f));
    // 控件右缘也不足 → 钳到 8
    DOCTEST_CHECK(near(popupLeft(20.0f, 30.0f, 100.0f, 120.0f), 8.0f));
    // 状态弹层按 min(320,pageW-16) 后整块仍在页内
    const float stW = std::min(320.0f, 1000.0f - 16.0f);
    const float stX = popupLeft(700.0f, 136.0f, stW, 1000.0f);
    DOCTEST_CHECK(near(stX + stW, 700.0f + 136.0f));
    DOCTEST_CHECK(stX + stW <= 1000.0f - 8.0f + 1e-3f);
    return true;
})