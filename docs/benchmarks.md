# Benchmarks

`gvbench` (tools/gvbench.c) reads (and with `WRITE=`, writes) at several
request sizes and measures how much of the CPU a lowest-priority task still
gets meanwhile ("CPU free"). `FILES=` adds DOS file tests.

## WinUAE, 2026-11-03

A500 + GVP A530 (68030, cycle-exact, data cache on), KS/OS 3.2.3, the same
machine and the same disk images for both drivers (configs `GVP bench` and
`GVP bench 415`). WinUAE's DMA is far faster than the real card, so the KB/s
show the driver's overhead, not the A530's speed; the real numbers come from
the A500.

| request | 4.15 read KB/s | 4.15 CPU free | 1.0b1 read KB/s | 1.0b1 CPU free |
|---|---|---|---|---|
| 512 | 511 | 9% | 559 | 3% |
| 4 KB | 3862 | 21% | 4160 | 5% |
| 16 KB | 13848 | 36% | 15192 | 12% |
| 64 KB | 47200 | 60% | 48288 | 27% |
| 256 KB | 113664 | 100% | 114816 | 88% (run alone) |
| 256 KB, odd buffer | 3040 | 3% | 7424 | 5% |

| files | 4.15 | 1.0b1 |
|---|---|---|
| write 4 MB | 14027 KB/s | 14124 KB/s |
| read 4 MB | 15398 KB/s | 15633 KB/s |
| create 200 x 4 KB | 117 /s | 126 /s |
| read 200 x 4 KB | 171 /s | 194 /s |
| delete 200 | 338 /s | 425 /s |

Throughput is level or better; an odd buffer is 2.4x faster (68020+ copies
the bounce buffer by the long). 4.15 leaves more CPU at small requests: each
of our commands goes through the driver task (two task switches); `gvstat`
shows one interrupt per command and no polling. GVP's 4.15 has no
TD_GETGEOMETRY (gvbench falls back to READ CAPACITY there).

Run-to-run spread in WinUAE is large without cycle-exact (2x); only the
cycle-exact configs are comparable.

## PFS3 partition, 2026-11-03

The same GV1, now PFS\1 (pfs3aio 18.5 loaded from the RDB; 4.15 loads it
from the RDB too). Raw reads repeated for reference, 1.0b3 driver.

| request | 4.15 read KB/s | 4.15 CPU free | 1.0b3 read KB/s | 1.0b3 CPU free |
|---|---|---|---|---|
| 512 | 497 | 20% | 568 | 5% |
| 4 KB | 3505 | 39% | 4184 | 7% |
| 16 KB | 14906 | 28% | 15168 | 20% |
| 64 KB | 44806 | 67% | 48837 | 47% |
| 256 KB | 106545 | 100% | 117077 | 96% |

| PFS3 files | 4.15 | 1.0b3 |
|---|---|---|
| write 4 MB | 15633 KB/s (23% free) | 15814 KB/s (15% free) |
| read 4 MB | 34711 KB/s (41% free) | 36571 KB/s (28% free) |
| create 200 x 4 KB | 143 /s | 157 /s |
| read 200 x 4 KB | 194 /s | 221 /s |
| delete 200 | 267 /s | 323 /s |

PFS3 reads files at more than twice FFS's rate on this driver (36.5 vs
15.6 MB/s). The picture is the same as with FFS: throughput 5-10% ahead of
4.15 across the board, 4.15 keeps more CPU free while waiting.
