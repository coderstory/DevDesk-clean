#!/bin/sh
# bug#222：本模板正文用 [[ =~ ]] / BASH_REMATCH / ${var//} 等 bash 专有语法，而 shebang 是 #!/bin/sh。
# 在 /bin/sh=dash 的 Linux（Debian/Ubuntu）上第一处展开就 Bad substitution → exit 2 = 门禁协议
# 的「阻断」→ 所有 bash 命令全被拦（连正规入口都拦），且无声（macOS 的 /bin/sh 是 bash 3.2 的
# POSIX 模式，故本机永不复现）。
# 修法=自包含壳升舱：非 bash 壳下直接 exec 系统 bash（不依赖插件路径——模板落盘在项目目录里，
# $0 反推不到插件根）；bash 不可用则 POSIX 兜底继续（此时门禁本就不可用，与缺 bash 同命运）。
if [ -z "${BASH_VERSION:-}" ]; then
  if command -v bash >/dev/null 2>&1; then
    exec bash "$0" "$@"
  fi
fi
# devflow setup 生成的项目门禁（模板：填充占位符后落盘主宿主目录；跳过的 A/B 选项对应分支先裁掉）
# 占位符填法：BUILD_ENTRY 标记 → 构建入口 case 放行模式（单入口如 *bash\ scripts/build.sh*；多入口逐 pattern 通配交替如 *cmd1*|*cmd2*；空格以 \ 转义）；BUILD_FORBIDDEN_PATTERNS / PROTECTED_PATTERNS 标记 → case 通配交替，如 *cmake\ -B*|*cmake\ --build*；MERGE_FORBIDDEN_PATTERNS 同为 case 通配交替，承载环境分支四面（merge/pull 作源 + checkout/switch 目标 + push 任意位置 + cherry-pick/rebase 携带；键名沿用 need#124 兼容旧安装提取，生成规则见 devflow-ops skill 的 references/project-setup.md §2 问项 H 与 references/merge-patterns.md，未配置填哨兵 *__DEVFLOW_NO_MATCH__*）
# devflow 用户值（setup 填写，重跑 converge 从本行自动提取；缺失则按询问项重新确认）: BUILD_ENTRY=*build-test-run.sh* ;; BUILD_FORBIDDEN_PATTERNS=*cmake\ -B*|*cmake\ --build* ;; PROTECTED_PATTERNS=*/build/*|*/build-release/*|*eui-neo-dropdown-popup-z.patch*|*docs/pool/* ;; MERGE_FORBIDDEN_PATTERNS=*__DEVFLOW_NO_MATCH__*
# 用法: pre-tool-use.sh <bash-gate|path-gate>；退出码 2 = 阻断
# 读入必须超时（bug#345 同类：hooks 已改 read -t，门禁本体漏改）：原 `input=$(cat)` 在 stdin 开着不给 EOF
# 时永久阻塞（实测 5s 不返回，工具调用卡死）；且 PATH 缺 cat 时静默得空串=全量放行（fail-open）。
# 修法=内建 read 读到底（-d ''），2s 上限（DEVFLOW_STDIN_TIMEOUT 可覆写）。
# 注意：bash 3.2（macOS 自带）在 -t 超时时会丢弃已读数据（bash 5 才保留），
# 若超时后照旧往下判=判定面为空=静默放行（新 fail-open）。故超时（而非 EOF）一律 fail-closed，
# 见下方 block() 定义后的超时判定。真实 hook 调用是「写完 JSON 即关 stdin」，走 EOF 路径不受影响。
input=''
_read_rc=0
_read_t0=$SECONDS
IFS= read -r -d '' -t "${DEVFLOW_STDIN_TIMEOUT:-2}" input 2>/dev/null || _read_rc=$?
mode="${1:-}"
block() {
  echo "[门禁] $1" >&2
  exit 2
}
# 超时识别：bash4+/5 的 read -t 超时返回 >128；bash 3.2 与 EOF 同为 1，靠「空载荷 + 已耗时 ≥1s」区分
# （EOF 立即返回，耗时 0；有数据时 input 非空，不落此臂）。超时=门禁拿不到载荷，无法判定，fail-closed。
if [ "$_read_rc" -gt 128 ]; then
  block "读入载荷超时（stdin 未关闭）——无法判定，按阻断处理；复跑或调 DEVFLOW_STDIN_TIMEOUT"
fi
if [ "$_read_rc" -ne 0 ] && [ -z "$input" ] && [ $((SECONDS - _read_t0)) -ge 1 ]; then
  block "读入载荷超时（stdin 未关闭且读不到数据）——无法判定，按阻断处理；复跑或调 DEVFLOW_STDIN_TIMEOUT"
fi
# bash-gate 匹配面：剥离 heredoc 正文（<<'EOF' … EOF / <<-EOF … \tEOF），只扫真正会被执行的文本。
# 不做这层剥离时，「写一个内容含禁令模式的脚本/文档」会被门禁自己的规则挡住（bootstrap 悖论，与 debt#57 path-gate 同源）
# 已知边界（防呆不防恶意）：echo/grep 参数里字面提及禁令串仍拦；herestring(<<<) 与同行载荷不剥离
# awk 不可用（PATH 精简/sandbox）时不能静默放行：原实现 scan 取空串 → 全部禁令臂失配 → rc=0
# （实测 `PATH=/nonexistent ... bash-gate <<< '{"command":"claude plugin install evil"}'` 放行）。
# 修法=退化到「不剥离、原样返回」：不剥离 heredoc 只会多拦（正文也被扫），不会漏拦，fail-safe。
strip_heredoc() {
  if ! command -v awk >/dev/null 2>&1; then
    printf '%s' "$1"
    return 0
  fi
  printf '%s' "$1" | awk '
    BEGIN { q = sprintf("%c", 39); dq = sprintf("%c", 34); tb = sprintf("%c", 9) }
    {
      s = $0; gsub(tb, " ", s); gsub(/\\t/, " ", s)
      n = split(s, L, "\\\\n")
      out = ""
      for (i = 1; i <= n; i++) {
        line = L[i]
        if (inheredoc) {
          t = line; gsub(/^ +/, "", t); gsub(/ +$/, "", t); gsub(/^"+|"+$/, "", t)
          if (t == delim) inheredoc = 0
          continue
        }
        if (match(line, /<<-? *[^ ]+/)) {
          tok = substr(line, RSTART, RLENGTH); sub(/^<<-? */, "", tok)
          gsub(q, "", tok); gsub(dq, "", tok)
          if (tok ~ /^[A-Za-z_]/) { delim = tok; inheredoc = 1 }
        }
        out = out (i > 1 ? "\\n" : "") line
      }
      print out
    }'
}
# 写风险只看目标路径（debt#57：全内容匹配会误伤「内容提及保护路径/占位符」的合法编辑，且造成 gate 自更新 bootstrap 悖论）
# Windows 传反斜杠路径，统一转 / 再匹配（否则 */build/* 之类保护模式永不命中）
# need#33 波2 D4：fp 提取内建化（[[ =~ ]] flat 口径——bug239 同款：flat 保空格去换行/制表；
# R-sid 裁决统一首匹配，旧 sed 贪婪=尾匹配退役）；反斜杠归一 ${var//}（0 spawn；strip_heredoc awk 保留）
flat=$input
flat=${flat//$'\r'/}
flat=${flat//$'\n'/}
flat=${flat//$'\t'/}
# 路径键集全收（bug：只认 file_path 且「有 file_path 就不看 path」两处 fail-open，实测
#   {"file_path":"README.md","path":"docs/pool/pool.db"} → rc=0（诱饵挡真目标）；
#   只用 target_file / filename / notebook_path 的写工具 → rc=0）。
# 修法=逐键扫描全部可能键名，命中值按行拼接进 fp，保护路径判定看整串（任一命中即拦）；
# 拼接串只可能让判定更宽（跨值边界误命中），不会漏拦。
fp=''
for _pk in file_path path target_file filename notebook_path; do
  if [[ $flat =~ \"$_pk\"[[:space:]]*:[[:space:]]*\"([^\"]*)\" ]]; then
    fp="$fp${fp:+
}${BASH_REMATCH[1]}"
  fi
done
fp=${fp//\\//}
# bug#254：Windows 反斜杠归一后再做等价折叠（./ 与重复斜杠），否则 `docs/pool/./pool.db`
# 与 `docs\\pool\\pool.db` 都能绕过保护路径字面匹配（实测两者 rc=0）。
while :; do
  case "$fp" in
    *'/./'*) fp=${fp//\/.\//\/} ;;
    *'//'*)  fp=${fp//\/\//\/} ;;
    *) break ;;
  esac
done
case "$mode" in
  bash-gate)
    # 命令串本身即风险面，全内容匹配是 bash-gate 的语义（防呆不防恶意：载荷含字面串即拦）
    # 例外：heredoc 正文是「要写出去的内容」不是「要执行的命令」，匹配前剥离（见 strip_heredoc 注释）
    scan=$(strip_heredoc "$input")
    # bug#254：路径归一化——保护路径原为纯字面匹配，`docs/pool/./pool.db`、`docs/pool//pool.db`
    # 一律绕过（实测 rc=0）。在判定前把常见等价形态折叠掉：反复去 `/./`、合并连续 `/`。
    # 口径仍是防呆（变量拼接/printf 转义不在射程），但消灭「加个 ./ 就过」这种零成本绕过。
    while :; do
      case "$scan" in
        *'/./'*) scan=${scan//\/.\//\/} ;;
        *'//'*)  scan=${scan//\/\//\/} ;;
        *) break ;;
      esac
    done
    # 空白/引号变形归一（审计实测绕过：`git  merge sit`（双空格）、`claude  plugin  install evil`、
    # `claude "plugin" install evil` 全 rc=0）。归一视图只**追加**匹配臂，不改 scan 本身——
    # 既有臂的 JSON 双锚模式（如 `sit\"*`）依赖原样引号，直接改 scan 会误退既有拦截面。
    # 去引号只会让「同一段文本换个写法」落回字面臂，不会凭空造出新模式命中。
    nscan=$scan
    nscan=${nscan//$'\t'/ }
    # JSON 合法的转义引号（载荷里的 `claude \"plugin\" install evil`，字段值内真实字节是 \"）
    # 必须先折成空格：不处理时 `\"` 挡住字面臂，实测 rc=0 绕过。
    while :; do
      case "$nscan" in
        *'\"'*) nscan=${nscan//\\\"/ } ;;
        *) break ;;
      esac
    done
    _nsp=''
    while [ "$_nsp" != "$nscan" ]; do _nsp=$nscan; nscan=${nscan//  / }; done
    # 引号换成空格而非直接删：直接删会把 `a"b` 粘成 `ab` 造出新词，换空格只保留原词边界。
    nscan=${nscan//\"/ }
    nscan=${nscan//\'/ }
    _nsp=''
    while [ "$_nsp" != "$nscan" ]; do _nsp=$nscan; nscan=${nscan//  / }; done
    # git 全局选项会把 `git merge sit` 拆成非邻接文本，字面邻接模式随即失配
    # （实测 `git -c core.pager=cat merge sit` rc=0）。逐词重建时把紧跟 git 的带参全局选项
    # 连同其参数一起丢弃（-c/-C 吃一个参数；--no-pager/--no-optional-locks 无参）。
    # 只认「前一词是 git」——不能全局删 -c，否则 `sh -c "cmd"` 的载荷词会被吞掉。
    # 逐词切分用 ${v%% *} 抽取，不碰位置参数、不开 glob（载荷可能含 *）。
    _gn=''
    _gskip=0
    _nrest=$nscan
    nscan=''
    while [ -n "$_nrest" ]; do
      case "$_nrest" in ' '*) _nrest=${_nrest# }; continue ;; esac
      _gw=${_nrest%% *}
      case "$_nrest" in *' '*) _nrest=${_nrest#* } ;; *) _nrest='' ;; esac
      if [ "$_gskip" = 1 ]; then _gskip=0; continue; fi
      case "$_gw" in
        -c|-C|--no-pager|--no-optional-locks)
          if [ "$_gn" = git ]; then
            case "$_gw" in -c|-C) _gskip=1 ;; esac
            continue
          fi ;;
      esac
      nscan="$nscan $_gw"
      _gn=$_gw
    done
    # 归一视图并入匹配面（换行分隔，避免跨视图边界拼出假邻接）
    mscan="$scan
$nscan "
    # bug#253：构建入口放行臂必须只看 command 字段，且要求「命令起始即构建入口」。
    # 原实现拿整个 payload 判无锚点子串——在 description/注释里写一句 tests/gate-test.sh 就 exit 0，
    # 其后所有禁令臂（装机/合并/删库）全跳过。实测绕过：
    #   {"command":"claude plugin install evil; echo tests/gate-test.sh"} → rc=0
    # 修法：①只从 command 字段取值（description 等不参与）；②要求首词即构建入口，且命令内无
    # `;`/`&&`/`||`/`|` 串联（有串联则继续过后续禁令臂，不提前放行）。
    cmd=''
    if [[ $flat =~ \"command\"[[:space:]]*:[[:space:]]*\"([^\"]*)\" ]]; then cmd=${BASH_REMATCH[1]}; fi
    cmd=${cmd//\\\"/\"}
    _cmd_lead=${cmd#"${cmd%%[![:space:]]*}"}   # 去前导空白
    case "$_cmd_lead" in
      bash\ *|sh\ *|env\ *) _cmd_lead=${_cmd_lead#* } ;;   # 剥一层解释器/env 前缀
    esac
    # 要求「命令首词就是构建入口路径」——不能是子串（`... # devflow/tools/release.sh` 这类注释
    # 也算命中）。首词取到第一个空白为止，再与 BUILD_ENTRY 放行模式对锚。
    _cmd_word=${_cmd_lead%%[[:space:]]*}
    case "$_cmd_word" in
      *build-test-run.sh*)
        case "$cmd" in
          *';'*|*'&&'*|*'||'*|*'|'*) : ;;   # 有串联：不放行，继续判禁令
          *) exit 0 ;;
        esac ;;
    esac
    case "$mscan" in
      *cmake\ -B*|*cmake\ --build*)
        block "禁止绕过构建入口。一律使用: *build-test-run.sh*（见 AGENTS.md）" ;;
    esac
    # 环境分支四面（need#124 合并源面升格，need#233：环境分支只收服务端 MR，合法进环境分支仅此一路）
    # 禁入=checkout/switch 目标、禁直写=push 命令串任意位置（含 force 变体）、禁流出·合并=merge/pull 作源（文案沿用 need#124）、
    # 禁流出·替代=cherry-pick/rebase 携带。同一 case 块四臂：纯字面匹配，非阻断路径零新增 spawn；仅阻断时复用既有 sed 提取 command
    # 已知边界（防呆不防恶意）：参数前置形态（git merge --no-ff sit / git pull --rebase origin sit）与非 origin 远端名不在字面邻接覆盖内；真人终端与服务端管控不在本面
    case "$mscan" in
      *__DEVFLOW_NO_MATCH__*)
        mc=$(printf '%s' "$input" | sed -n 's/.*"command"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' | head -1)
        case "$mscan" in
          *git\ merge*|*git\ pull*)
            block "禁止把禁合并源分支（merge/pull 均拦）带入当前分支: ${mc:-载荷无 command 字段}；确需合并请经真人终端操作（见 AGENTS.md）" ;;
          *git\ checkout*|*git\ switch*)
            block "环境分支禁直接改动（checkout/switch）: ${mc:-载荷无 command 字段}；须真人终端操作（见 AGENTS.md）" ;;
          *git\ push*)
            block "环境分支只收服务端 MR 合并，禁直接 push: ${mc:-载荷无 command 字段}；合法进环境分支只走 MR（见 AGENTS.md）" ;;
          *)
            block "禁止从环境分支流出变更（cherry-pick/rebase）: ${mc:-载荷无 command 字段}；确需带入请经真人终端（见 AGENTS.md）" ;;
        esac ;;
    esac
    # 池台账 DB 禁直连（PROTECTED_PATTERNS bash 侧同口径：字面量直连即拦，与已部署项目门禁形态收敛）+ 插件自用豁免（need#74）：
    # 命令串含插件工具/测试路径引用时放行保护路径字面量（POOL_DB 传参/手动调试合法）；臂序=禁止绕过→禁合并→豁免→保护路径
    # bug#213：豁免收窄到「赋值形态」——工具/测试路径命中后仍须过内层判定：保护路径字面量只允许出现在 POOL_DB= 赋值语境里，
    # 出现在其之前的片段（echo 参数 / 注释 / && 前段等）即落拦截臂（旧纯 case 通配「含子串即放行」被 3 例绕过）。
    # 实现取首个 POOL_DB= 之前的前缀（prescan）判保护串：占位符不参与模式拼接，多 pattern 渲染不被 | 交替破坏。
    # 保守近似边界：只看首个 POOL_DB= 的前缀，同一命令串后续若再追加一个直连（`POOL_DB=x python 工具; sqlite3 保护路径`）不覆盖；
    # 口径仍是防呆不防恶意，沙箱不在本面
    # bug#254 同源：保护路径也走归一视图（`docs/pool/"pool.db"` 这类引号变形同口径拦截）
    case "$mscan" in
      *devflow/tools/*|*devflow/tests/*|*tests/*)
        case "$mscan" in
          *POOL_DB=*)
            prescan=${mscan%%POOL_DB=*}
            case "$prescan" in
              */build/*|*/build-release/*|*eui-neo-dropdown-popup-z.patch*|*docs/pool/*)
                block "保护路径（bash 侧禁直连）：*/build/*|*/build-release/*|*eui-neo-dropdown-popup-z.patch*|*docs/pool/*，只读/归档面禁直连操作（见 AGENTS.md）；仅 POOL_DB= 赋值传参形态放行" ;;
            esac ;;
          */build/*|*/build-release/*|*eui-neo-dropdown-popup-z.patch*|*docs/pool/*)
            block "保护路径（bash 侧禁直连）：*/build/*|*/build-release/*|*eui-neo-dropdown-popup-z.patch*|*docs/pool/*，只读/归档面禁直连操作（见 AGENTS.md）；仅 POOL_DB= 赋值传参形态放行" ;;
        esac ;;
      */build/*|*/build-release/*|*eui-neo-dropdown-popup-z.patch*|*docs/pool/*)
        block "保护路径（bash 侧禁直连）：*/build/*|*/build-release/*|*eui-neo-dropdown-popup-z.patch*|*docs/pool/*，只读/归档面禁直连操作（见 AGENTS.md）" ;;
    esac
    ;;
  path-gate)
    # 未填充模板防呆收窄：仅当落盘目标是门禁/wrapper 脚本自身时，内容含占位符才危险（运行时 case 全失配=静默 fail-open）
    case "$fp" in
      *pre-tool-use.sh|*evidence-capture.sh)
        case "$input" in
          *'{{'*) block "模板未填充（占位符残留）——按 setup 步骤裁剪填充后再落盘" ;;
        esac ;;
    esac
    case "$fp" in
      */build/*|*/build-release/*|*eui-neo-dropdown-popup-z.patch*|*docs/pool/*)
        block "保护路径（只读 / 归档），修改前先征得用户同意（见 AGENTS.md）" ;;
    esac
    # 绑定硬门禁（2026-12-02 用户令「没 needid 不能执行开发」）：源码文件须先 task_bind 绑定池条目
    # （kind=need/bug；analysis 可改不可提交故放行改；无绑定=未开工即拦）。文档/配置/临时面不拦（提交门兜底）。
    # bug#564：清单补 C/C++/ObjC/Swift——DevDesk 主语言；原模板只列 Java/前端扩展名，对本仓源码从未生效。
    case "$fp" in
      *.cpp|*.c|*.h|*.hpp|*.cc|*.mm|*.swift|*.java|*.py|*.vue|*.ts|*.js|*.sql|*.rs|*.go)
        case "$fp" in
          *node_modules/*|*/tmp/*|*.devflow/*|*.claude/*) ;;
          *)
            bind=$(grep -o '"kind"[[:space:]]*:[[:space:]]*"[a-z]*"' "${CLAUDE_PROJECT_DIR:-$(git rev-parse --show-toplevel 2>/dev/null || pwd)}/.devflow/context.json" 2>/dev/null | head -1)
            case "$bind" in
              *'"need"'*|*'"bug"'*|*'"analysis"'*) ;;
              *)
                block "源码改动须先绑定池条目（硬门禁）：python devflow/tools/task_bind.py --kind need|bug --id <N>（或 --new）；分析类 --kind analysis 可改不可提交" ;;
            esac ;;
        esac ;;
    esac
    ;;
esac
exit 0
