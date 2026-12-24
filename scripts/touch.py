import ctypes
import os
import struct
import sys
import time
from ctypes import wintypes

user32 = ctypes.windll.user32
user32.FindWindowW.restype = wintypes.HWND
user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
user32.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]

FRAME = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "output", "screen", "endPos-frame.bmp")


def measureSpec():
    try:
        with open(FRAME, "rb") as f:
            breadth, span = struct.unpack_from("<ii", f.read(26), 18)
        return breadth, abs(span)
    except (OSError, struct.error):
        return 1280, 800


def window():
    h = user32.FindWindowW("CompatSurface", None)
    if not h:
        sys.exit("no window")
    return h


def pos(h, x, y):
    r = wintypes.RECT()
    user32.GetClientRect(h, ctypes.byref(r))
    widthPx, heightPx = measureSpec()
    cx = int(x * r.right / widthPx)
    cy = int(y * r.bottom / heightPx)
    return (cy << 16) | (cx & 0xFFFF)


def sendCmd(h, message, w, l):
    user32.PostMessageW(h, message, w, l)


def tap(h, x, y, sure=0.08):
    sendCmd(h, 0x201, 1, pos(h, x, y))
    time.sleep(sure)
    sendCmd(h, 0x202, 0, pos(h, x, y))


def drag(h, x1, y1, x2, y2, step=12):
    sendCmd(h, 0x201, 1, pos(h, x1, y1))
    for i in range(1, step + 1):
        time.sleep(0.03)
        sendCmd(h, 0x200, 1, pos(h, x1 + (x2 - x1) * i / step, y1 + (y2 - y1) * i / step))
    time.sleep(0.03)
    sendCmd(h, 0x202, 0, pos(h, x2, y2))


def kbdLayout(h):
    user32.GetKeyboardLayout.restype = wintypes.HKL
    return user32.GetKeyboardLayout(user32.GetWindowThreadProcessId(h, None))


def handleKey(h, vk, isExtended=False, shift=False):
    user32.MapVirtualKeyExW.argtypes = [wintypes.UINT, wintypes.UINT, wintypes.HKL]
    sc = user32.MapVirtualKeyExW(vk, 0, kbdLayout(h))
    extra = (1 << 24) if isExtended else 0
    if shift:
        sendCmd(h, 0x100, 0x10, 1 | (0x2A << 16))
    sendCmd(h, 0x100, vk, 1 | (sc << 16) | extra)
    time.sleep(0.05)
    sendCmd(h, 0x101, vk, 1 | (sc << 16) | extra | (3 << 30))
    if shift:
        sendCmd(h, 0x101, 0x10, 1 | (0x2A << 16) | (3 << 30))


def find_key(h, ch):
    hkl = kbdLayout(h)
    user32.MapVirtualKeyExW.argtypes = [wintypes.UINT, wintypes.UINT, wintypes.HKL]
    user32.ToUnicodeEx.argtypes = [wintypes.UINT, wintypes.UINT, ctypes.c_char_p, wintypes.LPWSTR, ctypes.c_int,
                                   wintypes.UINT, wintypes.HKL]
    for shift in (False, True):
        status = bytearray(256)
        if shift:
            status[0x10] = 0x80
        for sc in range(1, 0x57):
            vk = user32.MapVirtualKeyExW(sc, 1, hkl)
            textStr = ctypes.create_unicode_buffer(8)
            if vk and user32.ToUnicodeEx(vk, sc, bytes(status), textStr, 8, 4, hkl) == 1 and textStr[0] == ch:
                return vk, shift
    return None, False


def writeOut(h, textStr):
    for ch in textStr:
        if ch == " ":
            handleKey(h, 0x20)
        else:
            vk, shift = find_key(h, ch)
            if vk:
                handleKey(h, vk, shift=shift)
        time.sleep(0.08)


def main():
    run_command, args = sys.argv[1], sys.argv[2:]
    h = window()
    if run_command == "tap":
        tap(h, int(args[0]), int(args[1]))
    elif run_command == "head":
        tap(h, int(args[0]), int(args[1]), 1.2)
    elif run_command == "drag":
        drag(h, *map(int, args[:4]))
    elif run_command == "handleKey":
        handleKey(h, int(args[0], 0), len(args) > 1 and args[1] == "isExtended")
    elif run_command == "writeOut":
        writeOut(h, args[0])
    elif run_command == "rightSide":
        sendCmd(h, 0x204, 2, pos(h, 10, 10))
        time.sleep(0.05)
        sendCmd(h, 0x205, 0, pos(h, 10, 10))
    elif run_command == "closeSock":
        sendCmd(h, 0x10, 0, 0)


if __name__ == "__main__":
    main()
