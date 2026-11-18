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

## The fast path (1.0b4), 2026-11-03

A read or write of whole blocks into a buffer the DMA reaches is now
started in the caller's context and finished in the INT2 server: no
driver task in the loop, no task switches. The task keeps everything else
(odd buffers, 64-bit chunks, errors, probes) and takes over any fast
request that doesn't complete cleanly. PFS3 partition, same configs.

| request | 4.15 read KB/s | 4.15 CPU free | 1.0b3 | 1.0b4 read KB/s | 1.0b4 CPU free |
|---|---|---|---|---|---|
| 512 | 497 | 20% | 568 / 5% | 1037 | 10% |
| 4 KB | 3505 | 39% | 4184 / 7% | 6788 | 26% |
| 16 KB | 14906 | 28% | 15168 / 20% | 23994 | 42% |
| 64 KB | 44806 | 67% | 48837 / 47% | 72874 | 70% |
| 256 KB | 106545 | 100% | 117077 / 96% | 148857 | 100% |

| PFS3 files | 4.15 | 1.0b3 | 1.0b4 |
|---|---|---|---|
| write 4 MB | 15633 KB/s | 15814 KB/s | 17808 KB/s |
| read 4 MB | 34711 KB/s | 36571 KB/s | 48761 KB/s |
| create / read / delete 200 x 4 KB | 143 / 194 / 267 /s | 157 / 221 / 323 /s | 172 / 248 / 323 /s |

Twice the throughput of 4.15 on small requests and 1.4-1.6x on big ones,
with as much or more CPU left over from 16 KB up; only at 512 B and 4 KB
does 4.15 still leave more CPU free. On the real A530 (about 2 MB/s on
the 14 MHz bus) the transfer dominates and the gain is the per-command
overhead, a few percent of a 4 KB read. gvstat counts the fast path:
51,858 of 53,883 commands in a DriveTests Full run, none handed back.

Ordering: the fast path only starts when nothing is queued to the task or
running, and the task waits for a fast request in flight before a queued
one, so requests complete in the order given (devsoak's flush gate caught
a CMD_FLUSH overtaking an earlier read before that; PASS after). The gate
costs nothing measurable (second run: 1030 / 6892 / 24714 / 73792 /
149674 KB/s).

Direct SCSI (1.0b4): an HD_SCSICMD carrying a READ(10) or WRITE(10) with
a DMA-reachable buffer takes the fast path too (PFS3's PDS mode, HDToolBox
reads), so a PDS\3 partition is as fast as a PFS\1 one. A command that
ends with CHECK CONDITION is handed to the task and redone there, which
gives the program its sense data (flysuite: 9 of 5,303 such commands).

## The real A500, GVP 4.15, 2026-11-03

A500 + A530 (68EC030 @ 40 MHz), SCSI bus at 14 MHz, BlueSCSI v2 (Pico W)
with the 8 GB HD1 image, PFS3 19.2 (PDS\3 direct SCSI), gvbench unit 1,
files in DH1:GVPbench. The first numbers from the hardware itself.

| request | read KB/s | CPU free |
|---|---|---|
| 512 | 55 | 59% |
| 4 KB | 369 | 51% |
| 16 KB | 830 | 37% |
| 64 KB | 1458 | 16% |
| 256 KB | 2136 | 1% |

| PFS3 files | 4.15 |
|---|---|
| write 4 MB | 1314 KB/s |
| read 4 MB | 1463 KB/s |
| create / read / delete 200 x 4 KB | 32 / 43 / 80 per s |

Two things the emulator could not show. A command costs about 9 ms on
the BlueSCSI whatever its size (512 B = 55 KB/s), so per-command driver
overhead - task switches, the fast path - is in the noise there; the
transfer rate tops out at 2.1 MB/s. And 4.15 leaves LESS CPU the bigger
the request (1% free at 256 KB): it busy-waits while the DMA runs. Our
driver sleeps on the board's interrupt, so the same test should leave the
CPU mostly free - if INT2 works on the real card, which is the first thing
to look at after the burn (gvstat: INT2 calls vs commands).

(That did not hold: see the next section. While the DMA runs it has the
bus, and the CPU gets next to nothing under either driver.)

## The real A500, 1.0b5 against 4.15, 2026-11-18

The same machine and disk, the driver from an EPROM in the A530, PrismNet
running over the BlueSCSI's DaynaPORT (it polls the same bus). gvbench
unit 1, 3 s a test, files in DH1:GVPbench.

| request | 4.15 read KB/s | 4.15 CPU free | 1.0b5 read KB/s | 1.0b5 CPU free |
|---|---|---|---|---|
| 512 | 56 | 58% | 85 | 44% |
| 4 KB | 362 | 50% | 474 | 29% |
| 16 KB | 825 | 34% | 943 | 14% |
| 64 KB | 1407 | 18% | 1563 | 7% |
| 256 KB | 2124 | 2% | 2000 | 1% |

| PFS3 files | 4.15 | 1.0b5 |
|---|---|---|
| write 4 MB | 1342 KB/s | 1335 KB/s |
| read 4 MB | 1445 KB/s | 1525 KB/s |
| create / read / delete 200 x 4 KB | 31 / 42 / 77 per s | 29 / 40 / 65 per s |

With the network stopped 4.15 reads 98 / 605 / 1289 / 1770 / 2161 KB/s and
4 MB files at 1450 (write) and 1784 (read); 1.0b5 has not been measured
that way.

What made the difference was the WD33C93A's transfer period. The chip
paces its REQ/ACK by the period bits of the sync register even for an
asynchronous target, and 0 there is its slowest, 8 clock cycles a byte.
A 1 MB READ(10) straight on the chip, by period:

| period (cycles) | 8 (reg 0) | 7 | 6 | 5 | 4 | 3 | 2 |
|---|---|---|---|---|---|---|---|
| KB/s | 1137 | 1312 | 1551 | 1828 | 2226 | 2226 | 2327 |

The data was the same every time. The driver uses 4 cycles for disks and
leaves other device types at 8. Before that (the first burns) it read
64 KB requests at 905 KB/s.

The CPU left free is lower than under 4.15 at every size but the
smallest reads are faster; where the time goes has not been looked at.

