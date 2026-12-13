#!/usr/bin/env bash
# 网页终端无加密版 E2E 入口（need#661）：CI 与本机共用。
# 起 Debug 产品（独立 DEVDESK_DATA_ROOT + 固定端口，web_terminal_e2e.mjs 内部自起自清），
# 跑 Playwright 首连用例；release 二进制无 debug-only 自启入口时显式 E2E_SKIP_NO_DISPLAY
# 退 0（不静默绿）。--bin 可指定产品路径。
set -euo pipefail
cd "$(dirname "$0")"
if [ "${DEVDESK_E2E_SKIP_INSTALL:-0}" != "1" ]; then
  npm ci
  npx playwright install chromium
fi
args=()
for a in "$@"; do args+=("$a"); done
exec node web_terminal_e2e.mjs ${args[@]+"${args[@]}"}
