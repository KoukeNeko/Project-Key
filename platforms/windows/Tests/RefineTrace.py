"""Summarize PK101 debug output captured for one run (UTF-8, timestamps/prefixes OK)."""
import collections
import math
import re
import sys


def samples(lines):
    groups = collections.defaultdict(list)
    starts = {}
    for line in lines:
        match = re.search(r"PK101,(\d+),(key|tab|enter|refine),(\d+),(\d+),(\d+),([01]),([01])", line)
        if match:
            connection, event, received, wait, work, pending, mode = match.groups()
            prefix = ("background" if int(mode) else "baseline") + "/" + event
            groups[prefix + "/lock_ms"].append(int(wait) / 1000)
            groups[prefix + "/service_ms"].append(int(work) / 1000)
            session = (mode, connection)
            if event != "refine":
                if session in starts:
                    groups[starts.pop(session)[0] + "/interrupted"].append(1)
                if int(pending):
                    starts[session] = (prefix, int(received))
            elif not int(pending) and session in starts:
                original, start = starts.pop(session)
                groups[original + "/interrupted"].append(0)
                duration = int(received) + int(wait) + int(work) - start
                groups[original + "/until_last_poll_ms"].append(duration / 1000)
            if event == "refine":
                groups[prefix + "/pending"].append(int(pending))
        match = re.search(r"PK101TSF,(\d+),(key|tab|enter),(\d+),(\d+)", line)
        if match:
            _, event, ipc, overlap = match.groups()
            groups["tsf/" + event + "/ipc_ms"].append(int(ipc) / 1000)
            groups["tsf/" + event + "/overlap_ms"].append(int(overlap))
    return groups


if __name__ == "__main__":
    with open(sys.argv[1], encoding="utf-8-sig") as stream:
        groups = samples(stream)
    if not groups:
        sys.exit("No PK101 records")
    for name, values in sorted(groups.items()):
        values.sort()
        n = len(values)
        if name.endswith(("/pending", "/interrupted")):
            print(f"{name} {sum(values)}/{n}")
        else:
            p95, p99 = (values[math.ceil(n * p) - 1] for p in (0.95, 0.99))
            print(f"{name} n={n} nonzero={n - values.count(0)} p95={p95:.3f} p99={p99:.3f}")
