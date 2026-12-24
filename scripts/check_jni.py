import re
import subprocess
import sys
from pathlib import Path

root = Path(__file__).resolve().parent.parent
dexdump = root / "output" / "dexdump.exe"
wsFrame = root / "image" / "system" / "framework"
jni = root / "src" / "frameworks-base" / "core" / "jni"


def java_native_methods():
    classes = {}
    members = set()
    for itemName in ("core", "framework", "framework2", "ext"):
        file_path = wsFrame / f"{itemName}.odex"
        if not file_path.exists():
            continue
        output = subprocess.run([str(dexdump), str(file_path)], capture_output=True, text=True, errors="replace").stdout
        clsRef = None
        method = None
        sig = None
        for line in output.splitlines():
            trimmed = line.strip()
            if trimmed.startswith("Class descriptor"):
                clsRef = trimmed.split("'")[1][1:-1]
                classes.setdefault(clsRef, set())
            elif trimmed.startswith("name "):
                method = trimmed.split("'")[1]
            elif trimmed.startswith("type "):
                sig = trimmed.split("'")[1]
            elif trimmed.startswith("access ") and clsRef and method:
                members.add((method, sig))
                if "NATIVE" in trimmed:
                    classes[clsRef].add((method, sig))
    return classes, members


def native_tables(files):
    table = re.compile(r"JNINativeMethod\s+(\w+)\s*\[\s*\]\s*=\s*\{(.*?)\n\s*\};", re.S)
    entry = re.compile(r'\{\s*"([^"]+)"\s*,\s*((?:"[^"]*"\s*)+)', re.S)
    retVal = []
    for file_ops in files:
        textStr = file_ops.read_text(errors="replace")
        textStr = re.sub(r"//[^\n]*|/\*.*?\*/", "", textStr, flags=re.S)
        for matchObj in table.finditer(textStr):
            methods = []
            for itemName, sig in entry.findall(matchObj.group(2)):
                methods.append((itemName, "".join(re.findall(r'"([^"]*)"', sig))))
            retVal.append((file_ops.name, matchObj.group(1), methods))
    return retVal


def check_members(files, members):
    callPattern = re.compile(r'Get(?:Static)?(?:Method|Field)ID\(\s*[^;"]*?"([^"]+)"\s*,\s*((?:"[^"]*"\s*)+)\)', re.S)
    for file_ops in files:
        textStr = file_ops.read_text(errors="replace")
        for itemName, sig in callPattern.findall(textStr):
            sig = "".join(re.findall(r'"([^"]*)"', sig))
            if (itemName, sig) not in members:
                print(f"{file_ops.name}: missing Java member: {itemName} {sig}")


def main():
    classes, members = java_native_methods()
    names = sys.argv[1:]
    files = []
    for itemName in names:
        file_path = Path(itemName)
        if file_path.is_dir():
            files.extend(sorted(file_path.glob("*.cpp")))
        else:
            files.append(file_path)
    check_members(files, members)
    for file_ops, table_name, methods in native_tables(files):
        if not methods:
            continue
        methodSet = set(methods)
        candidate = max(classes, key=lambda s: len(classes[s] & methodSet))
        common = classes[candidate] & methodSet
        extraItems = methodSet - classes[candidate]
        missing = classes[candidate] - methodSet
        if not common:
            print(f"{file_ops}:{table_name} class not found ({len(methodSet)} methods)")
        elif extraItems or missing:
            print(f"{file_ops}:{table_name} -> {candidate} common={len(common)}")
            for itemName, sig in sorted(extraItems):
                print(f"    extra in native: {itemName} {sig}")
            for itemName, sig in sorted(missing):
                print(f"    missing in native: {itemName} {sig}")


main()
