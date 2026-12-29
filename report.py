"""Turn ping_pong and multi_update launches into the CSV tables and charts in results/."""
import argparse
import csv
import json
import re
import sys
import tempfile
from collections import defaultdict
from math import ceil, floor
from pathlib import Path
from statistics import median, quantiles

from ping_summary import both_ways, require_one_schedule
from summarize import real_time_ns

FORMATS = {"raw": "raw", "pack4": "4 per line", "pack6": "6 per line"}
FAMILIES = {"rotating_spaced_": "changing", "spaced_": "reused"}
TITLES = {"changing": "Each message at a new address", "reused": "Every message at the same address"}
# The two speeds are about 45 ns apart.
FAST_GAP_NS = 25
MOST_FAST = 0.7
STATISTICS = ("p50_ns", "p99_ns", "p999_ns")
# Where a repetition's speed shows. p999 is set by slow tails.
SPEED_STATISTICS = ("p50_ns", "p99_ns")
ONE_WAY = re.compile(r"ping/([0-9]+to[0-9]+)/one_way/((?:rotating_)?spaced_)(raw|pack4|pack6|control|failsome_\w+)/([0-9]+)/")
ALONE = re.compile(r"(encode|decode)/(raw|pack4|pack6)/([0-9]+)(?:/|$)")

LIGHT = {"surface": "#ffffff", "ink": "#191919", "muted": "#666666", "grid": "#e7e7e7", "axis": "#c2c2c2",
         "raw": "#257de0", "pack4": "#f47230", "pack6": "#00b894"}
DARK = {"surface": "#191919", "ink": "#efefef", "muted": "#9c9c9c", "grid": "#303030", "axis": "#474747",
        "raw": "#338ced", "pack4": "#e76624", "pack6": "#00a888"}


def iterations(path, schedules):
    result = json.loads(Path(path).read_text())
    require_one_schedule(schedules, path, result)
    rows = result["benchmarks"]
    if any(row.get("error_occurred") for row in rows):
        raise ValueError(f"{path}: contains a failed benchmark")
    return [row for row in rows if row["run_type"] == "iteration"]


def one_way_cells(paths):
    """Every repetition of each case, by launch and direction."""
    cells = defaultdict(lambda: defaultdict(lambda: defaultdict(list)))
    schedules = set()
    for launch, path in enumerate(paths):
        for row in iterations(path, schedules):
            if match := ONE_WAY.match(row["name"]):
                direction, family, policy, count = match.groups()
                for statistic in STATISTICS:
                    cells[FAMILIES[family], policy, int(count), statistic][launch][direction].append(row[statistic])
    return cells


def usual(values):
    """The upper quartile. A repetition settles at one of two speeds, and most take the slower one.
    A median can land on either, depending on how many repetitions happened to be fast."""
    return quantiles(values, n=4, method="inclusive")[2]


def pooled(directions):
    return [value for repetitions in directions.values() for value in repetitions]


def together(launches):
    return [value for directions in launches.values() for value in pooled(directions)]


def overall(launches):
    return usual(together(launches))


def fast_share(launches, statistic):
    """How many repetitions took the faster speed. Near 0.75 the upper quartile would land on it too.
    They are counted from the slower speed, which is the upper quartile. Where speed shows, at p50
    and p99, it is the ninth decile instead if that sits a whole gap higher, because then the
    quartile has itself moved to the faster speed. That needs about a tenth of them slower: of
    45 repetitions it needs 5, of 18 it needs 3. With fewer, this reads as 0, so it never
    reads above 0.9."""
    values = together(launches)
    slower = usual(values)
    if statistic in SPEED_STATISTICS:
        highest = quantiles(values, n=10, method="inclusive")[-1]
        if highest - slower > FAST_GAP_NS:
            slower = highest
    return sum(value < slower - FAST_GAP_NS for value in values) / len(values)


def require_both_directions(cells, launches):
    """A saving means something only between the same launches and directions. So every case needs
    every launch, each with both directions between one pair of cores."""
    pair = sorted({direction for case in cells.values() for launch in case.values() for direction in launch})
    if not both_ways(pair):
        raise ValueError(f"need both directions between one pair of cores, found: {' '.join(pair) or 'none'}")
    for (family, policy, count, _), case in cells.items():
        for launch in range(launches):
            if sorted(case.get(launch, ())) != pair:
                raise ValueError(f"{family} {policy} {count}: launch {launch + 1} lacks a direction")


def one_way_rows(cells, launches):
    require_both_directions(cells, launches)
    for family, policy, count, statistic in sorted(cells):
        baseline = "failsome_raw" if policy.startswith("failsome_") else "raw"
        raw, packed = cells[family, baseline, count, statistic], cells[family, policy, count, statistic]
        if raw.keys() != packed.keys():
            raise ValueError(f"{family} {policy} {count}: launches do not match")
        if (share := fast_share(packed, statistic)) > MOST_FAST and statistic in SPEED_STATISTICS:
            print(f"warning: {family} {policy} {count} {statistic}: {share:.0%} of repetitions were fast; "
                  "run more launches", file=sys.stderr)
        saved = [usual(pooled(raw[launch])) - usual(pooled(packed[launch])) for launch in raw]
        yield {"address": family, "format": policy, "records": count, "statistic": statistic.removesuffix("_ns"),
               "ns": overall(packed), "saving_ns": overall(raw) - overall(packed),
               "saving_min_ns": min(saved), "saving_max_ns": max(saved), "launches": len(saved),
               "fast_share": round(share, 2)}


def alone_rows(paths):
    values = defaultdict(list)
    schedules = set()
    for path in paths:
        for row in iterations(path, schedules):
            if match := ALONE.match(row["run_name"]):
                step, policy, count = match.groups()
                values[step, policy, int(count)].append(real_time_ns(row))
    for (step, policy, count), samples in sorted(values.items()):
        yield {"step": step, "format": policy, "records": count, "median_ns": round(median(samples), 2),
               "min_ns": round(min(samples), 2), "max_ns": round(max(samples), 2)}


def write_csv(path, rows):
    with open(path, "w", newline="") as file:
        writer = csv.DictWriter(file, fieldnames=list(rows[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def chart(cells, family, colours):
    """p99 against message size, one line per format, as a standalone SVG."""
    width, height, left, right, top, bottom = 820, 400, 56, 100, 78, 48
    counts = range(1, 33)
    for policy in FORMATS:
        for n in counts:
            if not cells.get((family, policy, n, "p99_ns")):
                raise ValueError(f"{family} chart: no one-way results for {policy} {n}")
    lines = {policy: [overall(cells[family, policy, n, "p99_ns"]) for n in counts] for policy in FORMATS}
    step = 50
    low = floor(min(map(min, lines.values())) / step) * step
    high = ceil(max(map(max, lines.values())) / step) * step
    x = lambda count: left + (count - 1) * (width - left - right) / (counts[-1] - 1)
    y = lambda ns: height - bottom - (ns - low) * (height - top - bottom) / (high - low)
    text = lambda at_x, at_y, words, colour="muted", extra="": (
        f'<text x="{at_x:.1f}" y="{at_y:.1f}" fill="{colours[colour]}" {extra}>{words}</text>')

    out = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" role="img" '
           f'font-family="system-ui, sans-serif" font-size="12">',
           f"<title>{TITLES[family]}: 99th percentile one-way time by message size</title>",
           f'<rect width="{width}" height="{height}" fill="{colours["surface"]}"/>',
           text(left, 24, TITLES[family], "ink", 'font-size="16" font-weight="600"'),
           text(left, 44, "99th percentile one-way time between two cores, ns, at the usual speed (lower is better)")]
    for ns in range(low, high + 1, step):
        colour = colours["axis" if ns == low else "grid"]
        out.append(f'<path d="M{left} {y(ns):.1f}H{width - right}" stroke="{colour}"/>')
        out.append(text(left - 8, y(ns) + 4, ns, extra='text-anchor="end"'))
    for count in (1, 4, 8, 12, 16, 20, 24, 28, 32):
        out.append(text(x(count), height - bottom + 18, count, extra='text-anchor="middle"'))
    out.append(text((left + width - right) / 2, height - 8, "records in the message", extra='text-anchor="middle"'))
    for index, (policy, label) in enumerate(FORMATS.items()):
        key = left + index * 110
        out.append(f'<path d="M{key} 62h18" stroke="{colours[policy]}" stroke-width="2"/>')
        out.append(text(key + 24, 66, label))
        points = "L".join(f"{x(n):.1f} {y(ns):.1f}" for n, ns in zip(counts, lines[policy]))
        out.append(f'<path d="M{points}" fill="none" stroke="{colours[policy]}" stroke-width="2" stroke-linejoin="round"/>')
    # Name each line at its end, nudged apart where the ends meet.
    previous = 0
    for policy in sorted(FORMATS, key=lambda name: -lines[name][-1]):
        end = y(lines[policy][-1])
        previous = max(end + 4, previous + 15)
        out.append(f'<circle cx="{x(32):.1f}" cy="{end:.1f}" r="4" fill="{colours[policy]}" '
                   f'stroke="{colours["surface"]}" stroke-width="2"/>')
        out.append(text(x(32) + 10, previous, f"{FORMATS[policy]} {lines[policy][-1]:.0f}", "ink"))
    return "\n".join([*out, "</svg>", ""])


def write_results(one_way, alone, out):
    """Make every table and chart before writing any, so that a failure leaves the old files."""
    cells = one_way_cells(one_way)
    tables = {"one-way.csv": list(one_way_rows(cells, len(one_way))), "pack-unpack.csv": list(alone_rows(alone))}
    for name, rows in tables.items():
        if not rows:
            raise ValueError(f"nothing to put in {name}")
    charts = {f"{family}-{theme}.svg": chart(cells, family, colours)
              for family in FAMILIES.values() for theme, colours in (("light", LIGHT), ("dark", DARK))}
    out.mkdir(exist_ok=True)
    for name, rows in tables.items():
        write_csv(out / name, rows)
    for name, svg in charts.items():
        (out / name).write_text(svg)


def self_test():
    def cells_of(*speeds):
        return {0: {"1to2": list(speeds)}}

    assert fast_share(cells_of(*[100] * 8, *[145] * 2), "p99_ns") == 0.8
    assert fast_share(cells_of(*[100] * 2, *[145] * 8), "p50_ns") == 0.2
    assert fast_share(cells_of(*[100] * 10), "p50_ns") == 0
    assert fast_share(cells_of(*[100] * 5, *[145] * 4, 160), "p50_ns") == 0.5   # a little above is not another speed
    assert fast_share(cells_of(*[100] * 8, *[145] * 2), "p999_ns") == 0         # a slow tail is not a speed

    def one_way(path, directions=("1to2", "2to1"), packed_directions=("1to2", "2to1"), schedule="one"):
        rows = [{"name": f"ping/{direction}/one_way/{family}{policy}/{count}/manual_time", "run_type": "iteration",
                 **{statistic: 140 if policy == "raw" else 95 for statistic in STATISTICS}}
                for family in FAMILIES for policy in FORMATS for count in range(1, 33)
                for direction in (directions if policy == "raw" else packed_directions)]
        path.write_text(json.dumps({"context": {"input_schedule": schedule}, "benchmarks": rows}))
        return path

    def alone(path, name="encode/raw/1", real_time=0.5, time_unit="us"):
        row = {"run_name": name, "run_type": "iteration", "real_time": real_time, "time_unit": time_unit}
        path.write_text(json.dumps({"benchmarks": [row]}))
        return path

    def refused(message, *arguments):
        try:
            write_results(*arguments)
        except ValueError as error:
            assert message in str(error), error
        else:
            raise AssertionError(f"not refused: {message}")

    with tempfile.TemporaryDirectory() as folder:
        folder = Path(folder)
        both = one_way(folder / "both.json")
        timed = alone(folder / "alone.json")
        out = folder / "out"
        write_results([both], [timed], out)
        assert (out / "pack-unpack.csv").read_text().splitlines()[1] == "encode,raw,1,500.0,500.0,500.0"
        written = {path.name: path.read_bytes() for path in out.iterdir()}
        assert len(written) == 6
        refused("pack-unpack.csv", [both], [alone(folder / "stream.json", "stream/raw/1")], out)
        refused("both directions", [one_way(folder / "one.json", ("1to2",), ("1to2",))], [timed], out)
        refused("lacks a direction", [one_way(folder / "crossed.json", ("1to2",), ("2to1",))], [timed], out)
        refused("lacks a direction", [both, one_way(folder / "half.json", ("1to2",), ("1to2",))], [timed], out)
        refused("different input schedules", [both, one_way(folder / "other.json", schedule="another")], [timed], out)
        assert {path.name: path.read_bytes() for path in out.iterdir()} == written
    print("self-test passed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--one-way", nargs="+", help="ping_pong results.json, one per launch")
    parser.add_argument("--alone", nargs="+", help="multi_update results.json, one per launch")
    parser.add_argument("--out", type=Path, default=Path("results"))
    parser.add_argument("--self-test", action="store_true")
    options = parser.parse_args()
    if options.self_test:
        return self_test()
    if not (options.one_way and options.alone):
        parser.error("give --one-way and --alone, or --self-test")
    try:
        write_results(options.one_way, options.alone, options.out)
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.exit(1, f"report.py: {error}\n")


if __name__ == "__main__":
    main()
