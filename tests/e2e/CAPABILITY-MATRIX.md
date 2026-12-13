# 网页终端明文通道（need#661）

ADR 0012 的无鉴权形态：服务监听后，同一局域网内任何设备免凭据即可打开终端、执行命令。
唯一门禁 = HTTP Host/Origin 白名单（回环 + 本机地址四态）+「服务默认关闭、用户手动开启」。
**不设口令 / 不设绑定 / 不设加密**。旧加密链（X25519 / HKDF / AES-GCM、WebCrypto 三引擎矩阵、
剪贴板能力矩阵）随验证链保删、不恢复；本文件只登记现存明文通道。

## 通道契约（src/module_terminal/web/web_routes.cpp、www/protocol.js）

| 通道 | 方法 | 请求 | 响应 |
|---|---|---|---|
| `/api/status` | GET | — | `{running,port,bindState,emptyReason?}` 明文 JSON |
| `/api/input` | POST | `{text?,keys?,bp?}`（keys=base64url 原始按键字节，优先；bp=bracketed paste） | `{}`；无活动会话 409 `no_active_session` |
| `/api/settings` | POST | `{fontFamily?,fontSize?,colorMode?,palette?,shell?,startupDir?}` | `{}`；启动目录不可用 400 `settings_failed` |
| `/api/stream` | GET | — | SSE `data: {"seq":N,"ev":"<type>","d":<payload>}`；帧 `ev=full\|rows`，`d={f:base64url 网格,d:dark}` |

- 无握手 / 无票据 / 无加密：任何能访问端口的设备即为已授权。
- SSE 事件类型：`session`（tabs 快照）/ `settings` / `full` / `rows` / `exit` / `desktop_restart`。
- 并发上限：SSE 订阅 8（`kMaxSubscribers`），超限 503 `too_many_streams`。
- 晚连接补快照：订阅接入即置 `forceFull_` 并补推 `session`，首帧必为 full（`_requestResync` 语义）。
- 静态资源嵌入（index.html / app.js / app.css / protocol.js / render.js），ETag 缓存。

## 验证入口

- 本机真跑（Debug）：`bash tests/e2e/run-e2e.sh`（起 Debug 产品 + 独立数据根 + 固定端口 + Playwright 首连）。
- ctest：`cmake -B build -DDEVDESK_BUILD_E2E=ON && ctest -L e2e --output-on-failure`。
- release 二进制无 `DEVDESK_WEB_AUTOSTART`（debug-only 入口），CI 侧 status 探活会显式
  `E2E_SKIP_NO_DISPLAY` 退 0（不静默绿）。
