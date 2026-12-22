# Tested with, and known issues

Tested in WinUAE (A500 + A530, Kickstart/OS 3.2.3, FFS and
PFS3) and from an EPROM in a real A530 on an A500, with two SCSI devices:

- **BlueSCSI v2** inside the A530: boots OS 3.2 from PFS3 partitions with its
  DaynaPORT network adapter on the same bus (daynaport-amiga and
  PrismNet), reads 64 KB requests at about 1.9 MB/s and 256 KB ones at
  about 2.2 with PrismNet stopped
  (about as fast as GVP's 4.15, see [benchmarks.md](benchmarks.md)), has booted from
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
