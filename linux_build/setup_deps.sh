#!/usr/bin/env bash
set -euo pipefail

SUDO=""
if [ "$(id -u)" -ne 0 ]; then
  SUDO="sudo"
fi

if command -v apt-get >/dev/null 2>&1; then
  $SUDO dpkg --add-architecture i386
  $SUDO apt-get update
  $SUDO apt-get install -y \
    git curl unzip python3 ninja-build pkg-config patchelf binutils \
    gcc g++ gcc-multilib g++-multilib libc6-dev-i386 \
    libgtk-3-dev libssl-dev libsdl2-dev libpng-dev libjpeg-dev zlib1g-dev \
    libgl-dev libx11-dev libavformat-dev libavcodec-dev libswscale-dev \
    libswresample-dev libavutil-dev
  I386_PKGS=(
    libsdl2-2.0-0:i386 zlib1g:i386 libgl1:i386 libgl1-mesa-dri:i386
    libx11-6:i386 libpulse0:i386
  )
  for pat in 'libpng16-*' 'libjpeg-turbo8' 'libjpeg62-turbo' 'libavformat[0-9]*' 'libavcodec[0-9]*' 'libswscale[0-9]*' 'libswresample[0-9]*' 'libavutil[0-9]*'; do
    for pkg in $(dpkg-query -W -f='${Status}\t${Package}\n' "$pat" 2>/dev/null | awk '$1=="install" && $2=="ok" && $3=="installed" {sub(/:.*/, "", $4); print $4}' | sort -u); do
      case "$pkg" in
        *-dev|*-doc|*-dbg|*-extra*) continue ;;
      esac
      if apt-cache show "${pkg}:i386" >/dev/null 2>&1; then
        I386_PKGS+=("${pkg}:i386")
      fi
    done
  done
  $SUDO apt-get install -y "${I386_PKGS[@]}"
elif command -v dnf >/dev/null 2>&1; then
  $SUDO dnf install -y \
    git curl unzip python3 ninja-build pkgconf-pkg-config patchelf binutils \
    gcc gcc-c++ glibc-devel.i686 libstdc++-devel.i686 libgcc.i686 \
    gtk3-devel openssl-devel SDL2-devel SDL2.i686 \
    libpng-devel libpng.i686 libjpeg-turbo-devel libjpeg-turbo.i686 \
    zlib-ng-compat-devel zlib-ng-compat.i686 \
    mesa-libGL-devel mesa-libGL.i686 mesa-dri-drivers.i686 \
    libX11-devel libX11.i686 pulseaudio-libs.i686
  if dnf info ffmpeg-devel >/dev/null 2>&1; then
    $SUDO dnf install -y ffmpeg-devel ffmpeg-libs.i686
  else
    $SUDO dnf install -y \
      libavformat-free-devel libavcodec-free-devel libswscale-free-devel \
      libswresample-free-devel libavutil-free-devel \
      libavformat-free.i686 libavcodec-free.i686 libswscale-free.i686 \
      libswresample-free.i686 libavutil-free.i686
  fi
elif command -v pacman >/dev/null 2>&1; then
  $SUDO pacman -S --needed --noconfirm \
    git curl unzip python ninja pkgconf patchelf base-devel \
    lib32-glibc lib32-gcc-libs gtk3 openssl \
    sdl2 lib32-sdl2 libpng lib32-libpng libjpeg-turbo lib32-libjpeg-turbo \
    zlib lib32-zlib mesa lib32-mesa libx11 lib32-libx11 lib32-libpulse \
    ffmpeg
  if pacman -Si lib32-ffmpeg >/dev/null 2>&1; then
    $SUDO pacman -S --needed --noconfirm lib32-ffmpeg
  else
    echo "Warning: lib32-ffmpeg was not found in enabled repositories; install 32-bit FFmpeg libraries (e.g. from AUR) before building." >&2
  fi
else
  echo "Unsupported package manager. Install 32-bit C/C++ multilib toolchain, ninja, patchelf, GTK3, OpenSSL, SDL2, PNG, JPEG, zlib, GL, X11, PulseAudio, and 32-bit FFmpeg libraries manually." >&2
  exit 1
fi
