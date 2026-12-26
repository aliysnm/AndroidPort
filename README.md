# AndroidPort (Linux)

Android 4.4.2 (KitKat) userland running natively on Linux as 32-bit userland processes with 64-bit host tools. There is no emulator and no virtual machine: Dalvik, Binder (`binderd`), the framework services, SurfaceFlinger (`surfaced`), and Android apps run as ordinary Linux processes.

Linux version made by **gokayly**, ported from the original Windows [AndroidPort](https://github.com/aliysnm/AndroidPort) project by **aliysnm** (Apache License 2.0; see [LICENSE](LICENSE) and [NOTICE](NOTICE)).

## What works

- Launches a native Linux tablet window (SDL2) or standalone clickable `.AppImage` (`AndroidPort-Linux-x86_64.AppImage`) with the stock Android 4.4.2 launcher and apps.
- Mouse and keyboard input, PulseAudio / PipeWire audio, networking, and keyboard suggestions.
- Dynamic window resize and maximize without restarting; `F11` or `Alt+Enter` toggles full screen.
- Stock Android boot logo and boot animation (`bootanimation.zip` supported in `image/system/media` or `image/data/local`).
- OpenGL ES 1.1 and 2.0 translated to host OpenGL (GLX/Mesa, with bundled 32-bit Mesa fallback inside the AppImage for systems without 32-bit host OpenGL libraries).
- Unprivileged Linux IPC: Unix domain sockets, `memfd_create` / `shm_open` shared memory, `SCM_RIGHTS` descriptor passing, and `pidfd_open` binder death notifications (no root or kernel binder module required).
- Power off, restart, safe mode, and factory data reset from inside Android.
- Battery status read from `/sys/class/power_supply`.
- APK installation: drag and drop an `.apk` onto the window, or pass it on the command line.
- `adb` (`shell`, `install`, `uninstall`, `push`, `pull`, `logcat`) listening on `127.0.0.1:5555`.
- V4L2 webcam preview/photo capture and FFmpeg video playback/recording.
- Native GTK3 host Settings window (`Ctrl+Shift+S` or `--settings`) with virtual modem, virtual calls, ADB management, shortcuts, and credits.

## Known limitations

- Panorama mode is removed from the stock camera app.
- The normal Android UI is drawn on the CPU; OpenGL ES is used by apps that render with GLES directly.
- No OpenGL ES 3.0, and no OpenGL drawing into `TextureView` or `SurfaceTexture`.
- Stock WebView (`libwebviewchromium.so`) targets Android Bionic and is not supported.
- APKs shipping Android Bionic native libraries (`.so`) will not load.
- Requires an x86_64 Linux kernel with 32-bit IA32 emulation (`CONFIG_IA32_EMULATION=y`) and 32-bit glibc (`ld-linux.so.2`).
- No real telephony, Bluetooth, hardware sensors, or Google Play services.
- The Java framework comes from the Android 4.4.2 x86 system image; native code is built from AOSP 4.4.4 sources.

## Requirements (Building on a Linux PC)

- x86_64 Linux (tested on Ubuntu 24.04 and Fedora 45; scripts support Debian/Ubuntu, Fedora, and Arch Linux).
- About 10 GB of free disk space during build (AOSP sources + system image + build outputs) and 8 GB of RAM.
- 32-bit C/C++ multilib toolchain (`gcc -m32`, `g++ -m32`), `ninja`, `python3`, `git`, `curl`, `unzip`, `pkg-config`, `patchelf`, `binutils`.
- 64-bit development headers: GTK3, OpenSSL (`libcrypto`), SDL2, libpng, libjpeg, zlib, OpenGL, X11, FFmpeg (`libavformat`, `libavcodec`, `libswscale`, `libswresample`, `libavutil`).
- 32-bit runtime libraries: SDL2, libpng, libjpeg, zlib, OpenGL/Mesa DRI, X11, PulseAudio, and 32-bit FFmpeg libraries.

## Build and run

### 1. Install dependencies

```bash
chmod +x build-linux.sh linux_build/*.sh
./linux_build/setup_deps.sh
```

On Debian/Ubuntu, `setup_deps.sh` installs 64-bit `-dev` headers alongside 32-bit runtime libraries (`:i386`) to avoid multiarch `-dev` conflicts (such as `libsdl2-dev:i386` on Ubuntu 24.04). `linux_build/build_all.py` automatically creates local 32-bit linker symlinks and safe header symlinks inside `output/` without touching `/usr`.

### 2. Fetch sources, compile everything, and package the AppImage

```bash
./build-linux.sh
```

Useful build flags:
- `./build-linux.sh --deps`: install dependencies first, then fetch, build, and package.
- `./build-linux.sh --no-appimage`: build directly into `output/` without packaging an `.AppImage`.
- `./build-linux.sh --skip-fetch`: skip fetching if `src/` and `image/system` are already present.
- `./build-linux.sh --appimage-only`: repackage `output/AndroidPort-Linux-x86_64.AppImage` from an existing build.
- `python3 linux_build/build_all.py <step>`: rebuild a single component (`dexdump`, `dalvik`, `javacore`, `binder`, `skia`, `crypto`, `gui`, `camera`, `audio`, `gles`, `android`, `services`, `latinime`, `surface`, `daemons`, `host_tools`).

### 3. Run

Using the standalone AppImage (recommended — click it in your file manager or run from terminal):

```bash
./output/AndroidPort-Linux-x86_64.AppImage
```

Or run directly from the build tree without packaging:

```bash
./output/bin64/Android
```

When running as an AppImage, writable user data and logs are stored in `~/.local/share/AndroidPort` (overridable via `ANDROIDPORT_HOME`).

## Settings, ADB, and virtual calls

- **Settings window:** press `Ctrl+Shift+S` inside Android, or run:
  ```bash
  ./output/AndroidPort-Linux-x86_64.AppImage --settings
  ```
- **Install an APK:** drag and drop an `.apk` onto the window, or run:
  ```bash
  ./output/AndroidPort-Linux-x86_64.AppImage /path/to/app.apk
  ```
- **ADB:**
  ```bash
  adb connect 127.0.0.1:5555
  ```
- **Virtual calls:**
  ```bash
  ./output/AndroidPort-Linux-x86_64.AppImage --call 05550000000
  ./output/AndroidPort-Linux-x86_64.AppImage --hangup
  ```

## Shortcuts

- `Esc` or right click: Back
- `F1` or middle click: Home
- `F2`: Menu
- `F3`: Recent apps
- `F4`: Search
- `F9` / `F10`: Volume down / up
- `F11` or `Alt+Enter`: Full screen
- `F12`: Power button
- `Ctrl+Shift+S`: Host settings window

## Environment options

- `ANDROIDPORT_HOME`: custom directory for writable Android data and logs.
- `ANDROIDPORT_FAKE_CAMERA=1`: use a generated test frame instead of a V4L2 webcam.
- `ANDROIDPORT_FAKE_LOCATION=1`: report a fixed test location.
- `ANDROIDPORT_FAKE_BATTERY=42`: report a discharging battery at the given percentage.
- `ADBD_PORT`: override the default ADB TCP port (`5555`).

## Attribution and license

Original **AndroidPort** is Copyright 2026 **aliysnm** (<https://github.com/aliysnm/AndroidPort>) and licensed under the **Apache License, Version 2.0**.

Linux port by **gokayly**, distributed under the same **Apache License, Version 2.0**. All redistributions must retain [LICENSE](LICENSE) and [NOTICE](NOTICE) with credit to **aliysnm**.
