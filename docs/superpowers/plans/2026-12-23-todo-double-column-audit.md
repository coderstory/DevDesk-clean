# need#12 Todo 双列 + 标题两行硬截断 静态审查（2026-12-23，终版含三轮复审）

审查对象：实现 `d1363309b2`（13 paths）；修复 `155d1671`（4 paths）；抽 helper `ff71313653`（1 path）；回归夹具 `8a047dae5b`（1 path，仅 `test_todo_ui.cpp` +39/−26）。本审查只读、未编译、未运行任何测试；定向绿为 fixer 实跑回报（采信）。

## 复审结论（155d1671 / ff71313653 / 8a047dae5b）
- **P0 已解决**：主库已按 13 paths 提交 `d1363309b2`；`86ad319`/`3fb694a6f9` 为隔离 clone 对象，主库不存。
- **[P1] 修复闭环** `todo_ui_board.cpp:1355-1386`：副本标题 `wrap+maxLines(2)+Clip+maxWidth`、测高/行数钳 1..2/组顶居中；旧用例副本断言同步（`test_todo_ui.cpp:5181-5189`）。
- **[P2] 窄列门槛 修复闭环**：`todo_ui_logic.h:34-35` `kTwoColumnMinContentW = 2*130+kCardGap = 268`；测试 300/299.9 两侧 + `cardWidthFor(300,true)==130`（`:6797-6803`）；注释/probe 同步。
- **[P2] 右键锚点 修复闭环**：`todo_ui_board.cpp:1059-1062` `originX+columnX+x+width*0.5`（单列=列中线同值，双列取卡心）。
- **[P2] 测试 修复闭环**：`:6808-6811` 高→矮→高序列；`:6971-6979` 同 module short→tall 回切。
- **[P2] 命名/注释 修复闭环**：旧用例名/描述改「列头单行省略号 + 真卡/拖拽副本两行硬截断」（`:5123-5126`），死 lambda `checkEllipsis` 已删；`kVirtualCardBuffer` 注补双列 3 行=6 卡。
- **[P2] 测高块重复 修复闭环（ff71313653）**：`measureCardTitleLines(title,fontSize,titleW)`（`todo_ui_board.cpp:992-1009`，namespace 内 inline、定义先于调用）真卡 `:1225`/副本 `:1365` 共用；style 与旧块逐字段一致，无新增 include → 行为等价。
- **[P2] demo 260 门槛 — 用户拍板不改**：260 为设计稿文案口径，实现 268 含 gap（卡宽≥130），差 8px 已入档。
- **回归夹具 修复闭环（8a047dae5b）**：① `todo_ui_column_scroll_geometry` 27 卡（双列 14 行 内容高 1280/可视 856/可滚 424）：初帧 `lastRow=min(floor(856/92)+1+3,14)=13` → 卡 0..25 建、26 不建；vspacer=`columnContentHeight(27,true)`；卡宽/左右 slot x/同行同 y/行 pitch/左卡归行 逐项断言；滚到底（9999 被 clamp 424）换批 → 0/1 不建、24/25/26 在且 25 同 y、26=24+92、26.x=24.x；原列头同 x/多列不重叠断言保留；无恒真、未弱化。② `todo_ui_drag_edge_autoscroll` 60 卡（双列 30 行 高 2752/可滚 1896）：前置断言初始 card27 不建（防不裁剪假绿）；自动滚每帧 10px 至 card0 滚出（off≥368）时 `last=min(2×(floor((off+856)/92)+1+3),60)≥34` → card27 必在；断言比旧 card15 更强。③ 门槛 268/双列契约未动（diff 仅该测试文件）。均已核。
- 静态符号：`std::lround/clamp`、`<cmath>` 已含；`core::TextStyle`/`measureTextSize` 同源；helper 仅本 TU inline；probe 仅文案。已核（未编译）。

## 首轮已核 · 未发现问题（保留）
- **契约**：判据纯函数无状态、每帧重算（`todo_ui_board.cpp:874-875` / `scrollview.h:143-145`）；空列/非正高/窄列单列；标题两行硬截断真/副本一致；EUI `wrap && maxLines>0` 双门控 + cache key maxLines（非 wrap 归一 0），四处 `.maxLines(1)` 零回归。
- **符号一致性**：`Element`/`TextBuilder`/`TextStyle` 字段与 `setMaxLines` 声明/Impl/定义/运行时、`REGISTER_TEST` 唯一名、probe GLOB 自动注册（`tests/CMakeLists.txt:596`）。
- **工程轴**：模块隔离、无新增平台 `#ifdef`、无旧橙/新色值、拖拽/滚动/虚卡边界已核。

## 未验证
- 本轮未编译、未跑单测/probe（用户令）；fixer 回报定向前 `2/2 + need12 5/5 + todo_need12_probe PASS`。完整门禁与首编译留 qa；以合并后 dev 全量输出为准。

Lean: 0 lines possible。

总判定：**可合入**（静态；未跑完整门禁，qa 合后全量前不得宣称交付）。
