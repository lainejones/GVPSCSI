/* cdfs_host.h for the stand-alone test handler (romcd.c) */
#include <proto/exec.h>
#include <proto/dos.h>
#include <string.h>
#define CDFS_DEVICE "gvpscsi.device"
#define CDFS_BUFMEM (MEMF_24BITDMA | MEMF_PUBLIC)
