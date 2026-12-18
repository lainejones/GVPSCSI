# GVPSCSI

New firmware for GVP's Series II SCSI controllers: the A530 (A500 side-car),
the A2000 HC+8, and the SCSI part of the G-Force and Combo accelerators.

It is one EPROM that replaces GVP's own (version 4.15). Nothing is installed
on the disk: the ROM holds the boot code, the SCSI driver
(`gvpscsi.device`) and a small CD file system, and the board starts from it
as it did from GVP's chip. None of it is GVP's code. The CD file system
follows fboldog's for the M-Tec MasterCard; see [Credits](#credits).

**Version 1.0.2.** It runs from an EPROM in a real A530 on an A500; see
[Tested with](#tested-with) for what has and has not been tried.

**It needs Kickstart 2.04 or later.** A machine with Kickstart 1.3 does not
start at all while this chip is fitted; see [Known issues](#known-issues).

## Features

- **Drop-in replacement for GVP's ROM**: swap the chip and switch on. The
  device name (`gvpscsi.device`) and the unit numbers are the same, and
  disks partitioned under GVP's ROM boot as they are.
- **Boots from the RDB**: mounts every partition, loads file systems kept in
  the RDB (PFS3, for example) and boots by boot priority.
- **Drives up to 2 TB**: TD64 and NSD 64-bit commands, so no direct-SCSI
  trick is needed past 4 GB. Direct SCSI (`HD_SCSICMD`) works too.
- **Boots from CD**: bootable Amiga CDs (CDTV, CD32, AmigaOS 3.2 style) with
  a small CD file system built into the ROM; discs can be changed.
- **Any buffer works**: memory the board's DMA cannot reach (odd addresses,
  32-bit RAM of an accelerator) goes through the driver's own buffer.
- **Interrupt driven**: the firmware's driver sleeps while a command runs
  instead of polling the chip.
- **Safe start**: hold the left mouse button at power-on and no hard disk is
  mounted, while the board's processor and memory stay on.
- **BlueSCSI and ZuluSCSI**: both work, as hard disks and as CD drives,
  inside the A530 or on its external 25-pin connector, also together on
  one bus.
- **Network adapters on the bus**: a BlueSCSI's DaynaPORT runs next to the
  disks, and the driver waits out a target that stalls.
- **Synchronous transfers** on request, with parity checking.
- **Standard tools work**: HDToolBox, PFS3 in either mode,
  [SCSIToolbox](https://github.com/lainejones/SCSIToolbox-Amiga), mount
  lists. Small tools for counters, a bus scan and
  benchmarks come with it.
- All of it in the board's 16 KB ROM, for the 68000 upwards. GPL-3.0.

## Using it

### What you need

- A GVP Series II SCSI board. Only the A530 has been run on real hardware.
- A 27C128 or 27C256 EPROM and a programmer.
- GVP's original chip, kept as the way back.

### Before burning

Nothing on the disk has to change. If you want to see first what the new ROM
will do with your drive, run `rdbseg` under the old ROM: it reads the RDB as
the ROM would and lists the partitions and file systems it would load.

### Installing

The board takes a 27C128 (16 KB) or a 27C256: for a 27C256 burn
`gvpscsi-27C256.bin`, which holds the 16 KB twice. Check the programmer's
checksum against the one in the release notes before writing.

An A530 has a jumper that turns the whole board off (a switch on the case
sets it). With it open the A500 runs on its own 68000 without the A530's
memory, ignores the ROM and goes to the insert-disk screen, whatever is in
the socket: check it first when a new chip seems dead.

Keep the 4.15 chip. If the new ROM does not boot, hold the left mouse
button at power-on (the mount is skipped) or put the old chip back.

### Units and device name

The device is `gvpscsi.device`, as under GVP's ROM, so mount lists, tool
types and network drivers that name it keep working. Unit number = SCSI ID
+ 10 x LUN (ID 0-6, LUN 0-7): unit 3 is ID 3, unit 13 is ID 3 LUN 1.

### HDToolBox and other disk tools

The ordinary tools work; nothing GVP-specific is needed.

- **HDToolBox** (OS 3.x): set the icon's tool type to
  `SCSI_DEVICE_NAME=gvpscsi.device`, or start it from a Shell:
  `SYS:Tools/HDToolBox gvpscsi.device`. An icon already set up for the GVP
  board works unchanged. Tested on the A500 with HDToolBox 47.17 (OS 3.2):
  it lists the BlueSCSI's three disks, reads their RDBs and shows the
  partitions. Saving a changed partition table from HDToolBox has not been
  tried on the real board with 1.0.
  A network adapter on the bus is listed as "Unknown": leave it alone.
- **PFS3**: both `PFS\3` (through TD64/NSD) and `PDS\3` (direct SCSI).
- **CD file systems**: OS 3.2's `L:CDFileSystem` from a mount list or
  `DEVS:DOSDrivers/CD0`, with `Device = gvpscsi.device` and the drive's
  unit.
- **[SCSIToolbox](https://github.com/lainejones/SCSIToolbox-Amiga)**, our
  toolbox for the BlueSCSI and ZuluSCSI (CDChanger, SDTransfer), works: its
  vendor commands to list and switch CD images go through the driver.
  Tested with CDChanger on the A500's BlueSCSI.
- **Network**: the BlueSCSI's DaynaPORT adapter runs with our
  [daynaport-amiga](https://github.com/lainejones/daynaport-amiga) SANA-II
  driver under [PrismNet](https://github.com/lainejones/PrismNet), our
  TCP/IP stack. That is the set-up of the test machine; other stacks have
  not been tried.
- **GVP's own FaaastPrep and its settings** are not needed. They have not
  been tried with this driver.

### Mount parameters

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

### Safe start and the boot menu

Hold the left mouse button alone at power-on or reset and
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

### Booting from a CD

With no partition on any hard disk, a bootable Amiga CD in a drive on the
board boots by itself. With hard disks present, hold both mouse buttons at
power-on until Kickstart's boot menu shows, and pick `CD0` there (OS 3.2:
this needs 1.0.2). Details are under
[CD boot in detail](#cd-boot-in-detail).

### A BlueSCSI on Wi-Fi

A BlueSCSI whose Wi-Fi
keeps changing between two access points of a mesh stands still for a second
or so each time. Up to 1.0b12 that gave read or write errors (error 20) and
lost packets in bursts lasting hours; since 1.0b13 the driver waits such a
stall out (10 seconds for a disk) and `gvstat` counts them. No wrong data was
seen in any test, before or after. The stalls themselves are cured in the
router: bind the BlueSCSI to one access point. A BlueSCSI that is thrown off
both access points at once gives up its Wi-Fi until the next reset.

### The tools

Shell commands, in the `C` drawer of the release archive or in `out/`
after a build. None is needed for normal use.

| | |
|---|---|
| `gvstat UNIT=n` | the driver's counters: commands, failed commands, time-outs, stalls waited out, how the ROM's mount went |
| `gvscan` | every SCSI ID as the driver sees it, with the time each step takes |
| `gvbench DEVICE=gvpscsi.device UNIT=n` | read speed by request size and the CPU left free |
| `gvsync UNIT=n` with `ON`, `OFF`, `SLOW` or `FAST` | synchronous transfers and the asynchronous pace for one target, until the next reboot |
| `rdbseg` | what the ROM would do with a drive's RDB |
| `gvdiag` | the chip and the DMA without the driver, for a board where nothing works |

## Tested with

Tested in WinUAE (A500 + A530, Kickstart/OS 3.2.3, FFS and
PFS3) and from an EPROM in a real A530 on an A500, with two SCSI devices:

- **BlueSCSI v2** inside the A530: boots OS 3.2 from PFS3 partitions with its
  DaynaPORT network adapter on the same bus (daynaport-amiga and
  PrismNet), reads 64 KB requests at about 1.9 MB/s and 256 KB ones at
  about 2.2 with PrismNet stopped
  (about as fast as GVP's 4.15, see `docs/benchmarks.md`), has booted from
  a CD image with the ROM's built-in CD file system and changed discs
  (1.0). With 1.0.1: odd-sized network packets arrive, and the new CD file
  system passes its test with disc changes when loaded by `Mount`; a CD boot
  was not repeated with it.
- **ZuluSCSI** on the A530's external 25-pin connector, together with the
  BlueSCSI inside: a hard disk image mounted by the ROM from its RDB (reads,
  writes and 150,000 test commands compared), a CD image read through OS
  3.2's CDFileSystem, and a boot from a CD image with no hard disk present.
- **Synchronous transfers** (`gvsync UNIT=n ON`) with both: they agree to
  208 ns, offset 12; reads and writes compared. They are no faster than the
  default on an A530, whose DMA is the limit at about 2.1 MB/s, so they stay
  off unless asked for.

Not tested: the AmigaOS 3.2 install CD itself (the CD drives were a
BlueSCSI's and a ZuluSCSI's), the A2000 HC+8 and the G-Force and Combo
boards (the code handles them; nobody has run it there), other
SCSI devices.

## Known issues

- **Kickstart 1.3 hangs at power-on** with this chip fitted, even for a
  floppy boot (WinUAE, A530, Kickstart 34.5: grey screen; GVP's 4.15 ROM
  and an empty socket start there). The ROM's start-up block is laid out
  one ROM byte per word (`DAC_BYTEWIDE`), and expansion.library 34's copy
  loop for that layout runs on into the next routine and overwrites its
  own stack before any of this ROM's code is called. The driver itself
  wants 2.04 too (`CachePreDMA`, `MEMF_24BITDMA`). Keep GVP's chip for
  1.3.
- One overnight test with the BlueSCSI roaming all the time (30 to 100
  changes an hour, a benchmark looping on a disk, the network running)
  stopped after 67 minutes: 13 rounds without a failed command, then the
  disk no longer answered while the machine itself still did. It could not
  be looked at before the power cycle, so the cause is not known. The same
  loop with PrismNet stopped ran 40 rounds (3 h 20 min) clean, but
  the BlueSCSI changed access points only 11 times in it. With the BlueSCSI
  bound to one access point this has not been seen.
- In the tests of 1.0b12 one read ended with error 25: the BlueSCSI did not
  answer a selection and then answered the retry with a medium error, which
  the driver passes on. It happened once, at `gvsync PERIOD=2`, on a day the
  BlueSCSI's Wi-Fi was roaming; whether that was the reason is not shown.

## How it works

The firmware has two parts: the driver, `gvpscsi.device`, and the board
ROM's boot code, which unpacks the driver and mounts the drives.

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
  SCSIToolbox's) are therefore read from the chip byte by byte, with
  no DMA. Everything a network adapter (SCSI type 3) sends is read that way
  too, whatever the length: its packets have odd lengths as often as even
  ones. A block read, or a longer answer from another device, of an odd
  length still loses its last byte, and so does any odd answer from a
  target set to synchronous transfers with `gvsync`.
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

## CD boot in detail

The ROM puts a CD-ROM drive on the boot list as `CD0` (`CD1`, ...) when the
disc in it is a bootable Amiga CD: the System ID of its ISO 9660 volume
descriptor is `CDTV` or `AMIGA BOOT`, as on CDTV, CD32 and AmigaOS 3.2
discs.

Nothing else is needed: the ROM has a small CD file system of its own
(`romcdfs/cdfs.c`). It reads plain ISO 9660 - names as they are on the disc,
without case, directories, files, dates - which is enough to boot a CD
and copy from it. It has no Rock Ridge, no Joliet and no audio. It is
[romcdfs](https://github.com/lainejones/romcdfs), shared with fboldog's
mtec-mastercard; see [Credits](#credits).

Discs can be changed (a real drive, or a BlueSCSI told to switch images):
the drive is asked every second, the new disc is mounted and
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

The buttons are looked at twice: early, when the ROM mounts the drives, and
again right before Kickstart's boot menu module runs, so holding them until
the menu shows is enough (1.0.2; before, only the early look counted and
was easy to miss).

Kickstart 3.2's boot menu restarts the machine when Boot is clicked and
takes up the picked device, by name, on the start after. The buttons are no
longer held then, so the ROM leaves itself a note when it makes `CD0` for
the menu: a resident tag that does nothing, kept by exec over the reset
like any KickTag. The next start finds it, makes `CD0` once more and takes
the note off exec's lists again. Up to 1.0.1 there was no note, and a
`CD0` picked in the 3.2 menu booted the hard disk instead.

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
BlueSCSI's CD drive (1.0b8) and, with no hard disk present, from a
ZuluSCSI's on the external connector (1.0b13). Not yet with the OS 3.2
CD. The boot menu with a hard disk present (1.0.2): in WinUAE
on Kickstart 3.2 (`GVP cdmenu`) and on a real A530 with three hard disk
partitions and a BlueSCSI's CD drive, `CD0` picked in the menu boots the CD,
and the start after it is a normal one again.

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

## Synchronous transfers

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

Tested on a real A530 with a BlueSCSI v2 and a ZuluSCSI: both agree to
208 ns, offset 12; files written and read back compared, the test patterns
of `gvhammer` without an error. In WinUAE the emulated drives do not answer
SDTR, so only the request and the fallback run there. The parity path has
not been exercised (no fault to provoke it). Try it on a scratch disk
first; on the original WD33C93 (not A) a smaller offset may be needed.

## Files

| | |
|---|---|
| `dev/gvp.c`, `dev/start.S` | the driver |
| `romcdfs/` | the small read-only ISO 9660 file system for the ROM's CD boot: a git submodule, [romcdfs](https://github.com/lainejones/romcdfs) (BSD-2-Clause). `dev/cdfs_host.h` is this driver's side of it |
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

The CD file system is a git submodule: clone with `--recurse-submodules`,
or run `git submodule update --init` afterwards.

Under WSL with amiga-gcc (Bebbo):

```
PATH=/opt/amiga/bin:$PATH make
```

`out/` then holds `gvpscsi.device`, the tools, `gvpscsi.rom` and
`gvpscsi-27C256.bin`. `make DEBUG=1` builds a driver with debug output
(it does not fit the ROM: for a disk-loaded driver only).
Everything is built for the 68000: the A530 is an A500 board, and the HC+8
sits in 68000 A2000s too.

## Credits

- **[mtec-mastercard](https://github.com/fboldog/mtec-mastercard)** by
  fboldog, a driver and boot ROM for the M-Tec T1230's SCSI option. The CD
  file system here is that project's `cdfs.c`, kept with fboldog as
  [romcdfs](https://github.com/lainejones/romcdfs) for both projects. Several
  ideas for the ROM came from it too: booting from CD, storing the driver
  packed and checking every build against a model of the unpacker, waiting
  for a drive that is still spinning up, and stopping the scan at a "last
  disk".
- **[ODFileSystem](https://github.com/reinauer/ODFileSystem)** by Stefan
  Reinauer (BSD-2-Clause), which mtec-mastercard's CD file system is based
  on. Its licence is in `LICENSE.ODFileSystem`.
- **[A4091 software](https://github.com/A4091/a4091-software)**, which
  mtec-mastercard's CD boot is based on.

## Licence

GPL-3.0-only, see `LICENSE`.
