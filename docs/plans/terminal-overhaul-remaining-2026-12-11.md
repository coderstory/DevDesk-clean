# 终端 TUI 改造：已完成与剩余任务（2026-12-11）

目标：为 OMP / opencode / Claude Code 等 TUI 提供正确、不错位、可交互的终端页；滚动/历史/选区不丢不错；移植 Corta 有价值能力（不做主题编辑器/分屏/无障碍/HTML 终端）。

## 已完成（均在 dev）

| 提交 | 内容 | 池 |
|---|---|---|
| `94115350` | cell 底色 + 独立色板默认色/光标/dim | BUG-577 |
| `5f41515b` | W1：Starting 双 spawn、回看锚定、attrs、web 切 tab 帧污染 | BUG-578 |
| `44d120e0` `4e7fb030` | W2：回看选区复制、视口公式、TAB 稳定 id、列宽/键编码 | BUG-579 |
| `5afb101a` | W3-A：回滚 cell 导出 + 累计推入计数 | BUG-580 |
| `e238c820` | W3-B：历史行按 cell 渲染 | BUG-581 |
| `325f05c7` | 选区文档锚定 + Cmd+A | BUG-582 |
| `f44bafce` | 回滚满上限后视口自动下漂 | BUG-583 |
| `aea0f819` `c8e20184` `7a7880f8` | TUI：单快照一致、鼠标/键盘协议、富文本、光标/交互/滚动 | BUG-584 |
| `b87dc1c1` | 系统等宽字体枚举 + 设置下拉 + 缺失回退 | BUG-585 |
| `5074cf25` | 缩高保留光标下方内容（vendored Corta 分叉）+ Swift 依赖接线 | BUG-586 |
| `1789afd8` | 搜索大小写/正则（UTF-8 按字符）、path:line:col 链接、悬停下划线、选区重写失效 | BUG-587 |
| `70d8bf61` | 内联图片协议（Kitty/iTerm2 静态 PNG/JPEG） | BUG-588 |
| `a4458182` + `82dc80bb` | 移除内置网页终端（设置 tab 5→4、webPort 删除、ADR 0011） | BUG-589 |

上游：Corta PR #656 `fix/reflow-preserve-below-cursor`（OPEN/MERGEABLE，含回归测试与 CHANGELOG）。

## 剩余任务

### W1 稳定性包（开发中，BUG-590）
- 正则 GUI 安全护栏：拒绝嵌套量词（`(a+)+`）回退子串，保留 `regexFallback` 提示。
- 搜索正则编译缓存：`findMatchColumns` 每帧每行不再重编。
- 零长命中一致：`collectMatchLines` 与高亮口径一致（`^` 不计命中，`a*` 仍命中）。
- mac 回滚默认对齐 1000（CortaBridge 传 `scrollbackLimit`，与 `kScrollbackDefault` 同值）。
- `third_party/Corta/FORK-DIVERGENCES.md`：三处分叉与升级合并步骤。
- 验收：构建 + `terminal search` + `terminal` 套件全绿。

### W2 OSC133 Shell 集成（BUG-591）
- 引擎已解析命令边界（`A/B/C/D`），桥导出命令记录（行号、退出码、状态）。
- 页面：跳上/下一命令（快捷键 + 右键）、复制上一条输出、滚动条状态点（失败标红）。
- 测试：命令边界导出/页面跳转几何；探针验元素与快捷键；alt-screen 边界不回归。

### W3 OSC8 显式超链接（可选，BUG-592）
- 引擎导出 OSC8 目标，页面悬停显示真实目标而非文本猜测；保留现有文本扫描作为 fallback。

### 收口（BUG-593）
- 唯一一次全量：`bash scripts/build-test-run.sh --no-run`，然后 `ctest --test-dir build -L probe -j6`；修红后提交。
- 交付三问：老库升级（设置键删除后旧库重写）、真实网关（与终端无关）、目标平台真机（探针层可达；打包受本 checkout 缺 `platform/macos/build-app.sh` 限制，`/Applications/DevDesk.app` 为 12-10 旧包）。

## 已知限制（明账）
- 图片：raw RGB/RGBA 与 GIF 跳过；Retina 非 cells 尺寸未接 backing scale；Windows vterm 无内联图片。
- 三击按终端列宽而非逻辑折行（缺 wrap flag 契约）。
- 正则不支持跨行；单行 8KB / 模式 128B 上限；有界但仍非线性引擎。
- web 终端已删除（ADR 0011），设置页 tab 固定 4 个。
- `docs/pool/pool.db` 为本地任务台账，按仓库约定不提交。

## 状态更新（2026-12-11 收口）

- **W1 稳定性包：完成**（`c1fb3146`，BUG-590）：正则回溯护栏、wregex 编译缓存、零长命中口径、mac 回滚默认 1000、Corta 分叉文档。
- **W2 OSC133：完成**（`e00a47a9`，BUG-591）：命令记录导出、Cmd+Shift+↑/↓ 跳转、右键复制上一条命令输出、滚动条失败标记；`endRow` 按上游排他语义收口。
- **全量门禁：完成**：doctest 2570（2561 passed / 0 failed / 9 skipped）；Windows 交叉编译守卫 483/483（补 `99502ae7`，BUG-594）；全量探针 67/67（含跳过登记）。
- **W3 OSC8：本批不做**（BUG-592 留池），避免把唯一一次全量拖成两次。
- **打包 / 真机 UAT：仍阻塞**：`platform/macos/build-app.sh` 与 `platform/macos/Info.plist` 从未进 git（全历史零记录），本 checkout 缺失；可按 `docs/MACOS-APP-BUNDLE.md` + `/Applications/DevDesk.app`（12-10 旧包）重建，待授权。
- **上游 PR #656**：OPEN/MERGEABLE，等待 review；合入后删本地 reflow 分叉。

## 二次收口（2026-12-11 晚）

- **W3 OSC8：完成**（`4d96b233`，BUG-592）：cell hyperlink id/URL 导出；悬停真实 URL + 提示卡、hover 每帧重验；点击用 OSC8 目标；无 OSC8 回落文本扫描。
- **打包脚本：补回**（`9c797e8c`，BUG-595）：`platform/macos/{Info.plist,build-app.sh}` 从旧包与文档恢复，真实 `build/` 组装 + ad-hoc 签名验证通过；门禁内 bundle 维护链已跑通。
- **门禁复跑：绿**（`77fdaf0f`，BUG-596）：doctest 2572（2563 passed / 0 failed / 9 skipped）；std include 927/927；Windows 交叉编译 483/483；探针 68/68。
- **当前仅剩**：真机 UAT（打包脚本已恢复，可出包）、上游 PR #656 review、可选历史压平。真 shell 的 OSC133/OSC8 端到端与 Windows 运行期仍未验证。
