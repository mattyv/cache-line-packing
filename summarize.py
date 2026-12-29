"""Summarize Google Benchmark iteration samples without pairing repetitions."""
import csv
import json
import math
import re
import sys
from collections import defaultdict
from statistics import median

NAME = re.compile(r"((?:direct_)?(?:latency|stream|encode|decode))/(raw|auto|tight|(?:failfirst|faillast)_(?:auto|tight))/([0-9]+)(?:/(?:manual_time|real_time))?")
TRANSPORT = re.compile(r"transport/(3|4|6|7)(?:/manual_time)?")
DIAGNOSTICS = ("queued_lines", "full_waits", "empty_waits", "head_reads", "tail_reads")
TAILS = ("p50_ns", "p90_ns", "p95_ns", "p99_ns", "p999_ns", "p9999_ns", "p99999_ns", "max_ns")
METRICS = {"latency": ("p50_ns", "p99_ns"),
           "stream": ("Mupdates_s",), "encode": ("real_time_ns",),
           "decode": ("real_time_ns",), "direct_latency": ("p50_ns", "p99_ns"),
           "direct_stream": ("Mupdates_s",), "direct_encode": ("real_time_ns",),
           "direct_decode": ("real_time_ns",), "transport": ("p50_ns", "p99_ns")}


def number(row, key, *, positive=False):
    value = row[key]
    if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value):
        raise ValueError(f"invalid {key}: {value!r}")
    if value < 0 or (positive and value == 0):
        raise ValueError(f"invalid {key}: {value!r}")
    return value


def read(paths):
    samples = defaultdict(list)
    latency_format = None
    for path in paths:
        with open(path) as f:
            rows = json.load(f)["benchmarks"]
        for row in rows:
            if row.get("error_occurred"):
                raise ValueError(f"{path}: benchmark error: {row.get('error_message', row.get('name'))}")
            if row.get("run_type") == "aggregate":
                continue
            if row.get("run_type") != "iteration":
                raise ValueError(f"{path}: unknown run type: {row.get('run_type')!r}")
            name = row.get("run_name", row["name"])
            match = NAME.fullmatch(name)
            transport = TRANSPORT.fullmatch(name)
            if transport:
                mode, policy, n = "transport", "transport", int(transport[1])
            elif match and 1 <= int(match[3]) <= 32:
                mode, policy, n = match[1], match[2], int(match[3])
            else:
                raise ValueError(f"{path}: unexpected benchmark name: {row.get('name')!r}")
            iterations = number(row, "iterations", positive=True)
            if mode in ("latency", "direct_latency", "transport"):
                extra = set(TAILS) - set(METRICS[mode])
                present = extra.intersection(row)
                if present and present != extra:
                    raise ValueError(f"{path}: incomplete latency tail counters")
                current_format = TAILS if present else METRICS[mode]
                if latency_format is not None and latency_format != current_format:
                    raise ValueError(f"{path}: mixed old and new latency tail formats")
                latency_format = current_format
                values = {key: number(row, key) for key in current_format}
                if any(values[a] > values[b] for a, b in zip(current_format, current_format[1:])):
                    raise ValueError(f"{path}: nonmonotone latency tail counters")
                overflow = number(row, "overflow")
                if iterations != int(iterations) or overflow != int(overflow) or overflow > iterations:
                    raise ValueError(f"{path}: invalid latency sample or overflow count")
                values.update(iterations=iterations, overflow=overflow)
            elif mode in ("stream", "direct_stream"):
                values = {"Mupdates_s": number(row, "items_per_second", positive=True) / 1e6}
                values.update({key: number(row, key) for key in DIAGNOSTICS})
            else:
                unit = row["time_unit"]
                scale = {"ns": 1, "us": 1e3, "ms": 1e6, "s": 1e9}[unit]
                values = {"real_time_ns": number(row, "real_time", positive=True) * scale}
            samples[mode, n, policy].append(values)
    if not samples:
        raise ValueError("no benchmark iteration samples")
    return samples


def policies(samples):
    """The usual columns, then one group for each other policy the files hold."""
    usual = ("raw", "auto", "transport")
    return (*usual, *sorted({policy for _, _, policy in samples} - set(usual)))


def write(samples):
    fields = ["mode", "updates", "lines"]
    for policy in policies(samples):
        for metric in (*TAILS, "Mupdates_s", "real_time_ns"):
            fields.extend(f"{policy}_{metric}_{stat}" for stat in ("median", "min", "max"))
        fields.extend((f"{policy}_samples_total", f"{policy}_overflow_total"))
        fields.extend(f"{policy}_{metric}_median" for metric in DIAGNOSTICS)
    writer = csv.DictWriter(sys.stdout, fieldnames=fields, lineterminator="\n")
    writer.writeheader()
    for mode, n in sorted({(mode, n) for mode, n, _ in samples}, key=lambda x: (list(METRICS).index(x[0]), x[1])):
        row = {"mode": mode, "lines" if mode == "transport" else "updates": n}
        for policy in policies(samples):
            values = samples.get((mode, n, policy), [])
            if not values:
                continue
            metrics = [metric for metric in TAILS if metric in values[0]] if mode in ("latency", "direct_latency", "transport") else METRICS[mode]
            for metric in metrics:
                numbers = [sample[metric] for sample in values]
                for stat, fn in (("median", median), ("min", min), ("max", max)):
                    row[f"{policy}_{metric}_{stat}"] = fn(numbers)
            if mode in ("latency", "direct_latency", "transport"):
                row[f"{policy}_samples_total"] = sum(sample["iterations"] for sample in values)
                row[f"{policy}_overflow_total"] = sum(sample["overflow"] for sample in values)
            elif mode in ("stream", "direct_stream"):
                for metric in DIAGNOSTICS:
                    row[f"{policy}_{metric}_median"] = median(sample[metric] for sample in values)
        writer.writerow(row)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("usage: python3 summarize.py results.json [more.json] > summary.csv")
    try:
        write(read(sys.argv[1:]))
    except (OSError, ValueError, KeyError, TypeError) as error:
        sys.exit(f"summarize.py: {error}")
