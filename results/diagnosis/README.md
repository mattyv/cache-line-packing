# Why streaming results jump

The one-way benchmark times a single handoff, starting just before construction and ending after the consumer reads the fields. The stream benchmark divides the duration of the entire stream by its message count. That gives the average interval between completions. Several messages can make progress together. Multiplying messages per second by the update count gives the reported updates per second.

For example, the [original results](../direct/comparison.csv) show 80.57 and 652.75 million raw updates/s at 4 and 32 updates. Divide by 4 and 32 and the rates are 20.14 and 20.40 million **messages**/s. This unit conversion explains the size of the rates. It leaves the raw vs packed percentage at any fixed size unchanged.

## What the consumer sees

The producer publishes every message by updating the tail. The consumer caches the last tail it saw. It can read every message up to that position before checking again. When it catches up, it polls until the tail advances. We counted these successful refreshes during timing. A refresh may require many polls. Messages per refresh is the total number of messages divided by the number of successful refreshes. It measures how much work the consumer finds each time, without measuring individual message delays.

In the [first diagnostic](lead/results.json), raw one-update messages were identical in all seven repetitions below. Timing included the producer's initial 128-message lead. After that initial wait, the consumer ran freely. The two groups arose within the same process and configuration.

| Repetitions | Messages per repetition | Successful refreshes | Messages per refresh | ns per completion |
|---:|---:|---:|---:|---:|
| 3 | 2,959,126 | 1,958,041–1,963,699 | 1.51 | 47.97–48.25 |
| 4 | 2,959,126 | 3,702–3,719 | 796–799 | 3.42–3.44 |

The same raw case starting empty took 46.69–48.57 ns across seven repetitions. A large lead can persist or disappear. The earlier one-update outlier had no simultaneous counters, so this reproduces the pattern without establishing the cause of that particular observation.

At 32 updates with an empty start the consumer saw a median of 25.98 raw messages per refresh and 1.04 packed. At four updates the order reversed to 1.76 raw and 2.33 packed. The path with more messages available per refresh had higher throughput in both comparisons. The extra counter can itself shift the timing, so compare within each diagnostic.

## Limiting outstanding messages

The [second diagnostic](window/results.json) changes how far ahead the producer may get, with both threads starting from a drained queue. The ring stays at 4,096 lines. A low limit forces the producer to check the consumer's progress more often. With the ring as the only limit, raw and packed messages occupy different amounts of space.

The table gives median ns per completed message, raw → auto, across five repetitions. Lower is faster. Even a limit of one includes waiting for the previous release in this streaming test. The one-way benchmark instead uses per-message timestamps and excludes the return acknowledgement.

| Max outstanding | 1 update | 4 updates | 12 updates | 13 updates | 32 updates |
|---|---:|---:|---:|---:|---:|
| 1 | 87.5 → 87.4 | 84.4 → 71.7 | 144.4 → 120.5 | 151.0 → 133.7 | 228.8 → 206.1 |
| 2 | 70.3 → 70.4 | 73.3 → 71.4 | 95.4 → 75.9 | 100.8 → 82.3 | 165.4 → 114.2 |
| 4 | 38.9 → 39.1 | 46.0 → 40.4 | 85.3 → 51.5 | 95.6 → 76.0 | 125.0 → 94.8 |
| 8 | 28.4 → 28.4 | 53.1 → 32.9 | 88.2 → 62.1 | 95.7 → 78.4 | 76.4 → 94.6 |
| 16 | 57.0 → 57.1 | 53.2 → 32.2 | 86.3 → 62.0 | 85.5 → 78.3 | 73.4 → 94.4 |
| 64 | 56.8 → 56.9 | 12.2 → 32.2 | 17.0 → 62.1 | 18.9 → 78.1 | 44.0 → 93.9 |
| Ring only | 56.0 → 56.2 | 49.8 → 32.2 | 62.5 → 61.6 | 53.1 → 78.5 | 48.5 → 92.8 |

At 12 updates, changing the limit from 16 to 64 took raw from 1.09 to 47.77 messages per successful refresh. Packed stayed at 1.22. All five raw repetitions at 64 were faster than all five packed repetitions, and all five raw repetitions at 16 were slower. Removing the extra limit brought raw back to 1.69 messages per refresh. Even the one-update control, where both policies execute the raw path, changed from 28 to 57 ns as the limit rose from 8 to 16.

The limit changes the timing of the producer's head checks and how much data the consumer sees together. A larger limit need not produce more overlap. These results establish sensitivity to queue behavior. They cannot identify a particular hardware stall or yield a universal cost per cache line. Keep the one-way percentiles separate from any throughput recommendation.

## Evidence and reproduction

[Lead experiment](lead-summary.csv) · [Window experiment](window-summary.csv) · [Lead log](lead/run.log) · [Window log](window/run.log)

Each experiment used a separate build. Apply [queue.patch](queue.patch) or [window.patch](window.patch) independently to a fresh copy of the original source with `patch -p1`. Follow the [Dell run instructions](../../README.md#run). Set warmup to 0.1 s and the target to 0.1 s. For the first experiment use seven repetitions and `^direct_(stream|lead128)/(raw|auto)/(1|2|4|10|11|12|13|16|32)/`. For the second use five repetitions and `^direct_(stream|window[0-9]+)/(raw|auto)/(1|4|12|13|32)/`. The JSON contains the two counters from the timed run in place of the older separate diagnostics. Each CSV summarizes the minimum, median and maximum of the iteration rows for `real_time` and `messages_per_refresh` by case.

Both runs used CPU 5 → 4, locked memory, 4,096 KiB of reserved huge pages and `mitigations=off`. CPU 4 CPPC averaged 5,097 MHz in both runs. Startup took 558 and 581 µs. All 602 measurements passed verification, throttle counts were unchanged and the power profile was restored. Each diagnostic used one process launch, so the exact values can vary on restart.
