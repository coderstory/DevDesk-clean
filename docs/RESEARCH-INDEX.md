
# RESEARCH-INDEX 调研与分析成果索引

> **单一登记源**：researcher / investigator / auditor 落盘的每份文档必须在此登记一行——不登记 = 未归档。
> **查重先行**：一切调研 / 分析类派单前先查本册，已覆盖的课题不重复调研、不重复联网。
> **分工**：战略基线级调研报告（`docs/strategy/` 01–13）由 [`00-总览索引.md`](strategy/00-总览索引.md) 管，本册不重复登记；本册管任务级成果。
> **时效**：条目对应文档超 30 天未核对 → 文档移入 `docs/archive/` 并从本册摘除（沿 CLAUDE.md「状态文档时效约定」）。

**登记格式**（一行一条，最新在上）：

```
- YYYY-MM-DD | 类型(调研/调查/审计) | 主题 — 一句话结论 | 路径
```

---

## 登记簿

- 2026-12-01 | 调研 | md 预览内渲染 mermaid（need 559 前置） — 纯 C++ 现成引擎仅 imgui_rich_md（MIT，flowchart 全、ER 无）→ 主推 vendor 其 mermaid 后端 + EUI-NEO 适配 + ER 二期自补；备选预渲染 PNG（md-editor QProcess+mmdc+sha1 缓存先例）；graphviz=EPL-2.0 可链接但 MinGW 静态未实证、mermaid→dot 转换器停更 11 年；QuickJS/WASM 无先例排除；EUI-NEO SVG=NanoSVG 无 text 是消费 mermaid SVG 的硬伤 | docs/research/2026-12-01-mermaid-render-options.md
- 2026-11-30 | 调研 | 全局快捷键系统外部事实（need 556 第一环） — Win 冲突注册即知（1409/1419，winerror.h 一手）；mac 跨 app 冲突注册期不可机器检测（Carbon 仅同进程，kEventHotKeyExclusive 例外，SDK 头文件一手）；录制控件无需新上游能力（input.h:262 onKeyEvent 先于内置编辑透传 + input_types.h:46-72 KeyModifiers 六字段齐）；热键缝=唯一新上游能力，API 草图与 PM 输入要点见报告 | docs/superpowers/research/2026-11-30-global-hotkey-research.md
- 2026-11-26 | 调研 | 待办模块现状调研（九路合并，只读，基线 dev 1f70a5ce；经审计修订） — 完善项 44 条（减法 3 / P1 8 / P2 18 / P3 15），开发项原判过三问门 5（审计后无黄标 2、标黄 3）、原判黄标 3、不过 1、淘汰 5、作废 1，需老板裁决 12 问；台账 3 条已交付未核账、标签全删已裁决未立项；性能耗时零实测 | docs/research/2026-11-26-todo-module-research.md
- 2026-11-26 | 调研 | 待办模块外部参照（业界口径 / 开源参照点 / EUI-NEO 能力可行性；经审计修订） — 业界 15 个关注面有 13 个精读来源；commit 级参照 13 仓（17 个可用参照行）；框架有 timePicker 未接入、无全局快捷键；R4「智能体写待办工具」因 6 工具已存在而作废 | docs/research/2026-11-26-todo-oss-reference.md
- 2026-11-24 | 审计 | need#490 网页终端威胁模型与验证方案 — 资产 12 项、攻击者 10 类、可执行验证 V1–V11（抓包/回环拒绝/票据撤销/令牌复用/限流/Host-Origin）；结论：防被动嗅探，不防主动 MITM、本机同用户进程、有权限扩展；残余风险 12 条，V1–V11 本次未运行 | docs/security/2026-11-24-need490-threat-model.md
- 2026-11-24 | 审计 | need#490 实现层审计复审（池 `2026-11-24-need490-impl-audit`，基线 dev 0e40903d + 修复 0fd8ce92） — P0 已修 2 / 部分 2（`cookieKey_` 每进程随机、`bound_`/TOTP 不持久化 → 「重启免登录」仍不成立）；P1 已修 5 / 部分 3 / 未修 2（关服务仍持锁调 `server_->stop()` 可死锁）| docs/superpowers/plans/2026-11-24-need490-impl-audit2.md
- 2026-11-24 | 测试 | need#490 QA 全量门禁（HEAD 0fd8ce92） — doctest 2618/2610 过 0 失败；probe 68/69（唯一红 `notepad_probe` = bug#495 既有）；模块隔离与 keychain 守卫绿，std-include 守卫红（`web_auth.cpp:277` 缺 `<system_error>`）| docs/superpowers/plans/2026-11-24-need490-qa.md
- 2026-11-24 | 调研 | need#490 F-01～F-28 功能核验（dev 0e40903d 只读走读） — 可验 6 / 已实现未验 17 / 未实现或与 PRD 不符 5（F-04 F-06 F-13 F-17 F-27），未跑构建与真机 | docs/superpowers/plans/2026-11-24-need490-feature-verify.md
- 2026-11-24 | 测试 | need#490 真机 UAT 手册（基线 dev 0fd8ce92） — 手机与电脑同 WiFi 打开桌面终端的分步验收脚本，每步给预期与「不对时先看什么」；面向产品/验收人，未执行 | docs/testing/2026-11-24-need490-uat-manual.md
- 2026-11-23 | 设计 | need#490 网页终端移动端 UI（绑定页/登录页/终端主界面/配置页 + 桌面「网页访问」专区，含 39 屏 demo） — 含实现期八项口径同步（设置页第 5 tab、退出卡双按钮、4 KB 断线补发队列、tab 名 32 字符上限等）| docs/design/2026-11-23-web-terminal-mobile-ui.md（demo：docs/design/2026-11-23-web-terminal-mobile-ui-demo.html）
- 2026-11-23 | 决策 | ADR 0010 网页终端应用层每会话加密 — HTTP 层仍明文、内容走 ChaCha20-Poly1305 每会话密钥；v1「浏览器 WebCrypto」经 Playwright 三引擎实测在非安全上下文不可用被推翻，改浏览器纯 JS 自实现 | docs/adr/0010-web-terminal-transport-encryption.md
- 2026-11-23 | 决策 | ADR 0009 网页终端暴露面与鉴权 — 默认关闭、开启后监听 0.0.0.0:7878、扫码绑定 + TOTP 六位码、回环免验、单设备绑定；第 3 条传输决策已被 ADR 0010 取代 | docs/adr/0009-web-terminal-lan-exposure.md
- 2026-11-23 | 审计 | need#490 第四轮闭环复审 — 需再改但技术设计可进实现：仅剩文档同步 1 条 P1（ADR 0010 影响段 S 编号仍写 S-24～S-27）+ 5 条 P2（AEAD 开销 29B 记错、角标上限覆盖缺等）| docs/superpowers/plans/2026-11-23-need490-audit4.md
- 2026-11-23 | 审计 | need#490 第三轮复审 — 需再改：P0 2/2 关闭，余 P1×4（3 条阻断实现：会话/票据上限两侧不一致、UI 仍写「停留不自动刷新」、S 编号未对齐 S-31）| docs/superpowers/plans/2026-11-23-need490-audit3.md
- 2026-11-23 | 审计 | need#490 第二轮复审 — 需再改、P0 未闭前不进实现：2 条 P0（二维码令牌进查询串、票据无随机 ID/无吊销表）+ 残余 P1 10 条；QR 容量、限流、nonce/重放窗等已核无问题 | docs/superpowers/plans/2026-11-23-need490-audit2.md
- 2026-11-23 | 计划 | need#490 网页终端实现切片计划 W1–W7 — 覆盖 F-01～F-26 + 老板裁决 F-27/F-28 + 功能干跑 P1 十一条；bug#491 已闭，bug#493 Windows CI 红仅阻塞 W7 双平台门禁 | docs/superpowers/plans/2026-11-23-need490-implementation-plan.md
- 2026-11-23 | 调查 | need#490 W1–W7 环境干跑（只读推演本机/CI 落地） — 阻塞 4（bug#491 未提交、worktree 子模块全空、git 代理指死端口、Windows CI 红）+ 摩擦 10 + 缺失 5；W1–W4 构建单测链可用，难点集中 W5/W7 前端与 E2E | docs/superpowers/plans/2026-11-23-need490-env-dryrun.md
- 2026-11-23 | 调查 | need#490 网页终端功能走查（feature dry-run，只读） — F-01～F-26 全有 PRD 条款但服务端 0 行；最大落地缺口在手机软键盘（无 Esc/Ctrl/Tab，主用途「手机跑 claude code」不可达，P0），断线韧性/重启空态/握手限流可利用面各存 P1 | docs/superpowers/plans/2026-11-23-need490-feature-dryrun.md

- 2026-11-10 | 审计 | 只读 MD 查看器 QA 收口 @ wt/mdv-int 6c30ea90 — 半成品：全量回归 1523 单测 Failed 0 + 探针 17/18 绿（agent_e2e 环境前置）；真机主路径可用但新缺陷 BUG-1（P1：中文路径 .md 打开失败，ASCII 对照正常）；假绿抽查 3 条变异全红过；mac 全域+真双击+真注册表链未验 | docs/research/2026-11-10-md-viewer-qa-report.md
- 2026-11-10 | 调查 | F-07 前置验证 POC：Win10 静默写 .md 关联生效性 — 部分生效：HKCU 注册表写入可持久化/回读/幂等，但 ShellExecute 双击实测两次均弹 OpenWith 选择器、notepad 零次拉起，生效默认未变；接管需用户显式选择 | docs/research/2026-11-10-f07-win-userchoice-poc.md
- 2026-11-10 | 调研 | 只读 MD 查看器·平台文件关联 + EUI-NEO 多窗口承载 — Win 单实例已有但第二实例路径丢失是最大缺口；macOS AppleEvent 链路已全通；EUI-NEO openWindow/scrollview 能力确认可用零上游缺口；Info.plist 缺有效 UTI 声明需补 UTImportedTypeDeclarations | docs/research/2026-11-10-md-viewer-file-assoc-multiwindow.md
- 2026-10-30 | 调研 | 需求场景支撑（老板 10-30 场景化材料整理）：记忆 4 / MCP 3 / 智能体 4 共 11 场景按「现状可用/差哪块」分层 | 三缺口收口：G-1 infer 真调（记忆原文直存，提炼模型从未真调）/ G-2 笔记 MCP（业务数据零暴露）/ G-3 cron 模板（= 需-8 S 级，第四出厂模板）；随行需-9 用量告警 S 级；附一天时间线；两份 spec 草案（需-8/需-9）同批落 docs/specs/ | docs/superpowers/research/2026-10-30-需求场景支撑.md
- 2026-10-29 | 调研 | engram 存储检索底座选型（池子系统输入） | 一手核实 7.68k★/MIT/SQLite+FTS5/MCP 27 工具；schema 精读判定：migrate 上游独占不可扩表、无自由 metadata 列、关系网绑定 observations——engram 适合作 Agent 记忆层，池子业务实体主存储应自建 pool.db（双库或纯自建待业务方案定） | docs/research/2026-10-29-engram-storage-selection.md
- 2026-10-28 | 调查 | memcpp S2 记忆模块 live 层验证 — venv/引擎对账、llama 联动、三视图截图、key 红线；4 处修复 1331450c/90cf043f/473204ff/00ac9931 | docs/superpowers/plans/2026-10-28-memcpp-s2-live-verify.md
- 2026-10-28 | 调查 | memcpp 端到端联调验收 — S3+S4 遗留 live 对账，5 处缺陷修复（MCP 会话缝/update 形参/delete 遗忘映射/UUID id 回填/融合段解析），Recall@5=100%，hook 真跑+ledger 闭环+fail-open | docs/superpowers/plans/2026-10-28-memcpp-e2e-verify.md
- 2026-10-27 | 审计 | 壁纸 P3a @ eec88dbb | PASS：2M7L2I（最重=死锁修复无自动回归网）；限定复审计 @ ef5bdf79+dce4a25a 通过（11 条全处置，新增仅 3 Info）| docs/superpowers/plans/2026-10-27-wallpaper-p3a-audit.md
- 2026-10-27 | 审计 | 壁纸 P5 UI @ eec88dbb | 有条件通过：3M3N（过滤宣称/遮罩z序/假绿）；限定复审计 @ ef5bdf79+dce4a25a 通过（6 条全修，残留 R-1 文案归源漂移 Low）| docs/superpowers/plans/2026-10-27-wallpaper-p5-ui-audit.md
- 2026-10-27 | 审计 | MCP 服务骨架 B1+B2+B3 提交段（4bccde3c..a028fb1e） — 有条件通过：2 major（SSRF 字面校验可被 userinfo/短拼 IPv4/v6 zone-id 绕过；台账 §3/§4 未回填且 B2 提交点门禁实红）+ 3 minor | docs/superpowers/plans/2026-10-27-mcp-b1b2b3-audit.md（feat/mcp-server-skeleton worktree）

## 存量补登欠账

- `docs/superpowers/plans/` 存量约 157 份文档（audit / research 混杂）先于本册存在、未经索引，补登为待派任务。**补登完成前，查重除本册外必须辅以 `grep` / 目录扫描 `docs/superpowers/plans/`**，不得只查本册就判定"未调研过"。
| 日期 | 类型 | 主题 | 一句话结论 | 路径 |
|---|---|---|---|---|
| 2026-10-27 | 实现复审 | MCP 骨架 B1+B2 自研「睁眼看世界」四维对照（html_to_markdown / SSRF / Streamable HTTP / 超时截断） | 站得住不打回：协议面 MUST 全对齐、超时截断最优；3 个 major 待收口批（IP 编码绕过+::/96、无会话头请求未 400、markdown 转义与嵌套有序列表缩进），自研方向在零依赖约束下成立但缺 turndown 转义表/缩进规则 | docs/superpowers/research/2026-10-27-mcp-implementation-review.md |
| 2026-10-27 | 实现复审·增量 | MCP 第二轮:B3 装配/排他绑定/安全收口权威参照/SSRF 第三遍/架构五维 | B3 装配与业界生命周期同构无 major;EXCLUSIVEADDRUSE 即微软 MUST、TIME_WAIT 代价业界常规;给收口批权威口径(标点转义合法超集、4 空格缩进、尾点 fail-closed)+新发现尾点绕过(1 行修);SSRF 防线除尾点外闭合;架构五维=精简优/高效优/可插拔合格/独立性合格/声明式欠佳(B5 演进路径已给,不阻塞 B4) | docs/superpowers/research/2026-10-27-mcp-round2-review.md |
| 2026-10-27 | 审计 | MCP 服务骨架 B1+B2+B3 提交段（4bccde3c..a028fb1e） | 有条件通过：2 major（SSRF 字面校验可被 userinfo/短拼 IPv4/v6 zone-id 绕过；台账 §3/§4 未回填且 B2 提交点门禁实红）+ 3 minor | docs/superpowers/plans/2026-10-27-mcp-b1b2b3-audit.md（feat/mcp-server-skeleton worktree） |
| 2026-10-27 | 调研 | MCP 网页正文主干提取（boilerplate removal）最小规则集 | 业界收敛三类信号（语义标签/类名关键词、链接密度、块文本量），单趟扫描器逐标签逐块即可移植；规则集 R1+R1b+R2 必做、R3 主容器锚定建议、R4 无障碍可选，阈值取保守端，规则全不命中时输出与现状完全一致 | docs/superpowers/research/2026-10-27-mcp-content-extraction-review.md |
| 2026-10-28 | 审计 | MCP 代理参数批+CA 批（eab2c496/cf990da3）六维独立审计 | 有条件通过：主路径与测试断言站得住；最重 = tcpReachable 未钉扎 env 代理致探测失真(http_client.cpp:154)+CA 接线零断言假绿风险+sendStreaming 忽略 Request.proxy，计 7 findings+2 informational | docs/superpowers/plans/2026-10-27-mcp-proxy-ca-audit.md |
| 2026-10-28 | 实证·终验 | MCP 菜单页 UI 终验（门控/侧栏/菜单页/弹窗试一下/三路关闭/开关联动，真窗口真操作+外部 curl 探活） | 可交付：场景 6/6、两轮 37 断言 0 FAIL；GET /mcp=405、关=连接拒绝、再开恢复 405、tools/list 与卡片集合一致；附 1 非阻塞瑕疵（弹窗 schema 文本溢出压「运行结果」标题） | docs/superpowers/plans/2026-10-28-mcp-menu-ui-verify.md |

| 2026-10-29 | 调研 | 现成美观流体效果 C++/GLSL 轮子（背景美化选型） | 一句话结论：无「拿来即用」的 C++ 成品；最优路=直接搬 PavelDoGreat/WebGL-Fluid-Simulation（16.7k★，MIT）的 GLSL shader 文件进 EUI-NEO shadertoy 缝；备选 bassicali/inkbox（59★，MIT，GPU Gems 稳定流体，C++/现代 OpenGL，染料墨水观感，shader 可拆）；kamindustries/touchFluid（238★，MIT）为 TouchDesigner 变体仅参考；tunabrain/gpu-fluid 上轮已封存不重复。Shadertoy 站单文件高赞流体未能二源核实具体条目，不列。 | docs/superpowers/research/2026-10-29-fluid-glsl-wheels.md |
| 2026-10-30 | 审计 | docs/ 全仓文档时效审计（341 份按 30 天口径） | 3 条已确认失实（EUI-NEO-CAPABILITIES.md:43/355-366/628 托盘菜单「不可行」——app.h:108 已有 trayMenu API）+CLAUDE.md 同款失实 1 条；待验证：fontWeight 切 face；归档候选仅 EUI-NEO-PR-PLAN.md（09-21）；其余顶层/strategy/specs 均未过期或有保留理由 | docs/superpowers/research/2026-10-30-docs-freshness-audit.md |
| 2026-10-30 | 摸底 | EUI-NEO 全局快捷键能力现状（需-12 收集箱核实项） | EUI-NEO 现状无全局 OS hotkey：键盘事件唯一入口=GLFW key callback（window_input_backend.cpp:238，仅聚焦投递），全仓无 RegisterHotKey/CGEventTap/addGlobalMonitor 实现，能力盘点 ❌ 记载仍准确。落地两条：EUI-NEO fork 加 hotkey 缝反哺（推荐，约 1 天，Win RegisterHotKey+WM_HOTKEY / mac addGlobalMonitor 需辅助功能权限）或 DevDesk platform 层自建；无三方依赖 | docs/superpowers/research/2026-10-30-global-hotkey-capability.md |
| 2026-10-30 | 调研 | 会话结束 hook 摸底（需-10）：Claude Code SessionEnd 事件与 payload | 事件名 SessionEnd、matcher=退出原因五值；payload=公共字段+reason，transcript_path 直指会话 jsonl 原文；硬约束=无决策控制+默认 1.5s 超时（async/环境变量可放宽）、强杀不发事件需对账补漏；本机用户级与仓级 hooks 均无 SessionEnd 配置零冲突 | docs/research/2026-10-30-session-end-hook-recon.md |
| 2026-10-30 | 调研 | 需求↔BUG 关联与状态联动最佳实践（Jira/Linear/GitHub 一手文档） | 已覆盖：需求↔BUG 父子外键≈sub-issues、按需求聚合查询、status_log 溯源；有差距 2 点（BUG 全关→父可关的 server 校验提示、兄弟条目间 blocked-by 依赖）；不必抄：多层嵌套/Jira 17 种 link 类型矩阵 | docs/superpowers/research/2026-10-30-issue-relation-practices.md |
| 2026-10-30 | 调研 | zcode bridge 两需求技术分析（需-14/15） | 三病灶在 fork 现源逐一实锤（app-server.js:1397 懒 stop/1391 reasoning 无尾缓冲/1429 收尾不同源），存量 patch git apply --check 通过、真会话三场景回归后半天级；结论=fork 自修不等 upstream；需-14 半天级，先做作需-15 验证前置 | docs/superpowers/research/2026-10-30-zcode-bridge-技术分析.md |
| 2026-10-30 | 调研 | 需-16 供应商自动切换技术面 | 切换点实锤=zcode 层 ~/.zcode/v2/provider_config.json 的 defaultModelSelection 一个字段（免费 start-plan↔付费套餐），DSH/bridge 不用动；探测=最小真实回合+失败报文判定+重试防误切；零新依赖半天级；权限授权仍前置卡点 | docs/superpowers/research/2026-10-30-provider-auto-switch-技术面.md |
| 2026-10-30 | spec | 需-16 供应商自动切换合成 spec（实现任务书） | 授权来源=老板娘依在案授权代批全自动版；切换点 provider_config.json 单字段+最小回合探测+重试防抖+原子写回+告警兜底；V-01~V-05 五条验收含真实切换两向验证 | docs/specs/2026-10-30-需16-供应商自动切换-spec.md |
| 2026-10-30 | 调研 | 看板 v2 数据层现成轮子（拿来主义先行） | Datasette（simonw/datasette，11,528★，Apache-2.0，10-23 在更）开箱即给 SQLite 只读 JSON API+任意列筛选，可顶替手搓只读端点或作其对照；未本地安装（pip 一条）；成本对比与取舍见群内结论，采纳再落 spec | （群内快答，未落独立文档）|
| 2026-11-24 | 设计 | 统一 tab 样式重设计方案（need#501 F1 第 2 轮定稿） | 用户拍板组合 = B 精修下划线（主形态，指示条置 tab 底部，S2.2 线已显式翻案）+ C 连体卡片（仅 notepad 文档 tab 栏）；A 一体轨道未采纳存档；尺寸档 40/36 与字 14.4/11.2 不动 | docs/design/2026-11-24-tab统一样式重设计-设计.md |
| 2026-11-24 | 设计 | 首页留白动画三档持续方案（need#506 F1 第 2 轮） | 用户拍板只要持续动画不要进场（A/C 出局存档）；三档梯度：弱 B1 页底墨染带（8 元素 alpha≤0.26）/ 中 B2 全域星尘双层视差（主推，16 元素 alpha≤0.22）/ 强 B3 流质晕层前景化（3 晕+6 点 alpha≤0.18）；全部 20fps 限帧泵+空闲零出帧（app_fluid.cpp 范本）、泵合流、首页不可见即停、减动效静态化 | docs/design/2026-11-24-首页动画-设计.md |
| 2026-11-24 | demo | need#506 首页动画第4轮风格选择盘（内容×3/几何×2/光晕×1，六案互不同族可切换） | 用户选定后再补定稿参数文档 | docs/design/2026-11-24-首页动画-选择盘-demo.html |
| 2026-11-24 | 定稿 | need#506 首页动画定稿：点阵波纹×打字机组合（用户拍板案3+4），全参数/数据源/性能降档/probe 格子齐 | 取代第1-3轮废弃方案 | docs/design/2026-11-24-首页动画-设计.md |
| 2026-12-01 | 调研 | need#561 编译/测试速度瓶颈定位与提速方案（A-J+K 对比） | 10 分钟基线大头=守卫链（module isolation 逐文件 grep ~7000 次 spawn，实测下界 >20min）；链接已 lld 化（重链 1-6.5s，D/G 前提不成立）；编译大头=测试二进制 34-45% 且全仓零 PCH；EUI-NEO 头被 613 文件直连=增量杀手；推荐 K1 守卫单遍化(S)→K2 --dev 纪律→C PCH(S-M)，E/G/H 不推荐 | docs/research/2026-12-01-build-speed-bottleneck.md |
| 2026-12-02 | 调研 | need#561 I 项：测试用例资产审计（只读，删/合候选清单） | 2635 例全量扫描+2445 例块级解析：真弱用例仅 2 条（0.08%），大家族全是异构场景网格非参数轰炸；删/并候选合计 13 条（2 删+11 并），编译收益≈0（同 TU 删用例不省编译，实证=streaming_stress 6 例编 93s）、执行收益≈0.5s——测试资产健康，编译杠杆仍在 PCH（前作 C 方案） | docs/research/2026-12-02-test-asset-audit.md |
| 2026-12-02 | 审计 | need#581 全 UI 对齐审计（真窗口几何+墨迹双通道，只读） | 16 页 2474 元素 10819 行配对：真实偏差仅 8 项（web_access port 行 7.1px 实测确认 + 模块格/壁纸空态 2 项口径裁定 + 2-3.7px 字形光学族 5 项），84 组证伪排除（带边框控件首行带伪影 17 / tab 指示条 5 / 装饰层 / 关态弹窗幻影）；修复批建议 A(1 处)/B(口径联动 #578)/C(亚阈值并入 bug#579)；探针 need581_align_audit_probe 可转回归基线 | docs/research/2026-12-02-ui-alignment-audit.md |
| 2026-12-02 | 设计 | need#583 网页终端 MFA 绑定重设计（标准形态，用户拍板 demo） | QR=otpauth 直扫+桌面六位码确认+密钥落 app_secrets+解绑弹窗；S0-S5+D1 状态机全参数（断点 672/左列 360/QR160/主钮 96×40/Compact 420×240）；demo 已拍板「UI 没啥问题」 | docs/design/2026-12-02-need583-网页终端MFA绑定重设计.md |
| 2026-12-21 | 调研 | bug#7 Windows 窗口化 IME 候选框错位根因（只读，全屏正确/窗口化钉左上） | 应用侧几何与下发链实证无病（ime-trace 11 会话 eui/win 两段一致非零随光标步进）；病灶收敛 OS/IME 消费端：首选 ime_bridge.c:204 CFS_EXCLUDE\|CFS_CANDIDATEPOS 非法组合（微软文档单选）、次选 SETCONTEXT 未清 ISC_SHOWUI* 标志；「全屏对」判别变量=客户区原点（最大化(0,0)掩盖/窗口化(27,28)暴露）；判别实验 A-D+修法方向+防回归格子齐备；伴生光标渲染症状初判异根 | docs/superpowers/plans/2026-12-21-bug7-IME窗口化错位-调研.md |
