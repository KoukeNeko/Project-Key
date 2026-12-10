"""Runs a command and records the peak working set of the processes it starts, not of the command's own process.

  python -I memrun.py <out.json> -- <command...>

Every 20 ms it lists the processes descended from the command and reads each one's working set and lifetime peak
(GetProcessMemoryInfo), keeping a handle so the peak can still be read after the process exits. "peak_mb" is the larger
of the largest sum of working sets seen at one moment and the largest single lifetime peak, so a system that runs as
one process gets its exact peak, and one with helper processes (0c's neural worker) gets the peak of all of them together.
Windows only; on macOS the input-method processes are sampled instead.
"""
import ctypes
import json
import subprocess
import sys
import time
from ctypes import wintypes

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
MB = 1 << 20


class Entry(ctypes.Structure):
    _fields_ = [("dwSize", wintypes.DWORD), ("cntUsage", wintypes.DWORD), ("pid", wintypes.DWORD),
                ("heap", ctypes.c_size_t), ("module", wintypes.DWORD), ("threads", wintypes.DWORD),
                ("ppid", wintypes.DWORD), ("pri", wintypes.LONG), ("flags", wintypes.DWORD), ("exe", wintypes.WCHAR * 260)]


class Counters(ctypes.Structure):
    _fields_ = [("cb", wintypes.DWORD), ("faults", wintypes.DWORD), ("peak_wset", ctypes.c_size_t), ("wset", ctypes.c_size_t),
                ("a", ctypes.c_size_t), ("b", ctypes.c_size_t), ("c", ctypes.c_size_t), ("d", ctypes.c_size_t),
                ("private", ctypes.c_size_t), ("peak_private", ctypes.c_size_t)]


k32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
k32.OpenProcess.restype = wintypes.HANDLE


def processes():
    snap = k32.CreateToolhelp32Snapshot(2, 0)  # TH32CS_SNAPPROCESS
    e, out = Entry(), []
    e.dwSize = ctypes.sizeof(Entry)
    ok = k32.Process32FirstW(snap, ctypes.byref(e))
    while ok:
        out.append((e.pid, e.ppid, e.exe))
        ok = k32.Process32NextW(snap, ctypes.byref(e))
    k32.CloseHandle(snap)
    return out


def counters(handle):
    c = Counters()
    c.cb = ctypes.sizeof(Counters)
    return c if k32.K32GetProcessMemoryInfo(handle, ctypes.byref(c), c.cb) else None


def main():
    out, cmd = sys.argv[1], sys.argv[sys.argv.index("--") + 1:]
    started = time.time()
    p = subprocess.Popen(cmd)
    seen = {}  # pid -> [name, handle, peak_wset, peak_private]
    concurrent = 0
    while True:
        alive = p.poll() is None
        tree, children = {p.pid}, {}
        for pid, ppid, exe in processes():
            children.setdefault(ppid, []).append((pid, exe))
        stack = [p.pid]
        while stack:
            for pid, exe in children.get(stack.pop(), []):
                if pid not in tree:
                    tree.add(pid)
                    stack.append(pid)
                    if pid not in seen:
                        h = k32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
                        if h:
                            seen[pid] = [exe, h, 0, 0]
        total = 0
        for pid, s in seen.items():
            c = counters(s[1])
            if c:
                s[2], s[3] = max(s[2], c.peak_wset), max(s[3], c.peak_private)
                if pid in tree:
                    total += c.wset
        concurrent = max(concurrent, total)
        if not alive:
            break
        time.sleep(0.02)
    procs = [{"name": s[0], "pid": pid, "peak_wset_mb": round(s[2] / MB, 1), "peak_private_mb": round(s[3] / MB, 1)}
             for pid, s in seen.items()]
    peak = max([concurrent] + [s[2] for s in seen.values()])
    with open(out, "w", encoding="utf-8") as f:
        json.dump({"command": cmd, "returncode": p.returncode, "seconds": round(time.time() - started, 1),
                   "peak_mb": round(peak / MB, 1), "concurrent_peak_mb": round(concurrent / MB, 1),
                   "processes": procs}, f, ensure_ascii=False, indent=2)
    sys.exit(p.returncode)


if __name__ == "__main__":
    main()
