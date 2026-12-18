/* cdfs_host.h - what romcdfs/cdfs.c (the CD file system) takes from this driver.
 * Part of GVPSCSI. GPL-3.0-only, see LICENSE. */
#define CDFS_DEVICE gv_devname
/* the board's DMA reaches 16 MB: a buffer there is not copied by the driver */
#define CDFS_BUFMEM (MEMF_24BITDMA | MEMF_PUBLIC)
