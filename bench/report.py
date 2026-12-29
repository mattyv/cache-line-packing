"""Turn ping_pong and multi_update launches into the CSV tables and charts in results/, and then
write docs/results.md from everything there."""
import argparse
import csv
import io
import json
import re
import sys
import tempfile
from collections import defaultdict
from math import ceil, floor
from pathlib import Path
from statistics import median, quantiles

import results_page
from ping_summary import both_ways, require_one_schedule
from summarize import real_time_ns

FORMATS = {"raw": "raw", "pack4": "4 per line", "pack6": "6 per line"}
FAMILIES = {"rotating_spaced_": "changing", "spaced_": "reused"}
TITLES = {"changing": "Each message at a new address", "reused": "Every message at the same address"}
# The two speeds are about 45 ns apart.
FAST_GAP_NS = 25
STATISTICS = ("mean", "p50_ns", "p90_ns", "p95_ns", "p99_ns", "p999_ns", "p9999_ns", "p99999_ns", "max_ns")
COUNTS = ("iterations", "ge300", "ge500")
BY_LAUNCH = ("p50_ns", "p99_ns", "p999_ns")
# The charts of each family: the statistic, its name and the file name's suffix.
CHARTS = {"p50_ns": ("median", "-p50"), "p99_ns": ("99th percentile", ""),
          "p999_ns": ("99.9th percentile", "-p999"), "p9999_ns": ("99.99th percentile", "-p9999")}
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
                for statistic in (*STATISTICS, *COUNTS):
                    value = real_time_ns(row) if statistic == "mean" else row[statistic]
                    cells[FAMILIES[family], policy, int(count), statistic][launch][direction].append(value)
    return cells


def usual(values):
    """The upper quartile. A repetition settles at one of two speeds, and most take the slower one.
    A median can land on either, depending on how many repetitions happened to be fast."""
    return quantiles(values, n=4, method="inclusive")[2]


def pooled(directions):
    return [value for repetitions in directions.values() for value in repetitions]


def together(launches):
    return [value for directions in launches.values() for value in pooled(directions)]


def summary(values, statistic):
    """One number for many repetitions: the worst message of all, or else the usual value."""
    return max(values) if statistic == "max_ns" else usual(values)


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
        if statistic not in STATISTICS:
            continue
        baseline = "failsome_raw" if policy.startswith("failsome_") else "raw"
        raw, packed = cells[family, baseline, count, statistic], cells[family, policy, count, statistic]
        if raw.keys() != packed.keys():
            raise ValueError(f"{family} {policy} {count}: launches do not match")
        if (share := fast_share(packed, statistic)) > results_page.MOST_FAST and statistic in SPEED_STATISTICS:
            print(f"warning: {family} {policy} {count} {statistic}: {share:.0%} of repetitions were fast; "
                  "run more launches", file=sys.stderr)
        saved = [summary(pooled(raw[launch]), statistic) - summary(pooled(packed[launch]), statistic)
                 for launch in raw]
        value = summary(together(packed), statistic)
        numbers = {"ns": value, "saving_ns": summary(together(raw), statistic) - value,
                   "saving_min_ns": min(saved), "saving_max_ns": max(saved)}
        if statistic == "mean":
            numbers = {column: round(number, 2) for column, number in numbers.items()}
        yield {"address": family, "format": policy, "records": count, "statistic": statistic.removesuffix("_ns"),
               **numbers, "launches": len(saved), "fast_share": "" if statistic == "max_ns" else round(share, 2)}


def launch_rows(cells):
    for family, policy, count, statistic in sorted(cells):
        if statistic in BY_LAUNCH:
            for launch, directions in sorted(cells[family, policy, count, statistic].items()):
                for direction, values in sorted(directions.items()):
                    yield {"address": family, "format": policy, "records": count,
                           "statistic": statistic.removesuffix("_ns"), "launch": launch + 1,
                           "direction": direction.replace("to", "\u2192"), "ns": usual(values)}


def slow_rows(cells):
    """How often a message was slow, and how many messages the repetitions timed."""
    for family, policy, count, statistic in sorted(cells):
        if statistic == "iterations":
            messages = together(cells[family, policy, count, statistic])
            per_million = {limit: sum(together(cells[family, policy, count, f"ge{limit}"])) / sum(messages) * 1e6
                           for limit in (300, 500)}
            yield {"address": family, "format": policy, "records": count,
                   **{f"over_{limit}ns_per_million": round(share, 2) for limit, share in per_million.items()},
                   "repetitions": len(messages), "fewest_messages": min(messages), "most_messages": max(messages)}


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


def csv_text(rows):
    text = io.StringIO()
    writer = csv.DictWriter(text, fieldnames=list(rows[0]), lineterminator="\n")
    writer.writeheader()
    writer.writerows(rows)
    return text.getvalue()


# ---- SVG: the pieces of a chart, which queue_report.py draws with too. ----
THEMES = (("light", LIGHT), ("dark", DARK))


def writer(colours):
    return lambda at_x, at_y, words, colour="muted", extra="": (
        f'<text x="{at_x:.1f}" y="{at_y:.1f}" fill="{colours[colour]}" {extra}>{words}</text>')


def opening(colours, width, height, left, description, heading, subtitle):
    text = writer(colours)
    return [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" role="img" '
            f'font-family="system-ui, sans-serif" font-size="12">',
            f"<title>{description}</title>",
            f'<rect width="{width}" height="{height}" fill="{colours["surface"]}"/>',
            text(left, 24, heading, "ink", 'font-size="16" font-weight="600"'),
            text(left, 44, subtitle)]


def gridline(colours, left, right_x, at_y, words, is_axis):
    return [f'<path d="M{left} {at_y:.1f}H{right_x}" stroke="{colours["axis" if is_axis else "grid"]}"/>',
            writer(colours)(left - 8, at_y + 4, words, extra='text-anchor="end"')]


def legend_entry(colours, at_x, policy, label):
    return [f'<path d="M{at_x} 62h18" stroke="{colours[policy]}" stroke-width="2"/>',
            writer(colours)(at_x + 24, 66, label)]


def polyline(colours, policy, points):
    path = "L".join(f"{at_x:.1f} {at_y:.1f}" for at_x, at_y in points)
    return f'<path d="M{path}" fill="none" stroke="{colours[policy]}" stroke-width="2" stroke-linejoin="round"/>'


def dot(colours, policy, at_x, at_y):
    return (f'<circle cx="{at_x:.1f}" cy="{at_y:.1f}" r="4" fill="{colours[policy]}" '
            f'stroke="{colours["surface"]}" stroke-width="2"/>')


def chart(cells, family, statistic, colours):
    """One statistic against message size, one line per format, as a standalone SVG."""
    name = CHARTS[statistic][0]
    width, height, left, right, top, bottom = 820, 400, 56, 100, 78, 48
    counts = range(1, 33)
    for policy in FORMATS:
        for n in counts:
            if not cells.get((family, policy, n, statistic)):
                raise ValueError(f"{family} chart: no one-way results for {policy} {n}")
    lines = {policy: [usual(together(cells[family, policy, n, statistic])) for n in counts] for policy in FORMATS}
    span = max(map(max, lines.values())) - min(map(min, lines.values()))
    step = next((step for step in (50, 100, 200, 500, 1000) if span <= 8 * step), 5000)
    low = floor(min(map(min, lines.values())) / step) * step
    high = ceil(max(map(max, lines.values())) / step) * step
    x = lambda count: left + (count - 1) * (width - left - right) / (counts[-1] - 1)
    y = lambda ns: height - bottom - (ns - low) * (height - top - bottom) / (high - low)
    text = writer(colours)

    out = opening(colours, width, height, left, f"{TITLES[family]}: {name} one-way time by message size",
                  TITLES[family],
                  f"{name[0].upper()}{name[1:]} one-way time between two cores, ns, at the usual speed (lower is better)")
    for ns in range(low, high + 1, step):
        out += gridline(colours, left, width - right, y(ns), ns, ns == low)
    for count in (1, 4, 8, 12, 16, 20, 24, 28, 32):
        out.append(text(x(count), height - bottom + 18, count, extra='text-anchor="middle"'))
    out.append(text((left + width - right) / 2, height - 8, "records in the message", extra='text-anchor="middle"'))
    for index, (policy, label) in enumerate(FORMATS.items()):
        out += legend_entry(colours, left + index * 110, policy, label)
        out.append(polyline(colours, policy, [(x(n), y(ns)) for n, ns in zip(counts, lines[policy])]))
    # Name each line at its end, nudged apart where the ends meet.
    previous = 0
    for policy in sorted(FORMATS, key=lambda name: -lines[name][-1]):
        end = y(lines[policy][-1])
        previous = max(end + 4, previous + 15)
        out.append(dot(colours, policy, x(32), end))
        out.append(text(x(32) + 10, previous, f"{FORMATS[policy]} {lines[policy][-1]:.0f}", "ink"))
    return "\n".join([*out, "</svg>", ""])


def write_results(one_way, alone, out):
    """Make every table, chart and the page before writing any, so that a failure leaves the old files.
    The page also shows the tables in out that other runs made."""
    cells = one_way_cells(one_way)
    tables = {"one-way.csv": list(one_way_rows(cells, len(one_way))), "by-launch.csv": list(launch_rows(cells)),
              "slow.csv": list(slow_rows(cells)), "pack-unpack.csv": list(alone_rows(alone))}
    for name, rows in tables.items():
        if not rows:
            raise ValueError(f"nothing to put in {name}")
    files = {name: csv_text(rows) for name, rows in tables.items()}
    for family in FAMILIES.values():
        for statistic, (_, suffix) in CHARTS.items():
            for theme, colours in THEMES:
                files[f"{family}{suffix}-{theme}.svg"] = chart(cells, family, statistic, colours)
    page = results_page.page(lambda name: files[name] if name in files else (out / name).read_text(), out.name)
    out.mkdir(exist_ok=True)
    for name, text in files.items():
        (out / name).write_text(text)
    (out.parent / "docs").mkdir(exist_ok=True)
    (out.parent / "docs" / "results.md").write_text(page)


def self_test():
    def cells_of(*speeds):
        return {0: {"1to2": list(speeds)}}

    assert fast_share(cells_of(*[100] * 8, *[145] * 2), "p99_ns") == 0.8
    assert fast_share(cells_of(*[100] * 2, *[145] * 8), "p50_ns") == 0.2
    assert fast_share(cells_of(*[100] * 10), "p50_ns") == 0
    assert fast_share(cells_of(*[100] * 5, *[145] * 4, 160), "p50_ns") == 0.5   # a little above is not another speed
    assert fast_share(cells_of(*[100] * 8, *[145] * 2), "p999_ns") == 0         # a slow tail is not a speed

    def one_way(path, directions=("1to2", "2to1"), packed_directions=("1to2", "2to1"), schedule="one"):
        rows = []
        for family in FAMILIES:
            for policy in (*FORMATS, "control", *(results_page.FAILING if family == "spaced_" else ())):
                time = 140 if policy.endswith("raw") else 95
                for count in range(1, 33):
                    for direction in (directions if policy == "raw" else packed_directions):
                        rows += [{"name": f"ping/{direction}/one_way/{family}{policy}/{count}/manual_time",
                                  "run_type": "iteration", "real_time": time + 0.5, "time_unit": "ns",
                                  **{statistic: time for statistic in STATISTICS[1:]}, "max_ns": time + extra,
                                  "iterations": 500_000, "ge300": 5, "ge500": 1} for extra in (0, 900)]
        path.write_text(json.dumps({"context": {"input_schedule": schedule}, "benchmarks": rows}))
        return path

    def alone(path, steps=("encode", "decode"), real_time=0.5, time_unit="us"):
        rows = [{"run_name": f"{step}/{policy}/{count}", "run_type": "iteration", "real_time": real_time,
                 "time_unit": time_unit}
                for step in steps for policy in FORMATS for count in range(1, 33)]
        path.write_text(json.dumps({"benchmarks": rows}))
        return path

    def other_tables(out):
        out.mkdir()
        (out / "addresses.csv").write_text("records,addresses,format,statistic,ns\n" + "".join(
            f"6,1,{policy},{statistic},150\n" for policy in ("raw", "pack6") for statistic in ("p50", "p99")))
        (out / "simple-functions.csv").write_text(
            "run,sender,receiver,records,bytes_copied,bytes_packed,copy_p50_ns,copy_p99_ns,"
            "packed_p50_ns,packed_p99_ns,saving_p99_ns,verdict\n1,4,5,3,72,64,200,220,160,176,44,pack\n")
        (out / "core-to-core.csv").write_text(",\n45.5,\n")
        (out / "queue.csv").write_text("test,size,format,load,reader_work,rows\n")     # no sizes, no tables

    def refused(message, *arguments):
        try:
            write_results(*arguments)
        except (OSError, ValueError) as error:
            assert message in str(error), error
        else:
            raise AssertionError(f"not refused: {message}")

    def contents(folder):
        return {str(path.relative_to(folder)): path.read_bytes() for path in folder.rglob("*") if path.is_file()}

    def line_of(path, start):
        return next(line for line in path.read_text().splitlines() if line.startswith(start))

    with tempfile.TemporaryDirectory() as folder:
        folder = Path(folder)
        both = one_way(folder / "both.json")
        timed = alone(folder / "alone.json")
        out = folder / "site" / "results"
        out.parent.mkdir()
        refused("addresses.csv", [both], [timed], out)          # the page needs it
        assert not out.exists()
        other_tables(out)
        write_results([both], [timed], out)
        assert line_of(out / "pack-unpack.csv", "encode,raw,1,") == "encode,raw,1,500.0,500.0,500.0"
        assert line_of(out / "one-way.csv", "changing,pack6,1,p99,") == "changing,pack6,1,p99,95.0,45.0,45.0,45.0,1,0.0"
        assert line_of(out / "one-way.csv", "changing,pack6,1,max,") == "changing,pack6,1,max,995,45,45,45,1,"
        assert line_of(out / "one-way.csv", "changing,pack6,1,mean,") == "changing,pack6,1,mean,95.5,45.0,45.0,45.0,1,0.0"
        assert line_of(out / "by-launch.csv", "changing,raw,1,p99,1,1\u2192") == "changing,raw,1,p99,1,1\u21922,140.0"
        assert line_of(out / "slow.csv", "changing,raw,1,") == "changing,raw,1,10.0,2.0,4,500000,500000"
        page = out.parent / "docs" / "results.md"
        assert "| 1 | 96 |" + " 95 |" * 7 + " 995 |" in page.read_text().splitlines()      # mean to worst
        assert "| 1 |" + " 45 |" * 8 in page.read_text().splitlines()                     # saved
        assert "slowest 50 to 50" in page.read_text()
        assert all((page.parent / link).is_file()
                   for link in re.findall(r'(?:src|srcset)="([^"]+)"', page.read_text()))
        written = contents(out.parent)
        assert len(written) == 4 + 4 + 16 + 1
        refused("pack-unpack.csv", [both], [alone(folder / "stream.json", ("stream",))], out)
        refused("both directions", [one_way(folder / "one.json", ("1to2",), ("1to2",))], [timed], out)
        refused("lacks a direction", [one_way(folder / "crossed.json", ("1to2",), ("2to1",))], [timed], out)
        refused("lacks a direction", [both, one_way(folder / "half.json", ("1to2",), ("1to2",))], [timed], out)
        refused("different input schedules", [both, one_way(folder / "other.json", schedule="another")], [timed], out)
        (out / "core-to-core.csv").unlink()
        refused("core-to-core.csv", [both], [timed], out)
        del written["results/core-to-core.csv"]
        assert contents(out.parent) == written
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
