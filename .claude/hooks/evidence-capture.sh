#!/bin/sh
# devflow 项目适配 wrapper（0.38.14 起自包含）：采集逻辑内嵌，零插件源码/缓存路径依赖
# setup 时填充：EVIDENCE_ROOT = 归档根目录；重跑 setup 幂等刷新本副本（逻辑以插件 scripts/evidence-capture.sh 为准）
export EVIDENCE_ROOT="$(git rev-parse --show-toplevel 2>/dev/null || pwd)"
set -e
slug="${1:?用法: evidence-capture.sh <slug> [--shot] [-- <命令>]}"
case "$slug" in *[!A-Za-z0-9_-]*) echo "slug 仅允许 [A-Za-z0-9_-]：$slug" >&2; exit 1;; esac
shift
shot=0
has_cmd=0
if [ "${1:-}" = "--shot" ]; then shot=1; shift; fi
if [ "${1:-}" = "--" ]; then shift; has_cmd=1; fi
root="${EVIDENCE_ROOT:-$(git rev-parse --show-toplevel 2>/dev/null || pwd)}"
dir="$root/evidence/$(date +%Y%m%d)-$slug"
mkdir -p "$dir"
{
  echo "slug: $slug"
  echo "date: $(date '+%Y-%m-%d %H:%M:%S')"
  echo "cwd:  $(pwd)"
  if [ "$has_cmd" = 1 ]; then
    printf 'cmd:  '; printf '%s ' "$@"; echo
    # need#168：argv 逐参单引号还原形态（POSIX 三 shell 一致；%q 在 dash 不支持且 bash/zsh 输出不同源）
    printf 'argv:'
    for a in "$@"; do printf " '%s'" "$(printf '%s' "$a" | sed "s/'/'\\\\''/g")"; done
    echo
  else echo "cmd:  <无>"; fi
} > "$dir/meta.txt"
if [ "$has_cmd" = 1 ] && [ $# -gt 0 ]; then
  rc=0
  if "$@" > "$dir/output.log" 2>&1; then
    rc=0
  else
    rc=$?
    echo "[warn] 命令退出码非 0，完整输出见本文件" >> "$dir/output.log"
  fi
  # need#168：rc 成败都落（此前只在失败时留 warn，成功无 rc 行→证据无法直接佐证「期望退出码」）
  echo "rc:   $rc" >> "$dir/meta.txt"
fi
if [ "$shot" = "1" ] && command -v screencapture >/dev/null 2>&1; then
  screencapture -x "$dir/shot-$(date +%H%M%S).png"
fi
# need#262 P1-6：证据可信——被采集命令失败时透传退出码（与 scripts/evidence-capture.sh 同源；
# 本文件为 setup 安装件自包含内嵌模板，修改须与 scripts 侧同步）
exit "${rc:-0}"
