# imgui_rich_md mermaid 后端（vendored）

来源：https://github.com/pthom/imgui_rich_md ，release tag **v1.0.0**（MIT，Copyright (c) 2022-2026 Pascal Thomet）。完整许可见同目录 `LICENSE`。

vendor 范围（need559，2026-12-01）——只取 mermaid 后端，未取整库：

| 文件 | 说明 |
|---|---|
| `mermaid_model.h` / `mermaid_parse.cpp` / `mermaid_layout.cpp` / `mermaid_draw.cpp` | 原样拷贝（`imgui_rich_md/backends/mermaid/` 四文件，md5 与 tag v1.0.0 一致） |
| `imgui.h` / `imgui_shim.cpp` | **DevDesk 自加**：Dear ImGui 兼容 shim——`mermaid_model.h` 的唯一 ImGui 依赖缝。Draw 调用落成 `ImDrawCmd` 命令流，宿主（`src/module_markdown/md_mermaid_render.cpp`）重放为 EUI-NEO DSL；不链接真 ImGui |
| `docs/mermaid.md` | 原样拷贝（能力说明参考文档） |

上游中 `ItalicFont` / `ClassLineSize` 原定义在 `rich_md_mermaid.cpp`（依赖整库 rich_md.h，未 vendor），由 `imgui_shim.cpp` 提供等价实现（无斜体字体槽）。

升级方式：代理克隆 tag → `md5sum` 比对四文件 → 原样覆盖 → `imgui.h`/`imgui_shim.cpp` 按 vendor 代码的 ImGui 调用面核对增删。
