import sys
from pathlib import Path

REMOVED_FEATURES = ("android.hardware.bluetooth",)


def main(system):
    for path in Path(system, "etc", "permissions").glob("*.xml"):
        data = path.read_bytes()
        lines = data.splitlines(keepends=True)
        kept = [line for line in lines
                if not any(b'<feature name="%s"' % name.encode() in line for name in REMOVED_FEATURES)]
        if len(kept) != len(lines):
            path.write_bytes(b"".join(kept))


if __name__ == "__main__":
    main(sys.argv[1])
