# 池验收与分诊批次（2026-11-29）

老板令：「在池和进行中的都处理一下，待验收的帮我执行验收」。

## 〇、开工时的台账事实（必读）

- 权威台账 = `docs/pool/pool.db`（Mac 本机）。**该库最后写入 2026-11-25 22:12**，而 HEAD 已是 `a21e8330`（2026-11-27，need:554 批次）。
- 全盘核查确认：**本机不存在含 need:554 的池库**（`find` 扫过 `~/.zcode`、`~/.devflow`、`~/dev` 全部 sqlite）。need:554 是 Windows 机台账 id，Mac 台账确实落后两天。
- 因此本次所有结论以 **HEAD 代码实态 + 本机全量实测** 为准，池库只作条目来源。
- devflow 插件本会话未挂载（无 ask/pool MCP skill），池写入走 `pool_mcp.py` 一次性通道（`POOL_DB=<abs>` 注入）。

## 一、验收基线（全批次唯一一次全量）

`bash scripts/build-test-run.sh`（不带 --dev，本机 macOS arm64）：

| 段 | 结果 |
|---|---|
| doctest | **Total 2757 / Passed 2749 / Failed 0 / Skipped 8**（6 分片并行） |
| UI probe | **72/72 通过**（7 个设计内跳过） |
| 守卫链 | **6/6 自检通过**（好树绿 / 坏树红） |
| 总体 | **EXIT=0** |

证据：`evidence/20261129-pool-acceptance/full-run.log`、`probes.log`

定向复跑（每条对应被验收条目）：

| 过滤词 | 结果 | 服务条目 |
|---|---|---|
| sidebar | 30/30 | #368 |
| settings | 147/147 | #332 #333 #371 |
| agent_ui | 92（90 过 / 2 skip） | #340 |
| mcp_page | 29/29 | #343 |
| notepad | 54/54 | #263 #285 #286 #288 |
| notepad_find / _assoc / _protect | 7/7、9/9、5/5 | #263 系列 |
| wallpaper | 112/112 | #274 #275 |
| schedule | 148/148 | #297 |
| todo | 191/191 | #297 #345 |
| E2E 网页终端（Playwright） | **13 步全过**（含原失败步 echo-hi） | #497 #499 |
| probe: mcp_card_343 / need331_assoc_card / notepad / settings_notepad_assoc / window_minmax / module_toggle_sidebar | 全 PASS | #343 #331 #263 #269 #368 |

## 二、已关闭（24 条，机验闭环）

判据三件套：①修复在 HEAD（commit 已核 `merge-base --is-ancestor`）②条目级测试/探针证据 ③无未核销 bug 行。

| id | 池/P | 结论依据 |
|---|---|---|
| 491 | bug/P0 | `prereqSectionHeight` 声明已补（release_detail_internal.h:218，fa5212ef）；全量 0 失败 |
| 497 | bug/P0 | E2E `echo-hi` 步由超时 → 全过；修复 0e40903d（帧端序） |
| 499 | bug/P2 | CSP 双策略/帧祖先修复 7b61ec6a；E2E m3-a11y/m3-link/m3-tabs 全过 |
| 368 | bug/P0 | 方案 C 系统组锚底（430439a2）；4 条专属用例 + module_toggle_sidebar_probe 全绿 |
| 333 | need/P2 | onPageEnter 重置掩码（settings_module.cpp:314-318）；专属用例绿 |
| 340 | need/P3 | 双行行距 +4（agent_ui.cpp:2920 断言 64 高）；agent_ui 0 失败 |
| 342 | need/P3 | 槽位距 8→4（391bcd42）；全量 0 失败 |
| 344 | need/P3 | `kChevronOpticalY=-2×fontScale`（54304dbd）；全量 0 失败 |
| 337 | need/P3 | compact 档（dialog_shell.h:70 + quit_save_bridge.cpp:95）；全量 0 失败 |
| 189 | need/P3 | 带高收单一来源 + 底距 8px（61a8c50b）；全量 0 失败 |
| 269 | need/P1 | `DslWindowConfig.minSize/maxSize`（dsl_app.h:307-315）；window_minmax probe PASS |
| 343 | need/P2 | MCP 卡 `kCardH=96` 全左侧（mcp_page_module.cpp:151）；probe + 29/29 |
| 332 | need/P1 | 七发现全落（54fca381）；settings 147/147 |
| 371 | need/P1 | 快捷键 ⌘/Ctrl 平台化 + `shortcutModifierLabel()` 唯一来源（d2e4da71） |
| 297 | need/P2 | 打磨批 E 收口（ec8cf584/417ee8f0）；schedule 148 + todo 191 全绿 |
| 285 | need/P1 | text_find 引擎 + 语言单一真源；notepad_find 7/7 |
| 286 | need/P1 | 字体族/字号/wrap/JSON/预览；notepad 54/54 |
| 288 | need/P1 | 保护链 5/5 + AssocConfig 多扩展 9/9 |
| 263 | need/P1 | PRD v5 定稿，四批全关，20/20 F-ID |
| 380 | need/P2 | 精简战役 2894adf5，主仓净 −5866 行；全量 0 失败 |
| 357 | need/P1 | 三份审计报告交付 + P0/P1 经 430439a2 修复 |
| 505 | debt/P3 | `--parallel-tests` 落地，本机 6 分片实测 |
| 251 | bug/P1 | 两端图标拆分（656c9497）：macOS 78.8% / Windows 95% 实测 |

## 三、留验（10 条，需老板目检或 Windows 机）

| id | 池/P | 为什么不能机收 | 要怎么看 |
|---|---|---|---|
| 156 | need/P1 | **部分交付**：16 个文件已迁标准壳（9 模块），剩 mcp/notepad 两处裸 `components::dialog`。是否算完需口径裁决 | 定口径：剩余两处算不算欠账 |
| 239 | bug/P1 | 打包链：`package-macos.sh` fixpoint 递归已落，但「未装 Homebrew 的干净机启动」只能发版机终验 | 发版时在干净机验 |
| 271 | bug/P1 | EUI 侧修复 690484a 已在 submodule HEAD，但需**真机点托盘菜单外区域**看是否关闭 | 右键托盘 → 点别处 |
| 274 | bug/P1 | 半透/磨砂双端实机观感（7cca9512 已落），需肉眼比对桌面透出 | 设置切三档看窗口 |
| 275 | bug/P1 | 花见导入需真 macOS 全盘访问授权 + 真壁纸素材 | 壁纸页 → 花见导入 |
| 331 | need/P1 | 文件关联回读需真实 OS 弹窗交互 + LaunchServices 状态 | 双击 .md → 选 DevDesk → 看设置页 |
| 481 | temp/P1 | 29 卡验证批，其中 3 项需 Windows / 真机（IME×2 + 最小化前置） | 需 Windows 机 |
| 243 | bug/P2 | DMG 排版需实际打 DMG 后目检（旧 icns 已删、素材已更） | 发版时看 DMG 窗口 |
| 335 | need/P2 | **受记忆域冻结令约束**（clue#311），修已落（ae96cb3a）但需你解冻才验收 | 你定：解冻即验 |
| 263 真机 UAT | — | 双击 .md 打开、查找替换手感属观感类 | 装机后走一遍 |

## 四、本轮新增（老板会话中追加）

| id | 类型/P | 内容 | 状态 |
|---|---|---|---|
| 511 | need/P1 | 终端进页不自动建会话 + 零会话空态 UI 重设计 | 在池；designer 棒在跑（`docs/design/2026-11-29-terminal-empty-state.*`）；**A 部分改 src/ 需你行首「开工 #511」放行** |
| 512 | bug/P1 | 关终端「正在运行程序」误报——空会话也弹确认（应判 shell 下有无子进程） | 在池；根因已定位 `terminal_quit_guard.h:10` 只判 Running |
| 513 | need/P2 | PS1 去掉 @hostname | 在池；方案 A/B 待你裁决 |

## 五、CI 红修复（本批次顺带）

- 现象：11-27 起连续 8 次 push 全红，macOS + Windows 同红在 `home_anim` 两条用例。
- 根因：`tests/test_modules/test_home_anim.cpp` 用 `setReducedMotionOverride(std::nullopt)`，即「清除 override 落回真实系统查询」——CI runner 开着「减少动态效果」→ `pumpWanted()` 恒 false。
- 修复：改为显式 `false` + 用例尾 `clearReducedMotionOverride()`（platform 全局单例）。1 文件 8 增 4 删。
- 验证：`--filter home_anim` 5/5、`--filter todo_card_jelly` 2/2 全绿。

## 五·补、在池 / 进行中 132 条分诊与关账（老板裁决：只关「已修未关账」类）

分诊棒（code-reviewer 只读）逐条核 132 条：

| 分类 | 条数 | 处理 |
|---|---|---|
| 已修未关账 | 95 | **本轮全部关账**（逐条给 commit / 文件:行号，主会话抽查 8 条复核为真） |
| Actionable（真未做） | 26 | 留池，blocker=`unplanned` |
| NeedRuling（待裁决） | 5 | 留池，blocker=`auth` |
| WinOnly | 2 | 留池，blocker=`条件` |
| Frozen（记忆域冻结） | 2 | 留池，blocker=`条件` |
| Stale（已不成立） | 2 | 按已修未关账关账 |

**在池 132 → 40，进行中 3 → 1**（仅 #490 网页终端待真机项）。

状态机实际路径（实测）：`在池 → 排产 → 进行中 → 待验收 → 关闭` 四步，
**「在池→关闭」非法**，必须逐级走。

### 受阻条目（需老板一句话）

| id | 情况 | 需要什么 |
|---|---|---|
| #508 #509 #510 | 代码已修（25dba481 / 70235715 / 68f586a3），但 **id>cov=506**，全批令不覆盖 | 行首「开工 #508」「开工 #509」「开工 #510」 |
| #511 | 同上（本轮新立） | 行首「开工 #511」 |

### 分诊可信度说明

- 分诊棒自查出**编号陷阱**：`[Win迁移#N]` 与 DB id 是两套编号（例：#404 的 Win#272
  修在 a46442e1，与 DB id 272 无关）。分诊表按「标题内 Win 号 + 正文池#N」双重匹配。
- 主会话抽查 #264/#363/#384/#467/#508/#510/#292/#350 全部为真；#384 的 dedupeKey
  实际在 `module_schedule/todo_due_watcher.cpp:96/110`（分诊写的路径不准，结论正确）。

### Top5 建议优先处理

1. **#386 DB 族大手术**（P1）— 老板 11-22 两次明确令「不做向后兼容」，但 schema.cpp
   四个 migrate* + main.cpp:1311 启动备份 + handleDbCorruption 全在，属「指令已下、零执行」；
   需先与 #387（已交付的小时备份）理清边界。
2. **#403 + #401 内存专项**（P1/P2）— #403 是唯一带量化证据的 P1（三并发 5GB），
   目前只有构建期 `--no-keep-memory`，运行时零代码。
3. **#365 首启引导**（P1）— 三视角审计用户面 P1-02，只有「模块全关」空态兜底。
4. **#428 用户定义智能体 MCP 显示开关**（P1）— Win 迁移批唯一剩下的纯 P1 净需求。
5. 已关账的 93 条不再污染排产判断。

## 六、口径说明

- 池关闭均带 `evidence=` 路径（`evidence/20261129-pool-acceptance/*`）。
- 状态机逐级走；「在池→关闭」非法（实测拒绝），批量脚本固定四步链。
- #370 关闭前先 `bug_resolved` 其子 bug#50（诊断注记，指向的 bug399 已修）。
- 本轮未执行 26 条 Actionable 的开发——老板 2026-11-29 裁决「只关已修未关账类」。
