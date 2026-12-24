import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import touch


ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LOG = os.path.join(ROOT, "output", "logs", "sysproc.err.txt")
SHOTS = os.path.join(ROOT, "output", "screen")
PHOTOS = os.path.join(ROOT, "image", "storage", "sdcard", "DCIM", "Camera")

CAMERA_ICON = (129, 480)
SHUTTER = (1187, 374)
VIDEO_MODE = (1141, 712)
PHOTO_MODE = (1070, 712)
THUMBNAIL = (1190, 80)
PANORAMA_MODE = (1212, 712)


def log_text():
    with open(LOG, encoding="utf-8", errors="replace") as handle:
        return handle.read()


def wait_log(marker, limit, since):
    end = time.time() + limit
    while time.time() < end:
        if os.path.exists(LOG) and os.path.getmtime(LOG) > since and marker in log_text():
            return True
        time.sleep(2)
    return False


def shot(name):
    subprocess.run([sys.executable, "-I", os.path.join(ROOT, "scripts", "frame_to_png.py"),
                    os.path.join(SHOTS, "endPos-frame.bmp"), os.path.join(SHOTS, name + ".png")], check=False)


def click(point, pause):
    touch.tap(touch.window(), *point)
    time.sleep(pause)


def photos():
    return set(os.listdir(PHOTOS)) if os.path.isdir(PHOTOS) else set()


def main():
    environment = dict(os.environ, ANDROID_LOG_TAGS="*:i", SURFACE_HIDDEN="1",
                       SURFACE_FRAME=os.path.join(SHOTS, "endPos-frame.bmp"))
    if "--real" not in sys.argv:
        environment["ANDROIDPORT_FAKE_CAMERA"] = "1"
    started = time.time()
    process = subprocess.Popen([os.path.join(ROOT, "Android.exe")], env=environment)
    result = []
    try:
        if not wait_log("Displayed com.android.launcher", 300, started):
            result.append("launcher did not appear")
            return result
        time.sleep(12)
        before = photos()
        click(CAMERA_ICON, 15)
        shot("camera")
        click(SHUTTER, 10)
        shot("camera-after-photo")
        new = sorted(photos() - before)
        result.append("new photos: %d %s" % (len(new), [os.path.getsize(os.path.join(PHOTOS, n)) for n in new]))
        click(THUMBNAIL, 10)
        shot("camera-gallery")
        touch.handleKey(touch.window(), 0x1B)
        time.sleep(6)
        click(VIDEO_MODE, 9)
        shot("camera-video")
        click(SHUTTER, 6)
        shot("camera-record")
        click(PHOTO_MODE, 9)
        shot("camera-back")
        click(PANORAMA_MODE, 12)
        shot("camera-panorama")
        if "--keep-photos" not in sys.argv:
            for name in new:
                os.remove(os.path.join(PHOTOS, name))
        text = log_text()
        result.append("FATAL: %d" % text.count("FATAL EXCEPTION"))
        for line in text.splitlines():
            if "AndroidRuntime" in line and ("Exception" in line or "Process:" in line):
                result.append(line[:200])
    finally:
        process.kill()
    return result


if __name__ == "__main__":
    sys.stdout.write("\n".join(main()) + "\n")
