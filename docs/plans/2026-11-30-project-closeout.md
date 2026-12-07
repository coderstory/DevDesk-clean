# DevDesk 项目收尾总结（2026-11-30）

> 口径：本批次（2026-11-29 ~ 11-30）批量交付结束，项目进入收尾。老板令「池里的东西不迁移；有必要做的做了，不再加新东西」。
> 数据来源：`docs/pool/pool.db`（sqlite3 实时查询，快照时间 2026-11-30 11:04）、`git log`、`/tmp/final-run5.log` / `evidence/20261129-pool-acceptance/`。
> 说明：收尾期间另有一条进程仍在关账，池状态在本文写作窗口内从「待验收 24」漂移到「待验收 9」；下文台账数字以 11:04 快照为准，并注明漂移。

---

## 一、项目现状

| 维度 | 现状 |
|---|---|
| 技术栈 | C++20 / CMake；GUI 框架 = 仓内 vendor 目录 **EUI-NEO**（C++17：DSL + Runtime + 渲染 + 窗口，源码源自 coderstory fork；need#561 起随主仓提交） |
| 版本 | 0.5.0（`VERSION` 单源） |
| 模块数 | 15 个 `src/module_*` 业务模块目录；`kModuleRegistry` 16 行侧边栏条目（含 release 分组父项 + 2 子页） |
| 源码规模 | `src/` 共 158,772 行（.cpp/.h/.mm） |
| 测试规模 | 测试源文件 295 个（`tests/test_modules` 168 / `test_platform` 35 / `test_core` 23 / 其余）；doctest 用例 **2797**（6 片并行）；UI probe **72** 条 |
| 平台支持 | macOS arm64（原生材质三档、Cocoa/ObjC++）× Windows 11（DWM 原生 API、MinGW64 静态链）；共用 `*_posix.cpp` 兜底；业务代码零平台宏 |
| 架构 | 4 层单向依赖：main → module_* → core → platform → EUI-NEO；错误统一 `Result<T>`，禁 C++ 异常 |

---

## 二、本批交付清单

按「功能 / 缺陷 / 债务 / 基础设施」四类；commit 为 `git log` 实查短 hash。

### 2.1 功能（feat / need）

| 池条目 | 交付 | commit |
|---|---|---|
| #511 | 终端进页不自动建会话 + 零会话空态三变体 + ⌘T | `3f31a9e1`（批次卡 `d39e9e40`） |
| #513 | 终端提示符去 `@hostname`（PS1 精简，ZDOTDIR overlay） | `3f31a9e1` |
| #365 | 首启引导：零数据时首页顶部「开始使用」卡 | `1c4eff54` |
| #382 | 通知聚合中心：todo 到期 + 定时提醒汇入统一列表 | `4c7a9350` |
| #388 | 上线模块可配置检查单（最小一档） | `fd7ca5e0` |
| #428 | 用户定义智能体的 MCP 列表显示开关 | `c942e42c` |
| #260 | 记忆修剪管理：列举虚拟化 + 单删/批删/全清强确认 | `96c22a6d` |
| #498 | 壁纸解锁后不恢复播放——补锁屏轮询兜底 | `0d04849d` |

### 2.2 缺陷（fix / bug）

| 池条目 | 交付 | commit |
|---|---|---|
| #512 | 关终端「正在运行程序」误报——改判 shell 下有无子进程 | `3f31a9e1` |
| #514 | 大 markdown（≥7MB）预览 RSS 冲 244MB——物化上限 2MB 钳制 | `79fb3e12` |
| #507 | need506 探针黑帧判据 + 修真根因（局部无渲染面误判） | `7c58a88b` |
| #503 | 深色主题 settings 子 tab 探针全失败——定性环境问题 + 主题配置双写 | `7c58a88b` |
| #228 | Windows 窗口可见态补 `DWMWA_CLOAKED`（平台不对称） | `b446bbe2` |
| #287 / #351 | EUI-NEO 基线存量单测红 + 光标合成事件断言崩溃（升 submodule 指针） | `8f7911e3` |
| #515 | EUI 剩余 2 条基线红收尾判定（button_disabled_color / ui_set_scroll_offset，不影响功能） | 裁决关账，无代码 |
| #470 / #471 | home 进页 getStats / 多模块每帧快照性能实测——均未超预算 | 裁决关账，无代码 |
| #211 / #257 / #474 / #121 / #51 / #250 | 收尾裁决批（Windows CI 通知红 / 记忆 hybrid / 外部 403 / UCRT64 迁移 / 测试资产缓行 / need244 残余 12 条） | 裁决关账，明细见 `status_log` |
| #276 | Debug 覆盖安装致 TCC 授权失效——稳定签名身份 + FDA 引导（`src/module_wallpaper/core/fda_alert.h`） | 工作树内，未提交 |
| #490 | 终端 OSC 52 剪贴板写方向（读方向默认关，`kAllowOsc52Read=false` static_assert） | 工作树内，未提交 |

### 2.3 债务 / 减法

| 池条目 | 交付 | commit |
|---|---|---|
| #386 | DB 族大手术：删迁移/启动备份/损坏自动还原（不做向后兼容） | `1a433e11`（连带文案 `058f705c`） |
| #392 | `kMaxToolResultBytes` 三处拷贝常量收敛到共享常量头 | `c942e42c` |
| #494 | 文档一致性自动比对脚本 `scripts/check-docs-consistency.sh`（六类跨文档校验 + 自检） | `977f302d` |
| #250 | need244 审计残余 12 条逐条裁决（修 2 / 消化 2 / 不修 8） | `977f302d` |

### 2.4 基础设施（构建 / 测试链）

| 池条目 | 交付 | commit |
|---|---|---|
| #551 | probe 阶段默认串行（`-j1`）——修 7 条操纵真实桌面探针并发抢桌面假红 | `544cae79` |
| #552 | `build-test-run.sh` 补 `DEVDESK_LLD=0` 链接器回退开关 | `4958bb80` |
| #539 | `install-win-debug.sh` 支持 `--no-strip`（保留调试符号装机） | `26f60fba` |
| #553 | 首页留白动画门槛按未扣 gap 预算——修装机后动画消失 | `9bb5b4ff` |
| #550 | 补预览拖选高亮用例，收口 #546/#547/#548 | `0f139e09` |
| #488 | devflow 全批令 cov 冻结在 Mac 恒失败——定位为 hook 插桩问题，给出可用绕法 | 裁决关账 |
| #427 | 峰窗门禁关：`.zcode/devflow.json` `peakWindowEnabled=false` | `977f302d` |

---

## 三、关键数字

| 指标 | 数值 | 来源 |
|---|---|---|
| doctest 用例总数 | **2797**（Passed 2789 / Failed 0 / Skipped 8） | `/tmp/final-run5.log`（11:57 快照，6 片并行） |
| 上次收口基线 | 2774（Passed 2766 / Failed 0 / Skipped 8） | `/tmp/batch-final.log`（EXIT=0，09:47） |
| UI probe | **72** 条注册 / 66 实际执行全 PASS / 6 条设计内跳过（rc=77） | `build/testtmp/probes-*.log`、`final-run5.log` |
| Windows 交叉编译守卫 | 533 / 533 源文件编过 | `final-run5.log` |
| #386 单笔净删 | 192 增 / 1979 删 = **净删 -1787 行** | `git show --numstat 1a433e11` |
| 本批提交净变更（11-29~HEAD） | 5260 增 / 2154 删 = 净 **+3106** 行，111 文件 | `git diff --numstat` |
| 未提交工作树（本会话在飞） | 1131 增 / 34 删 = 净 +1097 行，34++ 文件 | `git diff --numstat HEAD` |
| 内存基线 | 稳态 RSS **139MB**（ps 90s×18 样本 min=max=mean），线程 10-11，预算 220MB | 池 #401/#403 关账理由 |
| 构建时长 | **未统计**（脚本无耗时埋点；日志仅见增量 802→107 步） | — |

> ⚠ 最后一条全量（`/tmp/final-run5.log`，11:57）doctest 与 probe 均全绿，但**收尾时 std include 守卫红**：未跟踪新文件 `tests/test_modules/test_page_compose_perf.cpp:54` 直接用 `std::milli` 缺 `<ratio>`。属收尾期间新增未提交文件，非已提交代码回归，需补一行 include 后再跑收口全量。

---

## 四、遗留项分类

### 4.1 待验收（快照 9 条；写作窗口内由 24 漂移到 9，另 15 条已被并发进程代关）

| 分类 | 条目 | 处置建议 |
|---|---|---|
| 需老板目检（UI / 视觉实测） | #156 全站弹窗样式统一、#243 DMG 图标/排版、#271 托盘菜单失焦不关、#274 窗口半透明两档、#331 文件关联回读错位 | 按页面走查，肉眼验收 |
| 需真机 / 新环境 | #239 mac 包硬链 Homebrew openssl@3（未装 brew 新机启不来）、#481 Win 2026-11-19 修复波 29 卡统一验证批 | 新机 / Windows 机验证 |
| 已冻结 | #335 记忆配置 tab 无滚动（记忆域冻结令待口径） | 解冻后随记忆模块统一排 |
| 部分交付 | #275 花见导入（「系统设置」按钮闪退已修 `878eb447`，导入仍需真机全盘访问授权） | 真机复测补验 |

### 4.2 挂起（21 条）

| 分类 | 条目 | 说明 |
|---|---|---|
| 收敛令冻结（老板令暂不开发） | #315 记忆 E2E 探查、#429 全站 CJK 禁则、#431 AI 全景站 showcase-v2、#480 提案入库质量闸、#479 评审判据缺口（改插件待授权） | 恢复条件=显式开发令 |
| 条件未触发 | #34 向量模型升级档、#35 触发线升级 C、#56 发布全屏配置编辑层、#140 macOS 标题栏路线 B、#188 Token 额度上限出处待澄清、#213 EUI retained layer 降频（迁 #217）、#430 CI 验证项分诊预案、#482 池台账全景 HTML 二轮审计 | 等前置条件 / 老板拍板 |
| 需外部依赖 / 真机 / 登记不派工 | #14 agent_e2e 真网探针、#16 壁纸退出 terminate 尾巴、#46 todo 搜索守卫无红用例、#47 todo_anim_seam flake、#48 记忆解析两条 QA 备注、#61 Windows ui-probe-shot、#117 Win CJK badge 超宽、#345 todo 四列折叠互斥（待老板复测） | 等 Windows 机 / 复测输入 |

### 4.3 池总台账（11:04 快照，共 514 条）

| 状态 | 条数 |
|---|---|
| 关闭 | 468（bug 191 / need 231 / debt 42 / temp 4） |
| 待验收 | 9 |
| 挂起 | 21 |
| 在池 | 2（#276 TCC 签名 P2-auth、#436 终端 IME 待真机） |
| 进行中 | 1（#490 网页终端 OSC52 + 真机项） |
| 拒绝 | 13 |

---

## 五、技术债现状

debt 池共 **46 条**，已关 **42 条**，未关 **4 条**：

| 条目 | 状态 / 优先级 | 类别 |
|---|---|---|
| #276 | 在池 P2（auth） | 平台/构建底座：Debug 覆盖安装致 TCC 授权失效，构建走稳定签名身份 |
| #213 | 挂起 P2 | EUI 框架能力：retained layer 目标缩放 + 签名降频（已迁 need #217 追踪） |
| #479 | 挂起 P2 | 评审/流程判据：dump 几何语义缺失 + 旧证据判新态（改 devflow 插件待授权） |
| #48 | 挂起 P3 | 记忆域 QA 备注：get_memory 冗余容错分支 + isoToEpochSec 注释尾缀 |

主要类别：**平台底座**（1）、**框架能力透支**（1）、**流程判据**（1）、**注释/容错残留**（1）。本批已清掉的债务大头为 #386 DB 手术（净删 1787 行）、死代码清理（项目卡 UI 535 行 `6817bacb`、dialog_form 133 行 `a1e002bb` 等）、常量收敛 #392、文档一致性脚本 #494。

---

## 六、运维 / 开发须知

### 6.1 构建与测试（唯一入口，禁止手敲 cmake）

```sh
bash scripts/build-test-run.sh                 # 全量：增量构建 + doctest + probe + 守卫链 + 启动
bash scripts/build-test-run.sh --dev           # 开发内循环：增量 + 定向，只编译不跑用例
bash scripts/build-test-run.sh --filter file:子串   # 定点用例
bash scripts/build-test-run.sh --release        # Release（build-release/，与 Debug 互不覆盖）
# 并发构建必须串行闸：
bash scripts/with-build-lock.sh bash scripts/build-test-run.sh --dev --filter X
```

- 并行度封顶 `DEVDESK_JOBS=6`；doctest 默认 6 分片并行；probe 默认 `-j1`（#551 定论：7 条操纵真实桌面探针并发会抢桌面假红，需提速用 `DEVDESK_TEST_JOBS=N` 显式开）。
- `--dev` 快路径**跳过守卫链**（交叉编译 + std include + 模块隔离），只有不带 `--dev` 的收口全量才暴露这类问题——本批实测踩过（见批次卡「6/7 个真问题」）。

### 6.2 装机

- **本机 macOS**：`bash scripts/build-test-run.sh --install`（重组 `.app` 到 `/Applications`，装完校验 sha256），或直接 `cp -R build/DevDesk.app /Applications/` 并 `cmp` 二进制。
- **Windows**：关闭 app 后把 `build/DevDesk.exe` + `build/assets/` + `THIRD-PARTY-NOTICES.md` 覆盖到 `%LOCALAPPDATA%\Programs\DevDesk\`；Release 打包（Inno 单 exe 零外部 DLL）只在 CI 或明确要求时做。
- 安装包链须设 `DEVDESK_SEVENZIP`（embedding 资产解包用 7z；本机缺 7z 时脚本告警并跳过，运行时走 HF 下载/数据根兜底）。

### 6.3 已知环境坑（本会话实测）

| 坑 | 现象 / 解法 |
|---|---|
| git 代理端口 | 本机 global `http.proxy = http://127.0.0.1:7897`；代理未开时 fetch/push/submodule 全挂，先确认代理在跑 |
| 并发构建冲突 | 子代理共享同一 `build/`，ninja/cmake 并发互相踩踏 → 一律 `scripts/with-build-lock.sh` 串行（锁 30 分钟超时，陈旧锁 >45 分钟自动夺） |
| Probe 抢桌面 | 多条 probe 操纵真实桌面/窗口，`-j6` 会假红；默认 `-j1` |
| 发布形态守卫 | darwin 上「单 exe / 零外部 DLL」降级为警告（该契约是 Windows/MinGW 专有，`DEVDESK_STATIC` 非 Windows 无该条目）→ 非问题 |
| 跨工具链边界 | 本机交叉编译是 clang+libc++，CI 是 MSYS2 GCC+libstdc++；「本机编得过」推不出「CI 编得过」，缺标准头由 `scripts/check-std-includes.sh` 静态守 |
| 屏幕高度 | 1000 逻辑高以下 b1_material_probe / home_probes 屏装不下 → 设计内跳过（rc=77），不判红 |

---

## 七、建议后续优先级（Top 5，基于剩余在池/待验收/挂起）

1. ~~修 std include 守卫红~~ **已修**（`test_page_compose_perf.cpp` 已补 `<ratio>`，`check-std-includes.sh` 复跑 1042 文件全绿）。下一步：**只跑一次**收口全量（老板令「全量成本太高，全部处理完后执行一次」）。
2. **提交在飞工作树**（#490 OSC 52 + #276 TCC/FDA 引导 + #211 线程失败面 + #257 hybrid 检索 + #515 EUI 补红 + #470/471 性能 + #494 文档一致性，约 36 文件）——需办收口 commit，否则装机产物与源码不一致。
3. **老板目检批**（#156 / #243 / #271 / #274 / #331）——按页面走查肉眼验收。其中 #275/#331 已代码核查通过（值捕获/UTI handler 均已落、探针全绿），仅缺真机正向闭环。
4. **真机验证批**（#239 mac 新机无 brew、#481 Windows 29 卡验证批、#275 花见导入真机点击、#335 记忆配置滚动）——需第二台机或 Windows 真机，属环境阻塞型。
5. **冻结/条件项不再动工**（#315 / #429 / #431 / #480 / #56 等）——除非老板显式解冻令，否则维持挂起；池不迁移。

---

## 附：与批次卡口径差异说明

- 批次卡 `2026-11-30-full-batch-delivery.md` 记载 #386「净删 1776 行」，`git show --numstat` 实测为 192 增 / 1979 删 = 净删 **1787** 行；本文取 git 实测值，两者差异为统计口径（可能含增行抵消方式不同），非数据造假。
- 批次卡「待验收 25 条」为 11-30 上午快照；本文 11:04 快照已降至 9 条（并发关账所致）。
- **#211 / #257 已在本批真实交付**（本文写作时按「收尾判定不做」记录，后经核查两棒实际做完了）：
  - #211：线程创建失败从「仅 LOG_ERROR」改为「可见 toast」（`reportThreadSpawnFailure` + 60s 节流），超时用例改状态驱动。
  - #257：hybrid 检索（0.6 向量 + 0.4 关键词）实测**分带分离**——正例 [0.4595, 0.6507] vs 负例 [0.2500, 0.2711]，空档 0.1884，彻底解决原「阈值参数面不可解」死结。
