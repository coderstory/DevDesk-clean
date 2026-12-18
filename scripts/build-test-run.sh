#!/usr/bin/env bash
# DevDesk 一体化脚本：杀旧进程 → 增量构建 → 测试 → 启动 app
# 输出固定结构（阶段标题 + ✅/❌ 结果行）：构建正常只打尾部、失败才打错误摘要；测试只打
# [FAIL] 行 + Total/Passed/Failed 统计。
# 用法：./scripts/build-test-run.sh [--clean] [--release] [--dev] [--no-test] [--no-run] [--install] [--filter 关键词] [--verify-app-str 字符串] [--probes-on] [--target 目标名] [--parallel-tests]
#   测试并行（2026-11-27 老板令，默认开、无需开关）：doctest 按 --shard 分片并发
#   （N=min(6,核数)，DEVDESK_TEST_SHARDS 覆写）；UI probe 分族并行（need#605 F4：
#   桌面抢占族 wallpaper_*/notepad/todo_drag/jelly 挂 ctest RESOURCE_LOCKS 互斥串行，
#   其余并发 = min(6,核数)，DEVDESK_TEST_JOBS 覆写）。--no-parallel-tests 退回 doctest 串行。
#   历史说明：--parallel-tests  doctest 段并行分片（need505）：N 片进程并发（N=DEVDESK_TEST_SHARDS，
#                     默认 6），--shard=i/N 哈希分桶，每片独立进程=独立数据根；输出仍汇总
#                     一行 Total，失败打「片 N：用例名」。默认关——CI 与现有调用方零变化；
#                     片内顺序+fail-fast 语义不变，probe 段/守卫链不受影响
#   --dev        开发内循环形态（成本纪律 2026-11-01）：增量构建 + ①无 --filter 时连 doctest
#                一起跳（纯构建验证）；②有 --filter 只跑命中的定向用例；③守卫链/probe/全量
#                全部不跑、不启动 app。**收口 / QA / 发版必须不带 --dev 完整跑一次**，一道不少。
#   --clean       全量重建（rm -rf <构建目录> 重新 configure；默认增量）
#   --release     Release 构建（默认 Debug）。构建目录随之切到 build-release/，
#                 与 Debug 的 build/ 互不覆盖
#   --no-test     跳过测试（测试挂时不阻断启动 app）
#   --no-run      只杀+构建+测试，不启动 app（app 在跑时链接可能因文件锁失败，会提示）
#   --install     仅 macOS：构建/测试之后把本次产物重组进 .app 并**覆盖安装**到
#                 /Applications/DevDesk.app，装完硬断言 sha256 与构建产物一致（见下方
#                 「安装（--install）」段）。非 macOS 上给这个开关 = 硬失败，不静默忽略。
#   --filter X    只跑命中的测试用例（透传给 devdesk_tests）。词形两种：
#                 ① 裸词 = 用例名子串（旧语义不变）；② file:子串 = 按注册点源文件
#                 匹配（如 file:test_md_ 圈定 test_md_*.cpp 全部用例，用例名不含
#                 域关键词的也不漏）。多词逗号分隔 = OR（--filter file:test_md_,md_git）。
#                 0 命中仍按失败处理（退出码 2）。注意中文关键词经 Git Bash 传参
#                 可能有编码问题，建议用 ASCII 词
#   --probes-on  强制开闸 probe 目标（单次覆盖环境变量 DEVDESK_BUILD_PROBES=0）：
#                 CI 全局 PROBES=0 的运行里要单编某个 probe 时用（配 --target，
#                 如字体度量汇交步）。开关变化复用下方「probe 开关漂移 → 补一次
#                 configure」机制，后续不带它的运行自动重配回去，无需清缓存
#   DEVDESK_LLD=0  回退 BFD 链接器（默认 Windows 优先 lld；need#552）
#   --target X   只编单个目标（透传 cmake --build --target X）。单编形态只保证
#                 该目标在位，必须搭配 --no-test（测试段产物不完整，硬失败拒绝跑）
#   --verify-app-str S   仅 --install 后生效（macOS）：装完对已装二进制
#                 `LC_ALL=C grep -a -c S`，0 命中 = 装的包不含该特征（= 旧包 / 构建未含
#                 本次修复）→ exit 1。sha 断言只证明「装的是本次产物」；本参数补上
#                 「本次产物里确实包含某次修复」那一半。不带 --install 时出声提示、不生效。
# 环境变量：DEVDESK_JOBS 并发编译单元数（默认 6，need324 老板令 2026-11-18 由 3 上调）；
#           DEVDESK_BUILD_TYPE 构建类型（默认 Debug；--release 等价于 Release）；
#           DEVDESK_BUILD_DIR 构建目录（默认按构建类型选：Debug=build/、
#           Release=build-release/；显式指定时一律以它为准——差分验证 / 一次性探针走
#           独立目录时用它）；
#           DEVDESK_INSTALL_DIR 安装目标（仅 --install 用；默认 /Applications/DevDesk.app，
#           必须是绝对路径）；
#           DEVDESK_BUILD_PROBES=0 → 不编 probe 目标、probe 门禁段显式跳过
#           （--probes-on 可单次覆盖，见下）；=headless → 只编/只注册 CI 可跑子集
#           （mcp_e2e_probe / word_wrap_poc_probe / ui_driver_usage_error，debt422），
#           其余任何值一律全量；
#           DEVDESK_BUILD_VERBOSE=1 → 构建输出实时流式（默认关，见下）；
#           ccache 配置已落 ccache.conf（无需环境变量），临时覆盖才 source scripts/ccache-env.sh
# 默认：杀旧进程（释放 exe 锁）→ 增量构建 → 全量测试（挂则不启动）→ 启动 app
# 平台：Windows（Git Bash/MSYS2）与 macOS / Linux 通用。平台差异只在这四处：PATH 前置、
#       EXE_SUFFIX、configure 的 OPENSSL_ROOT_DIR、发布形态守卫。
#
# 构建目录策略：**一类构建一个目录**，Debug/Release 不共用 —— 共用时后一次 configure 会
# 静默覆盖前一次的 CMakeCache/build.ninja，产物类型与预期不符。目录里已有 build.ninja
# 时跳过 configure 走增量（worktree 首建、换平台、上次 configure 中途失败这三种情况才
# 需要 configure）；但缓存里的 CMAKE_BUILD_TYPE 与本次请求不一致则**硬失败**（防 Debug/
# Release 在同一目录互相污染）。
#
# 安装（--install，仅 macOS）—— 为什么必须带防陈旧断言：
#   bundle 的组装只发生在 platform/macos/build-app.sh 里，而它只被 scripts/package-macos.sh
#   调用 —— 常规构建路径根本不碰 bundle。2026-10-31 起（债-19）常规构建对**已存在**的 bundle
#   自动重组（构建成功段 bundle 维护段），本段断言继续保护安装路径。于是
#   「编译 → cp -R build/DevDesk.app /Applications/」
#   拷过去的是一个**装着旧二进制的壳**：同一个字符串 'claude.detail.contentbox' 在裸 exe 里
#   grep -c -a -F 得到 1，在 bundle 内与 /Applications 里得到 0。而 CLAUDE.md 阶段 5 的标准
#   「编译 = 编译 + 复制到 /Applications」在脚本层做不到（没有一条命令能把「构建 → 重组
#   bundle → 补 assets → 覆盖安装」串起来）——「改完、测试也绿了，用户却在旧代码上验证
#   新功能」的坑就是这么来的。
#   → --install 把四步串成一条**可判定**的路径，装完后**硬断言**已安装二进制与本次构建产物
#     sha256 一致；不一致就打印两边 mtime/sha 并 exit 1，绝不静默通过。
#   为什么比对 sha256 而不是 mtime：cp -R / ditto / touch -t 都能造出任意 mtime，时间戳
#     相同不代表内容相同、不同也不代表内容不同；只有字节比对能回答「装上去的是不是这次
#     编出来的」。
#
# EUI-NEO 定位：仓内 vendor 目录（仓库根 ./EUI-NEO，随 DevDesk 单仓提交），脚本按
#   EUI_NEO_DIR 环境变量 > 仓库根 ./EUI-NEO
# 自动定位 EUI-NEO 并传给 configure（-DEUI_NEO_DIR），无需手敲；
# <构建目录> 未初始化（首次/换平台）时脚本自动 configure，无需 --clean。
set -e
# pipefail：管道退出码取最左非零 —— 防「构建/测试失败却被输出管道（tee/grep/head）吞掉
#   退出码」的假绿。代价：grep 无命中（全绿时查 FAIL 行是常态）也返回非零，凡「无命中属
#   正常」的解析/显示 grep 必须就地 || true 兜住，否则 set -e 会在打印 ❌ 摘要前杀掉脚本。
set -o pipefail

cd "$(dirname "$0")/.."

# 平台判定统一走 DEVDESK_OS 变量，全脚本不再散落 uname / 平台判断。
DEVDESK_OS="linux"
case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*) DEVDESK_OS="windows" ;;
  Darwin)               DEVDESK_OS="darwin" ;;
  *)                    DEVDESK_OS="linux" ;;
esac
# 可执行文件名后缀：Windows 带 .exe，macOS/Linux 无扩展名。全脚本统一走 ${EXE_SUFFIX}，勿再写死。
EXE_SUFFIX=""
if [ "$DEVDESK_OS" = "windows" ]; then EXE_SUFFIX=".exe"; fi

# 工具链 PATH：Windows 三件套在系统 PATH 之外（CLAUDE.md 的固定安装位置）；macOS 的
# cmake/ninja 由 Homebrew 装在 /opt/homebrew/bin（目录存在且不在 PATH 里才前置，已在 PATH
# 就不重复追加 —— 幂等）；Linux 不动 PATH（发行版装的工具本就在 PATH 里）。
case "$DEVDESK_OS" in
  windows)
    # 工具链根不写死机器路径：按 MSYS2 实际安装位置探测（本机 D:/software/msys64，
    # CI 常见 C:/msys64）。cmake/ninja/g++/ccache 都在 <root>/bin 下。
    # bug173（2026-11-03）：Git Bash 自带 MINGW_PREFIX=/mingw64 指向 Git 内置 mingw
    # （bin 里没有 g++ 工具链）——「已存在」不代表「可用」：先验 bin 里真有 g++，
    # 验不过一律当未设置走探测，否则前置错误 bin → 下游 cmake/ninja not found 假败。
    if [ -n "${MINGW_PREFIX:-}" ] && [ ! -x "$(cygpath -u "$MINGW_PREFIX")/bin/g++" ]; then
      echo "⚠ MINGW_PREFIX=${MINGW_PREFIX} 下无 g++（Git Bash 内置 mingw？）——不信任，回退 MSYS2 探测"
      unset MINGW_PREFIX
    fi
    if [ -z "${MINGW_PREFIX:-}" ]; then
      if command -v g++ >/dev/null 2>&1; then
        MINGW_PREFIX="$(cygpath -m "$(dirname "$(dirname "$(command -v g++)")")")"
      else
        for _cand in /d/software/msys64/mingw64 /c/msys64/mingw64; do
          if [ -d "$_cand" ]; then MINGW_PREFIX="$(cygpath -m "$_cand")"; break; fi
        done
        unset _cand
      fi
    fi
    if [ -n "${MINGW_PREFIX:-}" ] && [ -d "$MINGW_PREFIX/bin" ]; then
      export MINGW_PREFIX
      # MINGW_PREFIX 保持 Windows 形态（CMake 的 -D 需要）；PATH 必须用 POSIX 形态，
      # Git Bash 不会在 `D:/...` 形式的 PATH 条目里查找可执行文件。
      export PATH="$(cygpath -u "$MINGW_PREFIX")/bin:$PATH"
    fi
    # cmake 可能不在 MSYS2 里（本机独立装在 D:/SoftWare/cmake/cmake-*/bin）——
    # 已在 PATH 就不追加，幂等，与上方同款约定；ninja 由 CMakeCache 的绝对路径
    # （CMAKE_MAKE_PROGRAM）引用，已配置目录不依赖 PATH。
    if ! command -v cmake >/dev/null 2>&1; then
      for _cand in /d/software/cmake/cmake-*-windows-x86_64/bin /c/cmake/cmake-*-windows-x86_64/bin; do
        if [ -d "$_cand" ]; then export PATH="$_cand:$PATH"; break; fi
      done
      unset _cand
    fi
    ;;
  darwin)
    case ":$PATH:" in
      *:/opt/homebrew/bin:*) ;;   # 已在 PATH → 不动
      *) if [ -d /opt/homebrew/bin ]; then export PATH="/opt/homebrew/bin:$PATH"; fi ;;
    esac
    ;;
esac

# 并行度封顶：多个 worktree 同时构建时各自默认 -j(=核数) 会互相拖死（CPU/内存全占，
# 单条 build 反而更慢）。默认 6 并发编译单元（need324 老板令 2026-11-18 由 3 上调，
# 10 核机+波次验证模型下编译吞吐优先），可用 DEVDESK_JOBS 覆盖。
export CMAKE_BUILD_PARALLEL_LEVEL="${DEVDESK_JOBS:-6}"

# UI probe 可执行构建开关。CI 无 GUI 会话：probe 测试全走 SKIP_RETURN_CODE 77 跳过，
# 但 probe 可执行仍在编译链接（CI 日志里成片的 Building ... probe 行）—— 纯浪费。
# DEVDESK_BUILD_PROBES=0 → configure 传 -DDEVDESK_BUILD_PROBES=OFF，probe 目标与 ctest
# 注册整体不生成；单测全量与静态守卫照跑（真门禁不动）。
# 只认 "0" 为 OFF、只认 "headless" 为子集档，其余任何值（含空 / 乱值）一律全量
# —— 门禁宁多跑不静默少跑。
# headless（debt422）：CI 只编 3 条真无窗可跑的探针（mcp_e2e_probe /
# word_wrap_poc_probe / ui_driver_usage_error），其余 43 条 UI 探针 + 3 变体 +
# 13 场景不编不注册 —— 让 CI 真的跑起 probe 层，而不是「全 OFF 一条不验」。
BUILD_PROBE_SUBSET=""
BUILD_PROBES="${DEVDESK_BUILD_PROBES:-1}"
case "$BUILD_PROBES" in
  0) BUILD_PROBES_CMAKE="OFF" ;;
  headless) BUILD_PROBES="1"; BUILD_PROBES_CMAKE="ON"; BUILD_PROBE_SUBSET="headless" ;;
  *) BUILD_PROBES="1"; BUILD_PROBES_CMAKE="ON" ;;
esac

# 真机验收驱动（tests/live/*）构建开关：默认 OFF（live 不进常规构建/门禁），
# --live 显式打开（唯一消费方 scripts/run-ghsync-live.sh 的前置）。开关变化要
# 补 configure——与 probe 开关同一套缓存比对逻辑。
BUILD_LIVE="${DEVDESK_BUILD_LIVE_TOOLS:-OFF}"
case "$BUILD_LIVE" in
  ON|on|1|true) BUILD_LIVE_CMAKE="ON" ;;
  *) BUILD_LIVE_CMAKE="OFF" ;;
esac

# 编译缓存 ccache（可选，缺则自动降级）。三件套（CCACHE_DIR / CCACHE_BASEDIR /
# CCACHE_NOHASHDIR）已落进 ccache 持久配置，无需环境变量。
# 持久配置**两平台位置不同**，写错地方等于没写：
#   Windows: %LOCALAPPDATA%/ccache/ccache.conf（默认缓存目录下的配置）+
#            D:/software/ccache-devdesk/ccache.conf（CCACHE_DIR 被显式指定时读这一份）
#   macOS:   ~/Library/Preferences/ccache/ccache.conf —— **不是** XDG 的
#            ~/.config/ccache/ccache.conf（写那儿 ccache 完全无视，--show-config 仍显默认值）
# 必须设 base_dir/hash_dir：每棵 worktree 的绝对路径都不同，不把路径改写成「相对当前目录」
# 再哈希，同一份源码在 A/B 两棵树算出的哈希就不同 → 缓存永远 miss（白装）。
# 临时改缓存盘 / 基准目录：source scripts/ccache-env.sh（环境变量优先级最高）。
# 未装 ccache → 不传 launcher，行为不变，不硬失败。
CCACHE_ARGS=()
if command -v ccache >/dev/null 2>&1; then
  CCACHE_ARGS=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi

# 链接器：Windows 侧优先 lld（需 CMake ≥3.29 的 CMAKE_LINKER_TYPE；缺 lld 或版本
# 不足则显式 BFD——不显式指定会残留上次的 LLD 缓存值，每次增量都误判「链接器变化」
# 再 configure 一遍）。macOS 保持 Apple ld64，不在这里改。
LINKER_ARGS=()
DESIRED_LINKER_TYPE=""
if [ "$DEVDESK_OS" = "windows" ]; then
  # 回退开关（need#552）：DEVDESK_LLD=0 → 显式 BFD（lld 异常/排查链接问题时用）
  if [ "${DEVDESK_LLD:-1}" = "0" ]; then
    LINKER_ARGS=(-DCMAKE_LINKER_TYPE=BFD)
    DESIRED_LINKER_TYPE="BFD"
  else
  # 取版本：管道失败（cmake 不在 PATH）时置空，走 BFD 分支，不因 set -e/pipefail 静默退出。
  CMAKE_VER="$(cmake --version 2>/dev/null | sed -n '1s/^cmake version \([0-9][0-9.]*\).*$/\1/p' || true)"
  LINKER_TYPE_OK=0
  if [ -n "$CMAKE_VER" ] && [ "$(printf '3.29\n%s\n' "$CMAKE_VER" | sort -V | head -n1)" = "3.29" ]; then
    LINKER_TYPE_OK=1
  fi
  if [ "$LINKER_TYPE_OK" = "1" ] && command -v ld.lld >/dev/null 2>&1; then
    LINKER_ARGS=(-DCMAKE_LINKER_TYPE=LLD)
    DESIRED_LINKER_TYPE="LLD"
  else
    LINKER_ARGS=(-DCMAKE_LINKER_TYPE=BFD)
    DESIRED_LINKER_TYPE="BFD"
  fi
  fi
fi

# 构建类型：默认 Debug；--release 或 DEVDESK_BUILD_TYPE 切别的类型。只认 Debug / Release
# 两种，写错在 configure 前就报错（免得 CMake 静默按空类型构建）。
BUILD_TYPE="${DEVDESK_BUILD_TYPE:-Debug}"
CLEAN=0; RUN_TEST=1; RUN_APP=1; INSTALL=0; FILTER=""; VERIFY_APP_STR=""; DEV_MODE=0; BUILD_TARGET=""; PARALLEL_TESTS=1
# 取值 flag 用「内层 shift 吃值 + 循环尾 shift 吃 flag 名」——不能在 for arg in "$@" 里
# shift：for 的迭代列表在循环入口展开一次，shift 只动位置参数不动列表，每轮只前进一个，
# 带值 flag 会错位一格吃进前一个 flag（曾把 --verify-app-str 的值解析成 --install）。
while [ $# -gt 0 ]; do
  case "$1" in
    --clean)    CLEAN=1 ;;
    --release)  BUILD_TYPE="Release" ;;
    --dev)      DEV_MODE=1 ;;
    --parallel-tests) PARALLEL_TESTS=1 ;;  # 已默认开；保留兼容
    --no-parallel-tests) PARALLEL_TESTS=0 ;;
    --no-test)  RUN_TEST=0 ;;
    --no-run)   RUN_APP=0 ;;
    --install)  INSTALL=1 ;;
    # --probes-on：在 env 判定（上方 BUILD_PROBES 段）之后覆盖——CI 全局 PROBES=0
    # 的运行里只为汇交类单编步骤开闸，平时构建不受影响。子集档必须同时清空：
    # 子集档下 font_metrics_probe 之类的目标压根没注册，--target 会报未知目标。
    --probes-on) BUILD_PROBES="1"; BUILD_PROBES_CMAKE="ON"; BUILD_PROBE_SUBSET="" ;;
    --target)   shift; BUILD_TARGET="${1:-}" ;;
    --live)     BUILD_LIVE_CMAKE="ON" ;;
    --filter)   shift; FILTER="${1:-}" ;;
    --verify-app-str) shift; VERIFY_APP_STR="${1:-}" ;;
    *)          FILTER="$1" ;;   # 裸词当 filter
  esac
  shift
done
# --dev 开发内循环（成本纪律 2026-11-01）：守卫链跳过（复用 DEVDESK_FAST_TEST 快路径）+
# 不启动 app；测试按 --filter 决定——无 filter 连 doctest 一起跳（纯构建验证），有 filter
# 只跑定向用例（probe 段本就因 FILTER 非空自动跳过）。三个「不跑」都必须出声，不静默。
if [ "$DEV_MODE" = "1" ]; then
  export DEVDESK_FAST_TEST=1
  RUN_APP=0
  if [ -z "$FILTER" ]; then
    RUN_TEST=0
    echo "⚠ 开发内循环（--dev）：仅增量构建——doctest/probe/守卫链/启动 全部不跑；收口 / QA / 发版前必须不带 --dev 完整跑一次"
  else
    echo "⚠ 开发内循环（--dev）：增量构建 + 定向用例（filter: $FILTER）——probe/守卫链/启动 不跑；收口 / QA / 发版前必须不带 --dev 完整跑一次"
  fi
fi
# --verify-app-str 只在 --install 之后有东西可验。给了它却没给 --install = 出声提示
# （不硬失败：本次构建/测试还有它自己的目的），但绝不静默——静默等于「以为验过」。
if [ -n "$VERIFY_APP_STR" ] && [ "$INSTALL" != "1" ]; then
  echo "⚠ --verify-app-str 只在 --install 流程里生效：本次未带 --install，特征串验不会跑" >&2
fi
# --target 单编形态的互斥语义：只保证单个目标在位，doctest/probe 段若照跑会拿
# 旧产物 / 缺产物 → 假绿温床，前置硬失败（与 --install 平台守卫同款拦截风格）
if [ -n "$BUILD_TARGET" ] && [ "$RUN_TEST" = "1" ]; then
  echo "❌ --target 单编形态必须搭配 --no-test（只保证单个目标在位，测试段产物不完整）" >&2
  exit 1
fi
case "$BUILD_TYPE" in
  Debug|Release) ;;
  *) echo "❌ 未知构建类型 '$BUILD_TYPE'（只支持 Debug / Release；注意大小写）" >&2; exit 1 ;;
esac
# --install 只在 macOS 有实现（.app bundle 是 macOS 形态）。非 macOS 必须**出声**：静默忽略
# 等于「以为装上了、其实没装」。放在构建之前判，免得白跑一遍构建再报错。
if [ "$INSTALL" = "1" ] && [ "$DEVDESK_OS" != "darwin" ]; then
  echo "❌ --install 只在 macOS 上可用（当前平台：${DEVDESK_OS}；本平台没有 .app bundle 形态）" >&2
  case "$DEVDESK_OS" in
    windows) echo "   Windows 侧打安装包请用：bash scripts/package-windows.sh（Inno Setup）" >&2 ;;
    *)       echo "   Linux 侧本项目无安装器实现，直接跑 <构建目录>/DevDesk 即可" >&2 ;;
  esac
  exit 1
fi

# 构建目录：一类构建一个目录（Debug/Release 不共用），DEVDESK_BUILD_DIR 可整体覆盖。
# 按类型分开的原因：configure 往目录里写 CMakeCache.txt / build.ninja，两类共用一个目录 =
# 后一次 configure 静默覆盖前一次的缓存，产物类型与预期不符。分开后 --clean 也只删本类目录。
# DEVDESK_BUILD_DIR 显式指定时以它为准 —— 差分验证 / 一次性探针要在独立目录里跑，不用
# 绕回手敲 cmake（与 platform/macos/build-app.sh 的同名变量语义一致）。
if [ -n "${DEVDESK_BUILD_DIR:-}" ]; then
  BUILD_DIR="$DEVDESK_BUILD_DIR"
elif [ "$BUILD_TYPE" = "Release" ]; then
  BUILD_DIR="build-release"
else
  BUILD_DIR="build"
fi
# 归一成绝对路径：kill_by_exe_path / APP_BIN 要绝对路径，而 DEVDESK_BUILD_DIR 可能相对；
# 目录已存在时以 cd 后的真实路径为准（消除 `..` / 尾斜杠 / 相对形态的差异）。
case "$BUILD_DIR" in
  /*) BUILD_DIR_ABS="$BUILD_DIR" ;;
  *)  BUILD_DIR_ABS="$PWD/$BUILD_DIR" ;;
esac
if [ -d "$BUILD_DIR" ]; then BUILD_DIR_ABS="$(cd "$BUILD_DIR" && pwd)"; fi

# 门禁判读摘要（池 debt420 ⑩）：失败时把既有已知量结构化落 build/gate-summary.json。
# 字段：exitCode / failedGuard（失败时最后执行到的守卫命令）/ failedDoctest（FAIL 摘要）/
# probeSkipped。只搬运既有变量，不做四分类推断；成功路径不落盘。无 jq 依赖（脚本/CI
# 环境不保证有 jq），文本转义只用 sed/awk。
GATE_FAIL=""
FAIL_LINES=""
GATE_SUMMARY_JSON="$BUILD_DIR_ABS/gate-summary.json"
_gate_json_escape() {
  printf '%s' "$1" | sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e 's/\r//g' \
    | awk 'NR > 1 { printf "\\n" } { printf "%s", $0 }'
}
_gate_write_summary() {
  _rc=$?
  if [ "$_rc" -eq 0 ]; then return 0; fi
  mkdir -p "$BUILD_DIR_ABS" 2>/dev/null || true
  printf '{\n  "exitCode": %s,\n  "failedGuard": "%s",\n  "failedDoctest": "%s",\n  "probeSkipped": %s\n}\n' \
    "$_rc" "$(_gate_json_escape "$GATE_FAIL")" \
    "$(_gate_json_escape "$FAIL_LINES")" "${PROBE_SKIPPED:-0}" \
    > "$GATE_SUMMARY_JSON" 2>/dev/null || true
  echo "📄 门禁判读摘要: $GATE_SUMMARY_JSON" >&2
  return 0
}
trap '_gate_write_summary' EXIT

# keychain 编译硬禁令（need327 老板令 2026-11-18）：src/tests 零引用，命中即
# 整个构建不开始（先于一切 cmake/ninja，秒级 grep）。历史：keychain 全链退役
# （need#317 删五文件+测试+脚手架，#304/#305 三处切 app_secrets），本门防「删了又冒」。
SCRIPT_DIR_N327="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if ! bash "${SCRIPT_DIR_N327}/check-no-keychain.sh"; then
  echo "❌ keychain 禁令守卫未过——构建中止（新凭据一律 core/secrets_store）" >&2
  exit 1
fi

echo "── 构建: $BUILD_TYPE → $BUILD_DIR/ ──"

# 解析 EUI-NEO 路径（仓内 vendor 目录，位于仓库根 ./EUI-NEO；随 DevDesk 单仓提交）
# 优先级：EUI_NEO_DIR 环境变量 > 仓库根 ./EUI-NEO（git rev-parse --show-toplevel 拼接）
EUI_DIR="${EUI_NEO_DIR:-}"
if [ -z "$EUI_DIR" ]; then
  REPO_ROOT="$(git rev-parse --show-toplevel 2>/dev/null || true)"
  if [ -n "$REPO_ROOT" ] && [ -f "$REPO_ROOT/EUI-NEO/CMakeLists.txt" ]; then
    EUI_DIR="$REPO_ROOT/EUI-NEO"
  fi
fi
if [ -z "$EUI_DIR" ]; then
  echo "❌ 找不到 EUI-NEO（试过 \$EUI_NEO_DIR / 仓库根 ./EUI-NEO）" >&2
  echo "   仓内 vendor 目录缺失——检查检出是否完整（EUI-NEO/ 随仓库提交）" >&2
  echo "   或 EUI_NEO_DIR=<EUI-NEO 路径> bash scripts/build-test-run.sh 显式指定" >&2
  exit 1
fi
echo "── EUI-NEO: $EUI_DIR ──"

# 杀旧进程（必须在构建前：运行中的 exe 被 Windows 文件锁住，链接必失败）。
# 按**可执行文件绝对路径**杀，**绝不按进程名杀** —— taskkill -F -IM <名字> / pkill -f
# DevDesk 会杀全机同名进程：多条 worktree 并发构建时互相打断别人的测试/应用，也会杀掉
# 用户自己开着的实例。匹配不到就静默跳过；PowerShell 不可用 / 执行失败也不中断（沿用本
# 脚本「失败不阻断构建」的容错风格）。
# 非 Windows 走 pkill -f 按命令行里的绝对路径匹配（同判据）；那里没有文件锁问题，杀旧进程
# 只为避免留下重复实例。
kill_by_exe_path() {
  local exe_unix="$1" exe_win exe_name
  [ -n "$exe_unix" ] || return 0
  if [ "$DEVDESK_OS" != "windows" ]; then
    # Darwin/Linux：pkill -f 匹配**完整命令行**，只有命令行里带本 build 目录绝对路径的进程
    # 才命中 —— 与 Windows 分支同语义。判据是「命令行里含这个绝对路径」，所以 app / 测试在
    # 本平台上也必须用**绝对路径启动**（见下面 APP_BIN / TEST_BIN），否则自己启的实例匹配不到。
    # pkill 未命中返回 1、无 pkill 返回 127，一律吞掉，不中断脚本。
    pkill -f "$exe_unix" >/dev/null 2>&1 || true
    return 0
  fi
  # PowerShell 的 $_.Path 是 Windows 形态路径，必须先转换再比较
  exe_win="$(cygpath -w "$exe_unix" 2>/dev/null || true)"
  [ -n "$exe_win" ] || exe_win="$exe_unix"
  exe_name="$(basename "$exe_unix")"
  exe_name="${exe_name%.exe}"   # Get-Process -Name 是进程名（无扩展名）
  command -v powershell >/dev/null 2>&1 || return 0
  powershell -NoProfile -NonInteractive -Command \
    "Get-Process -Name '$exe_name' -ErrorAction SilentlyContinue | Where-Object { \$_.Path -eq '$exe_win' } | Stop-Process -Force -ErrorAction SilentlyContinue" \
    >/dev/null 2>&1 || true
  return 0
}

# app / 测试二进制的调用路径。Windows 保持相对路径（行为不变）；macOS/Linux 用本 build
# 目录下的**绝对路径** —— kill_by_exe_path 靠 pkill -f 匹配命令行，只有绝对路径才能把本
# build 目录的产物与别的 worktree 的同名产物区分开（多个 build 目录并存时同理）。
APP_BIN="$BUILD_DIR/DevDesk$EXE_SUFFIX"
TEST_BIN="$BUILD_DIR/tests/devdesk_tests$EXE_SUFFIX"
if [ "$DEVDESK_OS" != "windows" ]; then
  APP_BIN="$BUILD_DIR_ABS/DevDesk$EXE_SUFFIX"
  TEST_BIN="$BUILD_DIR_ABS/tests/devdesk_tests$EXE_SUFFIX"
fi

# DevDesk 是否在跑（--no-run 时给提示）。只警告不阻断，故任何失败都当「没在跑」。
desk_running() {
  case "$DEVDESK_OS" in
    windows) tasklist 2>/dev/null | grep -qi devdesk ;;
    # pgrep -f 按完整命令行匹配，与 tasklist 的「宽匹配、只取存在性」语义对齐
    *)       pgrep -f "$BUILD_DIR_ABS/DevDesk$EXE_SUFFIX" >/dev/null 2>&1 ;;
  esac
}

if [ "$RUN_APP" = "1" ]; then
  echo "── 杀旧进程 ──"
# 传**绝对路径**（两平台都必须）：Windows 侧 PowerShell 比的是进程映像路径 $_.Path，非
# Windows 侧 pkill -f 比的是命令行 —— 两者都只有绝对路径才命中。这也是 APP_BIN 在
# macOS/Linux 上取绝对路径的原因；Windows 侧启动路径保持相对形式不变。
  kill_by_exe_path "$BUILD_DIR_ABS/DevDesk$EXE_SUFFIX"
  kill_by_exe_path "$BUILD_DIR_ABS/tests/devdesk_tests$EXE_SUFFIX"
  # 债-7（池 45）：bundle 内二进制同杀 —— 从 build/DevDesk.app 启动的运行实例持旧 inode，
  # 债-19 重组时换不掉（磁盘恒新鲜但内存里还是旧码）。仅非 Windows（bundle 是 macOS 形态；
  # Windows 分支即使传入也无命中，白调一次 PowerShell 故裁掉）。
  [ "$DEVDESK_OS" != "windows" ] && \
    kill_by_exe_path "$BUILD_DIR_ABS/DevDesk.app/Contents/MacOS/DevDesk"
  echo "✅ 旧进程已清（仅本 build 目录下的产物）"
elif desk_running; then
  echo "⚠ DevDesk 正在运行（--no-run 不杀）：构建链接 DevDesk$EXE_SUFFIX 可能因文件锁失败" >&2
fi

# 构建。configure 的 OpenSSL 参数三平台取得方式不同，写成变量拼进命令行：
#   Windows: MSYS2 的 OpenSSL 不在 CMake 默认搜索路径 → 必须显式给
#   macOS:   系统不带 OpenSSL，用 Homebrew 的 openssl@3
#   Linux:   发行版装在标准路径，find_package 正常找到 → 不带这个 flag
OPENSSL_ARGS=()
case "$DEVDESK_OS" in
  windows)
# 不写死 C:/msys64 —— MSYS2 可以装在别处（CI 的 setup-msys2 装在别处），写死会导致
# 「本机过、CI 挂 Could NOT find OpenSSL」。取 MINGW_PREFIX（MSYS2 shell 一定导出，形如
# C:/msys64/mingw64），没有才退回默认安装位置。
    _mingw_root="${MINGW_PREFIX:-C:/msys64/mingw64}"
    OPENSSL_ARGS=(-DOPENSSL_ROOT_DIR="$_mingw_root")
    ;;
  darwin)  OPENSSL_ARGS=(-DOPENSSL_ROOT_DIR=/opt/homebrew/opt/openssl@3) ;;
esac

# configure 条件：--clean（全量重建）或 <构建目录> 未初始化（worktree 首建 / 换平台 / 上次 configure 中途失败）
if [ "$CLEAN" = "1" ]; then
  echo "── 全量重建（rm -rf ${BUILD_DIR}）──"
  rm -rf "$BUILD_DIR"
elif [ ! -f "$BUILD_DIR/build.ninja" ]; then
  echo "── 首次 configure（$BUILD_DIR 未初始化）──"
fi
# 构建类型一致性守卫（对跳过 configure 的增量路径尤其重要）：目录已 configure 过、但缓存
# 里的 CMAKE_BUILD_TYPE 与本次请求不同 → 硬失败，不静默复用。静默复用会让 `--release` 产出
# Debug 二进制（或反之）—— 产物类型与预期不符且无从察觉，比当场报错危险得多。
if [ -f "$BUILD_DIR/CMakeCache.txt" ] && grep -q "^CMAKE_BUILD_TYPE:" "$BUILD_DIR/CMakeCache.txt"; then
  CACHED_TYPE="$(grep -m1 "^CMAKE_BUILD_TYPE:" "$BUILD_DIR/CMakeCache.txt" | cut -d= -f2- | tr -d '\r')"
  if [ "$CACHED_TYPE" != "$BUILD_TYPE" ]; then
    echo "❌ $BUILD_DIR 已按 $CACHED_TYPE 配置（CMAKE_BUILD_TYPE=${CACHED_TYPE}），本次请求 $BUILD_TYPE" >&2
    echo "   一类构建一个目录：换目录（DEVDESK_BUILD_DIR=<dir>）或 --clean 重建本目录" >&2
    exit 1
  fi
fi
# probe 开关一致性（增量路径防漂移）：configure 只在 --clean / 首建时跑，已有 build.ninja
# 的目录若缓存里的 DEVDESK_BUILD_PROBES 与本次请求不同而不补一次 configure，会出现两种静默
# 错位：OFF 请求落在「probe 目标照编、probe 门禁段却按 OFF 跳过」（静默弱门禁），ON 请求落在
# 「probe 没编、门禁段 ctest -L probe 匹配 0 条」（误红）。检测到漂移就**出声补一次
# configure** —— 与上面的构建类型守卫不同，这里只增删目标、不换编译 flag，重配廉价且无损，
# 不必逼用户 --clean。
NEED_CONF_PROBES=0
if [ -f "$BUILD_DIR/CMakeCache.txt" ] && grep -q "^DEVDESK_BUILD_PROBES:" "$BUILD_DIR/CMakeCache.txt"; then
  CACHED_PROBES="$(grep -m1 "^DEVDESK_BUILD_PROBES:" "$BUILD_DIR/CMakeCache.txt" | cut -d= -f2- | tr -d '\r')"
  if [ "$CACHED_PROBES" != "$BUILD_PROBES_CMAKE" ]; then
    echo "── probe 开关变化（缓存 ${CACHED_PROBES} → 本次 ${BUILD_PROBES_CMAKE}），补一次 configure ──"
    NEED_CONF_PROBES=1
  fi
elif [ "$BUILD_PROBES_CMAKE" = "OFF" ] && [ -f "$BUILD_DIR/build.ninja" ]; then
  # 老目录（缓存里没有该条目）：option 默认 ON，与 OFF 请求不符，同样补一次 configure。
  echo "── probe 开关变化（缓存 无(老目录) → 本次 OFF），补一次 configure ──"
  NEED_CONF_PROBES=1
fi
# probe 子集档同一套漂移检测（debt422）：缓存里的 DEVDESK_PROBE_SUBSET 与本次
# 请求不同 → 补 configure。**不清缓存直接用会两种错位**：子集请求落在全量目录上
# 白编 53 条探针；全量请求落在子集目录上则 font_metrics_probe 等目标不存在，
# --target 直接报未知目标（CI 字体汇交步实测形态）。
if [ -f "$BUILD_DIR/CMakeCache.txt" ]; then
  CACHED_SUBSET="$(grep -m1 "^DEVDESK_PROBE_SUBSET:" "$BUILD_DIR/CMakeCache.txt" | cut -d= -f2- | tr -d '\r' || true)"
  if [ "$CACHED_SUBSET" != "$BUILD_PROBE_SUBSET" ]; then
    echo "── probe 子集开关变化（缓存 ${CACHED_SUBSET:-无} → 本次 ${BUILD_PROBE_SUBSET:-无(全量)}），补一次 configure ──"
    NEED_CONF_PROBES=1
  fi
fi
NEED_CONF_LIVE=0
if [ -f "$BUILD_DIR/CMakeCache.txt" ]; then
  CACHED_LIVE="$(grep -m1 "^DEVDESK_BUILD_LIVE_TOOLS:" "$BUILD_DIR/CMakeCache.txt" | cut -d= -f2- | tr -d '\r' || true)"
  if [ "$CACHED_LIVE" != "$BUILD_LIVE_CMAKE" ]; then
    echo "── live 开关变化（缓存 ${CACHED_LIVE:-无} → 本次 ${BUILD_LIVE_CMAKE}），补一次 configure ──"
    NEED_CONF_LIVE=1
  fi
elif [ -f "$BUILD_DIR/build.ninja" ]; then
  NEED_CONF_LIVE=1
fi
NEED_CONF_LINKER=0
if [ -f "$BUILD_DIR/CMakeCache.txt" ]; then
  CACHED_LINKER="$(grep -m1 "^CMAKE_LINKER_TYPE:" "$BUILD_DIR/CMakeCache.txt" | cut -d= -f2- | tr -d '\r' || true)"
  if [ "$CACHED_LINKER" != "$DESIRED_LINKER_TYPE" ]; then
    echo "── 链接器变化（缓存 ${CACHED_LINKER:-默认} → 本次 ${DESIRED_LINKER_TYPE:-默认}），补一次 configure ──"
    NEED_CONF_LINKER=1
  fi
fi
if [ "$CLEAN" = "1" ] || [ ! -f "$BUILD_DIR/build.ninja" ] || [ "$NEED_CONF_PROBES" = "1" ] || [ "$NEED_CONF_LIVE" = "1" ] || [ "$NEED_CONF_LINKER" = "1" ]; then
  CONF_OUT=$(cmake -B "$BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
    -DEUI_NEO_DIR="$EUI_DIR" \
    -DDEVDESK_BUILD_PROBES="$BUILD_PROBES_CMAKE" \
    -DDEVDESK_PROBE_SUBSET="$BUILD_PROBE_SUBSET" \
    -DDEVDESK_BUILD_LIVE_TOOLS="$BUILD_LIVE_CMAKE" \
    "${CCACHE_ARGS[@]}" \
    "${LINKER_ARGS[@]}" \
    "${OPENSSL_ARGS[@]}" 2>&1) || {
    echo "$CONF_OUT" | tail -30
    echo "❌ configure 失败（上方为错误摘要）"; exit 1; }
  echo "✅ configure 完成"
fi
# 单编形态（--target X）：透传给两处 cmake --build 调用点；默认全量（空数组展开安全，
# 本脚本未开 set -u）
BUILD_TARGET_ARGS=()
[ -n "$BUILD_TARGET" ] && BUILD_TARGET_ARGS=(--target "$BUILD_TARGET")
# -- -k 0（ninja keep-going，2026-12-02 老板令固化）：构建失败不在首个错停下，
# 一轮跑完收全所有编译错误——红绿迭代从 N 轮（fail-fast 每轮只见首批错）变 1 轮。
# 失败时 exit code 仍非零，门禁语义不变；错误摘要 grep 会多收几条（本来就要看）。
echo "── 构建（增量${BUILD_TARGET:+ · 单编 ${BUILD_TARGET}}）──"
# DEVDESK_BUILD_VERBOSE=1 → 构建输出**实时流式**打印（默认关）。默认把 ninja 输出整个吞进
# 变量、只在结束时打尾两行，本地看着清爽，但在 CI 里整个构建阶段一行不刷 —— 十几分钟的编译
# 看起来像卡死。CI 里设这个变量即可看到实时进度。
if [ "${DEVDESK_BUILD_VERBOSE:-0}" = "1" ]; then
  _build_log="$(mktemp -t devdesk-build.XXXXXX)"
  # 全局 pipefail 下管道退出码 = 最左非零 = cmake 的码；`|| _build_rc=$?` 既把真码存进
  #   变量，又豁免 set -e —— 错误摘要与「❌ 构建失败」得以在 exit 前打印（裸跑管道时
  #   set -e 会在摘要打印前把脚本杀掉，诊断全丢）。
  _build_rc=0
  cmake --build "$BUILD_DIR" "${BUILD_TARGET_ARGS[@]}" -- -k 0 2>&1 | tee "$_build_log" || _build_rc=$?
  if [ "$_build_rc" -ne 0 ]; then
    echo "──── 错误摘要 ────"
    # bug173：'command not found' 类失败不含 error/FAILED 字样——并入 'not found'。
    grep -iE "error|FAILED|not found" "$_build_log" | head -30 || true
    echo "❌ 构建失败（上方为错误摘要）"; rm -f "$_build_log"; exit "$_build_rc"
  fi
  rm -f "$_build_log"
  echo "✅ 构建成功"
else
  BUILD_OUT=$(cmake --build "$BUILD_DIR" "${BUILD_TARGET_ARGS[@]}" -- -k 0 2>&1) || {
    # bug173：'command not found' 不含 error/FAILED——并入 'not found'；摘要仍空再兜底
    # tail -20（非 verbose 模式全输出吞进变量，空摘要＝零错误输出假败）。
    _sum="$(echo "$BUILD_OUT" | grep -iE "error|FAILED|not found" | head -30)" || true
    if [ -n "$_sum" ]; then echo "$_sum"; else echo "$BUILD_OUT" | tail -20; fi
    echo "❌ 构建失败（上方为错误摘要）"; exit 1; }
  echo "$BUILD_OUT" | tail -2
  echo "✅ 构建成功"
fi

# embedding 随包资产解包（need:202 交付链）：构建目录 assets 就位（stamp 幂等；
# 缺 7z 只告警不阻断——运行时 HF 下载/数据根兜底仍在）
bash "$(cd "$(dirname "$0")" && pwd)/unpack-memory-assets.sh" "$BUILD_DIR" || true

# 装机提速（debt193）：Windows Debug 构建成功后一次性产出 strip 副本，install-win-debug.sh
# 优先拷它（装机 ~5min → 秒级）。build/DevDesk.exe 原样不动（构建产物语义与缓存不变）；
# 发布形态守卫只扫 DevDesk.exe / *.dll / conpty 白名单，副本与其 .sha256 不入扫描面。
# 新鲜度判据 = 清单两行哈希全验（标准 sha256sum 格式：第一行源 DevDesk.exe、第二行
# 副本 DevDesk.stripped.exe 自身——debt253：副本被截断/改写时哈希必不符，install
# 快路径 sha256sum -c 当场识破回退现场 strip），与 mtime 无关（cp/touch 可造任意 mtime）。
# 任一步失败：清残留副本 + 只告警不阻断构建（install 侧自动回退现场 strip 全链路）。
if [ "$DEVDESK_OS" = "windows" ] && [ "$BUILD_TYPE" = "Debug" ] && [ -f "$BUILD_DIR/DevDesk$EXE_SUFFIX" ]; then
  if ! command -v objcopy >/dev/null 2>&1 || ! command -v strip >/dev/null 2>&1; then
    echo "⚠ 装机提速跳过：strip/objcopy 不可用（install-win-debug.sh 将回退现场 strip）"
  else
    _ds_copy="$BUILD_DIR_ABS/DevDesk.stripped$EXE_SUFFIX"
    _ds_hash="$BUILD_DIR_ABS/DevDesk.stripped.sha256"
    _ds_need=1
    if [ -f "$_ds_copy" ] && [ -f "$_ds_hash" ] \
       && grep -qF "DevDesk.stripped$EXE_SUFFIX" "$_ds_hash" \
       && (cd "$BUILD_DIR_ABS" && sha256sum -c DevDesk.stripped.sha256 >/dev/null 2>&1); then
      _ds_need=0
    fi
    if [ "$_ds_need" = "0" ]; then
      echo "⏭ 装机提速：strip 副本哈希一致已是最新，跳过（install 走秒级快路径）"
    else
      echo "── 装机提速：产出 strip 副本（debt193）──"
      _ds_t0=$SECONDS
      _ds_sym="${DEVDESK_DATA_ROOT:-$(cygpath -u "$USERPROFILE")/DevDesk}/debug-symbols"
      _ds_fail=0
      if ! mkdir -p "$_ds_sym" 2>/dev/null; then _ds_fail=1; fi
      if [ "$_ds_fail" = "0" ]; then
        rm -f "$_ds_sym/DevDesk.exe.debug"
        if objcopy --only-keep-debug "$BUILD_DIR_ABS/DevDesk$EXE_SUFFIX" "$_ds_sym/DevDesk.exe.debug" 2>/dev/null \
           && cp -f "$BUILD_DIR_ABS/DevDesk$EXE_SUFFIX" "$_ds_copy"; then
          _ds_strip=0
          for _ds_i in 1 2 3; do   # AV 对新写大 PE 的瞬时锁，重试兜底（同 install 口径，clue#30）
            if strip --strip-debug "$_ds_copy" 2>/dev/null; then _ds_strip=1; break; fi
            sleep 2
          done
          if [ "$_ds_strip" = "1" ]; then
            _ds_link=0
            for _ds_i in 1 2 3; do
              if objcopy --add-gnu-debuglink="$_ds_sym/DevDesk.exe.debug" "$_ds_copy" 2>/dev/null; then _ds_link=1; break; fi
              sleep 2
            done
            [ "$_ds_link" = "1" ] || echo "  ⚠ debuglink 三次失败（不影响运行；gdb 手动 symbol-file 加载符号）"
            # 两行标准 sha256sum 清单（debt253）：第一行源 exe、第二行副本自身——
            # install 快路径 sha256sum -c 据此同时校验「源哈希一致 + 副本字节级完整」
            if (cd "$BUILD_DIR_ABS" \
                && sha256sum "DevDesk$EXE_SUFFIX" "DevDesk.stripped$EXE_SUFFIX" \
                > "DevDesk.stripped.sha256"); then
              echo "✅ strip 副本就绪（耗时 $((SECONDS - _ds_t0))s，$(du -h "$_ds_copy" 2>/dev/null | cut -f1)）——install-win-debug.sh 将秒级拷贝"
            else
              rm -f "$_ds_copy" "$_ds_hash"
              echo "⚠ 源哈希记录失败——清掉副本，install 将回退现场 strip"
            fi
          else
            rm -f "$_ds_copy" "$_ds_hash"
            echo "⚠ strip 三次失败（AV 瞬时锁未解除？）——清掉副本，install 将回退现场 strip"
          fi
        else
          rm -f "$_ds_copy" "$_ds_hash"
          echo "⚠ objcopy/cp 失败——清掉残留，install 将回退现场 strip"
        fi
      else
        echo "⚠ 符号目录创建失败（$_ds_sym）——跳过 strip 副本，install 将回退现场 strip"
      fi
      unset _ds_copy _ds_hash _ds_need _ds_t0 _ds_sym _ds_fail _ds_strip _ds_link _ds_i
    fi
  fi
fi

# bundle 维护（债-19，A'「存在才维护」）：build/DevDesk.app 存在 = 有人用过它
# （打包 / --install 留下的快照），维护义务随之成立——重组装，使 bundle 与本次构建的
# 裸二进制一致，杜绝「裸二进制新、bundle 壳旧」的双产物假象。bundle 从未打过的纯开发树
# 不进这段，零开销零输出。--install 流程在下方 3c 段自带重组（含防陈旧断言链），这里
# 跳过避免同一次运行重组两遍。bundle 是 macOS 形态，其余平台整段不进。
BUNDLE_APP="$BUILD_DIR_ABS/DevDesk.app"
if [ "$DEVDESK_OS" = "darwin" ]; then
  if [ "$INSTALL" = "1" ]; then
    if [ -d "$BUNDLE_APP" ]; then
      echo "⏭ bundle 维护跳过（--install 流程稍后自行重组，避免同一次运行重组两遍）"
    fi
  elif [ -d "$BUNDLE_APP" ]; then
    echo "── bundle 维护（检测到既有 DevDesk.app，重组装）──"
    BUNDLE_OUT=$(DEVDESK_BUILD_DIR="$BUILD_DIR_ABS" DEVDESK_SKIP_LSREGISTER=1 \
      bash platform/macos/build-app.sh 2>&1) || {
      echo "$BUNDLE_OUT" | tail -30
      BARE_SHA="$(shasum -a 256 "$BUILD_DIR_ABS/DevDesk" 2>/dev/null | awk '{print $1}' || true)"
      BUNDLE_SHA="$(shasum -a 256 "$BUNDLE_APP/Contents/MacOS/DevDesk" 2>/dev/null | awk '{print $1}' || true)"
      echo "❌ bundle 重组失败——${BUNDLE_APP} 可能停在半组装态，验收勿拿它当最新产物" >&2
      echo "   诊断：裸二进制 sha=${BARE_SHA:-<读不到>} / bundle 内二进制 sha=${BUNDLE_SHA:-<不存在>}" >&2
      echo "   → 处置：查磁盘空间与权限；rm -rf $BUNDLE_APP 后重跑构建（bundle 缺席 = 纯开发树安全态，需要时 --install 重建）" >&2
      exit 1
    }
    echo "✅ bundle 已与本次构建同步（${BUNDLE_APP}）"
  fi
fi

# 发布形态守卫。发布契约 = 单 exe / 零外部 DLL。DEVDESK_STATIC=OFF 会把
# sqlite3/curl/ssl/crypto 静默换成外部 DLL 依赖，构建与测试都照过；这里在测试前单点断言。
# 判据 = objdump 列出的每个 DLL 名必须存在于 %SystemRoot%/System32（按名字判存在性，MSYS2
# 升级新增 api-ms-win-* 不会误报）。只查 DevDesk.exe，测试产物 devdesk_tests.exe 不入发布约束。
#
# 非 Windows（macOS/Linux）降级为**警告**，因为这套判据本身不适用：
#   ① 「单 exe / 零外部 DLL」是 Windows 发布契约；DEVDESK_STATIC 是 MinGW 专有开关
#      （cmake/Dependencies.cmake 的静态链接特化整段包在 if(MINGW ...) 里），非 Windows 的
#      <构建目录>/CMakeCache.txt 里根本没有这个条目 —— 照搬 Windows 断言必然误报，硬失败会
#      挡住 macOS 上的正常构建。
#   ② 平台各自的动态依赖由工具列出（Darwin: otool -L / Linux: ldd），非系统路径下的库只打印
#      警告供人工判断（macOS 上 Homebrew 的 libssl/libcrypto 出现在这里属预期）。
#   ③ DEVDESK_STATIC 断言的「跳过」要出声（打印原因），不静默跳过。
DEP_TOOL="ldd"
case "$DEVDESK_OS" in
  windows) DEP_TOOL="objdump" ;;
  darwin)  DEP_TOOL="otool" ;;
esac
# 动态依赖清单（只取库路径；Windows 的 objdump -p 输出格式不同，不走此函数）
list_dynamic_deps() {
  case "$DEVDESK_OS" in
    darwin) otool -L "$1" 2>/dev/null | tail -n +2 | awk '{print $1}' ;;
    *)      ldd "$1" 2>/dev/null | awk '{for (i = 1; i <= NF; i++) if ($i ~ /^\//) print $i}' ;;
  esac
}
if [ "$DEVDESK_OS" = "windows" ]; then
# ↓↓ Windows 分支：断言逐字保留，含缩进也故意不重排；只把写死的 .exe 换成 ${EXE_SUFFIX}、写死的 build/ 换成 $BUILD_DIR ↓↓
if [ ! -f $BUILD_DIR/DevDesk$EXE_SUFFIX ]; then
  echo "⚠ 发布形态守卫跳过：$BUILD_DIR/DevDesk$EXE_SUFFIX 不存在"
elif ! command -v objdump >/dev/null 2>&1; then
  echo "⚠ 发布形态守卫跳过：objdump 不可用"
else
  SYS32="$(printf '%s' "${SystemRoot:-C:/Windows}" | tr '\\\\' '/')/System32"
  BAD_DLLS=""
  while read -r dll; do
    [ -n "$dll" ] || continue
    if [ ! -f "$SYS32/$dll" ]; then BAD_DLLS="$BAD_DLLS $dll"; fi
  done < <(objdump -p $BUILD_DIR/DevDesk$EXE_SUFFIX 2>/dev/null | awk '/DLL Name:/{print $3}')
  if [ -n "$BAD_DLLS" ]; then
    echo "❌ 发布形态：DevDesk$EXE_SUFFIX 依赖非系统 DLL:${BAD_DLLS}（期望单 exe 零外部 DLL）"
    exit 1
  fi
  # conpty/ 子目录白名单（debt246）：唯一允许的随包 DLL 形态 = exe 旁 conpty\ 携带
  # ConPTY v2 redist（conpty.dll + OpenConsole.exe 成对——缺对运行时会静默回落 inbox，
  # wtmux 实证）。白名单外：conpty\ 里的陌生文件、exe 旁散落 DLL，一律红。
  # 注：conpty.dll 动态加载不入导入表，上方 objdump 断言管不到它，故在此单独立规。
  if [ -d "$BUILD_DIR/conpty" ]; then
    CONPTY_BAD=""
    while IFS= read -r f; do
      case "$(basename "$f")" in
        conpty.dll|OpenConsole.exe) ;;
        *) CONPTY_BAD="$CONPTY_BAD $(basename "$f")" ;;
      esac
    done < <(find "$BUILD_DIR/conpty" -type f 2>/dev/null)
    if [ -n "$CONPTY_BAD" ]; then
      echo "❌ 发布形态：conpty/ 白名单外文件:${CONPTY_BAD}（仅允许 conpty.dll + OpenConsole.exe）"
      exit 1
    fi
    for req in conpty.dll OpenConsole.exe; do
      if [ ! -f "$BUILD_DIR/conpty/$req" ]; then
        echo "❌ 发布形态：conpty/ 不完整（缺 $req——缺对运行时静默回落 inbox）"
        exit 1
      fi
    done
    echo "✅ 发布形态：conpty/ 白名单命中（ConPTY v2 redist 成对随包）"
  fi
  STRAY_DLLS=""
  while IFS= read -r d; do
    [ -n "$d" ] || continue
    STRAY_DLLS="$STRAY_DLLS $(basename "$d")"
  done < <(find "$BUILD_DIR" -maxdepth 1 -name '*.dll' 2>/dev/null)
  if [ -n "$STRAY_DLLS" ]; then
    echo "❌ 发布形态：exe 旁散落 DLL:${STRAY_DLLS}（随包 DLL 只允许进 conpty/ 白名单目录）"
    exit 1
  fi
  if grep -q "DEVDESK_STATIC:BOOL=ON" $BUILD_DIR/CMakeCache.txt; then
    echo "✅ 发布形态（单 exe / 零外部 DLL；DEVDESK_STATIC=ON）"
  else
    echo "❌ 发布形态：$BUILD_DIR/CMakeCache.txt 缺 DEVDESK_STATIC:BOOL=ON（静态链接被关掉）"
    exit 1
  fi
fi
else
  if [ ! -f "$BUILD_DIR/DevDesk$EXE_SUFFIX" ]; then
    echo "⚠ 发布形态守卫跳过：$BUILD_DIR/DevDesk$EXE_SUFFIX 不存在"
  elif ! command -v "$DEP_TOOL" >/dev/null 2>&1; then
    echo "⚠ 发布形态守卫跳过：$DEP_TOOL 不可用"
  else
    NON_SYS_LIBS=""
    while read -r lib; do
      [ -n "$lib" ] || continue
      case "$lib" in
        # 系统库随 OS 分发，不算外部依赖；其余一律列出待人工判断
        /usr/lib/*|/System/*|/lib/*|/lib64/*|/usr/lib64/*) ;;
        *) NON_SYS_LIBS="$NON_SYS_LIBS $lib" ;;
      esac
    done < <(list_dynamic_deps "$BUILD_DIR/DevDesk$EXE_SUFFIX")
    if [ -n "$NON_SYS_LIBS" ]; then
      echo "⚠ 发布形态（$DEVDESK_OS 上降级为警告）：DevDesk$EXE_SUFFIX 依赖非系统库：$NON_SYS_LIBS"
      echo "   理由：单 exe / 零外部 DLL 是 Windows 发布契约，DEVDESK_STATIC 是 MinGW 专有开关"
      echo "   （cmake/Dependencies.cmake 整段包在 if(MINGW) 里），非 Windows 平台不适用，故不硬失败"
    else
      echo "✅ 发布形态（$DEVDESK_OS 检查：$DEP_TOOL 未列出非系统库依赖）"
    fi
    echo "⏭ 发布形态守卫跳过 DEVDESK_STATIC 断言：该开关是 MinGW 专有（cmake/Dependencies.cmake 整段包在 if(MINGW) 里），非 Windows 的 $BUILD_DIR/CMakeCache.txt 里没有这个条目"
  fi
fi

# 3. 测试（直接跑 devdesk_tests：输出格式稳定，Total/Passed/Failed 必有）
# 2026-11-27 老板令：doctest 分片与 UI probe 同时跑（两类测试互不依赖、各自独立
# 进程/窗体/数据根）。probe 先起后台，doctest 跑完后再收 probe 结果。
PROBE_PID=""; PROBE_LOG=""
if [ "$RUN_TEST" = "1" ] && [ "$BUILD_PROBES" != "0" ] && [ -z "$FILTER" ]; then
  # probe 默认分族并行（need#605 F4）：2026-11-30 曾因 7 条桌面抢占探针
  #（wallpaper_* / notepad / todo_drag / jelly）并发互抢假红而整段全串行；现该族
  # 挂 ctest RESOURCE_LOCKS desktop（tests/CMakeLists.txt）族内互斥，其余并发。
  # 默认并发 = min(6, CPU 核数)，DEVDESK_TEST_JOBS 覆写（=1 即回全串行）。
  _pncpu=$( (command -v sysctl >/dev/null 2>&1 && sysctl -n hw.ncpu) \
            || (command -v nproc >/dev/null 2>&1 && nproc) || echo 6 ) 2>/dev/null
  _pdef_jobs=$(( _pncpu < 6 ? _pncpu : 6 ))
  PROBE_JOBS="${DEVDESK_TEST_JOBS:-$_pdef_jobs}"
  unset _pncpu _pdef_jobs
  PROBE_LOG="$BUILD_DIR_ABS/testtmp/probes-$$.log"
  mkdir -p "$BUILD_DIR_ABS/testtmp"
  ( cd "$BUILD_DIR" && ctest -L probe -j "$PROBE_JOBS" --output-on-failure ) >"$PROBE_LOG" 2>&1 &
  PROBE_PID=$!
fi

if [ "$RUN_TEST" = "1" ]; then
  echo "── 测试 ──"
  # DEVDESK_TEST_TMPDIR 未设时默认导出绝对路径：tests/doctest.h 的兜底是相对 cwd 的
  # "build/testtmp"，而 test_claude_service 断言 run-settings 路径 is_absolute() —— 相对
  # 基目录会让该用例随调用方式红绿不定。与 build 目录同根；用户已设则不覆盖。
  if [ -z "${DEVDESK_TEST_TMPDIR:-}" ]; then
    export DEVDESK_TEST_TMPDIR="$BUILD_DIR_ABS/testtmp"
  fi
  # Windows：上面取到的是 MSYS 形态（/d/a/...）。测试二进制是原生 Win32 进程，
  # 拿 "/d/a/..." 会解析成当前盘符下的 \d\a\... ——仓内 git 夹具再用它 spawn
  # git.exe 时指向一个不存在的目录，整批 git 用例 2~4ms 秒败（need#561 B3 CI 实证）。
  # 交给原生进程的路径一律转 Windows 形态。
  if [ "$DEVDESK_OS" = "windows" ]; then
    _win_tmp="$(cygpath -w "$DEVDESK_TEST_TMPDIR" 2>/dev/null || true)"
    [ -n "$_win_tmp" ] && export DEVDESK_TEST_TMPDIR="$_win_tmp"
    unset _win_tmp
  fi
  # 退出码优先（修假绿洞）：devdesk_tests 退出码 0=全绿 / 1=有失败 / 2=过滤词 0 命中
  # （test_main.cpp 对 0 命中显式打 [ERROR] 并退出 2 防假绿）。曾用 `|| true` 吞退出码 +
  # grep "Failed: 0" 判绿：0 命中时二进制已报错退出，这里仍打「✅ 测试全绿」——门禁
  # 红变绿是最危险的形态。现在：退出码非 0 一律红；grep 只作数字/文案提取，不参与红绿判定。
  # --filter 与并行分片并用（need#605 F2，need#561 遗留线索#352）：曾回退串行——根因是
  # 过滤词打散后空片按「0 命中退 2」整批判红。现 runner 空片在 shard 模式合法退 0，
  # 0 命中防线移到下方汇总层（分片总和 Total=0 仍红），过滤词打错跑不进「全绿」。
  if [ "$PARALLEL_TESTS" = "1" ]; then
    # need505 并行分片：N 进程并发跑 --shard=i/N，汇总一行 Total。红绿判定仍只认退出
    # 码——任何片 rc 非 0 一律红（含 0 命中/崩溃/坏参数），片内 fail-fast 语义不变。
    # SHARDS 非正整数硬退 2：0/负/非数值会让 seq 生成 0 个片 →「Total: 0」被上层
    # 当全绿（假绿洞与「过滤 0 命中」同类，宁红勿绿）。
    # 2026-11-27 老板令：并行默认开、不需要开关。默认片数 = min(6, CPU 核数)，
    # 可用 DEVDESK_TEST_SHARDS 覆写（=1 即串行，调试用）。
    _ncpu=$( (command -v sysctl >/dev/null 2>&1 && sysctl -n hw.ncpu) \
             || (command -v nproc >/dev/null 2>&1 && nproc) || echo 6 ) 2>/dev/null
    _def_shards=$(( _ncpu < 6 ? _ncpu : 6 ))
    SHARD_N="${DEVDESK_TEST_SHARDS:-$_def_shards}"
    case "$SHARD_N" in
      ''|*[!0-9]*|0)
        echo "❌ DEVDESK_TEST_SHARDS 必须是正整数（收到: \"$SHARD_N\"）——拒绝按 0 片跑出 Total: 0 假绿"
        exit 2 ;;
    esac
    # 目录带脚本 PID：两实例（多会话/多 worktree 同构建目录）并发跑互不 rm -rf 对方
    # 的片日志（审计 2026-11-24 nit）。
    TEST_RC=0
    SHARD_DIR="$BUILD_DIR_ABS/testtmp/shard-run-$$"
    rm -rf "$SHARD_DIR"
    mkdir -p "$SHARD_DIR"
    echo "并行模式：$SHARD_N 片（--shard=i/N 哈希分桶，每片独立进程/数据根；片内顺序+fail-fast 不变）"
    for i in $(seq 0 $((SHARD_N - 1))); do
      ( "$TEST_BIN" --shard=$i/$SHARD_N $FILTER >"$SHARD_DIR/s$i.log" 2>&1 \
        && echo 0 >"$SHARD_DIR/s$i.rc" || echo $? >"$SHARD_DIR/s$i.rc" ) &
    done
    wait
    T=0; P=0; F=0; K=0; SHARD_FAILS=""; _retry_seq=0
    for i in $(seq 0 $((SHARD_N - 1))); do
      rc=$(cat "$SHARD_DIR/s$i.rc" 2>/dev/null || echo 99)
      log="$SHARD_DIR/s$i.log"
      st=$(grep -E "^Total:" "$log" 2>/dev/null | grep -oE "[0-9]+" | head -1) || true
      sp=$(grep -E "^Passed:" "$log" 2>/dev/null | grep -oE "[0-9]+" | head -1) || true
      sf=$(grep -E "^Failed:" "$log" 2>/dev/null | grep -oE "[0-9]+" | head -1) || true
      sk=$(grep -E "^Skipped:" "$log" 2>/dev/null | grep -oE "[0-9]+" | head -1) || true
      T=$((T + ${st:-0})); P=$((P + ${sp:-0})); F=$((F + ${sf:-0})); K=$((K + ${sk:-0}))
      if [ "$rc" -ne 0 ]; then
        # 失败用例单例重试网（need#561 B10）：负载敏感时序断言在共享 CI runner 上偶发
        # （同一棵树本地连跑 N 次全绿、CI 单次红），逐例放宽/轮询化是打地鼠。这里对
        # 本片报红的**每一条**用例单例重跑一次：绿 → 显式记 RETRY-PASS（首跑红事实不
        # 隐藏），红 → 记 RETRY-FAIL 照常计红。只重试用例不重跑整片；退出码判定仍以
        # 「重试后是否还有红」为准，崩溃型失败（无 [FAIL] 行）不进本网。
        _shard_still_fail=""
        _retried_total=0
        _retried_pass=0
        while IFS= read -r _fail_line; do
          [ -n "$_fail_line" ] || continue
          # 源行格式 "[FAIL] <用例名> [12ms]"
          _case_name=$(printf '%s' "$_fail_line" | sed -E 's/^[[:space:]]*\[FAIL\][[:space:]]+//; s/[[:space:]]+\[[0-9]+ms\]$//')
          [ -n "$_case_name" ] || continue
          _retried_total=$((_retried_total + 1))
          _retry_seq=$((_retry_seq + 1))
          _retry_log="$SHARD_DIR/retry-$i-$_retry_seq.log"
          _retry_rc=0
          # 过滤词走位置参数（子串匹配描述/源码名）；用例名含 ASCII 逗号会被拆词，
          # 故要求重跑日志恰为 Total: 1 才算单例结果可信。
          "$TEST_BIN" "$_case_name" >"$_retry_log" 2>&1 || _retry_rc=$?
          if [ "$_retry_rc" -eq 0 ] && \
             grep -qE '^\[PASS\] ' "$_retry_log" && \
             grep -qE '^Total:[[:space:]]+1$' "$_retry_log"; then
            echo "RETRY-PASS（片 $i）：$_case_name —— 首跑红、单例重跑绿（负载敏感 flake，非静默：本条首跑红事实保留在上面）"
            _retried_pass=$((_retried_pass + 1))
            F=$((F - 1)); P=$((P + 1))
          else
            echo "RETRY-FAIL（片 $i）：$_case_name —— 单例重跑仍红（真失败；重跑退出码 $_retry_rc，日志 $_retry_log）"
            _shard_still_fail+="$_fail_line"$'\n'
          fi
        done <<< "$(grep -E '^\[FAIL\] ' "$log" 2>/dev/null || true)"
        # 只有「本片 Failed 数 == 实际重试数 == 全绿数」且「片日志无崩溃标记」才允许把该片
        # 改判绿——防把「用例红 + 进程收尾崩溃/ASan 中止」这类复合失败靠重试洗白（崩溃
        # 常与用例红同现，sf 只数 CHECK 失败，不看进程存活）。崩溃标记命中一律保持红。
        _shard_crash_marker=""
        if grep -qE "AddressSanitizer|LeakSanitizer|UndefinedBehaviorSanitizer|SUMMARY: .*Sanitizer|ABORTING|Segmentation fault|terminate called|runtime error:" "$log" 2>/dev/null; then
          _shard_crash_marker="yes"
        fi
        if [ "$_retried_total" -gt 0 ] && \
           [ "$_retried_pass" -eq "$_retried_total" ] && \
           [ "$_retried_total" -eq "${sf:-0}" ] && \
           [ -z "$_shard_crash_marker" ]; then
          rc=0
        elif [ -n "$_shard_crash_marker" ]; then
          echo "⚠️ 片 $i 日志含崩溃标记，失败用例虽重试全绿仍按红判（防复合失败洗白）"
        fi
        # 重试洗白成功（rc 已归 0）必须跳过失败判读，否则落进下方崩溃分支把该片误判红；
        # 崩溃标记命中时 rc 保持非 0，仍走原失败路径（防洗白链路不变）。
        if [ "$rc" -eq 0 ]; then continue; fi
        if [ -n "$_shard_still_fail" ]; then
          shard_fail_lines="$_shard_still_fail"
        else
          shard_fail_lines=$(grep -E "\[FAIL\]" "$log" 2>/dev/null | head -20) || true
        fi
        if [ "$rc" -ne 0 ] && [ -n "$shard_fail_lines" ]; then
          TEST_RC=1
          while IFS= read -r line; do SHARD_FAILS+="片 $i：$line"$'\n'; done <<<"$shard_fail_lines"
          # 失败断言原文一并带回步输出（bug593）：CI 上分片 log 随 runner 消亡，不带回
          # 下一轮就得盲猜红因。doctest 细节 = "FAIL [file:line]" 块 + 后随 assert 行。
          shard_fail_detail=$(grep -E -A6 "^(FAIL \[|\[FAIL\])" "$log" 2>/dev/null | head -80) || true
          if [ -n "$shard_fail_detail" ]; then
            SHARD_FAILS+="── 片 $i 断言明细（截前 80 行）："$'\n'"$shard_fail_detail"$'\n'
          fi
          # 异常型失败（用例体抛错，无 CHECK 原文）只有 "       exception: ..." 一行——
          # 上面按 FAIL 块 grep 抓不到，必须单列（need#561 B3：26 条 git 用例秒败，
          # CI 回传只剩 bodyOk 一行，真因被埋了两轮）。
          shard_exc_detail=$(grep -E "^       (exception|assert): " "$log" 2>/dev/null | head -40) || true
          if [ -n "$shard_exc_detail" ]; then
            SHARD_FAILS+="── 片 $i 异常/断言摘要（截前 40 行）："$'\n'"$shard_exc_detail"$'\n'
          fi
        else
          TEST_RC=1
          SHARD_FAILS+="片 $i：退出码 $rc，无 [FAIL] 行（崩溃/参数错；0 命中已由汇总层 Total=0 防线管；看 $log）"$'\n'
          # 崩溃形态回传 log 尾（bug593 第 4 轮实证：ASan 收尾段崩溃无 FAIL 行，
          # sanitizer 中止报告全在被丢弃的分片 log 里，CI 上该文件随 runner 消亡，
          # 不带回=崩因永远不可见）。尾 60 行覆盖中止报告 + 最后数条用例名。
          shard_crash_tail=$(tail -60 "$log" 2>/dev/null) || true
          if [ -n "$shard_crash_tail" ]; then
            SHARD_FAILS+="── 片 $i 崩溃现场（log 尾 60 行）："$'\n'"$shard_crash_tail"$'\n'
          fi
        fi
      fi
    done
    if [ -n "$SHARD_FAILS" ]; then printf '%s' "$SHARD_FAILS"; fi
    echo "Total: $T Passed: $P Failed: $F Skipped: $K（$SHARD_N 片并行）"
    # 0 命中防线（need#605 F2，随 runner 空片合法化从片级上移）：分片总和 0 ≠ 全绿，
    # 过滤词打错 / 套件意外清空都必须红，exit 2 与串行路径同语义。
    if [ "$T" -eq 0 ]; then
      echo "❌ 过滤词未命中任何用例（$SHARD_N 片总和 Total=0；过滤词: ${FILTER:-<空>}）"
      echo "   可按源文件过滤：--filter file:<文件名子串>（如 file:test_md_；多词逗号 OR）"
      exit 2
    fi
    if [ "$TEST_RC" -ne 0 ]; then
      echo "❌ 测试有失败（并行 $SHARD_N 片；上方「片 N：用例名」定位；片完整输出: $SHARD_DIR/sN.log）"
      exit 1
    fi
    echo "✅ 测试全绿（并行 $SHARD_N 片）"
  else
  TEST_RC=0
  TEST_OUT=$("$TEST_BIN" $FILTER 2>&1) || TEST_RC=$?
  # QA 诊断钩子（need#214）：DEVDESK_TEST_FULL_LOG=<path> 落完整测试输出。FAIL 摘要行
  # 只匹配 [FAIL]/^FAIL \[，用例体宏走 cerr 的 "FAIL [file:line]" 行（被进度点前缀化）
  # 与 runner 批量输出的 "       assert:/exception:" 细节行都被滤掉；而门禁保护路径又
  # 拦 agent 直跑 $TEST_BIN（下方「要看完整输出跑: $TEST_BIN」提示对 agent 会话不可达
  # ——self-contradiction，本钩子闭合它）。默认关；不参与红绿判定。
  if [ -n "${DEVDESK_TEST_FULL_LOG:-}" ]; then
    printf '%s\n' "$TEST_OUT" > "$DEVDESK_TEST_FULL_LOG" || true
  fi
  # 全绿时 grep 无命中 → 管道码 1，pipefail 下必须 || true 兜住（以下 grep 均仅显示用）
  FAIL_LINES=$(echo "$TEST_OUT" | grep -E "\[FAIL\]|^FAIL \[" | head -20) || true
  if [ -n "$FAIL_LINES" ]; then echo "$FAIL_LINES"; fi
  echo "$TEST_OUT" | grep -E "^(Total|Passed|Failed|Skipped):" | tr '\n' ' ' || true
  echo ""
  if [ "$TEST_RC" -ne 0 ]; then
    if [ "$TEST_RC" -eq 2 ]; then
      echo "❌ 过滤词未命中任何用例（0 条用例 ≠ 全绿；过滤词: ${FILTER:-<空>}）"
      echo "   可按源文件过滤：--filter file:<文件名子串>（如 file:test_md_；多词逗号 OR）"
    else
      echo "❌ 测试有失败（退出码 $TEST_RC；上方为 FAIL 摘要；要看完整输出跑: ${TEST_BIN}）"
    fi
    if [ -n "$PROBE_PID" ]; then
      kill "$PROBE_PID" 2>/dev/null || true
      wait "$PROBE_PID" 2>/dev/null || true
    fi
    exit 1
  fi
  echo "✅ 测试全绿"
  fi
fi

# 3a. UI probe（无头渲染几何 / 结构断言；与 doctest 是两条独立门禁）。
# 必须并进来：两条覆盖不重叠，只跑一条会漏掉整类回归 —— 曾出现 doctest 全绿、三条 probe
# 全红的相反信号，回归就这么合进去了。合并后必须看到**两个**数字，缺一即视为未验收。
# 走 ctest 而非直接跑 probe 可执行文件：它自带超时与 label 过滤。
# `$FILTER` 非空时跳过（那是定点排查单条 doctest 用例的形态，probe 与之无关），并打印跳过
# 原因 —— 静默跳过正是这条门禁当初失效的同类毛病。
# `DEVDESK_BUILD_PROBES=0` 时整段跳过（「ctest -L probe 匹配到 0 条 = 门禁空转」的红是防
# probe **意外丢失**的；OFF 是显式选择，probe 压根没编没注册，不该被它拦下）—— 同样出声
# 打印，不静默。
if [ "$RUN_TEST" = "1" ]; then
  if [ "$BUILD_PROBES" = "0" ]; then
    echo "── UI probe ──"
    echo "⏭ UI probe 未构建（DEVDESK_BUILD_PROBES=0：probe 目标未编、未注册进 ctest —— 显式选择，非门禁失效；本地默认 ON 才跑 probe 门禁）"
  elif [ -n "$FILTER" ]; then
    echo "── UI probe ──"
    echo "⏭ 跳过（--filter 定点模式：probe 与该筛选无关）"
  else
    echo "── UI probe ──"
    # **必须带 --output-on-failure**：ctest 默认只给失败清单、**不给失败原因**，门禁报了
    #   状态却把决定状态的那部分信息丢了 —— 失败原因必须落在 CI 日志里。
    #
    # **Skipped 必须单独数，不能只看 "100% tests passed"**：ctest 对「跳过」的测试**照样**
    #   把 "100% tests passed" 打在汇总行上，全部跳过时也是 100%（全跳过的 -L probe 跑仍
    #   输出 "100% tests passed out of 2"）。只认那一句，一条「什么都没验」的门禁长得和
    #   全绿一模一样。所以下面显式解析三态。
    #
    # **总数也从本次运行的输出里取**（汇总行 "... out of N" 的 N = 本次 -L probe 匹配到的
    #   全部条数，**含跳过项**；恒等于 `ctest -N` 的 Total Tests）。不必再跑一次 -N ——
    #   那一次会把 Testing/Temporary/LastTest.log 清成 121 字节，跳过原因就永远捞不到了。
    # 2026-11-27 老板令：UI 探针默认并行（每个探针是独立进程/独立窗体；数据根已由
    # probe_harness 按 pid 隔离）。默认并发 = min(6, CPU 核数)，DEVDESK_TEST_JOBS 覆写。
    if [ -n "$PROBE_PID" ]; then
      wait "$PROBE_PID" 2>/dev/null || true
      PROBE_OUT=$(cat "$PROBE_LOG" 2>/dev/null || true)
      rm -f "$PROBE_LOG"
    else
      PROBE_OUT=$(cd "$BUILD_DIR" && ctest -L probe --output-on-failure 2>&1) || true
    fi
    echo "$PROBE_OUT" | grep -E "tests passed|tests failed" | tail -1 || true
    # 跳过数：ctest 把跳过项列在 "The following tests did not run:" 段里，
    # 形如 "  2 - t_skip (Skipped)"。逐条数 (Skipped) 行，不靠百分比反推。
    PROBE_SKIPPED=$(echo "$PROBE_OUT" | grep -cE '^\s*[0-9]+ - .*\(Skipped\)$' || true)
    : "${PROBE_SKIPPED:=0}"
    # 跳过原因只在 -V / LastTest.log 里（--output-on-failure **不**显示跳过测试的输出）；
    # probe 的 PROBE_SKIP_NO_DISPLAY 走 stderr，ctest 同样收进 LastTest.log。
    # **在任何可能改写 LastTest.log 的命令之前**捞。
    PROBE_SKIP_REASONS=""
    # 跳过**起源**分辨（debt422 G1）：LastTest.log 按 `N/M Test: <名>` 分段，段内出现
    # PROBE_SKIP_NO_DISPLAY 即该探针属「无显示环境」起源（harness 以 77 退出，
    # tests/probes/probe_harness.h:181）。CI runner 无 GUI 会话是环境事实，这类跳过
    # 在 GITHUB_ACTIONS 下按环境豁免——否则子集档里任何一条探针因 runner 显示栈差异
    # 退 77，就会被下面的「混合态」判成判据误判/代码 bug 报红。
    PROBE_NODISPLAY_NAMES=""
    if [ "$PROBE_SKIPPED" -gt 0 ]; then
      PROBE_SKIP_REASONS=$(cd "$BUILD_DIR" && grep -h "PROBE_SKIP_NO_DISPLAY" \
          Testing/Temporary/LastTest.log 2>/dev/null | sed 's/^/  /' | sort -u | head -5 || true)
      PROBE_NODISPLAY_NAMES=$(cd "$BUILD_DIR" && awk '
          /^[0-9]+\/[0-9]+ Test: / { cur=$NF; sub(/\r$/, "", cur) }
          /PROBE_SKIP_NO_DISPLAY/ && cur != "" { print cur }
        ' Testing/Temporary/LastTest.log 2>/dev/null | sort -u || true)
    fi
    PROBE_TOTAL=$(echo "$PROBE_OUT" \
        | sed -n 's/.*out of \([0-9][0-9]*\).*/\1/p' | tail -1 || true)
    : "${PROBE_TOTAL:=0}"
    # need#605 F4 探针失败单例重试网（镜像 doctest 重试网 need#561 B10）：分族并行下负载
    # 敏感断言（帧时上限 / 前台输入 / 系统 mpv 计数）会偶发假红；对每条 Failed 探针
    # **串行单跑一次**：绿 → RETRY-PASS（黄牌放行，首跑红事实不隐藏）；仍红 → RETRY-FAIL
    # 照常计红。串行重跑走 ctest -R（保留注册的完整命令行，如 claude_proxy_e2e 的 --db）。
    # 放在 LastTest.log 收割（上方跳过原因段）之后：重跑会改写它。
    PROBE_FAILED_NAMES=""
    PROBE_STILL_RED=""
    if ! echo "$PROBE_OUT" | grep -q "100% tests passed"; then
      PROBE_FAILED_NAMES="$(echo "$PROBE_OUT" | grep -E '^\s*[0-9]+ - .*Failed' \
          | sed -E 's/^[[:space:]]*[0-9]+ - +//; s/[[:space:]]*\(Failed\).*$//' || true)"
      while IFS= read -r _pprobe; do
        [ -n "$_pprobe" ] || continue
        _pr_rc=0
        _pr_out="$(cd "$BUILD_DIR" && ctest -L probe -R "^${_pprobe}$" --output-on-failure 2>&1)" || _pr_rc=$?
        if [ "$_pr_rc" -eq 0 ] && echo "$_pr_out" | grep -q "100% tests passed"; then
          echo "RETRY-PASS（探针）：$_pprobe —— 首跑红、串行单跑绿（负载/串扰敏感假红；首跑红事实保留在上方失败清单）"
        else
          echo "RETRY-FAIL（探针）：$_pprobe —— 串行单跑仍红（真失败；重跑输出尾部如下）"
          echo "$_pr_out" | tail -15 | sed 's/^/    /' || true
          PROBE_STILL_RED="${PROBE_STILL_RED:+$PROBE_STILL_RED }$_pprobe"
        fi
      done <<< "$PROBE_FAILED_NAMES"
      unset _pprobe _pr_rc _pr_out
    fi
    # 失败优先：任何 Failed 都是红（含「有失败也有跳过」）；重试网全绿 = 黄牌放行，
    # 但失败名解析不出来（崩溃/输出形态意外）仍按红——宁红勿绿。
    if ! echo "$PROBE_OUT" | grep -q "100% tests passed"; then
      if [ -z "$PROBE_FAILED_NAMES" ] || [ -n "$PROBE_STILL_RED" ]; then
      # 失败原因优先透出：probe 的 stderr 才是有用信息，失败清单次之
      echo "$PROBE_OUT" | grep -E "^\s*[0-9]+ - .*Failed" | head -20 || true
      echo "──── probe 失败原因（前 60 行）────"
      echo "$PROBE_OUT" | grep -vE "^\s*([0-9]+/[0-9]+|Test +#|Start +[0-9]+:)|: (Passed|Failed) +[0-9]" | head -60 || true
      echo "❌ UI probe 有失败（上方为失败清单与原因；本地复现: cd $BUILD_DIR && ctest -L probe --output-on-failure）"
      exit 1
      fi
    fi
    # 有跳过却解析不出总数 = 判不了三态，宁可红（否则「混合态」会被下面的 -ge 判成全跳过，
    # 在 CI 上直接变绿）
    if [ "$PROBE_SKIPPED" -gt 0 ] && [ "$PROBE_TOTAL" -le 0 ]; then
      echo "❌ UI probe 有 ${PROBE_SKIPPED} 个跳过，却解析不出总数（汇总行缺 out-of-N）"
      echo "   —— 无法判定三态，按最坏情况报红，不许当通过"
      exit 1
    fi
    # 三态判定：
    #   全绿   (0 跳过)         → 绿
    #   全跳过 (跳过数 == 总数) → 本地（无 GITHUB_ACTIONS）红 + 诊断；CI 绿 + 大声警告
    #   混合   (0 < 跳过 < 总数)→ 红 + 诊断（有显示环境不该出现混合态）
    if [ "$PROBE_TOTAL" -le 0 ]; then
      echo "❌ ctest -L probe 匹配到 0 条测试 —— 探针没被注册进构建（门禁空转，不能当绿）"
      exit 1
    fi
    if [ "$PROBE_SKIPPED" -ge "$PROBE_TOTAL" ]; then
      echo "⚠️  UI probe ${PROBE_SKIPPED}/${PROBE_TOTAL} 个**全部跳过**（ctest 记 Skipped，非失败）"
      echo "──── 跳过原因 ────"
      echo "${PROBE_SKIP_REASONS:-  （未能从 LastTest.log 取到原因文本）}"
      if [ "${GITHUB_ACTIONS:-}" = "true" ]; then
        # CI runner 无 GUI 会话是**已知的环境事实**：恒红会毁掉门禁的意义（每次都红 =
        # 没人再看），但**绝不静默绿**——下面这句必须显式出现在 CI 日志里。
        echo "⚠ probe 未执行：CI runner 无 GUI 会话，本次未验证 UI"
        echo "   （因此本次不判 Fail；在有 GUI 会话的机器上跑同一命令即可真跑:"
        echo "     cd $BUILD_DIR && ctest -L probe --output-on-failure）"
      else
        # 本地 mac 有图形会话：全跳过 = 异常（环境真没显示，或跳过判据误判），必须红。
        echo "❌ 无显示环境，probe 未执行 —— 本机应有 GUI 会话，全部跳过是异常（不是通过）"
        echo "   （本地全跳过 ≠ 全绿：${PROBE_TOTAL} 个 UI 断言一个都没验。要么环境确实没显示，"
        echo "     要么 tests/probes/probe_harness.h 的金丝雀判据误判）"
        exit 1
      fi
    elif [ "$PROBE_SKIPPED" -gt 0 ]; then
      # 本分支与上面的「失败优先」为何并存：ctest 现行格式对混合态（通过 + 跳过、零失败）
      #   **仍印 "100% tests passed"**（跳过不算失败）→ 失败优先那段 grep 不触发，落到本
      #   分支报红「部分跳过」。若 ctest 改汇总格式、对混合态印 <100%，失败优先会先兜住
      #   并 exit 1，本分支变成不可达；结果仍是 RED（无假绿），只是诊断文字从「部分跳过」
      #   换成「有失败」。留本分支 = 不赌 ctest 永不改格式（删了等于赌）。
      # 同一条判据对所有探针一视同仁，正常形态是「全跑」「全跳」之外还有第三种：
      # **已知家族的设计内跳过**——跳过项逐个归属已知家族（名单匹配 + rc=77 复验），
      # 混合家族（一次跑里跨 ≥2 族）也按逐项归属判定；名单外任何跳过仍按
      # 「判据误判或代码 / 环境异常」报红，必须人工查。家族清单与各自成因见下方家族制注释。
      PROBE_SKIPPED_NAMES="$(echo "$PROBE_OUT" | grep -E '^\s*[0-9]+ - .*\(Skipped\)$' | sed -E 's/^[[:space:]]*[0-9]+ - +//; s/ \(Skipped\)$//' || true)"
      # 无显示起源豁免（debt422 G1）：跳过项逐个对 LastTest.log 的 PROBE_SKIP_NO_DISPLAY
      # 标记求交（名字精确匹配）。全部命中 + GITHUB_ACTIONS = runner 无 GUI 会话的环境
      # 事实 → 环境豁免，不做下面的家族复跑验证、也不判红；本地（无 GITHUB_ACTIONS）
      # 行为完全不变（本地全跳过由上方分支报红，混合态照旧按家族判）。
      PROBE_NODISPLAY_SKIPS=0
      if [ -n "$PROBE_NODISPLAY_NAMES" ]; then
        PROBE_NODISPLAY_SKIPS=$(echo "$PROBE_SKIPPED_NAMES" \
            | grep -cxF -f <(echo "$PROBE_NODISPLAY_NAMES") || true)
        : "${PROBE_NODISPLAY_SKIPS:=0}"
      fi
      PROBE_NODISPLAY_EXEMPT=0
      if [ "${GITHUB_ACTIONS:-}" = "true" ] && [ -n "$PROBE_SKIPPED_NAMES" ] \
         && [ "$PROBE_NODISPLAY_SKIPS" -ge "$PROBE_SKIPPED" ]; then
        PROBE_NODISPLAY_EXEMPT=1
      fi
      # 已知设计内跳过家族（家族制 + 混合家族放行，bug233/need#214 收编、bug6 扩 2026-11-24）：
      # 跳过项逐个归属下列家族，归属后**逐项复跑验 rc=77**（LastTest.log 不收录 77 跳过
      # 项的 stdout，原因只能复跑单探针取退出码验证）。混合家族（一次跑里跨 ≥2 族）只要
      # 每个跳过项都归属已知家族且复跑都验过 = 黄牌放行；名单外任何跳过仍按红（判据误判
      # 或代码 / 环境异常），归属但 rc≠77 同样红（bug234：名字对、成因错 = 探针产物缺失 /
      # 崩溃 / 该探针自身出了新问题，不许静默绿）。
      #   A 墙纸能力门控家族（wallpaper_ 前缀）：macOS 无壁纸宿主能力，探针设计内退 77
      #     （wallpaper_desktop/image_rotation/rotation/yield 的非 Windows 门 +
      #     wallpaper_probe 的 platform::wallpaper::supported() 门）。
      #   B 小屏/驱动/控制台家族（精确名）：b1_material_probe / home_probes（bug123/183
      #     采样几何钉死 1000 逻辑高，装不下的屏按 77 诚实跳过）、memory_install_probe
      #     （bug233：归 QA 显式子命令驱动，argless 即退 77）、terminal_conpty_win_probe /
      #     ui_driver_terminal-input（need#214：无控制台宿主下 ConPTY 回显链不可验，真
      #     控制台实测全绿）。
      #   C 实弹未准备家族（精确名）：claude_proxy_e2e_probe——ctest 注册形态带 --db 指
      #     构建目录实弹快照，快照未准备时设计内退 77（claude_proxy_e2e_probe.cpp 实弹
      #     环境门），复跑用同款 --db 参数验 rc=77；快照在位会真跑实弹，故本复验只在
      #     「已观察到跳过」后才发生，不会把实弹跑进门禁。
      PROBE_UNCLASSIFIED_SKIPS=""
      PROBE_VERIFY_FAILED=""
      while IFS= read -r _pname; do
        [ -n "$_pname" ] || continue
        _prc=0
        case $_pname in
          wallpaper_*)
            "$BUILD_DIR/tests/$_pname$EXE_SUFFIX" >/dev/null 2>&1 || _prc=$? ;;
          claude_proxy_e2e_probe)
            "$BUILD_DIR/tests/claude_proxy_e2e_probe$EXE_SUFFIX" \
              --db "$BUILD_DIR_ABS/claude_proxy_e2e_livefire.db" >/dev/null 2>&1 || _prc=$? ;;
          b1_material_probe|home_probes|memory_install_probe|terminal_conpty_win_probe)
            "$BUILD_DIR/tests/$_pname$EXE_SUFFIX" >/dev/null 2>&1 || _prc=$? ;;
          ui_driver_terminal-input)
            # ui_driver_ 前缀家族成员是 ctest 场景名而非可执行名（可执行恒为
            # devdesk_ui_driver）——按注册形态（tests/CMakeLists.txt add_test）复跑：
            # --script 场景 json + --out-dir/--report-json 落 build/tests/ui-drive-shots。
            "$BUILD_DIR/tests/devdesk_ui_driver$EXE_SUFFIX" \
              --script "tests/ui_driver/scenes/${_pname#ui_driver_}.json" \
              --out-dir "$BUILD_DIR_ABS/tests/ui-drive-shots" \
              --report-json "$BUILD_DIR_ABS/tests/ui-drive-shots/${_pname#ui_driver_}-verify-report.json" \
              >/dev/null 2>&1 || _prc=$? ;;
          *)
            PROBE_UNCLASSIFIED_SKIPS="${PROBE_UNCLASSIFIED_SKIPS:+$PROBE_UNCLASSIFIED_SKIPS }$_pname"
            continue ;;
        esac
        [ "$_prc" -eq 77 ] || PROBE_VERIFY_FAILED="${PROBE_VERIFY_FAILED:+$PROBE_VERIFY_FAILED }$_pname(rc=$_prc)"
      done <<PROBESKIPS
$PROBE_SKIPPED_NAMES
PROBESKIPS
      if [ "$PROBE_NODISPLAY_EXEMPT" = "1" ]; then
        echo "⚠️  UI probe 部分跳过（${PROBE_SKIPPED}/${PROBE_TOTAL}），跳过项全部以 PROBE_SKIP_NO_DISPLAY 起源（无显示环境 = CI runner 的环境事实）"
        echo "${PROBE_SKIPPED_NAMES}" | sed 's/^/  · /'
        echo "   → 环境豁免，本次未验证 UI（有 GUI 会话的机器上跑同一命令即可真跑: cd $BUILD_DIR && ctest -L probe --output-on-failure）"
      elif [ -z "${PROBE_UNCLASSIFIED_SKIPS}" ] && [ -z "${PROBE_VERIFY_FAILED}" ] && [ -n "$PROBE_SKIPPED_NAMES" ]; then
        echo "⚠️  UI probe 部分跳过（${PROBE_SKIPPED}/${PROBE_TOTAL}），跳过项逐个归属已知家族且复跑均验 rc=77——设计内跳过，不判红"
        echo "   （wallpaper_*：macOS 无壁纸宿主能力的能力门控；b1_material_probe/home_probes：屏装不下 1000 逻辑高采样窗；"
        echo "     memory_install_probe：归 QA 显式子命令驱动，argless 即退 77；terminal_conpty_win_probe/ui_driver_terminal-input："
        echo "     无控制台宿主下 ConPTY 回显链不可验；claude_proxy_e2e_probe：实弹 DB 快照未准备（--db 副本缺失））"
        echo "${PROBE_SKIPPED_NAMES}" | sed 's/^/  · /'
      elif [ -n "${PROBE_UNCLASSIFIED_SKIPS}" ]; then
        echo "❌ UI probe 部分跳过（${PROBE_SKIPPED}/${PROBE_TOTAL}）——跳过项不在任何已知家族名单，判定为判据误判或代码 bug，必须人工查"
        echo "   名单外跳过项:${PROBE_UNCLASSIFIED_SKIPS}"
        echo "──── 跳过原因 ────"
        echo "${PROBE_SKIP_REASONS:-  （未能从 LastTest.log 取到原因文本）}"
        echo "   （复现: cd $BUILD_DIR && ctest -L probe --output-on-failure -V）"
        exit 1
      else
        echo "❌ UI probe 部分跳过（${PROBE_SKIPPED}/${PROBE_TOTAL}）——名单内探针的跳过成因不是设计内那一个（复跑退出码非 77），必须人工查"
        echo "   复验失败项:${PROBE_VERIFY_FAILED}"
        echo "   名单内探针被跳过时必须是其设计内成因（能力门控 / 小屏钳窗 / argless 手动驱动 / 无控制台宿主 / 实弹未准备，全部按 77）；"
        echo "   退出码非 77 说明探针产物缺失、崩溃或该探针自身出了新问题——不是设计内跳过，不能黄牌放行。"
        echo "──── 跳过清单 ────"
        echo "${PROBE_SKIPPED_NAMES}" | sed 's/^/  · /'
        echo "   （复现: cd $BUILD_DIR && ./tests/<探针名>; echo \$?）"
        exit 1
      fi
    else
      if [ -n "$PROBE_FAILED_NAMES" ] && [ -z "$PROBE_STILL_RED" ]; then
        echo "✅ UI probe 黄牌放行：首跑失败已全部单例重跑转绿（RETRY-PASS 明细见上；首跑红事实保留）"
      else
        echo "✅ UI probe 全绿"
      fi
    fi
  fi
fi

# 3a-尾. 探针残留守卫（guard_probe_residue）：真窗 probe 主进程退出而子窗进程不收时，
# 残留进程的黑窗会一直留在用户屏幕上。测试段尾部复核：命中 build/tests/*_probe 残留
# → 打印 PID + kill + exit 1（FAIL，不静默绿）。正常路径零命中、静默过；agent_e2e_probe
# 等长挂探针真有残留时守卫红是预期行为，不是误报。判据终稿见 docs/plans/probe-residue-incident.md。
guard_probe_residue() {
  local residue=""
  if [ "$DEVDESK_OS" = "windows" ]; then
    # tasklist CSV 第 2 列是 PID；判据按映像名匹配 _probe（build/tests 下的 *_probe.exe）
    residue=$(tasklist //FO CSV 2>/dev/null | awk -F'","' '$1 ~ /_probe/ {gsub(/"/, "", $2); print $2}' || true)
  else
    # build-release 等非常规构建目录同判据覆盖；模式只匹配 *_probe 可执行的完整命令行，
    # 不会命中普通进程
    residue=$(pgrep -f "(build|build-release)/tests/[a-z_]*_probe" || true)
  fi
  if [ -n "$residue" ]; then
    echo "❌ 探针残留守卫：发现未收尾的 probe 进程（黑窗元凶），PID："
    echo "$residue" | sed 's/^/  · /'
    if [ "$DEVDESK_OS" = "windows" ]; then
      echo "$residue" | while read -r pid; do taskkill /F /PID "$pid" >/dev/null 2>&1 || true; done
    else
      # 先 SIGTERM；SIGSTOP 挂起态进程对 TERM 免疫，必须补 SIGKILL 兜底（守卫验收 G-1）
      echo "$residue" | xargs kill 2>/dev/null || true
      sleep 1
      echo "$residue" | xargs kill -9 2>/dev/null || true
    fi
    echo "   残留进程已代为清理并按 FAIL 处理 —— 请查上一个 probe 为何没有正常退出"
    exit 1
  fi
}
if [ "$RUN_TEST" = "1" ]; then
  guard_probe_residue
fi

# 3b 守卫链快路径（DEVDESK_FAST_TEST=1，用户成本纪律 2026-10-29）：迭代期只测受影响用例
# 时，逐次全量守卫（Windows 交叉编译数百文件 + std include 全仓扫描 + 玻璃/自检链）是纯
# 浪费——单次 10 分钟以上。**收口 / QA / 发版前必须不带此开关完整跑一次**，守卫一道不少；
# 快路径只许用于「改源码→跑定向用例」的内循环。
if [ "${DEVDESK_FAST_TEST:-0}" = "1" ]; then
  echo "⚠️ 迭代快路径（DEVDESK_FAST_TEST=1）：跳过 3b 守卫链与守卫自检——收口前必须完整跑一次（不带此开关）"
else
# 守卫名捕获（供 EXIT 摘要 failedGuard）：只包住 3b 守卫链自身，构建/doctest 阶段
# 不捕获（否则会把前一段成功的守卫误报成失败者）。捕获失败时 GATE_FAIL 为空。
trap 'case "$BASH_COMMAND" in "bash scripts/"*".sh"*) GATE_FAIL="$BASH_COMMAND" ;; esac' DEBUG

# 3b-0. 探针跳过登记守卫。probe 在无显示环境以 77 退出（ctest 的跳过约定），
# tests/CMakeLists.txt 必须给**每个** probe 测试登记 SKIP_RETURN_CODE 77。少一条 = 无显示
# CI 里那条 77 被 ctest 当 Failed（「诚实跳过」退化成「环境红」——正是上面三态要防的假红）。
# 守卫读 **configure 产物**（生成的 CTestTestfile.cmake）而不是源码注释。
# 此守卫在 RUN_TEST 门之外 —— --no-test 也跑：它依赖 configure 产物，而 --no-test 仍会
# configure 过，故守卫能跑；与下方模块隔离守卫同款。
# DEVDESK_BUILD_PROBES=0 时跳过：守卫断言要求产物里 ≥1 条 probe 测试，而 OFF = 显式不生成
# 任何 probe 条目，这是选择不是漏登记，守卫若照跑必红。（守卫的 --self-test 造独立树、
# 不受影响，仍在下方守卫自检链里照跑。）
echo "── 探针跳过登记守卫 ──"
if [ "$BUILD_PROBES" = "0" ]; then
  echo "⏭ 跳过（DEVDESK_BUILD_PROBES=0：probe 未构建，configure 产物里没有 probe 条目可查；--self-test 自检仍在守卫自检链照跑）"
elif ! bash scripts/check-probe-skip-gate.sh --build-dir "$BUILD_DIR"; then
  echo "❌ 探针跳过登记守卫失败（某个 probe 测试没登记 SKIP_RETURN_CODE，或登记值与 harness 的 kSkipExitCode 不一致）"
  exit 1
fi

# 3b-1. 模块隔离静态守卫（纯静态检查，--no-test 也跑）。守卫必须住在独立脚本里，不能编进
# test_settings.cpp 靠 __FILE__ 上溯仓库根：ccache 把 __FILE__ 相对化后 cwd=仓库根必误报
# 「找不到仓库根」。脚本自身不读 ${PWD}、全程绝对路径。失败 exit 1，不静默绿。
echo "── 模块隔离守卫 ──"
# 路径用「相对仓库根」而非 $(dirname "$0")：本脚本开头已 cd 到仓库根，且 $0 可能是裸
# 文件名（从 scripts/ 内调用的形态），那种形态下 dirname "$0" 会解析错目录。相对根的写法
# 与上方 $BUILD_DIR/... 同风格。
if ! bash scripts/check-module-isolation.sh; then
  echo "❌ 模块隔离守卫失败（上方为 文件:行:命中行；修 settings 侧，勿越模块 link）"
  exit 1
fi

# 3b-1b. 系统机密存储 + 硬编码密钥串守卫（纯静态检查，--no-test 也跑）。老板令 2026-11-24：
# 应用机密禁止存进 Keychain / DPAPI / Credential Manager / libsecret；源码 / demo 禁止密钥串。
# 与 check-no-keychain 同款秒级 grep，但判据更宽（系统 API 符号 + secret= 字面量）。
echo "── 机密存储禁令守卫 ──"
if ! bash scripts/check-no-secret-storage.sh; then
  echo "❌ 机密存储禁令守卫失败（上方为 文件:行:命中行；机密一律走 core::secrets_store）"
  exit 1
fi

# 3b-2. Windows 交叉编译守卫（纯静态检查，--no-test 也跑）。受编集合 = **从 CMakeLists 的
# WIN32 分支解析出来的、Windows CI 真正会编的源文件**（src + tests，共享文件全在内）。只编
# `*_win.cpp` 是错的：CI 编整棵树，共享文件它也编 —— 共享 cpp 缺 `#include
# <optional>` 就是在共享文件上炸的真实先例，旧门禁压根不编它，红得毫无预警。
# 找不到工具链时**显式打印跳过原因并退出 0**（CI 的 macOS runner 没装这条链，「别人机器上
# 必红」的守卫会被立刻关掉）；装了链还编不过才是红。
# 边界：只验**编译**，且本机 clang+libc++ / CI GCC+libstdc++ 标准库不同 ⇒「本机编得过」推不
# 出「CI 编得过」，DPAPI 等运行时行为更是验不到。
echo "── Windows 交叉编译守卫 ──"
# 门控（2026-11-30 用户拍板「做门控」，勿当漂移删除）：本守卫生于 macOS 开发期——
# 当时本机编不了 Windows 代码，才用第二编译器逐文件 -fsyntax-only 近似预判 CI。
# Windows 本机开发时，刚结束的真实构建已把全量源码真编真链，本守卫 = 同一件事做
# 两遍（本机实测 15~40 分钟纯重复功）。只跳「Windows 本机且非 CI」；macOS 本机
# （预判 CI 的唯一手段）与 CI（GITHUB_ACTIONS=true，独立第二遍真检查）保持全量。
# 跳过必须出声，不静默。
if [ "$DEVDESK_OS" = "windows" ] && [ "${GITHUB_ACTIONS:-}" != "true" ]; then
  echo "⏭ 跳过：Windows 本机非 CI——真实构建刚全量编链过一遍，交叉近似属重复功（macOS 本机与 CI 仍全量跑）"
elif ! bash scripts/check-windows-cross-compile.sh; then
  echo "❌ Windows 交叉编译守卫失败（某个 Windows 源文件编不过；上方为 file:line + 错因）"
  exit 1
fi

# 3b-3. std include 守卫（纯静态检查，--no-test 也跑）。上面那道**抓不到缺标准头**：本机
# 交叉链是 libc++，共享 cpp 删掉 `#include <optional>` 照样编过（`<optional>` 被
# core/sqlite_db.h → <map> → __node_handle 第 8 层传递带进来），而 MSYS2 的 libstdc++ 不带
# → 只有 CI 会红。所以另立一道与标准库无关的判据：本文件直接用了 std::X，就得显式 include
# 对应头。
echo "── std include 守卫 ──"
if ! bash scripts/check-std-includes.sh; then
  echo "❌ std include 守卫失败（有文件直接用了 std 符号却只靠标准库内部传递包含才看得见）"
  exit 1
fi

# 3b-3.5. 玻璃体系收尾守卫（纯静态检查，--no-test 也跑）。G4 已删 src/ui_kit/glass_card.h，
# 本段保证 drawGlassCardLayers 与 glass_card.h include 不会借道旧分支重新混进 src/。
echo "── 玻璃体系守卫 ──"
if ! bash scripts/check-no-glass.sh; then
  echo "❌ 玻璃体系守卫失败（src/ 下仍有 drawGlassCardLayers 调用或 glass_card.h include）"
  exit 1
fi

# 3b-4. ToolGuard 双层花括号守卫（纯静态检查，--no-test 也跑）。`ToolGuard g{{"a","b"}}`
# 外层初始化列表单元素 → 命中 std::string 迭代器对构造 UB，红绿随 .rodata 字面量布局
# 翻转（2750e51 修的 53 用例批量红）。同类写法再被写出必须在门禁就红，不等链接布局翻脸。
echo "── ToolGuard 双层花括号守卫 ──"
if ! bash scripts/check-toolguard-braces.sh; then
  echo "❌ ToolGuard 双层花括号守卫失败（tests/ 下有 Guard具名对象 + {{；正确写法单层 {\"a\", \"b\"}）"
  exit 1
fi

# 3b-4b. 文档一致性（debt#494）：文档写的侧栏宽/最小窗/模块数 vs 代码真值。纯静态、秒级。
echo "── 文档一致性守卫 ──"
if ! bash scripts/check-docs-consistency.sh; then
  echo "❌ 文档一致性守卫失败（见上方 文件:行；改文档对齐代码，或删掉写死的数字改「以运行为准」）"
  exit 1
fi

# 3b-5. 守卫自检。这一段跑的**不是**代码，是上面那些守卫**自己** —— 它回答的是前面所有段
# 都回答不了的问题：「这些守卫现在还活着吗？」
# 必须接进链里的理由：这几道守卫都带 --self-test，不接进链就全是手动点的 —— 某道守卫被改
# 坏、或判据退化成恒真，**CI 永远发现不了**，而门禁日志看上去全绿。这是「契约和守卫都声称
# 覆盖了某个失败模式，实际实现没有」的最后一层：连「守卫是否还在断言」都没有机制保证。
# 造坏树不是可省的成本：自检的全部价值就在于「造一棵坏树，确认它真的会红」。真正的代价是
# 耗时（本段约 40~60 秒），换的是「守卫被改坏」从「无人知晓」变成「CI 立刻红」。
# 两种红的语义不同（真守卫红 = 你的代码坏了；本段红 = 守卫自己坏了），所以用分段标题分开，
# 扫一眼标题就知道该去修哪一边。
# 本段**故意放在所有真守卫之后**：代码真的有问题时先报代码问题，别让自检噪音盖住它。
echo "── 守卫自检（验证上面各守卫自己没坏，非你的代码问题）──"
SELF_TEST_FAIL=0
# 自检计数：链内 6 道
_GUARD_SELF_COUNT=6
# 并行化（need#605 F3）：六道自检各自 mktemp 独立坏树、零相互依赖，串行 40-60s 纯
# 等待。全部后台起 → wait → 逐道验退出码；输出各自落盘，失败才回放前 20 行，成功
# 不刷屏。红绿语义不变：任一道 rc 非 0 = 链红 exit 1。
_ST_DIR="$(mktemp -d)"
for _guard in check-module-isolation \
               check-no-secret-storage \
               check-probe-skip-gate \
               check-std-includes \
               check-no-glass \
               check-toolguard-braces; do
  ( bash "scripts/${_guard}.sh" --self-test >"$_ST_DIR/$_guard.log" 2>&1 \
    && echo 0 >"$_ST_DIR/$_guard.rc" || echo $? >"$_ST_DIR/$_guard.rc" ) &
done
wait
for _guard in check-module-isolation \
               check-no-secret-storage \
               check-probe-skip-gate \
               check-std-includes \
               check-no-glass \
               check-toolguard-braces; do
  _st_rc="$(cat "$_ST_DIR/$_guard.rc" 2>/dev/null || echo 99)"
  if [ "$_st_rc" -ne 0 ]; then
    echo "❌ 守卫自检失败：scripts/${_guard}.sh --self-test —— 这是**守卫自己**坏了（判据退化成恒真或变异没生效），不是代码问题" >&2
    head -20 "$_ST_DIR/$_guard.log" 2>/dev/null | sed 's/^/    /' >&2 || true
    SELF_TEST_FAIL=1
  fi
done
rm -rf "$_ST_DIR"
unset _ST_DIR _st_rc
if [ "$SELF_TEST_FAIL" -ne 0 ]; then
  echo "❌ 守卫自检未通过（见上方逐条；修完守卫本身再重跑门禁）" >&2
  exit 1
fi
echo "✅ 守卫自检全过（${_GUARD_SELF_COUNT} 道守卫的自检均好树绿 / 坏树红 —— 判据仍有效）"

fi  # DEVDESK_FAST_TEST 快路径 else 分支结束
trap - DEBUG  # 3b 守卫链结束，停止守卫名捕获
GATE_FAIL=""

# 3c. 安装到 /Applications（--install，仅 macOS；默认不开则整段不执行）。顺序不可换，
# 每一步都在补一个曾被漏掉的环节：
#   ① 重组 bundle：build-app.sh 会 rm -rf 重建 .app + 拷二进制 + 刷 Info.plist 版本 + 拷 assets。
#      **必须走它**，不要手搓 cp —— 手搓不会重组 bundle，壳会一直停在旧版本。
#   ② assets 补拷 + shadertoy 断言：cmake -E copy_directory 后断言 shadertoy 非空。
#      先补后建等于白补。改这里要同步改 package-macos.sh §4（不发明第二套口径）。
#   ③ 版本号：单一源 = 构建目录 CMakeCache.txt 的 CMAKE_PROJECT_VERSION（同
#      package-macos.sh §5）；build-app.sh 已把它写进产物 Info.plist，这里断言产物里确实
#      是它 —— Info.plist 也是「旧壳」会露馅的地方，与二进制同属交付物。
#   ④ 防陈旧断言 A：bundle 内二进制 == 本次构建产物（签名前比对，签名会改写 Mach-O 的
#      嵌入签名，签后 sha256 必然不同）。
#   ⑤ 签名（ad-hoc）：build-app.sh 组装 + 补拷 assets 之后，bundle 内容已全部就位。签名
#      必须是最后一次写入，且必须在 ditto 之前 —— 装到 /Applications 的副本才带有效签名。
#   ⑥ 覆盖安装（整包替换）。
#   ⑦ 防陈旧断言 B（核心交付物）：**已安装**二进制 == 本次签名后的 bundle 二进制，不一致
#      硬失败并打印两边 mtime/sha。断言 B 是唯一能证明「用户接下来跑的就是这次编出来的 signed
#      产物」的检查；断言 A 只证明 bundle 组对了，证明不了装到 /Applications 的那份对。
if [ "$INSTALL" = "1" ]; then
  INSTALL_DIR="${DEVDESK_INSTALL_DIR:-/Applications/DevDesk.app}"
# 安装目标必是绝对路径：下面要 rm -rf 它，相对路径会随 cwd 漂移，风险不值得省一行
  case "$INSTALL_DIR" in
    /*) ;;
    *)  echo "❌ DEVDESK_INSTALL_DIR 必须是绝对路径：$INSTALL_DIR" >&2; exit 1 ;;
  esac
  echo "── 安装（重组 .app → 补 assets → 覆盖 ${INSTALL_DIR}）──"

  file_sha256() { shasum -a 256 "$1" 2>/dev/null | awk '{print $1}' || true; }
  file_stamp()  { stat -f '%Sm  %z bytes' -t '%Y-%m-%d %H:%M:%S' "$1" 2>/dev/null; }
  # 防陈旧断言：$1（本次构建产物）与 $2（待验物）必须**字节一致**；不一致即硬失败，打印
  # 两边 mtime/sha256 后 exit 1（不静默通过、也不降级成警告）
  assert_fresh_binary() {
    local expect="$1" actual="$2" label="$3" sha_exp sha_act
    sha_exp="$(file_sha256 "$expect")"
    sha_act="$(file_sha256 "$actual")"
    if [ -z "$sha_exp" ] || [ "$sha_exp" != "$sha_act" ]; then
      echo "❌ 防陈旧断言失败（${label}）：二进制不是本次构建产物" >&2
      echo "   expect: $expect" >&2
      echo "           sha256=$sha_exp  mtime=$(file_stamp "$expect")" >&2
      echo "   actual: $actual" >&2
      echo "           sha256=$sha_act  mtime=$(file_stamp "$actual")" >&2
      echo "   → 硬失败：装上去/待装的必须是这次编出来的二进制，否则用户会在旧代码上验证新功能" >&2
      exit 1
    fi
    echo "✅ 防陈旧断言（${label}）：sha256 ${sha_exp:0:12}… 与本次构建产物一致"
  }

  # DEVDESK_SKIP_SIGN=1：本路径在 build-app.sh 之后还要补拷 assets，签名必须放到最后一次
  # 写入之后（下面的 ⑤）；这里先跳过，才能在签名前做「bundle 二进制 == 裸构建产物」断言。
  DEVDESK_BUILD_DIR="$BUILD_DIR_ABS" DEVDESK_SKIP_LSREGISTER=1 DEVDESK_SKIP_SIGN=1 \
    bash platform/macos/build-app.sh
  APP_DIR="$BUILD_DIR_ABS/DevDesk.app"
  MACOS_DIR="$APP_DIR/Contents/MacOS"
  if [ ! -x "$MACOS_DIR/DevDesk" ]; then
    echo "❌ .app 内没有可执行文件：$MACOS_DIR/DevDesk（build-app.sh 没跑成功？）" >&2
    exit 1
  fi

  if [ ! -d "$BUILD_DIR/assets" ]; then
    echo "❌ 找不到 $BUILD_DIR/assets（构建 DevDesk 目标时 POST_BUILD 会生成，缺了说明构建不完整）" >&2
    exit 1
  fi
  rm -rf "$MACOS_DIR/assets"
  cmake -E copy_directory "$BUILD_DIR/assets" "$MACOS_DIR/assets"
  if [ -z "$(ls -A "$MACOS_DIR/assets/shaders/shadertoy" 2>/dev/null)" ]; then
    echo "❌ 断言失败：$MACOS_DIR/assets/shaders/shadertoy 为空" >&2
    exit 1
  fi
  echo "✅ assets 就位（Contents/MacOS/assets）"

  APP_VERSION="$(sed -n 's/^CMAKE_PROJECT_VERSION:[A-Za-z]*=\(.*\)$/\1/p' "$BUILD_DIR/CMakeCache.txt" | head -1 | tr -d '\r')"
  if [ -z "$APP_VERSION" ]; then
    echo "❌ 无法从 $BUILD_DIR/CMakeCache.txt 读取 CMAKE_PROJECT_VERSION" >&2
    exit 1
  fi
  PLIST_VERSION="$(plutil -extract CFBundleShortVersionString raw "$APP_DIR/Contents/Info.plist" 2>/dev/null || true)"
  if [ "$PLIST_VERSION" != "$APP_VERSION" ]; then
    echo "❌ Info.plist 版本未刷新：bundle 里是 '$PLIST_VERSION'，本次构建是 '$APP_VERSION'" >&2
    echo "   （build-app.sh 的 plutil 步骤没生效？旧壳的第二个露馅点，与二进制同属交付物）" >&2
    exit 1
  fi
  echo "✅ 版本 ${APP_VERSION}（bundle Info.plist 与本次构建一致）"

  assert_fresh_binary "$BUILD_DIR/DevDesk" "$MACOS_DIR/DevDesk" "bundle 内二进制（签名前）"

  # ④b 非系统 dylib 收编（bug#239）：主二进制硬链 Homebrew openssl@3，未收编时
  # 没装 brew 的机器上 .app 启不来。此前本路径漏了这段——DMG 修好了、本机 --install
  # 装的仍是硬链版。必须在签名之前（install_name_tool 会让原签名失效）。
  bash scripts/bundle-macos-dylibs.sh "$APP_DIR"

  # ⑤ 签名（ad-hoc）：资源已全部就位（build-app.sh 组装 + 上面补拷 assets），签名是 bundle
  #    的最后一次写入。必须在 ditto 之前 —— 装到 /Applications 的副本才会带有效签名。
  #    不加 --deep / hardened runtime 的原因见 scripts/sign-macos-app.sh 头注释。
  bash scripts/sign-macos-app.sh "$APP_DIR"

  # ⑥ 覆盖安装（整包替换）。ditto 是 macOS 原生的 bundle 拷贝（比 cp -R 更忠实于 bundle 结构）
  # 运行中的实例**只警告不杀**：本脚本按规则严禁按进程名杀（会杀掉用户 / 别的 agent 的实例），
  # 按路径杀也只覆盖本 build 目录的产物；这里命中说明用户自己开着 /Applications 的实例，
  # 杀掉会丢他未保存的内容 —— 提示他自己退出重启。
  if pgrep -f "$INSTALL_DIR/Contents/MacOS/DevDesk" >/dev/null 2>&1; then
    echo "⚠ DevDesk 正从 $INSTALL_DIR 运行：覆盖安装不会替换那个已在运行的进程，" >&2
    echo "  需自行退出后重新打开才会用到新二进制（脚本不杀进程）" >&2
  fi
  rm -rf "$INSTALL_DIR"
  ditto "$APP_DIR" "$INSTALL_DIR"
  if [ ! -x "$INSTALL_DIR/Contents/MacOS/DevDesk" ]; then
    echo "❌ 安装后 $INSTALL_DIR/Contents/MacOS/DevDesk 不存在或不可执行" >&2
    exit 1
  fi

  # 签名会改写 Mach-O 的嵌入签名（CodeDirectory 含资源封条），bundle 内二进制不再与裸
  # build/DevDesk 逐字节相同 —— 这是签名的必然结果，不是陈旧。断言 A 已在签名前证明 bundle
  # 来自本次构建；这里改为验证装到 /Applications 的副本与刚签名的 bundle 逐字节一致。
  assert_fresh_binary "$MACOS_DIR/DevDesk" "$INSTALL_DIR/Contents/MacOS/DevDesk" "已安装二进制（签名后）"

  if ! codesign --verify --strict --verbose=4 "$INSTALL_DIR"; then
    echo "❌ 已安装副本签名校验失败：$INSTALL_DIR" >&2
    echo "   ditto 应保留 bundle 内容与签名；失败说明安装副本不完整，不要启动它。" >&2
    exit 1
  fi
  echo "✅ 已安装副本签名有效"

  if [ ! -d "$INSTALL_DIR/Contents/MacOS/assets" ]; then
    echo "❌ 安装后缺 $INSTALL_DIR/Contents/MacOS/assets（EUI-NEO 按「exe 旁」找资源，缺了会退化）" >&2
    exit 1
  fi
  # ⑧ 特征串后置验（可选，--verify-app-str）。sha 断言证明「装的是本次构建产物」，
  #    但证明不了「本次构建产物里确实包含某次修复」——构建吃了旧缓存 / 旧源时 sha 一致
  #    照样是旧代码。特征串 0 命中 = 装的包不含该特征 = 旧包，硬失败。
  #    grep -a 把二进制按文本扫；-c 无命中时打印 0 且退出码 1，`|| HITS=0` 兜退出码。
  if [ -n "$VERIFY_APP_STR" ]; then
    HITS="$(LC_ALL=C grep -a -c -- "$VERIFY_APP_STR" "$INSTALL_DIR/Contents/MacOS/DevDesk")" || HITS=0
    if [ "$HITS" -eq 0 ]; then
      echo "❌ 装的包不含特征串「${VERIFY_APP_STR}」（LC_ALL=C grep -a 命中 0 行）＝ 旧包/未含本次修复，不许当装好" >&2
      exit 1
    fi
    echo "✅ 特征串后置验：已装二进制命中 ${HITS} 行「${VERIFY_APP_STR}」"
  fi
  echo "✅ 已安装：${INSTALL_DIR}（版本 ${APP_VERSION}，二进制与 $BUILD_DIR/DevDesk 逐字节一致）"

  # ⑨ Dock 瓦片缓存刷新（池 bug353，2026-11-20 实证定案）：历次图标修复改对了文件，
  #    但 Dock 的图标瓦片缓存不随文件失效——Dock 栏一直显示旧图标；killall Dock 让
  #    Dock 自动重启并按新文件重 raster 瓦片，实测当次恢复（截图判读链见池 bug353
  #    detail）。失败不阻断装机退出码，只留一行日志。
  if killall Dock >/dev/null 2>&1; then
    echo "✅ Dock 已重启（图标瓦片缓存刷新，池 bug353）"
  else
    echo "⚠ killall Dock 未成功（Dock 未在跑？）——瓦片缓存未刷新；不阻断装机（池 bug353）" >&2
  fi
fi

# 4. 启动 app
if [ "$RUN_APP" = "1" ]; then
  echo "── 启动 ──"
  "$APP_BIN" >/dev/null 2>&1 &
  echo "✅ DevDesk 已启动（后台 PID $!）"
fi
