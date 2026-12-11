# ADR 0011：移除内置网页终端

Status: accepted

Date: 2026-12-11

Supersedes: ADR 0009、ADR 0010（`src/module_terminal/web/` 整套网页终端已删除）

## 背景

网页终端（need#490）把本机 shell 暴露到局域网：带来明文 HTTP 攻击面、扫码 + TOTP + 每会话加密的完整鉴权链，以及前端静态资源、加密原语、路由与 E2E 测试矩阵的长期维护成本。实际使用量为零；该能力也不在「无人值守 + C++ 原生桌面常驻 + 业务绑定」三轴定位上。

老板 2026-12-11 拍板：彻底删除，不再冻结保留。

## 决策

1. **整块删除**：`src/module_terminal/web/`、`src/core/web_terminal_service.h`、设置页「网页终端」tab 与 `web_access_card`、终端设置的 `webPort` 字段、相关测试 / 探针 / E2E / CI 接线一并移除。
2. **保留历史记录**：ADR 0009 / 0010 标记 `Superseded by ADR 0011`，原文不删，供追溯。
3. **不改终端其它能力**：桌面终端的会话、图片、搜索、滚动等能力不受影响。

## 影响

- 设置页 tab 从 5 个收敛为 4 个（通用 / 模块 / 日志 / 同步）；`settings_config` 的 `webBindDismissed` 键不再读写。
- `TerminalSettings` 不再持久化 `webPort`；旧库残留键在下次保存整体重写时自然消失。
- `ServiceLocator` 不再注册 `IWebTerminalService`。
- 删除 `platform/web_crypto.*` 与 `platform/net_interfaces.*`（仅被网页终端使用）及 `tests/e2e/`。

## 被否决的备选

- **冻结保留（默认关闭、不维护）**：攻击面与依赖链仍在，审计与构建仍需为其付费，且零使用不产生价值。
- **只删 UI、保留后端**：留下无入口的 HTTP 服务与鉴权代码，属更隐蔽的死代码。
