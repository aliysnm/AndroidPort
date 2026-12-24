import bisect
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SCRIPTS = ROOT / "tools" / "mingw32" / "bin"


def run(*argStr):
    return subprocess.run([str(SCRIPTS / argStr[0]), *argStr[1:]], capture_output=True, text=True,
                          errors="replace").stdout


def symbols(file_ops):
    baseHandle = int(re.search(r"ImageBase\s+([0-9a-f]+)", run("objdump.exe", "-p", file_ops)).group(1), 16)
    itemList = []
    for line in run("nm.exe", "-n", "-C", file_ops).splitlines():
        m = re.match(r"([0-9a-f]+) [tT] (.+)", line)
        if m and not m.group(2).startswith("."):
            itemList.append((int(m.group(1), 16) - baseHandle, m.group(2)))
    return itemList


def main():
    for dest in sys.argv[1:]:
        dll, pos = dest.split("+")
        file_path = str(ROOT / "output" / "run" / dll)
        itemList = symbols(file_path)
        addr = int(pos, 16)
        i = bisect.bisect_right([a for a, _ in itemList], addr) - 1
        print(f"{dest}: {itemList[i][1]} +0x{addr - itemList[i][0]:x}")


if __name__ == "__main__":
    main()
