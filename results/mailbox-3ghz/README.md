# Mailbox test at a fixed 3.0 GHz (28 Dec 2026)

The same program (by hash), cases and three launches as [`../mailbox`](../mailbox/README.md), on the Dell's permanent setup: every core
at 3.0 GHz and never asleep, E-cores off, firmware updater off. Several settings changed at once, so no difference can be credited to one.

| 720 repetitions each | Turbo, 26-27 Dec | 3.0 GHz |
|---|---|---|
| Repetitions with a delay over 4 µs | 157 | **0** |
| Repetitions with a delay over 1 µs | 199 | 24 |
| Slowest one-way delay | 4.64 µs | 1.53 µs |
| One-way samples | 426 million | 263 million |

Typical times are about 1.5 to 1.7 times as long. Packing 10-12 or 32 updates still lowered p99 in both directions of all three launches,
and 13 still cost a few ns with a fixed address and saved about 35 ns with rotating ones.

Do not compare the ≥300 ns and ≥500 ns rates between the runs: at 3.0 GHz many ordinary large messages take that long.
The link between the cores (uncore) was not fixed: it may run from 0.8 to 4.6 GHz. `queue.sh` is the command.
