"""Summarize ping-pong Google Benchmark JSON files as CSV."""
import csv
import json
import re
import sys
from collections import defaultdict
from statistics import median

from summarize import TAILS, number

NAME = re.compile(r"ping/([0-9]+to[0-9]+)/(rtt|one_way)/(empty|lines|(?:rotating_)?(?:raw|pack4|padded|pack6|spaced_(?:raw|pack4|pack6|control)|spaced_(?:failfirst|faillast)_(?:pack4|pack6)|spaced_failsome_(?:raw|pack4|pack6)))/([0-9]+)/manual_time")
LIMITS = {"empty": (0, 7), "lines": (1, 16), "raw": (1, 32), "pack4": (1, 32), "padded": (3, 32), "pack6": (1, 32), "control": (1, 32)}
COUNTS = ("ge300", "ge500", "ge300_first64", *(f"ge300_mod8_{i}" for i in range(8)))


def both_ways(directions):
    """Whether these directions, such as 1to2 and 2to1, are one pair of cores, each way."""
    return len(directions) == 2 and {"to".join(d.split("to")[::-1]) for d in directions} == set(directions)


def require_one_schedule(schedules, path, result):
    """Launches compare only if they fed the sender the same inputs. schedules collects theirs."""
    schedules.add(result.get("context", {}).get("input_schedule"))
    if len(schedules) > 1:
        raise ValueError(f"{path}: summarize different input schedules separately")


def read(paths):
    samples = defaultdict(lambda: defaultdict(list))
    schedules = set()
    for path in paths:
        with open(path) as f:
            result = json.load(f)
        require_one_schedule(schedules, path, result)
        rows = result["benchmarks"]
        for row in rows:
            if row.get("error_occurred"):
                raise ValueError(f"{path}: benchmark error: {row.get('error_message', row.get('name'))}")
            if row.get("run_type") == "aggregate":
                continue
            if row.get("run_type") != "iteration":
                raise ValueError(f"{path}: unknown run type: {row.get('run_type')!r}")
            name = row.get("run_name", row.get("name", ""))
            match = NAME.fullmatch(name)
            if not match:
                raise ValueError(f"{path}: unexpected benchmark name: {name!r}")
            direction, mode, payload, size = match.groups()
            size = int(size)
            # The format is the last word; the rest names the address and input schedule.
            low, high = LIMITS[payload.rsplit("_", 1)[-1]]
            if not low <= size <= high:
                raise ValueError(f"{path}: invalid payload size: {name}")
            iterations = number(row, "iterations", positive=True)
            if iterations != int(iterations):
                raise ValueError(f"{path}: invalid iteration count")
            unit = {"ns": 1, "us": 1e3, "ms": 1e6, "s": 1e9}[row["time_unit"]]
            mean_ns = number(row, "real_time", positive=True) * unit
            if mode == "rtt":
                value = mean_ns
            else:
                value = {key: number(row, key) for key in TAILS}
                if any(value[a] > value[b] for a, b in zip(TAILS, TAILS[1:])):
                    raise ValueError(f"{path}: nonmonotone latency counters")
                overflow = number(row, "overflow")
                if overflow != int(overflow) or overflow > iterations:
                    raise ValueError(f"{path}: invalid overflow count")
                value.update(iterations=iterations, overflow=overflow, mean_ns=mean_ns)
                if any(key in row for key in COUNTS):
                    counts = {key: number(row, key) for key in COUNTS}
                    if (any(v != int(v) for v in counts.values())
                            or not overflow <= counts["ge500"] <= counts["ge300"] <= iterations
                            or counts["ge300_first64"] > counts["ge300"]
                            or sum(counts[key] for key in COUNTS[3:]) != counts["ge300"]):
                        raise ValueError(f"{path}: inconsistent threshold counts")
                    value.update(counts)
            samples[direction, payload, size][mode].append(value)
    if not samples:
        raise ValueError("no benchmark iteration samples")
    return samples


def write(samples):
    fields = ["direction", "payload", "size", "rtt_repetitions", "rtt_ns_median", "rtt_ns_min", "rtt_ns_max",
              "one_way_repetitions", "one_way_samples_total", "one_way_overflow_total"]
    fields += [f"{key}_median" for key in TAILS]
    fields += ["p99_ns_min", "p99_ns_max", "max_ns_worst"]
    versions = {"ge300" in v for modes in samples.values() for v in modes.get("one_way", [])}
    if len(versions) > 1:
        raise ValueError("some files have no threshold counts: summarize them separately")
    if True in versions:
        fields += ["ge300_per_million", "ge500_per_million", *COUNTS]
    fields.append("one_way_mean_ns")
    writer = csv.DictWriter(sys.stdout, fieldnames=fields, lineterminator="\n")
    writer.writeheader()
    for (direction, payload, size), modes in sorted(samples.items()):
        row = dict(direction=direction, payload=payload, size=size)
        if rtt := modes.get("rtt"):
            row.update(rtt_repetitions=len(rtt), rtt_ns_median=median(rtt), rtt_ns_min=min(rtt), rtt_ns_max=max(rtt))
        if one_way := modes.get("one_way"):
            row.update(one_way_repetitions=len(one_way), one_way_samples_total=sum(v["iterations"] for v in one_way),
                       one_way_overflow_total=sum(v["overflow"] for v in one_way))
            # Manual time sums the measured handoffs. Repetition lengths can differ.
            row["one_way_mean_ns"] = sum(v["mean_ns"] * v["iterations"] for v in one_way) / row["one_way_samples_total"]
            row.update({f"{key}_median": median(v[key] for v in one_way) for key in TAILS})
            row.update(p99_ns_min=min(v["p99_ns"] for v in one_way),
                       p99_ns_max=max(v["p99_ns"] for v in one_way),
                       max_ns_worst=max(v["max_ns"] for v in one_way))
            if "ge300" in one_way[0]:
                row.update({key: int(sum(v[key] for v in one_way)) for key in COUNTS})
                for key in ("ge300", "ge500"):
                    row[key + "_per_million"] = round(row[key] * 1e6 / row["one_way_samples_total"], 3)
        writer.writerow(row)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("usage: python3 bench/ping_summary.py results.json [more.json] > summary.csv")
    try:
        write(read(sys.argv[1:]))
    except (OSError, ValueError, KeyError, TypeError) as error:
        sys.exit(f"ping_summary.py: {error}")
