import re
import subprocess
import sys


def native_methods(dexdump, file_ops):
    output = subprocess.run([dexdump, file_ops], capture_output=True).stdout.decode("utf-8", "replace")
    clsRef = itemName = tip = None
    for line in output.splitlines():
        m = re.search(r"Class descriptor\s*:\s*'L([^;]+);'", line)
        if m:
            clsRef = m.group(1)
            continue
        m = re.match(r"\s+name\s*:\s*'([^']+)'", line)
        if m:
            itemName = m.group(1)
            continue
        m = re.match(r"\s+type\s*:\s*'([^']+)'", line)
        if m:
            tip = m.group(1)
            continue
        m = re.match(r"\s+access\s*:\s*0x[0-9a-f]+ \((.*)\)", line)
        if m and "NATIVE" in m.group(1).split():
            yield clsRef, itemName, tip


def stub_func(sig):
    retCode = sig.rsplit(")", 1)[1]
    return {
        "V": "stub_void",
        "Z": "stub_false",
        "B": "stub_int",
        "C": "stub_int",
        "S": "stub_int",
        "I": "stub_int",
        "J": "stub_long",
        "F": "stub_float",
        "D": "stub_double",
    }.get(retCode, "stub_object")


def main():
    dexdump, file_ops, dest = sys.argv[1:4]
    selected = set(sys.argv[4:])
    classes = {}
    for clsRef, itemName, sig in native_methods(dexdump, file_ops):
        if selected and clsRef not in selected:
            continue
        classes.setdefault(clsRef, []).append((itemName, sig))
    lines = []
    for orderIndex, (clsRef, itemList) in enumerate(sorted(classes.items())):
        lines.append("static JNINativeMethod table_%d[] = {" % orderIndex)
        for itemName, sig in itemList:
            lines.append('    { (char*)"%s", (char*)"%s", (void*)%s },' % (itemName, sig, stub_func(sig)))
        lines.append("};")
    lines.append("static const ClassDef classes[] = {")
    for orderIndex, (clsRef, itemList) in enumerate(sorted(classes.items())):
        lines.append('    { "%s", table_%d, %d },' % (clsRef, orderIndex, len(itemList)))
    lines.append("};")
    with open(dest, "w", encoding="ascii", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
