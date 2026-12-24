import ctypes
import sys
from ctypes import wintypes

k32 = ctypes.WinDLL("kernel32", use_last_error=True)


class MemCounters(ctypes.Structure):
    _fields_ = [("BaseAddress", ctypes.c_void_p), ("AllocationBase", ctypes.c_void_p),
                ("AllocationProtect", wintypes.DWORD), ("PartitionId", wintypes.WORD),
                ("RegionSize", ctypes.c_size_t), ("State", wintypes.DWORD), ("Protect", wintypes.DWORD),
                ("Type", wintypes.DWORD)]


k32.OpenProcess.restype = wintypes.HANDLE
k32.VirtualQueryEx.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.POINTER(MemCounters), ctypes.c_size_t]


def main():
    process = k32.OpenProcess(0x0400, False, int(sys.argv[1]))
    info = MemCounters()
    addr = 0
    total = {}
    allocs = {}
    while addr < 0xFFFF0000 and k32.VirtualQueryEx(process, addr, ctypes.byref(info), ctypes.sizeof(info)):
        if info.State == 0x1000:
            kind = {0x20000: "privAccess", 0x40000: "opt_map", 0x1000000: "image"}.get(info.Type, "?")
            writable = info.Protect & 0xCC
            itemName = kind + (" writable" if writable else (" closed" if info.Protect & 1 else " readonly"))
            total[itemName] = total.get(itemName, 0) + info.RegionSize
            keyRef = (info.AllocationBase, itemName, info.AllocationProtect)
            allocs[keyRef] = allocs.get(keyRef, 0) + info.RegionSize
        addr = (info.BaseAddress or 0) + info.RegionSize
    for itemName, span in sorted(total.items(), key=lambda x: -x[1]):
        sys.stdout.write("%-18s %7.1f MB\n" % (itemName, span / 1048576))
    sys.stdout.write("-- largest\n")
    for (baseHandle, itemName, winProtect), span in sorted(allocs.items(), key=lambda x: -x[1])[:16]:
        sys.stdout.write("%08x %-18s %7.1f MB first=0x%x\n" % (baseHandle or 0, itemName, span / 1048576, winProtect))


main()
