# Changes

## 1.0.2 (18.12.2026)

- **A CD picked in Kickstart 3.2's boot menu booted the hard disk.** That
  menu restarts the machine when Boot is clicked and takes up the picked
  device, by name, on the next start; by then the buttons were no longer
  held and the ROM made no `CD0`. Seen on an A500 with an A530. The ROM now
  leaves a note when it makes `CD0` for the menu (a resident tag that does
  nothing, kept by exec over the reset), makes `CD0` once more on the next
  start and takes the note away again.
- The mouse buttons are looked at a second time, right before Kickstart's
  boot menu module runs (the ROM links a small module of its own in front
  of and behind "bootmenu" in exec's list). Before, they had to be down at
  the one moment the ROM mounted the drives, and the menu then came up
  without `CD0`.
- Tested in WinUAE (A530, Kickstart 47.115, config `GVP cdmenu`): both
  buttons held, `CD0` picked in the menu, the CD boots. With a choice
  stored the way the menu stores it (`test/exp/kicknote`): `CD0` boots the
  CD, `DH0` boots the disk and exec's kick lists are empty afterwards. A
  normal start has no `CD0` and no note; a CD with no hard disk boots as
  before; Kickstart 3.1 starts.
- On the real board (A500, A530, Kickstart 47.115, BlueSCSI with three hard
  disk partitions and a CD image): `CD0` picked in the boot menu boots the
  CD; after a reset the hard disk boots as usual, without a `CD0` from the
  ROM and with exec's kick lists empty.
- romcdfs 1.1 (was 1.0): it includes a system header itself; no change in
  the code built from it.

## 1.0.1 (17.12.2026)

- **A network adapter on the bus lost most packets of an odd length.** The
  adapter's driver asks for up to 32 KB and gets what packets there are;
  a read that long went through the board's DMA, which moves whole words,
  so the last byte of an odd count never reached memory and the packet with
  it was thrown away. Seen on an A500 with an A530 and a BlueSCSI: pings
  giving odd-sized frames over 60 bytes were answered about 1 time in 10,
  even-sized ones nearly always. Everything a network adapter (SCSI type 3)
  sends is now read byte by byte, at any length.
- Such a read gives up when no byte has come for about 5 s, not 5 s after
  its start.
- Tested in WinUAE: 352 reads of 4095 to 60000 bytes, odd and even lengths
  and addresses, compared (`test/exp/handread.c`, with a driver built to
  treat every unit as a network adapter), and the disk tests with the normal
  build. WinUAE's DMA does not lose the odd byte, so the cure was proven on
  the real board: on the A500, pings of 61, 63, 101, 255, 501, 1001 and 1471
  bytes were answered 20 times of 20 each (101 bytes: about 1 in 10 before),
  and a 500 KB file came back identical after a trip each way.
- **The CD file system is now [romcdfs](https://github.com/lainejones/romcdfs) 1.0**,
  shared with fboldog's mtec-mastercard and based on its `cdfs.c`; it is a
  git submodule (`romcdfs/`, BSD-2-Clause) and replaces `dev/cdfs.h`. It
  cures three faults of 1.0, all with CDs read through the ROM's own file
  system:
  - a disc taken out while a file on it was open: reading that file looked
    like its end, so a copy could come out short without an error. It is
    an error now, and the file reads on when the disc is back.
  - after two disc changes with files or locks held on both discs, a volume
    could be taken off the list while still in use.
  - a refused write returned 0, not -1.

  Also new with it: names with accented letters are found without regard to
  case, "associated" files (Mac resource forks) are not listed, files show
  the `a` protection bit, and the drive is asked for a disc change every
  second (was two).
- Tested in WinUAE (68030): `romcdfs/test/cdfstest` with three test discs,
  30 of 30 checks, disc changes included (1.0's file system: 27 of 30);
  three files copied from a 280 MB CD compared with the image; boot from a
  CD; the disk tests as before.
- Tested on the A500 (A530, BlueSCSI): the same 30 checks with disc changes,
  and three files copied from a 280 MB CD compared, with the file system
  loaded by `Mount` (`test/exp/romcd`). The ROM starting it for a CD boot was
  not tried on the real board with this version: the BlueSCSI there puts its
  disc out at every restart.
- Burn image `gvpscsi-27C256.bin`: checksum 00388CC4. 713 bytes of the ROM
  are free.

## Documentation, after 1.0 (15.12.2026)

- **Credits added, and a wrong claim taken out.** The README said the CD file
  system was written from scratch. It was written after reading the one in
  fboldog's mtec-mastercard, which is based on ODFileSystem, and follows its
  design closely. The README and `dev/cdfs.h` now say so, and
  `LICENSE.ODFileSystem` is included. The ROM is unchanged.

## 1.0 (13.12.2026)

The driver is 1.0b13's; only the version string changed.

- Tested with a second make of device: a ZuluSCSI on the A530's external
  25-pin connector, with the BlueSCSI inside the A530 on the same bus. As a
  hard disk: the ROM mounts its partition from the RDB, files written and
  read back compare, 150,000 `gvhammer` commands without an error,
  synchronous transfers agreed at 208 ns, offset 12, and compared too. As a
  CD drive: a 20 MB file read through OS 3.2's CDFileSystem compares, and
  the machine boots from a CD image with no hard disk present.
- The stall fix of 1.0b13 is proven on the real board: stalls of a roaming
  BlueSCSI were waited out with no failed command.
- Known issue, new: one overnight run under constant roaming stopped after
  13 clean rounds, cause not found; see the README. Bind a Wi-Fi BlueSCSI
  to one access point.
- HDToolBox 47.17 (OS 3.2) checked on the A500: started with
  `gvpscsi.device` it lists the disks, reads their RDBs and shows the
  partitions. Nothing was saved from it.
- README reordered: features, how to use it, what it was tested with, then
  the details.
- Burned into the A530 and booted on the A500.
- Burn image `gvpscsi-27C256.bin`: checksum 00399448. 881 bytes of the ROM
  are free.

## 1.0b13 (12.12.2026)

- **The read errors with a network adapter on the bus are explained, and the
  driver now waits them out.** They were not the chip: a BlueSCSI whose Wi-Fi
  keeps changing access points stands still for a second or so each time,
  and the driver gave a target only one poll (about half a second) for the
  status byte it reads by hand after a short transfer. The chip was then
  still busy, the command could not go on and failed, and the next one
  often with it. Found by the clock: on the test A530 every failure of two
  days lay in the hours in which the router's log shows the BlueSCSI being
  thrown from one access point to the other every 20-30 seconds, and none
  outside them, with the same code and the same EPROM. The wait for that
  byte now lasts as long as any other wait for the target (10 s for a
  disk). `gvstat` 1.5 counts how often a target made the driver wait.
  Not yet proven on the real board: it takes a roaming BlueSCSI to test.
- Synchronous transfers tested on a real A530 with a BlueSCSI v2
  (`gvsync UNIT=n ON`): agreed at 208 ns, offset 12; reads and writes of
  512 KB files compared, 60,000 commands of the test patterns without an
  error. No faster than asynchronous at pace 4 (the board's DMA is the
  limit, about 2.1 MB/s), so it stays off unless asked for.
- `gvhammer` (new, tools/): sends a disk the transfers a network adapter
  produces, to reproduce such faults without a network.

## 1.0b12 (11.12.2026)

- The ROM no longer holds the driver as a hunk file. `tools/mkrom.py` lays
  its hunks out as one segment and turns the 515 relocations into a table
  of a byte each; `rom/diag.S` unpacks straight into that segment and has
  a loader of a few lines in place of the hunk loader. The driver itself is
  unchanged. 1,023 bytes of the ROM were free with that (1.0b11: 6).
  Tested in WinUAE (boots with the host disk, from the SCSI disk and from
  a CD with the built-in file system) and on an A500 with an A530: boots,
  gvbench as 1.0b5, no failed commands.
- `gvsync UNIT=<n> PERIOD=<2-8>` sets the pace of asynchronous transfers
  in the chip's clock cycles a byte, for measuring; disks still start at 4
  (FAST). 986 bytes of the ROM are free. On an A500 with an A530 and a
  BlueSCSI, 3 or 2 cycles read 256 KB requests 3 to 10% faster (2,075 /
  2,288 / 2,236 KB/s at 4 / 3 / 2) and smaller requests no faster; a file
  written and read back at 3 and at 2 compared the same, but one read at
  2 failed with the drive's medium error under network load. The default
  stays 4.
- Seen in this version's tests on the A500 and not explained yet: 7 failed
  commands in 278,626 with the network running, and one read that ended
  with error 25 after the BlueSCSI missed a selection (see the README's
  known issues).

## 1.0b11 (18.11.2026)

- A command that timed out was aborted and the chip reset with the DMA
  still running; the next command then found the chip busy, every register
  reading $FF, and failed too (seen on an A530 with a BlueSCSI DaynaPORT
  poll). The DMA is now stopped first, and a chip that does not answer its
  reset gets a second one after about a second.
- Targets without blocks (a network adapter) get 30 s per command instead
  of 10 s: a BlueSCSI's DaynaPORT has held a poll for over 10 s, which GVP's
  4.15 simply waits out. A disk set to SLOW with gvsync gets 30 s too.
- gvstat's "buffer" of the last failed command is no longer recorded
  (shows $00000000); the room went to the above.
- Known: the chip still stops answering now and then (3 times in 455,905
  commands on the A500, all recovered by the chip reset); see the README.

## 1.0b10 (18.11.2026)

- Reads of an odd length lost their last byte: the board's DMA moves whole
  words (seen on a real A530 with 1, 3, 5, 7 and 9 bytes). The BlueSCSI
  toolbox's 1-byte "count" answers came back empty, so CDChanger and
  SDTransfer listed nothing. Answers of up to 4096 bytes to anything but a
  block read are now read from the chip byte by byte (TRANSFER INFO without
  the DMA, as Linux's wd33c93 driver does). The same code drops data a
  target sends beyond the buffer; the DMA did that before.
- The driver is built with -msmall-code and -fno-tree-ch: about 200 bytes
  less in the packed ROM, which made room for the above.

## 1.0b9 (18.11.2026)

- The left mouse button skips the ROM's mount only when it is held alone.
  With both buttons (Kickstart's boot menu) the drives are mounted, so the
  menu has something to list. The left button stops only the hard disk
  boot: the board's processor and memory stay active, and the driver stays
  loaded.
- A bootable CD gets its `CD0` from the ROM only when no hard disk partition
  was found, or for the boot menu. Before, a bootable disc left in the drive
  made OS 3.2's Mount report "Device 'CD0:' is already mounted" on every
  boot from the hard disk.
- The first boot from a CD on a real A530 (1.0b8, BlueSCSI v2, built-in CD
  file system).

## 1.0b8 (18.11.2026)

- A unit the driver knows that does not answer its selection is asked again
  for about 5 s before the error is reported. A BlueSCSI missed a selection
  now and then, and PFS3 put up "Read Error 172" for it.

## 1.0b7 (18.11.2026)

- After a short transfer's status byte is read by hand, the driver waits the
  7 us the WD33C93A asks for before the next command. Without it, once in
  about 100,000 short transfers the chip did not take the target's final
  message: 10 s of nothing, then a chip reset (seen on a real A530 with a
  BlueSCSI's DaynaPORT).

## 1.0b6 (18.11.2026)

- The counters that recorded the boot node for gvstat (debugging from the
  first ROM boots) are gone: about 170 bytes of the ROM are free again.
  The layout of the counters is unchanged; gvstat 1.4 no longer prints them.
- HD_SCSICMD without a command pointer is refused (IOERR_BADLENGTH).
- `gvsync UNIT=n SLOW` / `FAST`: the pace of asynchronous transfers for one
  target, until the next reboot. Disks start fast, as in 1.0b5.

## 1.0b5 (18.11.2026)

The first version that ran from an EPROM in a real A530 (A500, BlueSCSI v2
with disks, a CD drive and a DaynaPORT network adapter on one bus).
Everything below came out of those runs; none of it showed in WinUAE.

- Data in needs the chip's data-direction bit. Without it a real WD33C93A
  stops before a byte has moved; no read worked.
- A device that is not a disk (a DaynaPORT, a tape, a scanner) is no longer
  asked for its capacity or an RDB. The DaynaPORT answered those so slowly
  that the boot took 30-40 s longer.
- Short transfers (the target sends less than was asked for, as a DaynaPORT
  does for every packet): the status byte is read by hand and the command
  finished from there. Before, the chip was reset, the target was left on
  the bus and every disk command after it failed until the target gave up:
  PFS3's "Read 2 Error 170" as soon as the network started.
- A parity error in is recognised, and a target left waiting in MESSAGE OUT
  gets an ABORT instead of sitting there until its own watchdog resets the
  bus.
- Disks are read and written at the chip's 4-cycle transfer period instead
  of its slowest: 64 KB reads went from 905 to 1563 KB/s (4.15: 1407).
- gvstat shows the last failed command (CDB, chip status, phase).
- New tools: gvscan, gvds, gvdiag, romdump, shortxfer.

## 1.0b4 (3.11.2026)

- The fast path: plain reads and writes are started in the caller's context
  and finished in the interrupt server, also for direct SCSI (HD_SCSICMD
  with READ(10) / WRITE(10)).
- The ROM: the driver is stored packed; a drive not ready is started and
  waited for; "last disk" ends the scan; the left mouse button skips the
  mount; boots from a CD, with a small ISO 9660 file system of its own.
- Synchronous transfers per target (gvsync), off by default, with parity
  checking and a fallback to asynchronous.

## 1.0b3 (3.11.2026)

- The board ROM: DiagArea, hunk loader, boot-time mount from the RDB, file
  systems loaded from the RDB (PFS3).

## 1.0b1, 1.0b2 (2.11.2026)

- The driver: select-and-transfer with DMA, bounce buffer, TD64 and NSD,
  HD_SCSICMD, change interrupts, watchdog.
