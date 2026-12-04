# 文档规范（DevDesk；通用规范由 devflow setup 落盘，项目路径表为既有用户值）
> 通用规范自包含落盘（不指向插件版本化缓存路径）；「目录地图（项目路径）」节为项目既有表，缺「环境文档」行已补。

## 命名规范
- **日期**：文档文件名 `YYYY-MM-DD`；证据目录 `YYYYMMDD`；**长期事实文档例外**（如 `docs/env.md`、`docs/<topic>.md` 不带日期前缀——内容是持续维护的事实，不是某次快照）。
- **slug**：小写 kebab-case 英文；禁止空格、中文文件名、下划线（代码内 `poc_` 前缀不受此限）。
- **文档 slug（流程卡不落 md，入池 MCP 文档台账 docs 表）**：PRD `YYYY-MM-DD-<slug>`（type=prd，带日期可多版本迭代）；tech `<PRD-slug>-tech`；audit `YYYY-MM-DD-<slug>`。`-tests` / `-retro` 后缀已废弃（职能移交 need_events / acceptance 子表，note 即 markdown 文本块）。
- **F-ID**：PRD 内顺序编号 `F-01`…；PRD 内引用 `F-01`；跨 PRD 引用 `<PRD-slug>#F-01`。功能扩展 = 新 PRD 新 slug，关联影响引用旧 `<slug>#F-ID`；同 PRD 内迭代沿用原矩阵续编号。
- **git 分支**（建议）：`feat/<slug>` / `fix/<slug>`。

## 内容骨架
- **PRD**：背景 / 目标 / 非目标 / 功能矩阵（ID·功能点·优先级·状态·关联卡片）/ 用户操作流程 / 完整状态集（空·加载·错误·边界·平台差异）/ UI 契约 / 关联影响 / 验收标准（逐条标 F-ID）。
- **技术方案卡**（schema 主生产者=`skills/ask/references/tech-card.md`，本行为同步副本）：F-ID / 方案与参照 / 涉及文件（含另一平台）/ POC 结论 / 取舍（放弃 · 推迟及理由）/ 风险未验证项。
- **测试清单**（need_events note，无卡）：F-ID / 测试流程 / 验证方法与证据物类型 / 结果与证据。
- **总结会纪要**（need_events note，无卡）：F-ID 终态统计 / AI 沉淀清单 / 项目整顿清单 / 下次开发准备度。
- **调研报告**：结论先行（≤5 条）/ 问题定义 / 方案对比表（维护活跃度·许可·引入价值·功能利用率·集成可行性·链接）/ 推荐 / 遗留 / 来源（标注精读一手·扫描线索）。
- **lessons**：`YYYY-MM-DD [来源任务] <坑/更优做法> — <要点>`。
- **小抄**：表格主体 + 头部「从真实数据生成 + 生成日期」。
- **环境文档**：`docs/env.md`（多环境 `docs/env-<name>.md`），五段标题固定=「1 前置条件 / 2 启动步骤 / 3 就绪判据 / 4 常用操作 / 5 已知坑」；在建环境类操作时按需创建，流程权威在插件（非本模板）。
- **证据目录**：meta.txt（slug/date/cwd/cmd + argv + rc）+ output.log + shot-HHMMSS.png。

## 三池台账（devflow 池 MCP 生成）
- 位置：`docs/pool/`（pool.db + pool-report.html + pool-state.json）；池 MCP 工具写后自动重生成报告与授权投影（pool-state.json=门禁授权面），报告浏览器直开。
- **文档台账**：PRD / tech / audit / policy 文档经 `doc_save` 入 docs 表（不再产 md）；`doc_search` 全文检索、`doc_get(version=)` 回看旧版；报告含「文档台账」段。
- git 建议：DB 与报告是运行时数据，默认 `.gitignore` 加 `docs/pool/`（`pool-state.json` 同 ignore，随时由 pool.db 重建）。存量流程卡 md 一次性迁移入台账后删除（git 历史即留档，不保留 md 副本）。

## 写作规范
- 全中文（技术名词、代码、路径、工具名保留英文）。
- **结论先行**：首屏可独立阅读。
- **引用即链接**：外部带 URL，内部带相对路径或 F-ID，不留模糊指称。
- **时效标注**：调研报告与小抄头部 `> 状态: 活跃｜日期`；失效改「已过时 + 原因」不删除。
- **无历史包袱**：规则/流程文档正文只写规则本体，不带日期、来源、教训过程、实例出处等叙事标注（如「（2026-XX-XX 某令）」「（事故教训）」「commit 实例」）——出处与过程记录归 commit message、台账与复盘纪要，不占正文。
- **密度原则（适配大模型）**：模型已知的方法论不写也不解释；只写三类内容——**项目特有事实**（路径/约束/命令）、**用户原则**（与默认行为不同的偏好）、**接线关系**（谁调谁、卡片去哪）。同一内容一处权威：模板内联于唯一主生产者，其余位置引用不复制。
- 文档不是垃圾桶：与既有规范重复的内容不另开新档。

## 本规范自身的更新规则
- **先改规范，再落盘**：新产物类型 / 新命名需求 → 先修订规范再产出文档。
- consolidate 每次核对规范与实际产物一致性（目录漂移、命名违例、骨架缺项）。
- 修订即替换（git 留痕），不留「历史规则」段落。

## 目录地图（项目路径表；既有用户值，缺行已补）
> 路径变更改本表。

| 类型 | 位置 | 生命周期 |
|---|---|---|
| PRD（含功能矩阵） | `docs/superpowers/specs/` | 长期，随版本演进 |
| 技术方案卡 | `docs/superpowers/plans/<slug>-tech.md` | 长期 |
| 测试清单 | pool 台账 `dev_progress` note（`pool_update(note)`，note 即 markdown 文本块；`-tests` 后缀卡已废弃，历史卡只读归档） | note 活文档；历史卡冻结 |
| 总结纪要 | pool 台账 `dev_progress` note / acceptance 子表（`-retro` 后缀卡同上废弃，历史卡只读归档） | note 活文档；历史卡冻结 |
| 待办与剩余决策 | `docs/superpowers/plans/2026-09-22-backlog.md`、`docs/pool/` 池库 | 活文档（TODO.md 已退役删除 2026-10-31） |
| 调研报告 | `docs/research/YYYY-MM-DD-<slug>.md` | 长期，结论过时须标注 |
| Agent 评测任务集 | `docs/research/agent-eval-tasks.md` | 活文档 |
| 证据物 | `evidence/YYYYMMDD-<slug>/`（git-ignore） | 测试清单卡引用的保留 |
| 能力 / 使用文档 | `docs/EUI-NEO-CAPABILITIES.md`、`USER_GUIDE.md` | 长期 |
| 角色定义 | devflow 插件 `agents/`（方法论，模型跑会话默认；项目约束由 AGENTS.md 承载） | 插件维护 |
| 经验沉淀 | `.zcode/lessons/<role>.md` | 活文档（防膨胀规则见 AGENTS.md §九） |
| 武器（脚本） | `.zcode/armory/`（门禁放 `gates/` 子目录） | 长期 |
| 小抄 | `.zcode/cheatsheets/` | 活文档，注明生成日期 |
| skill（流程类） | devflow 插件供给（`ask` / `dispatch` / `consolidate` / `handoff` / `audit`，台账 `pool-usage`，运维 `devflow-ops`）；自建 skill 才放 `.agents/skills/` | 长期 |
| hooks 配置 | `.zcode/config.json`（ZCode 侧项目门禁）与 `.claude/settings.json`（Claude Code 侧）；白名单与激活 hook 在插件 | 长期，改动须报备用户 |
| 归档 / 产物（只读） | 原 `analysis/`、`pr-bodies/` 等已于 2026-10-29 废弃归档至工作区外备份（见迁移记录），仓库内不再保留，见 AGENTS.md §五 | 冻结 |
| 历史文档（审计报告 / ADR / 旧计划） | `docs/reports/`、`docs/adr/`、`docs/superpowers/plans/` | 冻结；其中的代码路径以 git log 为准，不作现行结构依据 |
| 环境文档 | 本项目无（桌面本地验证，无外部环境） | — |
