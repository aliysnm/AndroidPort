# AndroidPort

Android 4.4.2 (KitKat) userland running on Windows as native 32-bit Windows programs. There is no emulator and no virtual machine: Dalvik, binder, the framework services, the compositor and the apps run as ordinary Windows processes.

The idea comes from Windroy (Android 4.0.3 built with MinGW). No Windroy code or files are used.

## What works

- `Android.exe` opens a tablet window with the stock launcher and stock apps.
- Mouse and keyboard input, sound, networking, keyboard suggestions.
- Android follows the window size: resize or maximize the window and it adapts without restarting. F11 toggles full screen.
- The stock "android" boot animation is shown while the system starts. A `bootanimation.zip` in the standard Android format, placed in `image\system\media` or `image\data\local`, replaces it.
- The screen is composed and presented with Direct3D 9.
- OpenGL ES 1.1 and 2.0 for apps, translated to the OpenGL driver of the PC by the translator from the Android emulator sources. Checked on Intel HD Graphics 4000 only.
- Quick settings panel.
- Power off, restart, safe mode and factory data reset started inside Android work (see "Power and reset").
- The battery indicator follows the Windows battery. A PC without a battery is shown as plugged in.
- Location (the Android GPS provider) comes from the Windows location service, so its accuracy is whatever Windows provides.
- APK installation: drop an APK on the window or run `Android.exe app.apk`. Apps must support Android 4.4 (API 19) or older.
- adb: `shell`, `install`, `uninstall`, `push`, `pull` and `logcat` work with the adb from the Android platform tools.
- Camera: preview, photos, video recording (480p by default, 720p selectable) and video playback.

## Known limitations

- Panorama mode is removed from the camera app.
- The normal Android interface is drawn on the CPU. Only apps that use OpenGL ES themselves use the graphics card.
- No OpenGL ES 3.0, and no OpenGL drawing into a `TextureView` or `SurfaceTexture`.
- OpenGL ES needs a working OpenGL driver; it may fail in virtual machines and remote desktop sessions.
- The video frame rate depends on free CPU time and drops well below 30 fps on a busy two-core machine.
- WebView does not work: the stock engine (libwebviewchromium.so) is a Linux library. The Browser app and web pages inside apps will not open.
- Only the preview has been checked with a real webcam; the microphone has not been tested.
- APKs that ship Linux native libraries (`.so`) do not run, which includes most large games.
- The adb shell is a small built-in shell, not the Android one: no scripting, and only the common commands.
- No `adb forward`, `adb screencap` or Java debugging from Android Studio.
- No real telephony (see "Virtual calls"), Bluetooth, sensors or Google Play services.
- The Java framework comes from the Android 4.4.2 system image, the native code from the 4.4.4 sources.
- A full build from a clean copy of this repository has been verified with the AOSP sources already fetched; the fetch script itself has not been re-run from scratch.

## Requirements

- Windows 10 or 11, about 8 GB of free disk space, 8 GB of RAM.
- Python 3.7 or newer (required by the build) and Git (to fetch the sources). A JDK is only needed for the test scripts. Ninja comes with WinLibs.
- WinLibs MinGW-w64 GCC 16.2.0 i686 (posix, dwarf, UCRT, r3), extracted to `tools\mingw32`.
  Archive `winlibs-i686-posix-dwarf-gcc-16.2.0-mingw-w64ucrt-14.0.0-r3.7z` from https://github.com/brechtsanders/winlibs_mingw/releases
  SHA-256 `e7579b167bce7f16358874133eac11dc369eb02f1735ec33695d4f5b0da77fda`

## Sources and system image

Third-party sources and images are not part of this repository. The exception is the public-domain IANA time zone database in `image/factory/misc/zoneinfo`, next to the default settings used on first boot.

1. AOSP sources: `powershell -ExecutionPolicy Bypass -File scripts\fetch_sources.ps1`
2. Stock system image (subject to the Android SDK license): https://dl.google.com/android/repository/sys-img/android/x86-19_r06.zip
   SHA-1 `2ac82153aae97f7eae4c5a0761224fe04321d03d`
3. Unzip it and extract `system.img`: `python -I scripts\extract_ext4.py <path to system.img> image\system`.
4. Optional stock sounds: `scripts\add_sounds.ps1`.

## Build and run

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build_all.ps1
```

```powershell
.\Android.exe
```

Close the Android window before building, because loaded DLL and jar files cannot be overwritten. User data lives in `image\data` and is created from `image\factory` on first run.

The camera build step adapts the stock camera app (panorama button removed, 480p default video quality). The untouched app is kept in `downloads\stock-apps`.

## Power and reset

- **Power off** in the power menu (hold `F12`) closes the Android window.
- **Safe mode** (long press "Power off") restarts Android with downloaded apps disabled. Restart again to leave it.
- **Factory data reset** (Settings, Backup & reset) deletes installed apps, app data, accounts and settings, then boots as on first run. Files in `image\storage\sdcard` are deleted only if "Erase SD card" is checked. Screen size and virtual modem settings are kept. It cannot be undone.
- `reboot`, `reboot -p` and `reboot recovery` work in the adb shell, as does `adb reboot`.

## Settings

Press `Ctrl+Shift+S` in the Android window, or run `Android.exe --settings`.

- **Modem:** turn the virtual modem on or off, and set the operator name, network code, network type, signal strength and how long outgoing calls ring before they are answered.
- **Calls:** ring Android from any number, or hang up.
- **ADB:** turn adb on or off, see and revoke allowed computers, and read the history of connections, commands and file transfers.
- **Shortcuts:** the keyboard and mouse shortcuts of the Android window.
- **About:** credits.

Modem settings are stored in `image\data\modem.conf`, the adb history in `image\data\misc\adb\history.log`.

## adb

Start Android, then connect with the adb from the Android platform tools:

```powershell
adb connect 127.0.0.1:5555
```

The first connection from a computer opens a window that asks whether to allow debugging. Accepted keys are stored in `image\data\misc\adb\adb_keys`; remove them in the settings window or delete that file to forget them.

`adbd` listens on `127.0.0.1` only. Set `ADBD_PORT` to use another port, or create an empty file `image\data\misc\adb\disabled` to turn adb off.

The shell shows the Android folders only and can write to `/data`, `/cache`, `/storage` and `/mnt`.

## Virtual calls

A built-in virtual modem lets the stock phone app work without any hardware. With Android running:

```
Android.exe --call 05550000000
Android.exe --hangup
```

`--call` makes Android ring as if that number were calling. Calls placed from the dialer connect after a few seconds. No real call is made, and calls carry no audio.

## Options

- `build_owner.txt` (optional, one line): the owner part of the build number, shown as `owner@model`. The model number is read from the PC. The same build number is used for the system app versions, the build fingerprint, the kernel line and the baseband version.
- `ANDROIDPORT_FAKE_CAMERA=1`: use a generated test picture instead of a webcam.
- `ANDROIDPORT_FAKE_LOCATION=1`: report a fixed test position.
- `ANDROIDPORT_FAKE_BATTERY=42`: report a discharging battery at the given level.

## Licensing

The program icon is the Android robot, taken from the system image when the project is built. The Android robot is reproduced or modified from work created and shared by Google and used according to terms described in the Creative Commons 3.0 Attribution License. Android is a trademark of Google LLC. This project is not affiliated with or endorsed by Google.

AOSP components keep their own licenses (mostly Apache 2.0). The code written for this project is licensed under the Apache License 2.0 (`LICENSE`). If you redistribute it, keep the `NOTICE` file, which credits aliysnm.
