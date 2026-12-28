"""Summarize paired raw and auto rows from one or more transfer CSVs."""
import csv
import sys
from statistics import median

metrics = ["Mupdates_s", "p50_ns", "p99_ns", "encode_ns", "decode_ns",
           "mean_queued_lines", "full_waits", "empty_waits", "head_reads", "tail_reads"]


def read_run(path):
    rows = {}
    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            n, rep, auto, lines = (int(row[k]) for k in ("updates", "rep", "auto", "lines"))
            key = (n, rep, auto)
            assert key not in rows and 1 <= n <= 32 and 0 <= rep < 6 and auto in (0, 1), key
            assert lines == ((n+3)//4 if auto else (n+1)//2)
            v = {k: float(row[k]) for k in metrics}
            assert 0 < v["p50_ns"] <= v["p99_ns"] and v["Mupdates_s"] > 0
            assert min(v["encode_ns"], v["decode_ns"]) > 0
            assert lines <= v["mean_queued_lines"] <= 4096
            for waits, reads in [("full_waits","head_reads"), ("empty_waits","tail_reads")]:
                assert 0 <= v[waits] <= min(v[reads], 100000)
            rows[key] = v
    assert len(rows) == 384, path
    return rows


def summarize(runs, n):
    pairs = [(run[n, rep, 0], run[n, rep, 1]) for run in runs for rep in range(6)]
    row = {"updates": n, "raw_lines": (n+1)//2, "auto_lines": (n+3)//4}
    for key in metrics:
        for index, policy in enumerate(["raw", "auto"]):
            row[policy+"_"+key] = median(p[index][key] for p in pairs)
        if key in ("Mupdates_s", "p50_ns", "p99_ns"):
            delta = [b[key]-a[key] for a,b in pairs]
            if key == "Mupdates_s":
                delta = [100*(b[key]/a[key]-1) for a,b in pairs]
                key = "throughput_pct"
            for f in (min, median, max):
                row[key+"_"+f.__name__] = f(delta)
    return {k: round(v, 3) for k,v in row.items()}


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("usage: python3 summarize.py transfer-*.csv > summary.csv")
    runs = [read_run(path) for path in sys.argv[1:]]
    rows = [summarize(runs,n) for n in range(1,33)]
    writer = csv.DictWriter(sys.stdout, fieldnames=rows[0], lineterminator="\n")
    writer.writeheader()
    writer.writerows(rows)
