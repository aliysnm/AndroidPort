import struct
import sys
import zipfile

NAMESPACE_URI = "http://schemas.android.com/apk/res/android"
ATTR_IDS = {"label": 0x01010001, "name": 0x01010003, "minSdkVersion": 0x0101020C, "versionCode": 0x0101021B,
          "versionName": 0x0101021C, "targetSdkVersion": 0x01010270}
PKG_NAME = "org.androidport.test"
APP_TITLE = "AP Test"

MANIFEST_TREE = ("manifest", [("versionCode", 1), ("versionName", "1.0"), ("package", PKG_NAME)], [
    ("uses-sdk", [("minSdkVersion", 19), ("targetSdkVersion", 19)], []),
    ("uses-permission", [("name", "android.permission.INTERNET")], []),
    ("application", [("label", APP_TITLE)], [
        ("activity", [("label", APP_TITLE), ("name", PKG_NAME + ".MainActivity")], [
            ("intent-filter", [], [
                ("action", [("name", "android.intent.action.MAIN")], []),
                ("category", [("name", "android.intent.category.LAUNCHER")], []),
            ]),
        ]),
    ]),
])


class StringPool:
    def __init__(self):
        self.itemList = sorted(ATTR_IDS, key=ATTR_IDS.get)

    def orderIndex(self, textStr):
        if textStr not in self.itemList:
            self.itemList.append(textStr)
        return self.itemList.index(textStr)

    def chunk(self):
        payload = b""
        positions = []
        for textStr in self.itemList:
            positions.append(len(payload))
            payload += struct.pack("<H", len(textStr)) + textStr.encode("utf-16-le") + b"\0\0"
        payload += b"\0" * (-len(payload) % 4)
        head = 28 + 4 * len(positions)
        body = b"".join(struct.pack("<I", y) for y in positions) + payload
        return struct.pack("<HHIIIIII", 0x0001, 28, 28 + len(body), len(positions), 0, 0, head, 0) + body


def nodeRef(kind, body):
    return struct.pack("<HHIII", kind, 16, 16 + len(body), 1, 0xFFFFFFFF) + body


def xml_elem(pool, itemName, attrList, children):
    itemsList = b""
    for n, val in sorted(attrList, key=lambda c: ATTR_IDS.get(c[0], 0xFFFFFFFF)):
        field = pool.orderIndex(NAMESPACE_URI) if n in ATTR_IDS else 0xFFFFFFFF
        if isinstance(val, int):
            raw, kind, payload = 0xFFFFFFFF, 0x10, val
        else:
            raw = payload = pool.orderIndex(val)
            kind = 0x03
        itemsList += struct.pack("<IIIHBBI", field, pool.orderIndex(n), raw, 8, 0, kind, payload)
    name_idx = pool.orderIndex(itemName)
    retVal = nodeRef(0x0102, struct.pack("<IIHHHHHH", 0xFFFFFFFF, name_idx, 20, 20, len(attrList), 0, 0, 0) + itemsList)
    for child in children:
        retVal += xml_elem(pool, *child)
    return retVal + nodeRef(0x0103, struct.pack("<II", 0xFFFFFFFF, name_idx))


def manifest():
    pool = StringPool()
    field = struct.pack("<II", pool.orderIndex("android"), pool.orderIndex(NAMESPACE_URI))
    manifest_tree = nodeRef(0x0100, field) + xml_elem(pool, *MANIFEST_TREE) + nodeRef(0x0101, field)
    ids = b"".join(struct.pack("<I", k) for k in sorted(ATTR_IDS.values()))
    body = pool.chunk() + struct.pack("<HHI", 0x0180, 8, 8 + len(ids)) + ids + manifest_tree
    return struct.pack("<HHI", 0x0003, 8, 8 + len(body)) + body


def main():
    jar, dest = sys.argv[1:3]
    with zipfile.ZipFile(jar) as z:
        dex = z.read("classes.dex")
    with zipfile.ZipFile(dest, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("AndroidManifest.xml", manifest())
        z.writestr("classes.dex", dex)


if __name__ == "__main__":
    main()
