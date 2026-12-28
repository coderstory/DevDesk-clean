---
slug: pool-ledger-ui-lifecycle
type: tech
need_id: 29
version: 1
title: "need#29 技术实施卡：池台账页UI优化+#28生命周期"
updated: 2026-12-28 09:43:33 +0800
---
# need#29 技术实施卡：池台账页 UI 优化 + #28 生命周期

权威设计源：docs/design/2026-12-27-池台账页UI优化.md（#29）+ docs/design/2026-12-27-状态筛选生命周期重设计.md（#28）。本卡只写实施组织；参数/锚点/视觉规格以设计稿为准，不重复。

## 跨仓契约（唯一来源，两侧遵守）
- 请求参数：lifecycle ∈ {open, closed, deferred, all}（前端不再传 status 内部态）。
- 后端 devflow pool_common.py _list_filters（:309-328）：新增 lifecycle 解析——open=在池/排产/进行中/待编译测试/待验收；deferred=挂起；closed=关闭/拒绝；all=8 态全放行。status 精确匹配保留优先（不破现有调用方，grep 核调用方）。
- 前端 DevDesk module_pool：entryListArgs（pool_view_state.cpp:148-165）传 lifecycle；entryStatusOptions（:109-116）→ 生命周期选项（打开/推迟/关闭 + 置底全部状态）。

## 切片
- C1（devflow 仓 D:/project/zcode-plugins，developer）：_list_filters lifecycle 参数 + 解析 + 单测（四值解析/status 优先/终态排除回归）。独立，契约前置。
- C2（DevDesk 仓，developer）：module_pool 前端生命周期（状态胶囊圆角 999 唯一软底/下拉 52 两行式/回显生命周期名）+ #29 UI 优化（B 行检索框放大镜+视图化占位+清除 vs C 行负责人前缀小字+竖分隔四维区分；筛选行三组组内 8 组间 16；三视图页签 h32 14/500+2px 下划线/开关/列表头/空态/加载态统一；圆角统一 6；自适应最小窗 1000 档 712≤800 单行）。对契约可并行开发，集成待 C1 完成。
- 集成验证：前端调后端 lifecycle，三视图筛选/空态/加载态/最小窗不换行。C1+C2 完成后主会话跑。

## 验证策略
- 开发阶段 --dev 只编译（测试代码同批写全）；N 功能全完毕后一次全量（doctest+probe+守卫链）；修复阶段 --filter 定向。
- C1 单测：lifecycle 四值 + status 优先 + 终态排除。C2：probe（池页筛选/检索/空态）+ 定向 doctest。
- 构建 MSYS2 bash 绝对路径；并发构建 with-build-lock 串行。

## 五维预算（按功能/UI 卡）
- 筛选行渲染/典型操作 ≤50ms；页切换 ≤20ms；稳态 RSS ≤220MB；空转 CPU ≤2%（操作后 2s 回落）；主二进制 ≤60MB；线程 ≤36。
- 胶囊软底/两行下拉渲染禁每帧分配；复用 #14 基线公共件不自创。

## 冲突裁决与默认
- 两稿冲突处以 #29 为准（负责人最小宽 88→104 等，#29 §7）。
- #29 八待确认点按默认采纳（用户 2026-12-28 第 4 问令）。
- #28 三决策已入池：打开含待验收/列表类型中文/等 #29 一起实现。