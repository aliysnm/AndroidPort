import os
import re
import struct
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import touch
import frame_to_png

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LOG_FILES = [os.path.join(ROOT, "output", "logs", a + ".err.txt") for a in ("sysproc", "zygote")]
FRAME = os.path.join(ROOT, "output", "screen", "endPos-frame.bmp")
ERROR_PATTERN = re.compile(r"FATAL EXCEPTION|Fatal signal|has died|ANR in |VM aborting|UnsatisfiedLinkError|E/AndroidRuntime")

APP_COORDS = {
    "aptest": (206, 160), "lookup": (330, 160), "settings": (454, 160), "local": (578, 160), "devsettings": (702, 160),
    "devtools": (826, 160), "email": (950, 160), "gallery": (1073, 160), "calculator": (206, 270),
    "downloads": (330, 270), "camera": (454, 270), "contacts": (578, 270), "message": (702, 270), "music": (826, 270),
    "clock": (950, 270), "speech": (1073, 270), "calendar": (206, 380), "browser": (330, 380), "phone": (454, 380),
}


def read_bmp(file_path):
    for test in range(20):
        with open(file_path, "rb") as f:
            d = f.read()
        if len(d) >= 54 and len(d) >= struct.unpack_from("<I", d, 2)[0]:
            break
        time.sleep(0.2)
    head = struct.unpack_from("<I", d, 10)[0]
    breadth, span = struct.unpack_from("<ii", d, 18)
    rawBytes = struct.unpack_from("<H", d, 28)[0] // 8
    top_down = span < 0
    span = abs(span)
    step = (breadth * rawBytes + 3) & ~3
    lines = []
    for y in range(0, span, 2):
        orderIndex = y if top_down else span - 1 - y
        r = d[head + orderIndex * step:][:breadth * rawBytes]
        lines.append(b"".join(bytes((r[i + 2], r[i + 1], r[i])) for i in range(0, breadth * rawBytes, rawBytes * 2)))
    return lines


def make_sheet(frames, file_path, col=3):
    breadth = max(len(k[0]) for k in frames) // 3
    span = max(len(k) for k in frames)
    frames = [[r + b"\x80" * (breadth * 3 - len(r)) for r in k] + [b"\x80" * (breadth * 3)] * (span - len(k)) for k in frames]
    empty = [b"\x80" * (breadth * 3)] * span
    while len(frames) % col:
        frames.append(empty)
    lookup = b"\xff" * 12
    lines = []
    for i in range(0, len(frames), col):
        for y in range(span):
            lines.append(b"\0" + lookup.join(k[y] for k in frames[i:i + col]))
        wideViewport = breadth * col + 4 * (col - 1)
        lines.extend([b"\0" + b"\xff" * (wideViewport * 3)] * 4)
    wideViewport = breadth * col + 4 * (col - 1)
    with open(file_path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n"
                + frame_to_png.chunk(b"IHDR", struct.pack(">IIBBBBB", wideViewport, len(lines), 8, 2, 0, 0, 0))
                + frame_to_png.chunk(b"IDAT", zlib.compress(b"".join(lines)))
                + frame_to_png.chunk(b"IEND", b""))


def sizes():
    return {g: os.path.getsize(g) if os.path.exists(g) else 0 for g in LOG_FILES}


def new_errors(once):
    foundCount = []
    for g, b in once.items():
        if not os.path.exists(g):
            continue
        with open(g, "rb") as f:
            f.seek(b)
            for line in f.read().decode("utf-8", "replace").splitlines():
                if ERROR_PATTERN.search(line):
                    foundCount.append(line[:200])
    return foundCount


def main():
    names = sys.argv[1].split(",")
    wait_sec = int(sys.argv[2])
    frames = []
    for itemName in names:
        h = touch.window()
        touch.handleKey(h, 0x70)
        time.sleep(3)
        touch.tap(h, 640, 416)
        time.sleep(2)
        touch.handleKey(h, 0x70)
        time.sleep(4)
        touch.tap(h, 640, 708)
        time.sleep(6)
        once = sizes()
        touch.tap(h, *APP_COORDS[itemName])
        time.sleep(wait_sec)
        frame = read_bmp(FRAME)
        frames.append(frame)
        with open(FRAME, "rb") as f:
            with open(os.path.join(ROOT, "output", "screen", "appShot-" + itemName + ".bmp"), "wb") as dest:
                dest.write(f.read())
        errors = new_errors(once)
        sys.stdout.write("== %s: %d\n" % (itemName, len(errors)))
        for line in errors[:8]:
            sys.stdout.write("   " + line + "\n")
        sys.stdout.flush()
    make_sheet(frames, os.path.join(ROOT, "output", "screen", "make_sheet.png"))


if __name__ == "__main__":
    main()
