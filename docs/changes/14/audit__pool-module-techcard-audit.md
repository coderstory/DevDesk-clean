---
slug: pool-module-techcard-audit
type: audit
need_id: 14
version: 1
title: "池台账模块方案卡双审计摘要（matt+ponytail 全过）"
updated: 2026-12-24 22:24:08 +0800
---
# 池台账可视化模块 · 技术方案卡双审计摘要（硬节点 G1 延伸 + G2）

- 审计对象：pool-module-visual-tech（v2→v4，539 行）↔ PRD（v5→v7，480 行，R-01~R-41）
- matt 第一轮：audit-techcard-matt.md（20 条/5 阻断：工具文件闭包/首开失败归类/预算零余量/clues 单源/软删直达；bootstrap 方案实测 40/40 含中文空格路径 ≈0.17s/次）
- ponytail 第一轮：audit-techcard-ponytail.md（0 Must/5 Should/2 Nice：预算重排最小改法/pool_errors 合并/枚举死行/测试精简 13→11 组/发现回退 last_write_time/防抖 shortcut/缓存上限）
- PRD 回流 7 项（v6）：clues 单源 clue_fetch、软删直达文案、无权限归本地类、读 warning 不展示、预算 280/300/420 总额 3700 不动、删枚举死行、R-41 omp 布局双路发现
- matt 复审：audit-techcard-matt-recheck.md（20/20 清，矩阵 41 行逐字一致，4 条非阻断）
- ponytail 复审：audit-techcard-ponytail-recheck.md（7/7 清，3 条 P2：缓存 LRU 语义/公式纯函数归属/ErrorView 下发路径）
- 微修：PRD v7（详情两调用组合预算/R-41 双路/锚点实测 49-65/67-74/76-83）+ 卡 v4（lastUsedMs/公式归 view_state/ErrorView/非超时限定/矩阵逐字同步 diffs=[]）
- 最终核对：audit-techcard-ponytail-diffcheck.md（4/4 清，0 新发现，判定通过）
- 结论：方案卡定稿 v4，双硬节点全过，待用户口令「确认 #14」落 card-confirm 事件后派 developer 实现。
- 遗留后续确认项（不阻断 v1）：Q-16 其它宿主插件布局、插件 pool_trace 增 is_current、线索反链字段、FA7 图标码点实现前核实。