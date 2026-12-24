import mmap
import struct
import sys
from pathlib import Path


class Ext4:
    def __init__(self, data):
        self.data = data
        sb = data[1024:2048]
        if struct.unpack_from("<H", sb, 56)[0] != 0xEF53:
            raise ValueError("not an ext4 image")
        self.block = 1024 << struct.unpack_from("<I", sb, 24)[0]
        self.first = struct.unpack_from("<I", sb, 20)[0]
        self.per_group = struct.unpack_from("<I", sb, 40)[0]
        self.inode_size = struct.unpack_from("<H", sb, 88)[0]
        wide = struct.unpack_from("<I", sb, 96)[0] & 0x80
        self.desc_size = struct.unpack_from("<H", sb, 254)[0] if wide else 32

    def read_block(self, number):
        start = number * self.block
        return self.data[start:start + self.block]

    def inode(self, number):
        group, index = divmod(number - 1, self.per_group)
        desc = (self.first + 1) * self.block + group * self.desc_size
        table = struct.unpack_from("<I", self.data, desc + 8)[0]
        if self.desc_size >= 64:
            table |= struct.unpack_from("<I", self.data, desc + 40)[0] << 32
        start = table * self.block + index * self.inode_size
        return self.data[start:start + self.inode_size]

    def extents(self, node):
        magic, entries, _, depth = struct.unpack_from("<HHHH", node, 0)
        if magic != 0xF30A:
            raise ValueError("corrupt extent")
        for i in range(entries):
            offset = 12 + i * 12
            if depth:
                _, low, high = struct.unpack_from("<IIH", node, offset)
                yield from self.extents(self.read_block(low | high << 32))
            else:
                logical, length, high, low = struct.unpack_from("<IHHI", node, offset)
                if length <= 32768:
                    for k in range(length):
                        yield logical + k, (low | high << 32) + k

    def indirect(self, number, level, logical):
        span = (self.block // 4) ** (level - 1)
        if number:
            for i, (child,) in enumerate(struct.iter_unpack("<I", self.read_block(number))):
                if level == 1:
                    if child:
                        yield logical + i, child
                else:
                    yield from self.indirect(child, level - 1, logical + i * span)

    def blocks(self, raw):
        area = raw[40:100]
        if struct.unpack_from("<I", raw, 32)[0] & 0x80000:
            yield from self.extents(area)
            return
        pointers = struct.unpack("<15I", area)
        for i in range(12):
            if pointers[i]:
                yield i, pointers[i]
        logical = 12
        for level in (1, 2, 3):
            yield from self.indirect(pointers[11 + level], level, logical)
            logical += (self.block // 4) ** level

    def size(self, raw):
        return struct.unpack_from("<I", raw, 4)[0] | struct.unpack_from("<I", raw, 108)[0] << 32

    def content(self, raw):
        buffer = bytearray(self.size(raw))
        for logical, physical in self.blocks(raw):
            start = logical * self.block
            if start < len(buffer):
                piece = self.read_block(physical)[:len(buffer) - start]
                buffer[start:start + len(piece)] = piece
        return bytes(buffer)

    def entries(self, raw):
        listing = self.content(raw)
        offset = 0
        while offset + 8 <= len(listing):
            number, length, name_length = struct.unpack_from("<IHB", listing, offset)
            if length < 8:
                break
            name = listing[offset + 8:offset + 8 + name_length].decode("utf-8")
            if number and name not in (".", ".."):
                yield name, number
            offset += length


def extract(image, number, target, relative, links):
    raw = image.inode(number)
    kind = struct.unpack_from("<H", raw, 0)[0] & 0xF000
    if kind == 0x4000:
        target.mkdir(parents=True, exist_ok=True)
        for name, child in image.entries(raw):
            if "/" in name or "\\" in name or ":" in name:
                raise ValueError("invalid name: " + name)
            extract(image, child, target / name, relative + "/" + name, links)
    elif kind == 0x8000:
        target.write_bytes(image.content(raw))
    elif kind == 0xA000:
        short = image.size(raw) < 60 and not struct.unpack_from("<I", raw, 32)[0] & 0x80000
        value = raw[40:40 + image.size(raw)] if short else image.content(raw)
        links.append(relative + " -> " + value.decode("utf-8"))


def main(source, destination):
    target = Path(destination)
    links = []
    with open(source, "rb") as handle, mmap.mmap(handle.fileno(), 0, access=mmap.ACCESS_READ) as data:
        extract(Ext4(data), 2, target, "", links)
    (target.parent / (target.name + "-symlinks.txt")).write_text("\n".join(links) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
