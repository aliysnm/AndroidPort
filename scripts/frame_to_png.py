import struct
import sys
import zlib


def chunk(kind, payload):
    return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload))


def main():
    srcRef, dest = sys.argv[1:3]
    with open(srcRef, "rb") as f:
        d = f.read()
    head = struct.unpack_from("<I", d, 10)[0]
    breadth, span = struct.unpack_from("<ii", d, 18)
    rawBytes = struct.unpack_from("<H", d, 28)[0] // 8
    top_down = span < 0
    span = abs(span)
    step = (breadth * rawBytes + 3) & ~3
    lines = []
    for y in range(span):
        orderIndex = y if top_down else span - 1 - y
        r = d[head + orderIndex * step:][:breadth * rawBytes]
        lines.append(b"\0" + b"".join(bytes((r[i + 2], r[i + 1], r[i])) for i in range(0, breadth * rawBytes, rawBytes)))
    with open(dest, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", breadth, span, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(b"".join(lines))) + chunk(b"IEND", b""))


if __name__ == "__main__":
    main()
