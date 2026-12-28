# Fixed mailbox ping-pong on the Dell

[Interactive chart](latency.html) · [All medians and ranges](summary.csv) · [Method and reproduction](../../README.md#fixed-mailbox-ping-pong) · [Measured code](ping_pong.cpp) · [Assembly](assembly.txt)

**The effect of packing depends on the percentile.** At 4 and 32 updates packing improved one-way p99 and p99.9 in all three launches in both directions. At 13 it raised p99 in all six comparisons but lowered p99.99 in all six. A rule based on exceeding 64 bytes alone would miss this distinction.

For the original CPU 5 → 4 direction, packing 12 updates lowered p99 by 8, 14 and 28 ns across launches. At 13 it raised p99 by 7, 8 and 7 ns. Both save three lines. The earlier direct ring had shown a 15 ns improvement at 12 and a 1 ns improvement at 13 in each launch. The fixed mailbox uses tight polling and different timing batches, so this comparison cannot isolate the effect of address reuse. On CPU 4 → 5 the 12-update p99 gain reversed in one launch. Across both directions and every launch, packing 10–13 updates improved p99.99 by 42–163 ns. The experiment does not establish why.

The smallest raw controls help interpret the swings. At one and two updates both policies send raw, and their overall one-way p50, p99 and p99.9 agreed within each direction. Empty round-trip time still shifted between processes. In launch order the medians were 128.4, 106.4 and 128.4 ns on 5 → 4 and 122.9, 95.2 and 122.4 ns on 4 → 5. This variation occurs with no payload, packing or backlog.

## Reading the tables

All times are ns. Each pair below shows raw → auto. Each value is a median over nine repetitions. Each launch has three repetitions per case. The difference between two overall medians can differ from the changes within individual launches. The chart lets you inspect each launch and the full range.

RTT measures the mean time per full exchange within a repetition using batches of 1,000. The one-way percentiles come from a separate pass with timestamps on both cores. Clock reads, fences and timestamp storage change the loop. The time difference between these passes cannot isolate acknowledgement cost. A fixed mailbox also reuses the same lines immediately, so its results apply to that access pattern.

### CPU 5 → 4

Updates | Lines | RTT | p50 | p99 | p99.9 | p99.99 | p99.999
---:|---:|---:|---:|---:|---:|---:|---:
1 | 1 → 1 | 140.4 → 139.7 | 91 → 91 | 122 → 122 | 126 → 126 | 305 → 308 | 481 → 483
2 | 1 → 1 | 141.8 → 138 | 92 → 92 | 123 → 123 | 128 → 128 | 315 → 326 | 485 → 484
4 | 2 → 1 | 146.5 → 139.3 | 94 → 96 | 133 → 126 | 135 → 127 | 300 → 222 | 497 → 499
10 | 5 → 3 | 175.4 → 156.2 | 113 → 125 | 131 → 147 | 149 → 148 | 311 → 243 | 612 → 515
11 | 6 → 3 | 174.4 → 169.8 | 117 → 124 | 150 → 146 | 153 → 148 | 306 → 242 | 638 → 518
12 | 6 → 3 | 171.5 → 170.5 | 123 → 119 | 155 → 145 | 163 → 147 | 314 → 225 | 638 → 511
13 | 7 → 4 | 180.4 → 171.1 | 125 → 133 | 162 → 167 | 170 → 169 | 319 → 265 | 695 → 533
16 | 8 → 4 | 176 → 174.3 | 167 → 165 | 175 → 170 | 180 → 172 | 286 → 269 | 633 → 550
32 | 16 → 8 | 217.6 → 225.7 | 191 → 175 | 214 → 198 | 232 → 219 | 306 → 287 | 589 → 571

### CPU 4 → 5

Updates | Lines | RTT | p50 | p99 | p99.9 | p99.99 | p99.999
---:|---:|---:|---:|---:|---:|---:|---:
1 | 1 → 1 | 131.4 → 131.9 | 94 → 94 | 131 → 131 | 135 → 135 | 314 → 316 | 490 → 485
2 | 1 → 1 | 140 → 139.3 | 95 → 95 | 133 → 133 | 138 → 138 | 331 → 329 | 488 → 489
4 | 2 → 1 | 165.3 → 137.3 | 100 → 97 | 138 → 136 | 141 → 137 | 328 → 201 | 515 → 489
10 | 5 → 3 | 156.4 → 137.1 | 119 → 130 | 148 → 146 | 158 → 152 | 330 → 242 | 669 → 514
11 | 6 → 3 | 137 → 135.5 | 126 → 132 | 159 → 152 | 164 → 154 | 366 → 250 | 650 → 516
12 | 6 → 3 | 136.6 → 144.4 | 126 → 126 | 156 → 153 | 163 → 155 | 324 → 242 | 646 → 516
13 | 7 → 4 | 152.2 → 150.2 | 132 → 141 | 171 → 179 | 179 → 181 | 359 → 274 | 743 → 542
16 | 8 → 4 | 170.9 → 163 | 137 → 151 | 178 → 175 | 184 → 177 | 338 → 276 | 761 → 555
32 | 16 → 8 | 226.7 → 216 | 194 → 182 | 231 → 207 | 242 → 219 | 307 → 300 | 599 → 577

### Full-line control

The first value is CPU 5 → 4 and the second is CPU 4 → 5. Zero lines measures the empty signal. All times are in ns.

Full lines | RTT | p50 | p99 | p99.9
---:|---:|---:|---:|---:
0 | 128.4 / 121.2 | 83 / 87 | 87 / 91 | 89 / 93
1 | 144 / 153.7 | 87 / 91 | 120 / 128 | 126 / 131
2 | 148 / 153 | 89 / 97 | 126 / 135 | 131 / 138
3 | 152.1 / 154.7 | 127 / 131 | 135 / 138 | 137 / 142
4 | 172.9 / 165.4 | 109 / 114 | 142 / 146 | 144 / 149
5 | 171.7 / 166.3 | 110 / 111 | 146 / 149 | 149 / 152
6 | 188.6 / 182.1 | 145 / 149 | 153 / 155 | 154 / 157
7 | 181 / 188.2 | 119 / 122 | 156 / 160 | 158 / 161
8 | 193.3 / 195.6 | 157 / 163 | 163 / 167 | 164 / 168
9 | 184.9 / 200.1 | 134 / 133 | 169 / 173 | 171 / 174
10 | 189.3 / 195.7 | 136 / 138 | 177 / 177 | 195 / 181
11 | 206.2 / 207.6 | 142 / 146 | 181 / 187 | 185 / 205
12 | 208.9 / 209.6 | 183 / 182 | 193 / 194 | 268 / 282
13 | 224.1 / 215.6 | 154 / 157 | 214 / 230 | 255 / 268
14 | 227.4 / 209.2 | 159 / 193 | 218 / 265 | 304 / 306
15 | 265.5 / 262 | 185 / 202 | 294 / 288 | 314 / 324
16 | 270.7 / 248.6 | 224 / 225 | 306 / 307 | 336 / 346

For CPU 5 → 4 the full-line control's p99 fell by 18 ns from six to three lines and 14 ns from seven to four. At the observed CPU 4 frequency these correspond to roughly 92 and 71 core cycles. These are differences between observed percentiles of full-line transfers. The field loops use different instructions and touch partial lines. A compression budget inferred by subtraction would miss the 13-update reversal.

## Validation

Three launches of the same binary ran 140 cases each with three randomly interleaved repetitions, 0.05 s warmup per case and a 0.08 s manual time target. The runs completed 426,792,000 timed round trips and 551,436,288 separately timed one-way handoffs. No histogram overflowed. One-way repetitions contained 507,904–1,392,640 observations. Only about 5–14 observations per repetition lie beyond p99.999, so use caution there. The maximum delay was 4.702 µs.

| Launch | JSON | CPU 4 CPPC | Temperature | Setup and locking | Summary |
|---|---|---:|---:|---:|---|
| [1](1/run.log) | [Raw](1/results.json) | 5,091 MHz | 43–59 °C | 560 µs | [CSV](1/summary.csv) |
| [2](2/run.log) | [Raw](2/results.json) | 5,091 MHz | 45–60 °C | 575 µs | [CSV](2/summary.csv) |
| [3](3/run.log) | [Raw](3/results.json) | 5,091 MHz | 45–63 °C | 547 µs | [CSV](3/summary.csv) |

Both CTest checks passed. Each benchmark invocation checked 64 messages before warming up. All three launches used the i7-13700 with Turbo enabled, `nohz_full=4-6`, `mitigations=off`, ASLR enabled, a CPU 4 idle limit, successful `mlockall` and 4,096 KiB of reserved huge pages. Neither throttle count increased and the initial profile was restored each time. The two cores were pinned. Only CPU 4 had the idle limit. The benchmark excludes parsing, application work and queueing.
