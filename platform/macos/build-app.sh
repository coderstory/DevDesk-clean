#!/usr/bin/env bash
# 组装 build/DevDesk.app：拷二进制 + assets + corta-exec，注入 Info.plist 版本与图标，签名（ad-hoc），
# 最后按需注册 LaunchServices。调用方：scripts/build-test-run.sh（bundle 维护 / --install）与
# scripts/package-macos.sh；两者都需要「组完再补资源再签」的重签机会，故提供两个开关：
#   DEVDESK_SKIP_SIGN=1        跳过签名（调用方补拷 assets 后自行 sign-macos-app.sh）
#   DEVDESK_SKIP_LSREGISTER=1  跳过 lsregister（打包流程不写用户 LaunchServices 库）
# DEVDESK_BUILD_DIR 覆盖构建目录（默认 <repo>/build），相对路径按仓库根解析。
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"

BUILD_DIR="${DEVDESK_BUILD_DIR:-$ROOT/build}"
case "$BUILD_DIR" in
  /*) : ;;
  *) BUILD_DIR="$ROOT/$BUILD_DIR" ;;
esac

# 版本号单一源 = CMakeCache.txt 的 CMAKE_PROJECT_VERSION（configure 期落盘）；
# 未 configure 过的树回退到 build 目录的 VERSION.build（x.y.z 计数文件）。
VERSION=""
if [ -f "$BUILD_DIR/CMakeCache.txt" ]; then
  VERSION="$(sed -n 's/^CMAKE_PROJECT_VERSION:[A-Za-z]*=\(.*\)$/\1/p' "$BUILD_DIR/CMakeCache.txt" | head -1 | tr -d '\r')"
fi
if [ -z "$VERSION" ] && [ -f "$BUILD_DIR/VERSION.build" ]; then
  VERSION="$(tr -d '[:space:]' < "$BUILD_DIR/VERSION.build")"
fi
if [ -z "$VERSION" ]; then
  echo "❌ 无法确定版本号：$BUILD_DIR/CMakeCache.txt 无 CMAKE_PROJECT_VERSION，且无 VERSION.build" >&2
  exit 1
fi

if [ ! -x "$BUILD_DIR/DevDesk" ]; then
  echo "❌ 找不到可执行文件：$BUILD_DIR/DevDesk（先构建 DevDesk 目标）" >&2
  exit 1
fi

APP_DIR="$BUILD_DIR/DevDesk.app"
CONTENTS_DIR="$APP_DIR/Contents"
MACOS_DIR="$CONTENTS_DIR/MacOS"
RESOURCES_DIR="$CONTENTS_DIR/Resources"

rm -rf "$APP_DIR"
mkdir -p "$MACOS_DIR" "$RESOURCES_DIR"

cp "$BUILD_DIR/DevDesk" "$MACOS_DIR/DevDesk"
chmod 755 "$MACOS_DIR/DevDesk"

# EUI-NEO 按「exe 旁」找资源，assets 必须放 Contents/MacOS/assets（不是 Resources/）。
if [ -d "$BUILD_DIR/assets" ]; then
  cp -R "$BUILD_DIR/assets" "$MACOS_DIR/assets"
fi

# 终端执行器由宿主动态寻址「宿主二进制同级」；生成物缺失只警告，不阻断开发期 bundle。
if [ -f "$BUILD_DIR/gen/corta/corta-exec" ]; then
  cp "$BUILD_DIR/gen/corta/corta-exec" "$MACOS_DIR/corta-exec"
  chmod 755 "$MACOS_DIR/corta-exec"
else
  echo "⚠ 缺 $BUILD_DIR/gen/corta/corta-exec，bundle 未携带 corta-exec" >&2
fi

cp "$SCRIPT_DIR/Info.plist" "$CONTENTS_DIR/Info.plist"
plutil -replace CFBundleVersion -string "$VERSION" "$CONTENTS_DIR/Info.plist"
plutil -replace CFBundleShortVersionString -string "$VERSION" "$CONTENTS_DIR/Info.plist"

# 图标：icon.png → 标准 iconset 多尺寸 → icns。sips/iconutil 缺失或转换失败只警告，
# 图标属观感不是运行依赖。
ICON_SRC="$BUILD_DIR/assets/icon.png"
ICONSET="$RESOURCES_DIR/AppIcon.iconset"
if [ -f "$ICON_SRC" ] && command -v sips >/dev/null 2>&1 && command -v iconutil >/dev/null 2>&1; then
  rm -rf "$ICONSET"
  mkdir -p "$ICONSET"
  icon_ok=1
  icon_gen() {
    sips -z "$1" "$1" "$ICON_SRC" --out "$ICONSET/$2" >/dev/null 2>&1 || icon_ok=0
  }
  icon_gen 16   icon_16x16.png
  icon_gen 32   icon_16x16@2x.png
  icon_gen 32   icon_32x32.png
  icon_gen 64   icon_32x32@2x.png
  icon_gen 128  icon_128x128.png
  icon_gen 256  icon_128x128@2x.png
  icon_gen 256  icon_256x256.png
  icon_gen 512  icon_256x256@2x.png
  icon_gen 512  icon_512x512.png
  icon_gen 1024 icon_512x512@2x.png
  if [ "$icon_ok" = "1" ] && iconutil -c icns "$ICONSET" -o "$RESOURCES_DIR/AppIcon.icns" >/dev/null 2>&1; then
    echo "✅ 图标已生成（Contents/Resources/AppIcon.icns）"
  else
    echo "⚠ 图标生成失败，bundle 将使用系统默认图标" >&2
  fi
  rm -rf "$ICONSET"
else
  echo "⚠ 跳过图标（缺 $ICON_SRC 或 sips/iconutil）" >&2
fi

# 签名必须在本脚本最后一次写入之后；调用方若要补拷资源，置 DEVDESK_SKIP_SIGN=1 自行重签。
SIGN_STATUS="已跳过（DEVDESK_SKIP_SIGN=1）"
if [ "${DEVDESK_SKIP_SIGN:-0}" != "1" ]; then
  bash "$ROOT/scripts/sign-macos-app.sh" "$APP_DIR"
  SIGN_STATUS="ad-hoc 已签名"
fi

LSREGISTER_STATUS="已跳过（DEVDESK_SKIP_LSREGISTER=1）"
if [ "${DEVDESK_SKIP_LSREGISTER:-0}" != "1" ]; then
  LSREGISTER_BIN="/System/Library/Frameworks/CoreServices.framework/Versions/A/Frameworks/LaunchServices.framework/Versions/A/Support/lsregister"
  if [ ! -x "$LSREGISTER_BIN" ]; then
    LSREGISTER_BIN="/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister"
  fi
  if [ ! -x "$LSREGISTER_BIN" ]; then
    echo "❌ 找不到 lsregister（无法注册 LaunchServices；可置 DEVDESK_SKIP_LSREGISTER=1 跳过）" >&2
    exit 1
  fi
  "$LSREGISTER_BIN" -f "$APP_DIR"
  LSREGISTER_STATUS="已注册"
fi

echo "✅ App bundle: $APP_DIR"
echo "   版本: $VERSION / 签名: $SIGN_STATUS / LaunchServices: $LSREGISTER_STATUS"
