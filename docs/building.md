# Building GVPSCSI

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
