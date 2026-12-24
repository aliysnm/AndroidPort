import shutil
import struct
import sys
import zipfile
from pathlib import Path

PANORAMA_VIEWS = {0x7f0d002a, 0x7f0d0027}
COLLAPSED = ('layout_width', 'layout_height', 'layout_weight', 'layout_margin', 'layout_marginTop', 'layout_marginBottom',
             'layout_marginLeft', 'layout_marginRight')
LAYOUTS = ('res/layout/mode_picker.xml', 'res/layout-sw600dp/mode_picker.xml')
QUALITY_KEY = 'pref_video_quality_default'
QUALITY_SD = '4'


def strings_of(data, offset):
    count, _, flags, start = struct.unpack_from('<IIII', data, offset + 8)
    result = []
    for i in range(count):
        p = offset + start + struct.unpack_from('<I', data, offset + 28 + 4 * i)[0]
        if flags & 0x100:
            p += 2 if data[p] & 0x80 else 1
            n = data[p]
            if n & 0x80:
                n = ((n & 0x7f) << 8) | data[p + 1]
                p += 1
            result.append(data[p + 1:p + 1 + n].decode('utf-8', 'replace'))
        else:
            n = struct.unpack_from('<H', data, p)[0]
            result.append(data[p + 2:p + 2 + 2 * n].decode('utf-16le', 'replace'))
    return result


def chunks(data, start, end):
    offset = start
    while offset < end:
        kind, header, size = struct.unpack_from('<HHI', data, offset)
        yield offset, kind, header, size
        offset += size


def collapse_panorama(data):
    data = bytearray(data)
    strings = []
    resources = []
    for offset, kind, header, size in chunks(data, 8, len(data)):
        if kind == 0x0001:
            strings = strings_of(data, offset)
        elif kind == 0x0180:
            resources = list(struct.unpack_from('<%dI' % ((size - header) // 4), data, offset + header))
        elif kind == 0x0102:
            body = offset + header
            _, _, start, attribute_size, count = struct.unpack_from('<iiHHH', data, body)
            attributes = []
            for i in range(count):
                p = body + start + i * attribute_size
                _, key, _, _, _, value_type, value = struct.unpack_from('<iiiHBBI', data, p)
                attributes.append((strings[key] or hex(resources[key]), value_type, value, p))
            if any(value in PANORAMA_VIEWS for label, _, value, _ in attributes if label == 'id'):
                for label, value_type, value, p in attributes:
                    if label in COLLAPSED:
                        struct.pack_into('<i', data, p + 8, -1)
                        struct.pack_into('<BI', data, p + 15, value_type, 0)
    return bytes(data)


def default_to_sd(data):
    data = bytearray(data)
    values = []
    for offset, kind, header, size in chunks(data, 12, len(data)):
        if kind == 0x0001:
            values = strings_of(data, offset)
        elif kind == 0x0200:
            key_pool = offset + struct.unpack_from('<I', data, offset + 12 + 256 + 4 + 4)[0]
            keys = strings_of(data, key_pool)
            for start, inner, inner_header, _ in chunks(data, offset + header, offset + size):
                if inner != 0x0201:
                    continue
                count, entries = struct.unpack_from('<II', data, start + 12)
                for i in range(count):
                    relative = struct.unpack_from('<I', data, start + inner_header + 4 * i)[0]
                    if relative == 0xffffffff:
                        continue
                    entry = start + entries + relative
                    entry_size, flags, key = struct.unpack_from('<HHI', data, entry)
                    if flags & 1 or keys[key] != QUALITY_KEY:
                        continue
                    value = entry + entry_size
                    if data[value + 3] == 3 and QUALITY_SD in values:
                        struct.pack_into('<I', data, value + 4, values.index(QUALITY_SD))
    return bytes(data)


def write_aligned(target, info, content):
    info.extra = b''
    if info.compress_type == zipfile.ZIP_STORED:
        data_offset = target.fp.tell() + 30 + len(info.filename.encode('utf-8'))
        info.extra = bytes(-data_offset % 4)
    target.writestr(info, content, compress_type=info.compress_type)


def main():
    system = Path(sys.argv[1])
    backup_folder = Path(sys.argv[2])
    apk = system / 'app' / 'LegacyCamera.apk'
    backup = backup_folder / 'LegacyCamera.apk'
    if not backup.exists():
        backup_folder.mkdir(parents=True, exist_ok=True)
        shutil.copy2(apk, backup)
    temporary = apk.with_suffix('.tmp')
    with zipfile.ZipFile(backup) as source, zipfile.ZipFile(temporary, 'w') as target:
        for info in source.infolist():
            content = source.read(info.filename)
            if info.filename in LAYOUTS:
                content = collapse_panorama(content)
            elif info.filename == 'resources.arsc':
                content = default_to_sd(content)
            write_aligned(target, info, content)
    temporary.replace(apk)
    return 0


if __name__ == '__main__':
    sys.exit(main())
