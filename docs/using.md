# Using GVPSCSI

## Before burning

Nothing on the disk has to change. If you want to see first what the new ROM
will do with your drive, run `rdbseg` under the old ROM: it reads the RDB as
the ROM would and lists the partitions and file systems it would load.

## The EPROM and the board

The board takes a 27C128 (16 KB) or a 27C256: for a 27C256 burn
`gvpscsi-27C256.bin`, which holds the 16 KB twice. Check the programmer's
checksum against the one in the release notes before writing.

An A530 has a jumper that turns the whole board off (a switch on the case
sets it). With it open the A500 runs on its own 68000 without the A530's
memory, ignores the ROM and goes to the insert-disk screen, whatever is in
the socket: check it first when a new chip seems dead.

Keep the 4.15 chip. If the new ROM does not boot, hold the left mouse
button at power-on (the mount is skipped) or put the old chip back.

## Units and device name

The device is `gvpscsi.device`, as under GVP's ROM, so mount lists, tool
types and network drivers that name it keep working. Unit number = SCSI ID
+ 10 x LUN (ID 0-6, LUN 0-7): unit 3 is ID 3, unit 13 is ID 3 LUN 1.

## HDToolBox and other disk tools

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

## Safe start and the boot menu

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

## Booting from a CD

With no partition on any hard disk, a bootable Amiga CD in a drive on the
board boots by itself. With hard disks present, hold both mouse buttons at
power-on until Kickstart's boot menu shows, and pick `CD0` there (OS 3.2:
this needs 1.0.2). Details are in
[CD boot](cd-boot.md).

## A BlueSCSI on Wi-Fi

A BlueSCSI whose Wi-Fi
keeps changing between two access points of a mesh stands still for a second
or so each time. Up to 1.0b12 that gave read or write errors (error 20) and
lost packets in bursts lasting hours; since 1.0b13 the driver waits such a
stall out (10 seconds for a disk) and `gvstat` counts them. No wrong data was
seen in any test, before or after. The stalls themselves are cured in the
router: bind the BlueSCSI to one access point. A BlueSCSI that is thrown off
both access points at once gives up its Wi-Fi until the next reset.

## The tools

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
