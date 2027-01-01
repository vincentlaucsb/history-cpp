"""Run from any directory. Each trial owns a fresh database and process."""
import csv, itertools, pathlib, statistics, subprocess, sys, tempfile
exe = pathlib.Path(sys.argv[1]).resolve()
writer = csv.writer(sys.stdout, lineterminator="\n")
writer.writerow("MB revisions edit codec commit_ms restore_ms prune_ms sqlite_ms encoded db sidecars peak".split())
modes = ["cell","width","append","drop","insert","rewrite","binary"]
for size, n, edit, codec in itertools.product([1,50],[5,10,30],modes,["prefix","plain","frame","ldm"]):
    if "sample" in sys.argv and size == 50 and n != 5: continue
    if "sample" in sys.argv and size == 50 and edit not in ("cell","binary"): continue
    rows = []
    for _ in range(3):
        with tempfile.TemporaryDirectory() as cwd:
            row = subprocess.check_output([exe,str(size),str(n),edit,codec],cwd=cwd,text=True)
            rows.append(list(map(float,row.split())))
    writer.writerow([size,n,edit,codec,*[round(statistics.median(v),3) for v in zip(*rows)]])
    sys.stdout.flush()
