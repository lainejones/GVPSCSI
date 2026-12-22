# How GVPSCSI works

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
and smaller requests no faster, and one read at 2 failed (see the
[known issues](tested.md#known-issues)), so disks stay at 4.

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
