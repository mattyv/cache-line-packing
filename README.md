# Whole-message core-to-core transfers with Google Benchmark

The Linux x86-64 benchmark compares raw 32-byte updates with a policy that packs a message only when it exceeds 64 bytes. It supports every size from 1 to 32 updates. Both policies publish once per message. One and two updates are controls that take the same raw path.

## Compile-time POD codec

[Header](linepack.h) · [Reference](docs/index.md) · [Examples and tests](linepack_codec_test.cpp) · [Column tests](linepack_columns_test.cpp) · [Tuned layout tests](linepack_tuned_test.cpp) · [Interactive codec results](results/all-sizes/latency.html#pod) · [Raw controls](results/all-sizes/latency.html#control) · [Dell comparison](results/pod/README.md)

The C++20 header needs only the standard library. Define the record and its stored field widths once. The compiler calculates the offsets, base storage and number of records per 64-byte line.

```cpp
#include "linepack.h"

struct Quote {
    std::int64_t price;
    std::uint32_t volume, symbol;
};
LINEPACK_MEMBERS(Quote, price, volume, symbol)
using Quotes = linepack::codec<Quote, std::int32_t, std::uint16_t, std::uint16_t>;
static_assert(Quotes::per_line == 8);

void example() {
    Quote input[8]{}, output[8]{};
    alignas(64) unsigned char storage[sizeof input];
    auto msg = Quotes::encode(storage, input);
    if (!msg) return;
    if (!Quotes::visit(msg, [](const Quote& q) { /* consume q here */ })) return;
    // Alternatively, reconstruct a caller-owned array.
    if (!Quotes::decode(msg, output)) return;
}
```

- `LINEPACK_MEMBERS(Type, field, ...)` is the only supported way to name the members. Write it once, after the record, in the record's own namespace; every codec for that record uses it. The names label fields **in declaration order**, and any count but the record's own fails to compile, so none can be left out. After reordering fields, update the stored types in the same order. For a record nested in a class, write it outside, in the namespace around the class, as `LINEPACK_MEMBERS(Outer::Inner, ...)`. A private nested record, a record declared inside a function and the macro inside a class do not work. A type whose name contains a comma needs an alias first.
- The record must be trivially copyable, default constructible and standard layout. Member initialisers are fine. Use `std::array` for array members.
- Use the field's own type for an unchanged field, a narrower integer for a checked conversion, or `linepack::delta<W>` for an integer relative to the first record on each line. Signed offsets allow decreasing values. Differences use modular arithmetic on the field's unsigned type, for signed fields too. The [update schema](direct.h) uses two 64-bit bases and four 12-byte records per line.
- Reserve the full raw size in a separate destination. Empty input or insufficient storage returns an invalid message. The encoder only packs when it can save at least one line. Any out-of-range field causes a complete raw rewrite before publication. A record's compressed fields and bases must fit in one line. `encode` clears unused bytes in packed lines.
- Start the destination on a 64-byte boundary, so that each packed line is one cache line. A debug build asserts this in `encode`. A release build still produces a correct message from a misaligned buffer, but its lines then straddle cache lines. The header never allocates, so memory from any allocator, huge pages or shared memory works.
- `message` borrows the bytes. Its `count` and `packed` flag travel outside those bytes, so your transport must carry them. Keep the storage live and unchanged while reading. Pass the same schema on both sides. Use trusted local data with the same ABI and byte order. Raw bytes can contain struct padding. The codec preserves field values, with no promise about padding. The visitor receives one transient record at a time, and `decode` writes each field straight into your array.
- A transport with its own framing can use `pack_line` and `visit_line`, one 64-byte line at a time, as the benchmark does. These leave unused bytes untouched. A failed line write must never be published. Record 0 of every line leaves `zero_slot` zero, so the transport may keep a tag there.

### Column vocabulary

Give one column per field. A column is a claim about the values, checked on every encode. A message that breaks a claim goes out raw, so a wrong claim costs speed and never data.

| Column | Claim | Stored per record |
|---|---|---|
| the field's own type | none | the value, unchanged |
| a narrower integer type | the value fits that type | that width |
| `linepack::bits<N>`, `linepack::sbits<N>` | the value fits N bits, unsigned or signed | N bits |
| `linepack::upto<Max>` | the value is from 0 to Max | the fewest bits that hold Max |
| `linepack::same<>` | every record in a line has the same value | nothing, one copy per line |
| `linepack::delta<W>` | the value is within W of the line's first | W |
| `linepack::same<Base>`, `linepack::delta<W,Base>` | also, the value stored once per line fits Base | as above |
| `linepack::rest<W>`, `linepack::delta<linepack::rest<W>>` | at least W | W, widened by `linepack::tuned` in whole bytes |

`linepack::delta` needs an integer field other than `bool`, with a width below the field's own, and `linepack::same` an integer, `bool` or enum field. A `Base` must be an integer type narrower than its integer field. Character types count as integers. A field copied as bytes (such as a `double`), and one too wide to load from where it would start, begins on a byte.

With no columns at all, `linepack::codec<T,Members>` keeps every width and only removes padding (a `bool` takes one bit). These fail to compile: a record that cannot fit a line with its columns, a schema that stores nothing per record, a column that does not suit its field (including `upto<0>`, a negative `upto`, and a C array member), `upto<Max>` inside `delta<>` or `rest<>` unless `Max` is 2^N-1, the wrong number of columns, and a `linepack::tuned` usual count at which packing never saves a line although it would at other counts.

A schema can also be legal and never save a line, so that every message goes raw. Assert that yours can save one:

```cpp
static_assert(Quotes::saves_line(Quotes::per_line));
```

### Sizing a layout

| Name | Gives |
|---|---|
| `per_line` | records in one packed line |
| `packed_lines(n)` | lines a message of n records takes once packed |
| `saves_line(n)` | whether that is fewer lines than raw |

For choosing columns, each codec has a nested `report`:

| Name | Gives |
|---|---|
| `report::stride` | bytes each record takes in a line |
| `report::width_bits` | bits each column stores, including the widths `tuned` chose |
| `report::bits_to_lose(records)` | bits each record must lose to hold that many per line |
| `report::first_unfit_column(records)` | at run time, the first column that rejects a sample of your data, or the column count |

### The two dials

| Dial | Set | Decides | Seen by |
|---|---|---|---|
| Usual count in `linepack::tuned<Usual,...>` | at compile time | the layout: records per line and the width of each `rest<>` column | sender and receiver, through one shared alias |
| `linepack::pack_counts` | per machine and core pair, from calibration | which message sizes are worth packing | the sender only |

`tuned` keeps the usual message in as few lines as the minimum widths allow, then shares the spare bytes among the `rest<>` columns. It never widens them so far that no count could save a line, if the minimum widths could save one. The choice can move sharply between neighbouring usual counts (one schema may hold 14 to a line at a usual count of 14 and only 8 at 15), so check the other counts you send with `packed_lines(n)`. `pack_counts` is a 64-bit word: bit n-1 allows packing a message of n records, and counts above 64 follow bit 63. The default packs whenever a line is saved. A table can only turn packing off.

```cpp
#include "linepack.h"

struct Order {
    std::uint64_t ts, id, val;
    std::uint32_t qty;
    std::uint8_t kind, side;
};
LINEPACK_MEMBERS(Order, ts, id, val, qty, kind, side)
using Orders = linepack::tuned<6, Order,
    linepack::same<>, linepack::delta<linepack::rest<std::int16_t>>,
    linepack::delta<linepack::sbits<8>, std::uint32_t>, std::uint16_t, linepack::bits<7>, linepack::upto<1>>;
static_assert(Orders::per_line == 6);

void send(std::span<unsigned char> storage, std::span<const Order> orders) {
    constexpr linepack::pack_counts here{};  // replace with the word calibrate.py prints
    auto msg = Orders::encode(storage, orders, here);
    // Publish msg.bytes, msg.count and msg.packed.
}
```

### Calibrate the pack table

Run the one-way cases for raw and one packed format on the machine and core pair that will carry the traffic. Do at least three launches, each in a fresh directory. On the Dell, export these before starting the wrapper.

```sh
export BENCHMARK_TARGET=ping_pong
export BENCHMARK_FILTER='^ping/(5to4|4to5)/one_way/spaced_(raw|tight)/[0-9]+/'
```

Then pass one `results.json` per launch.

```sh
.venv/bin/python -B calibrate.py --percentile p99 --family spaced --packed tight run1/results.json run2/results.json run3/results.json
.venv/bin/python -B calibrate.py --self-test
```

`--family` is `plain`, `rotating`, `spaced` or `rotating_spaced`, and `--packed` is `auto`, `generic` or `tight`. Add the packed format you choose to the filter. `--statistic` (or `--percentile`) is `p50` to `p99999`, or `mean`.

The script prints the smallest and largest saving (raw minus packed) for each count over every launch and direction, then the `linepack::pack_counts` word. It clears a bit only if raw won by at least `--margin` ns (2 by default) in every launch and direction. Smaller wins, mixed results and counts with missing data keep the default, and missing counts are listed. It also prints the clock step seen in the data, the smallest gap between two percentile values, and warns when the margin is below it. It refuses two files with the same contents, and fewer than three launches unless you pass `--allow-few`. The word applies to this record, statistic, family and core pair.

## Tight format and lock-step cases

No timing of the tight format exists yet.

[`direct.h`](direct.h) defines a `tight` format for the benchmark's six fields with `linepack::tuned<6,...>`, six updates to a line against four in `auto`. It uses the same in-band tag and the same raw fallback, and the receiver reads in place. Counts 1 and 2 stay raw.

The schema needs one timestamp per message, but the existing inputs give each update its own. The new `ping_pong` cases below therefore all use messages with one timestamp, raw, auto and generic included. The existing `ping_pong` cases keep their inputs, as do the standalone `raw` and `auto` cases in `multi_update`. So `tight` differs from those neighbours in its input values as well as its format.

| Payload name in `one_way` | What it times |
|---|---|
| `tight`, `rotating_tight` | the tight format, to set beside the existing families |
| `spaced_{raw,auto,generic,tight}`, `rotating_spaced_{raw,auto,generic,tight}` | raw and the three packed formats, with a pause before each exchange |
| `spaced_failfirst_{auto,tight}` | every message fails to pack at its second update and is rewritten raw |
| `spaced_faillast_{auto,tight}` | every message fails to pack at its last update |
| `spaced_failsome_{raw,auto,tight}` | 8 of the 64 source messages fail at their second update, the rest fit |
| `spaced_tightraw`, `rotating_spaced_tightraw` | the control: the tight format with packing off at every count |

`auto` is today's schema written out by hand, `generic` is the same schema through the codec, and `tight` goes through the codec. Compare `auto` with `generic` for the cost of the implementation, and `generic` with `tight` for the effect of the schema.

All the field formats run one compiled sender loop and one compiled receiver loop, and reach their own writer, reader and check through function pointers. Every raw message, including one that failed to pack, goes through one shared raw writer and one shared raw reader. `ping_pong` is built with `-falign-functions=64`. `tightraw` therefore runs the same raw code as `raw` through the tight format's two small dispatch functions. It should measure the same as `spaced_raw`, and a gap between them shows how much of a difference is not about the format.

Before each spaced exchange, ahead of the sender's first timestamp, the sender spins on the benchmark clock for 128 ns plus a pseudo-random 0–255 ns from a fixed table. The floor keeps every sample away from lock-step. Every format gets the same sequence. The spin ends on a clock read, so the real pause is a little longer than 128–383 ns. The pauses are meant to break lock-step between the two polling loops, which is suspected of splitting p50 and mean into two groups about 30 ns apart. That explanation is untested.

The failing messages move one id by 2^24, too far for either packed format. An id cannot be too far when its update is the first on a line, because it is then the base. Where the last update starts a line in either format (for example 5, 7 or 13 updates), its quantity is set to 65,536 instead. There are no `failfirst_raw` or `faillast_raw` cases: the raw path never looks at a value, so they would repeat `spaced_raw`. `failsome` times an occasional failure, one the branch predictor is unlikely to foresee. The 8 failing sources sit at irregular fixed positions, the same for every format, and repeat every 64 exchanges. It keeps a raw case, to be measured with the same inputs.

The fail cases cover counts 3 to 32, since nothing packs 1 or 2 updates. The rest cover 1 to 32. Over the two directions that is 1,188 new cases, 1,060 of them spaced. This filter selects all the new ones.

```sh
export BENCHMARK_FILTER='^ping/[0-9]+to[0-9]+/one_way/((rotating_)?(spaced_)?tight|(rotating_)?spaced_(raw|auto|generic|tightraw)|spaced_(failfirst|faillast)_(auto|tight)|spaced_failsome_(raw|auto|tight))/[0-9]+/'
```

For the spaced cases only, use this one.

```sh
export BENCHMARK_FILTER='^ping/[0-9]+to[0-9]+/one_way/(rotating_)?spaced_'
```

`multi_update` adds `direct_encode/tight`, `direct_decode/tight` and `direct_encode/{failfirst,faillast}_{auto,tight}` for the standalone costs, the failing ones at counts 3 to 32.

## All 32 sizes with packing off and on

> The `ping_pong` loops, raw paths and function alignment have changed since these results were measured (see [Tight format and lock-step cases](#tight-format-and-lock-step-cases)). New runs are not directly comparable with them.

[Interactive HTML report](results/all-sizes/latency.html) · [Side-by-side CSV](results/all-sizes/comparison.csv) · [Full summary](results/all-sizes/summary.csv)

The sender advances one extra source position after each group of 256 exchanges, using the same sequence in both address layouts. Every rotating slot receives all 64 inputs over 64 laps. The receiver checks the initial write and the first overwrite at each slot before a further 4,096 warmup exchanges. The [earlier sweep](results/all-sizes/before/latency.html) repeated the same input at each rotating slot. Keep the two input schedules separate when summarizing.

With rotating payloads, packing lowered p99 in 180 of 180 comparisons and p99.9 in 179. It lowered the overall mean in both directions at 26 of 30 eligible sizes. The exceptions were 5, 6, 25 and 26 updates. Fixed payloads had lower p99 with packing in 119 comparisons, identical p99 in 8 and higher p99 in 53. Each comparison covers one size, direction and launch.

At 13–16 and 25–32 updates, rotating addresses lowered packed p99 relative to the fixed address in all 72 comparisons, both before and after the correction. The [mechanics section](results/all-sizes/latency.html#mechanics) separates the effect of changing addresses from the effect of packing.

The mean weights each repetition by its measured message count. Percentiles use the median across repetitions. In the comparison CSV, savings equal off minus on. The `ge300` and `ge500` columns count delays per million messages at or above the indicated nanoseconds. The `ge300_adj` rate excludes the first 64 messages of each 16,384-message batch.

To reproduce, use the matched ping-pong settings below with `BENCHMARK_FILTER='^ping/(5to4|4to5)/one_way/(rotating_)?(raw|auto)/[0-9]+/'`. Run local Python analysis from the project root using its virtual environment.

```sh
.venv/bin/python -B ping_summary.py results/all-sizes/[123]/results.json > results/all-sizes/summary.csv
```

## Matched ping-pong controls

> The `ping_pong` loops, raw paths and function alignment have changed since these results were measured (see [Tight format and lock-step cases](#tight-format-and-lock-step-cases)). New runs are not directly comparable with them.

[Results](results/mailbox/README.md) · [Interactive comparison](results/mailbox/latency.html) · [CSV](results/mailbox/summary.csv) · [Measured source](results/all-sizes/before/ping_pong.cpp) · [Assembly](results/mailbox/assembly.txt)

These earlier controls used the original 64-input schedule with one validation lap. The current executable uses the corrected schedule described above.

Packing 12 updates lowered one-way p99 in both directions in all three launches for both layouts. At 13 updates it saved 20–21 ns with rotating addresses and cost 2–4 ns with a fixed address. Both sizes save three cache lines. The [tail analysis](results/mailbox/README.md#batch-starts-and-rare-delays) checks how much of the gain survives excluding the start of each batch.

The same executable and polling loop handle fixed and rotating payloads. The sender waits for every acknowledgement. A mask selects either one payload address or 256 addresses in sequence, with a stride of 17 cache lines. The ready and acknowledgement signals stay in the same place for every payload test. The payload tests use 64 pre-parsed source messages in every configuration.

- **Raw** uses two 32-byte updates per line. **Auto** uses the raw representation up to 64 bytes and tries packing above it.
- **Padded** uses the same packed fields as auto. The sender fills every extra line up to the raw line count with a sequence-dependent byte. The receiver reads all 64 bytes of each extra line before taking its timestamp or acknowledging. The test matches the number of distinct lines. It adds explicit stores and loads, and the last raw line can be partially occupied.
- **Empty** varies the position of the ready and acknowledgement pair inside one reserved huge page. The size column for empty is the pair index, 0–7, at intervals of 256 bytes. The two flags remain 128 bytes apart. Pair 0 is used for all payload cases.

For one-way timing, both cores now take timestamps during the 1,024 rewarm exchanges at the start of every batch. The same loop continues for 16,384 measured exchanges, overwriting the rewarm timestamps on both cores before pairing the samples. This avoids switching from untimed sender code to timed sender code at the first measured exchange. [Earlier control runs](results/mailbox/before/summary.csv) used a separate sender loop without timestamps during rewarm.

The CSV uses a `rotating_` prefix for rotating payloads. The one-way pass also counts samples at or above 300 and 500 ns, with rates per million computed from pooled event and observation counts. The breakdown by sequence modulo 8 and the number in the first 64 messages of each timed batch help identify patterns linked to measurement. JSON also records the most frequent sequence position modulo 64 among delays of at least 300 ns. All counting happens after timing.

Use the [build](#build-on-the-dell) and [run](#run) instructions below. Export these settings for each of three launches in separate fresh directories.

```sh
export BENCHMARK_TARGET=ping_pong
export BENCHMARK_FILTER='^ping/(5to4|4to5)/(rtt/(empty/[0-7]|(rotating_)?(raw|auto|padded)/(12|13))|one_way/(rotating_)?(raw|auto|padded)/(1|4|10|11|12|13|32))/'
export BENCHMARK_MIN_WARMUP_TIME=0.03 BENCHMARK_MIN_TIME=0.06s BENCHMARK_REPETITIONS=3
```

Rebuild the table with `.venv/bin/python -B ping_summary.py results/mailbox/[123]/results.json > results/mailbox/summary.csv`. Summarize earlier files without threshold counts separately.

## Fixed mailbox ping-pong

> The `ping_pong` loops, raw paths and function alignment have changed since these results were measured (see [Tight format and lock-step cases](#tight-format-and-lock-step-cases)). New runs are not directly comparable with them.

[Original findings and checks](results/ping/README.md) · [Interactive comparison](results/ping/latency.html) · [Summary CSV](results/ping/summary.csv) · [Original C++ loop](results/ping/ping_pong.cpp) · [Optimized assembly](results/ping/assembly.txt)

This experiment follows the two single-writer flags in [nviennot's read/write benchmark](https://github.com/nviennot/core-to-core-latency/blob/main/src/bench/read_write.rs#L25-L75). Each core writes its own 128-byte-aligned sequence number and polls the other with acquire loads. The sender writes directly to one fixed mailbox, publishes with a release store, then waits for acknowledgement before touching the payload again. The receiver reads in place and releases the acknowledgement. No queue, compare-exchange, pause instruction or application computation is in the loop.

- **Empty** measures only the ready/ack protocol.
- **Lines** copies 1–16 complete pre-encoded 64-byte lines into that same mailbox and reads each byte via vector loads. This includes the source loads and mailbox stores.
- **Raw and auto** use the same pre-parsed fields, construction and in-place field reads as the direct ring experiment. The data stays valid until acknowledgement. Timed messages fit. Tests exercise fallback.

**RTT** times 1,000 complete exchanges on the sender with two fenced clock readings. It includes the last acknowledgement. Only the empty signal has symmetric work, so the CSV always gives full round trips. **One-way** timestamps each message before construction and after the last field read, before acknowledgement. Each core records its own timestamps. The sender pairs 16,384 observations and builds the histogram outside timing, then discards another 1,024 exchanges before the next batch. Both modes verify 64 messages and warm up with 4,096 more before measurement. The timestamps and fences add overhead to the one-way pass. Never infer acknowledgement cost by subtracting the two modes.

These earlier runs used the archived `results/ping/ping_pong.cpp` as the source for the `ping_pong` target. In a fresh source copy, put that file at the project root before building to reproduce the original layout. Use the following settings in a fresh run directory per launch.

```sh
export BENCHMARK_TARGET=ping_pong
export BENCHMARK_FILTER='^ping/(5to4|4to5)/(rtt|one_way)/(empty/0|lines/[0-9]+|(raw|auto)/(1|2|4|10|11|12|13|16|32))/'
export BENCHMARK_MIN_WARMUP_TIME=0.05 BENCHMARK_MIN_TIME=0.08s BENCHMARK_REPETITIONS=3
```

Omit the filter to time all 32 update counts. Use `.venv/bin/python -B ping_summary.py results/ping/[123]/results.json > results/ping/summary.csv` to summarize the recorded JSON files. Directions remain separate. Unset `BENCHMARK_TARGET` and the filter before running the original ring suite.

## Direct construction and in-place access

[Interactive tails by launch](results/direct/latency.html) · [Direct and copy comparison](results/direct/comparison.csv) · [Tail counts and ranges](results/direct/tails.csv) · [All metrics](results/direct/summary.csv)

**Packing reduced single-message p50 and p99 at every compressible size tested. Streaming results depend on how far ahead the producer gets.** In the original ring, four updates gave a 7 ns p99 improvement and 41–44 million more updates/s in each of three launches. At 11 and 12, the tail gains repeated but the throughput change switched sign. At 10, 13, 16 and 32, all three launches lost throughput. A [follow-up experiment](results/diagnosis/README.md) reversed several throughput rankings just by changing the limit on outstanding messages. Use the one-way percentiles for isolated handoffs and avoid selecting a packing threshold from this stream alone.

Each cell shows raw → auto. Latencies are in ns and throughput is in millions of updates per second. Each value is the median of nine repetition results, three per process. The first two rows are controls.

| Updates | Lines | p50 | p99 | p99.9 | p99.99 | p99.999 | Throughput |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 1 → 1 | 87 → 87 | 116 → 118 | 124 → 125 | 229 → 227 | 626 → 636 | 17.8 → 17.8 |
| 2 | 1 → 1 | 87 → 87 | 106 → 107 | 121 → 122 | 229 → 231 | 639 → 640 | 45.6 → 45.1 |
| 4 | 2 → 1 | 107 → 89 | 133 → 126 | 136 → 130 | 238 → 234 | 655 → 650 | 80.6 → 121.7 |
| 10 | 5 → 3 | 130 → 123 | 141 → 129 | 154 → 142 | 266 → 254 | 660 → 664 | 182.6 → 150.1 |
| 11 | 6 → 3 | 133 → 123 | 145 → 129 | 158 → 132 | 276 → 253 | 669 → 664 | 179.8 → 181.0 |
| 12 | 6 → 3 | 133 → 123 | 144 → 129 | 156 → 133 | 279 → 256 | 664 → 662 | 188.7 → 196.7 |
| 13 | 7 → 4 | 137 → 128 | 154 → 152 | 160 → 156 | 290 → 278 | 670 → 679 | 222.5 → 167.5 |
| 16 | 8 → 4 | 144 → 128 | 159 → 153 | 165 → 158 | 299 → 272 | 683 → 672 | 253.9 → 232.9 |
| 32 | 16 → 8 | 201 → 174 | 229 → 212 | 240 → 226 | 470 → 334 | 747 → 712 | 652.8 → 338.6 |

The interface changed the conclusion at 12 updates. In the same launches, copying and reconstructing gave p99.9 of 161 → 169 ns. Direct access gave 156 → 133 ns. Its p99 improved by 15 ns in each launch and p99.9 by 21, 23 and 24 ns. At 13 the p99 improvement was only 1 ns within each process, comparable to control variation. Taking each policy's median separately across nine repetitions gives a 2 ns difference. The throughput loss at 13 was 49–58 million updates/s in each process.

### How much time can packing spend?

For a first estimate, compare extra work on the critical path with the time saved transporting fewer lines. At the observed CPU 4 speed, multiply the difference in ns by 5.088 for approximate core cycles. The pre-encoded control gave these savings.

| Full lines | p50 saving per launch (ns) | p50 saving in cycles | p99 saving per launch (ns) | Median p99.9 (ns) |
|---|---|---|---|---|
| 6 → 3 | 25, 23, 25 | 127, 117, 127 | 26, 23, 26 | 157 → 134 |
| 7 → 4 | 23, 26, 23 | 117, 132, 117 | 21, 22, 21 | 165 → 165 |

For 12 updates, packing added 2.71 ns to standalone construction and 0.38 ns to standalone field reads. At 13 the increases were 2.81 and 0.39 ns. These hot-buffer costs total about 16 cycles in both cases. The transport control writes and reads full lines using vector instructions. Field code touches partial lines and may overlap work with transfers. Subtracting the standalone costs from the control cannot predict one-way latency. Use the measured direct result for the decision at each percentile.

### Run checks and limits

The i7-13700 ran 94 cases × 3 randomized repetitions × 3 launches on 26 December 2026. Of 428,688,000 one-way observations, 195,696,000 used direct access. No histogram overflowed. Only about 7–16 observations per direct repetition lie beyond p99.999. The largest delays were 4.597 µs direct, 4.622 µs copied and 4.541 µs pre-encoded. Their cause is unknown. Streaming also varied, with one single-update auto measurement reaching 283.7 million updates/s against a median of 17.8. One outstanding message excludes queue buildup from latency measurement. All timed messages fit their intended representation.

The [first](results/direct/1/run.log), [second](results/direct/2/run.log) and [third](results/direct/3/run.log) logs show the same binary, successful field verification, 4,096 KiB of reserved huge pages, zero swap and successful memory locking. Setup took 582, 540 and 573 µs. CPU 5 produced and CPU 4 consumed. CPU 4 CPPC averaged 5,088 MHz in each launch with Turbo enabled, `nohz_full=4-6`, `mitigations=off` and ASLR enabled. Neither throttle counter rose. Idle and Turbo settings were restored each time. A preflight stopped at 48 °C before the third launch. The successful retry started at 45 °C in a fresh directory.

### Implementation and reproduction

The `direct_*` cases start with the same pre-parsed source fields in a layout distinct from the ring formats. The producer writes each field directly into the reserved ring slot. The consumer reads every logical field into registers before releasing the slot. Packed timestamps and IDs are expanded in registers. The compiler must supply register values for all six fields to an empty assembly statement. There is no intermediate normalized message, consumer output buffer, checksum or application work. The benchmark excludes wire parsing, and a real consumer cannot keep a pointer into a released slot.

The `transport` control sends 3, 4, 6 or 7 complete pre-encoded lines. It includes copying the prepared bytes into the ring, publication, polling and loading every byte. Check the [optimized assembly](results/direct/assembly.txt) for `construct`, `read_in_place`, `publish_bytes` and `read_bytes`. The opaque reader uses four 16-byte loads per line. Hardware cache transfers were not counted.

The `latency` reference still copies an existing normalized message and materializes another at the receiver. This measures a different interface, so differences from `direct_latency` include differences in source layout and access patterns.

To reproduce the direct comparison, export the following settings before starting each of three independent launches in fresh directories.

```sh
export BENCHMARK_FILTER='^((direct_(latency|stream|encode|decode)|latency)/(raw|auto)/(1|2|4|10|11|12|13|16|32)/|transport/)'
export BENCHMARK_MIN_WARMUP_TIME=0.1 BENCHMARK_MIN_TIME=0.1s BENCHMARK_REPETITIONS=3
```

The `direct_encode` and `direct_decode` cases measure standalone construction and field reads against hot storage. The `direct_stream` case allows multiple outstanding messages. The `direct_latency`, `transport` and `latency` cases allow one outstanding message and exclude the return acknowledgement. Field checks and byte-for-byte transport checks run outside timing, including wraparound and fallback tests.

To rebuild the two summary tables from the three saved launches, run these commands from the project directory.

```sh
.venv/bin/python -B summarize.py results/direct/[123]/results.json > results/direct/summary.csv
.venv/bin/python -B tails.py results/direct/[123]/results.json > results/direct/tails.csv
```

## Previous copy-path tail latency

[Interactive chart](results/tails/latency.html) · [Compact table](results/tails/tails.csv) · [Ranges](results/tails/summary.csv) · [Raw measurements](results/tails/results.json)

The Dell measured 639,240,000 messages in 320 timed repetitions. Each size and policy had five randomly interleaved repetitions with a 0.5 s warmup per case and a 0.2 s manual time target. Export `BENCHMARK_FILTER='^latency/'`, `BENCHMARK_MIN_TIME=0.2s` and `BENCHMARK_REPETITIONS=5` before running the wrapper to reproduce this configuration.

At 12 updates the raw p99 was 157 ns in all five repetitions, compared with 131–132 ns for packed. At p99.9 the ordering flipped to 161 ns raw versus 164–167 ns packed. At 13 updates packed was slower at both percentiles. Across all sizes, only 10, 11 and 12 updates showed lower median p99 with packing in this run.

The chart shows the median of five nearest-rank percentiles per case. Max is the single largest observation. Each repetition had 1,272,000 to 3,264,000 messages, so only about 13–33 samples lie beyond p99.999. No histogram samples overflowed. The largest observation was 1,098 ns. The [run log](results/tails/run.log) shows successful locking, 4,096 KiB of huge pages, unchanged throttle counts and restoration of the idle profile. The CPU 4 CPPC counter deltas give about 5,100 MHz.

These results include copies into the queue and reconstruction into a separate consumer buffer. Use the direct experiment above to compare the two interfaces within the same launches.

## Verified on the Dell, 26 December 2026

The [short sweep](results/validation/summary.csv) covered all 256 cases with 10 ms warmup, a 20 ms target and three repetitions. All 768 measurements passed validation. This run checked the migration. Use longer runs to evaluate packing.

The [streaming controls](results/controls/summary.csv) used 0.5 s warmup, a 1 s target and ten randomly interleaved repetitions per case. Both policies send raw updates at these sizes. Values are minimum / median / maximum in millions of updates per second.

| Updates | Raw | Auto |
|---:|---:|---:|
| 1 | 255.2 / 334.0 / 334.5 | 327.5 / 334.1 / 334.6 |
| 2 | 59.1 / 63.9 / 133.6 | 57.0 / 62.5 / 109.6 |

The policy medians are close. The two-update control still varies substantially across repetitions. This experiment does not establish which part of the measurement setup causes the variability.

Both runs used the same binary on the i7-13700, with `nohz_full=4-6`, `mitigations=off`, Turbo enabled, and the CPU 4 idle limit active for timing. CPU 4 CPPC averaged 5,098 MHz for the [sweep](results/validation/run.log) and 5,100 MHz for the [controls](results/controls/run.log). Memory locking and huge-page setup took 553 and 550 µs respectively. Neither throttle counter increased. The wrapper restored the initial profile after each run. Google Benchmark reported ASLR enabled. One SSH status check overlapped the short sweep, so treat it as a functional test only.

## Build on the Dell

Use a new source directory under `~/benchmarks/`. CMake 3.24+ downloads Google Benchmark v1.9.4 and verifies its SHA-256. The library stays in the build tree. For an offline build, supply `-DFETCHCONTENT_SOURCE_DIR_BENCHMARK=/path/to/benchmark-1.9.4`.

```sh
taskset -c 0-3,7 python3 -m venv --without-pip .venv
taskset -c 0-3,7 cmake -S . -B build -GNinja -DCMAKE_BUILD_TYPE=Release
taskset -c 0-3,7 cmake --build build -j5
taskset -c 0-3,7 ctest --test-dir build --output-on-failure
```

CTest checks round trips, line counts, offsets at their limits, overflow fallback and ring wraparound. The ping-pong self-check also verifies that each reuse changes the source over the entire 16,384-exchange cycle. The measurement wrapper uses the source folder’s virtual environment to validate the JSON. Assertions stay enabled in Release.

## Run

Follow the Dell's `~/AGENTS.md` preflight. Check for other users, benchmarks and builds before starting. Use the normal login account. From the source directory start a fresh detached run and leave the Dell quiet until it finishes.

```sh
src=$PWD
run=$(mktemp -d "$HOME/benchmarks/google-transfer.XXXXXXXX")
echo "$run"
cd "$run"
setsid nohup taskset -c 0-3,7 script -qec "bash $src/measure.sh" /dev/null </dev/null >run.log 2>&1 &
```

Default settings are 0.5 seconds of discarded warmup per benchmark case, a one-second measurement target, ten repetitions and random interleaving. Google Benchmark calibrates iterations on the first repetition and reuses the count. Later repetitions can run for different durations. The full 700-case sweep at these settings can take well over an hour. To focus on one size or change durations, export variables **before** starting the wrapper. For example, this selects both policies at 12 and 13 updates for copy-path one-way latency.

```sh
export BENCHMARK_FILTER='^latency/(raw|auto)/(12|13)/'
```

For a short validation sweep in a separate fresh directory, leave the filter unset and set `BENCHMARK_MIN_WARMUP_TIME=0.01`, `BENCHMARK_MIN_TIME=0.02s` and `BENCHMARK_REPETITIONS=3` in the environment.

The wrapper requires the Dell's permanent setup (every core locked at 3.0 GHz with sleep off, since 27 December 2026) and records binary identity, memory, CPPC, power state and thermal checks. The published results are older: they used Turbo and `latency-mode run`, so do not compare their times directly with new runs. Require `COMPLETE` in `run.log`. Calculate CPU 4 frequency in MHz as 2100 × Δdel / Δref from the two CPPC snapshots. Google Benchmark's CPU banner can report a stale frequency on this host. Inspect `console.txt` and keep `results.json` for analysis.

```sh
"$src/.venv/bin/python" "$src/summarize.py" results.json > summary.csv
# For runs with detailed latency counters
"$src/.venv/bin/python" "$src/tails.py" results.json > tails.csv
```

The summary uses independent min, median and max values over measured repetitions, skipping aggregate rows. Repetition indices do not imply simultaneous or paired runs. Stream diagnostics show medians. Filtered runs can leave the other policy blank. Only combine JSON files with comparable configurations.

## What is measured

- **latency** allows one outstanding message. Manual time starts before encoding and stops after the consumer reconstructs the last field, before acknowledgement. Both cores use a monotonic clock with load fences. Producer and consumer record timestamps separately. Google Benchmark's time column is the mean of one-way intervals. The p50 through p99.999 counters use a per-repetition histogram with 1 ns bins across batches of 24,000 messages. Samples of 65,535 ns or more increment overflow and still contribute to the mean. The process fails if any percentile is clipped. The manual time target excludes acknowledgement and histogram work.
- **stream** measures real elapsed time across an uninterrupted sequence from producer release through the last consumer release. One iteration is one message. Items per second counts updates. For each invocation, a separate untimed 100,000-message pass counts waits and polling reads. Every 67th message samples queued lines, including the message being consumed. These counters cannot explain stalls in a particular timed stream.
- **encode** and **decode** measure elapsed time per call on their respective cores, reusing a hot message and buffer. Raw costs are copies. These standalone timings cannot be subtracted from the pipeline time to isolate cache transfers.

A single producer on CPU 5 and consumer on CPU 4 persist through calibration, warmup and repetitions. The producer sleeps between jobs. For standalone encoding, the benchmark thread temporarily runs on CPU 5. Each transfer starts with 4,096 untimed messages and drains the ring before measurement. The ring has 4,096 cache lines. The timed stream rotates 64 prepared messages. The 12-byte slots hold field offsets relative to two per-line bases. Overflow falls back to raw for the entire message. Timed inputs fit.

Both worker stacks and hot buffers occupy two prefaulted 2 MiB reserved huge pages. The executable requires `mlockall(MCL_CURRENT | MCL_FUTURE)` and checks the process's HugeTLB allocation before timing. There is no unlocked fallback. Compiler barriers keep the decoded output observable without checksums or simulated application work.

The [older manual timings](previous/transfer/README.md) and [checksum experiment](previous/README.md) are separate baselines.
