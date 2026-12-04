# AGENTS.md（DevDesk）

DevDesk 开发主仓库的 AI agent 入口：先读这份，再按需进子文档。2026-10-29 结构调整：原外层工作区壳已删除，本仓库自含全部 AI 适配件；EUI-NEO 由同级目录改为仓内 submodule。

## 一、仓库布局与 EUI-NEO submodule

本仓库 = **DevDesk** 应用（C++20 / CMake）。`EUI-NEO/` 是 git submodule = **EUI-NEO** GUI 框架（C++17：DSL + Runtime + 渲染 + 窗口），URL 指向 coderstory fork。

- 依赖方向只有一个：**DevDesk → EUI-NEO**，反向不存在。
- 接线方式：`add_subdirectory`，路径由 `EUI_NEO_DIR` 指定（默认即仓内 `EUI-NEO/`，脚本与 CMake 自动定位）。
- EUI-NEO 用的是 **coderstory fork**（远多于上游的本地提交：原生标题栏主题联动、窗口材质贯通、`setScrollOffset`、嵌套弹层 z 序逃逸、dropdown `openUp` 等）。**直接用上游 `sudoevolve/EUI-NEO` 会编译失败**。
- EUI-NEO 仓内 remote：子仓 `origin` = coderstory fork（唯一 remote，`.gitmodules` 所指；双机与 CI 的构建源）。上游 sudoevolve **只作参考、永不 push**（2026-09-28 决策）。
- **跨仓耦合警告**：DevDesk 硬依赖 EUI-NEO 默认分支 HEAD、不锁版本。**先推 EUI-NEO → `fork`，再推 DevDesk → `origin`**；顺序反了 CI 会在 DevDesk 报一个指向错误文件的编译错误（真实发生过）。
- **不锁版本**（2026-11-09 老板令）：gitlink 只是历史记录，取框架一律 `fork/main` 最新——CI 检出后强制 `git submodule update --remote -- EUI-NEO`（`.gitmodules` 已声明 `branch = main`），本地同步 `fetch` + `ff-only`；**不把「升 submodule 指针」当版本管理动作**。
- EUI-NEO 遇到能力缺失，优先在 `EUI-NEO/` 里修（fork），不要在 DevDesk 自造 workaround。EUI-NEO 内有多个历史 feature/fix 分支，动之前先确认所在分支。

## 二、双机同步协议（submodule 版）

主开发在 Windows 机，本机（Mac）可能落后。开工前先同步：

```sh
git fetch --all --prune && git pull --ff-only    # DevDesk ← origin/dev
git submodule update --init --remote              # EUI-NEO ← fork/main 最新（--remote 必带：不锁 gitlink）
```

用户口径：**以远端为准**；确要丢弃本地改动前，先把 `git diff` 备份成 patch 放到仓库外。同步就是同步，发现的问题只报告不动手。

## 三、双平台原生支持（硬约束）

macOS（arm64）+ Windows 11 **都必须是原生可用的一等公民**，不是「先在 macOS 跑通、Windows 以后再说」。

| 维度 | macOS arm64 | Windows 11 |
|---|---|---|
| 平台源码 | `*_macos.cpp` ×16 + `.mm` ×1（EUI-NEO 另有 macos 4 个，Cocoa/ObjC++） | `*_win.cpp` ×31（EUI-NEO 另有 17 个，DWM 原生 API） |
| 共用兜底 | `*_posix.cpp` | — |
| 窗口效果 | 三档原生材质（关闭/半透/磨砂） | DWM 原生 API |
| 数据根 | `~/DevDesk` | `%USERPROFILE%\DevDesk`（`DEVDESK_DATA_ROOT` 可覆盖） |
| 打包 | `.app` + DMG（`scripts/package-macos.sh`） | Inno Setup 单 exe 零外部 DLL（`scripts/package-windows.sh`） |
| 依赖 | Homebrew `openssl@3` | MSYS2 MinGW64，静态链 sqlite3/curl/ssl/crypto |

**平台差异一律拆文件 + CMake 按平台选源。业务代码里禁止 `#ifdef _WIN32` / `__APPLE__`。**
改任何平台相关代码，都要同时想两头；只按当前开发机验证等于没验证。

已知平台不对称红（非回归，别当 bug 修）：macOS FileWatcher 轮询兜底 ×2。

## 四、代码检索纪律（codegraph 优先）

查代码先走 codegraph（仓库根 `codegraph.json`，按符号/调用关系检索），grep 只作兜底全文扫。索引排除 `**/build/**`、`**/build-*/**`、`Testing/**`、`wt-*/**`；**EUI-NEO 一并索引**（跨仓查符号直查，2026-11-03 用户指令：不排除）；新增临时目录要同步进 exclude，别把产物灌进索引。

## 五、构建与测试纪律

> **一律 `bash scripts/build-test-run.sh`（仓库根）。禁止手敲 `cmake -B …` / `cmake --build …`（有门禁硬阻断）。**

脚本封装了手敲必漏的约定：EUI-NEO submodule 自动定位、ccache 两个 launcher 参数、`OPENSSL_ROOT_DIR` 平台差异、发布形态守卫（Windows 单 exe/零外部 DLL）、模块隔离守卫、并行度封顶 `DEVDESK_JOBS=6`（need#324 老板令 2026-11-18 由 3 上调）。

| 开关 | 作用 |
|---|---|
| `--clean` | 全量重建（默认增量） |
| `--release` | Release，构建目录切到 `build-release/`（与 Debug 互不覆盖） |
| `--dev` | **开发内循环**（2026-11-26 老板令）：增量构建 + 定向 filter；**开发阶段只编译不跑用例**（测试代码同批写全）——doctest 全量/probe/守卫链/启动全不跑；**N 个功能全部开发完毕后只不带它完整跑一次**，之后修复阶段只跑定向 filter |
| `--no-test` / `--no-run` | 跳过测试 / 不启动 app（守卫链仍跑） |
| `--install` | 仅 macOS：重组 `.app` 装到 `/Applications`，装完校验 sha256 |
| `--filter X` | 只跑描述含 X 的用例（支持 `file:子串` 按源文件圈定） |

**开发/测试节奏（2026-11-26 老板令，取代 2026-11-01「阶段节点跑全量」口径）**：
- **开发阶段只做编码**：业务功能与测试代码同批写完；每个功能块只保证**构建通过**（`--dev --no-test --no-run`，测试目标一并编译），不逐任务跑用例、不跑红绿。
- **N 个功能全部开发完毕后，只跑一次全量**：doctest + probe + 守卫链（`bash scripts/build-test-run.sh`，不带 `--dev`）。一个开发批次只允许一次全量。
- **全量之后的修复阶段只跑定向用例**（`--filter 用例名` / `--filter file:子串`），不再重复全量。
- **例外**：发版/CI 门禁，或改动涉及构建接线/平台底座，才允许再加一次全量，并在汇报中写明原因。
- **禁止直接调用 `cmake` / `cmake --build` / `ctest`**（门禁硬阻断）：构建与测试一律经 `scripts/build-test-run.sh`；UI probe 走既有 `ctest -L probe` 例外；并发构建用 `scripts/with-build-lock.sh` 串行。

**本机安装/更新口径（2026-11-03 老板令）**：没有特别说明时**不走 Release、不打包**——关闭 app 后直接把 Debug 产物（`build/DevDesk.exe` + `build/assets/` + `THIRD-PARTY-NOTICES.md`）覆盖复制到用户安装目录 `%LOCALAPPDATA%\Programs\DevDesk\`，装完校验并重启。Debug 产物不存在/过期就先 `bash scripts/build-test-run.sh --dev` 构建。**Release 构建与安装包（`scripts/package-windows.sh` / Inno）后续只在 CI 做**，或用户当次明确要求时才做。

其它脚本：
- `scripts/check-module-isolation.sh` — 模块隔离静态守卫（退出码 0 通过 / 1 违规 / 2 环境错，不静默绿）
- `scripts/check-consistency.sh` — 一致性检查（macOS 走 `screencapture`，需终端「屏幕录制」TCC 权限，已授予）

接线变更 / 换平台后必须 `rm -rf build build-release` 重建：CMake 缓存里锁着旧路径/旧平台产物。

测试基线：**用例总数以运行输出 `Total:` 为准，不要在文档写死**。

**五维预算纪律（2026-11-22 老板令「抠门开发」need380）**：功能代码量 / 注释量 / 执行周期 / 内存使用 / CPU 使用按**功能与 UI 卡粒度**卡死，减法优先（少即是多；0 用户项目默认拒兼容、默认准删）。预算上限（Debug 实测基线 2026-11-22）：冷启动首帧 ≤1400ms（首启冷缓存档 ≤2800）/ 主界面就绪 ≤1800 / 稳态 RSS ≤220MB / 空转 CPU ≤2%（操作后 2s 回落）/ 页切换 ≤20ms / 典型操作 ≤50ms / 主二进制 ≤60MB / .app ≤75MB / 线程 ≤36。落地口径：需求方案卡 / tech 卡必须带五维预算段（按功能/UI 卡逐行）；code-review 审计加预算轴；注释只写 why/契约不复读 what；新功能先问「能不能不新增 / 复用 / 删旧的换」。内存自动门（ASan 峰值阈值）为已知缺口，另票补。

## 六、架构约束（DevDesk 4 层）

```
main → module_*（Router 页面模块 + 独立子窗）
           ↓
       core（Result / paths / sqlite_db / logging / theme / router）
           ↓
       platform（http_client / http_server / credential_protection / json）
           ↓
       EUI-NEO（submodule）
```

- `module_*` 之间 ❌ 不可互相依赖
- `core` ❌ 不依赖 `platform`，❌ 不调用 EUI-NEO 运行时行为（header-only 类型桥接例外：`eui::Color` 值类型 / `Ui`/`Screen` 签名透传 / `component_theme.h` 纯映射）
- `platform` ✅ 可依赖 `core`
- **不抛 C++ 异常**，错误统一走 `Result<T>`（`src/core/result.h`）
- Router 页面模块在 `src/app_registry.h` 一行登记，顺序 = 注册顺序 = 侧边栏顺序；**枚举以 `kModuleRegistry` 为准**（当前：home / markdown / git / todo / schedule / claude_proxy / wallpaper（平台能力不支持时不注册）/ mcp / terminal / settings / about；need#533 R1b 起智能体不再独立成页，任务区并入 MCP 页）。

## 七、编辑边界

**仓库外归档，不要在仓库内重建**：
- 原 `/Users/coderstory/dev/gui` 工作区壳的产物/归档（claude_proxy 安全审计、EUI-NEO PR 文案、splash 交付、zpatch 拷贝等）已于 2026-10-29 清理，备份在 `/Users/coderstory/dev/gui-archive-backup-20261029/`（目录 + 同名 .tar.gz）。

**可写**：本仓库全部（含 submodule `EUI-NEO/`，其在 main 分支）。

## 八、协作方式

- 用户**不熟悉 C++**，纯 AI 开发。代码对用户不可见，反馈走：文档 / 中文日志 / 截屏 / 测试结果。
- 文档驱动：权威 spec 在 `docs/superpowers/specs/`，实现前先读。
- 待办与剩余决策：`docs/superpowers/plans/2026-09-22-backlog.md`；其余事项一律走 `docs/pool/` 池库（TODO.md 已于 2026-10-31 退役删除）。
- commit 前缀：`feat:` / `fix:` / `refactor:` / `docs:`。
- **不要阶段性汇报**：完成一个小阶段就停下来汇报会被用户明确否定（说过两次）；把整个任务做完、测试跑绿再一次性汇报。汇报极简（编号+一句话结论），细节与证据写进清单卡文件并给路径。

## 九、文档入口

| 文件 | 内容 |
|---|---|
| `CLAUDE.md` | DevDesk 完整开发指南（工具链、构建约定、架构约束、EUI-NEO 能力盘点） |
| `docs/superpowers/specs/` | 设计与需求 spec（权威） |
| `docs/EUI-NEO-CAPABILITIES.md` | EUI-NEO 能力盘点，遇 UI 问题先查 |
| `docs/USER_GUIDE.md` | 使用说明 |
| `EUI-NEO/docs/` | 框架侧文档（DSL / 组件 / 布局 / 事件 / 动画 / 渲染后端 / 平台能力 / 集成指南） |
| `EUI-NEO/CONTRIBUTING.md` | 框架提交规范 |
| `DOCS-CONVENTIONS.md`（仓库根） | 文档目录地图；通用命名 / 骨架 / 写作规范权威在 devflow 插件模板 |
| `.zcode/` | 本项目 AI 适配件（见 §十）；角色与流程 skill 由 devflow 插件供给 |

## 十、AI 开发作业纪律（流程权威在 devflow 插件，激活由其 SessionStart hook 自动注入）

> 通用规则（S/M/L 分级与裁决、卡片链、完成定义 = 证据物实操实证、检索先行与 POC、代码负资产与最小 90%、注释与测试纪律、8 角色白名单 + 项目 `.claude/agent-whitelist` 登记角色）的权威定义在 devflow 插件（`ask` / `consolidate` / 8 角色），每个会话由插件 hook 注入激活提示，本节不复制。以下仅**本项目特有**约定：

- **检查点提交**：长任务（>3 文件）每完成一个环节，把本次任务相关文件以 `wip:` 临时 commit，收尾 squash 为单个 `feat:` / `fix:` / `docs:` commit；`git add` 前先 `git status` 确认不含他人未提交改动。
- **提交归属（git 钩子硬门）**：装了 devflow 四件套（`.git/hooks/`）后，含代码的提交须带 `[pool:need:N]` / `[pool:bug:N]` / `[pool:debt:N]`，消息体带 `Tests:` / `Evidence:` 两行（证据文件在仓根 `evidence/` 下、不早于最新改动）；`chore` / `docs` / `wip` / `style` 前缀豁免；单次提交 >30 文件、新增 gitlink 拒。
- **需求全流程纪律（老板 2026-10-31 令，2026-11-01 老板纠正措辞）**：需求**一条一条**处理（按条切不按天切：前一条走完流程再开下一条，不并行不打包）；每条需求走完整流程 = 需求分析 → 调研 → 技术方案 → 开发 → 测试 → 审计；**产物独立审计门与选面权威在 devflow ask skill**（不是只审代码）。
- **Agent 评测任务集**：`docs/research/agent-eval-tasks.md`——真实失败当次入库、连续 5 次全过毕业为回归任务；复盘时读子代理完整汇报（transcript）。
- **文档规范**：通用权威在插件 `devflow-ops` 的 docs-conventions 模板；本项目路径见 `DOCS-CONVENTIONS.md`。

## 十一、本项目 AI 适配件（仓库自含；通用能力全部在 devflow 插件，零副本）

| 适配件 | 内容 |
|---|---|
| `.zcode/config.json` | 项目门禁（PreToolUse）：手敲 cmake ❌、写产物目录 ❌；脚本在 `.zcode/armory/gates/pre-tool-use.sh`；8 角色白名单与 SessionStart 激活由插件 hook 供给 |
| `.zcode/armory/evidence-capture.sh` | 自包含证据采集副本（ZCode 侧）；证据归档 `evidence/`（已 git-ignore），路径写回测试清单卡 |
| `.zcode/cheatsheets/platform-file-map.md` | 平台拆分文件映射（含 ⚠ 无 posix 兜底族），改平台代码前先查 |
| `.zcode/lessons/<role>.md` | 角色经验沉淀：一事一行带日期与来源，与既有规则重复不记 |
| `.claude/settings.json` | Claude Code 侧适配（discipline-reminders / strategy-guard 等跨平台活 hook + 插件开关）。写死 Windows 路径的 ledger-guard.py / uat62-whip.py 死 hook 与 ponytail/code-modernization 启停对冲已于 2026-11-02 清理（备份 settings.json.bak-20261102） |
| `.git/hooks/`（commit-msg / pre-commit / post-commit / pre-push） | devflow git 钩子四件套（不入 git，换机 / 重新 clone 后重装）：提交归属 + Tests/Evidence 硬门、整目录暂存与新增 gitlink 拒、提交收据落 `.devflow/commit-receipts.jsonl`、push 前逐 commit 核对与 20 条上限 |

插件源码 `~/dev/zcode-plugins/devflow`（另机 clone `coderstory/zcode-plugins`）；新项目初始化 / 重跑用插件的 `devflow-ops` skill。**改流程改插件，改约束改本文件 §一~§七。**

## 十二、devflow 内建能力与宿主注记（setup 生成 0.47.0）

- 接口级 E2E（`autoTestCapability`）：off——桌面 C++ 工程，无后端接口面
- 前端 E2E（能力键 `webE2E`）：off——非前端工程，不启用
- guance（`guanceCapability`）：off——无 rs 系服务日志面
- 审计增强：功能完成后多轮深审（`audit` · pdca）；范围漂移 `code-reviewer` · scope-drift
- 合并审计：不启用（非 Java 后端）
- 池台账：`docs/pool/`（pool.db 已 git-ignore）；流程卡入池 docs 表，`doc_get` 取全文
- Claude Code 侧接线：门禁 `.claude/hooks/pre-tool-use.sh`（bash-gate / path-gate，经 `.claude/settings.json` PreToolUse）；证据 wrapper `.claude/hooks/evidence-capture.sh`（归档 `evidence/`，已 git-ignore）
- 宿主注记：派发角色用命名空间 `devflow:<role>`（裸名宿主找不到）；角色模型跑会话默认模型（插件 agent frontmatter 账号绑定串被忽略/回退，属预期）。`.zcode/` 侧同款接线服务 zcode CLI 宿主，两宿主并存互不影响
