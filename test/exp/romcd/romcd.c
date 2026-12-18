/* romcd.c - romcdfs as a file system that Mount can load, to test it on a
 * real board without the ROM's CD boot (a BlueSCSI ejects its disc at a
 * reset, so the ROM seldom sees one). Part of GVPSCSI's tests.
 *
 * m68k-amigaos-gcc -m68000 -Os -noixemul -nostartfiles -fno-toplevel-reorder -fno-builtin
 *   -Wall -Wno-pointer-sign -I. -s -o romcd romcd.c -lnix13 -lgcc
 * Mount it with romcd.mount (GlobVec -1, so DOS jumps to the first byte). */
#include <exec/types.h>
struct ExecBase *SysBase;
static void cdfs_main(void);
void romcd_start(void)
{
    SysBase = *(struct ExecBase **)4;
    cdfs_main();
}
#include "../../../romcdfs/cdfs.c"
