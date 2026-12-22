# CD boot in detail

The ROM puts a CD-ROM drive on the boot list as `CD0` (`CD1`, ...) when the
disc in it is a bootable Amiga CD: the System ID of its ISO 9660 volume
descriptor is `CDTV` or `AMIGA BOOT`, as on CDTV, CD32 and AmigaOS 3.2
discs.

Nothing else is needed: the ROM has a small CD file system of its own
(`romcdfs/cdfs.c`). It reads plain ISO 9660 - names as they are on the disc,
without case, directories, files, dates - which is enough to boot a CD
and copy from it. It has no Rock Ridge, no Joliet and no audio. It is
[romcdfs](https://github.com/lainejones/romcdfs), shared with fboldog's
mtec-mastercard; see [Credits](../README.md#credits).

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
