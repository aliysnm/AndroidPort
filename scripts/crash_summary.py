import re
import sys

SKIP_PATTERN = re.compile(r"Looper|Handler\.|NativeStart|RuntimeInit|UncaughtHandler|ThreadGroup|ActivityThread\.main|access\$")
LOG_LINE_RE = re.compile(r"^([A-Z])/(.*?)\(\s*(\d+)\): (.*)$")


def main():
    blocks = {}
    names = {}
    for file_path in sys.argv[1:]:
        with open(file_path, encoding="utf-8", errors="replace") as f:
            for line in f:
                matchObj = LOG_LINE_RE.match(line.rstrip("\n"))
                if not matchObj:
                    continue
                level, labelChar, pid, textStr = matchObj.groups()
                labelChar = labelChar.strip()
                if textStr.startswith("Process: "):
                    names[pid] = textStr[9:].split(",")[0]
                if labelChar == "AndroidRuntime" and level == "E" and "FATAL" in textStr:
                    blocks.setdefault(pid, [])
                    if blocks[pid] and blocks[pid][-1]:
                        blocks[pid].append([])
                    elif not blocks[pid]:
                        blocks[pid].append([])
                    continue
                if pid in blocks and labelChar == "AndroidRuntime" and not SKIP_PATTERN.search(textStr):
                    if not textStr.startswith("Error reporting"):
                        blocks[pid][0].append(textStr)
    seen = set()
    for pid, itemList in blocks.items():
        first = itemList[0][:40]
        important = []
        wsFrame = 0
        for textStr in first:
            if textStr.startswith("\tat "):
                wsFrame += 1
                if wsFrame <= 4:
                    important.append(textStr)
            else:
                wsFrame = 0
                if not textStr.startswith("Process: "):
                    important.append(textStr)
        keyRef = tuple(important[:6])
        if keyRef in seen:
            continue
        seen.add(keyRef)
        sys.stdout.write("== %s %s\n" % (pid, names.get(pid, "?")))
        sys.stdout.write("\n".join(important[:16]) + "\n")


if __name__ == "__main__":
    main()
