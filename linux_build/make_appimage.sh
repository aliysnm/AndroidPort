#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/output"
APPDIR="$OUT/AppDir"

rm -rf "$APPDIR"
mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/bin32" "$APPDIR/usr/lib32" "$APPDIR/usr/lib32_gl/dri" "$APPDIR/usr/share/androidport/image"

cp -a "$OUT/bin64/"* "$APPDIR/usr/bin/"
cp -a "$OUT/run/"* "$APPDIR/usr/bin32/"
cp -a "$ROOT/image/system" "$APPDIR/usr/share/androidport/image/"
cp -a "$ROOT/image/factory" "$APPDIR/usr/share/androidport/image/"
if [ -f "$ROOT/image/default.prop" ]; then
  cp -a "$ROOT/image/default.prop" "$APPDIR/usr/share/androidport/image/"
fi
if [ -f "$ROOT/LICENSE" ]; then
  cp -a "$ROOT/LICENSE" "$APPDIR/usr/share/androidport/"
fi
if [ -f "$ROOT/NOTICE" ]; then
  cp -a "$ROOT/NOTICE" "$APPDIR/usr/share/androidport/"
fi
if [ -f "$OUT/settings/android.png" ]; then
  cp -a "$OUT/settings/android.png" "$APPDIR/androidport.png"
fi

EXCLUDE_CORE='^(linux-gate\.so|ld-linux\.so|libc\.so|libm\.so|libdl\.so|libpthread\.so|librt\.so|libgcc_s\.so|libstdc\+\+\.so|libEGL\.so$)'
EXCLUDE_GL='^(libGL\.so|libGLX\.so|libGLdispatch\.so)'
LIB32_DIRS=(/usr/lib/i386-linux-gnu /lib/i386-linux-gnu /usr/lib32 /usr/lib /lib)

is_elf32() {
  readelf -h "$1" 2>/dev/null | grep -q 'Class:.*ELF32'
}

collect_deps() {
  local target="$1"
  local dest="$2"
  local skip_gl="$3"
  ldd "$target" 2>/dev/null | awk '/=> \// {print $3}' | while read -r lib; do
    local base
    base="$(basename "$lib")"
    if [[ "$base" =~ $EXCLUDE_CORE ]]; then
      continue
    fi
    if [ "$skip_gl" = "1" ] && [[ "$base" =~ $EXCLUDE_GL ]]; then
      continue
    fi
    if [ -f "$APPDIR/usr/bin32/$base" ] || [ -f "$APPDIR/usr/lib32/$base" ] || [ -f "$dest/$base" ]; then
      continue
    fi
    cp -L "$lib" "$dest/$base"
    collect_deps "$dest/$base" "$dest" "$skip_gl"
  done
}

for f in "$APPDIR/usr/bin32/"*; do
  if [ -f "$f" ]; then
    collect_deps "$f" "$APPDIR/usr/lib32" 1
  fi
done

for extra in libpulse-simple.so.0 libpulse.so.0 'libpulsecommon-*.so'; do
  for dir in "${LIB32_DIRS[@]}"; do
    for sub in "$dir" "$dir/pulseaudio"; do
      for p in $sub/$extra; do
        if [ -f "$p" ] && is_elf32 "$p"; then
          base="$(basename "$p")"
          if [ ! -f "$APPDIR/usr/lib32/$base" ]; then
            cp -L "$p" "$APPDIR/usr/lib32/$base"
            collect_deps "$APPDIR/usr/lib32/$base" "$APPDIR/usr/lib32" 1
          fi
        fi
      done
    done
  done
done

for gl in libGL.so.1 libGLX.so.0 libGLdispatch.so.0 libGLX_mesa.so.0; do
  for dir in "${LIB32_DIRS[@]}"; do
    p="$dir/$gl"
    if [ -f "$p" ] && is_elf32 "$p"; then
      base="$(basename "$p")"
      if [ ! -f "$APPDIR/usr/lib32_gl/$base" ]; then
        cp -L "$p" "$APPDIR/usr/lib32_gl/$base"
        collect_deps "$APPDIR/usr/lib32_gl/$base" "$APPDIR/usr/lib32_gl" 0
      fi
      break
    fi
  done
done
if [ -f "$APPDIR/usr/lib32_gl/libGLX_mesa.so.0" ]; then
  ln -sf libGLX_mesa.so.0 "$APPDIR/usr/lib32_gl/libGLX_indirect.so.0"
fi

for dir in "${LIB32_DIRS[@]}"; do
  dri="$dir/dri"
  if [ -d "$dri" ]; then
    if [ -f "$dri/libdril_dri.so" ] && is_elf32 "$dri/libdril_dri.so"; then
      cp -L "$dri/libdril_dri.so" "$APPDIR/usr/lib32_gl/dri/libdril_dri.so"
      collect_deps "$APPDIR/usr/lib32_gl/dri/libdril_dri.so" "$APPDIR/usr/lib32_gl" 0
      for drv in "$dri/"*_dri.so; do
        if [ -L "$drv" ]; then
          ln -sf libdril_dri.so "$APPDIR/usr/lib32_gl/dri/$(basename "$drv")"
        fi
      done
      break
    elif [ -f "$dri/swrast_dri.so" ] && is_elf32 "$dri/swrast_dri.so"; then
      for drv in swrast_dri.so kms_swrast_dri.so iris_dri.so radeonsi_dri.so crocus_dri.so nouveau_dri.so zink_dri.so vmwgfx_dri.so virtio_gpu_dri.so; do
        if [ -f "$dri/$drv" ] && is_elf32 "$dri/$drv"; then
          cp -L "$dri/$drv" "$APPDIR/usr/lib32_gl/dri/$drv"
          collect_deps "$APPDIR/usr/lib32_gl/dri/$drv" "$APPDIR/usr/lib32_gl" 0
        fi
      done
      break
    fi
  fi
done

if command -v patchelf >/dev/null 2>&1; then
  for f in "$APPDIR/usr/bin32/"*; do
    [ -f "$f" ] && chmod u+w "$f" && patchelf --force-rpath --set-rpath '$ORIGIN:$ORIGIN/../lib32' "$f" 2>/dev/null || true
  done
  for f in "$APPDIR/usr/lib32/"*.so*; do
    [ -f "$f" ] && [ ! -L "$f" ] && chmod u+w "$f" && patchelf --force-rpath --set-rpath '$ORIGIN' "$f" 2>/dev/null || true
  done
  for f in "$APPDIR/usr/lib32_gl/"*.so*; do
    [ -f "$f" ] && [ ! -L "$f" ] && chmod u+w "$f" && patchelf --force-rpath --set-rpath '$ORIGIN:$ORIGIN/../lib32' "$f" 2>/dev/null || true
  done
  for f in "$APPDIR/usr/lib32_gl/dri/"*.so; do
    [ -f "$f" ] && [ ! -L "$f" ] && chmod u+w "$f" && patchelf --force-rpath --set-rpath '$ORIGIN/..:$ORIGIN/../../lib32' "$f" 2>/dev/null || true
  done
fi

cat > "$APPDIR/AppRun" <<'EOF'
#!/usr/bin/env bash
HERE="$(dirname "$(readlink -f "$0")")"
export APPDIR="$HERE"
if [ -n "${DISPLAY:-}" ] && [ -z "${SDL_VIDEODRIVER:-}" ]; then
  export SDL_VIDEODRIVER=x11
fi
if [ ! -e /usr/lib/libGL.so.1 ] && [ ! -e /usr/lib32/libGL.so.1 ] && [ ! -e /usr/lib/i386-linux-gnu/libGL.so.1 ]; then
  export LD_LIBRARY_PATH="$HERE/usr/bin32:$HERE/usr/lib32_gl:/vendor/lib:/system/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
  export LIBGL_DRIVERS_PATH="$HERE/usr/lib32_gl/dri"
else
  export LD_LIBRARY_PATH="$HERE/usr/bin32:/vendor/lib:/system/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
exec "$HERE/usr/bin/Android" "$@"
EOF
chmod +x "$APPDIR/AppRun"

cat > "$APPDIR/androidport.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=AndroidPort
Comment=Android 4.4.2 userland for Linux (by gokayly)
Exec=Android
Icon=androidport
Categories=System;Emulator;
Terminal=false
EOF

TOOL="$OUT/appimagetool-x86_64.AppImage"
if [ ! -f "$TOOL" ]; then
  curl -fL "https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage" -o "$TOOL"
  chmod +x "$TOOL"
fi

APPIMAGE_EXTRACT_AND_RUN=1 ARCH=x86_64 "$TOOL" --mksquashfs-opt -Xcompression-level --mksquashfs-opt 3 "$APPDIR" "$OUT/AndroidPort-Linux-x86_64.AppImage"
chmod +x "$OUT/AndroidPort-Linux-x86_64.AppImage"
ls -lh "$OUT/AndroidPort-Linux-x86_64.AppImage"
