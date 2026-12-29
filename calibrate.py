"""Per-count pack or raw table from ping_pong one-way launches, as a linepack::pack_counts word.

Each results.json is one launch. A count's bit is cleared only if raw beat packed by at least the
margin, at the chosen statistic, in every launch and direction. A count missing from any of them
keeps the default.
"""
import argparse
import hashlib
import json
import tempfile
from pathlib import Path
from statistics import median

from ping_summary import both_ways, read

PERCENTILES = ("p50", "p90", "p95", "p99", "p999", "p9999", "p99999")
STATISTICS = (*PERCENTILES, "mean")
MINIMUM_LAUNCHES = 3
FAMILIES = ("plain", "rotating", "spaced", "rotating_spaced")
COUNTS = range(1, 33)
# One and two records fit a line raw, so no codec for this record packs them.
NEVER_PACKED = range(1, 3)
EVERY_COUNT = (1 << 64) - 1


def case_name(family, policy):
    return policy if family == "plain" else f"{family}_{policy}"


def directions_of(values, names, launches):
    """The two directions between one pair of cores. Every launch needs each format in both."""
    seen = {(launch, direction, name) for launch, direction, name, _ in values if name in names}
    pair = sorted({direction for _, direction, _ in seen})
    if not both_ways(pair):
        raise ValueError(f"need both directions between one pair of cores, found: {' '.join(pair) or 'none'}")
    for launch in range(launches):
        for direction in pair:
            for name in names:
                if (launch, direction, name) not in seen:
                    raise ValueError(f"launch {launch + 1} has no {name} results for {direction}")
    return pair


def savings(launches, metric, family, packed):
    """Raw minus packed for each count, one per launch and direction; None marks a missing pair."""
    values = {}
    for launch, samples in enumerate(launches):
        for (direction, payload, size), modes in samples.items():
            if "one_way" in modes:
                values[launch, direction, payload, size] = median(v[metric] for v in modes["one_way"])
    names = [case_name(family, "raw"), case_name(family, packed)]
    directions = directions_of(values, names, len(launches))
    result = {}
    for count in COUNTS:
        result[count] = []
        for launch in range(len(launches)):
            for direction in directions:
                raw, other = (values.get((launch, direction, name, count)) for name in names)
                result[count].append(None if raw is None or other is None else raw - other)
    return result


def verdict(count, saved, margin):
    if count in NEVER_PACKED:
        return "never packed"
    if not saved or None in saved:
        return "unmeasured"
    if max(saved) < 0 and max(saved) <= -margin:
        return "raw"
    return "pack" if min(saved) > 0 and min(saved) >= margin else "unclear"


def clock_step(launches):
    """The smallest gap between two different percentile values in the data, or None."""
    seen = sorted({row[f"{name}_ns"] for samples in launches for modes in samples.values()
                   for row in modes.get("one_way", []) for name in PERCENTILES if f"{name}_ns" in row})
    return min((b - a for a, b in zip(seen, seen[1:])), default=None)


def repeated_file(contents):
    """The first pair of paths whose bytes are the same, or None."""
    first = {}
    for path, data in contents:
        digest = hashlib.sha256(data).digest()
        if digest in first:
            return first[digest], path
        first[digest] = path
    return None


def contents_of(paths):
    for path in paths:
        with open(path, "rb") as f:
            yield path, f.read()


def read_launches(paths):
    """Each file on its own, since the verdict needs launches kept apart."""
    read(paths)   # all together first: that refuses mixed input schedules
    return [read([path]) for path in paths]


def pack_counts(verdicts):
    bits = EVERY_COUNT
    for count, result in verdicts.items():
        if result == "raw":
            bits &= ~(1 << (count - 1))
    return bits


def report(launches, metric, family, packed, margin):
    table = savings(launches, metric, family, packed)
    verdicts = {count: verdict(count, saved, margin) for count, saved in table.items()}
    passes = len(table[1])
    print(f"{metric}, {case_name(family, packed)} against {case_name(family, 'raw')}, "
          f"{passes} passes (launch x direction), saving = raw - packed in ns, margin {margin:g} ns")
    step = clock_step(launches)
    print("clock step seen in the data:", "unknown" if step is None else f"{step:g} ns")
    if step is not None and margin < step:
        print("warning: the margin is below the clock step, so one step of noise can pass it")
    for count, saved in table.items():
        measured = [value for value in saved if value is not None]
        span = f"min {min(measured):6.1f}  max {max(measured):6.1f}" if measured else " " * 22
        print(f"{count:3d}  {span}  {len(measured)}/{passes}  {verdicts[count]}")
    unmeasured = [str(count) for count, result in verdicts.items() if result == "unmeasured"]
    print("unmeasured, default kept:", " ".join(unmeasured) or "none")
    print("counts above 32 are not measured and keep the default")
    print(f"linepack::pack_counts{{0x{pack_counts(verdicts):016x}}}")


def self_test():
    def launch(*cases):
        return {(direction, payload, count): {"one_way": [{"p99_ns": ns}]}
                for direction, payload, count, ns in cases}

    def pair(direction, count, raw, packed):
        return [(direction, "spaced_raw", count, raw), (direction, "spaced_pack6", count, packed)]

    # Count 3: raw wins everywhere. 4: raw wins in all but one pass. 5: a tie.
    # 6: packed wins. 7: one launch lacks it.
    first = launch(*pair("1to2", 3, 90, 95), *pair("2to1", 3, 90, 91), *pair("1to2", 4, 90, 95),
                   *pair("1to2", 5, 90, 90), *pair("1to2", 6, 99, 90), *pair("1to2", 7, 90, 95))
    second = launch(*pair("1to2", 3, 80, 85), *pair("2to1", 3, 80, 81), *pair("1to2", 4, 80, 70),
                    *pair("1to2", 5, 90, 90), *pair("1to2", 6, 99, 90))
    for samples in (first, second):
        for count in (4, 5, 6, 7):
            if ("1to2", "spaced_raw", count) in samples:
                ends = samples["1to2", "spaced_raw", count], samples["1to2", "spaced_pack6", count]
                samples["2to1", "spaced_raw", count], samples["2to1", "spaced_pack6", count] = ends
    table = savings([first, second], "p99_ns", "spaced", "pack6")
    verdicts = {count: verdict(count, saved, 1) for count, saved in table.items()}
    expected = {1: "never packed", 3: "raw", 4: "unclear", 5: "unclear", 6: "pack", 7: "unmeasured", 8: "unmeasured"}
    assert {count: verdicts[count] for count in expected} == expected, verdicts
    assert table[3] == [-5, -1, -5, -1]
    assert pack_counts(verdicts) == EVERY_COUNT & ~(1 << 2)
    # Count 3 lost by 1 ns in two passes: a 2 ns margin keeps it.
    assert verdict(3, table[3], 2) == "unclear"
    assert verdict(3, [-2, -5], 2) == "raw" and verdict(3, [0, 0], 0) == "unclear"
    assert clock_step([first, second]) == 1
    assert repeated_file([("a", b"1"), ("b", b"2"), ("c", b"1")]) == ("a", "c")
    assert repeated_file([("a", b"1"), ("b", b"2")]) is None
    path = "x"   # the same string object twice, as repeated arguments can be
    assert repeated_file([(path, b"1"), (path, b"1")]) == ("x", "x")

    def refused(message, call, *arguments):
        try:
            call(*arguments)
        except ValueError as error:
            assert message in str(error), error
        else:
            raise AssertionError(f"not refused: {message}")

    one_direction = launch(*pair("1to2", 3, 90, 85))
    refused("both directions", savings, [one_direction] * 3, "p99_ns", "spaced", "pack6")
    refused("launch 2 has no spaced_raw results for 2to1", savings, [first, one_direction], "p99_ns",
            "spaced", "pack6")
    refused("both directions", savings, [launch(*pair("1to2", 3, 90, 85), *pair("3to4", 3, 90, 85))],
            "p99_ns", "spaced", "pack6")
    with tempfile.TemporaryDirectory() as folder:
        row = dict({f"{name}_ns": 1 for name in (*PERCENTILES, "max")}, run_type="iteration", iterations=1,
                   overflow=0, time_unit="ns", real_time=1, name="ping/1to2/one_way/spaced_raw/3/manual_time")
        paths = [Path(folder) / name for name in ("first.json", "second.json")]
        for schedule, path in zip(("one schedule", "another"), paths):
            path.write_text(json.dumps({"context": {"input_schedule": schedule}, "benchmarks": [row]}))
        refused("different input schedules", read_launches, paths)
        assert len(read_launches([paths[0], paths[0]])) == 2
    # A direction missing from one launch leaves the count unmeasured.
    del second["2to1", "spaced_raw", 3]
    assert verdict(3, savings([first, second], "p99_ns", "spaced", "pack6")[3], 1) == "unmeasured"
    print("self-test passed")


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("results", nargs="*", help="one results.json per launch")
    parser.add_argument("--statistic", "--percentile", choices=STATISTICS, default="p99")
    parser.add_argument("--family", choices=FAMILIES, default="spaced")
    parser.add_argument("--packed", choices=("pack4", "pack6"), default="pack6")
    parser.add_argument("--margin", type=float, default=2, help="ns that raw must win by (default 2)")
    parser.add_argument("--allow-few", action="store_true", help=f"accept under {MINIMUM_LAUNCHES} launches")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    if not args.results:
        parser.error("give at least one results.json, or --self-test")
    if not args.margin >= 0:
        parser.error("--margin cannot be negative")
    if len(args.results) < MINIMUM_LAUNCHES and not args.allow_few:
        parser.error(f"give at least {MINIMUM_LAUNCHES} launches, or --allow-few")
    try:
        if repeated := repeated_file(contents_of(args.results)):
            parser.error(f"{repeated[0]} and {repeated[1]} are the same file")
        launches = read_launches(args.results)
        report(launches, f"{args.statistic}_ns", args.family, args.packed, args.margin)
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.exit(1, f"calibrate.py: {error}\n")


if __name__ == "__main__":
    main()
