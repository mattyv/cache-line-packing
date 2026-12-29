"""Write docs/results.md, every number behind the published results, from the CSV files in results/."""
import argparse
import csv
import io
from pathlib import Path
from statistics import median

# The statistics of one-way.csv, with their headings. The worst message is last.
STATISTICS = {"mean": "mean", "p50": "p50", "p90": "p90", "p95": "p95", "p99": "p99", "p999": "p99.9",
              "p9999": "p99.99", "p99999": "p99.999", "max": "worst"}
PERCENTILES = [name for name in STATISTICS if name != "max"]
FORMATS = {"raw": "raw", "pack4": "4 per line", "pack6": "6 per line", "control": "control"}
FAILING = {"failsome_raw": "raw", "failsome_pack4": "4 per line", "failsome_pack6": "6 per line"}
FAMILIES = {"changing": "Each message at a new address", "reused": "Every message at the same address"}
CHARTS = {"-p50": "median", "": "99th percentile", "-p999": "99.9th percentile", "-p9999": "99.99th percentile"}
SLOW_SIZES = (1, 4, 8, 12, 16, 24, 32)
# Above this share of fast repetitions the upper quartile may be the faster speed. Judged at p50 and p99.
MOST_FAST = 0.7
SPEEDS_SHOW = ("p50", "p99")
# The columns of queue.csv that count the repetitions in which something fell behind.
FELL_BEHIND = ("limit_reader", "limit_writer", "limit_both")
QUEUE_FORMATS = ("raw", "pack4", "pack6", "control")
# The sizes queue_report.py draws against load.
QUEUE_CHART_SIZES = (4, 8, 16, 32)
# The times of queue.csv, which has fewer percentiles than one-way.csv.
QUEUE_TIMES = ("mean", "p50", "p90", "p99", "p999", "p9999", "worst")


# ---- Reading: the only code that knows the CSV files' layout. ----
def records_of(rows):
    return sorted({int(row["records"]) for row in rows})


def mostly_fast(row):
    return row["statistic"] in SPEEDS_SHOW and float(row["fast_share"]) > MOST_FAST


def index(rows, *keys):
    return {tuple(row[key] for key in keys): row for row in rows}


def fell_behind(row):
    return any(int(row[column]) for column in FELL_BEHIND)


# ---- Markdown: the only code that knows its syntax. ----
def whole(value):
    return f"{round(float(value)) + 0:d}"     # never "-0"


def one_decimal(value):
    return f"{float(value):.1f}"


def millions(value):
    return f"{float(value) / 1e6:.2f}"


def percent(share):
    return f"{float(share):.0%}"


def marked(number, *sources):
    """A value, with a dagger where a row it comes from may show the faster speed."""
    return number + (" †" if any(map(mostly_fast, sources)) else "")


def table(headings, rows):
    lines = ["| " + " | ".join(headings) + " |", "|" + "---:|" * len(headings)]
    lines += ["| " + " | ".join(map(str, row)) + " |" for row in rows]
    return "\n".join(lines) + "\n"


def collapsed(summary, body):
    return f"<details>\n<summary>{summary}</summary>\n\n{body}\n</details>\n"


def picture(folder, name, description):
    return (f'<picture>\n  <source media="(prefers-color-scheme: dark)" srcset="../{folder}/{name}-dark.svg">\n'
            f'  <img alt="{description}" src="../{folder}/{name}-light.svg">\n</picture>\n')


# ---- Sections. ----
def introduction(slow, one_way):
    repetitions = sorted({int(row["repetitions"]) for row in slow})
    messages = [int(row[column]) for row in slow for column in ("fewest_messages", "most_messages")]
    low, high = min(messages), max(messages)
    judged = [row for row in one_way if row["statistic"] in SPEEDS_SHOW]
    fast = sum(map(mostly_fast, judged))
    return f"""[linepack](index.md) / results

# Results in full

Every percentile behind the [published results](../README.md#results), measured on the [test machine](../README.md#test-machine) with [these programs](benchmark.md). Each message goes one way between two performance cores (P-cores), one in flight at a time except [through a queue](#through-a-queue), and the clock runs from before packing until the receiver has read the last field. `bench/results_page.py` writes this page from the files in [`results/`](../results/).

Times are in ns. **Saved** is raw minus the packed format, so a positive number means packing was faster.

- Each value is the upper quartile over {' or '.join(map(str, repetitions))} repetitions, in both directions. A repetition settles at [one of two speeds](benchmark.md#two-speeds), and this reports the usual, slower one. The mean is the upper quartile of the repetitions' means.
- A repetition times {low:,} to {high:,} messages. So its p99.99 rests on its slowest {low // 10_000} to {high // 10_000}, and its p99.999 on its slowest {low // 100_000} to {high // 100_000}. Trust those two less.
- **†** marks a p50 or p99 where more than {MOST_FAST:.0%} of the repetitions ran at the faster speed, so the value may be that speed and not the usual one. This is so for {fast} of {len(judged):,} such values. Dips and steps of about 45 ns in the median charts are often this.
- **Worst** is the single slowest message of all the repetitions.

Formats: **raw** is a plain copy. **4 per line** and **6 per line** are packed. **Control** runs the 6 per line code with packing off, so its difference from raw shows how much two equal things can differ.
"""


def saving_table(cells, family, policy, baseline="raw"):
    sizes = [n for n in records_of(cells.values()) if (family, policy, str(n), "p50") in cells]
    return table(["records", *(STATISTICS[s] for s in PERCENTILES)],
                 [[n, *(marked(whole(cells[family, policy, str(n), s]["saving_ns"]),
                               cells[family, policy, str(n), s], cells[family, baseline, str(n), s])
                        for s in PERCENTILES)] for n in sizes])


def full_tables(cells, family, formats):
    parts = []
    for policy, label in formats.items():
        sizes = [n for n in records_of(cells.values()) if (family, policy, str(n), "p50") in cells]
        rows = [[n, *(marked(whole(cells[family, policy, str(n), s]["ns"]), cells[family, policy, str(n), s])
                      for s in STATISTICS)] for n in sizes]
        parts.append(collapsed(f"{label}: every size and percentile", table(["records", *STATISTICS.values()], rows)))
    return "\n".join(parts)


def family_section(cells, family, folder):
    pictures = "\n".join(
        picture(folder, family + suffix, f"{FAMILIES[family]}: {name} one-way time against records in the message, "
                                         "for raw, 4 per line and 6 per line.")
        for suffix, name in CHARTS.items())
    return f"""## {FAMILIES[family]}

{"The message moves through 256 addresses, as in a ring buffer." if family == "changing" else
 "The sender writes every message into the same buffer."} Lower is better in the charts.

{pictures}
### Saved by 6 per line

Read across a row to see how one size fares from the typical message to the rare slow one.

{saving_table(cells, family, "pack6")}
### All formats

{full_tables(cells, family, FORMATS)}"""


def failing_section(cells):
    savings = "\n".join(f"### Saved by {FAILING[policy]}\n\n{saving_table(cells, 'reused', policy, 'failsome_raw')}"
                        for policy in ("failsome_pack6", "failsome_pack4"))
    return f"""## One message in eight fails to pack

A message that breaks a claim is sent raw, after the sender has tried to pack it. These runs reuse one address, and **saved** compares with raw on the same messages.

{savings}
### All formats

{full_tables(cells, "reused", FAILING)}"""


def launch_section(launches):
    cells = index([row for row in launches if row["statistic"] == "p99"],
                  "address", "format", "records", "launch", "direction")
    runs = sorted({(int(key[3]), key[4]) for key in cells})
    parts = []
    for family, title in FAMILIES.items():
        for policy, label in {**FORMATS, **FAILING}.items():
            sizes = [n for n in records_of(launches) if (family, policy, str(n), str(runs[0][0]), runs[0][1]) in cells]
            if not sizes:
                continue
            rows = [[n, *(whole(cells[family, policy, str(n), str(launch), direction]["ns"])
                          for launch, direction in runs)] for n in sizes]
            name = f"{title}, {label}" + (", one message in eight failing" if policy in FAILING else "")
            headings = ["records", *(f"{launch}: {direction}" for launch, direction in runs)]
            parts.append(collapsed(name, table(headings, rows)))
    return f"""## By launch and direction

The 99th percentile of each launch of the program, in each direction between the two cores. A column headed `1: 4→5` is launch 1, core 4 to core 5. Numbers about 45 apart in a row are the two speeds. [`by-launch.csv`](../{{folder}}/by-launch.csv) adds p50 and p99.9.

{chr(10).join(parts)}"""


def slow_section(slow):
    cells = index(slow, "address", "format", "records")
    parts = []
    for family, title in FAMILIES.items():
        headings = ["records", *(f"{label}, over {limit}" for limit in (300, 500) for label in FORMATS.values())]
        rows = [[n, *(whole(cells[family, policy, str(n)][f"over_{limit}ns_per_million"])
                      for limit in (300, 500) for policy in FORMATS)] for n in SLOW_SIZES]
        parts.append(f"### {title}\n\n{table(headings, rows)}")
    return f"""## Slow messages

Messages slower than 300 ns and than 500 ns, per million, over all repetitions. For large messages 300 ns is close to the normal time, so there it counts ordinary messages; read the 500 columns for rare delays.

{chr(10).join(parts)}"""


def alone_section(alone):
    cells = index(alone, "step", "format", "records")
    formats = {policy: label for policy, label in FORMATS.items() if policy != "control"}
    steps = {"encode": "pack", "decode": "unpack"}
    rows = [[n, *(one_decimal(cells[step, policy, str(n)]["median_ns"]) for step in steps for policy in formats)]
            for n in records_of(alone)]
    headings = ["records", *(f"{name}, {label}" for name in steps.values() for label in formats.values())]
    return f"""## Packing and unpacking alone

The median time, in ns, to write a message and to read it back on one core, with the data already in its cache. For raw this is a copy. Do not subtract these from one-way times.

{table(headings, rows)}"""


def address_section(addresses):
    cells = index(addresses, "records", "addresses", "format", "statistic")
    counts = sorted({int(row["addresses"]) for row in addresses})
    rows = [[n, FORMATS[policy], statistic,
             *(whole(cells[str(n), str(count), policy, statistic]["ns"]) for count in counts)]
            for n in records_of(addresses) for policy in ("raw", "pack6") for statistic in ("p50", "p99")]
    return f"""## Number of addresses

One-way time, ns, when the messages move through this many addresses. Read across a row.

{table(["records", "format", "percentile", *map(str, counts)], rows)}"""


def simple_section(runs):
    columns = ["copy_p50_ns", "copy_p99_ns", "packed_p50_ns", "packed_p99_ns", "saving_p99_ns"]
    parts = []
    for sender, receiver in sorted({(row["sender"], row["receiver"]) for row in runs}):
        rows = []
        for n in records_of(runs):
            same = [row for row in runs if (row["sender"], row["receiver"], int(row["records"])) == (sender, receiver, n)]
            rows.append([n, same[0]["bytes_copied"], same[0]["bytes_packed"],
                         *(whole(median(float(row[column]) for row in same)) for column in columns),
                         ", ".join(row["verdict"] for row in same)])
        headings = ["records", "bytes copied", "bytes packed", "copy p50", "copy p99", "packed p50", "packed p99",
                    "saved at p99", "verdict in each run"]
        parts.append(f"### Core {sender} to core {receiver}\n\n{table(headings, rows)}")
    return f"""## The simple functions

[`my_record`](my_record.md) times `encode` and `visit` against `memcpy` with its example record. Each number is the median of its {len({row["run"] for row in runs})} runs, so **saved** need not equal the difference of the two p99 columns.

{chr(10).join(parts)}"""


def core_section(matrix):
    rows = [[core, *(one_decimal(value) if value else "" for value in row)] for core, row in enumerate(matrix)]
    return f"""## Core to core

The time, in ns, to pass one cache line between each pair of P-cores, from [core-to-core-latency](https://github.com/nviennot/core-to-core-latency). This covers P-cores only: the efficiency cores were off and not measured. Cores are numbered as the tool numbers them.

{table(["core", *map(str, range(len(matrix)))], rows)}"""


def times_by_launch(row, name):
    """The lowest and highest of the launches' medians."""
    return f"{whole(row[name + '_low'])} to {whole(row[name + '_high'])}"


def queue_one_part(cells, sizes):
    rows = []
    for n in sizes:
        for policy in QUEUE_FORMATS:
            row = cells["one", str(n), policy, "", "0"]
            rows.append([n, FORMATS[policy], *(whole(row[column]) for column in QUEUE_TIMES),
                         times_by_launch(row, "p50"), times_by_launch(row, "p99")])
    headings = ["records", "format", *(STATISTICS.get(column, column) for column in QUEUE_TIMES),
                "p50 by launch", "p99 by launch"]
    return f"""### One message at a time

The writer waits until the reader has finished a message, pauses, then sends the next. Time runs from before the message is built until its last field is read, in ns. The last two columns show the spread: the lowest and highest median among the launches, taking each direction separately.

With one or two records every format sends the same bytes. Where they still differ, as 4 per line does at 1 record, the order of the runs is the reason: at that size the first format timed in each repetition ran about 45 ns slower, and that was 4 per line in five repetitions of eight.

{collapsed("Every size and percentile", table(headings, rows))}"""


def rate_cell(row):
    if behind := sum(int(row[limit]) for limit in FELL_BEHIND):
        return f"falls behind in {behind} of {row['rows']}"
    return f"{whole(row['p50'])} / {whole(row['p99'])}"


def spread_cell(row):
    return "-" if fell_behind(row) else f"{times_by_launch(row, 'p50')} / {times_by_launch(row, 'p99')}"


def queue_rate_part(cells, sizes, folder):
    loads = sorted({int(key[3]) for key in cells if key[0] == "rate"})
    names = [FORMATS[policy] for policy in QUEUE_FORMATS]
    parts = []
    for n in sizes:
        of = lambda policy, load: cells["rate", str(n), policy, str(load), "0"]
        times = [[f"{load}%", millions(of("raw", load)["asked_rate"]),
                  *(rate_cell(of(policy, load)) for policy in QUEUE_FORMATS)] for load in loads]
        spreads = [[f"{load}%", *(spread_cell(of(policy, load)) for policy in QUEUE_FORMATS)]
                   for load in loads if of("raw", load)["p50_low"]]
        body = (table(["load", "million messages/s", *names], times)
                + "\nThe lowest and highest median p50 / p99 among the launches:\n\n"
                + table(["load", *names], spreads))
        parts.append(collapsed(f"{n} record{'s' if n > 1 else ''} in a message", body))
    pictures = "".join(
        picture(folder, f"queue-load-{n}", f"99th percentile time against load for messages of {n} records through "
                "a queue, on a log scale, for raw, 4 per line and 6 per line. A ring marks a load where a format "
                "falls behind.") + "\n"
        for n in QUEUE_CHART_SIZES if n in sizes)
    reading = ("In these charts, right is busier and up is slower. The scale is logarithmic, so each equal step up "
               "multiplies the time by the same factor. A ring means the format could not keep up in at least one "
               "run.\n\n") if pictures else ""
    return f"""### A steady rate

The writer sends on a fixed schedule. The load is that rate as a share of what raw can carry at the same size, and every format gets the same rate. Each launch measures raw and sets its own rates, so the second column is their median. Time runs from when a message was due. Each cell is p50 / p99 in ns.

**Falls behind** means that in at least one repetition the reader or the writer could not keep up; the cell says in how many. The times then depend on how long the run was, so none are shown, and the second table has a dash there. A format can fall behind at one load and hold a higher one.

{reading}{pictures}{chr(10).join(parts)}"""


def queue_flat_part(cells, sizes, folder):
    parts = []
    for work in sorted({int(key[4]) for key in cells if key[0] == "flat"}):
        rows = []
        for n in sizes:
            for policy in QUEUE_FORMATS:
                row = cells["flat", str(n), policy, "", str(work)]
                rows.append([n, FORMATS[policy], *(millions(row[c]) for c in ("rate", "rate_min", "rate_max")),
                             percent(row["full_share"])])
        title = f"Reader busy for {work} ns a record" if work else "Reader only reads"
        parts.append(collapsed(title, table(["records", "format", "median", "lowest", "highest", "queue full"], rows)))
    chart = picture(folder, "queue-flat", "Millions of messages a second through a queue, flat out with a reader "
                    "that only reads, by records in the message, for raw, 4 per line and 6 per line.") if sizes else ""
    return f"""### Flat out

The writer sends as fast as it can. The figures are millions of messages a second over all repetitions; multiply by the records in a message for records a second. **Queue full** is the median share of attempts to send that found no free slot. At 1 and 2 records a reader with work to do carries more than one without. We have not found the cause.

{chart}
{chr(10).join(parts)}"""


def queue_section(queue, folder):
    cells = index(queue, "test", "size", "format", "load", "reader_work")
    sizes = sorted({int(row["size"]) for row in queue})
    repetitions = sorted({int(row["rows"]) for row in queue if row["test"] != "capacity"})
    return f"""## Through a queue

The same formats through [rigtorp/SPSCQueue](https://github.com/rigtorp/SPSCQueue) 2.0.1, unchanged, with 1024 slots and records of 32 bytes. The writer and reader run on cores 4 and 5, in both directions. [`queue_bench`](benchmark.md#through-a-queue) measures this, and [`queue.csv`](../results/queue.csv) holds the numbers. Each row summarises {' or '.join(map(str, repetitions))} repetitions. A time is the upper quartile of the repetitions' values, and **worst** is the slowest single message.

{queue_one_part(cells, sizes)}
{queue_rate_part(cells, sizes, folder)}
{queue_flat_part(cells, sizes, folder)}"""


def page(read, folder):
    """The whole page. read(name) gives the text of one CSV file, folder is where the charts are."""
    rows = lambda name: list(csv.DictReader(io.StringIO(read(name))))
    cells = index(rows("one-way.csv"), "address", "format", "records", "statistic")
    slow = rows("slow.csv")
    sections = [introduction(slow, rows("one-way.csv")),
                *(family_section(cells, family, folder) for family in FAMILIES),
                failing_section(cells),
                launch_section(rows("by-launch.csv")).replace("{folder}", folder),
                slow_section(slow),
                alone_section(rows("pack-unpack.csv")),
                address_section(rows("addresses.csv")),
                simple_section(rows("simple-functions.csv")),
                core_section(list(csv.reader(io.StringIO(read("core-to-core.csv"))))),
                queue_section(rows("queue.csv"), folder)]
    return "\n".join(sections)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", type=Path, default=Path("results"))
    options = parser.parse_args()
    try:
        text = page(lambda name: (options.results / name).read_text(), options.results.name)
        (options.results.parent / "docs" / "results.md").write_text(text)
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.exit(1, f"results_page.py: {error}\n")


if __name__ == "__main__":
    main()
