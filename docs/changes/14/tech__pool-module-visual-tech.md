---
slug: pool-module-visual-tech
type: tech
need_id: 14
version: 11
title: "池台账可视化模块技术方案卡（need#14，v1）"
updated: 2026-12-26 00:00:00 +0800
---
# 技术方案卡：池台账可视化模块（need#14 · v1）

- 日期：2026-12-24　角色：技术调研（只写方案，不写实现码）　状态：**v7**（2026-12-26 按预算上调裁决修订：§12.1 合计 ≤6200、§12.1.1 计数规则+命令入卡、§4.1 逐文件实测快照、§12.2 ①②③回填④⑤留槽、§12.3 超预算条改写、新增 §12.4 框架能力增量 + §16 决策记录；v6 原文：v5 基础上按用例复审吸收 3 处修正：线索集外 subject 取被取代行自身 + 取不到降级纯文本、夹具 WAL checkpoint 拷贝；终值槽待 G 批回单后复算回填）
- 规则 / 文案 / 预算数字唯一源：PRD v7（台账 slug=`pool-module-visual`@v7，`evidence/20261224-pool-module-design/PRD-pool-module-visual.md`，480 行，R-01~R-41）；布局 / 尺寸 / 交互落点：设计稿 `docs/design/2026-12-24-池台账可视化模块.md`；视觉与交互基准：`docs/mockups/2026-12-24-pool-module.html`；通道与现状事实：`evidence/20261224-pool-module-design/recon-facts.md`。规则、文案、预算数字一律引用 PRD，本卡只定「怎么实现」；两者冲突以 PRD 为准；**预算合计例外**：2026-12-26 老板令上调至 ≤6200 行（决策溯源见 §16），PRD §9 原 3700 校准基线作废。
- 本卡不含实现代码；POC 结论如实标注：本轮新增 **bootstrap 通道已由审计实测**（真实 `python -u -c` 中文+空格路径 40/40 次回包、单次约 0.17s；见 `audit-techcard-matt.md` 一.4），其余未实跑项列 §12 必测计划。

---

## 1. 硬约束清单

| 维度 | 约束（来源） | 本方案落点 |
|---|---|---|
| 平台 | Windows 11 + macOS arm64 双一等公民；业务代码禁 `#ifdef _WIN32/__APPLE__`；平台差异拆 `*_win.cpp/*_macos.cpp` + CMake 按平台选源（AGENTS §三） | 仅 `src/module_pool/pool_platform_win.cpp` / `pool_platform_macos.cpp` 放 Python 候选命令表；路径显示用 `std::filesystem::path` 原生形态；不新增平台层能力（见 §4.4） |
| 架构 | `main → module_* → core → platform → EUI-NEO`；`module_*` 互不依赖；core 不依赖 platform、不调 EUI 运行时（AGENTS §六） | 新增 `src/module_pool/` 只依赖 `core` / `platform` / `ui_kit` / `EUI-NEO`；不引用 `module_git` / `module_todo` / `module_terminal` 任何头（隔离守卫 `scripts/check-module-isolation.sh:3-23`）；core 只加 `PageId::Pool` 枚举项 |
| 数据通道 | 读写一律经池工具；不直连 SQLite；不读/不写/不展示 `pool-report.html`、`pool-state.json`；`POOL_DB` 必须绝对路径；不设 `POOL_REPORT`；不改 `.claude/devflow.json` 池库结构（PRD R-30/R-38/R-40、主会话契约） | `pool_tool_client` 一次性起 python 调 `tools/pool_mcp.py`（stdio JSON-RPC），启动前以 argv 传绝对池库路径并注入 `POOL_DB` 环境变量；无任何 SQLite 代码路径 |
| 进程 / 线程 | 默认一次性子进程；模块增量线程 / 进程 ≤2（PRD §9 合计行） | 常驻 1 条防抖唤醒线程（仿 `src/module_todo/todo_module.cpp:419-455`）+ 任意时刻至多 1 个一次性子进程（通道串行化）；无其它线程 / 常驻进程 |
| 错误处理 | 不抛 C++ 异常，错误走 `Result<T>`（AGENTS §六、`src/core/result.h`） | 通道 / 存储 / 解析全返回 `core::Result<T>`；UI 层只消费错误分类枚举 |
| 构建纪律 | 一律 `bash scripts/build-test-run.sh`；开发期 `--dev --no-test --no-run` 只编译，测试代码同批写全；全部功能完成后只跑一次全量；修复期只跑定向 `--filter`；禁手敲 cmake/ctest（AGENTS §五） | §13 分批每批含测试源码；开发期 `bash scripts/build-test-run.sh --dev --no-test --no-run`；收口一次全量 |
| 依赖 | 运行时依赖本机 Python ≥3.9、stdlib-only（`pool_mcp.py:3-4`）；构建无新增第三方库 | JSON 复用 `platform/json`（yyjson 薄封装，同 `src/module_git/git_repo_store.cpp:6`）；Markdown 复用 EUI-NEO `markdown` 组件；不引入新库 |
| 预算 | PRD §9 五维：功能代码 ≤6200 行（2026-12-26 老板令上调；PRD §9 原 3700 基线作废，见 §12.1 / §16）/ 注释 ≤600 行 / 页切换 ≤20ms / 本地交互 ≤50ms / 工具整次调用目标（列表首屏 ≤1.0s、加载更多 ≤300ms、trace ≤400ms、文档 ≤300ms、检索 ≤400ms、写 ≤600ms，超时兜底 5s/10s）/ 常驻内存 ≤32MB / 空转 CPU 0 / 线程≤2（PRD §9） | §12 逐卡落点 + §12.1.1 计数规则与命令 + 必测项实测计划（整次调用含 `on_start`、大库首次写含报告生成、78KB Markdown 渲染），超标先砍功能 / 重排预算，再上调须新决策（§16） |
| 无 | 多窗口、权限体系、窄屏 / 手机布局、国际化（PRD §1.3 非目标，本方案不涉及，无对应设计） | — |

---

## 2. 现状核验（只读静态，每条 file:line）

| # | 现状事实 | 锚点 |
|---|---|---|
| 1 | 侧边栏登记表无池台账模块；现序为 首页/笔记/变更管理/待办/定时/Claude/动态壁纸/MCP/终端/设置/关于；`PageId` 枚举序=登记表序=侧栏序，枚举不持久化，`pageIdToString` 只用于日志 | `src/app_registry.h:41-52`、`src/core/module_interface.h:10-26,28-44`、`src/app_registry.h:8-10` |
| 2 | 模块接口 = `pageId/displayName/shortName/iconGlyph/compose/onKeyEvent/onPageEnter/onStart/onStop`；工厂为 `extern "C" Module* create_*_module()` | `src/core/module_interface.h:46-63`、`src/app_registry.h:16-27` |
| 3 | 装配在 `main.cpp` 以静态 unique_ptr 构造并注册模块（todo/schedule 紧邻） | `src/main.cpp:287-288` |
| 4 | 设置模块键清单 / 默认可见清单 / 卡片清单三处列举模块 id（`kModuleIdTodo="todo"`） | `src/module_settings/settings_config.h:42`、`settings_config.cpp:88-90,109,149-150`、`settings_ui_cards.cpp:581` |
| 5 | 进程执行器 = 一次性 `ProcessRunner(argv, stdinText, cwd, timeoutMs)`，Win=CreateProcess+管道、macOS=posix_spawn+管道；**无 env 参数**；测试注入缝 `systemProcessRunnerForTest()` | `src/platform/process_runner.h:13-36`、`process_runner_win.cpp:150-155,239-247`、`process_runner_macos.cpp:78-79` |
| 6 | 常驻托管 `spawnDetached(argv, envPairs, workingDir)` 已有「追加环境项」语义（参考实现），但不捕获 stdin/stdout，不适用于本模块的请求-应答 | `src/platform/process_host.h:20-27` |
| 7 | 数据根 `core::paths::appDataDir()`（`DEVDESK_DATA_ROOT` 可覆盖）；最近项目 JSON 既有成熟模式（`git_manager.json`：整文件读写、坏文件回退缺省、`kMaxRecentRepos=8`、`lexically_normal` 折叠去重） | `src/core/paths.h:9-11`、`src/module_git/git_repo_store.h:17-45`、`git_repo_store.cpp:1-25` |
| 8 | 用户主目录可复用 `platform::terminal::homeDir()`（Win `%USERPROFILE%` / macOS `$HOME`） | `src/platform/terminal_launch.h:26` |
| 9 | 池工具通道：stdio JSON-RPC（newline 分帧、自实现），方法 `initialize/ping/tools/list/tools/call`；`tools/call` 回包 `result.content[0].text` 为二次 JSON 字符串；业务失败 `{"ok":false,"code"?,"error"?,"hint"?}` 不抛异常；内部异常走 `isError=true` 文本；`on_start` 无条件 `_write_state()`（异常只打 stderr）；stderr 被重配置为 UTF-8 | `pool_mcp.py:62-79`、`pool_contract.py:187-320`、`pool_contract.py:213-240` |
| 10 | 20 工具全集；本模块只用 9 个：`pool_add`、`pool_fetch`、`pool_search`、`pool_trace`、`doc_get`、`doc_search`、`doc_list`、`clue_fetch`、`iteration_list` | `pool_contract.py:66-74`、`:149-151`（只读集） |
| 11 | `POOL_DB` 必须绝对路径、未设即 RuntimeError；`resolve_pool_dir` 读 `<项目根>/.claude/devflow.json` 的 `poolDir`（绝对直接用 / 相对拼根 / 不存在·坏 JSON·缺键·空串回退 `<项目根>/docs/pool`），库为 `<池目录>/pool.db`；`POOL_REPORT` 未设则报告落库同目录 | `pool_common.py:49-65`（`resolve_pool_dir`）、`pool_common.py:67-74`（`_db_path`）、`pool_common.py:76-83`（`_report_path`）、`pool_common.py:117-135` |
| 12 | 启动器已有「python 候选 + 探测」口径：Windows `python`、`py -3`、`python3`；macOS `python3`、`/usr/bin/python3`、`/opt/homebrew/bin/python3`、`/usr/local/bin/python3`、`python`；探测 `-c "import sqlite3"`，2s 超时、超时单次重试 4s；子进程设 `PYTHONUTF8=1`、`-u`；启动前按 `DEVFLOW_POOL_DB` > `poolDir` > 约定目录（`pool.db` 存在才认）派生 `POOL_DB` | `pool_mcp_launch.mjs:12-44`、`:62-109` |
| 13 | 版本门错误结构化码：`DB_NOT_INITIALIZED`、`DB_NEWER_THAN_PLUGIN`、`DB_VERSION_MISMATCH`、`DB_TOO_OLD`，载荷 `{"ok":false,"code":...,"hint":...,"run":"ops"}`；迭代门错误 `ITERATION_REQUIRED` / `ITERATION_NOT_STARTED` / `ITERATION_EXPIRED` 载荷含 `code`+`hint` | `pool_common.py:101-118,290-304`、`pool_common.py:117-135` |
| 14 | `pool_trace(id, events_limit=0)` 返回 need/iteration/events(全量)/events_total/bugs/acceptance/clues(原始行)/docs(元数据)；`need` 不存在返回 `{"ok":false,"error":"条目 N 不存在"}`，已软删（deleted=1）仍返回 `ok:true`；**clues 不带 `is_current`**；`bugs/acceptance` 未滤 deleted | `pool_ops.py:701-745`（只判 None，无 deleted 过滤） |
| 15 | 线索有效性由工具面给出：`clue_fetch(status="current")` 只回有效行，`clue_fetch(status="all")` 附 `is_current`；内部判据 `status=="open" 且 superseded_by 空 且 valid_until 空/≥当前 UTC`（**本模块不复刻，唯一源 = `clue_fetch(need_id,status="all")`**，PRD R-13 v6） | `pool_docs.py:353-364`、`pool_docs.py:468-507` |
| 16 | `pool_add` 校验与返回：`pool/priority/title/owner(常规池必填)/detail`，写 `status='在池'`、FTS、事件，返回 `{"ok":true,"id":N,"warning"?}`；无标题查重 | `pool_ops.py:95-131` |
| 17 | `pool_search/pool_fetch` 回包 `rows/total/page/page_size/has_more/next_page`，`has_more` 时可带 `warning`；分页上限 `page_size≤10`；零过滤 `pool_fetch` 拒绝 | `pool_ops.py:133-218`、`:478-530`、`:149-150` |
| 18 | EUI-NEO 列表能力 `virtualList`：`itemCount/rowHeight/offset/overscan/bind(Signal<float>)`，固定行高 | `EUI-NEO/components/virtuallist.h:32-56` |
| 19 | 主题 token：`core::current()` 返回 `Tokens{colors,sizes,isDark}`；`scaled()/scaledText()` 是字号缩放唯一通道 | `src/core/theme.h:17-40,110-140,146-157` |
| 20 | 防抖唤醒线程既有做法（防抖到期强制出帧，避免空闲期 compose 间隔拖到 ~2s）：`ensureDebounceThread/debounceWakeLoop/advanceSearchDebounce`，`::core::platform::requestUiUpdate()` | `src/module_todo/todo_module.cpp:415-465`、`:60-74` |
| 21 | 构建接线点：`add_subdirectory(src/module_*)`、覆盖率库清单、DevDesk 链接清单、include 目录清单（`src/module_todo` 同款四处） | `CMakeLists.txt:246-254,290-300,483-505` |
| 22 | 探针层：`tests/probes/*.cpp` 自动发现为独立 probe 可执行并以 CTest `LABELS "probe"` 注册；`PageId` 有穷举 switch（加枚举需补 case） | `tests/CMakeLists.txt:577-597`、`tests/probes/wallpaper_probe.cpp:335-336` |
| 23 | omp 插件安装事实（本机）：`installed_plugins.json` 含 `devflow@dev-zcode-plugins` → `installPath=...\.omp\plugins\cache\plugins\dev-zcode-plugins___devflow___0.49.29`，`tools/pool_mcp.py` 等存在 | `~/.omp/plugins/installed_plugins.json`（本机实读）、`~/.omp/plugins/cache/plugins/` 目录列表 |
| 24 | 工具启动导入闭包：`pool_mcp.py` 导入 `pool_contract/pool_common/pool_report/pool_docs/pool_ops/pool_health`（:19-25），`pool_ops` 再导入 `pool_state`（:31），`pool_common` 导入 `pool_schema` → 必需文件 **9 个**：`pool_mcp.py`、`pool_contract.py`、`pool_common.py`、`pool_ops.py`、`pool_docs.py`、`pool_schema.py`、`pool_report.py`、`pool_health.py`、`pool_state.py`（缺任一必须发现阶段判 ToolMissing，不得启动后才 ImportError） | `pool_mcp.py:19-25`、`pool_ops.py:19-32`、`pool_docs.py:19-20`、`pool_report.py:20-21`、`pool_health.py:22-23` |
| 25 | `iteration_list()` 的 `current` = 当前迭代摘要（含 `name/start_at/end_at/state/counts`，无当前迭代为 `null`），`rows` 为全部未删迭代（开始日倒序） | `pool_ops.py:53-60`、`pool_common.py:255-276` |

**设计级核验结论**：无现成 stdio MCP 客户端（recon E）；无 dataTable/tree/关系图（recon D.1）；`GitRepoStore` / `todo_view_state` 模式可参照但不能 include（模块隔离）；进程执行器缺 env 注入是唯一接口缺口（见 §4.4 取舍）。

---

## 3. 复用清单（缺一不交付）

| 资产 | 动作 | 理由 |
|---|---|---|
| `platform::ProcessRunner` + `systemProcessRunner()` | 复用（不改签名） | 一次性捕获 stdin/stdout/stderr + 超时 + 无窗；现有 `module_agent`/`platform::git` 调用方零改动 |
| `platform::ProcessRunner` 测试注入缝（`systemProcessRunnerForTest`） | 复用 | 单测不真起进程；本模块客户端另保留构造注入 runner，双保险 |
| `platform/process_host.h:20-27` 的 envPairs 语义 | 参照（不调用） | 说明「追加环境项」是既有平台约定；本模块走 `-c` bootstrap 等价实现（§4.4） |
| `platform::terminal::homeDir()` | 复用 | 定位 `~/.omp/plugins`，免重写平台主目录分支 |
| `platform/json`（yyjson 薄封装） | 复用 | 读 `.claude/devflow.json`、最近项目 JSON、JSON-RPC 包编解码 |
| `core::paths::appDataDir()` | 复用 | 数据根 `pool_manager.json`，测试经 `DEVDESK_DATA_ROOT` 隔离 |
| `core::theme`（`current()/scaled()/scaledText()/isDark`） | 复用 | 明暗成对 token，软底 alpha 由 `isDark` 取 12%/18% |
| EUI-NEO `virtualList` / `dialog` / `dropdown` / `segmented` / `switch` / `tabs` / `input` / `toast` / `tooltip` / `markdown` | 复用 | 无新控件（EUI 缺 dataTable/tree/关系图，用虚列表自绘行 + 分区折叠） |
| `module_git/git_repo_store.*` 最近项目 JSON 模式 | 参照（新写 `pool_project_store`） | 模块间不得 include；照搬语义（整文件读写、坏文件回退空、≤8、lexically_normal 去重） |
| `module_todo/todo_module.cpp:415-465` 防抖唤醒线程 | 参照 | 同机制解决空闲期不出帧；新写 `pool_view_state` 内逻辑，不 include |
| `module_todo/todo_ui_board.h` 列表绘制 / `todo_ui_dialogs.cpp:27-33` 弹窗宽度基准 | 参照 | 只取交互惯例与尺寸公式，不复用代码 |
| `module_terminal/terminal_dir_menu.*` 弹层（`openUp` + 路径缩略口径） | 参照 | 项目切换弹层形态与路径缩略；不 include |
| 插件 `tools/pool_mcp.py` / `pool_common.py` / `pool_contract.py` / `pool_docs.py` / `pool_ops.py` / `pool_schema.py` / `pool_report.py` / `pool_health.py` / `pool_state.py` | 复用（外部进程调用） | 规则、状态机、副作用、检索、线索有效性（`clue_fetch(need_id,status="all")`）唯一源；本模块零复刻 |
| 插件 `tools/pool_mcp_launch.mjs:12-48,62-109` 的 python 候选 / 探测口径 | 复用口径 | 双平台候选与探测法（`-c "import sqlite3"`，2s 超时 + 同候选 4s 重试一次）；DevDesk 侧用 C++ 重写同一口径 |
| 新 `src/module_pool/`（结构见 §4） | 新建 | 无同类模块；现有模块均不提供池台账视图与池工具通道 |
| 新数据根文件 `pool_manager.json` | 新建 | PRD §8.2 指定新增；不复用 `git_manager.json`（语义不同、模块隔离） |
| 新 `PageId::Pool` + 登记表一行 + 设置键 `pool` + 卡片 | 扩展 | PRD §8.1 修改对象清单 |
| `src/core/schema.h` / `SqliteDb` 只读入口 | 不动 | R-30 禁直连；不给 `SqliteDb` 加只读入口（PRD §8.1） |

---

## 4. 模块结构

### 4.1 文件拆分与职责（`src/module_pool/`）

| 文件 | 职责 | 依赖方向 |
|---|---|---|
| `pool_module.h/.cpp` | `create_pool_module()` 工厂；`Module` 实现（`PageId::Pool`、`displayName="池台账"`、`shortName` 同值、`iconGlyph`、`compose` 委托 page、`onPageEnter`/`onStart`/`onStop`）；无业务逻辑 | → `pool_page`、`core/module_interface` |
| `pool_page.h/.cpp` | 页面骨架三行头 A(48)/B(44)/C(40) + 两栏体 L/R；布局尺寸消费 `pool_view_state` 的纯公式（round8/clamp、listW/detailW/dialogW、R0）并把 `ErrorView` 下发 views/overlays；把控件事件转成对 `pool_view_state` / `pool_tool_client` / `pool_project_store` 的调用（控制器职责在本类）；持有 `pool_tool_client`、`pool_project_store`、唤醒线程（参照 todo 防抖线程） | → `pool_view_state`、`pool_list_view`、`pool_detail_view`、`pool_overlays`、`pool_tool_client`、`pool_project_store`、`core/theme`、EUI |
| `pool_view_state.h/.cpp` | **纯逻辑**（无 EUI）：页面状态机枚举与转移；三视图筛选 / 分页 / 检索防抖 / 请求序号守卫；结果 → 行数据投影（时间格式、软删过滤、事件倒序、徽章计数）；详情 30s 缓存（≤8 条 LRU，`fetchedAtMs` 过期 + `lastUsedMs` 淘汰，注入单调时钟）；表单本地校验与迭代条判据；**布局尺寸纯函数（`round8`/`clamp`/`listW`/`detailW`/`dialogW`/`R0` 公式，§7.1；无 EUI 依赖，归本类）** | 仅 STL；可无 UI 单测 |
| `pool_list_view.h/.cpp` | L0 列表头（已加载/排序明示/读取中）、L1 `virtualList` 三种行高（条目 64 / 文档 64·检索 80 / 线索 96）自绘行、L2 底部栏（仅条目视图）、L 区空态 / 错误态 / 降级态 | EUI、`core/theme`、`pool_view_state` 数据结构 |
| `pool_detail_view.h/.cpp` | R0 属性头（公式 `72+24T+24A`，返回条）+ R1 单一内滚区：正文（detail 全文 / 文档 Markdown / 线索事实）+ 五个折叠分区（缺陷 / 文档 / 线索 / 验收证据 / 事件时间线，state 切高 0↔min(content,240)）+ 计数徽章 + 未选态 / 加载 / 错误态（含「条目不存在或已删除」+ [返回]） | EUI `markdown`、`core/theme` |
| `pool_overlays.h/.cpp` | 项目切换弹层（320 宽、行 48、底行 36、≤8 行、`openUp` 自适应）；新增条目 `dialog`（宽度公式、字段、迭代说明条、顶部红条、底部按钮）；页面错误条 / 橙色提示条（同位置单条替换）；轻提示（EUI `toast` 单实例）；悬停全文提示（600ms） | EUI、`core/theme`、`pool_view_state` |
| `pool_tool_client.h/.cpp` | 通道 + 错误映射同域（省独立文件）：插件工具目录发现（R-41 omp 布局 + 9 文件闭包）、python 探测、`initialize`+`tools/call` 两行包拼装、stdout 按 id 匹配与二次 JSON 解析、错误分层/超时分层、`readonly database`/`unable to open database file` 判据、错误分类 → PRD §7 文案 key 唯一映射表（不改写 PRD 原文）、串行化（单飞 + 丢弃过期读请求）、warning 透传；构造注入 runner 以便单测 | `platform/process_runner`、`platform/json`、`core/result`、`pool_platform`；**不引 EUI** |
| `pool_project_store.h/.cpp` | 数据根 `pool_manager.json`：`lastProjectPath` + `recentProjects`（≤8、新→旧、规范化去重、LRU 淘汰）；坏文件/缺字段回退空；清理失效项；只读探测目录与 `pool.db`；**`resolvePoolDb` 纯函数（R-38 解析序与分类）** | `core/paths`、`platform/json`、`core/logging`；参照 `git_repo_store` |
| `pool_platform.h` + `pool_platform_win.cpp` / `pool_platform_macos.cpp` | 平台差异：`std::vector<std::vector<std::string>> pythonCandidates()`（Win：`python`、`py -3`、`python3`；macOS：`python3`、`/usr/bin/python3`、`/opt/homebrew/bin/python3`、`/usr/local/bin/python3`、`python`，同 `pool_mcp_launch.mjs` 口径）；平台选源由本模块 `CMakeLists.txt` 按 `APPLE` 决策 | 仅 STL；无 `#ifdef` 业务代码 |
| `CMakeLists.txt` | 静态库 `devdesk_module_pool`；源清单 + 平台源二选一；链接 `devdesk_core` / `devdesk_platform` / `devdesk_ui_kit`（同 `src/module_todo/CMakeLists.txt` 形态） | — |

依赖方向：`module_pool` → `core` / `platform` / `ui_kit` / `EUI-NEO`；模块内 `module → page → views/overlays → view_state（纯）`；`tool_client`（含错误映射/文案 key 表）/ `project_store`（含 `resolvePoolDb`）/ `platform` 互相不依赖 UI。**UI 取错误 key 路径**：错误分类与文案 key 由 `pool_tool_client` 产出，经 `pool_page` 组装为 `ErrorView{主句key/引导key/操作枚举/可关}` 模型下发 `views/overlays`（views/overlays 不直接依赖 `pool_tool_client`；文案文本按 key 从 PRD §7 单源读取）。**无反向依赖，无兄弟模块引用。文件共 10 个（原 errors 已并入 tool_client，CMake 源项少 1 项）。**

#### 4.1.1 逐文件实测（终态：I 批后 2026-12-26 主会话复算）

> 口径：全 24 文件非注释非空代码行（含 `CMakeLists.txt`），规则与命令见 §12.1.1。本表为 I 批后终态逐文件实测（主会话修正命令复算）；§4.1 原无逐文件估行，不补造估行，以本表作实测校准基线；逐卡额度表保留作 v6 参照（§12.1 注）。

| 文件 | wc | 代码 | 注释 | 空行 | 主责卡（按 §4.1 职责 / §12.1 落点） |
|---|---:|---:|---:|---:|---|
| `CMakeLists.txt` | 32 | 28 | 0 | 4 | 构建（§4.1 有列，未归卡） |
| `pool_module.cpp` | 29 | 16 | 0 | 13 | F-01,F-02 骨架 |
| `pool_module.h` | 32 | 23 | 0 | 9 | F-01,F-02 骨架 |
| `pool_page.cpp` | 1868 | 1774 | 11 | 83 | 骨架/状态收口（F-01,F-02,F-08,F-11，多卡） |
| `pool_page.h` | 269 | 240 | 6 | 23 | 骨架/状态收口（多卡） |
| `pool_view_state.cpp` | 691 | 618 | 7 | 66 | 列表/详情/检索/状态机/防抖（F-03,F-04,F-05,F-07,F-08,F-11，多卡） |
| `pool_view_state.h` | 229 | 204 | 2 | 23 | 同上（多卡） |
| `pool_list_view.cpp` | 372 | 355 | 3 | 14 | F-03,F-04 列表/分页 |
| `pool_list_view.h` | 52 | 42 | 2 | 8 | F-03,F-04 列表/分页 |
| `pool_detail_view.cpp` | 705 | 683 | 5 | 17 | F-05,F-07 详情/分区/时间线 |
| `pool_detail_view.h` | 59 | 48 | 2 | 9 | F-05,F-07 详情/分区/时间线 |
| `pool_dialog_view.cpp` | 428 | 404 | 7 | 17 | F-06 文档/线索视图 + F-09 表单（多卡） |
| `pool_dialog_view.h` | 36 | 27 | 1 | 8 | 同上（多卡） |
| `pool_overlays.cpp` | 322 | 308 | 2 | 12 | F-09,F-10 新增表单/迭代门 + F-02 弹层 |
| `pool_overlays.h` | 51 | 39 | 1 | 11 | 同上 |
| `pool_form_state.cpp` | 131 | 119 | 2 | 10 | F-09 表单校验 |
| `pool_form_state.h` | 59 | 46 | 3 | 10 | F-09 表单校验 |
| `pool_tool_client.cpp` | 646 | 594 | 10 | 42 | 通道封装（全）+ F-03/F-09/F-11 |
| `pool_tool_client.h` | 170 | 142 | 5 | 23 | 同上 |
| `pool_project_store.cpp` | 192 | 172 | 1 | 19 | F-01,F-02 项目/最近项目 JSON |
| `pool_project_store.h` | 56 | 29 | 11 | 16 | F-01,F-02 项目/最近项目 JSON |
| `pool_platform.h` | 12 | 6 | 2 | 4 | F-01 平台差异 |
| `pool_platform_win.cpp` | 9 | 6 | 0 | 3 | F-01 平台差异 |
| `pool_platform_macos.cpp` | 13 | 10 | 0 | 3 | F-01 平台差异 |
| **合计（24 文件，终态）** | **6463** | **5933** | **83** | **447** | 对 ≤6200 余量 267 |
| 参照：`.cpp` 12 文件（cpp-only，非卡面口径） | 5406 | 5059 | 48 | 299 | — |
| 参照：`.h/.cpp` 23 源码文件（不含 CMakeLists，非卡面口径） | 6431 | 5905 | 83 | 443 | — |

（注：`pool_dialog_view.*`、`pool_form_state.*` 在 §4.1 职责表未单列（归入「新增条目 dialog」/views 域），在 §12.1 落点也未点名；主责卡按职责推定，主会话已确认归属无误。）

## 4.2 连带改动清单（模块外）

| 文件 | 改动 | 锚点 |
|---|---|---|
| `src/core/module_interface.h` | `PageId` 在 `Todo` 后插 `Pool`（后续序号 +1，不持久化）；`pageIdToString` 增 `case PageId::Pool: return "Pool";` | `:10-26,28-44` |
| `src/app_registry.h` | 增 `extern "C" ::core::Module* create_pool_module();`；登记表在「待办」后插 `{PageId::Pool, kModuleIdPool, "池台账", "\xEF\x80\x8B", &create_pool_module}`（`fa-table-list` 码点待核实，见 §14） | `:16-27,45-46` |
| `src/main.cpp` | 在 `:287-288` 附近按现有静态 unique_ptr 模式构造并注册 `create_pool_module()` | `:287-288` |
| `src/module_settings/settings_config.h` | 增 `kModuleIdPool = "pool"` | `:42` 附近 |
| `src/module_settings/settings_config.cpp` | 模块键清单、分组 / 默认可见清单、默认顺序清单三处同步加 `kModuleIdPool`（默认可见） | `:88-90,109,149-150` |
| `src/module_settings/settings_ui_cards.cpp` | 卡片清单加「池台账」一行 | `:581` 附近 |
| `CMakeLists.txt` | `add_subdirectory(src/module_pool)`；覆盖率库清单；`DevDesk` 链接清单；include 目录清单 `src/module_pool` | `:246-254,290-300,483-505` |
| `tests/probes/*.cpp` 中的 `PageId` 有穷举 switch | 补 `case ::core::PageId::Pool`（如 `wallpaper_probe.cpp:335-336`、`module_toggle_sidebar_probe.cpp:165-166` 附近）；不补会编译告警/断言漂移 | `wallpaper_probe.cpp:335-336` |
| 模块登记一致性测试 | 按新表序更新期望（表序=枚举序=侧栏序；`app_registry.h:8-10` 声明有装配测试锁死） | 装配测试（实现时定位 `--filter`） |
| 不改 | `module_git` / `module_todo` / `module_terminal` 源码与数据文件；`core/schema.h`；`SqliteDb`；`module_mcp`；池工具脚本；`pool-report.html` / `pool-state.json` | PRD §8.1 |

### 4.3 双平台拆文件点

1. **Python 候选命令表**：只有顺序不同（Windows `python`/`py -3`/`python3`；macOS 含绝对路径候选，防 Finder 启动时 PATH 极简）→ 拆 `pool_platform_win.cpp` / `pool_platform_macos.cpp`（函数签名 `std::vector<std::vector<std::string>> pythonCandidates()`）。业务代码零 `#ifdef`。
2. **路径显示**：`std::filesystem::path` 原生形态（Windows 盘符/反斜杠，macOS 家目录 `/`），路径缩略沿用 `terminal_dir_menu.h:44-49`；业务层不分支。
3. **`POOL_DB` 注入**：不新增平台层代码（见 §4.4），两平台走同一 `-c` bootstrap；`ProcessRunner` 自主按平台 spawn，仅 argv 需正确转义（Windows 引号规则 `process_runner_win.cpp:82`；macOS posix_spawn argv 原样）。
4. **数据根 / 主目录**：复用 `core::paths::appDataDir()`、`platform::terminal::homeDir()`，无新平台文件。
5. **进程清理 / 超时**：复用 `ProcessRunner` 的平台超时强杀；本模块不写平台分支。

### 4.4 通道注入取舍（无平台改动方案）

`ProcessRunner(argv, stdin, cwd, timeoutMs)` 无 env 参数（`process_runner.h:29-33`）；但 `pool_common._db_path()` 只认环境变量 `POOL_DB`（`pool_common.py:67-74`）。主会话裁决（matt §三 #6）：**已定采纳方案 A**。

- **采用（A）**：`argv = pythonPrefix + ["-u", "-c", kBootstrap, absPoolDb, absPoolMcpPy]`，bootstrap 固定单行 Python：
  `import os,sys,runpy;os.environ['POOL_DB']=sys.argv[1];s=sys.argv[2];sys.path.insert(0,os.path.dirname(s));sys.argv=[s];runpy.run_path(s,run_name='__main__')`
  路径作为 argv 参数传递（R-33 合规，不进命令文本 / 不经 shell）；零平台层改动；`POOL_REPORT` 不碰（工具默认落库同目录）。
  - **已实测**（审计轮）：真实 bootstrap + 含中文 / 空格池库路径 + stdin 两行立即 EOF，**40/40 次返回 id=1 与 id=2 两条响应，单次约 0.17s，stderr 空**（`audit-techcard-matt.md` 一.4）。
  - `-u` 保留：一次性进程虽在退出时冲刷，但 `-u` 让 stdout 行即时落管道，避免输出缓冲拖到退出前合并，也便于未来常驻形态复用；成本可忽略。
  - B1 必测：Windows 引号 / 中文 / 空格路径 + macOS 真机 + EOF 稳定性 20 次。
- 放弃（B）：给 `platform` 新增带 env 的 spawn 入口（约 80 行平台代码 + 三平台验证）。理由：PRD v7 §9 已按卡将通道额度调到 ≤280 行（合计 3700 不动），bootstrap 方案 A 更省且已实测，不再评估 B。

---

## 5. 工具通道实现

### 5.1 客户端契约

- `class PoolToolClient`：构造注入 `ProcessRunner runner`、`PoolRuntime{pythonArgv, mcpScriptAbs}`；方法 `Result<Reply> call(const std::string& tool, Json args, TimeoutClass cls)`；`TimeoutClass = Probe | Read | Write`（探测 2s / 读 5s / 写 10s；PRD v6 §9 兜底 5/10s）。`Reply{Json data; std::string warning;}`。**串行化**：客户端维护单飞槽；读请求新到时可丢弃尚未开始的旧读请求（序号守卫），写请求不丢弃；保证同一时刻至多 1 个子进程。错误分类 + PRD §7 文案 key 映射表（纯函数）同域放本类（原 `pool_errors` 已并）。
- 解析：不依赖 `tools/list`；本模块固定 9 工具（`pool_contract.py:66-74`；`clue_fetch(need_id, status="all")` 用于详情线索分区单源）；工具发现 = 插件目录文件闭包核验（R-41）+ `initialize` 握手。
- **详情两调用**：详情加载 = `pool_trace(id, events_limit=0)` + `clue_fetch(need_id=id, status="all")`（R-13 v6 线索分区有效性唯一源）；两次调用串行（单子进程峰值 1），整次预算按组合调用实测（§12.2）。

### 5.2 启动探测序列（首次打开 / 重试时执行，结果会话内缓存）

1. **插件工具目录定位（PRD R-41：v1 只认 omp 缓存布局）**（`platform::terminal::homeDir()` 派生）：
   - 主路：读 `<home>/.omp/plugins/installed_plugins.json`，`plugins["devflow@dev-zcode-plugins"]` 取 `installPath`（多条目取 `lastUpdated` 最新）；本机实读结构与路径已核（§2#23）。
   - 回退（installed 缺失/不可解析）：列 `<home>/.omp/plugins/cache/plugins/`，取目录名匹配前缀 `dev-zcode-plugins___devflow___` 的目录集，按目录 `last_write_time` 最新者（并列取字典序最大）；**不解析版本号数字段**（省 ~20 行与对应单测）。
   - 候选目录核验 **9 个必需文件闭包**（§2#24 导入链实查）：`tools/pool_mcp.py`、`pool_contract.py`、`pool_common.py`、`pool_ops.py`、`pool_docs.py`、`pool_schema.py`、`pool_report.py`、`pool_health.py`、`pool_state.py`；缺任一 → 错误类 `ToolMissing`（PRD §7.2「插件工具缺失（含版本不匹配）」），**不得启动后才 ImportError**。其它宿主布局（claude/zcode 等）不在 v1 范围（Q-16）。
   - 插件升级后目录变化：每次探测重新解析（不持久化路径）；会话内缓存仅用至降级/重试。
2. **Python 探测（对齐官方 launcher `pool_mcp_launch.mjs:36-48` 口径）**：按 §4.3 候选序逐个用 `runner({cand..., "-c", "import sqlite3,sys;sys.exit(0 if sys.version_info>=(3,9) else 3)"}, "", "", 2000)`：
   - 退出 0 = 候选可用；`PYTHONUTF8=1` 由 bootstrap/Python 自处理（`pool_contract.py:191-196` 重配置流 UTF-8）。
   - 非零退出 / spawn 失败 = 该候选确定性失败，换下一候选（不原地重试）。
   - **超时（2s）= 单列同候选一次 4s 重试**（debt#244：高负载/冷启动别把可用解释器判死）；重试成功即采用；重试仍超时 → 记该候选「探测超时」继续下一候选（不停止后续候选）。
   - 全候选失败：至少一次超时 → `ProbeTimeout`（PRD §7.2「启动或探测超时」）；否则 → `PythonMissing`（PRD §7.2「python 缺失（≥3.9）」）。
3. **项目打开路径**：本地校验（目录存在 / `resolvePoolDb` 后 `pool.db` 存在 / 可读，失败分类见 §5.6）→ 插件目录 + python 探测 → 首个工具调用 `iteration_list()` 验证握手。精确失败归类见 §5.6 / §6.1（本地校验 / `DB_*` 走各自 §7.4 行；探测失败或首读非超时其它失败走「首次打开/恢复失败」），均留空态 + 错误条（不进 `Degraded`）；从已有项目切换失败保留原项目状态（R-10）。

### 5.3 `POOL_DB` 解析实现（PRD R-38，纯函数，单测覆盖）

```
resolvePoolDb(projectRootAbs) -> Result<Path>：
  root = projectRootAbs（绝对化 + lexically_normal）
  cfg = root/".claude"/"devflow.json"
  dir = root/"docs"/"pool"
  若 cfg 为普通文件：parse（platform/json）；失败/非对象 → dir
    取 poolDir：若为字符串且 trim 非空：
      p = trim；若 is_absolute(p) → dir = p；否则 dir = root/p
  db = dir/"pool.db"
  校验序（分类返回，供 PRD §7.4 映射）：
    !is_directory(root) → 目录不存在
    !is_regular_file(db) → 无池库文件
    打不开读（std::ifstream/权限错误）→ 无权限读取
  返回 db 绝对路径
```
- 行为对齐 `resolve_pool_dir`（`pool_common.py:49-65`）：文件不存在/坏 JSON/缺键/空串回退缺省；**库文件存在才认该项目**。
- 池库路径不进命令行文本：作为 bootstrap argv[1] 传入并写入子进程 env `POOL_DB`（不写 DevDesk 自身环境，不改 `devflow.json`）；不设 `POOL_REPORT`。
- 子进程 cwd 传空串（继承），不依赖 cwd 解析（防游离库，`pool_common.py:67-74`）。
- 归属：`resolvePoolDb` 及其分类为 `pool_project_store` 纯函数；错误分类/文案 key 为 `pool_tool_client` 纯函数（不再在 `pool_view_state` 重复）。

### 5.4 一次工具调用的完整序列

1. 生成两行 stdin（一次性写入，写完 `ProcessRunner` 关 stdin 写端）：
   - 行1：`{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05"}}`
   - 行2：`{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"<tool>","arguments":{<args>}}}`
   - 均 JSON 序列化不转义中文（platform/json）；末尾 `\n`。
2. `runner(argv, stdin, "", timeoutMs(Read=5000 / Write=10000))`，argv = `pythonArgv + ["-u", "-c", kBootstrap, absPoolDb, absPoolMcpPy]`。
   - **EOF 与 `cancel_futures` 竞态说明**：`pool_contract._serve_loop` 读到 stdin EOF 后返回，`finally` 执行 `pool.shutdown(wait=False, cancel_futures=True)`（`pool_contract.py:236-240`）。两行一次写入时 `initialize`/`tools/call` 在 EOF 前已提交到 4 工线程池（`max_workers=4`，`pool_contract.py:236-240`），审计实测 40/40 次两者均返回，`-u` 保行级即时输出；残余风险（极端负载下 tools/call 尚未开始即被 `cancel_futures` 取消、只剩 id=1）由下面协议边界归「缺 id=2 响应」错误，不重试写操作；B1 做 EOF 稳定性 20 次实测。
3. 回包解析（**协议分层边界严格定义**）：
   - **进程 / 传输层**：`runner` fail / `timedOut=true`（且 stdout 无完整 id=2 响应）/ `exitCode≠0` / stdout 空 → 进程错误（保留 `stderrText` 截断诊断）。`timedOut=true` 但 stdout 已含 id=2 完整响应 → **以响应为准**（见 §5.5 busy_timeout 竞态处置）。
   - **协议层**：按行解析 stdout（跳过非 JSON 行入诊断）；找 `id==2` 行：
     - 无 `id==2` 行（含仅有 id=1 的 EOF 竞态）→ 协议错误 → R-24 兜底原文（不重试写）。
     - `id==2` 带 `error` 对象（如 -32700 / -32601）→ 协议错误 → 兜底原文。
     - 仅 `id==1` 行带 `error` 或 `initialize` 响应缺 `serverInfo` → 工具启动失败 → 已打开项目走降级（插件工具缺失/版本不匹配类）；首开走「首次打开/恢复失败」。
     - 其他 id 的行（含 `id:null` 的 -32700）忽略并记诊断，不影响 id=2 判定。
   - **工具结果层**：`result.isError==true` → 取 `content[0].text` 文本（如 `OperationalError: ...`）；文本判据：含 `readonly database` → 只读拒绝（§5.6）；写调用含 `unable to open database file` 且本地探测读正常 → 只读拒绝；读调用含 `unable to open database file`（已打开项目）→ 池库缺失降级；其余 → R-24 原文兜底。
   - **业务层**：`result.isError==false` 但 `content` 空 / `content[0].text` 为空 / 二次 `json` 解析失败 → 协议错误（兜底原文）；解析成功：`ok==false` → 取 `code`（`DB_*` / `ITERATION_*`）优先，无 `code` 取 `error` 原文，再取 `hint`；`ok==true` → 数据 + 可选 `warning`（原文）。
4. `warning` 透传（PRD R-25/R-03）：**仅写操作成功**（`pool_add` ok）且 `warning` 非空 → 页面橙色提示条显示原文；读工具分页 `warning` 不展示（由 `has_more`/已加载 N/共 M 条承载，R-03）。
5. 清理：进程退出即回收，无常驻句柄；不重试写操作（写超时结果未知，R-32）；读调用失败可由用户点 [重试]。
6. **按 id 直达异常**：`pool_trace` 返回 `ok:false`（缺失：`error` 含「条目 N 不存在」）或 `ok:true` 但 `need.deleted==1` → 统一按 PRD §7.4「条目不存在或已删除」：`读取失败：条目 #id 不存在或已删除` + [返回]；不展示详情与关联、**不写缓存**（R-01 v6）。仅其它 ok:false 错误按 R-24 原文兜底（R-26 v6）。

### 5.5 超时分层（状态机归类修正）

| 阶段 | 超时 | 行为（PRD R-32 / §4 / §7） |
|---|---|---|
| Python 探测（首次打开 / 恢复） | 候选 2s + 同候选 4s 重试一次 | 留空态 + 页面错误条 §7.4「首次打开/恢复失败」：「无法打开 <项目名>：<原因>」+ [重试]；最近列表仍可浏览/清理；**不进 Degraded** |
| Python 探测（已打开项目刷新 / 重试） | 同上 | 工具降级错误态（清旧数据、错误条 §7.2 + [重试]），R-09 |
| 首个 `iteration_list` 读调用（首次打开 / 恢复） | 5s | 超时归「运行中读取超时」类：错误条 §7.4「读取超时，请重试」+ [重试]，保留空态（已显示为空），不判降级；`DB_*` 按 §7.4 各自行 + [重新选择]；其它**非超时**读错误按「首次打开/恢复失败」 |
| 读调用（项目已打开运行中） | 5s | 保留当前已显示内容与界面状态 + 错误条「读取超时，请重试」+ [重试] |
| 写调用（`pool_add`） | 10s | 弹窗不关、输入保留、表单顶部红条「写入超时（10 秒），结果未知」+ [刷新]；不自动重试 |
| 工具内 SQLite `busy_timeout` 5000ms 竞态（`pool_common.py:150,157`） | 写 10s > 5s；读 5s 与 5s 同值 | 写：忙等先到点返回工具错误，无竞态。读：5s 到点强杀时若 stdout 已含完整 id=2 响应，以响应为准（`database is locked` 走 R-24 原文兜底）；否则判「运行中读取超时」；WAL 下读通常不触发写锁等待 |

### 5.6 错误码 → PRD §7 文案映射（实现索引，文案以 PRD 原文为准；由 `pool_tool_client` 负责）

| 分类 / 码 | PRD §7 落点（锚点行） | 载体 | 操作 |
|---|---|---|---|
| 本地：目录不存在 | §7.4 目录不存在 | 空态错误条 / 内容区错误态 | [重新选择] |
| 本地：`pool.db` 不存在 | §7.4 无池库文件 | 同上 | [重新选择] |
| 本地：无权限读 | §7.4 无权限读取 | 同上 | [重新选择] |
| 探测：无候选通过（spawn 失败/非零/版本<3.9） | §7.2 工具降级 · python 缺失 | 首开：§7.4 首次打开/恢复失败（留空态）；已打开刷新：§7.2 错误条 + 降级空态 | [重试] |
| 探测：插件目录 / 9 文件闭包缺失（ToolMissing） | §7.2 工具降级 · 插件工具缺失（含版本不匹配）；查找路径写入日志（不新增文案） | 同上 | [重试] |
| 探测：启动或探测超时（ProbeTimeout） | §7.2 工具降级 · 启动或探测超时（首开走 §7.4 首次打开/恢复失败） | 同上（已打开时清旧数据） | [重试] |
| 已打开运行中读：`unable to open database file`（本地曾有效） | §7.2 工具降级 · 池库缺失 | 页面错误条 + 列表错误空态（降级） | [重试] |
| 业务码 `DB_NOT_INITIALIZED` | §7.4 `DB_NOT_INITIALIZED` 行 | 项目 / 内容区错误态 | [重新选择] |
| 业务码 `DB_VERSION_MISMATCH` | §7.4 `DB_VERSION_MISMATCH` 行 | 同上 | [重新选择] |
| 业务码 `DB_TOO_OLD` | §7.4 `DB_TOO_OLD` 行 | 同上 | [重新选择] |
| 业务码 `DB_NEWER_THAN_PLUGIN` | §7.4 `DB_NEWER_THAN_PLUGIN` 行 | 同上 | [重新选择] |
| 运行中读超时（5s；含首开首个 `iteration_list` 超时） | §7.4 运行中读取超时 | 页面错误条（已打开保留内容；首开留空态） | [重试] |
| 写超时（10s） | §7.3 写入超时（10 秒） | 表单顶部红条（保留输入） | [刷新] |
| 写 `isError` 文本含 `readonly database` | §7.3 只读拒绝 | 表单 / 页面错误条（不重试） | 无（可关） |
| 写 `isError` 文本含 `unable to open database file` 且本地探测读正常 | §7.3 只读拒绝（只读库/无写权限两种形态） | 同上 | 无（可关） |
| `ITERATION_REQUIRED` | §7.1 `ITERATION_REQUIRED` | 表单顶部红条 | [刷新迭代] |
| `ITERATION_EXPIRED` | §7.1 `ITERATION_EXPIRED`（迭代名与结束日取自 `iteration_list().current` 的 `name/end_at`） | 表单顶部红条 | [刷新迭代] |
| 切换失败 | §7.4 切换失败（含目标项目名与原因；保留原项目；不更新 lastProjectPath） | 页面错误条 | [重试] [取消] |
| 首次打开 / 恢复失败（探测失败、首读非 DB 且**非超时**错误等） | §7.4 首次打开/恢复失败（「无法打开 <项目名>：<原因>」，留空态） | 页面错误条 | [重试] |
| 刷新失败（已打开、非探测失败） | §7.4 刷新失败 | 页面错误条（保留内容） | [重试] |
| 条目不存在或已删除（按 id 直达：缺失 / `need.deleted==1`） | §7.4 条目不存在或已删除 | 右栏错误态（不展示详情/关联、不写缓存） | [返回] |
| 其它业务 / 读错误 | §7.4 列表/详情其它读错误（R-24 兜底原文） | 内容区错误态 / 错误条 | [重试] |
| 其它写错误（含非法枚举；UI 硬编码分段不产生，若出现归此兜底） | §7.1 兜底行（R-24 原文） | 表单顶部红条 | 无（可关） |

文案单源：`pool_tool_client` 只放 key → PRD 行锚点表 + 读取用的 key，不把 PRD 文案复制成第二份可漂移文本；主句 / 引导 / 操作以 PRD §7 原文为准（code-reviewer 逐条比对）。**枚举被拒死行已按 PRD v6 §7.3 删除**（非法枚举并入兜底原文）。

---

## 6. 状态管理

### 6.1 页面状态机

| 状态 | 进入条件 | 内容 | 出口 |
|---|---|---|---|
| `Empty` | 无当前项目（首次 / 恢复失败回空态） | 空态说明 + 「选择项目」+ 最近项目列表（若有；失效项标不可用）；不画三行头（设计 §1.6） | 选目录成功 → `ProjectLoading` |
| `ProjectLoading` | 选目录 / 切换 / 重试 | 读取中；首次：空态块内「正在校验项目…」覆盖加载；切换：保留原项目名 + 「正在切换到 <目标>…」，L/R 覆盖加载态、不可点旧内容 | **首次打开 / 恢复**：成功 → `Ready`；本地校验（目录不存在 / 无池库文件 / 无权限读取）或 `DB_*` → 回 `Empty` + 对应 §7.4 错误条（[重新选择]）；探测失败或首读非超时其它失败 → 回 `Empty` + 「无法打开 <项目名>：<原因>」+ [重试]（§7.4 首次打开/恢复失败）；首个读超时 → 回 `Empty` + 「读取超时，请重试」+ [重试]。**均不进 `Degraded`**。**已打开切换**：成功 → `Ready`（重置）；失败 → 回 `Ready` 保留原项目全部状态 + §7.4 切换失败错误条 + [重试] [取消] |
| `Ready` | 当前项目读取成功 | 三行头 + L/R；运行中读错误 / 超时不改变状态，只加错误条（保留内容）；刷新中保持旧内容 + 顶部指示 | 刷新 / 重进页面重读；切换 → `ProjectLoading`；刷新/重试时探测失败（python 缺失 / 插件工具缺失 / 启动或探测超时）或运行中读池库缺失（`unable to open database file`）→ `Degraded` |
| `Degraded` | **仅在 `Ready` 已打开项目**遇 python 缺失 / 插件工具缺失 / 池库缺失 / 启动或探测超时（PRD R-09） | 保留项目名与路径；L/R 清空为错误空态（不展示旧数据 / 缓存）；错误条 §7.2 + [重试]；筛选 / 检索 / 刷新禁用；新增禁用 + 悬停原因；最近项目弹层仍可用（本地 JSON） | [重试] 成功 → `ProjectLoading` → `Ready`；切项目按 `ProjectLoading` 规则；**首次打开绝不进入本态** |

纯逻辑由 `pool_view_state` 持有，UI 只读状态渲染；写操作不改变页面状态（表单内闭环）。**R-06 本地类标记**：目录缺失 / 无池库文件 / 无权限读取 / `DB_*` 失败 → 已有最近行本会话标「不可用」（不落盘）；未成功不写 recent/last；工具不可用 / 读超时 / 瞬时故障不落行标记（PRD v6 R-06）。

### 6.2 列表分页与筛选状态（三视图各自独立保留）

- 字段：`viewKind(Entries|Docs|Clues)`；`filters`（条目：pool / showAllStatus / iteration / priority / owner；文档：type / attached；线索：domain / includeStale）；`keyword`；`rows`；`total`；`page`；`hasMore`；`nextPage`；`loading`；`loadingMore`；`error`；`scrollOffset`；`selectedId`。
- 默认视图（PRD R-02）：`pool_search(keyword="", page=1, page_size=10, iteration="all", status=None)`；`showAllStatus=true` → `status="all"`；选了 pool / priority / owner 任一项 → `pool_fetch`（`iteration` 传迭代名或 `"all"`，`keyword` 传值），排序标签切「排序：优先级→编号」，否则 `pool_search`「排序：编号升序」。`owner` 精确匹配，占位「负责人·精确」。
- 分页：`page_size=10`；「加载更多」用回包 `next_page`（无则 `page+1`）请求同条件下一页并 append；`has_more=false` →「已全部加载（共 M 条）」；`已加载 N / 共 M 条`；加载更多中已加载行可点；失败 L2 显示错误 + [重试] 且保留已加载行。**读工具分页 `warning` 不展示**（分页语义由 `has_more`/已加载 N/共 M 条承载，PRD v6 R-03）。
- **筛选变化**（除关键词：池种 / 状态 / 显示全部状态 / 迭代 / 优先级 / 负责人 / 文档类型或关联 / 线索领域或失效）：重置 `page=1`、`rows` 清空、`scrollOffset=0`、清空选中与详情，按新条件重读并显示加载态（设计 §5.3-3）。（负责人输入框 300ms 防抖/回车触发，属筛选变化。）
- **检索词变化**：只重置 `page=1`、`scrollOffset=0`；**保留旧行（可读不可点）+ L0「读取中…」，不闪空**；新结果按 `requestSeq` 到达后整体替换（§6.4、设计 §3.2/§5.4-3）；清空关键词立即恢复未检索列表（不发空词请求）。
- 文档 / 线索：一次全量，无分页按钮；文档类型走 `doc_list(type)` 重读，关联走本地 `need_id` 判；线索领域走 `clue_fetch(domain, status)`，`includeStale` 开关切 `status="current"/"all"`（all 时 L0 排序「排序：创建顺序」）。
- 切页签保留各自筛选 / 检索 / 滚动 / 选中（设计 §5.6-10）；切换项目成功全部重置为默认视图（R-10）。

### 6.3 详情 30 秒缓存与失效条件（PRD R-36 唯一规则）

- `DetailCache`：`std::unordered_map<int /*needId*/, Cached{Json trace; Json clueRowsAll; int64_t fetchedAtMs; int64_t lastUsedMs}>`，仅内存；**上限 ≤8 条**；**过期看 `fetchedAtMs`（30s 固定、不随命中滑动）**：取用时 `nowMs - fetchedAtMs <= 30000` 才复用，否则重取；**LRU 淘汰看 `lastUsedMs`**（超限先淘汰最久未用再插入）；命中（复用）只刷新 `lastUsedMs`、**不延长过期**；写入/重取同时置 `fetchedAtMs = lastUsedMs = nowMs`（纯函数，注入单调时钟）。
- **一次详情加载 = 两次读调用**：`pool_trace(id, events_limit=0)` + `clue_fetch(need_id=id, status="all")`（PRD R-13：线索分区徽章与有效性唯一源；`clue_fetch` 行的 `is_current` 直接决定有效/失效与徽章计数；不再本地复刻判据）。任一调用失败 → 不写缓存、按错误分类展示（§5.6）。
- **按 id 直达异常**：`pool_trace` 缺失（ok:false「条目 N 不存在」）或 `need.deleted==1` → §7.4「条目不存在或已删除」右栏错误态 + [返回]，**不写缓存**（PRD R-01）。
- 失效（立即清空整张缓存并重取）：`A 刷新`按钮、切换项目成功、写成功（`pool_add` ok）、离开页面再进入（`onPageEnter` 按「进入页面重新读取」）、超过 30 秒（惰性判定）；硬刷新时同时重读 `iteration_list()` 与当前列表。
- 文档 / 线索子详情不缓存（点击即 `doc_get`；线索详情用 `pool_trace` 返回的线索行）。被取代线索跳转两路：目标 id 在本次 `clue_fetch(need_id, status="all")` 返回集内 → **集内直接切换**（不额外调用）；不在集内（如跨 need 关联）→ **`clue_fetch(subject=<被取代行自身的 subject>, status="all")`** 取目标行——入参必须取**被取代行自身**的 `subject`（目标不在集内时无法得知目标行的 subject，不能用目标的；取代要求同主题约束 `pool_docs.py:414-418`；`clue_fetch` 无 `id` 参，只有 `domain/need_id/keyword/subject/status`，`pool_docs.py:468-470`）。**subject 路取不到目标**（返回 ok:true 空 rows 等）→ 该「已被 #N 取代」**链接降级为纯文本 `#id`（不可点）**，不造错误态、不额外调用（`clue_fetch` 空结果无错误原文可透出）。
- 详情请求失败 / 超时不写入缓存；保留 R0 行字段与错误态（设计 §5.5-9）。

### 6.4 检索防抖与旧响应丢弃（PRD R-19）

- 300ms（PRD 允许 250–400，设计 §10 固定 300）；回车立即触发；清空立即回到正常列表（不发全文检索）。
- 实现复用 `module_todo/todo_module.cpp:415-465` 模式：防抖线程 1 条（`steady_clock` 单调钟 + condition_variable deadline，到点 `::core::platform::requestUiUpdate()` 强制一帧）；`compose` 首步 `advanceDebounce()` 到点发请求；`pendingDeadline=0` 即取消。代码注释记：`shortcut: 防抖唤醒线程第二份实现（todo 同构），第三处出现时提取到 core/platform 定时器 helper`。
- 旧响应丢弃：每次发起请求自增 `requestSeq`；回包仅当 `seq == 当前该视图 seq` 才写入（文档 / 线索检索同规则）；不阻塞输入；请求在飞期间按 §6.2 保留旧行可读不可点（不闪空），新结果到达才整体替换。
- 三视图检索配方（PRD §6.6/R-18）：条目 → `pool_search(keyword)`, 选了筛选走 `pool_fetch(keyword)`；文档 → `doc_search(keyword)` 一次全量（类型/关联本地筛）；线索 → `pool_search(keyword, attachments=true)` 取 `.clues`（领域/失效本地筛），关键词为空改 `clue_fetch`。无结果空态含关键词 / 条件回显 + 清空入口（R-21）。

### 6.5 最近项目存储（数据根 `pool_manager.json`）

- 路径：`core::paths::appDataDir() / "pool_manager.json"`（测试经 `DEVDESK_DATA_ROOT` 隔离）；JSON `{"lastProjectPath":"<绝对路径>","recentProjects":["..."]}`。
- 写入时机：只有选择 / 切换**读取成功**后写：`lastProjectPath=新路径`；`recentProjects` 前插新路径（已存在则移到最前），上限 8（LRU 淘汰末尾），路径比较键 = `lexically_normal().generic_string()` 折叠小写（去重，保留原始显示路径）；格式化一次落盘。
- 清理失效项：弹层底部「清理失效项（N）」→ 删除所有本地探测不可用的行与 `DB_*` 会话标记行，以及首次打开/切换时按 R-06 标失效的本地类行；若被删的是 `lastProjectPath` 则置空；轻提示「已清理 N 个失效项目」。
- 失效探测：弹层打开立即用缓存行渲染，随后逐行本地探测（目录存在 + `resolvePoolDb` 的 `pool.db` 存在）；**本地类失败 = 目录缺失 / 无池库文件 / 无权限读取（目录或池库存在但不可读）+ `DB_*`**：首次打开、恢复或切换失败后对已有最近行本会话标「不可用」（不落盘，下次打开按本地探测重判）；工具不可用 / 启动或探测超时 / 读超时等瞬时 / 工具侧故障只出错误条，不落行标记（PRD v6 R-06）。未成功打开不写 recent / last。
- 损坏 / 缺字段 / 字段类型不符 → 回退空记忆（不视为错误，参照 `git_repo_store`）；写失败记日志不阻断（最佳努力）。
- 应用重启恢复：首次 `onPageEnter` 读 `lastProjectPath`；本地有效 → 走打开流程（`ProjectLoading`）；本地校验失败 → 回 `Empty`（有最近项目）+ 对应 §7.4 错误条 + 该行标「不可用」；工具探测失败 → 回 `Empty` + §7.4「首次打开/恢复失败」+ [重试]（非本地类不标行）；均不更新 `lastProjectPath`。

---

## 7. UI 实现要点

1. **布局公式**（纯函数，归 `pool_view_state`，§4.1；无 UI 单测）：`pageW = 窗宽 − 侧栏宽(200/72)`；`round8(x)` 取最近 8 倍数（中点向上）；`listW=clamp(360, round8(pageW*0.32), 480)`；`detailW=pageW−listW−1`；`searchW=clamp(200,round8(pageW*0.22),320)`；`iterW=clamp(176,round8(pageW*0.22),260)`；`ownerW=clamp(88,round8(pageW*0.10),120)`；`dialogW=clamp(480,round8(窗宽*0.5),760)`；`contentH=窗高−48−44−40`；`R0=72+24T+24A`（T 1–2 行标题、A 2–5 属性行）。最小窗 1000×640。全尺寸按设计稿 §7.2/§7.3 五档取值单测锁死。
2. **`virtualList` 自绘行**（EUI-NEO `virtuallist.h:32-56`）：`itemCount=rows.size()`、`rowHeight` 按当前视图/态固定：条目 64 / 文档 64（检索态 80）/ 线索 96；切换检索态即切换行高并钳制 offset；每行在 builder 回调内用绝对定位矩形 + 文本绘制（标题单行尾截断、悬停全文；详情标题最多 2 行 + 省略号 + 悬停全文）；行命中区整行点击选中，悬停 `hover` / 选中 `active` + 左 2px `primary`；条目行左缘 3px 优先级色条；`offset` 绑定 `Signal<float>`，三视图各持一个偏移。
3. **五分区折叠**：状态 `expandedMask`（bit0 缺陷 / bit1 文档 / bit2 线索 / bit3 验收证据 / bit4 事件时间线），默认仅事件展开，切条目恢复默认；展开/收起按 0 ↔ `min(内容实测高, 240)` 切高度 + 200ms 缓出（由时间推进重算高度，不建新线程）、展开体超 240 内部滚动；分区头 h36 整行可点；分区空态「暂无缺陷/文档/线索/验收证据/事件」+ 徽章 0。
4. **徽章与 token**：全部取 `core::current().colors`（`theme.h:17-40,110-140`）；软底 = 对应色 α 12%（浅）/18%（深，`isDark`）；徽章文字用 `*Text` 槽（`primaryText` / `errorText` / `warningText` / `successText` / `textPrimary`/`textSecondary`），无文字槽的 `info/purple/pink` 文字用 `textPrimary`/`textSecondary`、图标用原色；无表外裸色、无渐变；字号经 `scaled()` / `scaledText()`（`theme.h:146-157`）。
5. **状态徽章 / 池种徽章 / 优先级 / 计数徽章**：8 种状态原文（`在池`…`拒绝`）配色按设计 §4.1；4 池种（`need/bug/debt/temp` → 需求/缺陷/待办/临时）按 §4.2；P0–P3 按 §4.3；计数徽章 0 时灰底 `textTertiary` + `hover`。
6. **项目切换弹层**：自绘浮层（参照 `terminal_dir_menu`，EUI 嵌套弹层 z 序逃逸 + `openUp`）：宽 `min(320, pageW−24)`，行 48 两行、上限 8 行 + 底行 36 + 内边距 6；不可用行文字 `textTertiary` + 徽章「不可用」、整行不可点、无行内提示；底行「浏览目录…」+「清理失效项（N）」；点外部 / Esc / 选可用行自动关闭。
7. **`dialog` 新增表单**：宽度 `dialogW`，高度随内容上限 90% 窗高，遮罩黑 35% 不可点关闭；字段序：①池种分段四选（无默认）②标题输入 ③优先级分段 P0–P3（无默认）④负责人输入（临时池可选，说明「留空时工具记为 temp」）⑤详情多行（120–200 内滚）；顶部迭代说明条按 `iteration_list().current`（`state=="当前"` 绿条显示名；`null` / `"已过期"` 橙条，过期带名与结束日）；顶部红条（单条、可关、再提交按新结果）；底部取消 / 提交（提交中全禁 + 环形指示器）；不提供状态/阶段/阻塞原因/缺陷/验收证据字段。
8. **下拉与页签**：筛选用 EUI `dropdown`（items/selected/open/itemHeight/onChange；下方不足 `openUp`）；视图页签用 `tabs`；池种 / 优先级表单用 `segmented`；「显示全部状态」「显示已失效」用 `switch`。
9. **`toast` 单实例**：只用于成功 / 清理完成（如「已新增 #42」「已清理 N 个失效项目」）；淡入 150ms → 停 1.5s → 淡出 150ms，新提示替换旧时直接换文案不重播入场、不排队；错误与警告一律走错误条 / 橙色提示条，不进 toast。
10. **错误条 / 提示条**：通宽 h44（含副行 h60），出现 / 消失 120ms 淡入淡出（高度 0 → 44/60）；同位置同时只一条、新条替换旧条；红软底错误 / 橙软底警告；可关（阻断类不可关）；[重试] / [取消] / [重新选择] / [刷新迭代] 为次按钮 h28。
11. **输入焦点陷阱**：`requestFocus("<id>.hit")` 打开弹窗落池种分段、首错落错字段；不做 Tab 循环（EUI 未实现）；关闭弹窗主动清焦点；输入框固定高度不被裁切（防吃滚轮）；IME 由 EUI input 承载。
12. **悬停全文**：统一 600ms 延迟、移出消失；列表标题 ≤5 行、详情标题 ≤6 行、线索事实 ≤8 行、文档摘要 ≤4 行，超出再尾截断（用 EUI tooltip 或自绘浮层）。
13. **Markdown 正文**：复用 EUI `markdown` 组件完整渲染，R1 单内滚；78KB 渲染耗时列入必测（§12），超标按 PRD §9 注「改按需 / 懒渲染并重排预算」（预案：按段落块懒渲染，滚动到视口再布局）。
14. **事件时间线**：返回 `time,id` 升序 → 界面按 `id` 倒序渲染；行含时间、类型徽章（状态 / 进展 / 缺陷）、`from → to`（有值才显示）、文字换行不截断（行高 44 + 每行 +20）；徽章 = `events_total`；无截断提示 / 「加载全部」按钮。
15. **动效（对齐设计 §8）**：按压 100ms 缓出缩 0.96 / 松手 160ms 弹性回弹（列表行 0.98）；悬停 100ms 线性；页签/选中 120ms 缓出；折叠与箭头 200ms 缓出（先快后收）；弹窗出现 150ms 淡入 / 关闭 120ms 淡出；项目切换弹层 120ms；轻提示淡入 150ms → 停 1.5s → 淡出 150ms；错误条 120ms；切换覆盖加载态 120ms 淡入/还原；环形指示器 800ms 线性，持续不足 300ms 不显示、完成即收起；主题色切换 150ms；系统减弱动效时关缩放只留颜色反馈。由 `steady_clock` 时间驱动（同 todo 模式），不依赖 onFrame dt。
16. **滚动模型**：外壳不滚；L1 虚拟列表内滚；R1 单一内滚；分区体内滚（上限 240）；滚动条宽 8。

---

## 8. 六字段（F-01 ~ F-11）

> POC 结论口径：本轮**未实跑新 POC**（只读静态核验，无代码改动）；表中「已核」= 上游 recon 实测或本轮源码实读；需实测项列 §12/§13。

| F-ID | 方案与参照 | 涉及文件（含另一平台） | POC 结论 | 取舍 | 风险未验证项 |
|---|---|---|---|---|---|
| F-01 选择项目与识别池库 | 路径解析序按 `pool_common.py:49-65` 同口径（§5.3）；选择目录用现有系统目录选择能力（参照 git 模块选目录）；成功后注入绝对 `POOL_DB` + 首次 `iteration_list()` 握手；插件发现只认 omp 布局 + 9 文件闭包（R-41/§5.2）；本地 / DB_* / 探测 / 首读错误走 §5.6 映射，**首开/恢复失败留空态 + §7.4 错误条，不进 Degraded** | `pool_project_store`、`pool_tool_client`、`pool_overlays`、`pool_platform_win/macos.cpp`、`pool_page` | 已核：解析序与导入闭包锚点；**审计实测 bootstrap 中文+空格 40/40 回包≈0.17s**；未实跑完整打开用例 | 不做只读直连（R-30）；不做目录内自动寻库（仅 R-38 序）；不改 devflow.json；其它宿主布局 v1 不做（Q-16） | Windows 引号 / macOS 真机 / EOF 20 次稳定性首批实测；9 文件闭包随插件升级需回归 |
| F-02 最近项目与快速切换 | `pool_manager.json` 仿 `git_repo_store.h:24-45`（≤8、新→旧、lexically_normal 折叠去重、坏文件回退）；弹层本地探测 + 本地类（目录缺失/无池库/无权限）+ `DB_*` 会话标记（不落盘）；切换成功才写文件并重置视图；失败保留原项目状态 + 错误条目标名 | `pool_project_store.h/.cpp`、`pool_overlays`（弹层）、`pool_view_state`（切换提交策略）、`pool_page` | 已核：git 存储模式与弹层参照；未实跑 | v1 不做右键 / 复制路径（PRD Q-15）；弹层无探测中指示器；未成功不写 recent/last | 无权限判定跨平台（`access`/open 失败两形态）；`PageId` 插位连带测试 |
| F-03 条目列表可视化 | `pool_search`/`pool_fetch` 配方按 PRD §6.6；五筛全走工具参数，无本地筛；`virtualList` 自绘条目行 64 高三行（8 字段）；L0 明示排序；枚举原文显示 | `pool_list_view`、`pool_view_state`（查询配方）、`pool_tool_client` | 已核：`virtuallist.h:32-56` 能力与工具回包字段；未实跑 | 不做 dataTable（EUI 无）；不做条目本地筛 | 行绘制性能与悬停 tooltip 命中；`pool_fetch` 零过滤拒绝须靠配方单测兜住 |
| F-04 分页与加载更多 | 每页 10；`has_more`/`next_page` 驱动 L2；append 保留筛选与检索；已全部加载提示；文档 / 线索全量无 L2；**读工具分页 warning 不展示**（R-03 v6） | `pool_view_state.h/.cpp`（分页状态机）、`pool_list_view`、`pool_tool_client` | 已核：`pool_ops.py:149-155,205-218` 回包；未实跑 | 不做滚动自动加载（PRD 明确按钮）；读 warning 不展示（已回流 R-03） | 末页 `next_page` 缺省策略；加载更多与选中详情并发（由串行通道 + 序号守卫兜住） |
| F-05 详情查看 | 点击行：R0 即时用行字段填充、R1 加载；**`pool_trace(id, events_limit=0)` + `clue_fetch(need_id=id, status="all")` 两次读调用**（R-13 v6）；事件 id 倒序；30s 缓存 ≤8 条 LRU（§6.3）；缺失/已删按 §7.4 条目不存在或已删除 + [返回]、不写缓存；标题 2 行截断悬停、正文全文 R1 内滚 | `pool_detail_view`、`pool_view_state`（缓存/排序）、`pool_tool_client` | 已核：`pool_ops.py:701-745`；未实跑详情两调用整次成本 | 缓存仅条目详情（PRD R-36），文档正文不缓存；不做事件截断分支；不本地复刻线索判据 | 详情两调用组合耗时是否 ≤400ms（§12.2 必测）；大事件条目（1475 events）成本与渲染 |
| F-06 文档与线索浏览 | 文档 `doc_list`/`doc_search` 一次全量 + `doc_get` 当前版正文 Markdown；线索 `clue_fetch` 有效面 / `all`（带 `is_current`）+ `pool_search(attachments=true).clues` 全文；类型 / 关联 / 领域 / 失效本地筛（R-20 豁免）；关联条目 `#id` 按 id `pool_trace` 直达（缺失/已删按 R-01） | `pool_view_state`（视图/本地筛）、`pool_list_view`、`pool_detail_view`（Markdown）、`pool_tool_client` | 已核：`pool_docs.py:294-345,468-507`、`pool_ops.py:478-530`；未实跑 | 不做历史版本回看；不做线索反向「取代了 #M」；线索全文不用 `clue_fetch(keyword)` 当全文 | 78KB Markdown 渲染耗时（§12 必测）；线索取代者不在 `clue_fetch(need_id,status="all")` 返回集时改 `clue_fetch(subject=<被取代行自身 subject>, status="all")` 取（无 id 参），取不到则链接降级纯文本 `#id` 不可点 |
| F-07 关联展示 | 五个折叠分区 + 计数徽章；默认仅事件展开；`bugs/acceptance` 按 `deleted` 过滤；`docs` 工具已滤；**`clues` 分区徽章与有效性唯一源 = `clue_fetch(need_id,status="all")` 的 `is_current`**（R-13 v6，零本地复刻）；点击文档 / 线索分区内切换 + 返回条；按 id 直达缺失/已删走 §7.4「条目不存在或已删除」 | `pool_detail_view.h/.cpp`、`pool_view_state`（过滤/计数）、`pool_tool_client` | 已核：`pool_ops.py:701-745`、`pool_docs.py:468-507`；未实跑 | 不做关系图 / 树；反向取代不做；不本地复刻插件有效性判据 | 事件文字换行高度估算；`clue_fetch(need_id,status="all")` 大关联量返回体量实测 |
| F-08 检索 | 三视图配方（§6.4）；300ms 防抖（todo 唤醒线程参照 + shortcut 注）+ 回车立即；`requestSeq` 丢弃旧响应；文档 / 线索本地筛；无结果回显 + 清空 | `pool_view_state`（防抖/序号）、`pool_page`（唤醒线程）、`pool_list_view`（空态）、`pool_tool_client` | 已核：todo 防抖模式 `todo_module.cpp:415-465`；未实跑 | 选 300ms（PRD 250–400 内）；文档 / 线索全量本地筛无范围说明（主会话裁决 #15） | 空闲期出帧延迟（已用唤醒线程规避）；大库检索整次成本（§12 必测） |
| F-09 新增条目 | `dialog` 表单五字段；本地前置校验四项；`pool_add` 不传 iteration、不传 allow_expired；成功关弹窗 + 轻提示 + 失效缓存 + 重读当前视图 + 用返回 id `pool_trace` 直接打开详情；成功写 warning 橙色提示条原文；失败保留输入 + 表单顶部红条 | `pool_overlays`（表单）、`pool_view_state`（校验）、`pool_tool_client`、`pool_page` | 已核：`pool_ops.py:95-131`；未实跑写含副作用 | 不拦重复标题（Q-07）；不做草稿 / 自动保存；新增后不翻页定位（R-26） | 大库首次写含报告生成耗时（§12 必测）；写超时结果未知提示 |
| F-10 迭代门 | 表单不传迭代名；说明条按 `iteration_list().current` 三态（`current` 含 `name/start_at/end_at/state/counts`，无则 `null`，§2#25 已静态定论）；仅映射 `ITERATION_REQUIRED`/`ITERATION_EXPIRED`（名与结束日取 `current.name/end_at`）+ R-24 兜底原文；无自动建「临时」迭代；[刷新迭代] 重读 `iteration_list()` | `pool_tool_client`（含映射）、`pool_overlays`（说明条 / 红条） | 已核：`pool_common.py:263-304`、`pool_ops.py:53-60`；未实跑 | 不提供 allow_expired 选项、不改选历史迭代（PRD R-29） | 无（来源已静态定论）；映射两码走集成实测 |
| F-11 状态与异常 | `pool_view_state` 页面状态机（§6.1）：首开/恢复失败留空态 + §7.4 错误条（不进 Degraded）；仅 `Ready` 已打开后探测失败/池库缺失进 `Degraded`；运行中读超时保留内容；写超时保留表单；本地类标最近行（会话内）；双平台路径显示 | `pool_view_state`、`pool_tool_client`、`pool_page`、`pool_overlays`、`pool_platform_win/macos.cpp` | 已核：错误码与载荷结构（`pool_common.py:101-135,290-304`）；未实跑降级真机触发 | 不保留旧数据伪装成功（R-09）；降级只留本地最近项目可用 | 四类降级真机触发；`isError` 文本判只读/池库缺失的脆弱性（§10 #9 已定） |

F-12 ~ F-17：v1 全部不做（PRD §2.2 已批 Q-01），本方案不提供任何入口或代码分支（R-37）。

---

## 9. 规则 → 方案对齐矩阵（R-01 ~ R-41 全集，7 列）

> 「测试」取值域：单测 / 集成 / 手工验收 / qa-tester 去向（probe = UI probe 可自动化项）。

| R-ID | 规则原句 | 所属 F-ID | 方案点 | 涉及文件 | 验收要点 | 测试 |
|---|---|---|---|---|---|---|
| R-01 | 列表、计数、详情、关联分区只展示未删除数据：needs/docs/bugs/acceptance/iterations 过滤 `deleted=0`（`pool_trace` 的 bugs/acceptance 子行会带回已删行，界面按 `deleted` 字段自行滤掉），clues 用状态判别；已删除行不进任何计数。按 id 直达 `pool_trace` 返回已删（deleted=1）或缺失时，不展示详情与关联、不写缓存，右栏错误态按 §7.4「条目不存在或已删除」+ [返回]。 | F-03,F-06,F-07 | `pool_view_state` 投影层：列表行过滤 `deleted==1`；trace 的 bugs/acceptance 过滤 `deleted`；docs 工具已滤再兜底；clues 状态由 `clue_fetch(need_id,status="all")` 的 `is_current` 判定（R-13）；计数基于过滤后集合。按 id 直达：`pool_trace` 缺失（ok:false 含「条目 N 不存在」）或 `need.deleted==1` 统一走 §7.4 条目不存在或已删除（§5.4-6），不写缓存 | `pool_view_state`、`pool_detail_view`、`pool_list_view`、`pool_tool_client` | 已删行不出现在行 / 分区 / 徽章；直达已删/缺失走专用错误态 + [返回]、无缓存 | 单测（过滤与计数）+ 集成（含 deleted 夹具 + 直达已删） |
| R-02 | 默认视图 = 全部池种 + 全部迭代 + 排除终态（关闭、拒绝）；工具落点为 `pool_search(keyword="", iteration="all", status=None)`（status 缺省时工具排除终态，`pool_common.py:315-336`）；用户切「显示全部状态」传 `status="all"`；列表头明示排序为工具返回序（本条为编号升序）。 | F-03 | 初始 filters：pool=全部、iteration="all"、showAllStatus=false（status=None）；开关 → status="all"；L0 标签「排序：编号升序」 | `pool_view_state`、`pool_tool_client`、`pool_list_view` | 首屏调用参数与开关语义一致、排序标签正确 | 单测（配方选择）+ 集成 |
| R-03 | 条目视图每页最多 10 条（工具分页上限），底部「加载更多」用 `has_more`/`next_page` 追加；全部取完显示「已全部加载」；「加载更多」后已选筛选与检索词继续生效；文档/线索视图一次全量、无分页。读工具返回的分页 `warning` 不展示（分页语义由 `has_more`/已加载 N/共 M 条承载）。 | F-04,F-06 | 分页状态机（§6.2）：page_size=10、next_page 追加、保留 filters/keyword、has_more=false → 已全部加载；docs/clues 不渲染 L2；读回包 `warning` 丢弃不展示 | `pool_view_state`、`pool_list_view`、`pool_tool_client` | 追加不丢条件、末尾提示、docs/clues 无分页、读 warning 不出现 | 单测（分页状态机）+ 集成 |
| R-04 | 超长字段展示：列表标题单行截断+悬停全文；详情标题最多 2 行、尾截断加省略号+悬停全文（主会话已批口径）；detail 在详情全文可滚动不截断；文档正文完整渲染可滚动；线索事实列表内摘要、可展开全文/右栏全文。 | F-03,F-05,F-06 | 列表行单行截断 + tooltip；R0 标题 2 行 + tooltip；R1 detail 全文内滚；Markdown 全量渲染；线索 2 行摘要 + hover 全文 + 右栏全文 | `pool_list_view`、`pool_detail_view`、`pool_overlays`（tooltip） | 截断与悬停全文、全文可滚、不截断 detail | qa-tester 去向（手工验收 + probe 行高/布局） |
| R-05 | 空态分三种且文案不同：项目无任何条目、筛选/检索无结果（给清空入口）、关联分区无子记录；三者不得混用同一句文案。 | F-03,F-07,F-08 | 空态枚举 `EmptyProject / EmptyFiltered / EmptyPartition`（各绑定 PRD §4 不同文案 key）；前两者在 L 区，第三者分区内 | `pool_view_state`、`pool_list_view`、`pool_detail_view` | 三态文案/入口互不混用 | 单测（枚举与文案 key）+ 手工验收 |
| R-06 | 最近项目每次打开选择器时探测路径与池库是否可用；失效项标「不可用」、整行不可点击、无行内提示，清理走底部批量入口；可用项新→旧最多 8 条、路径规范化去重。切换失败保留旧项目全部界面状态，错误条写明失败的目标项目名；本地类=目录缺失/无池库文件/无权限读取（目录或池库存在但不可读）+ `DB_*` 才把目标行本会话标「不可用」（不落盘，与本地探测口径一致），工具不可用/运行中超时等瞬时故障只出错误条、不落行标记；未成功不写 recent/last。 | F-02 | 弹层打开逐行本地探测；失效行样式/不可点；底行批量清理；≤8 新→旧规范化去重；本地类（目录缺失/无池库/无权限读/`DB_*`）标失效（会话内不落盘）、瞬时仅错误条；保留旧状态；未成功不写 recent/last（§6.5） | `pool_project_store`、`pool_overlays`、`pool_view_state`、`pool_page` | 探测、清理、标记范围、切换失败保留、失败不写文件 | 单测（探测分类/清理/去重）+ 集成 + 手工验收 |
| R-07 | 池库错误按确定码提示且不自动迁移/写入/展示半截列表：`DB_NOT_INITIALIZED`（库文件存在但未初始化）、`DB_VERSION_MISMATCH`（v1 需升级）、`DB_TOO_OLD`、`DB_NEWER_THAN_PLUGIN`（需升级插件）；池库文件不存在则提示未初始化。 | F-01,F-11 | `pool_tool_client` 码→§7.4 四行；失败即停读、清空列表、无迁移按钮；pool.db 缺失→无池库文件文案 | `pool_tool_client`、`pool_view_state`、`pool_page` | 四码各显对应文案、无迁移入口、无半截列表 | 单测（映射全表）+ 集成（四类夹具库） |
| R-08 | 池种、状态、优先级、阶段等枚举一律原样显示工具返回值，不新增别名或合并值。 | F-03,F-05 | 显示层透传枚举原文；池种徽章仅做中文标签映射（需求/缺陷/待办/临时，PRD §5.3 指定），状态/优先级/文档类型原样 | `pool_list_view`、`pool_detail_view` | 无自造别名/缩写 | 单测（显示映射）+ 手工验收 |
| R-09 | 工具/python 不可用时进入降级错误态：页面级错误条按四类原因（python 缺失 / 插件工具缺失 / 池库缺失 / 工具启动或探测超时）写明并给重试；列表区错误空态（清空旧数据）；新增按钮禁用并悬停说明原因；最近项目列表仍可浏览与切换（本地 JSON 不依赖工具）；不缓存旧数据、不静默假成功；不直连库等通道禁令见 R-30（主会话裁决 #2）。 | F-11 | `pool_page` `Degraded` 状态；探测分类四类；L/R 清空；新增禁用 + tooltip；最近项目弹层可用；错误条 [重试] | `pool_page`、`pool_tool_client`、`pool_overlays` | 四类原因各自触发；清空旧数据；最近项目可用 | 单测（分类）+ 集成（假 runner/无 python）+ 手工验收 |
| R-10 | 只有切换项目读取成功才更新当前项目、`lastProjectPath` 与最近列表，并重置检索/筛选/选中；切换失败不改当前项目与 `lastProjectPath`，保留旧项目全部界面状态。 | F-02 | 切换流程：先读新项目（`iteration_list`）成功 → 提交状态、写 store、重置视图；失败 → 回旧状态 + 错误条 | `pool_page`、`pool_view_state`、`pool_project_store` | 失败不写文件、状态保留；成功重置 | 单测（提交策略）+ 集成 + 手工验收 |
| R-11 | 条目详情只展示五类关联来源分区：缺陷子记录、文档、线索、验收证据、事件时间线；每区徽章数字 = 该区有效行数，为 0 时显示「暂无」与 0（文档版本号归属文档详情，不单独成区）。 | F-07 | 分区枚举 5 项；计数 = 过滤后行数（事件=events_total）；0 条「暂无…」+0 徽章；文档分区行显示版本号不单列分区 | `pool_detail_view`、`pool_view_state` | 五区齐全、徽章计数正确、0 态 | 单测（计数）+ probe |
| R-12 | 文档按 `docs.need_id = 条目 id` 归属条目；`need_id` 为空的文档归「通用文档」只在文档列表展示，不挂任何条目；列表与详情只显示当前版本号，正文用 `doc_get(id/slug)` 取当前版；v1 不提供历史版本回看（并入 F-16 后置）。 | F-06,F-07 | `doc_list` 元数据；`need_id` 空 → 通用文档徽章；详情 `doc_get(id)` 不传 version；无历史入口 | `pool_view_state`、`pool_list_view`、`pool_detail_view`、`pool_tool_client` | 归属正确、只当前版、无历史入口 | 单测 + 集成 |
| R-13 | 线索无数据库外键，按 `clues.need_id = 条目 id` 逻辑关联；有效性用 `clue_fetch` 的 `status` 面（默认 `current`=有效；`all`=含已失效并带 is_current），被取代线索显示「已被 #N 取代」可跳转；列表行显示关联条目 `#id` 或「无关联」；线索**正文全文检索**走 `pool_search(keyword, attachments=true)` 返回的 `.clues`，`clue_fetch(keyword)` 只 LIKE `keyword` 列不搜 fact，不得当作全文检索。`pool_trace` 的 clues 是原始行、不含 `is_current`：v1 线索分区的徽章与有效性以 `clue_fetch(need_id, status="all")` 返回为唯一源（不在 C++ 复刻插件判据）；「插件 `pool_trace` 增 `is_current`」列后续确认项。 | F-06,F-07 | 线索列表 `clue_fetch(status)`；全文 `pool_search(attachments=true).clues`；详情线索分区另调 `clue_fetch(need_id, status="all")`，徽章计数与有效/失效由 `is_current` 决定（零本地复刻）；取代徽章跳转；行显示 `#id`/「无关联」 | `pool_view_state`、`pool_list_view`、`pool_detail_view`、`pool_tool_client` | 有效性面、取代跳转、关联号、全文路径正确、分区徽章 = clue_fetch 有效数 | 单测（配方/透传）+ 集成（全文命中 + clue_fetch all） |
| R-14 | 迭代状态按日期现算（未开始/当前/已过期），不落库；迭代与当前迭代数据来自 `iteration_list()`（返回 current、全部未删迭代及状态/计数，开始日倒序），筛选置顶当前迭代。 | F-03,F-10 | 进项目首调 `iteration_list()`；筛选项当前迭代置顶；表单说明条用 `current.state`；不本地算日期 | `pool_view_state`、`pool_list_view`、`pool_overlays`、`pool_tool_client` | 迭代来源唯一、置顶正确 | 单测（选项序）+ 集成 |
| R-15 | 验收证据分区只展示该条目的验收记录（关闭条目时由工具写入；`pool_trace` 返回的已删子行由界面滤掉）；未关闭条目显示「暂无验收证据」。 | F-07 | 验收分区过滤 deleted 后渲染时间 + 证据文字；空态文案 key | `pool_detail_view`、`pool_view_state` | 只显示本条目有效行；空态正确 | 单测 + 集成 |
| R-16 | 事件时间线调用 `pool_trace(id, events_limit=0)` 一次取全量；工具返回按 `time, id` 升序，界面按事件 `id` 倒序展示（最新置顶）。`events_limit=0` 下工具不加 LIMIT、`events_truncated` 恒为假，因此不设截断提示或「加载全部」操作（无死状态）。 | F-05 | 固定传 `events_limit=0`；投影时按 id 倒序；徽章 `events_total`；无截断分支 | `pool_tool_client`、`pool_view_state`、`pool_detail_view` | 全量、id 倒序、无截断 UI | 单测（排序/参数）+ 集成 |
| R-17 | 不做关系图、连线图或树形图；关联一律用列表 + 徽章计数 + 详情分区 + 折叠面板呈现；点击关联子项只在本页切换查看，不打开外部程序。 | F-07 | 分区分组 + 徽章 + 折叠（state 切高）；子项页内切换 | `pool_detail_view`、`pool_overlays` | 无图/树元素；页内切换 | 手工验收（probe 可查无图元） |
| R-18 | 三视图检索路径：条目=关键词空或仅迭代/状态筛选走 `pool_search(keyword="", iteration, status)`、关键词检索走 `pool_search(keyword)`（选池种/优先级/负责人时走 `pool_fetch(keyword=...)`）；文档=`doc_search(keyword)`（标题+全文，一次全量）；线索正文=`pool_search(keyword, attachments=true)` 取 `.clues`（全文索引 fact+keyword），`clue_fetch(keyword)` 仅搜 keyword 列不算全文。关键词为空不发起全文检索。 | F-08 | `pool_view_state` 查询配方函数：三分支按条件选 tool+args；空词不调全文；线索仅取 `.clues` | `pool_view_state`、`pool_tool_client` | 每条配方与 §6.6 一致、空词不检索 | 单测（配方矩阵）+ 集成 |
| R-19 | 防抖建议 250–400 毫秒（设计稿定），回车立即触发；只采纳最后一次请求的结果，先发后到的旧响应必须丢弃，不得覆盖新结果；输入不阻塞。 | F-08 | 300ms 防抖（唤醒线程 + compose 推进）；Enter 立即；`requestSeq` 守卫丢旧；输入回调只更新状态 | `pool_page`、`pool_view_state` | 窗口内只发一次、旧响应丢弃 | 单测（防抖/序号）+ probe |
| R-20 | 过滤组合：**条目过滤全走工具原生参数**（`pool_fetch` 支持 pool/priority/status/owner/keyword/iteration 组合，`pool_search` 支持 keyword/status/iteration），不做条目本地筛；其中 `owner` 为精确相等匹配、输入框提示「精确匹配」。**本地筛只留文档/线索**：文档/线索一次全量无分页，工具原生参数（doc_list type/need_id；clue_fetch domain/need_id/status）之外的「文档是否挂条目」「线索是否已失效」等可在本地筛，无范围说明（主会话裁决 #15）。 | F-08 | 条目筛选仅拼工具参数；owner 占位「负责人·精确」+ tooltip；文档 attached / 线索失效本地筛，无范围说明 | `pool_view_state`、`pool_list_view`、`pool_tool_client` | 条目无本地筛；文档 / 线索本地筛语义正确；owner 精确 | 单测 + 手工验收 |
| R-21 | 检索无结果时显示当前关键词与筛选条件，并提供「清空检索/清空筛选」入口；清空后回到默认视图。 | F-08 | 无结果空态回显 keyword + 生效条件摘要；清空入口重置 filters+keyword 并回到默认视图 | `pool_list_view`、`pool_view_state` | 回显齐全、清空复位 | probe + 手工验收 |
| R-22 | 新增条目表单字段与取值范围：池种（需求/缺陷/待办/临时，必选）、标题（必填非空白）、优先级（P0-P3，必选）、负责人（需求/缺陷/待办必填；临时可空，工具以 "temp" 占位）、详情（可选）；不提供状态、阶段、阻塞原因、缺陷、验收证据字段。 | F-09 | 表单五字段（无默认池种/优先级）；临时池负责人可空 + 提示；无多余字段 | `pool_overlays`、`pool_view_state` | 字段集合与必填规则一致 | 单测（表单模型）+ probe + 手工验收 |
| R-23 | 本地只拦能自行判定的问题：标题空/纯空白、负责人空（常规池）、未选池种/优先级；不复制工具的迭代门、状态机、开工令、验收证据、未处理缺陷、提交收据、查重规则。 | F-09,F-10 | `validateForm()` 只做四项检查；其它全交工具 | `pool_view_state`、`pool_overlays` | 四项拦截且不调工具；不复制工具规则 | 单测（四项 + 空白/临时池分支） |
| R-24 | 工具返回的错误按确定错误码映射成中文引导（见第 7 节）；未知错误原样透出工具消息，不自造文案替代。 | F-10 | `pool_tool_client` 码优先映射；无码取 `error`/`hint` 原文作副行 | `pool_tool_client` | 已知码映射、未知码原文 | 单测（映射全表）+ 集成 |
| R-25 | 新增成功但工具带并发提醒（同迭代已有他人进行中的条目）时：不视为失败，展示成功 + 提醒原文；**仅写操作成功 warning 走页面橙色提示条**，读工具分页 warning 按 R-03 不展示。 | F-09 | `ok:true` + `warning` → 关闭表单 + 轻提示成功 + 页面橙色提示条显示 warning 原文；读 warning 丢弃 | `pool_tool_client`、`pool_overlays`、`pool_page` | 成功 + 原文警告，不报错；读 warning 不展示 | 单测（warning 透传/读丢弃）+ 集成 |
| R-26 | 只有工具返回成功才提示成功并关闭表单；成功后用工具返回的新条目 id 直接 `pool_trace(id)` 打开该条目详情并提示「已新增 #id」，不做翻页定位；不本地臆造新行。关联条目跳转同按 id 直达：`pool_trace(id, events_limit=0)` 打开详情；工具返回 ok:false 时按 R-24 原样透出；按 id 直达返回已删/缺失按 R-01 走右栏错误态；不切默认视图重读、不另造其它状态。 | F-09,F-06 | 成功路径：关窗 + toast「已新增 #id」+ 失效缓存 + 重读当前视图（保留筛选/检索）+ 按 id `pool_trace` 打开右栏；关联 `#id` 同路径；ok:false 原文兜底；已删/缺失走 §7.4「条目不存在或已删除」+ [返回] | `pool_page`、`pool_view_state`、`pool_detail_view`、`pool_tool_client` | 直达新条目、不翻页定位、ok:false 原文、已删/缺失专用态 | 集成 + 手工验收 |
| R-27 | 提交失败不清空表单输入；错误提示贴近字段或表单顶部，表单顶部错误条用户可手动关闭，再次提交时若仍失败按新结果显示；用户可改后重提。 | F-09 | 表单状态独立于提交结果；错误条单条可关；再提交清旧条并按新结果显示 | `pool_overlays`、`pool_view_state` | 输入保留、错误条可关、再提交更新 | 单测（表单状态）+ probe |
| R-28 | 新增条目写入后状态固定为「在池」（由工具决定），界面在表单说明；新增不写事件之外的任何附加状态，用户无需感知。 | F-09 | 表单无状态字段；说明文案引用 PRD；不传 status | `pool_overlays` | 新条目状态=在池；表单说明存在 | 单测 + 集成 |
| R-29 | 表单不传迭代名，由工具落到当前迭代；表单顶部迭代说明条按 `iteration_list().current` 判：`state=="当前"` → 绿条；`current==null` 或 `state=="已过期"` → 橙条（过期带迭代名与结束日）；不提供改选历史迭代或「允许过期迭代」选项；v1 新增可达错误仅 `ITERATION_REQUIRED` 与 `ITERATION_EXPIRED`（`_writable_iteration` `pool_common.py:293-304`），界面按第 7 节引导；命令行 `pool_add_cli.py:76-83` 自动建「临时」仅反例、不采用。 | F-10 | 表单不传 `iteration` / `allow_expired`；说明条三态判据函数；无历史/过期选项目；无自动建临时路径 | `pool_overlays`、`pool_view_state`、`pool_tool_client` | 三态条正确、无多余选项/自动重试 | 单测（判据）+ 集成（两码映射） |
| R-30 | **通道禁令单源**：读写一律经池工具（读用只读工具，写用写工具），不直连 SQLite 读写；只读直连 SQLite 仅作「待确认备选」，v1 不采用；本模块不读 `pool-report.html`、不读/不展示 `pool-state.json`（工具启动副作用见 R-40）。其它规则/清单/问题项只引用本条，不再重述。 | 全 | module_pool 无 SQLite / 无报告 / 无投影读取代码；唯一外呼 `pool_mcp.py` | `pool_tool_client`、`pool_project_store` | 静态无直连、运行时只起工具进程 | 手工验收（静态扫 + 运行验证） |
| R-31 | v1 直接启动本机 python 调池工具服务（stdio JSON-RPC，python 3.9 以上、无第三方依赖；DevDesk 现无 stdio MCP 客户端，recon E 实查）；启动前必须显式注入**绝对路径**的 `POOL_DB`（工具拒绝相对路径，`pool_common.py:67-74`）；启动失败给明确原因，不循环重启；默认一次性形态，整次调用成本（启动 ≈46 毫秒 + `on_start` 副作用见 R-40 + 工具 + 回包）计入加载时长；技术方案先实测整次成本，单次超调用目标或投影重写不可接受时再上常驻并重排预算。后续若引入 MCP 客户端再评估复用现成连接（技术方案确认项，不是 v1 流程分支）。 | 全 | 一次性 `ProcessRunner` + bootstrap 方案 A 注入绝对 `POOL_DB`（§5.3/5.4；审计实测 40/40 回包≈0.17s）；探测失败不重试循环；无 MCP 客户端分支；实测计划 §12.2 | `pool_tool_client`、`pool_platform_*` | 一次性通道、绝对路径注入（`_db_path` 锚 `pool_common.py:67-74`）、无重启循环 | 单测（argv/包）+ 集成 + 实测 |
| R-32 | 每次工具调用有超时并在界面可见加载态（建议读 5 秒、写 10 秒，技术方案定）：**工具启动/探测阶段超时**按 R-09 降级错误态并清空旧数据；**项目已打开后运行中读调用超时**保留当前已显示内容 + 错误条 + 重试，写调用超时保留表单输入且不产生半截状态。 | 全 | 探测 2s（+同候选 4s 重试）/ 读 5s / 写 10s；首开探测失败 → 留空态 + §7.4 首次打开/恢复失败（不进 Degraded）；已打开探测失败 → `Degraded` 清旧；运行中读超时保留内容 + 错误条；首开首读超时归运行中读超时类；写超时保留表单 + [刷新]；加载态可见（指示器 <300ms 不显示） | `pool_tool_client`、`pool_view_state`、`pool_page`、`pool_overlays` | 各类超时与状态归类正确、加载态可见 | 单测（超时分类）+ 集成（fake runner 超时）+ 手工验收 |
| R-33 | 项目路径等用户输入只作为参数传递，不拼进命令文本；项目/池库路径按各平台惯例显示且功能一致。 | 全 | 路径仅作 argv（bootstrap argv[1] / 脚本 argv[2]）与 env `POOL_DB`，无 shell、无字符串拼命令；显示用 `std::filesystem::path` 原生形态；平台差异在 `pool_platform_*` | `pool_tool_client`、`pool_platform_win.cpp`、`pool_platform_macos.cpp`、`pool_overlays` | argv 断言无命令拼接；双平台显示一致 | 单测（argv 含空格/中文路径）+ 手工验收（双平台） |
| R-34 | 写成功后不自行重算/生成任何文件或索引：副作用全由池工具完成；展示与依赖禁令见 R-30。 | 全 | 写成功后只做缓存失效 + 重读当前视图（只读工具）；不写任何本地文件（除 `pool_manager.json` 由成功打开触发，非写条目副作用） | `pool_page`、`pool_tool_client` | 写成功无本地重算产物 | 手工验收（目录快照对照） |
| R-35 | 池库只读或无写权限：浏览可继续，写入按工具返回原因提示且不重试、不静默丢失输入。 | F-11 | 读工具正常；写 `isError` 含 `readonly database` 或 `unable to open database file`（且本地探测读正常）→ §7.3 只读拒绝；不重试；保留输入 | `pool_tool_client`、`pool_overlays` | 只读库浏览可用、写被拒原文提示 | 集成（chmod 只读 + SQLite 只读两形态）+ 单测（文本判据） |
| R-36 | 进入页面或点刷新时重新读取，不长期缓存陈旧数据；允许**会话内同条目详情 ≤30 秒复用**缓存，硬刷新/切换项目/写成功后立即失效重取；应用重启恢复上次项目（失效则回空态），会话内离开再回来保留当前项目。 | F-01,F-02 | `onPageEnter` 失效缓存并重读；详情 30s 惰性缓存（§6.3）；刷新/切项目/写成功清空；会话内保留当前项目；重启恢复走 `lastProjectPath`（本地失效回空态） | `pool_page`、`pool_view_state`、`pool_project_store` | 缓存边界与失效点、恢复路径 | 单测（注入时钟）+ 集成 + 手工验收 |
| R-37 | v1 不提供任何候选扩展入口（状态流转、进展备注、缺陷标记解决、软删、文档编辑、线索管理）；界面上不出现禁用态的灰色按钮。 | 全 | 无 F-12~F-17 任何控件 / 菜单 / 分支 | `pool_page`、`pool_list_view`、`pool_detail_view`、`pool_overlays` | 界无候选入口（无灰按钮） | 手工验收（probe 可查控件清单） |
| R-38 | 池库路径解析按工具 `resolve_pool_dir` 同口径：读 `<项目根>/.claude/devflow.json` 的 `poolDir`（绝对路径直接用、相对路径拼项目根）→ 缺省 `<项目根>/docs/pool` → 库文件为该目录下 `pool.db`；配置文件不存在/坏 JSON/缺键回退缺省；**库文件存在才认该项目**。调用工具前以此派生绝对 `POOL_DB` 注入。 | F-01 | `resolvePoolDb` 纯函数（§5.3，归 `pool_project_store`）：绝对/相对/回退/default/db 存在判定；`POOL_DB` 绝对路径注入 | `pool_project_store`、`pool_tool_client` | 解析序、回退、存在性判定（锚 `pool_common.py:49-65`） | 单测（全部解析分支） |
| R-39 | 列表排序沿用工具返回序并在列表头明示：`pool_fetch` 为优先级升序（P0→P3）再 id 升序，`pool_search` 为 id 升序；新增成功后用工具返回 id 调 `pool_trace(id)` 直接打开详情（主会话裁决 #5）；不改工具排序。 | F-03,F-09 | 不本地排序；L0 按配方显示排序标签；新增后按 id `pool_trace` 打开 | `pool_view_state`、`pool_list_view`、`pool_page` | 顺序不重排、标签随配方、直达详情 | 单测（标签/配方）+ 集成 |
| R-40 | **工具启动副作用事实**：一次性起 `pool_mcp.py` 时 `on_start` 无条件执行 `_write_state()`，全量扫未删 needs 并按需重写授权投影（投影内容与旧文件相同则跳过落盘）；因此浏览不写池库，但工具进程启动会扫描并按需重写授权投影（本模块不展示）；预算按整次调用（进程启动 + `on_start` 扫描 + 工具 + 回包）计。 | 全 | 默认一次性；不读/不展示投影；预算按整次（§12 必测含 `on_start`）；实测超标走 §12 预案（评估常驻并重排预算） | `pool_tool_client`、预算实测记录 | 无投影读取；整次调用实测回填 | 实测（§12）+ 手工验收（预算表回填） |
| R-41 | **插件工具发现（v1 范围，双路）**：主路读 `~/.omp/plugins/installed_plugins.json` 的安装路径（多条按 `lastUpdated` 取最新）；回退在缓存目录 `~/.omp/plugins/cache/plugins/` 前缀匹配 `dev-zcode-plugins___devflow___*` 取 `last_write_time` 最新（并列取字典序最大）；两路都找不到按 ToolMissing 走 §7.2「工具降级 · 插件工具缺失」；其它宿主布局（claude/zcode 等）列后续确认项（Q-16）。 | F-01,F-11 | 主路 `installed_plugins.json` 取 `lastUpdated` 最新 `installPath`；回退前缀目录取 `last_write_time` 最新（并列字典序最大，不解析版本号）；两路都无或 9 文件闭包缺任一 → `ToolMissing`（§5.2） | `pool_tool_client`、`pool_platform_win.cpp`、`pool_platform_macos.cpp` | 双路发现；缺失即 ToolMissing；查找路径记日志 | 单测（目录选择/闭包缺失）+ 集成 + 手工验收 |

**矩阵自检**：R-ID 集合 = R-01 ~ R-41（41 条，无缺/多/重/改号）；每条「规则原句」与 PRD v7 规则列逐字相等（含 v6 改写的 R-01/R-03/R-06/R-13/R-25/R-26、v6 新增的 R-41 v7 双路句、v7 更新的 R-31）；验证走 `code-reviewer` 按规则原句比对。

---

## 10. 反向验证 PRD 缺口回流（v6 已落定，无悬空待确认）

> 10 条裁决全部落地：**PRD 回流 4 条**（v6 已入条文：#1 #2 #3 #8）、**技术定论 4 条**（#4 #5 #6 #9）、**范围定论 1 条**（#7 → R-41）、**v1 不做 1 条**（#10）。无待 PM 确认项；后续确认项仅 Q-16（其它宿主布局）与「插件 `pool_trace` 增 `is_current`」（列后续）。

| # | 类别 | 原缺口 | v6 / 本卡落定 | 落实位置 |
|---|---|---|---|---|
| 1 | 契约接口 | `pool_trace` clues 无 `is_current`，UI 判据来源 | **PRD 回流（R-13 v6）**：v1 线索分区徽章与有效性以 `clue_fetch(need_id, status="all")` 返回为唯一源（不在 C++ 复刻）；「插件 `pool_trace` 增 `is_current`」列后续 | §5.1、§5.4、§6.3、§9 R-13 |
| 2 | 边界状态 | 与已软删 / 缺失条目按 id 直达 | **PRD 回流（R-01/R-26/§7.4 v6）**：deleted=1 或缺失 → 不展示详情与关联、不写缓存，右栏「读取失败：条目 #id 不存在或已删除」+ [返回]；ok:false（非已删）走 R-24 原文 | §5.4-6、§5.6、§6.3、§9 R-01/R-26 |
| 3 | 边界状态 | 最近行失效标记范围 / 首次恢复 | **PRD 回流（R-06 v6）**：本地类 = 目录缺失 / 无池库文件 / 无权限读取 + `DB_*`，已有最近行本会话标「不可用」（不落盘）；未成功不写 recent/last；瞬时故障不落标记 | §6.1、§6.5、§9 R-06 |
| 4 | 数值口径 | 列表行时间格式 | **定论**：工具时间串 `YYYY-MM-DD HH:MM:SS %z`；列表匹配 `^\d{4}-\d{2}-\d{2} \d{2}:\d{2}` 取前 16 字符，否则原样；详情 / 事件原样；不改值不换时区 | §11 投影单测 |
| 5 | 数值口径 | 常驻评估阈值 | **定论**：验收线即 PRD §9（读整次 ≤1.0s / 加载更多 ≤300ms / 写 ≤0.6s）；触发评估常驻 = 连续 2 次超目标 50%，或实测每次只读均触发投影写盘；常驻只省 ≈46ms python 启动、不省 `on_start` 扫描（R-40） | §12.3 |
| 6 | 契约接口 | `ProcessRunner` 无 env / bootstrap | **定论：采纳方案 A**：`-u -c` bootstrap 以 argv 传绝对池库与 mcp 脚本路径（无 shell/不进命令文本，R-33）；审计实测中文+空格 40/40 回包≈0.17s；不加平台 env 通道；B1 必测 Windows 引号/中文/空格 + macOS 真机 + EOF 稳定性 20 次 | §4.4、§5.2、§5.4 |
| 7 | 历史业务 | 插件缓存多宿主定位 | **PRD 回流（R-41 v6）**：v1 只定位 omp 缓存布局 `~/.omp/plugins/cache/plugins/` 下 `dev-zcode-plugins___devflow___*`；其它宿主 Q-16 列后续 | §5.2、§9 R-41 |
| 8 | 需求语义 | 读工具分页 `warning` 是否展示 | **PRD 回流（R-03/R-25 v6）**：读分页 warning 不展示（`has_more`/已加载 N/共 M 条承载）；仅写操作成功 warning 走页面橙色提示条原文 | §5.4、§6.2、§9 R-03/R-25 |
| 9 | 契约接口 | 只读拒绝无结构化 code | **定论**：`isError` 文本含 `readonly database` → §7.3；写操作含 `unable to open database file` 且本地探测读正常 → 同归只读拒绝；读操作 `unable to open database file`（已打开项目）→ §7.2 池库缺失降级；其余 `isError` 走 R-24；集成夹具测 chmod 只读 + SQLite 只读两形态；向插件提补 `code=DB_READONLY`（插件侧） | §5.4、§5.6、§11.3、§9 R-35 |
| 10 | 需求语义 | 线索反向「取代了 #M」 | **已定 v1 不做**：工具仅单向 `superseded_by`，无一次返回反链 | §14#2 |

---

## 11. 测试方案（测试代码随功能同批写全）

### 11.1 单测语义分支清单（`tests/test_modules/test_pool_*.cpp`，doctest；11 组）

1. **路径解析序**（R-38）：绝对 `poolDir`、相对 `poolDir`、`devflow.json` 不存在、坏 JSON、非对象 JSON、缺 `poolDir` 键、空串、`poolDir` 非字符串、缺省目录存在 `pool.db`、缺省目录缺库、项目根不存在、不可读（权限类按平台跳过）。断言 `resolvePoolDb` 分类与最终绝对路径。
2. **通道契约（拼包 + 协议分层 + 超时 + 目录发现）**：bootstrap argv 构造（绝对路径含空格 / 中文 / 引号）；两行 stdin 精确内容（id=1 initialize + id=2 tools/call）；stdout 按 id 匹配；协议边界（仅 id=1 的 EOF 竞态、无 id=2、`id==2` 带 `error`、`initialize` error/缺 serverInfo、其他 id 行忽略、`result.isError=false` 但 content 空 / 二次解析失败）；业务载荷 `ok:false` 取 code 优先/回退 error/hint、`ok:true` + warning 透传；`isError` readonly / unable-to-open 文本判据；`timedOut=true` 分 Probe/Read/Write 且 stdout 已有完整响应时以响应为准；runner fail / exit≠0 / stdout 空；写失败不重试。目录发现：主路 `lastUpdated` 最新、回退前缀目录 `last_write_time` 最新（并列字典序）、9 文件闭包缺任一 → ToolMissing。全部用注入 fake runner 断言 argv/stdin/分类。
3. **错误映射全表**（§5.6 / R-07/R-24）：逐行断言分类 → key / 主句 / 引导 / 操作；含 `DB_*` 四码、`ITERATION_REQUIRED`、`ITERATION_EXPIRED`（名与结束日取 `current.name/end_at`）、readonly / unable-to-open（写读两路径）、条目不存在或已删除、未知原文兜底（**无枚举被拒项**）。
4. **分页状态机**（R-03）：首读 `page=1`；加载更多 append 且保留条件；`has_more=false` →「已全部加载」；加载失败保留已加载行；**筛选变化**重置 page/offset 且 `rows` 清空+清选中；**检索词变化**只重置 page/offset、**保留旧行可读不可点**、新结果按序号替换（不闪空）；`total` 缺失边界；docs/clues 无分页态；**读回包 warning 丢弃不展示**。
5. **缓存失效与上限**（R-36 / §6.3）：注入时钟：≤30s 复用、>30s 重取（边界 30000/30001ms）；**命中刷新 `lastUsedMs` 但不延长 30s 过期（固定看 `fetchedAtMs`）**；**≤8 条淘汰按最久未用（`lastUsedMs`）而非最久获取**；同 id 重取刷新 `fetchedAtMs` 与 `lastUsedMs`；刷新 / 切项目 / 写成功 / `onPageEnter` 立即失效；失败或条目已删/缺失不写缓存。
6. **最近项目 LRU 与去重**（R-06）：新→旧；超 8 淘汰末尾；重复打开移到最前；`lexically_normal` 折叠小写去重（保留原显示）；坏 JSON / 缺字段回退空；清理失效项（含本地类会话标记）与 `lastProjectPath` 联动；未成功不写 recent/last。
7. **防抖与旧响应丢弃**（R-19）：300ms 窗口内多次输入只发一次；Enter 立即；清空立即；过期 `requestSeq` 回包被丢弃不覆盖新结果。
8. **表单本地校验四项 + 迭代条判据**（R-22/R-23/R-29）：未选池种 / 空标题 / 纯空白标题 / 未选优先级 / 常规池空负责人 / 临时池负责人可空 / 首错顺序 / 校验失败 runner 零调用；迭代条 `current.state=="当前"` 绿条带名、`null` 橙条、`已过期` 橙条带名与结束日（`current.name/end_at`）。
9. **数据投影**（R-01/R-08/R-11/R-15/R-16）：时间格式（`YYYY-MM-DD HH:MM:SS %z` 匹配 `^\d{4}-\d{2}-\d{2} \d{2}:\d{2}` 取前 16 字符，否则原样；详情/事件原样）；事件按 id 倒序、`events_total`、软删过滤、五分区计数、线索分区以 `clue_fetch(is_current)` 计数（透传，不本地判据）、枚举透传；已删/缺失直达 → 条目不存在或已删除信号。
10. **查询配方**（R-02/R-18/R-20）：`pool_search` vs `pool_fetch` 选择矩阵；`status=None/"all"`；`iteration` 传名或 `"all"`；owner 精确；文档 attached 本地筛；线索全文只取 `.clues`；空关键词不调全文；详情两调用序列（`pool_trace` + `clue_fetch(need_id,status="all")`）；线索取代跳转两路：集内直接切换；集外 `clue_fetch(subject=<被取代行自身 subject>, status="all")`（无 id 参）取到目标则切换，**取不到（空 rows）→ 链接降级纯文本 `#id` 不可点、不造错误态、不额外调用**。
11. **布局公式**（设计 §7）：`round8` 边界（108→112、176→176、237.6→240、272.8→272、396.8→400）；五档窗口 + 侧栏展开/收起的 listW/detailW/dialogW；R0 公式 144/216/240；筛选项最小窗加和 788 ≤ 800。

### 11.2 UI probe 用例（`tests/probes/pool_page_probe.cpp`，CTest LABELS `probe`；+ `tests/ui_driver/scenes` 可选用例）

27 格先验清单中**可自动化子集**（注入 fake `PoolToolClient` runner，不碰真工具 / 真库）：

- 格 1/2：空态无最近项目 / 有最近项目含失效行（失效行不可点、无行内提示、底行清理入口）。
- 格 5：弹层宽 320、≤8 行、当前行左 2px 主色、无探测中指示器、下方不足上翻。
- 格 7/8：默认视图调用参数（`status=None`） vs 显示全部状态（`status="all"`）；五筛选中态 + L0 排序标签切换（`pool_search` vs `pool_fetch`）；owner 占位与 tooltip；条目无本地筛。
- 格 9：加载更多三态（按钮→读取中→追加→已全部加载）；越界/失败重试保留行。
- 格 10：检索四态（输入中旧行保留可读不可点 / 有结果 / 无结果回显+清空 / 清空恢复）；防抖窗口与旧响应丢弃有状态可断言。
- 格 14/15：五分区头 + 徽章 + 默认仅事件展开 + 折叠 height 0/240 切换；事件 id 倒序、行高 44 + 每行 +20、徽章 `events_total`、无截断按钮。
- 格 16/17：弹窗字段序列、临时池联动、迭代说明条三态；四类本地校验红字/红边/首错聚焦且 runner 零调用。
- 格 19：错误条载体映射（ITERATION_REQUIRED / EXPIRED / 未知兜底 / 只读拒绝 / 写入超时）可关、再提交按新结果显示；输入保留。
- 格 20/21：运行中读超时保留内容 + 错误条；写入超时保留表单；已打开项目四类降级错误条与 L 区清空、新增禁用 + tooltip、最近项目仍可打开；首开/恢复失败留空态 + §7.4 错误条（不进 Degraded）；条目不存在或已删除右栏态 + [返回]、无缓存。
- 格 23：30s 缓存复用与刷新/切项目/写成功失效（注入时钟）。

**移出 probe 自动化子集**：格 22（toast 单实例）验 EUI `toast` 既有行为（模块只替换文本）→ 由设计 / 组件既有行为核对；格 27（v1 边界控件清单）→ 静态核对待办（qa-tester / code-reviewer grep + 清单核对），不进 probe。

需人工/真机去向（qa-tester / 手工验收）：格 3/4（真目录选择与池库校验 / DB_* 真库）、格 6（真切换 + 重启恢复）、格 11/12/13 的真实样本长文与真工具返回、格 18 真写入成功直达、格 24 双平台路径显示截图、格 25 五档窗口真机截图对照、格 26 动效主观核对。

### 11.3 集成用例（真 python + 临时池库夹具）

- **夹具（FX-01）**：临时项目目录 + `.claude/devflow.json`（覆盖绝对 / 相对 / 缺省三支）。池库初始化**统一推荐 `POOL_DB=<临时 pool.db 绝对路径> python tools/pool_upgrade.py --apply`**（空库 / 缺库即 init v2）；`pool_schema.ensure_v2()` 接 `sqlite3.Connection` 不接路径（`pool_schema.py:161-165`），脚本不得传路径、**不手抄最小 DDL**（避免与插件 v2 schema 漂移）；不直写业务库；无 python 环境按现有 skip 门处理（`scripts/check-probe-skip-gate.sh`，不静默绿）。**生成临时库副本时先 `PRAGMA wal_checkpoint(TRUNCATE)`（或 `VACUUM INTO`）再拷单个 `pool.db` 文件**——WAL 未 checkpoint 直接拷主库会漏掉 WAL 中的数据（本库默认 WAL 模式）。
- **版本门四类最小夹具**（插件包无 v1 创建入口，只有 v2 DDL 与升级/初始化入口，`pool_schema.py:10-19,161-165`）：① 空库（无表 / 无 `user_version`）→ 读工具 → `DB_NOT_INITIALIZED`；② 最小 v1 指纹库 → `DB_VERSION_MISMATCH`；③ `user_version=0` 且非 v1 指纹表 → `DB_TOO_OLD`；④ v2 正常副本 + `PRAGMA user_version=3` → `DB_NEWER_THAN_PLUGIN`。
- **子行软删夹具**：`bugs.deleted=1` / `acceptance.deleted=1` 由临时库副本 `UPDATE bugs/acceptance SET deleted=1` 构造（`pool_soft_delete` 只改 needs，20 工具无子行软删入口，`pool_ops.py:566-588`）；**注明缺口**：插件无入口，仅仓储级测试夹具，不代表产品写路径。
- **过期迭代夹具**：`iteration_add` 须同传过去的 `start` 与 `end`（`end ≥ start` 且 `end < 今天`；只传 `end` 缺 `start` 不满足当前迭代回查 `start_at <= 今天` 条件），依据 `pool_ops.py:34-45`、`pool_common.py:255-276`。
- 断言：`iteration_list` 往返、`pool_search` 分页/筛选、`pool_trace` 含 deleted 夹具过滤（版本门四类最小夹具各显对应 `DB_*` 码）、`doc_list/doc_search/doc_get`、`clue_fetch` 有效/失效面（`is_current` 透传）、`pool_add`（无迭代 → `ITERATION_REQUIRED`；过期迭代 → `ITERATION_EXPIRED`；只读库 → 只读拒绝两形态：chmod 只读 + SQLite 只读；成功 → id + 新条目检索可见）、按 id 直达缺失/已删 → 条目不存在或已删除信号。
- 不提交任何真实项目池库副本；大库 / 78KB / 写副作用测量走 §12 本机临时副本，不入测试夹具。

### 11.4 执行纪律

- 每批随功能写全测试源码；开发期只 `bash scripts/build-test-run.sh --dev --no-test --no-run`（测试目标一并编译）。
- 全部功能完成后**一次全量** `bash scripts/build-test-run.sh`（含 doctest + probe + 守卫链）。
- 之后修复期只定向：`bash scripts/build-test-run.sh --filter file:pool`、`--filter pool`、`--filter pool_page_probe`；不重复全量。
- 新 probe 注册由 `tests/CMakeLists.txt:577-597` 的 `probes/*.cpp` 自动发现承接（新增文件即入列，必要时同步 skip 门禁清单）。

---

## 12. 五维预算段（逐卡 + 必测实测计划与超标预案）

### 12.1 逐卡落点（预算权威：自 v7 起本节为唯一权威口径；PRD §9 的 3700 为旧基线，由本卡取代）

| 功能 / 界面卡 | F-ID | 代码 ≤ | 注释 ≤ | 冷启动增量 | 页切换 | 本地交互 | 工具调用目标（整次含子进程） | 常驻内存 | 空转 CPU | 线程/进程 | 本方案落点 |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 模块骨架 + 侧边栏登记 + 空态 + 最近项目 JSON | F-01,F-02 | 500 行 | 80 行 | ≤60ms | ≤15ms | ≤50ms | 目录/池库探测 ≤100ms | ≤4MB | 0 | 0 | `pool_module`/`pool_page` 骨架 + `pool_project_store` + `pool_platform_*` + 弹层 |
| 列表 + 筛选 + 分页加载更多 | F-03,F-04 | 600 行 | 100 行 | 0 | ≤20ms | ≤50ms | 首屏 ≤1.0s；加载更多 ≤300ms/页 | ≤6MB | 0 空闲 | 一次性子进程 | `pool_list_view` + `pool_view_state`（分页）+ `pool_tool_client` |
| 详情 + 关联分区 + 折叠 + 事件时间线 | F-05,F-07 | 700 行 | 120 行 | 0 | ≤20ms | ≤50ms | 详情 = `pool_trace(events_limit=0)` + `clue_fetch(need_id, status="all")` 两次读调用组合 ≤400ms；渲染 ≤100ms | ≤8MB | 0 | 一次性子进程 | `pool_detail_view` + `pool_view_state`（投影/缓存） |
| 文档列表/正文渲染 + 线索列表 | F-06 | 420 行 | 70 行 | 0 | ≤20ms | ≤50ms | 列表 ≤300ms；正文 ≤300ms | ≤5MB | 0 | 一次性子进程 | 文档/线索视图 + EUI `markdown` |
| 检索（防抖 + 清空 + 过滤组合） | F-08 | 300 行 | 60 行 | 0 | ≤20ms | ≤50ms | 防抖 300ms 后 ≤400ms | ≤3MB | 0（防抖不计 CPU） | 一次性子进程 | `pool_view_state` 防抖/序号 + 唤醒线程（1 条常驻） |
| 新增条目表单 + 校验映射 + 迭代门提示 | F-09,F-10 | 600 行 | 100 行 | 0 | ≤20ms | ≤50ms | 提交写 ≤600ms（含副作用） | ≤4MB | 0 | 一次性子进程 | `pool_overlays` 表单 + `pool_tool_client`（映射/文案 key） |
| 错误条 / 状态集 / 超时与重试 / 降级 | F-11 | 300 行 | 50 行 | 0 | ≤20ms | ≤50ms | 失败提示 ≤50ms | ≤2MB | 0 | 0 | `pool_view_state` 状态机 + `pool_tool_client` + `pool_page` |
| 通道封装增量（一次性） | 全 | ≤280 行 | ≤20 行 | 0 | 0 | 0 | 整次成本见上 | 一次性 0（子进程峰值 20–30MB 短时） | 0 | 一次性峰值 1 子进程 + 1 防抖线程 | `pool_tool_client`（目录发现+探测 2s/4s + bootstrap + 包/解析/协议边界 + 错误映射 + 串行化） |
| **合计** | — | **≤6200 行** | **≤600 行** | **≤60ms** | **≤20ms** | **≤50ms** | 单次 ≤1.0s（写 ≤0.6s），超时 5/10s 兜底 | **≤32MB**（全局 220MB 内） | **≤2%（目标 0%）** | **≤2** | 未实测项开发/实测阶段回填，未实测不得报通过 |

> 额度过口 PRD v7 §9（通道 150→280、检索 400→300、文档/线索 450→420、详情两调用组合 ≤400ms）；**2026-12-26 老板令上调**：合计 **≤3700 → ≤6200 行**（代码行口径=全 24 文件非注释非空代码行，上限含 ≈5% 余量已显式写明）；原 3700 校准基线作废，决策溯源见 §16。**界面卡额度是预算上限**：行数按 §4.1.1 逐文件实测校验、同一文件被多卡引用不重复计行、**B1 完成后按实际文件行数实测校准**（超则按 §12.3 减法）；注释 ≤600 不动（实测 81）。
> **逐卡额度为 v6 参照**（逐卡相加 = 3700，与合计行 ≤6200 不等）：逐卡非硬约束，唯一硬约束 = 合计 ≤6200（审计 M1）。
> **余量口径**（审计 S1）：≈5% 余量基数 = 终态代码行实测值；用途 = 收口修复与后续小改（约 2 轮）；**超即回问用户**，不得隐含抬升。

#### 12.1.1 计数规则 + 命令（全 24 文件统一口径）

- **口径**：全 24 文件（`src/module_pool/` 下全部文件，含 `CMakeLists.txt`）非注释非空代码行；`cpp-only` 12 文件与 23 源码文件仅作参照列，不作卡面口径。
- **命令**（求和 = 代码行）：

  ```
  for f in src/module_pool/*; do perl -0777 -pe 's{/\*.*?\*/}{}gs; s{^\s*//[^\n]*}{}gm; s{^\s*\n}{}gm; $_ .= "\n" unless /\n\z/' "$f" | wc -l; done
  ```

- **规则**：块注释（`/* … */`）剔除；整行 `//` 剔除；空行剔除；**尾随行内注释计代码行**；末行无换行先补 `\n` 再计（防每文件少计 1，审计 M2 实测修正）；`wc -l` 求和 = 总行另列（不替代代码行口径）。已知限制：字符串内 `/*` 会被误剔为注释起始（本模块实测 0 处，可接受，审计 N1）。
- **三类互斥相加 = 总行**：代码 + 注释 + 空行 = `wc -l`。
- **终值（I 批后主会话复算，卡面唯一数字）**：24 文件代码行 **5933**；总行 **6463**；注释 83 / 空行 447。对 ≤6200 余量 267。过程参照（prep 5900 / dev 5881 / G 批前 5876 / H 批后 5928）仅留审计。
- 口径漂移注记：prep 5900 与 dev 5872 之差 = 取数时点漂移（wc −32）+方法差（cpp-only 5031 vs 5373 系注释剔除口径不同，非树漂移）；R2 的 6274 系修前树 24 文件末行无换行少计 24，修前真值 6298（见 §16 更正注记）。旧数仅留审计，不作卡面依据（审计 N3）。

### 12.2 必测项实测计划（开发实现后由 developer 实跑，数值回填 PRD §9 与本节）

#### 12.2.1 实测回填（2026-12-26，源 `evidence/20261224-pool-module-design/budget-measure.md`）

| 项 | 目标 | 实测 | 判定 |
|---|---|---|---|
| ① 首屏整次（进程启动 + `on_start` + `initialize` + `iteration_list` + `pool_search`） | ≤1.0s | 149.2 / 152.4 / 154.3ms，中位 **152.4ms** | ✅ 达标 |
| ② 详情两调用组合（同进程 `pool_trace(id=20, events_limit=0)` + `clue_fetch(need_id=20, status="all")`，不含进程启动） | ≤400ms | 12.3 / 10.6 / 12.2ms，中位 **12.2ms**（渲染 ≤100ms 另计，见④） | ✅ 达标（不含渲染） |
| ③ 大库写（`pool_add` 整次，149 needs 副本） | ≤0.6s | 25.9 / 26.4ms，中位 **26.2ms** | ✅ 达标（R3 补修批核实 `_regen_side_products()`→`_write_state()` 只写 `pool-state.json` 到池库同目录、无报告生成副作用，审计 S3 闭合；`budget-measure.md` §3） |
| ④ 78KB Markdown 渲染（78258 字符文档，布局/绘制耗时，3 次取中位；PRD 详情卡体验要求） | ≤100ms（**全口径含首开，用户裁 c 维持不拆尺子**） | **I 批 vendor 按需估高后（Debug，`c-render-probe-final.log`）：首开 24.36ms**（I0 修前 435.33ms→24.36ms，−94%）；稳态 3 帧中位 **1.93ms**（1.83/1.93/3.17）。首开 parse buildMs 5.01ms、inline 只测可见带 11 块/3890B（修前 844 块/282844B、layoutMs 405.3ms）；I0 确证 parse 7.33ms<100ms、估高占首开 ~93%（审计推断证实） | ✅ **全口径达标**：首开 24.36ms ≤100ms、稳态 1.93ms ≤100ms（c 路线执行完毕，修后复测回填；滚底收敛 iters=1、convergedPlanH=65742 末块贴视口底） |
| ⑤ 模块内存（打开列表 + 详情前后进程常驻 RSS 增量） | ≤32MB（全局 220MB 内） | **I2 采样口补后（`c-render-probe-final.log`）：78KB 文档打开前后 RSS 124252→126676KB，增量 2424KB（≈2.4MB）**；selfMemoryKb 照 stress 现成口径（Windows psapi/非 Windows −1）。整进程上界修后 124.14MB（H 批，−24.7MB）留痕 | ✅ **模块场景增量达标**（2424KB ≤32MB）；口径注记=进程级增量代理（非严格模块隔离，探针进程内无其他模块活动），整进程绝对值非本项判据 |

> 兜底口径（tech:541）执行结果：④原口径=78KB 渲染 ≤100ms（PRD 详情卡体验要求，含首开体验）；**用户裁 c 维持全口径不拆尺子**（b 与 PRD:391/398「超标改懒渲染而非抬尺子」冲突已否），I 批 vendor 按需估高后**首开 24.36ms/稳态 1.93ms 全口径达标**，修后复测回填报绿（非改尺子）。⑤模块口径 I2 补采样口后**增量 2424KB ≤32MB 达标**（进程级增量代理口径如实注记）。本表所有数字均有 evidence 日志溯源（c-render-probe-i0.log/c-render-probe-final.log），禁臆造数填卡。Release 档未跑、136KB 文档 4MB cache 门为推算未实测（[INFERENCE]），列风险未验证项。

1. **单次整次调用成本（含 `on_start`）**：对调用点（`iteration_list`、`pool_search` 首屏/第 2 页、`pool_trace(need14, events_limit=0)`、`clue_fetch(need_id=14,status="all")`、`doc_list`、`doc_get` 78KB）用 `steady_clock` 测「进程启动 + 两行 stdin + on_start + 工具 + 回包」整次毫秒；样本 = 本仓（14 needs）与 zcode 规模临时副本（148 needs / 39 docs / 80 clues / 1475 events，**复制到临时目录，不写原项目**）。对照目标（首屏 ≤1.0s、加载更多 ≤300ms、trace ≤400ms、文档 ≤300ms、检索 ≤400ms）。
2. **组合调用整次时长（整卡目标）**：
   - 首屏整次 = `iteration_list()` + `pool_search(...)` 两次顺序调用（目标 ≤1.0s）；
   - 详情整次 = `pool_trace(id, events_limit=0)` + `clue_fetch(need_id=id, status="all")` 两次读调用组合（R-13 单源；组合目标 ≤400ms，渲染另 ≤100ms，按 §12.3 判定是否超）；
   - 写成功整次 = `pool_add` 成功 + 重读当前视图（`pool_search` 默认页）+ `pool_trace` 直达新条目（目标 ≤600ms+后续，超则按预案）。
3. **大库首次写（含报告生成）**：临时副本使 `pool-report.html` mtime 超过 30s 防抖窗，测一次 `pool_add` 整次耗时（含 `_regen_side_products` 全量报告生成 + 投影重写）；对照写目标 ≤600ms / 超时 10s。
4. **78KB Markdown 渲染**：用 EUI `markdown` 组件渲染 zcode 最长文档（78258 字符）测布局/绘制耗时（目标 ≤100ms，PRD §9 明细）；重复切换文档 3 次取中位。
5. **`on_start` 扫描与投影重写**：测 148 needs 库上只读调用 `on_start` 增量；对照整次目标；同时记录 stderr 投影失败提示（不展示给用户）。
6. **启动 / 探测开销**：python 探测（单候选冷/热、含 2s→4s 重试路径）、插件目录定位、路径解析与探测（目标 ≤100ms）。
7. **内存 / 线程**：打开列表 + 详情后测模块 RSS 增量（目标 ≤32MB，全局 220MB 内）；核对常驻线程 1、一次性子进程峰值 1、DetailCache ≤8 条；空转 CPU 观测。
8. **交互 / 页切换**：probe 计时折叠 / 选中 / 筛选 / 页签切换（≤50ms / ≤20ms）。

### 12.3 超标预案（先砍功能 / 重排；预算上调见 §16）

- **常驻评估触发线（定论）**：验收线 = PRD §9（读整次 ≤1.0s、加载更多 ≤300ms、写 ≤0.6s）；触发评估常驻 = 连续 2 次超目标 50%，或实测每次只读调用均触发投影写盘；常驻只省 ≈46ms python 启动、**不省 `on_start` 扫描**（R-40），须先实测 `on_start` 占比再决定是否重排 PRD §9（常驻条件预算 25MB/1 线程另计）。
- 整次读调用超目标（首屏 / 加载更多 / 详情两调用 / 文档 / 检索）：先关掉冗余调用（同次进入不重复 `iteration_list`；详情 30s 缓存；检索防抖合并），仍超 → 按上述触发线评估常驻并重排 PRD §9。
- 大库首次写超 600ms：报告生成在工具内（`pool_report.py` 30s 防抖），本模块不绕开工具；措施：仅提示/重排写预算（PRD §9 注），或向用户确认是否调 `POOL_REPORT` 旁路（当前口径不设，仅回问）。
- 78KB Markdown 渲染超 100ms：按 PRD §9 注改按需 / 懒渲染（分段布局，滚动到视口再渲染）并重排预算。
- 内存超 32MB：`DetailCache` 已定上限 ≤8 条 LRU（§6.3），按缓存实测贡献定位；仍超则收紧为「只留当前选中条目」（不再引入新问号决策）；行数据按页加载已天然有界。
- 代码行超预算（**已执行路径**）：实测 5900 > 3700 → 先执行减法（F7 已做：删非必要状态、合并小文件、不新增抽象）→ 仍超 → 2026-12-26 老板令「3700实现不了，就提高预算」+ 口令「确认 #14」预登记 → v7 合计落定 ≤6200（余量 ≈5%），见 §12.1 / §16；后续再超仍按减法优先，需再上调须新决策。

#### 12.4 框架能力增量（EUI-NEO 本批；单列，不计入池功能预算）

- 来源（终值，基线 0175522f）：`git diff 0175522f --numstat -- EUI-NEO/` = **11 文件 +292/−30**（markdown.h / tooltip.h / dsl_builder_base.h / dsl_core.h / dsl_runtime.h / dsl_ui.h / text_layout.cpp / text_measure.cpp / runtime_input.h / runtime_instances.h / runtime_update.h；增量来自 F/G/H/I 批，I 批 markdown.h 按需估高 +163 行）。过程快照 9 文件 +132/−15、10 文件 +140/−19 仅留审计。
- **不计入池功能预算理由**：本批 EUI 改动为框架共用面（tooltip 延迟 / 多行 / 省略号 overflow，由池悬停提示需求催生，其它模块可复用），计入会跨功能重复计行；池功能预算口径只计 `src/module_pool/` 全 24 文件（§12.1.1）。本批单列留痕，不计入 ≤6200 合计。

---

## 13. 实施分批建议（2–4 批；单批 ≤5 功能点；依赖序）

| 批 | 功能点 | 主要文件域 | 同批测试 | 依赖 / 说明 |
|---|---|---|---|---|
| B1（骨架 + 通道 + 项目） | F-01 选项目 / 路径解析 / 库识别；F-02 最近项目存储 + 弹层 + 切换；通道客户端（目录发现 + 探测 2s/4s + bootstrap + 协议边界 + 错误映射/超时）；注册接线（PageId / app_registry / main / settings / CMake）；空态 + 首开错误条 | `src/module_pool/{pool_module,pool_page,pool_project_store,pool_tool_client,pool_platform_*,CMakeLists}`、`src/core/module_interface.h`、`src/app_registry.h`、`src/main.cpp`、`src/module_settings/*`、`CMakeLists.txt` | 单测 **1、2、3、6、11**（路径 / 通道 / 错误映射 / LRU / 布局公式）；probe 格 1/2/5；集成夹具初始化（插件自身 schema）+ 路径解析 | 无前置；首批需实测 bootstrap 中文 / 空格 / 引号路径在 Win + macOS 真机的转义与 EOF 稳定性 20 次；B1 后按文件行数校准预算 |
| B2（列表 + 详情只读主路径） | F-03 列表 + 五筛；F-04 分页 + 加载更多；F-05 详情 + 事件时间线（`pool_trace` + `clue_fetch` 两调用）；F-06 文档 / 线索视图 + Markdown；F-07 关联五分区 + 折叠 | `pool_view_state`、`pool_list_view`、`pool_detail_view`、`pool_overlays`（tooltip / 弹层复用） | 单测 **4、5、9、10**（分页 / 缓存 / 投影 / 查询配方）；probe 格 7/8/9/14/15/23；集成列表 / 详情 / 文档 / 线索 | 依赖 B1 通道与状态骨架 |
| B3（检索 + 新增 + 状态收口） | F-08 检索三视图 + 防抖；F-09 新增表单 + 校验 + 直达；F-10 迭代门；F-11 状态 / 超时 / 降级收口；预算实测回填；全量一次 | `pool_view_state`、`pool_page`（唤醒线程）、`pool_overlays`（表单）、`pool_tool_client` + 测试 / probe / 实测记录 | 单测 **7、8**（防抖 / 表单+迭代条）；probe 格 10/16/17/19/20/21；集成写成功 / 迭代门 / 只读两形态 / 版本门 / 条目不存在或已删除；§12.2 实测 8 项 | 依赖 B1+B2；B3 完成后一次全量，之后修复只定向 |

- 每批 ≤5 功能点；功能与测试同批写全；每批只做构建通过（`--dev --no-test --no-run`），B3 收口后一次全量。
- 预算实测（§12.2）放 B3（全部功能可见后；大库写入需完整表单路径）。

---

## 14. 风险与待确认（含 FA7 码点 / 线索反链 / 宿主 MCP 复用）

| # | 项 | 现状 / 风险 | 建议默认 / 处置 |
|---|---|---|---|
| 1 | 侧栏图标 `fa-table-list` U+F00B | 设计稿要求实现前对 EUI-NEO 内置 FA7 Free-Solid 字体表核实码点；未核实前登记表该列可能显示缺字形 | 实现时对 EUI-NEO 字体表核实；不对则换同义字形并回写设计稿 §1.1（不阻塞方案卡） |
| 2 | 线索反向取代关系（「取代了 #M」） | 工具只有单向 `superseded_by`（`pool_ops.py:733-739`），无一次返回反链 | v1 不做（设计 §12-7 推荐、§10 #10 已定）；后续如需由工具加接口 |
| 3 | 宿主 MCP 复用 | recon E 实查：DevDesk 现无 stdio MCP 客户端（`module_mcp` 是服务端）；宿主是否另行给 DevDesk 暴露池工具属运行时不可见 | v1 不做运行时探测分支（PRD Q-13/R-31）；保留「后续引入客户端再评估」一句话，不写代码 |
| 4 | 插件缓存目录定位 | PRD R-41 v6：v1 只认 omp 缓存布局；主路 `installed_plugins.json` + 回退前缀目录 `last_write_time`；其它宿主（claude/zcode 等）未侦察，列 Q-16 后续 | 只认 omp 布局；找不到 → ToolMissing（§7.2 插件工具缺失），查找路径写日志；若后续需要其它宿主按 Q-16 补探测序 |
| 5 | bootstrap argv 转义 | Windows `CreateProcessW` 命令行引号规则（`process_runner_win.cpp:82`）与中文 / 空格 / 引号路径；macOS 透传；EOF `cancel_futures` 残余竞态 | 审计已实测中文+空格 40/40≈0.17s（方案 A 已定）；B1 首批真机实测 Win 引号/中文/空格 + macOS 真机 + EOF 稳定性 20 次；不加平台 env 备选（§4.4） |
| 6 | `PageId` 插位 | 后续枚举值 +1；存在有穷举 switch 的 probe（`wallpaper_probe.cpp:335-336`）与登记表一致性测试 | 连带改动清单 §4.2 同步补 case / 更新断言；枚举不持久化 |
| 7 | 线索分区有效性 | PRD R-13 v6 已定单源 `clue_fetch(need_id, status="all")`（`is_current` 透传，零本地复刻）；`pool_trace` 增 `is_current` 列后续确认项 | 详情两读调用整次成本列 §12.2 必测；插件升级后回归 `clue_fetch` 字段 |
| 8 | `ITERATION_EXPIRED` 文案参数 | **静态定论**：`iteration_list().current` = 当前迭代摘要（含 `name/start_at/end_at/state/counts`，无当前迭代为 `null`），`rows` 全部未删迭代（§2#25）；无需回退 `rows` | 取 `current.name/end_at`；无当前迭代按 PRD §4 橙条；B3 集成断言 |
| 9 | `on_start` 副作用 / 大库写 | 每次只读调用都会全量扫 needs（≈R-40）；大库首次写触发全量报告生成（30s 防抖失效时） | §12.2 必测（含组合调用）；超目标按 §12.3 触发线重排 / 回问 |
| 10 | 只读库错误无 code | 定论：`readonly database` → §7.3 只读拒绝；写 `unable to open database file` 且本地探测读正常 → 同归只读拒绝；读 `unable to open database file`（已打开）→ §7.2 池库缺失降级；其余 `isError` 走 R-24 | §10 #9 已定；集成夹具两形态；建议插件后续补 `code=DB_READONLY` |
| 11 | 双平台真实样本 | 本机为 Windows，macOS 侧只能静态对照；UI probe 在 macOS 需真机跑 | 收口全量在 Windows 实跑；macOS 由 release/真机验证（AGENTS 双平台纪律），风险如实披露 |
| 12 | 预算合计（v6: 3700 行；v7: ≤6200 行） | PRD v7 §9 已重排（通道 ≤280、检索 ≤300、文档/线索 ≤420，详情两调用组合 ≤400ms）；**v7 按 2026-12-26 老板令上调至 ≤6200 行，旧 3700 校准基线作废（见 §16）**；额度是上限，按文件实测校验（§4.1.1）、同文件多卡不重复计行 | 采用 §4.4 A 零平台改动；实现减法优先；超时先回填并重排，再上调须新决策（§12.1 注 / §12.3 / §16） |

---

## 15. 方案确认与审计节点

- 本卡落池台账 `docs`（type=tech，slug=`pool-module-visual-tech`，need_id=14）；`doc_get(slug)` 可回读即达标。
- 后续硬节点：matt + ponytail 双审计 → 吸收 Must fix / 表态 Should·Nice → 用户口令「确认 #14」→ 主会话 `pool_update(id=14, confirm="pool-module-visual-tech@v<N>")` → 方可派 developer 实现。
- 实现凭本卡 §4/§5/§6/§7/§11/§12/§13 开工；§10 已全部落定（无待确认），后续确认项（Q-16 其它宿主布局、插件 `pool_trace` 增 `is_current`）若在实现期遇到，不得就地编造，回 PM / 主会话。

---

## 16. 决策记录（预算上调溯源，2026-12-26）

- **老板令**：2026-12-26 原话「3700实现不了，就提高预算」→ 预算合计上限由 ≤3700 上调至 **≤6200 行**（代码行口径 = 全 24 文件非注释非空代码行；上限含 ≈5% 余量，显式写明不隐含）；注释 ≤600 不动（终态实测 83）。裁决单源：`evidence/20261224-pool-module-design/budget-calib-prep.md` §八（1–8 条）。
- **口令预登记**：用户口令「确认 #14」预登记在案（池 note 留痕）；本决策不重议；v7 落池前置 = 补修批回单 + 主会话复数三指标（防在飞漂移）+ §12.2 ④⑤回填齐。
- **R2 / R3 预算发现链**：
  - R2 报告预算轴（`evidence/20261224-pool-module-design/code-review-r2.md`）：功能代码 5777 vs 3700，超 +56%；R2 记「23 文件」。
  - R3 闭合表（`evidence/20261224-pool-module-design/code-review-r3.md`）：预算轴 P1 待 v7 落定；减法 F7 已做（删非必要状态 / 合并小文件 / 不新增抽象）。
  - 预算校准实测（`budget-measure.md`）：①首屏 152.4ms ②详情组合 12.2ms ③大库写 26.2ms ④稳态渲染 3.97ms（修前 130.2ms）全达标；⑤整进程上界 124.14MB，模块口径未实测+台账。
  - 主会话终态复算（I 批后，卡内修正命令）：24 文件 wc 6463 / 代码 5933 / 注释 83 / 空行 447；对 ≤6200 余量 267。过程参照（旧命令/时点差）：G 批前 6402/5876、prep 6426/5900、dev 6382/5881、H 批后 6458/5928 仅留审计。
- **R2 更正注记（6274 → 6298）**：R2 记 `wc -l` 6274 系修前树（9f7c69ae）24 文件末行均无换行，`wc -l` 每文件少计 1 → 修前真值 **6298**（恰 = R2 自己 5777+79+442）；R2「23 文件」与实测 24 文件（含 `CMakeLists.txt`）差 1。v7 统一「24 文件」口径，不追改 R2 报告。
- **EUI-NEO 增量**：框架共用面，不计入池功能预算，单列见 §12.4（终值 11 文件 +292/−30，基线 0175522f）。
- **终值已填**：卡面唯一数字 = 主会话 I 批后卡内修正命令复算（§4.1.1 / §12.1.1 / §12.2.1 / §12.4 已回填）；④全口径达标（首开 24.36ms/稳态 1.93ms）、⑤模块场景增量 2424KB 达标（进程级增量代理口径注记）。

### 16.1 留槽回填清单（2026-12-26 I 批后，主会话复算）

1. §4.1.1 终值：24 文件 wc 6463 / 代码 5933 / 注释 83 / 空行 447（卡内修正命令复算，I 批 +5 行）✅
2. §12.1.1 终值：代码 5933 / wc 6463；对 ≤6200 余量 267 ✅
3. §12.2.1 ④：**I 批后全口径达标**——首开 24.36ms（修前 435.33ms）/稳态 1.93ms，均 ≤100ms；c 路线（vendor 按需估高）执行完毕，I0 确证 parse 7.33ms、估高占 ~93% ✅
4. §12.2.1 ⑤：**I2 采样口补后模块场景增量 2424KB ≤32MB 达标**（进程级增量代理口径注记）；整进程上界 124.14MB 留痕 ✅
5. §12.4 EUI 终值：11 文件 +292/−30（基线 0175522f，I 批 markdown.h 按需估高）✅

### 16.2 ponytail 独立审计（硬节点，2026-12-26）

- 审计人：code-reviewer（CodeReviewV7Audit14，只读，读 skill://ponytail 标准）；报告：`evidence/20261224-pool-module-design/tech-v7-ponytail-audit.md`。
- 结论：须吸收 Must 后定稿——决策 1–8 本体成立。Must 3 / Should 3 / Nice 3，**全吸收**（无拒绝项）。
- Must：M1 逐卡额度合计 3700 与总行 6200 不等 → 注「逐卡为 v6 参照，唯一硬约束 = 合计 6200」（§12.1 注）；M2 计数命令末行换行敏感（每文件少计 1）→ perl 尾加 `$_ .= "\n" unless /\n\z`（§12.1.1 已修；审计实测修正值 5908/6436 为 G 批中快照，终值另复算）；M3 PRD §9 仍 3700 双单源 → 声明「自 v7 起本卡 §12.1 为唯一权威口径」（§12.1 标题）。
- Should：S1 余量写基数 / 用途边界 + 超即回问（§12.1 注）；S2 §12.4 EUI 快照数与现行树不符 + 「全模块受益」偏强 → 终值留槽 + 措辞收敛（§12.4）；S3 ③大库写报告生成副作用未验 → 判「部分达标」（§12.2.1）。
- Nice：N1 命令已知限制入注（字符串内 /* 实测 0 处）；N2 ②判定明写「不含渲染」；N3 漂移注记加「旧数仅留审计」。
- 核过成立面：老板令 + 口令溯源、「不抬合计」改写忠实、6200 余量可覆盖约 2 轮收口修复、§4.1 不补造估行、EUI 不计入、④⑤未测不报通过符合 tech:541。

### 16.3 设计令与 P0 收口决策（2026-12-26，H 批后补记）

- **用户 H2/H3 设计令**（单源：池 note 用户三令；不重议）：
  - H2 自绘浮层加大值（原设计稿偏小，用户可用性直令）：宽 380 / 行高 56 / 底行 52 / 主按钮高 ≥44 / 内边距 12 / 补内滚；跳过 ui-ux-designer 门理由 = 用户直令 + 诊断给值。
  - H3 左侧列表悬浮全文提示移除（含 placeholder 去除）；**R-04 列表面作废**；详情标题 hover 全文提示**保留**（§7 第12条悬停全文口径仅保留详情面/线索等非列表项）。
- **P0 点击条目卡死根因与修法链**（证据：`evidence/20261224-pool-module-design/freeze-rootcause.md`）：
  - 主因 A：文档子详情将 78KB Markdown 以无视口裁剪、无分段方式每次 compose 全量建树（`markdown.h` 默认 `viewportEnabled_=false`，逐帧触发面：点击/焦点/hover 置 `composeRequested_` → 重新 `composeFrame()`）；G9 探针 78KB 稳态 compose 中位 130.2ms（Debug，`r3-fix-probe.log`），首次打开还要加解析与首次 inline 布局。主因 B：详情 `pool.detail.r1` 无 `.contentKey` / 无 `.contentHeightProvider`，每次 compose 两次 scratch 全量测高。主因 C：`pool.detail.body` 大文本单节点整页 wrap。内存 538MB 归因仅可证重复全量分配，是否泄漏待确认。
  - 排除的候选：tooltip 覆盖振荡 / G4 重绘循环 / F1 布局唤醒循环均为伪证，修法不动 hover/tooltip/G4。
  - 修法链（H 批，唯一写码者 DevFixHNeed14）：落共用层 EUI-NEO 现成能力接线——`.viewport(...)` 视口裁剪 + `composeOnScrollOffsetChange` + `contentKey`/`contentHeightProvider`；条目正文分段/视口文本；探针补硬阈值断言（首开、稳态帧时上界、节点数/`buildCalls` 上界）。④⑤终值已复测回填 §12.2.1（④稳态 3.97ms 达标/首开另列；⑤整进程上界 124.14MB/模块口径未实测+台账）。
- **复用缺口注记（收口复盘回改候选）**：§7.13 原文「复用 EUI `markdown` 组件完整渲染」只规定了裸路径，**漏核 `module_markdown` 既有块级资产**（`md_block_model` 块级切分 + 增量对齐）；因模块隔离禁 `pool`→`module_markdown` 依赖，修法落共用层接线（vendor `components::markdown.viewport` 吸收同等效果，长期预案见 §12.3）。回改候选：§7.13 补「共用层视口/分段能力优先于裸路径」口径，并在收口复盘核 `md_block_model` 是否提升为共用层资产。
- **§12.2.1 终态（H 批后）**：①152.4ms ②12.2ms ③26.2ms 全达标；④稳态 3.97ms 达标 / 首开 343–573ms 未达 ≤100ms（超 3.4–5.7×）——主会话初裁「卡面口径=稳态渲染帧时」被 advisory 纠正为改尺子（PRD 详情卡渲染 ≤100ms 属体验要求，用户痛点即首开），已改如实双列 ⚠ 部分达标。⑤整进程上界 124.14MB（−24.7MB），模块口径未实测+台账，不报通过（tech:541）。
- **④口径裁决=c（用户 2026-12-26，审计后拍板）**：a/b/c 三选项经独立审计（`render-caliber-audit.md`，code-reviewer 只读）出结论推荐 c——首开成本 85–95% 在全篇估高（`markdown.h:2639-2659` 对 1690 块全量真实折行，~49K 次 shaping 无 memo；parse 小头待 I0 实测确证）；78KB 非极端样本（本仓 PRD 75.8KB/技术卡 136.3KB，zcode 池 p90=70KB）；vendor 按需估高有本仓已上线先例（notepad debt398，`notepad_window.cpp:1058-1229`），改 ~100–200 行+池侧 20–40 行，`.viewport` 全仓唯一调用方=池详情回归面小，推断首开 →20–50ms（静态推算非实测）。b 拆口径与 PRD:391/398「超标改懒渲染而非抬尺子」冲突已否；a 挂台账没执行 PRD 原文要求已否。**I 批路线**：I0 探针打 parse 计时/inlineCacheBytes 确证（parse>100ms 硬停转裁）→ I1 vendor 按需估高（占位估高→滚入真实折行→校准累计高，滚底对齐回归；offset/provider clamp 两 P2 顺带；4MB cache 门核 cacheBytes）→ I2 ⑤RSS 采样口（selfMemoryKb，模块增量 ≤32MB）→ 断言集（PR-08×3+首开≤100+稳态≤100+RSS≤32MB+cacheBytes 佐证）定向双绿。修后复测回填 §12.2.1 ④⑤，达标才报绿收口。
- **c 路线执行结果（I 批 DevLazyEstimate14，wip 420fdb2cef，2026-12-26）**：I0 探针取数确证审计推断——首开 435.33ms 中 parse 7.33ms（<100ms 硬停闸通过）、inline 全篇估高 layoutMs 405.3ms（844 块真实折行）占 ~93%；I1 vendor 按需估高落地（`markdown.h` +163 行：近似估高 helper 按 CJK≈1em/ASCII≈0.56em、PositionedBlock.measured、recomputeViewportTops/measurePositionedBlock、buildViewport 只精测可见带±overscan、viewportTop_ clamp 顺带修 P2；`pool_detail_view.cpp` +5 行接 contentHeightProvider 顺带修 P2）；I2 探针 selfMemoryKb（+84 行含断言）。终值：首开 24.36ms/稳态 1.93ms/RSS 增量 2424KB/滚底 iters=1 convergedPlanH=65742，定向 182/180/0/2+探针 1/1 双绿。**口径订正**：任务书「PR-08×3（visible 窗≤4/offset 窗≤5/滚动重建≤2）」系主会话转述审计口径名，仓内探针无此文案；实际断言=viewport 块数≤400/滚底对齐/稳态 30 帧 0 重绘，均绿（以探针现有断言为准）。**风险未验证**：Release 未跑；136KB 技术卡 4MB cache 门推算 ~1.4MB<4MB 未实测；异质长文档首滚总高随补测收敛可能有一次高度校准位移（本夹具 iters=1）；RSS 为进程级增量代理非严格模块隔离。

