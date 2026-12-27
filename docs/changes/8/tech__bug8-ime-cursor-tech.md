---
slug: bug8-ime-cursor-tech
type: tech
need_id: 8
version: 2
title: "bug#8 IME 组合态光标位通道修复方案卡"
updated: 2026-12-27 19:51:12 +0800
---
---
slug: bug8-ime-cursor-tech
type: tech
need_id: 8
version: 1
title: "bug#8 IME 组合态光标位通道修复方案卡（Win GCS_CURSORPOS + mac markedText selectedRange）"
updated: 2026-12-27 19:46:59 +0800
---
# bug#8 IME 组合态光标位通道修复方案卡（Win GCS_CURSORPOS + mac markedText selectedRange）

> 类型：tech（设计级 bug 修复方案卡，不改产品代码）
> 挂靠：pool:bug:8（need_id=8，pool=bug，状态 进行中）；迭代 14
> 来源：`pool:bug:8` detail 原文（无 PRD F-ID，规则集以 bug 现象 + 本卡验收点定义 R-ID）
> 仓/基线：DevDesk-clean，分支 `dev`，HEAD `d01e8e69`（= origin/dev）

## 〇、硬约束（技术方案卡前置）

| 维度 | 约束 | 本方案遵守情况 |
|---|---|---|
| 平台 | macOS arm64 与 Windows 11 原生一等公民；**平台差异拆文件 + 业务代码禁 `#ifdef _WIN32` / `__APPLE__`**（AGENTS.md §三） | 业务层（`input.h` / `input_model.h` / `input_state.h` / `input_types.h` / `runtime_lifecycle.h`）零平台条件编译；平台差异只落既有平台适配层 `EUI-NEO/core/platform/ime_bridge.c` 的既有平台分支 + `window_input_backend.cpp:325` 既有 `#if defined(_WIN32) \|\| defined(__APPLE__)` 块；不新增文件（取舍见 §九-④） |
| 架构 | 依赖单向：DevDesk → EUI-NEO；core 不调用 EUI 运行时；不抛 C++ 异常 | 改动只向上加数据字段，无新增反向依赖；无异常路径 |
| 依赖 | 不引入新依赖 | Win 用已链的 `imm32`（`ImmGetCompositionStringW` 已在用）；mac 用已用的 Cocoa/objc runtime（`swizzle` 先例在 `ime_bridge.c:531-552`）；不新增第三方库 |
| 构建 | 一律 `bash scripts/build-test-run.sh`（开发期 `--dev`），禁手敲 cmake | 实现阶段走脚本 |
| 构建接线 | `ime_bridge.c` 在 Apple 已被 CMake 设 `LANGUAGE OBJC`（`EUI-NEO/CMakeLists.txt:91`），Win 正常 C（`CMakeLists.txt:231`） | 无新增文件/无 CMake 改动 |

## 一、业务需求基线（BUG 类必含）

- **原需求出处**：`pool:bug:8` detail（标题「方向键移动光标后渲染不更新（间歇，不能100%复现）」）原文：
  「现象：文本输入中按上下左右键，逻辑光标位置已变但屏幕上光标渲染停在旧位；间歇性。……关联：docs/superpowers/plans/2026-12-21-bug7-IME窗口化错位-调研.md §伴生症状。」
- **上游调研基线**：`docs/superpowers/plans/2026-12-21-bug7-IME窗口化错位-调研.md` §六（行 86-91）初判「异根、不共享失效点」；`evidence/20261227-bug8/diagnostic.md` §2 排除负载丢帧竞态（12/12 绿），§4 钉根因候选 **A（主）组合内光标位未读**、**B 组合态按键被丢弃**、**C（次要）WM_IME_COMPOSITION 只含 GCS_COMPSTR 被吞**；§5「若是 A → 跨平台修复需 Win（GCS_CURSORPOS）+ mac（markedText selectedRange）双通道并在 displayState 引入组合内偏移字段——设计级改动」。
- **反向验证**：需求可实现（详见 §六）；唯一偏差：本卡核实发现候选 B 的「组合态 ←/→ 需要新建透传通道」前提不成立（见 §三-⑥），按现状修正为「保留丢弃 + 每帧读光标位」，不就地跳过。

## 二、现状核验（只读静态，逐条 file:line）

| # | 事实 | file:line |
|---|---|---|
| 1 | Win IME 桥 `eui_ime_get_composition_string_utf8` 只读 `GCS_COMPSTR`（`ImmGetContext` 一次，先量长→取 WCHAR→转 UTF-8）；全仓无 `GCS_CURSORPOS` 读取 | `EUI-NEO/core/platform/ime_bridge.c:362`（量长）、`:385`（复量）、`:396`（取串）；`ime_bridge.c:367-412` 全函数；`ime_bridge.h:14` 签名无 cursor 出参 |
| 2 | Win 消息过滤：`WM_IME_COMPOSITION` 带 `GCS_COMPSTR` 位时剥位，剥后 lParam==0 则 reapply 后 `return 0`（吞掉只含 GCS_COMPSTR 的消息）；其余情况转发 `previousProc`，`placementChanged` 时重推锚点 | `ime_bridge.c:255-265`（过滤）、`:266-277`（转发+重推） |
| 3 | Win 组合态唤起 IME 锚点：`eui_ime_reapply_cursor_rect`/`eui_ime_apply_cursor_rect`（只聚焦窗写共享 HIMC，bug577）；`eui_ime_install_message_filter` 挂在 hwnd 上 | `ime_bridge.c:230-244`、`:145-170`、`:279-303` |
| 4 | mac 桥：`eui_ime_marked_text` 反射取 `GLFWContentView` 的 `markedText` ivar；`eui_ime_get_composition_string_utf8` 只转 markedText 串；`firstRectForCharacterRange` 用 swizzle 先例推锚点 | `ime_bridge.c:467-487`、`:641-655`、`:531-552` |
| 5 | GLFW cocoa `setMarkedText:selectedRange:replacementRange:` **丢弃 selectedRange 参数**（只存 markedText）；`-selectedRange` 恒返回 `kEmptyRange`；`markedRange` 返回 `(0, len-1)` | `EUI-NEO/3rd/glfw/src/cocoa_window.m:670-682`、`:665-668`、`:657-663` |
| 6 | GLFW Win 对 IME 过滤键 `VK_PROCESSKEY` 直接 `break`（不进 key callback）；glfw 无 `WM_IME_COMPOSITION` 分支。→ 组合态 ←/→ 由 IMM32/IME 在消息循环内消化移动 `GCS_CURSORPOS`，**根本到不了 `queueKeyInput`** | `EUI-NEO/3rd/glfw/src/win32_window.c:776-781`；grep `WM_IME_COMPOSITION` 于 `win32_window.c` 零命中 |
| 7 | `queueKeyInput` 在 `detail::isComposing(window)` 时丢弃按键（bug516：回车确认候选 / 防 EUI 文档光标与 IME 分裂）；`window_input_backend.cpp:280` glfwSetKeyCallback 先 `setComposing` 再入队 | `EUI-NEO/core/input/input_state.h:280-283`；`EUI-NEO/core/window/window_input_backend.cpp:276-283` |
| 8 | `queryImeComposition` 只返回 `(text, composing)`，无光标位；每帧 `Runtime::update` 调用 `consumeTextInput` | `window_input_backend.cpp:324-338`、`window_backend.h:144`、`EUI-NEO/core/runtime/runtime_lifecycle.h:116`、`input_state.h:344-380` |
| 9 | `InputQueue`/`compositionTextStates` 只存组合文本，无组合光标位；`TextInputEvent` 无组合光标字段；`hasInput()` 在 `composing==true` 时即为真（组合期间每帧派发 `updateTextInput`/`updateElementTree` 已有保证） | `input_state.h:31-48`（队列）、`:80-105`（窗口态）、`input_types.h:82-98`（事件）；`runtime_lifecycle.h:207-220`；`runtime_input.h:346-361` |
| 10 | 预览显示态 `displayState`：`display.text` 用 `compositionText` 替换选区文本；**`display.cursor` 恒为 `range.first + compositionText.size()`（串尾）**；`display.selectionStart=range.first`、`selectionEnd=display.cursor`（组合高亮/下划线取此 selection） | `EUI-NEO/components/input_model.h:743-772`（`:762` 硬钉串尾、`:763-764` 选区）；`input.h:510-535`（selectionRects + composition.underline 绘制） |
| 11 | `InputState` 字段（`compositionText`/`compositionRevision`）无组合光标位；`makeDirtyKey` 含 cursor/selection/scroll/textRevision/compositionRevision，**无组合光标位**；光标竖条与 `imeRect` 均取 `layout.clampedCursorX()`，layout 由 `display` 构造 | `input_model.h:49-66`；`input_model.h:1175-1191`（dirtyKey）；`input.h:235-249`、`:243-247`（textDirtyKey）、`:263`（root dirtyKey）、`:282`（imeRect）、`:595-599`（cursor rect） |
| 12 | `onTextInput`：组合串变才 `++compositionRevision`（`input.h:472-476`）；组合态 Backspace/Delete 拦截（`:330-335`）；Left/Right 走 `moveCursor` 移动**文档光标**（`:387-390`，未检查组合态——所以组合态按键绝不能透传给 input.h） | `input.h:330-335`、`:387-390`、`:464-500` |
| 13 | 脏键消费者：`Runtime::update` 在 `textInputEvent.hasInput()` 时每帧 `updateTextInput`（设 `composeRequested_=paintRequested_=true`）→ 每帧 compose，`dirtyKey` 变即重绘；空 pointer 队列恒补 Move 走 `updateElementTree` | `runtime_lifecycle.h:203-220`、`runtime_input.h:356-361`；`input_state.h:416-432`；`input_model.h:1175-1191` |
| 14 | `clampUtf8Boundary` 已有（组合光标落在 UTF-8 中点/越界时对齐码点边界）；掩码显示态 `maskedDisplayState` 清空组合文本但 `masked.cursor = mapIndex(source.cursor)` | `input_model.h:348-360`、`:820-838` |
| 15 | 现有探针用例（HEAD `d01e8e69`）断言「组合态方向键入队即丢弃、竖条恒在组合串尾（`xComposing > xAtEnd`）」——行为变更后会红，须同批按新行为改写 | `tests/test_modules/test_eui_component_fixes.cpp:767-870`（`eui_ime_composition_arrow_probe_bug8`） |

## 三、上下游对照（BUG 类必含）

- **上游（IME/系统）**：微软拼音（组合态在 HIMC 内维护组合串 + 串内光标 `GCS_CURSORPOS`）；macOS 简体拼音（`NSTextInputClient` 的 `markedText` + `selectedRange`）。
- **框架输入层**：`ime_bridge.c`（平台桥，被 `window_input_backend.cpp` 调）→ `window::queryImeComposition` → `input_state.h::consumeTextInput`（每帧）→ `TextInputEvent` → `runtime_lifecycle.h::update` → `runtime_input.h::updateTextInput` → `input.h` 的 `.onTextInput` 回调 → `InputState`。
- **布局/渲染层**：`input.h` `displayState(state, hasComposition)` → `InputLayout::build(display,...)`（`input_model.h:143-232`，`clampedCursorX` 由 `state.cursor` 算）→ `cursor` rect（`input.h:595-599`）+ `imeRect`（`input.h:282`）→ dirtyKey（`input.h:263`）。
- **与 bug#7/bug#9 边界**：本卡只动「组合态光标位」数据通道；不碰锚点翻转/候选框消息（bug#7）与 logo/窗口（bug#9）。

## 四、数据来源链路与逻辑顺序

```
[Win] IMM32/微软拼音：HIMC 组合串 + GCS_CURSORPOS（←/→ 已由 IME 内部更新）
        ↓ (每帧 poll，不依赖消息)
ime_bridge.c: ImmGetCompositionStringW(GCS_COMPSTR) + (GCS_CURSORPOS) → UTF-8 串 + 字节偏移
        ↓
window_input_backend.cpp::queryImeComposition(窗口, text, composing, cursorUtf8)
        ↓
input_state.h::consumeTextInput → TextInputEvent{compositionText, compositionCursor, composing, compositionChanged}
        ↓
runtime_lifecycle.h::update → runtime_input.h::updateTextInput（每帧，composing=true 即 hasInput）
        ↓
input.h::onTextInput → InputState.compositionText/compositionCursor（+compositionRevision/脏键）
        ↓
input_model.h::displayState → preedit.display.cursor = 选区起点 + compositionCursor
                             （selectionEnd 仍=串尾，保持整串高亮/下划线）
        ↓
InputLayout::build(display) → cursorPixel/cursorX（caret、imeRect、dirtyKey）
        ↓
Runtime compose + paint（脏键含组合光标位）

[mac] NSTextInputClient setMarkedText:selectedRange:（swizzle 捕获 selectedRange.location 存关联对象）
        ↓ 同一条 queryImeComposition → 同上业务链（零平台分叉）
```

## 五、复用清单（缺一不可交付；全部扩展/复用，无新建轮子）

| 现有资产（file:line） | 处置 | 理由 |
|---|---|---|
| `ime_bridge.h:14` + `ime_bridge.c:367-412/641-655/705-709/738-745` `eui_ime_get_composition_string_utf8` | **扩展**：加 `int* cursorUtf8` 出参（一次 `ImmGetContext` 同时取 `GCS_COMPSTR` 与 `GCS_CURSORPOS`，不新增函数/不加锁次数） | 唯一 ABI seam 已存在且唯一调用方 1 处（`window_input_backend.cpp:327`）；新增独立函数=多一次 HIMC 读取+接口膨胀（深度变浅） |
| `window_backend.h:144` + `window_input_backend.cpp:324-338` `queryImeComposition` | **扩展**：加 `int& cursorUtf8` 出参，复用现有 `#if defined(_WIN32) \|\| defined(__APPLE__)` 块，linux/stub 分支给 0 | 平台差异继续压在此 seam，业务不感知平台 |
| `ime_bridge.c:531-552` `eui_ime_prepare_view` 的 `firstRectForCharacterRange` swizzle | **复用**：同一处补 swizzle `setMarkedText:selectedRange:replacementRange:` | 同款手法已有先例；不动 `3rd/glfw/src/cocoa_window.m`（见 §九-④） |
| `ime_bridge.c:467-487` 反射读 `markedText` ivar | **复用**：读取时用同一 view 取 markedText 串做 UTF-16→UTF-8 前缀换算 | 已有可移植反射路径 |
| `input_types.h:82-98` `TextInputEvent` | **扩展**：加 `int compositionCursor = 0`（UTF-8 字节偏移，组合串内） | 既有事件载体；`hasInput()` 无需改（composing 期间已真） |
| `input_state.h:80-105` `compositionTextStates`/`setCompositionText` | **扩展**：同形态加 `compositionCursorStates` + `compositionCursor`/`setCompositionCursor` | 既有按窗口存组合态模式 |
| `input_state.h:31-48` `InputQueue` + `input_state.h:344-380` `consumeTextInput` | **扩展**：`InputQueue` 加 `int compositionCursor`；consume 时由 `queryImeComposition` 写入 `input.compositionCursor` 并存窗口态 | 复用既有每帧轮询管道 |
| `input_model.h:49-66` `InputState` + `input_model.h:743-772` `displayState` + `input_model.h:1175-1191` `makeDirtyKey` | **扩展**：`InputState.compositionCursor`；`display.cursor = range.first + clamp(compositionCursor)`；`display.selectionEnd` 固定串尾；`makeDirtyKey` 追加 `compositionCursor` | 复用预编辑（preedit）与 dirtyKey 机制；不动 preedit 缓存转移/布局算法 |
| `input.h:464-500` `onTextInput` | **扩展**：写入 `state.compositionCursor = nextComposition.empty()?0:clampUtf8Boundary(nextComposition, clamp(event.compositionCursor))`，变化时 `++compositionRevision` | 复用既有组合节流字段 |
| `input.h:282` `imeRect(caretX,...)` / `input.h:595-599` cursor rect / `input_model.h:217` `clampedCursorX()` | **复用**（不改）：caret 与 IME 锚点自动随 `display.cursor` | 现成几何链路 |
| `input_model.h:348-360` `clampUtf8Boundary` | **复用**：组合光标 UTF-8 边界对齐/越界钳制 | 现成工具 |
| `tests/test_modules/test_eui_component_fixes.cpp:767-870` `eui_ime_composition_arrow_probe_bug8`（HEAD 探针） | **扩展/改写**：旧「恒串尾」断言换成「随 compositionCursor」新断言；保留「组合态按键丢弃、文档 cursor 不动」断言 | 行为变更必须同批更新断言，不重钉 |
| **新建** | **无** | 全部为既有机制扩展 |

## 六、方案与参照（repo/commit/file 级）

### 6.1 Win（`EUI-NEO/core/platform/ime_bridge.c` `_WIN32` 段 + 头文件）

1. **接口（`ime_bridge.h:14`，C ABI）**：
   `int eui_ime_get_composition_string_utf8(struct GLFWwindow* window, char* buffer, int bufferSize, int* cursorUtf8);`
   语义：返回 UTF-8 字节长（0=无组合）；`*cursorUtf8`=组合串内光标 UTF-8 **字节**偏移（无组合/失败=0）。4 个分支（`_WIN32` 367-412、`__APPLE__` 641-655、linux X11 705-709、默认 stub 738-745）与 1 个调用方（`window_input_backend.cpp:327`）同步改签名。
   - **M1（ponytail Must）早退初始化规则**：四分支（Win 367-412 五处早退、Apple 641-655 两处 `nsWindow==nil`/`markedText==nil`、linux/stub）入口先写 `*cursorUtf8 = 0`，成功路径再覆盖。防组合结束后残留旧光标位 / C++ 读未初始化整数 UB。
2. **Win 读取（`ime_bridge.c:362/385/396` 同一 `ImmGetContext` 内）**：
   - 新增 `const LONG cursorWchar = ImmGetCompositionStringW(context, GCS_CURSORPOS, 0, 0);`（`imm.h:160` 声明、`:301` 定义 `0x0080`，MinGW 头实测存在）。
   - 位置语义：`GCS_CURSORPOS` 返回组合串内 UTF-16 码元偏移（与 `GCS_COMPSTR` 的 WCHAR 计数同单位）；clamp 到 `[0, copied/sizeof(WCHAR)]`，若落在低代理前（`wide[p]` 为 low surrogate 且 `wide[p-1]` 为 high）回退一位，保证不切半码点。
   - 转换：`WideCharToMultiByte(CP_UTF8, 0, wide, (int)cursorWchar, 0, 0, 0, 0)` 得 UTF-8 前缀字节数 → 写入 `*cursorUtf8`（<=0 或异常时 0）。与已有 `wide` 缓冲同一次读取，不多漏一次上下文。
3. **`window_input_backend.cpp:324-338` `queryImeComposition`**：调用桥桩新增出参，`cursor` 透传；linux 分支 `cursor = 0`。
4. **非组合态不新增分支**：无组合时桥返回 0 长度 + cursor 0。

### 6.2 mac（`EUI-NEO/core/platform/ime_bridge.c` `__APPLE__` 段）

1. **swizzle 捕获 selectedRange**（`eui_ime_prepare_view` 528-552 扩展）：
   - 同时 `method_setImplementation` `setMarkedText:selectedRange:replacementRange:`；新 IMP：先 `objc_setAssociatedObject(self, &euiImeMarkedCursorKey, @(selectedRange.location), OBJC_ASSOCIATION_RETAIN_NONATOMIC)` 再转发原 IMP（保留 `euiImeOriginalSetMarkedText` 静态函数指针，与 `euiImeOriginalFirstRect` 同款）。
   - 依据：`GLFWContentView` 已实现该 selector 签名（`cocoa_window.m:670-671`）但丢弃 `selectedRange`（`:674-678`），`-selectedRange` 恒 `kEmptyRange`（`:665-668`）；`keyDown` 走 `[self interpretKeyEvents:]`（`:562-570`）必触发该 selector；不改 `3rd/glfw`（取舍 §九-④）。
   - **S3（ponytail Should）swizzle 安装时机**：`eui_ime_prepare_view` 现仅由 `get_composition_string_utf8`（641-655）每帧轮询调；扩双 selector（原 markedText + 新 setMarkedText:selectedRange:）时各自 `method==nil` 跳过、末尾统一置 guard（防首帧前组合丢 selectedRange 致 cursor 0 跳串首 / 重复 swizzle）。**M1 mac 早退**：`nsWindow==nil`/`markedText==nil` 先写 `*cursorUtf8=0`。
2. **读取（`ime_bridge.c:641-655` Apple 分支）**：
   - 关联对象取 `NSNumber` location（缺省 0）；从 `eui_ime_marked_text(view)` 取 markedText 串；location 落在 `[0, marked.length]` → `[[marked substringToIndex:loc] lengthOfBytesUsingEncoding:NSUTF8StringEncoding]` 作 UTF-8 字节偏移写 `*cursorUtf8`；越界/长度 0 → 0。
   - 语义对齐：`selectedRange.location` 相对 markedText 串的 UTF-16 位置（NSTextInputClient 契约），与 Win 的「组合串内 UTF-16 偏移」同源，桥层统一翻成 UTF-8 字节偏移。
3. **未组合状态**：无 markedText → 事件 cursor 0。

### 6.3 共用业务层（全平台一份，零 #ifdef）

- `input_types.h:82-98`：`TextInputEvent` 加 `int compositionCursor = 0;`（`composing=false` 时恒 0）。
- `input_state.h:31-48`：`InputQueue` 加 `int compositionCursor = 0;`；`80-105` 新增 `compositionCursorStates()`/`compositionCursor()`/`setCompositionCursor()`；`consumeTextInput`（344-380）在 `queryImeComposition` 成功且 composing 时把 cursor 写入 `input.compositionCursor` + `setCompositionCursor`，否则清 0；`cancelKeyboardInput`（~236-244）同样清 0。
  - **M2（ponytail Must）compositionCursorStates 清场点**：与 `compositionTextStates` 同步——`input_state.h:244`（`queueTextInput` 里 `setCompositionText(window, {})`）同步 `setCompositionCursor(window, 0)`；`:486`（`releaseInputQueue` erase 文本态）同步 erase 光标态。防提交文本后旧组合光标残留 / 窗口销毁 map 泄漏 / 句柄复用串值。
  - **S1（ponytail Should）consumeTextInput 保留分支光标**：`input_state.h:353-355`（`!queuedCompositionChanged && composing` 保留 previous 文本）同形留 `previousCompositionCursor`（空窗口/非 Win·mac 时 `queryImeComposition` 返回 false，cursor 不掉 0 致恒串首与保留文本撕裂）。
- `input_model.h:49-66` `InputState` 加 `int compositionCursor = 0;`。
- `input.h:464-479` `onTextInput`：`const int nextCursor = nextComposition.empty() ? 0 : InputModel::clampUtf8Boundary(nextComposition, std::clamp(event.compositionCursor, 0, static_cast<int>(nextComposition.size())));`，`state.compositionCursor=nextCursor`；若 `state.compositionText != nextComposition || cursor 变` 均 `++compositionRevision`（沿用 472-476 的行宪法）。
- `input_model.h:762-764` `displayState`：
  - `display.cursor = range.first + InputModel::clampUtf8Boundary(state.compositionText, state.compositionCursor);`（**S2 ponytail Should：复用 `clampUtf8Boundary`（input_model.h:348-360）对齐 UTF-8 码点边界，不用裸 `std::clamp` 切半码点**，与复用清单一致）
  - `display.selectionStart = range.first; display.selectionEnd = range.first + static_cast<int>(state.compositionText.size());`（**必须同批固定串尾**：`selectionRects` 同时驱动组合高亮与 `composition.underline`（`input.h:510-530`），若继续取 `display.cursor` 则高亮/下划线缩到组合光标处，成为新回归）
- `input_model.h:1175-1191` `makeDirtyKey`：追加 `key += '|'; key += std::to_string(state.compositionCursor);`（显式纳入脏键，不依赖调用方记得 bump）。
- 掩码态 `maskedDisplayState`（820-838）：复用 `mapIndex(source.cursor)`，无额外改动（密码框仍不显示预编辑文本，沿用现状）。

### 6.4 组合态 ←/→ 处理通道（不新建透传，按现状修正）

- **核实结论**：Win 组合态 ←/→ 由 IMM32 在消息循环内消费，窗口收到 `WM_KEYDOWN(VK_PROCESSKEY)`，GLFW `win32_window.c:776-781` 直接丢弃 → `queueKeyInput` 不可能见到该键；`isComposing` 丢弃（`input_state.h:280-283`）只兜底未标 `VK_PROCESSKEY` 的组合键（bug516 注释：回车确认候选）。**若"不丢弃"透传给 `input.h`，`input.h:387-390` Left/Right 不判组合态会移动文档光标**，造成正文插入点与 IME 组合光标分裂（新 bug）。因此**保持丢弃**，不需要新按键通道。
- **真正通道**：每帧 `Runtime::update` → `consumeTextInput` → `queryImeComposition`（轮询 HIMC）读回 `GCS_CURSORPOS`；组合态 `composing=true` ⇒ `TextInputEvent::hasInput()` 为真（`input_types.h:92-97`）→ 每帧 `updateTextInput` + `updateElementTree`（`runtime_lifecycle.h:207-220`）；`WM_KEYDOWN(VK_PROCESSKEY)` 消息本身唤醒等待循环 → 下一帧 update 读到新光标位 → 脏键（含 `compositionCursor`/`compositionRevision`）变化 → compose + paint。
- mac 同理：组合态方向键由系统 inputContext 处理（`interpretKeyEvents`），`selectedRange` 经 swizzle 更新，每帧轮询 Re-read。

### 6.5 次要项 `ime_bridge.c:258-265`

- 现状：只含 `GCS_COMPSTR` 的 `WM_IME_COMPOSITION` 被剥位后 `return 0`。已核实 GLFW Win 无 `WM_IME_COMPOSITION` 处理（grep 零命中），被吞消息无下游消费方；EUI 轮询不依赖该消息；唤醒由 `wait` 循环任何消息保证。
- **处置：不改**（收益 0、动它扩大 IME 消息面风险），列入取舍。

### 6.6 参照（repo/commit/file 级）

- 本仓 EUI-NEO 既有 IME 提交：`2ba7a699`/`e8d77ab9`（bug#7 CANDIDATEFORM 单选 / SETCONTEXT 回退）、`083937cd`（bug#607 贴底锚点翻转）、`f68a30fc`（bug#659 键盘帧入帧泵）、`3b8a3f2d`（H1 同帧跟随回归用例）、`d01e8e69`（bug#8 探针，本卡改写其断言）。
- 外部参照：微软 IMM32 `ImmGetCompositionStringW`（`GCS_COMPSTR`/`GCS_CURSORPOS`，learn.microsoft.com/windows/win32/api/imm/nf-imm-immgetcompositionstringw）；Apple `NSTextInputClient` `setMarkedText:selectedRange:replacementRange:` / `selectedRange`（developer.apple.com → NSTextInputClient）。
- 同款先例（仓内）：`ime_bridge.c:531-552`（GLFWContentView swizzle）；`input_model.h:743-772`（preedit 显示态）；`input_model.h:1175-1191`（dirtyKey 指纹）。
- 无新库、无新模块。

## 七、规则→方案对齐矩阵（R-ID 集合＝本卡规则集合：bug#8 detail 主现象 + 根因候选 A/B/C + 合同验收点）

| R-ID | 规则原句 | 所属 F-ID | 方案点 | 涉及文件 | 验收要点 | 测试 |
|---|---|---|---|---|---|---|
| R-01 | 「文本输入中按上下左右键，逻辑光标位置已变但屏幕上光标渲染停在旧位（间歇性）」（bug#8 detail） | F-01 | 组合态竖条/锚点随组合内光标位（§6.1-6.3）；非组合态路径零改动 | `ime_bridge.c`、`window_input_backend.cpp`、`input_state.h`、`input_model.h`、`input.h` | 真机微软拼音组合态按 ←/→：竖条随组合串内光标移动、正文 `state.cursor` 不变；位置与 IME 候选窗锚一致 | 手工验收（Win 真机）+ 单测（displayState/dirtyKey） |
| R-02 | 「微软拼音组合态按 ←/→ 移动 IME 内部组合串光标位，但 EUI 组合态光标恒固定串尾」（`evidence/20261227-bug8/diagnostic.md` §4-A；`input_model.h:762`） | F-01 | `displayState` 的 `display.cursor` 改由 `state.compositionCursor` 计算；`selectionEnd` 固定串尾保高亮 | `input_model.h:743-772`、`input.h:464-500` | 组合串 "nihao" cursor=2 时竖条落在第 2 字符后、高亮/下划线仍覆盖整串 | 单测（input_model displayState / 探针重写） |
| R-03 | 「非组合态渲染链已核验完整，12/12 绿，负载/丢帧假设已排除，不回退」（bug#8 detail + `evidence/20261227-bug8/diagnostic.md` §3） | F-01 | 非组合态 `compositionCursor=0`、`displayState` 非组合分支不动；`makeDirtyKey` 追加字段不改旧字段语义 | `input_model.h`、`input_state.h` | 既有 `eui_arrow_key_cursor_scenarios` 等 12 条保持绿 | 单测（定向 filter 既有用例） |
| R-04 | 「Win 读 `GCS_CURSORPOS` 取组合串内光标位 → 渲染预编辑光标到该位」（任务合同；`ime_bridge.c:362/385/396`） | F-02 | 桥函数加 `cursorUtf8` 出参；`ImmGetCompositionStringW(GCS_CURSORPOS)` + `WideCharToMultiByte` 前缀换算；UTF-16→UTF-8 字节偏移 + 代理边界回退 | `ime_bridge.h:14`、`ime_bridge.c:367-412`、`window_input_backend.cpp:324-338`、`window_backend.h:144` | 组合态 cursor=0..len 映射到正确字节偏移；无组合=0；越界/半码点被 clamp | 单测（边界换算/注入）+ 手工验收（真机） |
| R-05 | 「组合态 ←/→ 处理通道：不丢弃，转 IME 光标移动或透传 IME」（任务合同方向） | F-02 | **按现状修正**：组合态 ←/→ 已被 `VK_PROCESSKEY` 过滤+IME 自办（`win32_window.c:776-781`）；保留 `queueKeyInput` 丢弃（透传会让 `input.h:387-390` 动文档光标）；刷新靠每帧轮询 + 消息唤醒 | `input_state.h:280-283`（不改）、`input.h:387-390`（不改）、`runtime_lifecycle.h:116/219`（复用） | 组合态按 ←/→ 文档 `state.cursor`、`selection` 不变；按键不进入 `keys` 队列；光标位仍更新并重绘 | 单测（保留 d01e8e69 探针的丢弃断言）+ 手工验收 |
| R-06 | 「mac `markedText selectedRange` 光标位对称」（任务合同） | F-03 | swizzle `setMarkedText:selectedRange:replacementRange:` 捕获 location 存关联对象；读取时 markedText 前缀 UTF-8 字节长→`cursorUtf8` | `ime_bridge.c:528-552`、`641-655`、`cocoa_window.m:670-682`（只读参照，不改） | mac 组合态按 ←/→ 竖条随 markedText 内位置；不动 vendor glfw | qa-tester 真机（mac）+ 静态核验 |
| R-07 | 「平台差异拆文件；业务代码禁 `#ifdef _WIN32` / `__APPLE__`」（AGENTS.md §三） | 全部 | 业务层零条件编译；平台差异只在 `ime_bridge.c` 既有分支 + `window_input_backend.cpp` 既有块；不新增文件 | `input.h`、`input_model.h`、`input_state.h`、`input_types.h`（业务，零 #ifdef） | 业务文件 grep `_WIN32\|__APPLE__` 无新增命中 | 静态守卫（`scripts/check-module-isolation.sh` / 代码审） |
| R-08 | 「次要项：`ime_bridge.c:258-265` 吞只含 `GCS_COMPSTR` 的 `WM_IME_COMPOSITION`」 | F-04 | 核实无下游消费方（glfw 无该消息分支）；本轮不改，保留现状 | `ime_bridge.c:255-265`（不改） | 行为不变，无回归 | 不测（登记取舍） |
| R-09 | 「组合光标位变化必须进脏键并触发重绘」（合同验收：渲染更新） | F-01/F-02 | `makeDirtyKey` 追加 `compositionCursor`；`onTextInput` 光标变亦 `++compositionRevision` | `input_model.h:1175-1191`、`input.h:472-479` | 串不变仅光标位变 → 下一帧 dirtyKey 变、竖条重绘；串/键均不变 → 键不变（无空转） | 单测（makeDirtyKey 判据） |

R-ID 集合 = {R-01..R-09}（无 PRD R-NN；按 bug#8 detail + 根因候选 + 合同验收点定义，声明无重复/无遗漏）。

## 八、六字段

| 字段 | 内容 |
|---|---|
| **F-ID** | **F-01** bug#8 主现象「方向键移光标后渲染停旧位（间歇）」（`pool:bug:8` detail）——根因候选 A（组合内光标位恒串尾）；**F-02** Win/共用 IME 组合光标位通道缺失（`ime_bridge.c:362/385/396`、`input_model.h:762`）；**F-03** mac markedText selectedRange 通道缺失（`cocoa_window.m:665-682`、`ime_bridge.c:641-655`）；**F-04** 次要 `WM_IME_COMPOSITION` 只含 GCS_COMPSTR 被吞（`ime_bridge.c:258-265`） |
| **方案与参照** | Win：`ime_bridge.c` 加 `GCS_CURSORPOS` 读 + UTF-16→UTF-8 前缀换算（§6.1）；mac：swizzle `setMarkedText` 捕获 `selectedRange`（§6.2）；业务：`TextInputEvent.compositionCursor` → `InputState.compositionCursor` → `displayState.cursor`/`selectionEnd` 固定串尾 → `makeDirtyKey` 纳入（§6.3）；组合态按键保持丢弃、靠每帧轮询通道（§6.4）；次要项不改（§6.5）。参照：本仓 `ime_bridge.c:531-552`（swizzle 先例）、`input_model.h:743-772`（preedit 先例）、commit `2ba7a699`/`e8d77ab9`/`f68a30fc`/`d01e8e69`；外部微软 IMM32 `ImmGetCompositionStringW` 文档、Apple `NSTextInputClient` 文档 |
| **涉及文件（含 mac）** | Win+共用：`EUI-NEO/core/platform/ime_bridge.h:14`、`EUI-NEO/core/platform/ime_bridge.c:367-412`（Win）、`EUI-NEO/core/window/window_backend.h:144`、`EUI-NEO/core/window/window_input_backend.cpp:324-338`；mac：`EUI-NEO/core/platform/ime_bridge.c:528-552/641-655`（`__APPLE__` 分支，Apple CMake 以 OBJC 编 `CMakeLists.txt:91`）；业务：`EUI-NEO/core/input/input_types.h:82-98`、`EUI-NEO/core/input/input_state.h:31-48/80-105/236-244/344-380`、`EUI-NEO/components/input_model.h:49-66/743-772/1175-1191`、`EUI-NEO/components/input.h:464-500`；测试：`tests/test_modules/test_eui_component_fixes.cpp:767-870`（改写+补充）。**不改**：`EUI-NEO/3rd/glfw/src/cocoa_window.m`、`win32_window.c`、`ime_bridge.c:255-265` |
| **POC 结论** | ① Win `GCS_CURSORPOS` 可读性：**静态可证**——MinGW 头 `/d/software/msys64/mingw64/include/imm.h:160` 声明 `ImmGetCompositionStringW(HIMC,DWORD,LPVOID,DWORD)`、`:298` `GCS_COMPSTR=0x0008`、`:301` `GCS_CURSORPOS=0x0080`；同一次 `ImmGetContext` 可读。轻量探针（临时 C 文件，取 `GCS_CURSORPOS` 常量并编译运行）因本机 Git Bash 环境 `cc1: cannot execute 'cc1'`（环境门）**未跑成，未污染仓库**；真机取值语义待验（见 §十）。② mac `selectedRange` 可取性：**静态可证可捕获**——`GLFWContentView` 必被 `interpretKeyEvents`（`cocoa_window.m:562-570`）调到 `setMarkedText:selectedRange:replacementRange:`（`:670-671` 签名在，参数被丢 `:674-678`）；用既有 swizzle 先例（`ime_bridge.c:531-552`）捕获 location 入关联对象即可读；mac 真机未验 |
| **取舍** | ① 扩展既有桥函数加出参 vs 新增独立函数：选扩展（少一次 HIMC 读、少一个符号、深度更大）。② 不在业务层加新抽象/接口：`compositionCursor` 作为一个值字段沿既有事件/状态/脏键链走（最小 90%）。③ 组合态 ←/→「透传」不做（会动文档光标，现状已由 IME+`VK_PROCESSKEY` 完成）。④ mac 选 **swizzle** 而非改 `3rd/glfw/src/cocoa_window.m` 增 ivar：与 `firstRect` swizzle 先例同法，不动第三方 vendor 源、不改 CMake；代价是依赖 `GLFWContentView` 保留该 selector 名（若升级 GLFW 改 selector 则 swizzle 失效，需同步——下限同 firstRect 现有风险）。⑤ 不按 AGENTS 字面拆 `ime_bridge_win/apple.c`：`ime_bridge.c` 本身即平台适配 seam（750 行内按平台分支），重排文件/改 CMake 超出 bug#8 最小改动，业务层已满足「零 #ifdef」；如要统一整理另立 need。⑥ 次要项 `ime_bridge.c:255-265` 不改（无消费方）。⑦ 放弃：每帧双读（拆两函数）、事件驱动缓存、组合态透传按键、Linux/X11 支持（沿用 no-op）。⑧ 密码框组合光标不扩范围（沿用不显示组合文本） |
| **风险未验证项** | ① 真机 Win11 微软拼音组合态按 ←/→ 后 `ImmGetCompositionStringW(GCS_CURSORPOS)` 是否实时返回新位（无 `WM_IME_COMPOSITION` 时也读到）——未真机复现。② `GCS_CURSORPOS` 单位按 UTC-16/WCHAR 假设（若真机显示语义差异需桥层换算）——未真机确认。③ macOS 真机未验（swizzle 是否被系统 inputContext 调用、`selectedRange.location` 是否相对 markedText 串、简体拼音/五笔行为）。④ 多行输入框内组合串过滤（`filteredText` 去换行）与 cursor 偏移的对应——单测覆盖模拟，真机多行组合未验。⑤ HEAD 探针 `d01e8e69` 的旧断言依赖旧行为，实现必须同批改写（否则红）。⑥ 组合光标在 `clampedCursorX` 视口外时的钳制沿用现状。⑦ 间歇性现象若仍有非 IME 残留（bug#7 调研提到的脏区时序假设）本卡不覆盖，需真机复现后再判 |

## 九、落地步骤（供实现任务；本卡不执行）

1. `ime_bridge.h` 签名 + `ime_bridge.c` 四分支（Win `GCS_CURSORPOS`/UTF-8 前缀；Apple swizzle+关联对象+前缀字节长；linux/stub 写 0）。
2. `window_backend.h` / `window_input_backend.cpp` `queryImeComposition` 加出参。
3. `input_types.h` / `input_state.h` / `input_model.h` / `input.h` 字段与脏键（§6.3）。
4. 改写/新增测试：`tests/test_modules/test_eui_component_fixes.cpp`（更新 `eui_ime_composition_arrow_probe_bug8`；加 displayState/dirtyKey/边界换算断言）。
5. 验证：`bash scripts/build-test-run.sh --dev --filter file:test_eui_component_fixes`（定向）；真机 Win 微软拼音手工验收（组合态 ←/→ 竖条 + 候选窗锚 + 整串高亮）；mac 经 qa/手工。

## 十、ponytail 独立审计

**审计完成（2026-12-27，code-reviewer 读 ponytail 技能，证据 `evidence/20261227-bug8/ponytail-audit.md`）**：现状核验 14 锚点实读全对得上（仅 linux 行号 699 vs 卡 705-709 微偏）；组合态 ←/→ 保留丢弃修正成立、扩展出参不拆平台文件、业务零 #ifdef、每帧轮询不碰被吞 WM_IME_COMPOSITION 均符合 ponytail 最小改动；风险未验 7 项如实无冒充。

- **Must fix 2（已吸收进卡面）**：M1 桥四分支早退先写 `*cursorUtf8=0`（§6.1/§6.2 已补）；M2 `compositionCursorStates` 补 input_state.h:244/486 两清场点（§6.3 已补）。
- **Should fix 3（已吸收）**：S1 consumeTextInput 保留分支留 previousCompositionCursor（§6.3）；S2 displayState 用 clampUtf8Boundary 非裸 clamp（§6.3 已改）；S3 mac swizzle 安装时机 method==nil 跳过+末尾置 guard（§6.2 已补）。
- **Nice to have 4（措辞精确化，实现时注意）**：N1 §五「新建：无」实新增 2 个文件级静态符号（关联 key+原 IMP），措辞改精确；N2 「一次 ImmGetContext 取两个」实为同 HIMC 内 3 次读；N3 数据只靠轮询、消息只管唤醒口径统一；N4 多行 filteredText 删字符与 cursor 字节偏移错位给处置规则（风险④）。
- **总体判定：Must 2 吸收后可定稿派实现**（不改设计）。真机门（Win 微软拼音 GCS_CURSORPOS 实时性 / mac swizzle 被系统调用）仍是实现后验收前需真机确认的风险。

## 十一、来源与挂靠

- 挂靠：pool:bug:8（need_id=8，`doc_save(type=tech, slug=bug8-ime-cursor-tech, need_id=8)`）。
- 本卡产出：只读静态核验 + 方案卡 + 镜像 `docs/changes/8/tech__bug8-ime-cursor-tech.md`；**未改任何产品代码/脚本**；轻量 POC 探针在 `/tmp` 尝试后已清（未入库）。
- 实读自报：读文件 16 个（`AGENTS.md`、`tech-card.md`、`codebase-design/SKILL.md`、`ime_bridge.c/.h`、`window_input_backend.cpp`、`window_backend.h`、`input_state.h`、`input_types.h`、`input_model.h`、`input.h`、`runtime_lifecycle.h`、`runtime_input.h`、`cocoa_window.m`、`win32_window.c`、`test_eui_component_fixes.cpp`、`imm.h` 片段、`evidence/20261227-bug8/diagnostic.md`、bug7 调研 §六）；工具调用 ~24 次；墙钟 ~15 分钟（预算 ≤30 文件/≤1800 行/35 分钟）。