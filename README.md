# GVPSCSI

A new driver and boot ROM for GVP's Series II SCSI controllers: the A530 (A500
side-car), the A2000 HC+8, and the SCSI part of the G-Force and Combo
accelerators. It replaces GVP's `gvpscsi.device` 4.15 and its EPROM.

**Status: beta (1.0b12).** Driver and ROM boot are tested in WinUAE (A500 + A530,
Kickstart/OS 3.2.3, FFS and PFS3) and, since 1.0b5, from an EPROM in a real A530
on an A500 with a BlueSCSI v2: it boots OS 3.2 from PFS3 partitions with a
DaynaPORT network adapter on the same bus, and reads 64 KB requests at about
1.5 MB/s where GVP's 4.15 does 1.4, and it has booted from a CD image with its
built-in CD file system and changed discs (BlueSCSI images). Still untested on
the real board: a real CD-ROM drive, synchronous transfers, other SCSI devices.

**Known issue (1.0b12 and older): read errors with a network adapter on the
bus.** On the A530 the SCSI chip now and then stops answering for about a
second (every register reads $FF). The command in progress fails, the driver
resets the chip and carries on. `gvstat` shows each event as failed commands
with 70,001 busy polls.

- It happens only after a command whose target sent less data than was asked
  for, where the driver reads the status byte by hand: about once in 10,000
  such commands. Disks almost never end a command that way; a BlueSCSI
  DaynaPORT does at every packet poll, several times a second.
- So without a network adapter it does not show: two hours of disk benchmarks,
  about 394,000 commands, without one failure.
- With the network running, the failed command is often a network poll (a lost
  packet, sent again by TCP), but the command right after it can fail too, and
  that may be a disk read or write: a program then gets a read or write error
  (error 20). In an hour of disk benchmarks with the network running it was 5
  of 12 rounds. No wrong data was seen in any test, only failed commands.
- It is not the network adapter itself: the same failures come from a disk
  alone when a test program sends it short transfers, network stopped.
- The cause is not found yet. It comes and goes: the same driver code that
  failed about once in 10,000 in the afternoon ran 160,000 of these commands
  without a failure a few hours later, after the machine had been switched
  off and the EPROM changed. A pause before the chip's status register is
  read (tried 11.12.2026) is therefore not shown to be the fix. Under test:
  whether it depends on how long the machine has been running.

Until then: on a machine with a DaynaPORT on the same bus, expect an
occasional read or write error under heavy disk and network load together;
trying again works.
**Known issue.** In the same tests one read ended with error 25: the BlueSCSI
did not answer a selection and then answered the retry with a medium error,
which the driver passes on. It happened once, at `gvsync PERIOD=2`; whether
the drive or the driver is at fault is not known yet.

## What it does

- **gvpscsi.device**: drives the board's WD33C93 SCSI chip and GVP's DMA
  controller. Each command is one select-and-transfer; the driver sleeps on
  the board's interrupt (INT2) while it runs instead of polling the chip.
- **The fast path**: an ordinary read or write of whole blocks into memory the
  DMA can reach is started straight from the calling task and finished in
  the interrupt handler, without a trip through the driver task. Everything else
  (odd or unreachable buffers, errors, 64-bit commands, probes) goes through
  the driver task, which also takes over any fast request that does not
  complete cleanly. Requests always complete in the order they were sent.
- **Buffers anywhere**: the DMA reaches only the low 16 MB and only even
  addresses. Other buffers (an odd address, an accelerator's 32-bit RAM) go
  through the driver's own 32 KB bounce buffer, so any buffer works.
- **Odd lengths**: the DMA also moves whole words, so the last byte of an
  odd count never reaches memory. Answers of up to 4096 bytes to anything
  but a block read (INQUIRY, MODE SENSE, vendor commands such as the
  BlueSCSI toolbox's) are therefore read from the chip byte by byte, with
  no DMA. A block read, or a longer answer, of an odd length still loses
  its last byte.
- **Commands**: CMD_READ/WRITE, TD_FORMAT, the 64-bit TD_* and NSCMD_TD_*
  commands, HD_SCSICMD (direct SCSI, including PFS3's PDS mode and
  HDToolBox), TD_GETGEOMETRY, NSCMD_DEVICEQUERY, change interrupts, eject,
  write-protect state and a watchdog timer for commands that never finish.
- **The board ROM**: a DiagArea that unpacks the driver from the ROM at boot
  (it is stored packed; with the CD file system about 1 KB of the 16 KB is
  left),
  mounts the
  drive's partitions from its RDB and boots from them. File systems kept in
  the RDB (PFS3, for example) are loaded by the ROM's own hunk loader, so a
  PFS3 boot partition works without a file system in Kickstart. A drive
  that is still spinning up is started and waited for (about 10 s). An RDB
  with "last disk" set ends the scan, so empty ids after it cost no time.
- **Safe start**: hold the left mouse button alone at power-on or reset and
  the ROM mounts nothing for that boot, so the machine starts from floppy
  (or shows the insert-disk screen) even when a hard disk's startup is
  broken. Only the hard disk boot is stopped. The board's processor (the
  A530's 68030) and its memory stay active, so the machine runs at full
  speed with all its RAM; gvpscsi.device is still loaded too, so
  HDToolBox or a mount list reaches the drives. (The A530's own switch
  also gets you to the insert-disk screen, but it turns the whole board
  off: no 68030 and none of its memory, just the A500's 68000.) With both
  buttons held (Kickstart's boot menu) the drives are mounted and listed
  as usual.

Unit number = SCSI ID + 10 x LUN (ID 0-6, LUN 0-7).

## Drives over 4 GB, and direct SCSI

The old 32-bit commands (CMD_READ, CMD_WRITE) give a byte offset, so they
stop at 4 GB. GVP's 4.15 driver knows nothing else, which is why a big drive
on it needs a file system in direct-SCSI mode (PFS3 as `PDS\3`) to reach
past 4 GB.

gvpscsi.device also takes the 64-bit commands, both TD64 (`TD_READ64`, ...)
and NSD (`NSCMD_TD_READ64`, ...), and every transfer goes to the drive as
READ(10) / WRITE(10) with a 32-bit block number. So:

- A drive or partition can be up to **2 TB** (with 512-byte blocks).
- **Direct SCSI is no longer needed** to get past 4 GB. FFS on OS 3.2 and
  PFS3 (`PFS\3`) use TD64/NSD on their own.
- **Direct SCSI still works**, and is as fast: an HD_SCSICMD carrying a
  READ(10) or WRITE(10) takes the same fast path, so an existing `PDS\3`
  partition made under 4.15 can stay as it is.

A fixed disk that answers a transfer with UNIT ATTENTION gets the transfer
once more before an error is reported. A drive the driver knows that does
not answer its selection is asked again for about 5 seconds: a BlueSCSI can
be deaf for a moment (after a bus reset, or while its Wi-Fi joins), and
without that the file system gets a selection time-out at once (PFS3's
"Error 172", seen on the A500 under 4.15 as well).

## Booting from a CD

The ROM puts a CD-ROM drive on the boot list as `CD0` (`CD1`, ...) when the
disc in it is a bootable Amiga CD: the System ID of its ISO 9660 volume
descriptor is `CDTV` or `AMIGA BOOT`, as on CDTV, CD32 and AmigaOS 3.2
discs.

Nothing else is needed: the ROM has a small CD file system of its own
(`dev/cdfs.h`). It reads plain ISO 9660 - names as they are on the disc,
without case, directories, files, dates - which is enough to boot a CD
and copy from it. It has no Rock Ridge, no Joliet and no audio.

Discs can be changed (a real drive, or a BlueSCSI told to switch images):
the drive is asked every two seconds, the new disc is mounted and
Workbench shows it. A disc that still has locks or open files stays on the
list as a volume that is not mounted, and they work again when the same
disc is back in.

A full CD file system is used instead when there is one: the one Kickstart
has for DosType `CD01` (0x43443031), or the one in the RDB of a hard disk
on the board. Add `L:CDFileSystem` from OS 3.2 to that disk's RDB with
HDToolBox ("Add/Update file systems", DosType 0x43443031) or with
`tools/rdbfs.py IMAGE.hdf CDFileSystem 0x43443031`. No partition needs to
use it.

The ROM offers the CD in two cases only, so that it does not get in the way
of a system that mounts its own `CD0`:

- **No partition was found** on any hard disk (a blank machine: the install
  case). `CD0` is then the only thing to boot from, and the machine boots it.
- **Both mouse buttons are held at power-on**, which is how Kickstart's boot
  menu is called up. `CD0` is in its list of boot devices (boot priority -1,
  just below a hard disk partition's usual 0).

With partitions and no buttons the ROM leaves the drive alone and the
system's own `DEVS:DOSDrivers/CD0` mounts it as usual. (Up to 1.0b8 the ROM
always made `CD0` for a bootable disc, and OS 3.2's Mount then complained
that `CD0:` was already mounted.) CD-ROM drives are looked for at every id,
also after a "last disk". If the boot menu is used and a hard disk is
booted after all, that complaint can still appear for that one boot.

Tested in WinUAE: with CDFileSystem 47.26 from an RDB (configs `GVP
cdmount`, `GVP cdboot`) and with the built-in file system (`GVP cdfs`: a
real 280 MB disc listed, files copied and compared, discs swapped with
WinUAE's `uae-configuration cdimage0 ...`; `GVP cdonly`: boots an image
from `tools/mkiso.py`). On a real A530 the same image booted from a
BlueSCSI's CD drive (1.0b8). Not yet with a real drive or the OS 3.2 CD.

## The pace of asynchronous transfers

The WD33C93A paces every byte by a "transfer period", also for an
asynchronous target. The driver runs disk-type devices (disks, CD-ROM and
optical drives) at 4 chip cycles a byte, about twice the data rate of the
chip's slowest setting (8 cycles), and leaves everything else (tapes,
scanners, network adapters) at the slowest. On an A530 with a BlueSCSI v2
that is 2.2 MB/s against 1.1 at the chip, as fast as GVP's 4.15.

Asynchronous transfers carry no parity check, here or under 4.15. If a
drive gives wrong data or odd errors, try it at the slow pace:

```
gvsync UNIT=1 SLOW
gvsync UNIT=1 FAST
gvsync UNIT=1
```

It lasts until the next reboot. The fast pace has been measured with a
BlueSCSI v2 only.

`gvsync UNIT=1 PERIOD=<n>` sets the pace in chip cycles a byte, 2 (the
fastest) to 8 (SLOW); FAST is 4. It is there for measuring. On an A530 with
a BlueSCSI v2, 3 or 2 cycles read 256 KB requests 3 to 10% faster than 4
and smaller requests no faster, and one read at 2 failed (see the known
issues), so disks stay at 4.

## Synchronous transfers (experimental)

Every target starts asynchronous, as GVP's 4.15 has it. `gvsync` asks one
target for synchronous transfers, until the next reboot:

```
gvsync UNIT=1 ON
gvsync UNIT=1
gvsync UNIT=1 OFF
```

The driver sends the target an SDTR message offering 208 ns and an offset
of 12 (the WD33C93A's FIFO), about 4.8 MB/s at most, and uses what the
target answers. Without ON or OFF, `gvsync` shows what is agreed and how
the last request went. A target that does not answer, or answers MESSAGE
REJECT, stays asynchronous. When a synchronous transfer goes wrong the
driver asks the target for asynchronous transfers again and gives up on
synchronous for it; after a target reset (UNIT ATTENTION, power on or
reset) it asks again. Only boards whose chip runs at 14 MHz are handled;
on the slower clock it stays asynchronous.

Synchronous transfers are checked for parity, asynchronous ones are not
(as under 4.15). For a synchronous target the chip stops on a SCSI parity
error in a byte it reads; a target that reports a parity error in a byte we
sent (ABORTED COMMAND, 0x47) counts too. Either way the target goes back to
asynchronous and the command is sent once more, so a bad cable or
termination costs speed instead of corrupting a file. `gvsync` then says
"a parity error: back to asynchronous". A tape is not sent the command
again: the driver reports the error instead.

Tested in WinUAE only, where the emulated drives do not answer SDTR: the
request and the fallback work, the synchronous transfers themselves have
not run anywhere yet. Try it on a scratch disk first; on the original
WD33C93 (not A) a smaller offset may be needed.

## Files

| | |
|---|---|
| `dev/gvp.c`, `dev/start.S` | the driver |
| `dev/cdfs.h` | the small read-only ISO 9660 file system for the ROM's CD boot |
| `dev/rdbmountcore.h` | RDB reading, hunk loading and mounting, shared by the ROM and the tools |
| `rom/diag.S` | the board ROM's DiagArea: unpacker and loader (one segment, a relocation table of a byte an entry) |
| `tools/mkrom.py` | puts the DiagArea and the packed driver together as `gvpscsi.rom` (16 KB) and `gvpscsi-27C256.bin` (the 16 KB twice, for a 27C256) |
| `tools/pack.py` | the packer for the driver in the ROM (an LZ format of its own) and a model of the ROM's unpacker, which every build is checked against |
| `tools/gvbench.c` | speed by request size, the CPU left free meanwhile, DOS file tests; `LOG=` appends to a file |
| `tools/gvstat.c` | the driver's counters: commands, interrupts, bounces, fast path, ROM mount progress, the last failed command |
| `tools/gvscan.c` | every SCSI id as the driver sees it, with the time each step takes |
| `tools/gvds.c` | reads as PFS3's direct-SCSI mode does, compared with CMD_READ, then a sweep; reads only |
| `tools/gvdiag.c` | the chip and the DMA without the driver: INQUIRY and block 0 by programmed I/O and by DMA. For a board where nothing works |
| `tools/romdump.c` | the board's ROM as the Amiga reads it, to a file, and how far its boot code got |
| `tools/shortxfer.c` | commands that ask for more than the target sends (short transfers), mixed with reads |
| `tools/gvsync.c` | synchronous transfers for one target: on, off, or what is agreed; the pace of asynchronous ones |
| `tools/rdbseg.c` | what the ROM would do with a drive's RDB: partitions, file systems, loaded both ways and compared. Run it under the old ROM before burning |
| `tools/bootnodes.c`, `resmods.c`, `segtest.c`, `gvrom.c` | test aids for the ROM build |
| `tools/rdbfs.py` | puts a file system into an HDF's RDB, as HDToolBox does (host side) |
| `tools/mkiso.py` | a small bootable Amiga CD image for testing the CD boot (host side) |
| `docs/benchmarks.md` | WinUAE and real-A500 numbers |
| `CHANGELOG.md` | what changed, version by version |

## Building

Under WSL with amiga-gcc (Bebbo):

```
PATH=/opt/amiga/bin:$PATH make
```

`out/` then holds `gvpscsi.device`, the tools, `gvpscsi.rom` and
`gvpscsi-27C256.bin`. `make DEBUG=1` builds a driver with debug output
(it does not fit the ROM: for a disk-loaded driver only).
Everything is built for the 68000: the A530 is an A500 board, and the HC+8
sits in 68000 A2000s too.

## Burning the ROM

The board takes a 27C128 (16 KB) or a 27C256: for a 27C256 burn
`gvpscsi-27C256.bin`, which holds the 16 KB twice. Check the programmer's
checksum against the one in the release notes before writing.

An A530 has a jumper that turns the whole board off (a switch on the case
sets it). With it open the A500 runs on its own 68000 without the A530's
memory, ignores the ROM and goes to the insert-disk screen, whatever is in
the socket: check it first when a new chip seems dead.

Keep the 4.15 chip. If the new ROM does not boot, hold the left mouse
button at power-on (the mount is skipped) or put the old chip back.

## Mount parameters

The driver handles any buffer itself, so no setting is needed for it to
work. For speed:

- **MaxTransfer**: `0x7FFFFFFF`, or any large value. The driver splits big
  requests itself (8 MB a command).
- **Mask**: `0xFFFFFFFE` on an A530 or a 68000 A2000, where all RAM is within
  the DMA's 16 MB (`0xFFFFFFFF` works too; an odd buffer then goes through
  the bounce buffer). With an accelerator that has 32-bit RAM above 16 MB,
  use `0x00FFFFFE`, so the file system keeps transfers where the DMA reaches
  them instead of every one going through the 32 KB bounce buffer.
- **BufMemType**: `0` or `1` (any memory) when all RAM is in reach. With
  32-bit RAM above 16 MB, use memory the DMA reaches for the file system's
  own buffers: `0x200` (MEMF_24BITDMA, OS 3.x) or `3` (chip).

## Licence

GPL-3.0-only, see `LICENSE`.
