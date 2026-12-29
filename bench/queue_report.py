"""Turn queue_bench launches into results/queue.csv and its charts, which results_page.py shows in
docs/results.md."""
import argparse
import csv
import io
import tempfile
from collections import Counter, defaultdict
from itertools import product
from math import ceil, floor, log10
from pathlib import Path
from statistics import median

from ping_summary import both_ways
from report import THEMES, csv_text, dot, gridline, legend_entry, opening, polyline, usual, writer
from results_page import QUEUE_CHART_SIZES, fell_behind

FORMATS = ("raw", "pack4", "pack6", "control")
# The rates of the rate test, as percentages of what raw can carry: default_percentages in queue_bench.cpp.
LOADS = (25, 50, 70, 80, 90, 95, 100, 105, 110, 125, 150)
# Up to this load the table also gives how far apart the launches are.
SPREAD_UP_TO = 90
PERCENTILES = ("p50", "p90", "p99", "p999", "p9999")
SPREAD = ("p50", "p99")
LIMITS = ("none", "reader", "writer", "both")
TESTS = ("one", "rate", "flat", "capacity")
# The formats in the charts, and the sizes of the flat chart.
CHARTED = {"raw": "raw", "pack4": "4 per line", "pack6": "6 per line"}
FLAT_SIZES = (4, 8, 16, 32)
WIDTH, HEIGHT, LEFT = 820, 440, 64
# The chart for a first reader: one size, two formats, and loads named in plain words.
SIMPLE_SIZE = 16
SIMPLE_FORMATS = {"raw": "plain copy", "pack6": "packed, 6 per line"}
SIMPLE_LOADS = {25: "quiet (25% load)", 50: "half busy (50%)", 90: "nearly full (90%)"}
COLUMNS = ("test", "size", "format", "load", "reader_work", "rows", "mean", *PERCENTILES, "worst",
           *(f"{name}_{end}" for name in SPREAD for end in ("low", "high")),
           "asked_rate", "rate", "rate_min", "rate_max", "full_share", *(f"limit_{limit}" for limit in LIMITS))


# ---- Reading: the only code that knows queue_bench's CSV. A case is one row of the summary:
# test, size, format, load and reader_work. A launch is one file, so one direction. ----
def load_of(row, raw_capacity):
    """The rate asked for, as the percentage of raw's capacity it was made from."""
    asked = float(row["asked_rate"])
    for load in LOADS:
        if abs(asked - raw_capacity * load / 100) <= 1.5:   # both were printed as whole numbers, and the load multiplies the error
            return load
    raise ValueError(f"{row['size']} records: rate {asked:.0f} is no known percentage of {raw_capacity:.0f}")


def only(values, what):
    if len(found := set(values)) != 1:
        raise ValueError(f"{what}: expected one value, found {len(found)}")
    return found.pop()


def read_launch(path):
    """The launch's direction, its repetitions by case, and each format's capacity at each size."""
    with open(path, newline="") as file:
        rows = list(csv.DictReader(file))
    rates = [row for row in rows if row["test"] == "rate"]
    capacities = {(int(size), policy): only((float(row["capacity"]) for row in rates
                                             if (row["size"], row["format"]) == (size, policy)),
                                            f"{path}: capacity at {size} records, {policy}")
                  for size, policy in {(row["size"], row["format"]) for row in rates}}
    cases = defaultdict(list)
    for row in rows:
        size = int(row["size"])
        load = load_of(row, capacities[size, "raw"]) if row["test"] == "rate" else ""
        cases[row["test"], size, row["format"], load, int(row["reader_work"])].append(row)
    return only((row["direction"] for row in rows), f"{path}: direction"), cases, capacities


def numbers(rows, column):
    return [float(row[column]) for row in rows]


# ---- Completeness. ----
def require_both_directions(directions):
    launches = Counter(directions)
    if not both_ways(sorted(launches)) or len(set(launches.values())) != 1:
        raise ValueError("need as many launches in each direction between one pair of cores, "
                         f"found: {dict(launches)}")


def expected_cases(cases):
    """Every case a launch should have, for the sizes and reader work seen in any of them."""
    sizes = {size for _, size, _, _, _ in cases}
    works = {work for test, _, _, _, work in cases if test == "flat"}
    return {*product(("one",), sizes, FORMATS, ("",), (0,)),
            *product(("rate",), sizes, FORMATS, LOADS, (0,)),
            *product(("flat",), sizes, FORMATS, ("",), works)}


def require_complete(paths, launches):
    found = {case for _, cases, _ in launches for case in cases}
    expected = expected_cases(found)
    if unknown := found - expected:
        raise ValueError(f"unexpected case: {next(iter(unknown))}")
    repetitions = max(len(rows) for _, cases, _ in launches for rows in cases.values())
    for path, (_, cases, _) in zip(paths, launches):
        for case in sorted(expected, key=str):
            if len(cases.get(case, ())) != repetitions:
                raise ValueError(f"{path}: {case} has {len(cases.get(case, ()))} of {repetitions} repetitions")


# ---- Summaries. ----
def rounded(value):
    return round(value, 2)


def time_summary(launches):
    """The usual value of each time over all repetitions, and the single slowest message."""
    rows = [row for launch in launches for row in launch]
    return {**{name: rounded(usual(numbers(rows, name))) for name in ("mean", *PERCENTILES)},
            "worst": int(max(numbers(rows, "max")))}


def spread(launches):
    """The lowest and highest of the launches' medians."""
    result = {}
    for name in SPREAD:
        medians = [median(numbers(rows, name)) for rows in launches]
        result[f"{name}_low"], result[f"{name}_high"] = rounded(min(medians)), rounded(max(medians))
    return result


def rate_summary(rows):
    limits = Counter(row["limit"] for row in rows)
    if unknown := set(limits) - set(LIMITS):
        raise ValueError(f"unknown limit: {unknown}")
    return {"asked_rate": round(median(numbers(rows, "asked_rate"))),
            "rate": round(median(numbers(rows, "achieved_rate"))),
            **{f"limit_{limit}": limits[limit] for limit in LIMITS}}


def range_of_rates(rates):
    return {"rate": round(median(rates)), "rate_min": round(min(rates)), "rate_max": round(max(rates))}


def case_summary(case, launches):
    """One row. launches holds the repetitions of the case, a list for each launch."""
    test, _, _, load, _ = case
    rows = [row for launch in launches for row in launch]
    summary = {"rows": len(rows)}
    if test == "flat":
        summary |= range_of_rates(numbers(rows, "achieved_rate"))
        summary["full_share"] = round(median(numbers(rows, "full_share")), 4)
    else:
        summary |= time_summary(launches)
        if test == "rate":
            summary |= rate_summary(rows)
        if test == "one" or load <= SPREAD_UP_TO:
            summary |= spread(launches)
    return summary


def table_row(case, summary):
    test, size, policy, load, work = case
    return {**dict.fromkeys(COLUMNS, ""), "test": test, "size": size, "format": policy, "load": load,
            "reader_work": work, **summary}


def table_order(row):
    return (TESTS.index(row["test"]), row["reader_work"] or 0, row["size"], FORMATS.index(row["format"]),
            row["load"] or 0)


def summary_rows(paths):
    launches = [read_launch(path) for path in paths]
    require_both_directions([direction for direction, _, _ in launches])
    require_complete(paths, launches)
    _, first_cases, first_capacities = launches[0]
    rows = [table_row(case, case_summary(case, [cases[case] for _, cases, _ in launches])) for case in first_cases]
    for size, policy in first_capacities:
        rates = [capacities[size, policy] for _, _, capacities in launches]
        rows.append(table_row(("capacity", size, policy, "", ""), {"rows": len(rates), **range_of_rates(rates)}))
    return sorted(rows, key=table_order)


# ---- Charts, drawn from the rows of queue.csv. ----
def time_words(ns):
    return f"{ns / 1000:g} \u00b5s" if ns >= 1000 else f"{ns:g} ns"


def log_ticks(low, high):
    """1, 2 and 5 times each power of ten, from the last at or below low to the first at or above high."""
    ticks = [digit * 10 ** power for power in range(floor(log10(low)), ceil(log10(high)) + 1)
             for digit in (1, 2, 5)]
    return [tick for tick in ticks
            if max(t for t in ticks if t <= low) <= tick <= min(t for t in ticks if t >= high)]


def unbroken_runs(loads, values):
    """The stretches of (load, value) with no load missing a value between."""
    runs = [[]]
    for load in loads:
        if load in values:
            runs[-1].append((load, values[load]))
        else:
            runs.append([])
    return [run for run in runs if run]


def load_chart(cells, size, colours):
    """The 99th percentile against load. A load where a format fell behind has no value: the line breaks
    there, and a ring in the lane above the plot says so."""
    right, top, bottom, lane = 124, 118, 48, 90
    loads = [load for load in LOADS if load <= SPREAD_UP_TO]
    rows = {(policy, load): cells["rate", size, policy, load, 0] for policy in CHARTED for load in loads}
    values = {policy: {load: float(rows[policy, load]["p99"]) for load in loads
                       if not fell_behind(rows[policy, load])} for policy in CHARTED}
    shown = [value for line in values.values() for value in line.values()]
    if not shown:
        raise ValueError(f"{size} records: every format fell behind at every load, so there is no chart")
    ticks = log_ticks(min(shown), max(shown))
    x = lambda load: LEFT + 16 + (load - loads[0]) * (WIDTH - LEFT - 16 - right) / (loads[-1] - loads[0])
    y = lambda ns: HEIGHT - bottom - log10(ns / ticks[0]) * (HEIGHT - top - bottom) / log10(ticks[-1] / ticks[0])
    text = writer(colours)
    title = f"Through a queue: {size} records in a message"
    out = opening(colours, WIDTH, HEIGHT, LEFT, f"{title}, 99th percentile time by load", title,
                  "99th percentile time (upper quartile of the repetitions), log scale (lower is better)")
    for index, (policy, label) in enumerate(CHARTED.items()):
        out += legend_entry(colours, LEFT + index * 110, policy, label)
    for ns in ticks:
        out += gridline(colours, LEFT, WIDTH - right, y(ns), time_words(ns), ns == ticks[0])
    for load in loads:
        out.append(text(x(load), HEIGHT - bottom + 18, f"{load}%", extra='text-anchor="middle"'))
    out.append(text((LEFT + WIDTH - right) / 2, HEIGHT - 8, "how busy the queue is: load, as a share of what raw can carry",
                    extra='text-anchor="middle"'))
    if any(load not in values[policy] for policy in CHARTED for load in loads):
        out.append(text(WIDTH - right + 22, lane + 4, "falls behind"))
    ends = []
    for place, (policy, label) in enumerate(CHARTED.items()):
        for run in unbroken_runs(loads, values[policy]):
            if len(run) > 1:
                out.append(polyline(colours, policy, [(x(load), y(ns)) for load, ns in run]))
            out += [dot(colours, policy, x(load), y(ns)) for load, ns in run]
        for load in loads:
            if load not in values[policy]:
                out.append(f'<circle cx="{x(load) + (place - 1) * 11:.1f}" cy="{lane}" r="4" fill="none" '
                           f'stroke="{colours[policy]}" stroke-width="2"/>')
        if values[policy]:
            last = max(values[policy])
            ends.append((last, values[policy][last], label))
    return "\n".join([*out, *end_labels(colours, ends, x, y, loads[-1]), "</svg>", ""])


def end_labels(colours, ends, x, y, last_load):
    """Each line's name and last value: to the right of a line that reaches the last load, nudged apart,
    and beside the last point of one that stops short."""
    text = writer(colours)
    previous = 0
    for load, ns, label in sorted(ends, key=lambda end: -end[1]):
        words = f"{label} {time_words(round(ns)) if ns < 1000 else f'{ns / 1000:.1f} ' + chr(181) + 's'}"
        if load == last_load:
            previous = max(y(ns) + 4, previous + 15)
            yield text(x(load) + 10, previous, words, "ink")
        else:
            yield text(x(load) + 10, y(ns), words, "ink")


def bar(colours, policy, left, width, top, base):
    """A bar from the base, with rounded corners at its far end."""
    radius = 4
    return (f'<path d="M{left:.1f} {base:.1f}V{top + radius:.1f}q0 {-radius} {radius} {-radius}'
            f'h{width - 2 * radius:.1f}q{radius} 0 {radius} {radius}V{base:.1f}z" fill="{colours[policy]}"/>')


def flat_chart(cells, sizes, colours):
    """Messages a second, flat out with a reader that only reads: the median as a bar, and a line from
    the lowest repetition to the highest."""
    right, top, bottom, thickness, gap, step = 24, 92, 48, 40, 2, 10
    rows = {(size, policy): cells["flat", size, policy, "", 0] for size in sizes for policy in CHARTED}
    millions = lambda row, column: float(row[column]) / 1e6
    high = ceil(max(millions(row, "rate_max") for row in rows.values()) / step + 0.4) * step
    y = lambda value: HEIGHT - bottom - value * (HEIGHT - top - bottom) / high
    group = (WIDTH - LEFT - right) / len(sizes)
    text = writer(colours)
    title = "Through a queue: flat out, the reader only reads"
    out = opening(colours, WIDTH, HEIGHT, LEFT, f"{title}, messages a second by message size", title,
                  "Millions of messages a second: median, with a line from lowest to highest (higher is better)")
    for index, (policy, label) in enumerate(CHARTED.items()):
        out += legend_entry(colours, LEFT + index * 110, policy, label)
    for value in range(0, high + 1, step):
        out += gridline(colours, LEFT, WIDTH - right, y(value), value, value == 0)
    for number, size in enumerate(sizes):
        middle = LEFT + (number + 0.5) * group
        out.append(text(middle, HEIGHT - bottom + 18, size, extra='text-anchor="middle"'))
        for place, policy in enumerate(CHARTED):
            row = rows[size, policy]
            centre = middle + (place - 1) * (thickness + gap)
            median_rate, lowest, highest = (millions(row, column) for column in ("rate", "rate_min", "rate_max"))
            out.append(bar(colours, policy, centre - thickness / 2, thickness, y(median_rate), y(0)))
            out.append(f'<path d="M{centre:.1f} {y(lowest):.1f}V{y(highest):.1f}M{centre - 4:.1f} {y(lowest):.1f}h8'
                       f'M{centre - 4:.1f} {y(highest):.1f}h8" stroke="{colours["ink"]}" fill="none"/>')
            # Beside the line and at the bar's end, so that it is not read as the highest value.
            out.append(text(centre - 6, y(median_rate) - 5, f"{median_rate:.0f}", "ink", 'text-anchor="end"'))
    out.append(text((LEFT + WIDTH - right) / 2, HEIGHT - 8, "records in the message", extra='text-anchor="middle"'))
    return "\n".join([*out, "</svg>", ""])


def simple_chart(cells, colours):
    """The 99th percentile of plain and packed messages at three loads, as bars from zero. Every bar
    needs a time, so a cell that fell behind stops the chart."""
    right, top, bottom, thickness, gap = 24, 92, 34, 64, 2
    rows = {(load, policy): cells["rate", SIMPLE_SIZE, policy, load, 0]
            for load in SIMPLE_LOADS for policy in SIMPLE_FORMATS}
    for (load, policy), row in rows.items():
        if fell_behind(row):
            raise ValueError(f"{SIMPLE_SIZE} records, {policy} fell behind at {load}% load, so it has no bar")
    micros = {case: float(row["p99"]) / 1000 for case, row in rows.items()}
    high = floor(max(micros.values())) + 1
    y = lambda value: HEIGHT - bottom - value * (HEIGHT - top - bottom) / high
    group = (WIDTH - LEFT - right) / len(SIMPLE_LOADS)
    text = writer(colours)
    title = "Packed messages wait far less as the queue gets busier"
    out = opening(colours, WIDTH, HEIGHT, LEFT, title, title,
                  f"{SIMPLE_SIZE} records in a message. 99 in 100 messages arrive within this time (lower is better)")
    for index, (policy, label) in enumerate(SIMPLE_FORMATS.items()):
        out += legend_entry(colours, LEFT + index * 120, policy, label)
    for value in range(high + 1):
        out += gridline(colours, LEFT, WIDTH - right, y(value), f"{value} \u00b5s", value == 0)
    for number, (load, words) in enumerate(SIMPLE_LOADS.items()):
        middle = LEFT + (number + 0.5) * group
        out.append(text(middle, HEIGHT - bottom + 20, words, "ink", 'text-anchor="middle"'))
        for place, policy in enumerate(SIMPLE_FORMATS):
            left = middle - thickness - gap / 2 + place * (thickness + gap)
            value = micros[load, policy]
            out.append(bar(colours, policy, left, thickness, y(value), y(0)))
            out.append(text(left + thickness / 2, y(value) - 6, f"{value:.2g} \u00b5s", "ink", 'text-anchor="middle"'))
    return "\n".join([*out, "</svg>", ""])


def charts(table):
    """Every chart the sizes in queue.csv allow, by file name."""
    cells = {(row["test"], int(row["size"]), row["format"], int(row["load"]) if row["load"] else "",
              int(row["reader_work"]) if row["reader_work"] else ""): row
             for row in csv.DictReader(io.StringIO(table))}
    sizes = {size for _, size, _, _, _ in cells}
    files = {}
    for theme, colours in THEMES:
        for size in QUEUE_CHART_SIZES:
            if size in sizes:
                files[f"queue-load-{size}-{theme}.svg"] = load_chart(cells, size, colours)
        if SIMPLE_SIZE in sizes:
            files[f"queue-simple-{theme}.svg"] = simple_chart(cells, colours)
        if flat_sizes := [size for size in FLAT_SIZES if size in sizes]:
            files[f"queue-flat-{theme}.svg"] = flat_chart(cells, flat_sizes, colours)
    return files


def write_results(paths, out):
    """Make the table and the charts before writing any, so that a failure leaves the old files."""
    table = csv_text(summary_rows(paths))
    files = {"queue.csv": table, **charts(table)}
    out.mkdir(exist_ok=True)
    for name, text in files.items():
        (out / name).write_text(text)


def self_test():
    columns = ("test", "direction", "size", "format", "reader_work", "asked_rate", "achieved_rate", "mean",
               *PERCENTILES, "max", "full_share", "capacity", "limit")

    def launch(path, direction, p99, skip=None, limit="none", size=1, behind="pack4"):
        rows = []
        for policy, repetition in product(FORMATS, (0, 1)):
            row = {"direction": direction, "size": size, "format": policy, "reader_work": 0}
            times = {"mean": 100, **dict.fromkeys(PERCENTILES, 100), "p99": p99 + repetition, "max": 900}
            rows.append({**row, "test": "one", **times})
            rows += [{**row, "test": "rate", **times, "asked_rate": 10 * load, "achieved_rate": 10 * load,
                      "capacity": 1000, "limit": limit if repetition and policy == behind else "none"} for load in LOADS]
            rows.append({**row, "test": "flat", "achieved_rate": 800 + repetition, "full_share": 0.5})
        with open(path, "w", newline="") as file:
            writer = csv.DictWriter(file, fieldnames=columns)
            writer.writeheader()
            writer.writerows(row for row in rows if (row["test"], row["format"]) != skip)
        return path

    def refused(message, paths):
        try:
            summary_rows(paths)
        except ValueError as error:
            assert message in str(error), error
        else:
            raise AssertionError(f"not refused: {message}")

    with tempfile.TemporaryDirectory() as folder:
        folder = Path(folder)
        there = launch(folder / "there.csv", "1to2", 200, limit="writer")
        back = launch(folder / "back.csv", "2to1", 300)
        rows = {(row["test"], row["format"], row["load"]): row for row in summary_rows([there, back])}
        one = rows["one", "raw", ""]
        assert (one["rows"], one["p99"], one["worst"]) == (4, 300.25, 900)
        assert (one["p99_low"], one["p99_high"]) == (200.5, 300.5)
        rate = rows["rate", "raw", 90]
        assert (rate["asked_rate"], rate["limit_none"], rate["limit_writer"]) == (900, 4, 0)
        rate = rows["rate", "pack4", 90]
        assert (rate["limit_none"], rate["limit_writer"]) == (3, 1)
        assert rows["rate", "raw", 95]["p99_low"] == ""
        assert rows["flat", "raw", ""]["rate_max"] == 801
        assert rows["capacity", "raw", ""]["rate"] == 1000
        write_results([there, back], folder / "small")
        assert [path.name for path in (folder / "small").iterdir()] == ["queue.csv"]     # size 1 has no chart
        write_results([launch(folder / "c.csv", "1to2", 200, limit="reader", size=16),
                       launch(folder / "d.csv", "2to1", 300, size=16)], folder / "large")
        drawn = (folder / "large" / "queue-load-16-light.svg").read_text()
        assert drawn.count('r="4" fill="none"') == 5     # 4 per line fell behind at every load, the others never
        assert drawn.count('stroke-linejoin="round"') == 2
        assert (folder / "large" / "queue-simple-light.svg").read_text().count("z\" fill=") == 6     # six bars
        try:
            write_results([launch(folder / "e.csv", "1to2", 200, limit="reader", size=16, behind="pack6"),
                           launch(folder / "f.csv", "2to1", 300, size=16)], folder / "behind")
        except ValueError as error:
            assert "pack6 fell behind" in str(error), error
        else:
            raise AssertionError("drew a bar for a format that fell behind")
        assert not (folder / "behind").exists()
        refused("in each direction", [there, there, back])
        refused("repetitions", [there, launch(folder / "short.csv", "2to1", 300, skip=("flat", "pack6"))])
        refused("repetitions", [launch(folder / "a.csv", "1to2", 200, skip=("one", "raw")),
                                launch(folder / "b.csv", "2to1", 200, skip=("one", "raw"))])
    print("self-test passed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("launches", nargs="*", type=Path, help="queue_bench CSV files, one per launch and direction")
    parser.add_argument("--out", type=Path, default=Path("results"))
    parser.add_argument("--self-test", action="store_true")
    options = parser.parse_args()
    if options.self_test:
        return self_test()
    if not options.launches:
        parser.error("give the launches, or --self-test")
    try:
        write_results(options.launches, options.out)
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.exit(1, f"queue_report.py: {error}\n")


if __name__ == "__main__":
    main()
