# GVPSCSI

New firmware for GVP's Series II SCSI boards: the A530 (A500 side-car), the A2000 HC+8, and
the SCSI part of the G-Force and Combo accelerators.

It is one EPROM that replaces GVP's own (version 4.15). Nothing is installed on the disk: the
ROM holds the boot code, the SCSI driver (`gvpscsi.device`) and a small CD file system. None of
it is GVP's code.

**Current version: 1.0.2** (December 2026).
[Download](https://github.com/lainejones/GVPSCSI/releases/latest) | [What changed](CHANGELOG.md)

## Before you start

- **Only the A530 has run on real hardware.** The code handles the A2000 HC+8, G-Force and
  Combo boards, but nobody has tried it there yet.
- **It needs Kickstart 2.04 or later.** A machine with Kickstart 1.3 does not start at all while
  this chip is fitted.
- **Keep GVP's 4.15 chip.** It is your way back.

## Features

- **Swap the chip and switch on.** Same device name and unit numbers, and disks partitioned under
  GVP's ROM boot as they are.
- **Drives up to 2 TB**, without direct-SCSI tricks past 4 GB.
- **File systems from the disk's RDB**, PFS3 for example, are loaded at boot.
- **Boots from CD**, with a small CD file system in the ROM; discs can be changed.
  The AmigaOS 3.2 install CD has not been tried yet.
- **BlueSCSI and ZuluSCSI** work as hard disks and CD drives, inside the A530 or on its external
  connector. A BlueSCSI's network adapter runs next to the disks.
- **Leaves the processor free:** the driver sleeps while a command runs. Reading is about as fast
  as with 4.15 ([benchmarks](docs/benchmarks.md)).
- **Safe start:** hold the left mouse button at power-on and no hard disk is mounted.
- **The usual tools work:** HDToolBox, PFS3, mount lists and
  [SCSIToolbox](https://github.com/lainejones/SCSIToolbox-Amiga).

## Installing

You need a 27C128 or 27C256 EPROM and a programmer.

1. Get the [latest release](https://github.com/lainejones/GVPSCSI/releases/latest). For a 27C256
   burn `gvpscsi-27C256.bin`; for a 27C128, `ROM/gvpscsi-27C128.bin` from the `.lha`.
2. Check the programmer's checksum against the one in the release notes.
3. With the machine switched off, swap the chip. Switch on.

If it does not boot, hold the left mouse button at power-on, or put the old chip back. On an
A530, check the board's on/off jumper first: with the board off, no ROM is used at all.

To see beforehand what the new ROM will do with your drive, run `rdbseg` from the release under
the old one.

## More

- [Using it](docs/using.md): the board, HDToolBox and PFS3, mount settings, safe start, the tools
- [Tested with, and known issues](docs/tested.md)
- [CD boot](docs/cd-boot.md): which discs, and the boot menu
- [How it works](docs/how-it-works.md): the driver, drives over 4 GB, transfer speeds
- [Building](docs/building.md) from source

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

GPL-3.0-only, see [LICENSE](LICENSE).
