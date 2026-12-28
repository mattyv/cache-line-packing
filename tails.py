"""Summarize per-repetition latency percentiles from Google Benchmark JSON."""
import csv
import sys
from statistics import median

from summarize import TAILS, read

PERCENTILES = TAILS[:-1]


def main(paths):
    groups = {key: values for key, values in read(paths).items()
              if key[0] in ("latency", "direct_latency", "transport")}
    if not groups or any("max_ns" not in values[0] for values in groups.values()):
        raise ValueError("no detailed latency counters in this run")

    fields = ["mode", "updates", "lines", "policy", "samples", "repetitions", *PERCENTILES,
              "p9999_min_ns", "p9999_max_ns", "p99999_min_ns", "p99999_max_ns",
              "worst_max_ns", "overflow_total"]
    writer = csv.DictWriter(sys.stdout, fieldnames=fields, lineterminator="\n")
    writer.writeheader()
    for (mode, size, policy), samples in sorted(groups.items()):
        result = {"mode": mode, "updates": size if mode != "transport" else "",
                  "lines": size if mode == "transport" else "",
                  "policy": policy if mode != "transport" else "",
                  "samples": sum(x["iterations"] for x in samples), "repetitions": len(samples)}
        result.update({key: median(x[key] for x in samples) for key in PERCENTILES})
        for key in ("p9999_ns", "p99999_ns"):
            result[key.replace("_ns", "_min_ns")] = min(x[key] for x in samples)
            result[key.replace("_ns", "_max_ns")] = max(x[key] for x in samples)
        result["worst_max_ns"] = max(x["max_ns"] for x in samples)
        result["overflow_total"] = sum(x["overflow"] for x in samples)
        writer.writerow(result)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("usage: python3 tails.py results.json [more.json] > tails.csv")
    try:
        main(sys.argv[1:])
    except (OSError, ValueError, KeyError, TypeError) as error:
        sys.exit(f"tails.py: {error}")
