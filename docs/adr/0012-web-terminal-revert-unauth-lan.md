# ADR 0012：还原内置网页终端（剥除验证链，无鉴权形态）

Status: accepted

Date: 2026-12-13

Supersedes: ADR 0011（移除决策）——ADR 0011 的删除被推翻，网页终端原功能还原；同时剥除其验证机制。

## 背景

ADR 0011（2026-12-11）曾整块删除内置网页终端（need#490），理由是攻击面与零使用。老板 2026-12-13 拍板推翻该决策：**原功能原样还原**，但**验证机制整链删除、不回归**——即恢复「局域网浏览器开终端」的能力，去掉扫码绑定 / TOTP / 每会话加密 / 会话票据 / 握手限流等验证链。

## 决策

1. **还原网页终端能力**：`src/module_terminal/web/`（服务 / 网格帧编码 / SSE 桥 / 会话桥 / 路由）、`core::IWebTerminalService`、设置页「网页终端」tab 与网页访问卡、终端设置 `webPort` 持久化、前端 `www/`（index.html / app.js / protocol.js / render.js / app.css）、对应单测与探针，全部恢复。
2. **剥除验证链（保删，不恢复）**：
   - `src/platform/web_crypto.*`（X25519 / HKDF / ChaCha20-Poly1305 / base64url 原语）
   - `src/platform/net_interfaces.*`（本机 IPv4 枚举）
   - `src/module_terminal/web/web_auth.*`（绑定令牌 / TOTP / 票据表 / 限流）
   - `src/module_terminal/web/web_crypto_session.*`（每会话加密）
   - `src/module_terminal/web/qr/`（二维码编码器）
   - 前端 `www/crypto.js`（纯 JS 密码学）
   - `tests/e2e/`（Playwright 加密链 E2E）
   - 路由 `/api/hs`、`/api/e`、`/api/login`、`/api/logout`、`/api/bind/*`；设置项 `webBindDismissed`
3. **无鉴权形态（风险留档，老板知情拍板）**：服务监听后，**同一局域网内任何设备免凭据即可打开终端、执行命令**。唯一门禁是 HTTP Host/Origin 白名单（回环 + 本机地址）与「服务默认关闭、用户手动开启」。**不设口令、不设绑定、不设加密**。
4. **保留的通道**：明文 JSON `POST /api/input` / `POST /api/settings`、明文 SSE `GET /api/stream`（帧为 base64url 编码的二进制网格，非加密）、`GET /api/status`。静态资源嵌入与 Host/Origin 校验不变。

## 理由

- **老板令优先**：ADR 0011 的删除决策被明确推翻；「原功能原样还原」是硬口径。
- **验证链与功能解耦**：鉴权 / 加密 / 绑定属安全机制，与「网页终端能跑」这一能力正交；剥除后主链（启停 / 输入 / 帧推送 / tab 同步 / 设置）零改动即可工作。
- **无鉴权是已知代价而非疏漏**：ADR 0009 起「默认关闭 + 鉴权」的风险模型不再成立；现形态下「开启网页终端」等同于「向局域网开放本机 shell」。已按老板令留档，**建议下一迭代另立需求加静态口令**（不在本次范围）。

## 影响

- 设置页回到 5 个 tab；`settings_config` 顶层键数 33（`webBindDismissed` 已剥）。
- 网页访问卡回到最小形态：服务开关 + 端口 + 访问地址列表。
- 服务 Host 白名单固定为回环四态（`net_interfaces` 剥除后不再枚举网卡地址）。
- CI 去掉 Playwright E2E 步骤（依赖加密链）；如需首连冒烟，另立需求用明文 fetch 写最小脚本。

## 被否决的备选

- **保留验证链只关开关**：老板令为「整链删除、不回归」，冻结保留仍要为其维护与审计付费。
- **只还原 UI 不还原后端**：无入口的 HTTP 服务属死代码，且本次目标是可用能力。
