#!/usr/bin/env bash
# scripts/check-docs-consistency.sh
# 跨文档 / 文档↔代码一致性静态守卫（池 debt#494）。
#
# 背景：多轮复审后仍会残留「文档数值/术语与实现不一致」；本守卫把其中**可机械判定**的
# 几类钉成红绿，替代一轮人肉复审。不做语义评审（文案措辞/章节结构不在射程）。
#
# 断言（本守卫的全部契约）：
#   A. 测试用例总数不写死：文档里出现 Total 数字或「N 条/个用例」必须等于最近一次运行
#      日志的 `Total:`，否则该行必须写明「以运行输出 Total: 为准」。另外 AGENTS.md /
#      CLAUDE.md / docs/USER_GUIDE.md 必须带这口径声明（防口径被删后无人察觉）。
#   B. 模块数：src/app_registry.h 的 kModuleRegistry 行数派生真值 —
#      顶级项（无 parent）= 侧边栏条目数；去重门控键 = 可插拔模块数。文档里
#      「侧边栏页面模块（按注册顺序）：A / B / ...」的条目数与「**N 个模块可被设置页
#      模块开关插拔**」的 N 必须对上。
#   C. 尺寸常量：src/app_sidebar.h 的 kSidebarWidth{Expanded,Collapsed} 与
#      src/main.cpp 的 kMinWindowLogical{Width,Height} 为真值，文档里「展开 N px /
#      折叠 N px」「最小窗口 W × H」取**首个**数值对，不许与代码漂移（历史口径写在
#      首个数值对之后的摄影式叙述不算违规，如「由 220 px 收窄至 200 px」）。
#   D. 快捷键 modifier：文档出现裸 `Ctrl+键`（同一行无 ⌘）即违规——平台化口径是
#      ⌘/Ctrl；Windows 专属章节（标题含 Windows）与「快捷键修饰：Ctrl」类声明行豁免。
#   E. 代码行号引用：文档写 `main.cpp:N`（可带 `-M`）且同行为 `kSymbol` 命名引用时，
#      被引行号 ±10 行内必须真能出现该符号，否则判行号漂移。
#
# 退出码：0 = 一致；1 = 发现不一致（逐条打印 文件:行）；2 = 环境错（不得静默绿）
#
# 用法：bash scripts/check-docs-consistency.sh [--root DIR] [--run-log FILE] [--self-test] [-q]
#   --root DIR    被检查的仓库根（默认 = 本脚本所属 git 仓库根，worktree 即该 worktree）
#   --run-log FILE 指定「最近一次运行」日志（默认自动取 evidence/ 与 build/ 下 mtime
#                 最新的 *.log；无日志且文档写死总数 = 无法判定 → 判违规并要求补声明）
#   --self-test   在临时目录造合成树，先证明全一致树为绿，再逐项注入坏值证明能红
set -uo pipefail

usage() {
    echo "用法: bash scripts/check-docs-consistency.sh [--root DIR] [--run-log FILE] [--self-test] [-q]" >&2
}

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SELF_FILE="$SELF_DIR/$(basename "${BASH_SOURCE[0]}")"
ROOT="$(git -C "$SELF_DIR" rev-parse --show-toplevel 2>/dev/null || dirname "$SELF_DIR")"
RUN_LOG=""
SELF_TEST=0
QUIET=0

while [ $# -gt 0 ]; do
    case "$1" in
        --root)
            [ $# -ge 2 ] || { usage; exit 2; }
            ROOT="$2"; shift 2 ;;
        --run-log)
            [ $# -ge 2 ] || { usage; exit 2; }
            RUN_LOG="$2"; shift 2 ;;
        --self-test)
            SELF_TEST=1; shift ;;
        -q|--quiet)
            QUIET=1; shift ;;
        -h|--help)
            usage; exit 0 ;;
        *)
            echo "未知参数: $1" >&2; usage; exit 2 ;;
    esac
done

[ -d "$ROOT" ] || { echo "环境错：仓库根不存在：$ROOT" >&2; exit 2; }
ROOT="$(cd "$ROOT" && pwd)"

V=0          # 违规条数
SKIPPED=0    # 跳过的检查项（锚点缺失等）
ENVERR=0     # 环境错（缺真值源 = 无法判定，不静默绿）

viol() {  # $1=file(相对仓库根) $2=line $3=message
    printf '%s:%s: %s\n' "$1" "$2" "$3"
    V=$((V + 1))
}
note()  { [ "$QUIET" = 1 ] || printf 'OK: %s\n' "$*"; }
skip()  { SKIPPED=$((SKIPPED + 1)); printf 'SKIP: %s\n' "$*"; }

DOCS="AGENTS.md CLAUDE.md README.md docs/USER_GUIDE.md docs/UI-UX-DESIGN.md GLOSSARY.md"

# ---------- A. 测试用例总数 ----------
# 输出：最近一次运行日志路径（stdout 首行）+ Total 值（次行）；找不到返回 1
find_latest_run_log() {
    # 排除 build/testtmp/shard-run-*/：分片日志只含 1/N 子集的行数，拿它当「最近一次运行」
    # 会把合法文档判红（分片总和不等于全量 Total）。evidence/ 归档与整跑日志优先。
    local f latest=""
    for f in $(find "$ROOT/evidence" "$ROOT/build" -type f -name '*.log' 2>/dev/null \
               | grep -v '/testtmp/' ); do
        grep -q 'Total:' "$f" 2>/dev/null || continue
        if [ -z "$latest" ] || [ "$f" -nt "$latest" ]; then latest="$f"; fi
    done
    [ -n "$latest" ] || return 1
    printf '%s\n' "$latest"
}

run_total() {  # $1=log 文件 → 打印最后一次 Total 数字
    awk '
        /Total:/ {
            s = $0
            sub(/.*Total:[[:space:]]*/, "", s)
            sub(/[^0-9].*/, "", s)
            if (s != "") t = s
        }
        END { if (t != "") print t; else exit 1 }
    ' "$1"
}

check_test_totals() {
    local log total="" f
    if [ -n "$RUN_LOG" ]; then
        [ -f "$RUN_LOG" ] || { echo "环境错：--run-log 文件不存在：$RUN_LOG" >&2; ENVERR=1; return; }
        log="$RUN_LOG"
    else
        log="$(find_latest_run_log)" || log=""
    fi
    [ -n "$log" ] && total="$(run_total "$log")" || true

    # A1. 口径声明必须留在三份主文档（口径被删 = 后人无从判断该不该写死）
    local d
    for d in AGENTS.md CLAUDE.md docs/USER_GUIDE.md; do
        [ -f "$ROOT/$d" ] || continue
        if ! grep -q '以运行' "$ROOT/$d" 2>/dev/null; then
            viol "$d" "-" "缺测试总数口径声明（应写明「以运行输出 Total: 为准，不写死」）"
        fi
    done

    # A2. 写死的数字：必须等于最近一次运行日志，或该行自带口径声明
    local hits ln text num
    for f in $DOCS; do
        [ -f "$ROOT/$f" ] || continue
        hits="$(grep -nE 'Total:[[:space:]]*[0-9]+|[0-9]{3,}[[:space:]]*(条|个)用例|用例总数[^0-9]{0,8}[0-9]{3,}' "$ROOT/$f" 2>/dev/null)" || continue
        while IFS= read -r ln_text; do
            [ -n "$ln_text" ] || continue
            ln="${ln_text%%:*}"
            text="${ln_text#*:}"
            if printf '%s' "$text" | grep -q '以运行'; then
                continue   # 显式声明以运行为准 = 合法写法
            fi
            num=""
            if printf '%s' "$text" | grep -qE 'Total:[[:space:]]*[0-9]+'; then
                num="$(printf '%s' "$text" | sed -nE 's/.*Total:[[:space:]]*([0-9]+).*/\1/p' | head -1)"
            elif printf '%s' "$text" | grep -qE '[0-9]+[[:space:]]*(条|个)用例'; then
                num="$(printf '%s' "$text" | sed -nE 's/.*[^0-9]([0-9]{3,})[[:space:]]*(条|个)用例.*/\1/p' | head -1)"
            elif printf '%s' "$text" | grep -qE '用例总数[^0-9]*[0-9]{3,}'; then
                num="$(printf '%s' "$text" | sed -nE 's/.*用例总数[^0-9]*([0-9]{3,}).*/\1/p' | head -1)"
            fi
            [ -n "$num" ] || continue
            if [ -z "$total" ]; then
                viol "$f" "$ln" "写死测试总数 ${num}，但找不到最近一次运行日志（无法核对）——改为「以运行输出 Total: 为准」"
            elif [ "$num" != "$total" ]; then
                viol "$f" "$ln" "测试总数写死 ${num}，最近一次运行 Total: ${total}（日志 ${log#"$ROOT"/}）；应改为「以运行输出 Total: 为准」"
            fi
        done <<EOF
$hits
EOF
    done
    note "A 测试用例总数（日志=${log:-无} Total=${total:-未知}）"
}

# ---------- B. 模块数 ----------
registry_truth() {  # 输出：行数 顶级项数 去重门控键数
    local reg="$ROOT/src/app_registry.h"
    [ -f "$reg" ] || return 1
    local rows top keys
    rows="$(grep -cE '^[[:space:]]*\{::core::PageId::' "$reg")"
    top="$(awk '/^[[:space:]]*\{::core::PageId::/ {
                    n = gsub(/::core::PageId::/, "&")
                    if (n == 1) c++
               } END { print c + 0 }' "$reg")"
    keys="$(grep -E '^[[:space:]]*\{::core::PageId::' "$reg" | grep -oE 'kModuleId[A-Za-z]+' | sort -u | wc -l | tr -d ' ')"
    printf '%s %s %s\n' "$rows" "$top" "$keys"
}

check_module_counts() {
    local reg="$ROOT/src/app_registry.h"
    if [ ! -f "$reg" ]; then
        echo "环境错：缺真值源 src/app_registry.h（无法判定模块数）" >&2; ENVERR=1; return
    fi
    local truth rows top keys
    truth="$(registry_truth)" || { echo "环境错：解析 src/app_registry.h 失败" >&2; ENVERR=1; return; }
    rows="${truth%% *}"; top="${truth#* }"; top="${top%% *}"; keys="${truth##* }"

    local f hits ln text want got
    # B1. 「侧边栏页面模块（按注册顺序）：A / B / ...」条目数 == 顶级项数
    f="docs/USER_GUIDE.md"
    if [ -f "$ROOT/$f" ] && grep -q '侧边栏页面模块（按注册顺序）' "$ROOT/$f"; then
        hits="$(grep -n '侧边栏页面模块（按注册顺序）' "$ROOT/$f")"
        ln="${hits%%:*}"
        text="${hits#*:}"
        text="${text#*：}"
        text="${text%%。*}"                 # 截到首个句号（「。其中 …」之后不算条目）
        # 条目 = 按 "/" 切的非空 token（括号内的分组说明不含 "/"，不会虚增）
        got="$(printf '%s' "$text" | awk -F'/' '{ n = 0; for (i = 1; i <= NF; i++) if ($i ~ /[^[:space:]]/) n++; print n }')"
        if [ "$got" != "$top" ]; then
            viol "$f" "$ln" "侧边栏条目数 ${got} ≠ kModuleRegistry 顶级项数 ${top}（总行 ${rows}）"
        else
            note "B1 侧边栏条目数 = ${top}"
        fi
    else
        skip "B1 未找到「侧边栏页面模块（按注册顺序）」锚点（文档改版？请同步本守卫）"
    fi

    # B2. 「**N 个模块可被设置页模块开关插拔**」N == 去重门控键数
    f="docs/USER_GUIDE.md"
    if [ -f "$ROOT/$f" ] && grep -qE '\*\*[0-9]+ 个模块可被' "$ROOT/$f"; then
        hits="$(grep -nE '\*\*[0-9]+ 个模块可被' "$ROOT/$f" | head -1)"
        ln="${hits%%:*}"
        text="${hits#*:}"
        want="$(printf '%s' "$text" | grep -oE '\*\*[0-9]+ 个模块可被' | grep -oE '[0-9]+')"
        if [ "$want" != "$keys" ]; then
            viol "$f" "$ln" "可插拔模块数写 ${want}，kModuleRegistry 去重门控键 ${keys}"
        else
            note "B2 可插拔模块数 = ${keys}（注册行 ${rows}，含分组父子行）"
        fi
    else
        skip "B2 未找到「**N 个模块可被…插拔**」锚点"
    fi
}

# ---------- C. 尺寸常量 ----------
check_sizes() {
    local side="$ROOT/src/app_sidebar.h" mainc="$ROOT/src/main.cpp"
    if [ ! -f "$side" ] || [ ! -f "$mainc" ]; then
        echo "环境错：缺真值源 src/app_sidebar.h 或 src/main.cpp（无法判定尺寸常量）" >&2
        ENVERR=1; return
    fi
    local exp col minw minh
    exp="$(sed -nE 's/.*kSidebarWidthExpanded[[:space:]]*=[[:space:]]*([0-9]+).*/\1/p' "$side" | head -1)"
    col="$(sed -nE 's/.*kSidebarWidthCollapsed[[:space:]]*=[[:space:]]*([0-9]+).*/\1/p' "$side" | head -1)"
    minw="$(sed -nE 's/.*kMinWindowLogicalWidth[[:space:]]*=[[:space:]]*([0-9]+).*/\1/p' "$mainc" | head -1)"
    minh="$(sed -nE 's/.*kMinWindowLogicalHeight[[:space:]]*=[[:space:]]*([0-9]+).*/\1/p' "$mainc" | head -1)"
    if [ -z "$exp" ] || [ -z "$col" ] || [ -z "$minw" ] || [ -z "$minh" ]; then
        echo "环境错：尺寸常量解析失败（sidebar=${exp:-?}/${col:-?} min=${minw:-?}x${minh:-?}）" >&2
        ENVERR=1; return
    fi

    local f ln_text ln text got
    for f in $DOCS; do
        [ -f "$ROOT/$f" ] || continue
        while IFS= read -r ln_text; do
            [ -n "$ln_text" ] || continue
            ln="${ln_text%%:*}"
            text="${ln_text#*:}"
            # 展开宽 N px（历史口径「由 220 px 收窄至」因前缀不齐不命中）
            if [[ $text =~ 展开(宽度|宽)?[[:space:]]*[:：]?[[:space:]]*([0-9]+)[[:space:]]*px ]]; then
                got="${BASH_REMATCH[2]}"
                [ "$got" = "$exp" ] || viol "$f" "$ln" "侧边栏展开宽写 ${got}px，src/app_sidebar.h 为 ${exp}px"
            fi
            if [[ $text =~ 折叠(宽度|宽)?[[:space:]]*[:：]?[[:space:]]*([0-9]+)[[:space:]]*px ]]; then
                got="${BASH_REMATCH[2]}"
                [ "$got" = "$col" ] || viol "$f" "$ln" "侧边栏折叠宽写 ${got}px，src/app_sidebar.h 为 ${col}px"
            fi
            # 紧凑写法「侧边栏宽 208/72」也要核（208 是 need372 前的旧值）
            if [[ $text =~ 侧边(栏|条)宽[^0-9]{0,12}([0-9]+)[^0-9]{1,6}([0-9]+) ]]; then
                if [ "${BASH_REMATCH[2]}" != "$exp" ] || [ "${BASH_REMATCH[3]}" != "$col" ]; then
                    viol "$f" "$ln" "侧边栏宽写 ${BASH_REMATCH[2]}/${BASH_REMATCH[3]}，src/app_sidebar.h 为 ${exp}/${col}"
                fi
            fi
            # 最小窗口：取该行**首个** W×H 数值对（其后为历史口径叙述，允许保留）
            if [[ $text =~ 最小窗(口)?[^0-9]{0,12}([0-9]{3,4})[[:space:]]*[×x][[:space:]]*([0-9]{3,4}) ]]; then
                if [ "${BASH_REMATCH[2]}" != "$minw" ] || [ "${BASH_REMATCH[3]}" != "$minh" ]; then
                    viol "$f" "$ln" "最小窗口写 ${BASH_REMATCH[2]}×${BASH_REMATCH[3]}，src/main.cpp 为 ${minw}×${minh}"
                fi
            fi
        done <<EOF
$(grep -nE '展开|折叠|最小窗|侧边(栏|条)宽' "$ROOT/$f" 2>/dev/null)
EOF
    done
    note "C 尺寸常量（侧栏 ${exp}/${col}px，最小窗 ${minw}×${minh}）"
}

# ---------- D. 快捷键 modifier ----------
check_modifiers() {
    local f ln_text ln text heading declared=0
    for f in $DOCS; do
        [ -f "$ROOT/$f" ] || continue
        grep -q '⌘/Ctrl' "$ROOT/$f" && declared=1
        while IFS= read -r ln_text; do
            [ -n "$ln_text" ] || continue
            ln="${ln_text%%:*}"
            text="${ln_text#*:}"
            # 裸 Ctrl+（同行无 ⌘）= 未平台化
            printf '%s' "$text" | grep -q 'Ctrl+' || continue
            printf '%s' "$text" | grep -q '⌘' && continue
            # Windows 专属章节（标题语境 = Windows）豁免
            heading="$(printf '%s' "$ln_text" | awk -F'\t' '{ print $2 }')"
            case "$heading" in *Windows*|*windows*) continue ;; esac
            # 平台声明行（「快捷键修饰：Ctrl」「偏好设置：Ctrl+,」）豁免
            printf '%s' "$text" | grep -qE '快捷键修饰[：:][^C]*Ctrl|偏好设置[：:][^C]*Ctrl' && continue
            viol "$f" "$ln" "裸 Ctrl 快捷键未平台化（应写 ⌘/Ctrl+X）"
        done <<EOF
$(awk '
    /^#{1,6}[[:space:]]/ { h = $0 }
    /Ctrl\+/ && !/⌘/ { printf "%d:%s\t%s\n", FNR, $0, h }
' "$ROOT/$f" 2>/dev/null)
EOF
    done
    if [ "$declared" = 0 ]; then
        viol "docs/USER_GUIDE.md" "-" "缺 ⌘/Ctrl 平台化快捷键口径声明（任一文档都没有 ⌘/Ctrl 写法）"
    fi
    note "D 快捷键 modifier"
}

# ---------- E. 文档里的代码行号引用 ----------
check_line_refs() {
    local src="$ROOT/src/main.cpp"
    [ -f "$src" ] || { echo "环境错：缺 src/main.cpp（无法核对行号引用）" >&2; ENVERR=1; return; }
    local f ln_text ln text range lo hi sym actual ok
    for f in $DOCS; do
        [ -f "$ROOT/$f" ] || continue
        while IFS= read -r ln_text; do
            [ -n "$ln_text" ] || continue
            ln="${ln_text%%:*}"
            text="${ln_text#*:}"
            # 无可核对的符号名（纯行号提及）→ 不在本检查射程
            printf '%s' "$text" | grep -qE '(^|[^A-Za-z0-9_])k[A-Z][A-Za-z0-9]*' || continue
            ok=0
            # 逐个引用区间核对：区间内出现**任一**被引符号即视为对齐
            for range in $(printf '%s' "$text" | grep -oE 'main\.cpp:[0-9]+(-[0-9]+)?' | sed -E 's/main\.cpp://; s/-/ /'); do
                lo="${range%% *}"; hi="$lo"
                case "$range" in *" "*) hi="${range#* }" ;; esac
                lo=$((lo - 10)); [ "$lo" -lt 1 ] && lo=1
                hi=$((hi + 10))
                for sym in $(printf '%s' "$text" | grep -oE '(^|[^A-Za-z0-9_])k[A-Z][A-Za-z0-9]*' | sed 's/^.//; s/^\([^k]\)//'); do
                    if sed -n "${lo},${hi}p" "$src" | grep -F -q "$sym"; then ok=1; break 2; fi
                done
            done
            if [ "$ok" = 0 ]; then
                sym="$(printf '%s' "$text" | grep -oE '(^|[^A-Za-z0-9_])k[A-Z][A-Za-z0-9]*' | sed 's/^.//; s/^\([^k]\)//' | head -1)"
                actual="$(grep -F -n "$sym" "$src" | head -1 | cut -d: -f1)"
                viol "$f" "$ln" "行号引用漂移：${sym} 实际在 src/main.cpp:${actual:-未找到}"
            fi
        done <<EOF
$(grep -nE 'main\.cpp:[0-9]+' "$ROOT/$f" 2>/dev/null)
EOF
    done
    note "E 文档→代码行号引用"
}

# ---------- --self-test ----------
make_fixture() {  # $1=目录
    local d="$1"
    mkdir -p "$d/src" "$d/docs" "$d/evidence"
    cat > "$d/src/app_registry.h" <<'FIX'
// fixture
inline constexpr ModuleEntry kModuleRegistry[] = {
    {::core::PageId::Home,     nullptr, "首页", "x", &create_home_module},
    {::core::PageId::Markdown, kModuleIdMarkdown, "笔记", "x", &create_markdown_module},
    {::core::PageId::ReleaseGroup, kModuleIdRelease, "上线", "x", &create_release_group_module},
    {::core::PageId::ReleaseTasks, kModuleIdRelease, "任务", "x", &create_release_tasks_module, ::core::PageId::ReleaseGroup},
    {::core::PageId::Settings, nullptr, "设置", "x", &create_settings_module},
};
FIX
    cat > "$d/src/app_sidebar.h" <<'FIX'
constexpr float kSidebarWidthExpanded = 200.0f;
constexpr float kSidebarWidthCollapsed = 72.0f;
FIX
    cat > "$d/src/main.cpp" <<'FIX'
constexpr int kInitialWindowLogicalWidth = 1600;
constexpr int kInitialWindowLogicalHeight = 1000;
constexpr int kMinWindowLogicalWidth = 1000;
constexpr int kMinWindowLogicalHeight = 640;
FIX
    cat > "$d/AGENTS.md" <<'FIX'
测试基线：**用例总数以运行输出 `Total:` 为准，不要在文档写死**。
FIX
    cat > "$d/CLAUDE.md" <<'FIX'
用例总数以运行输出 `Total:` 为准。
- **最小窗口**：**1000 × 640（逻辑单位）**（`main.cpp:3` 的 `kMinWindowLogical*`）。
FIX
    cat > "$d/README.md" <<'FIX'
任务归档；键盘移动（⌘/Ctrl+↑↓）。
FIX
    cat > "$d/docs/USER_GUIDE.md" <<'FIX'
> 测试用例总数以运行输出 `Total:` 为准，不在文档写死。
> 本文快捷键统一写作 **⌘/Ctrl+X**：macOS 按 ⌘，Windows 按 Ctrl。
侧边栏页面模块（按注册顺序）：首页 / 笔记 / 上线（分组：任务 + 基础配置两个子页）/ 设置。其中 **2 个模块可被设置页模块开关插拔**。
- **侧边栏**：展开宽 200px / 折叠宽 72px
FIX
    cat > "$d/docs/UI-UX-DESIGN.md" <<'FIX'
| 侧边栏宽度 | 展开 200 px / 折叠 72 px |
| 最小窗口 | 1000 × 640 | 两次收窄自 1280×800 → 1200×720 |
FIX
    printf 'Phase A ...\n' > "$d/evidence/run.log"
    printf 'Total: 2774 Passed: 2766 Failed: 0\n' >> "$d/evidence/run.log"
}

run_guard() {  # $1=树根 → 执行本脚本；stdout 落 $2
    bash "$SELF_FILE" --root "$1" -q >"$2" 2>&1
}

expect() {  # $1=树 $2=want_rc $3=期望输出里的子串或空 $4=用例名
    local out rc
    out="$(mktemp "${TMPDIR:-/tmp}/dc-out.XXXXXX")"
    run_guard "$1" "$out"; rc=$?
    if [ "$rc" != "$2" ]; then
        echo "SELF-TEST 失败 [$4]：退出码 $rc，期望 $2" >&2
        sed 's/^/    /' "$out" >&2
        rm -f "$out"; SELF_FAIL=$((SELF_FAIL + 1)); return 1
    fi
    if [ -n "$3" ] && ! grep -qF "$3" "$out"; then
        echo "SELF-TEST 失败 [$4]：输出未提到「$3」" >&2
        sed 's/^/    /' "$out" >&2
        rm -f "$out"; SELF_FAIL=$((SELF_FAIL + 1)); return 1
    fi
    rm -f "$out"
    return 0
}

subst() {  # $1=file $2=旧串 $3=新串（单次替换，可移植写法）
    awk -v a="$2" -v b="$3" '
        !done && index($0, a) { i = index($0, a); $0 = substr($0, 1, i - 1) b substr($0, i + length(a)); done = 1 }
        { print }
    ' "$1" > "$1.tmp" && mv "$1.tmp" "$1"
}

self_test_run() {
    local work src mut
    SELF_FAIL=0
    work="$(mktemp -d "${TMPDIR:-/tmp}/dc-selftest.XXXXXX")"
    src="$work/good"
    make_fixture "$src"

    expect "$src" 0 "" "全一致合成树应绿"

    # 1) 模块数漂移：可插拔 2 → 3
    mut="$work/bad-modules"; cp -R "$src" "$mut"
    subst "$mut/docs/USER_GUIDE.md" '**2 个模块可被' '**3 个模块可被'
    expect "$mut" 1 'docs/USER_GUIDE.md:3:' "可插拔模块数漂移必须红"

    # 2) 侧边栏展开宽 200 → 220
    mut="$work/bad-sidebar"; cp -R "$src" "$mut"
    subst "$mut/docs/UI-UX-DESIGN.md" '展开 200 px' '展开 220 px'
    expect "$mut" 1 'docs/UI-UX-DESIGN.md:1:' "侧栏宽度漂移必须红"

    # 3) 最小窗口 1000×640 → 1200×720
    mut="$work/bad-minwin"; cp -R "$src" "$mut"
    subst "$mut/CLAUDE.md" '1000 × 640（逻辑单位）**（`main.cpp:3`' '1200 × 720（逻辑单位）**（`main.cpp:3`'
    expect "$mut" 1 'CLAUDE.md:2:' "最小窗尺寸漂移必须红"

    # 4) 裸 Ctrl（去掉 ⌘/）
    mut="$work/bad-ctrl"; cp -R "$src" "$mut"
    subst "$mut/README.md" '（⌘/Ctrl+↑↓）' '（Ctrl+↑↓）'
    expect "$mut" 1 'README.md:1:' "裸 Ctrl 必须红"

    # 5) 写死测试总数且与运行日志不符
    mut="$work/bad-total"; cp -R "$src" "$mut"
    printf '全量共 9999 条用例，全部通过。\n' >> "$mut/docs/USER_GUIDE.md"
    expect "$mut" 1 'docs/USER_GUIDE.md:5:' "写死测试总数必须红"

    # 6) 行号引用漂移（main.cpp:3 → main.cpp:9，符号不在此区间）
    mut="$work/bad-lnref"; cp -R "$src" "$mut"
    subst "$mut/CLAUDE.md" 'main.cpp:3' 'main.cpp:80'
    expect "$mut" 1 'CLAUDE.md:2:' "行号引用漂移必须红"

    # 7) 口径声明被删 → 红
    mut="$work/bad-disclaimer"; cp -R "$src" "$mut"
    subst "$mut/AGENTS.md" '以运行输出 `Total:` 为准' '写死为固定值'
    expect "$mut" 1 'AGENTS.md:-:' "口径声明缺失必须红"

    rm -rf "$work"

    if [ "$SELF_FAIL" != 0 ]; then
        echo "SELF-TEST 未通过：${SELF_FAIL} 个用例失败" >&2
        return 1
    fi
    echo "SELF-TEST 通过：1 绿 + 7 红用例（模块数/侧栏宽/最小窗/裸Ctrl/写死总数/行号漂移/口径缺失）"
    return 0
}

if [ "$SELF_TEST" = 1 ]; then
    self_test_run || exit 1
    exit 0
fi

# ---------- 主流程 ----------
for f in src/app_registry.h src/app_sidebar.h src/main.cpp; do
    [ -f "$ROOT/$f" ] || { echo "环境错：缺 $f（本守卫依赖的真值源）" >&2; ENVERR=1; }
done

check_test_totals
check_module_counts
check_sizes
check_modifiers
check_line_refs

if [ "$ENVERR" != 0 ]; then
    echo "环境错：缺真值源，无法给出结论（不静默绿）" >&2
    exit 2
fi

if [ "$V" != 0 ]; then
    echo "不一致：${V} 处（跳过 ${SKIPPED} 项锚点缺失的检查）" >&2
    exit 1
fi
echo "一致：文档与代码常量/模块数/快捷键口径均对齐（跳过 ${SKIPPED} 项锚点缺失的检查）"
exit 0
