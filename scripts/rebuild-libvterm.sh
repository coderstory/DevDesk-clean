#!/usr/bin/env bash
# 重制 third_party/libvterm-bin/ 的两个静态档案（need#561 B9 起 libvterm 不再是 submodule）。
#
# 用法：bash scripts/rebuild-libvterm.sh [--verify]
#   --verify  只比对仓内产物与重新构建结果的 sha256，不写回（CI / 换机自检用）
#
# 产物：
#   lib/macos-arm64/libvterm.a   ← 本机 clang（AppleClang）
#   lib/windows-x64/libvterm.a   ← x86_64-w64-mingw32-gcc（brew install mingw-w64）
#
# 为什么带 -g：崩溃栈要能回溯 libvterm 源码行（原 CMake 目标同口径）。
# Windows 侧显式 -mcrtdll=msvcrt：CI/MSYS2 MinGW64 的默认 CRT 是 msvcrt，本机 brew
# mingw-w64 默认 UCRT — 不锁定会在两端产生不同的 snprintf 语义。
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
UPSTREAM=https://github.com/neovim/libvterm
PIN=934bc2fbf21800ac3458a499df8820ca5fb45fd3
BIN="$ROOT/third_party/libvterm-bin"
SRCS=(encoding keyboard mouse parser pen screen state unicode vterm)
VERIFY=0
[ "${1:-}" = "--verify" ] && VERIFY=1

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

echo "== 取上游 $UPSTREAM @ $PIN"
git clone -q "$UPSTREAM" "$TMP/src"
git -C "$TMP/src" checkout -q "$PIN"

# 在 $TMP/src 内以相对路径编译，且 -fdebug-prefix-map 抹掉临时目录：DWARF 里的
# 编译目录会随 mktemp 变化，不抹则同一源码换台机器编出的字节不同、sha256 比对失效。
# 归档成员时间戳同理要归零：GNU ar 用 D 修饰符，Apple ar 只认 ZERO_AR_DATE 环境变量
# （其 -T 不归零时间戳，实测两次构建 sha256 仍不同）。
build() { # $1=cc $2=ar $3=outdir $4=额外 flag（交叉编译用）
    local cc=$1 ar=$2 out=$3; shift 3
    local objs=() f
    mkdir -p "$out"
    (
        cd "$TMP/src"
        for f in "${SRCS[@]}"; do
            "$cc" -c -O2 -g -Iinclude -std=c99 -Wall -Wpedantic \
                -fdebug-prefix-map="$TMP/src"=. "$@" "src/$f.c" -o "$out/$f.o"
        done
    )
    for f in "${SRCS[@]}"; do objs+=("$out/$f.o"); done
    case "$(basename "$ar")" in
        # GNU ar（mingw / MSYS2）
        *mingw32-ar|gcc-ar) "$ar" rcsD "$out/libvterm.a" "${objs[@]}" ;;
        *) ZERO_AR_DATE=1 "$ar" rcs "$out/libvterm.a" "${objs[@]}" ;;
    esac
}

echo "== macOS arm64"
build cc ar "$TMP/mac"
echo "== Windows x64"
command -v x86_64-w64-mingw32-gcc >/dev/null || {
    echo "缺 x86_64-w64-mingw32-gcc（brew install mingw-w64）" >&2; exit 2; }
build x86_64-w64-mingw32-gcc x86_64-w64-mingw32-ar "$TMP/win" -mcrtdll=msvcrt

check() { # $1=built $2=shipped
    local a b
    a=$(shasum -a 256 "$1" | cut -d' ' -f1)
    b=$(shasum -a 256 "$2" | cut -d' ' -f1)
    if [ "$a" = "$b" ]; then echo "  ✅ $(basename "$2") sha256 一致（$a）"; return 0; fi
    echo "  ❌ $(basename "$2") 不一致：仓内 $b / 重制 $a" >&2; return 1
}

if [ "$VERIFY" = 1 ]; then
    check "$TMP/mac/libvterm.a" "$BIN/lib/macos-arm64/libvterm.a"
    check "$TMP/win/libvterm.a" "$BIN/lib/windows-x64/libvterm.a"
    exit 0
fi

cp "$TMP/src/include/vterm.h" "$TMP/src/include/vterm_keycodes.h" "$BIN/include/"
cp "$TMP/src/LICENSE" "$BIN/LICENSE"
cp "$TMP/mac/libvterm.a" "$BIN/lib/macos-arm64/libvterm.a"
cp "$TMP/win/libvterm.a" "$BIN/lib/windows-x64/libvterm.a"
echo "== 写回完成"
shasum -a 256 "$BIN"/lib/*/libvterm.a
