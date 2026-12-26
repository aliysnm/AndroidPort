#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TAG="${1:-android-4.4.4_r2.0.1}"
SRC="$ROOT/src"
mkdir -p "$SRC" "$ROOT/downloads" "$ROOT/image/system"

REPOS=(
  "dalvik|platform/dalvik|"
  "libnativehelper|platform/libnativehelper|"
  "system-core|platform/system/core|"
  "libcore|platform/libcore|"
  "bionic|platform/bionic|libc/kernel,libc/tzcode,libc/upstream-dlmalloc"
  "frameworks-base|platform/frameworks/base|cmds/app_process,cmds/system_server,core/java/android/os,core/jni,data/sounds,include,libs/androidfw,native/include,services"
  "frameworks-native|platform/frameworks/native|cmds/dumpsys,cmds/installd,cmds/service,cmds/servicemanager,include,libs/binder,libs/gui,libs/input,libs/ui,opengl/include,services/sensorservice,services/surfaceflinger"
  "libhardware|platform/hardware/libhardware|"
  "LatinIME|platform/packages/inputmethods/LatinIME|"
  "expat|platform/external/expat|"
  "fdlibm|platform/external/fdlibm|"
  "freetype|platform/external/freetype|"
  "giflib|platform/external/giflib|"
  "harfbuzz|platform/external/harfbuzz|"
  "harfbuzz_ng|platform/external/harfbuzz_ng|"
  "icu4c|platform/external/icu4c|"
  "jpeg|platform/external/jpeg|"
  "libpng|platform/external/libpng|"
  "openssl|platform/external/openssl|"
  "safe-iop|platform/external/safe-iop|"
  "sdk|platform/sdk|emulator/opengl"
  "skia|platform/external/skia|"
  "sqlite|platform/external/sqlite|"
  "tremolo|platform/external/tremolo|"
  "webp|platform/external/webp|"
  "zlib|platform/external/zlib|"
)

for entry in "${REPOS[@]}"; do
  IFS='|' read -r name project paths <<< "$entry"
  folder="$SRC/$name"
  if [ -d "$folder/.git" ]; then
    continue
  fi
  rm -rf "$folder"
  if [ -n "$paths" ]; then
    git -c core.autocrlf=false clone --depth 1 --branch "$TAG" --filter=blob:none --sparse "https://android.googlesource.com/$project" "$folder"
    IFS=',' read -ra spaths <<< "$paths"
    git -C "$folder" sparse-checkout set "${spaths[@]}"
  else
    git -c core.autocrlf=false clone --depth 1 --branch "$TAG" "https://android.googlesource.com/$project" "$folder"
  fi
done

IMG_ZIP="$ROOT/downloads/x86-19_r06.zip"
if [ ! -f "$IMG_ZIP" ]; then
  curl -fL "https://dl.google.com/android/repository/sys-img/android/x86-19_r06.zip" -o "$IMG_ZIP"
fi

if [ ! -f "$ROOT/image/system/build.prop" ]; then
  mkdir -p "$ROOT/downloads/sysimg"
  unzip -qo "$IMG_ZIP" -d "$ROOT/downloads/sysimg"
  SYS_IMG="$(find "$ROOT/downloads/sysimg" -name system.img | head -n 1)"
  python3 -I "$ROOT/scripts/extract_ext4.py" "$SYS_IMG" "$ROOT/image/system"
fi

if [ -d "$SRC/frameworks-base/data/sounds/effects/ogg" ]; then
  mkdir -p "$ROOT/image/system/media/audio/ui"
  cp -n "$SRC/frameworks-base/data/sounds/effects/ogg/"*.ogg "$ROOT/image/system/media/audio/ui/" 2>/dev/null || true
fi
