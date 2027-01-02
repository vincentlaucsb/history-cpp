"""Paired warm-cache medians on fixtures produced by the old SDK."""
import csv
import statistics
import subprocess
import sys
from pathlib import Path

before, after, root = [Path(p).resolve() for p in sys.argv[1:]]
root.mkdir()
with (root / "raw.csv").open("w", newline="") as output:
    writer = csv.writer(output)
    writer.writerow("rows,run,pin,backend,phase,ms,metadata,source,archive,blob,entries,decoded,verified,base,window,peak".split(","))
    results = {}
    for backend in ("db", "ref", "zip"):
        for rows in (300, 2500000, "save"):
            folder = root / f"{backend}-{rows}"
            folder.mkdir()
            if rows != "save":
                subprocess.run([before, backend, str(rows)], cwd=folder, check=True)
            for i in range(4):
                pair = [("old", before), ("new", after)]
                for pin, exe in pair[::(-1 if i % 2 else 1)]:
                    cwd = folder
                    args = [exe, backend]
                    if rows == "save":
                        cwd = folder / f"{pin}-{i}"
                        cwd.mkdir()
                        args.append("save")
                    run = subprocess.check_output(args, cwd=cwd, text=True)
                    for line in csv.reader(run.splitlines()):
                        writer.writerow([rows, i, pin, *line])
                        if i:
                            key = (backend, rows, line[1], pin)
                            results.setdefault(key, []).append([float(x) for x in line[2:]])
                    output.flush()
with (root / "medians.csv").open("w", newline="") as output:
    writer = csv.writer(output)
    for key, samples in results.items():
        writer.writerow([*key, *(statistics.median(values) for values in zip(*samples))])
