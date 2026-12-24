import struct
import sys
import zipfile
import zlib

SOURCE = "res/mipmap-xxhdpi/sym_def_app_icon.png"
SIZES = [16, 20, 24, 32, 40, 48, 64, 96, 144]


def chunk(kind, payload):
    return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload))


def decode(data):
    width, height, depth, colour, _, _, interlace = struct.unpack(">IIBBBBB", data[16:29])
    if depth != 8 or colour != 6 or interlace:
        raise SystemExit("unsupported icon format")
    packed = b""
    pos = 8
    while pos < len(data):
        size, kind = struct.unpack(">I4s", data[pos:pos + 8])
        if kind == b"IDAT":
            packed += data[pos + 8:pos + 8 + size]
        pos += size + 12
    raw = zlib.decompress(packed)
    stride = width * 4
    rows = []
    previous = bytearray(stride)
    for y in range(height):
        start = y * (stride + 1)
        method = raw[start]
        row = bytearray(raw[start + 1:start + 1 + stride])
        for i in range(stride):
            left = row[i - 4] if i >= 4 else 0
            above = previous[i]
            corner = previous[i - 4] if i >= 4 else 0
            if method == 1:
                add = left
            elif method == 2:
                add = above
            elif method == 3:
                add = (left + above) // 2
            elif method == 4:
                guess = left + above - corner
                distances = (abs(guess - left), abs(guess - above), abs(guess - corner))
                add = (left, above, corner)[distances.index(min(distances))]
            else:
                add = 0
            row[i] = (row[i] + add) & 255
        rows.append(row)
        previous = row
    return width, height, rows


def spans(source, target):
    result = []
    for i in range(target):
        low = i * source / target
        high = (i + 1) * source / target
        result.append([(k, min(high, k + 1) - max(low, k)) for k in range(int(low), min(source, int(high) + 1))
                       if min(high, k + 1) > max(low, k)])
    return result


def resize(width, height, rows, size):
    lines = []
    across = spans(width, size)
    for down in spans(height, size):
        line = bytearray(b"\0")
        for cell in across:
            red = green = blue = alpha = area = 0.0
            for y, tall in down:
                for x, wide in cell:
                    r, g, b, a = rows[y][x * 4:x * 4 + 4]
                    weight = tall * wide
                    red += r * a * weight
                    green += g * a * weight
                    blue += b * a * weight
                    alpha += a * weight
                    area += weight
            if alpha:
                line += bytes((round(red / alpha), round(green / alpha), round(blue / alpha), round(alpha / area)))
            else:
                line += b"\0\0\0\0"
        lines.append(bytes(line))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(b"".join(lines), 9)) + chunk(b"IEND", b""))


def main():
    with zipfile.ZipFile(sys.argv[1]) as package:
        width, height, rows = decode(package.read(SOURCE))
    images = [resize(width, height, rows, size) for size in SIZES]
    pos = 6 + 16 * len(SIZES)
    headers = b""
    for size, payload in zip(SIZES, images):
        headers += struct.pack("<BBBBHHII", size, size, 0, 0, 1, 32, len(payload), pos)
        pos += len(payload)
    with open(sys.argv[2], "wb") as f:
        f.write(struct.pack("<HHH", 0, 1, len(SIZES)) + headers + b"".join(images))


if __name__ == "__main__":
    main()
