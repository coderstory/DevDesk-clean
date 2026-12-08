# 第三方二进制与来源

need#561 B9 起本仓库**零 git submodule**：第三方要么以源码 vendor 进仓，要么以预编译
静态档案入仓。任何一项换版本，先按本文件重制、再按末尾回归清单验。

## 总览

| 组件 | 形态 | 位置 | 上游 pin |
|---|---|---|---|
| libvterm | mac arm64 / Win x64 静态档案 `.a` | `third_party/libvterm-bin/` | neovim/libvterm `nvim` @ `934bc2f` |
| Corta（CortaTerminal SwiftPM 包） | 源码 vendor | `third_party/Corta/` | noah-qin/Corta @ `2d7d84c` |
| EUI-NEO | 源码 vendor | `EUI-NEO/` | coderstory/EUI-NEO fork（见 ADR 0006） |
| ConPTY v2 redist | 预编译二进制 | `third_party/conpty/` | 见该目录 README |
| imgui_rich_md mermaid | 源码 vendor | `third_party/imgui_rich_md_mermaid/` | pthom/imgui_rich_md v1.0.0 |

许可与随包分发登记见仓库根 `THIRD-PARTY-NOTICES.md`。

---

## libvterm（预编译静态档案）

为什么不是源码：libvterm 是纯 C99、无外部依赖，编译开销与源码体积都不划算，
mac 侧只在 doctest 里被链接（不进 app 链接面），Windows 侧由 ConPTY 后端静态链入。
代价是**产物与编译器 ABI 绑定**——升级工具链后须重制。

### 来源与版本

- 上游：<https://github.com/neovim/libvterm>（`nvim` 分支；上游 leonerd v0.3.3 系）
- pin：`934bc2fbf21800ac3458a499df8820ca5fb45fd3`（`third_party/libvterm-bin/PIN`）
- 许可证：MIT（原文 `third_party/libvterm-bin/LICENSE`）
- 编译口径：`-O2 -g -std=c99 -Wall -Wpedantic`（`-g` 让崩溃栈能回溯 libvterm 源码行）
- 可复现：`-fdebug-prefix-map` 抹临时目录 + 归档成员时间戳归零，同一源码同一工具链
  两次重制 sha256 一致

### 产物校验位

```
3465447946f560d69d87c261a188912cfebe05990f7f7a0cf2c05d76db4a82b2  lib/macos-arm64/libvterm.a
925bfb95d52d9b9fc065990c46637a05e98c299c6c6671161fb6ee71926bfab1  lib/windows-x64/libvterm.a
```

### 重制命令

一条脚本覆盖两个平台（要求：Xcode CLT + `brew install mingw-w64`）：

```bash
bash scripts/rebuild-libvterm.sh            # 重制并写回 third_party/libvterm-bin/
bash scripts/rebuild-libvterm.sh --verify   # 只比对仓内产物与重制结果的 sha256
```

脚本按 pin clone 上游到临时目录编译，同一份源码同时产 mac 与 Win 档案。若是
上游 pin 变更（而不只是换工具链），改脚本里的 `PIN` 与 `third_party/libvterm-bin/PIN`。

**Windows 档的 CRT 口径**：脚本对 mingw 显式加 `-mcrtdll=msvcrt`——CI/MSYS2 MinGW64
的默认 CRT 是 msvcrt，而本机 brew mingw-w64 默认是 UCRT；不锁定会让两端拿到不同的
`snprintf` 语义，代码编过但行为漂移。改这一项等于改 Windows 行为契约。

### 兼容性测试（换二进制后最小回归清单）

1. **本机 mac**：`bash scripts/build-test-run.sh --dev` 构建绿；
   `bash scripts/build-test-run.sh --filter vterm` —— 转译层 28 例全绿，
   报告里 doctest 四项总数与基线一致（不为 0 失败，总数不得漂）。
2. **Windows CI 双平台全量**：推 `dev` 触发的 `CI` workflow（mac + Win 两个 job）全绿，
   含交叉编译守卫（`scripts/check-windows-cross-compile.sh`）。
3. **装机走查**（Windows 装机版）：打开终端 → 中文输出 → 滚轮/滚屏 → `vim` 类全屏程序
   （备用屏 + 光标定位）→ Ctrl+C 与标题更新；mac 侧同项走 Corta 后端。

---

## Corta（源码 vendor，非二进制）

为什么不走预编译：CortaTerminal 是 Swift 包，预编译产物与 Swift 工具链版本强耦合，
换 Xcode 就得重制且无法在 CI 上验证；源码 vendor 让 `swift build` 用本机工具链
现编，构建路径与 submodule 时期完全一致（`src/platform/terminal/swift-bridge/Package.swift`
的 path 依赖不变）。

### 来源与版本

- 上游：<https://github.com/noah-qin/Corta>
- pin：`2d7d84cac4c54e99ddfa57b44572d25f2c213698`（`third_party/Corta/PIN`）
- 许可证：Apache-2.0（`third_party/Corta/LICENSE`），品牌条款见 `NOTICE`
- 入仓范围：只取构建需要的 `CortaTerminal/`（SwiftPM 包）+ `LICENSE`/`NOTICE`/`LICENSES`。
  AppKit 壳（`Corta/`）、Xcode 工程、测试、docs/website 不入仓。

### 升级步骤

```bash
TMP=$(mktemp -d)
git clone https://github.com/noah-qin/Corta "$TMP/Corta"
git -C "$TMP/Corta" checkout <新 pin>
rm -rf third_party/Corta/CortaTerminal
cp -R "$TMP/Corta/CortaTerminal" "$TMP/Corta/LICENSE" "$TMP/Corta/NOTICE" "$TMP/Corta/LICENSES" third_party/Corta/
printf '%s\n' <新 pin> > third_party/Corta/PIN
```

Corta 的 SwiftPM 包内无嵌套 git 链接、无外部 path 依赖，vendor 化不受阻。

### 兼容性测试

1. `bash scripts/build-test-run.sh --dev`（mac）构建绿——SwiftPM 随构建现编，失败会在此暴露。
2. 终端冒烟：打开终端 / 中文 / 滚动 / `vim` / 鼠标上报；`vim` 类全屏程序走备用屏正确。
3. Windows CI 与 mac CI 全量（mac job 覆盖 Swift 桥，Win job 不涉及 Corta）。
