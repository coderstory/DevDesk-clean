<div align="center">

<br>

# DevDesk

**把日常散落的开发琐事，收进同一个窗口**

原生 C++20 GUI · 本地优先 · 优先静态链接（必要动态库随安装包携带）

[![platform](https://img.shields.io/badge/platform-macOS%20%7C%20Windows-1f2328?style=flat-square)](#平台支持)
[![c++](https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square&logo=cplusplus&logoColor=white)](#架构)
[![gui](https://img.shields.io/badge/GUI-EUI--NEO-36D399?style=flat-square)](#架构)
[![linking](https://img.shields.io/badge/linking-static--first-2ea44f?style=flat-square)](#快速开始)
[![tests](https://img.shields.io/github/actions/workflow/status/coderstory/DevDesk-clean/ci.yml?branch=dev&label=tests&style=flat-square)](#项目状态)

<br>

[功能](#功能) · [快速开始](#快速开始) · [架构](#架构) · [项目状态](#项目状态) · [文档](#文档)

</div>

---

<h2 align="center"><a name="功能"></a>✨ 功能</h2>

共 **11 个页面**：8 个可在设置里随时开关（动态壁纸默认关闭），首页 / 设置 / 关于恒在。

<table align="center">
<tr><th align="left" width="200">模块</th><th align="left">做什么（一句话）</th></tr>
<tr><td><b>首页仪表盘</b></td><td>今日笔记 / 待办 / 逾期 / API 调用 / Token 速率五张统计卡，点击直达对应页。</td></tr>
<tr><td><b>Markdown 笔记本</b></td><td>笔记就是普通 <code>.md</code> 文件；全文搜索（SQLite FTS5，即数据库内置的全文索引，中文可用）、标签、大纲，编辑 / 实时 / 双栏 / 预览四态，400ms 自动保存，笔记目录 git 自动提交（写盘触发 + 5 分钟节流）。</td></tr>
<tr><td><b>变更管理（Git）</b></td><td>只读查看器：浏览仓库变更列表与 diff（改动前后逐行对比），不做任何修改；文件变动自动刷新。</td></tr>
<tr><td><b>Todo 看板</b></td><td>固定四列（待办 / 进行中 / 已完成 / 已归档），拖拽跨列与同列重排；优先级底色、截止 / 每周 / 每月周期、标签、搜索、逾期视图、键盘移动。</td></tr>
<tr><td><b>定时</b></td><td>定时调度：一次性 / 间隔 / 日历 / cron（按「分 时 日 月 周」表达式循环）/ 事件等规则，到点发提醒、闹钟或企业微信机器人通知，错过可补跑，运行历史可查。</td></tr>
<tr><td><b>Claude 配置切换器</b></td><td>多套 API Profile（一套接口地址 + 密钥 + 模型配置）管理 + 本地流式代理；起代理即接管 Claude Code 配置，停代理按键还原（见下图）。</td></tr>
<tr><td><b>动态壁纸</b></td><td>把本地视频 / 图片文件夹轮换成桌面壁纸；锁屏、全屏应用、电池等场景自动暂停让路（默认关闭）。</td></tr>
<tr><td><b>MCP 服务</b></td><td>本机回环的 MCP 服务（Model Context Protocol，让 AI 客户端调用外部工具的标准协议），把 DevDesk 能力暴露给 Claude Code 等客户端；页内嵌智能体任务区——启用的任务自动注册为外部可调用的 MCP 工具（见下图）。</td></tr>
<tr><td><b>终端</b></td><td>内嵌多标签终端（Windows 走 ConPTY、macOS 走原生 PTY，即系统提供的伪终端通道）；历史回看与搜索、全屏、行内链接；可选开启网页终端供局域网设备访问。</td></tr>
<tr><td><b>设置 / 关于</b>（恒在）</td><td>设置：外观与字号、模块开关、代理 / MCP / 网页终端端口、日志与自动备份、GitHub 同步、全局快捷键。关于：版本 / 构建信息 / 开源协议与第三方声明。</td></tr>
</table>

### Claude 代理如何接管配置

起代理时只改写 Claude Code `settings.json` 里的 env 键（先存一份原值快照），停代理按键还原——配置文件永远不会指向一个已停掉的代理。

```mermaid
sequenceDiagram
    participant U as 用户
    participant D as DevDesk 本地代理
    participant S as settings.json
    participant C as Claude Code
    participant A as 上游 API

    U->>D: 启动代理（先连通性预检）
    D->>S: 快照原 env → 写入托管键（指向 127.0.0.1:8888）
    C->>D: 请求 /v1/messages
    D->>A: 注入真实密钥后转发
    A-->>D: SSE 流式响应（服务器逐块推送）
    D-->>C: 逐块透传 + 记录用量
    U->>D: 停止代理
    D->>S: 按快照按键级还原
```

### MCP 接入与智能体任务

MCP 服务默认关闭，开启后仅监听 `127.0.0.1:8931`（端口可改，运行中改端口自动重启；无鉴权，仅本机可访问）。内置 `devdesk_server_info`（版本 / 平台信息）与 `web_fetch_markdown`（抓网页转 Markdown，拒绝内网地址，总时限 10 秒）；MCP 页任务区里**启用中的智能体任务自动注册为 `task_<id>_<slug>` 外部工具**，调用即启动一次运行，配套只读工具 `agent_task_status` 轮询进度。

```mermaid
flowchart LR
    C["Claude Code 等 MCP 客户端"] -->|"http://127.0.0.1:8931/mcp"| S["DevDesk MCP 服务（Streamable HTTP）"]
    S --> B["内置工具：devdesk_server_info / web_fetch_markdown"]
    S --> T["任务工具：task_id_slug（启用任务自动注册）"]
    T --> R["智能体运行：迭代 / 墙钟 / token 上限护栏"]
    S --> Q["agent_task_status（只读查询进度）"]
```

---

<h2 align="center"><a name="快速开始"></a>🚀 快速开始</h2>

> [!IMPORTANT]
> 本仓库 **零 git submodule**：第三方要么源码 vendor 进仓（`EUI-NEO/`、`third_party/Corta/`），
> 要么以预编译静态档案 / 二进制入仓（`third_party/libvterm-bin/`、`third_party/conpty/`）。
> `git clone` 即完整源码树，**不需要** `git submodule update`。来源与换版本回归清单见
> [`third_party/README.md`](third_party/README.md)。
>
> GUI 框架 **EUI-NEO**（源码源自 **[coderstory/EUI-NEO](https://github.com/coderstory/EUI-NEO)** 修改版 fork，非上游）是仓内 vendor 目录，**不要换成上游 `sudoevolve/EUI-NEO` 源码，会编译失败**（缺本项目依赖的 API）。

```bash
git clone https://github.com/coderstory/DevDesk-clean.git
```

### 装依赖

<table align="center">
<tr><th align="left" width="150">平台</th><th align="left">命令</th></tr>
<tr><td><b>macOS</b></td><td><code>brew install cmake ninja openssl@3</code></td></tr>
<tr><td><b>Windows 11</b><br><sub>MSYS2 MinGW64</sub></td><td><code>pacman -S mingw-w64-x86_64-gcc mingw-w64-x86_64-sqlite3 mingw-w64-x86_64-curl mingw-w64-x86_64-openssl</code></td></tr>
</table>

### 构建 + 测试 + 运行

**唯一入口是 `scripts/build-test-run.sh`，不要手敲 cmake**——工具链 PATH、OpenSSL 路径、ccache、EUI-NEO 定位、发布形态守卫全部封装在脚本里，手敲会造出互相漂移的构建目录（详见 [`CLAUDE.md`](CLAUDE.md)「常用命令」段）。

```mermaid
flowchart LR
    G["git clone"] --> B["bash scripts/build-test-run.sh"]
    B --> K["杀旧进程 → 增量构建 → 测试 → 启动 app"]
    B -->|"--release 后（Windows）"| I["bash scripts/install-win-release.sh<br/>覆盖装机 + 自动重启"]
    B -->|"出安装包"| P["package-windows.sh → Inno Setup 用户级安装包<br/>package-macos.sh → DMG"]
```

<details>
<summary><b>脚本开关</b></summary>

<br>

| 开关 | 作用 |
|---|---|
| `--dev` | 开发内循环：仅增量构建（带 `--filter` 时加跑定向用例）；测试 / 守卫 / 启动全跳，收口前须完整跑一次 |
| `--clean` | 全量重建（默认增量） |
| `--release` | Release 构建（构建目录切到 `build-release/`，与 Debug 互不覆盖） |
| `--no-test` | 跳过测试 |
| `--no-run` | 只构建 + 测试，不启动 app |
| `--install` | **仅 macOS**：重组 `.app` 覆盖安装到 `/Applications`，装完校验 sha256 防装成旧二进制 |
| `--filter X` | 只跑描述含 X 的用例 |

</details>

### 装机与打包

- **Windows 装机**：`bash scripts/build-test-run.sh --release` 后跑 `bash scripts/install-win-release.sh`——覆盖安装到 `%LOCALAPPDATA%\Programs\DevDesk` 并自动重启，mpv / ConPTY 等随包资产带完整性断言。
- **Windows 安装包**：`bash scripts/package-windows.sh`——Inno Setup 用户级安装包（不提权），产出 `DevDesk-<ver>-setup.exe`。
- **macOS 安装包**：`bash scripts/package-macos.sh`——组装 `.app` + 收编非系统动态库 + 签名，产出 DMG。

**发布形态**：不强制单 exe，允许第三方开源依赖；优先静态链接，只能动态链接的库由安装程序携带并保证加载路径（如 Windows 终端所需的 `conpty.dll` + `OpenConsole.exe`、壁纸播放后端 `mpv.exe` 随包分发；第三方许可见 [`THIRD-PARTY-NOTICES.md`](THIRD-PARTY-NOTICES.md)）。

### 接入 Claude Code（MCP 服务）

1. 打开开关：设置 → 模块 → 「**MCP**」（默认关闭，打开即时生效；端口默认 `8931`，设置页可改）。
2. 注册进 Claude Code（本机回环，仅本机可访问）：

```bash
claude mcp add --transport http devdesk http://127.0.0.1:8931/mcp
```

3. 验证：`claude -p "用 mcp__devdesk__devdesk_server_info 报告 DevDesk 版本"`。

---

<h2 align="center"><a name="架构"></a>🏗 架构</h2>

四层模块化：入口装配页面，页面模块互相隔离，共享底座在下，GUI 框架垫底。

```mermaid
flowchart TD
    M["main.cpp（入口装配）"] --> P["11 个页面模块（src/module_*，各自独立静态库）"]
    P --> H["首页 / 笔记 / 变更管理 / 待办 / 定时 / Claude / 动态壁纸 / MCP / 终端 / 设置 / 关于"]
    P --> C["core（Result 错误返回 / SQLite / 日志 / 路径 / 主题 / Router）"]
    P --> L["platform（HTTP 客户端与服务端 / JSON / 终端后端 / 凭据保护）"]
    L --> C
    C --> E["EUI-NEO（仓内 vendor 的 GUI 框架，coderstory fork）"]
    L --> E
```

<h4 align="center">贯穿全局的几条约定</h4>

<table align="center">
<tr><th align="left" width="200">约定</th><th align="left">说明</th></tr>
<tr><td><b>不抛异常</b></td><td>所有错误经 <code>Result&lt;T&gt;</code> 返回，调用方必须显式处理</td></tr>
<tr><td><b>模块隔离</b></td><td>每个 <code>module_*</code> 是独立静态库，之间不可互相依赖</td></tr>
<tr><td><b>core 不反向依赖</b></td><td><code>core</code> 不依赖 <code>platform</code>，也不调用 GUI 框架的运行时行为</td></tr>
<tr><td><b>平台适配接口隔离</b></td><td>平台差异按 <code>*_macos.cpp</code> / <code>*_win.cpp</code> / <code>*_posix.cpp</code> 拆文件、CMake 选源；业务代码里没有平台宏</td></tr>
<tr><td><b>数据根在用户主目录</b></td><td>macOS <code>~/DevDesk</code>、Windows <code>%USERPROFILE%\DevDesk</code>；可用 <code>DEVDESK_DATA_ROOT</code> 覆盖</td></tr>
</table>

### 数据模型（核心表）

笔记本体是磁盘上的 `.md` 文件，数据库只存索引；其余数据全落本地 SQLite（`devdesk.db`）。密钥不进系统钥匙串，统一落 `app_secrets` 专表且不随同步外发。

```mermaid
erDiagram
    markdown_index ||--o{ markdown_note_tags : "打标"
    markdown_tags ||--o{ markdown_note_tags : ""
    todo_columns ||--o{ todo_tasks : "列内卡片"
    todo_tasks ||--o| todo_task_period : "周期"
    claude_profiles ||--o{ claude_call_logs : "调用日志"
    agent_tasks ||--o{ agent_runs : "运行"
    agent_runs ||--o{ agent_messages : "消息审计"

    markdown_index {
        TEXT path "笔记相对路径（文件本体在磁盘）"
        TEXT title
        INTEGER modified_at
    }
    markdown_fts {
        TEXT title "FTS5 全文索引（虚拟表）"
        TEXT content
    }
    markdown_tags {
        TEXT name
    }
    todo_columns {
        TEXT title "固定四列"
        INTEGER position
        TEXT kind "todo/doing/done/archive"
    }
    todo_tasks {
        INTEGER column_id
        TEXT title
        INTEGER priority
        INTEGER due_at
        TEXT doc_path "关联笔记路径"
    }
    todo_task_period {
        INTEGER period "0无 1每周 2每月"
        INTEGER anchor
    }
    claude_profiles {
        TEXT name
        TEXT base_url
        TEXT api_key_encrypted "凭据（靠库文件权限保护）"
        TEXT model
        INTEGER is_active "全局唯一激活"
    }
    claude_call_logs {
        INTEGER status_code
        INTEGER input_tokens
        INTEGER output_tokens
    }
    app_config {
        TEXT key "各模块 JSON 配置统一落点"
        TEXT value
    }
    app_secrets {
        TEXT service "密钥专表，不随同步外发"
        TEXT account
        TEXT value
    }
    agent_tasks {
        TEXT name
        TEXT goal
        TEXT trigger_type "manual/schedule/event..."
        INTEGER enabled
    }
    agent_runs {
        TEXT status
        INTEGER iterations
    }
    agent_messages {
        TEXT role
        TEXT content_json
    }
```

完整 schema（含定时调度 `schedule_*` 四表等）单一来源：`src/core/schema.h`。

---

<h2 align="center"><a name="项目状态"></a>📌 项目状态</h2>

<p align="center">
11 页全部注册（可插拔模块 8 个：笔记 / 变更管理 / 待办 / 定时 / Claude / MCP / 终端 / 动态壁纸；壁纸默认关闭。<code>首页</code> / <code>设置</code> / <code>关于</code> 恒在）<br>
全量测试以每次运行输出 <b><code>Total:</code></b> 为准（CI 双平台运行刷新，不在文档固化数字）<br>
<sub>Total 与 Passed 的差额是按平台条件跳过的用例（平台专属实现 / 无显示环境等），不是失败</sub>
</p>

<h4 align="center"><a name="平台支持"></a>平台支持</h4>

<table align="center">
<tr><th align="left">平台</th><th align="left">状态</th><th align="left">说明</th></tr>
<tr><td><b>macOS 27+</b> (arm64)</td><td>✅ 原生支持</td><td>窗口效果三档（关闭 / 半透 / 磨砂）走原生材质；壁纸走 AVFoundation 原生播放</td></tr>
<tr><td><b>Windows 11</b></td><td>✅ 原生支持</td><td>优先静态链接，ConPTY / mpv 等必要组件随安装包携带；窗口效果走 DWM 原生 API</td></tr>
</table>

---

<h2 align="center"><a name="文档"></a>📚 文档</h2>

<table align="center">
<tr><th align="left">文件</th><th align="left">内容</th></tr>
<tr><td><a href="AGENTS.md"><code>AGENTS.md</code></a></td><td>仓库结构与开发纪律入口（平台支持、构建纪律、代码约定）</td></tr>
<tr><td><a href="CLAUDE.md"><code>CLAUDE.md</code></a></td><td>开发指南：工具链、构建约定、架构约束、协作纪律</td></tr>
<tr><td><a href="docs/ARCHITECTURE.md"><code>docs/ARCHITECTURE.md</code></a></td><td>架构总览：分层、模块边界、数据流</td></tr>
<tr><td><a href="docs/superpowers/specs/"><code>docs/superpowers/specs/</code></a></td><td>设计与需求 spec（权威文档）</td></tr>
<tr><td><a href="docs/USER_GUIDE.md"><code>docs/USER_GUIDE.md</code></a></td><td>使用说明</td></tr>
<tr><td><a href="third_party/README.md"><code>third_party/README.md</code></a></td><td>第三方组件来源、重制命令与回归清单</td></tr>
</table>

---

<div align="center">

<sub>仓库只收录源码与配置：截图、构建产物、实验脚本与过程报告不入库（界面效果请本地构建后查看）</sub>

</div>

---

<div align="center">

<sub>以 <b>GNU General Public License v2.0</b> 发布 —— 见 <a href="LICENSE">LICENSE</a></sub>

</div>
