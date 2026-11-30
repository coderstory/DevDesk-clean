#!/bin/bash
# scripts/check-docs-consistency.sh
# 文档↔代码一致性静态守卫（池 debt#494）。
#
# 只守两件真正会误导人的事：
#   A. 尺寸常量：文档写的「侧边栏宽 / 最小窗口」必须与 app_sidebar.h / main.cpp 一致；
#   B. 模块数：文档写的侧边栏模块数必须与 kModuleRegistry 一致。
#
# 不做的东西（想过但不做，避免过度防御）：
#   - 测试用例总数：文档已统一写「以运行输出 Total: 为准」，逐次比对增益低、假红多；
#   - 代码行号引用：行号每天都在漂，维护成本高于价值；
#   - 快捷键写法 / 术语口径：属文案评审，不是机械判据。
#
# 用法：bash scripts/check-docs-consistency.sh [--root DIR]
# 退出码：0 = 一致；1 = 发现不一致（打印 文件:行）；2 = 环境错
set -uo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
[ "${1:-}" = "--root" ] && ROOT="$2"

SIDEBAR_H="$ROOT/src/app_sidebar.h"
MAIN_CPP="$ROOT/src/main.cpp"
REGISTRY_H="$ROOT/src/app_registry.h"
for f in "$SIDEBAR_H" "$MAIN_CPP" "$REGISTRY_H"; do
  [ -f "$f" ] || { echo "环境错：缺 $f" >&2; exit 2; }
done

fail=0
report() { echo "❌ $1" >&2; fail=1; }

# ── A. 尺寸常量 ──
expanded=$(sed -n 's/.*kSidebarWidthExpanded *= *\([0-9]*\).*/\1/p' "$SIDEBAR_H" | head -1)
collapsed=$(sed -n 's/.*kSidebarWidthCollapsed *= *\([0-9]*\).*/\1/p' "$SIDEBAR_H" | head -1)
min_w=$(sed -n 's/.*kMinWindowLogicalWidth *= *\([0-9]*\).*/\1/p' "$MAIN_CPP" | head -1)
min_h=$(sed -n 's/.*kMinWindowLogicalHeight *= *\([0-9]*\).*/\1/p' "$MAIN_CPP" | head -1)
[ -n "$expanded" ] && [ -n "$collapsed" ] || { echo "环境错：读不到 kSidebarWidth*" >&2; exit 2; }

while IFS=: read -r file line rest; do
  if [[ $rest =~ 侧边栏宽[^0-9]*([0-9]+)/([0-9]+) ]]; then
    if [ "${BASH_REMATCH[1]}" != "$expanded" ] || [ "${BASH_REMATCH[2]}" != "$collapsed" ]; then
      report "$file:$line 侧栏宽写 ${BASH_REMATCH[1]}/${BASH_REMATCH[2]}，代码是 $expanded/$collapsed"
    fi
  fi
done < <(grep -rn "侧边栏宽" "$ROOT/CLAUDE.md" "$ROOT/AGENTS.md" "$ROOT/docs/USER_GUIDE.md" 2>/dev/null)

if [ -n "$min_w" ] && [ -n "$min_h" ]; then
  while IFS=: read -r file line rest; do
    if [[ $rest =~ "最小窗口?[^0-9]*([0-9]+)[ ]*[×xX][ ]*([0-9]+)" ]]; then
      if [ "${BASH_REMATCH[1]}" != "$min_w" ] || [ "${BASH_REMATCH[2]}" != "$min_h" ]; then
        report "$file:$line 最小窗写 ${BASH_REMATCH[1]}×${BASH_REMATCH[2]}，代码是 ${min_w}×${min_h}"
      fi
    fi
  done < <(grep -rn "最小窗口" "$ROOT/CLAUDE.md" "$ROOT/AGENTS.md" 2>/dev/null)
fi

# ── B. 模块数 ──
top=$(grep -c "PageId::" "$REGISTRY_H" 2>/dev/null || echo 0)
if [ "$top" -gt 0 ]; then
  while IFS=: read -r file line rest; do
    if [[ $rest =~ "([0-9]+)[ ]*个(侧边栏)?模块" ]]; then
      n="${BASH_REMATCH[1]}"
      if [ "$n" != "$top" ]; then
        report "$file:$line 写 $n 个模块，kModuleRegistry 有 $top 条 PageId 引用"
      fi
    fi
  done < <(grep -rn "个侧边栏模块\|个模块入口" "$ROOT/CLAUDE.md" "$ROOT/AGENTS.md" "$ROOT/docs/USER_GUIDE.md" 2>/dev/null)
fi

[ "$fail" = 0 ] && echo "✅ 文档一致性：尺寸常量与模块数均与代码一致"
exit "$fail"
