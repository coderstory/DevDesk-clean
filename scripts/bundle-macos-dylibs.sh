#!/bin/bash
# scripts/bundle-macos-dylibs.sh
# 把 .app 主二进制的非系统 dylib 依赖收进 Contents/MacOS 并改成 @loader_path
# （bug#239）。mac 侧 OpenSSL 走 Homebrew 动态库，未收编时主二进制硬链
# /opt/homebrew/opt/openssl@3/lib/libssl.3.dylib——用户机没装 brew openssl@3 时
# dyld 加载失败、.app 直接启不来。
#
# 单一实现：package-macos.sh（发 DMG）与 build-test-run.sh --install（本机装机）
# 共用本脚本。此前 --install 漏了这段，结果是「DMG 修好了、本机装的仍是硬链版」
# （2026-11-30 核查实证：/Applications 内无 dylib，otool 仍指 homebrew）。
#
# 用法：bash scripts/bundle-macos-dylibs.sh <app-dir>
# 退出码：0 = 已收编且无残留；1 = 缺主二进制 / 有 Homebrew 路径残留
#
# 顺序要求：必须在 codesign 之前调用（install_name_tool 会让原签名失效）。
set -euo pipefail

if [ $# -ne 1 ]; then
  echo "用法：bash scripts/bundle-macos-dylibs.sh <app-dir>" >&2
  exit 2
fi
APP_DIR="$1"
MACOS_DIR="$APP_DIR/Contents/MacOS"
MAIN_BIN="$MACOS_DIR/DevDesk"

if [ ! -f "$MAIN_BIN" ]; then
  echo "❌ 缺主二进制 $MAIN_BIN" >&2
  exit 1
fi

# 以主二进制为根做小 fixpoint：队列存「待扫描的源路径」，拷入后扫它自己的非系统
# 依赖。必须递归——只改主二进制的直接依赖会漏掉 libssl 里那条 Cellar 版本化路径
# （与 opt/ 软链是两个不同字符串，实测踩过）。
main_q=("$MAIN_BIN")
while [ "${#main_q[@]}" -gt 0 ]; do
  main_src="${main_q[0]}"; main_q=("${main_q[@]:1}")
  while IFS= read -r main_dep; do
    case "$main_dep" in /usr/lib/*|/System/*|@loader_path/*|@rpath/*|@executable_path/*) continue ;; esac
    main_base="$(basename "$main_dep")"
    main_dst="$MACOS_DIR/$main_base"
    # cp -L 解 Homebrew 软链拿实体；同一 dylib 经 Cellar/opt 两条路径重复入队时跳过重复拷贝
    if [ ! -f "$main_dst" ]; then
      cp -L "$main_dep" "$main_dst"
      install_name_tool -id "@loader_path/$main_base" "$main_dst"
      main_q+=("$main_dst")
    fi
    install_name_tool -change "$main_dep" "@loader_path/$main_base" "$main_src"
  done < <(otool -L "$main_src" | tail -n +2 | awk '{print $1}')
done

# 防残留断言：bundle 内主二进制/dylib 仍留 Homebrew 绝对路径 = 用户机 dyld 会炸
if otool -L "$MAIN_BIN" "$MACOS_DIR"/*.dylib 2>/dev/null | grep -E "/opt/homebrew|/usr/local/opt" >/dev/null; then
  echo "❌ 断言失败：主二进制或随包 dylib 仍有 Homebrew 绝对路径残留（bug239 回归）" >&2
  otool -L "$MAIN_BIN" "$MACOS_DIR"/*.dylib 2>/dev/null | grep -E "/opt/homebrew|/usr/local/opt" >&2
  exit 1
fi
echo "✅ 主二进制非系统依赖已随包收编（$(ls "$MACOS_DIR"/*.dylib 2>/dev/null | wc -l | tr -d ' ') 个 dylib 于 Contents/MacOS）"
