#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DO_DEPS=0
DO_FETCH=1
DO_BUILD=1
DO_APPIMAGE=1
BUILD_ARGS=()

for arg in "$@"; do
  case "$arg" in
    --deps) DO_DEPS=1 ;;
    --skip-fetch) DO_FETCH=0 ;;
    --fetch-only) DO_BUILD=0; DO_APPIMAGE=0 ;;
    --no-appimage) DO_APPIMAGE=0 ;;
    --appimage-only) DO_FETCH=0; DO_BUILD=0 ;;
    -h|--help)
      echo "Usage: ./build-linux.sh [--deps] [--skip-fetch] [--fetch-only] [--no-appimage] [--appimage-only] [steps...]"
      exit 0
      ;;
    *) BUILD_ARGS+=("$arg") ;;
  esac
done

if [ "$DO_DEPS" = "1" ]; then
  bash "$ROOT/linux_build/setup_deps.sh"
fi

if [ "$DO_FETCH" = "1" ]; then
  bash "$ROOT/linux_build/fetch_sources.sh"
fi

if [ "$DO_BUILD" = "1" ]; then
  if [ "${#BUILD_ARGS[@]}" -gt 0 ]; then
    python3 "$ROOT/linux_build/build_all.py" "${BUILD_ARGS[@]}"
  else
    python3 "$ROOT/linux_build/build_all.py"
  fi
fi

if [ "$DO_APPIMAGE" = "1" ]; then
  bash "$ROOT/linux_build/make_appimage.sh"
fi
