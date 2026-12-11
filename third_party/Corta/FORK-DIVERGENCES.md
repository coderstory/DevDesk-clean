# Corta 分叉差异（DevDesk 维护）

本目录是 Corta 的仓内 vendor 副本，基线提交见 `PIN`。以下三处是对上游源码的本地修改，
**升级上游时必须手工保留/重放**（直接覆盖 `CortaTerminal/` 会丢）。

## 1. 缩行保留光标下方内容（reflow / row shrink）

- 文件：`CortaTerminal/Sources/CortaTerminal/Screen/Grid+Reflow.swift`、`Screen/Grid+Screens.swift`
- 差异：行数变少时，装不下的行**全部、按顺序**推入回滚区，光标上移（可移出屏幕），
  光标下方内容（footer / 状态栏）不丢；上游只推到光标仍可见为止，其余从底部丢弃。
- 已在代码内用 `DevDesk fork (not upstream)` 注释标记。
- 上游 PR：[#656](https://github.com/noah-qin/Corta/pull/656)（若已合入，删除本地差异改用上游实现）。

## 2. ImagePlacementTable 只读导出

- 文件：`CortaTerminal/Sources/CortaTerminal/Graphics/ImagePlacementTable.swift`
- 新增 public 方法：
  - `placementList()` —— 按 z-index 升序、同 z 按传输序返回放置项（`orderedPlacements()` 只有传输序）；
  - `imageBytes(for:)` —— 返回原始编码字节（PNG/JPEG/裸 RGB），核心不解码。
- 供 DevDesk 桥接层读取内联图片；上游无公开等值接口。若上游提供等价 API，改用上游并删本地方法。

## 3. CMake 依赖 vendored Swift 源

- 文件：`CMakeLists.txt`（仓库根，`APPLE` 分支）
- 差异：Swift 自定义命令的 `DEPENDS` 通过 `file(GLOB_RECURSE)` 纳入
  `third_party/Corta/CortaTerminal/*.swift`。上游不在 DevDesk 构建体系内，此接线仅存在于本仓；
  无该 DEPENDS 时改 vendored Swift 源不触发重编，会静默链旧 `.o`。

## 升级合并步骤

1. 取上游目标提交源码替换 `third_party/Corta/CortaTerminal/`（保留 `PIN` / `LICENSE` 等随仓库文件）。
2. 对照本文三项在旧副本与上游的差异（`git diff` 或 `diff -ru`）重放到新副本：
   - 优先确认 PR #656 是否已合入；合入则删本地 reflow 差异。
   - 图片导出若上游已有等价公开 API，改用上游；否则重放 `placementList` / `imageBytes`。
   - CMake 的 glob DEPENDS 无需移植到上游，只需确认本仓 `CMakeLists.txt` 仍生效。
3. 更新 `PIN` 为新上游提交号。
4. `bash scripts/build-test-run.sh --dev` 重建，跑 terminal 相关用例与 probe（reflow / 图片 / 搜索）。
5. 能回馈上游的差异（reflow 语义、图片只读导出）提 PR；上游接受后从本文删除对应条目。
