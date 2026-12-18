# GVPSCSI - replacement firmware (boot ROM and driver) for GVP's Series II SCSI (A530, A2000 HC+8, G-Force/Combo).
# Build under WSL with amiga-gcc:  PATH=/opt/amiga/bin:$PATH make
CC      = m68k-amigaos-gcc
CFLAGS  = -m68000 -Os -noixemul -Wall -Wno-pointer-sign -fomit-frame-pointer $(if $(DEBUG),-DGVDEBUG)
OUT     = out

all: $(OUT)/gvpscsi.device $(OUT)/gvbench $(OUT)/gvstat $(OUT)/resmods $(OUT)/segtest $(OUT)/gvpscsi.rom $(OUT)/rdbseg $(OUT)/gvsync $(OUT)/gvdiag $(OUT)/gvscan $(OUT)/gvds $(OUT)/romdump $(OUT)/shortxfer $(OUT)/gvhammer

# 68000: the A530 is an A500 board, the HC+8 sits in 68000 A2000s too
$(OUT)/gvpscsi.device: dev/start.S dev/gvp.c dev/rdbmountcore.h dev/cdfs_host.h romcdfs/cdfs.c
	@mkdir -p $(OUT)
# -msmall-code (16-bit PC-relative calls) and -fno-tree-ch: about 200 bytes less in the packed ROM
	$(CC) $(CFLAGS) -msmall-code -fno-tree-ch -ffreestanding -fno-builtin -nostartfiles -nostdlib -Idev -s -o $@ dev/start.S dev/gvp.c -L/opt/amiga/m68k-amigaos/libnix/lib -lnix13 -lgcc
	@ls -l $@

clean:
	rm -rf $(OUT)

# benchmark: speed by request size, and the CPU left to other tasks
$(OUT)/gvbench: tools/gvbench.c
	@mkdir -p $(OUT)
	$(CC) -m68000 -Os -noixemul -Wall -Wno-pointer-sign -s -o $@ $< -lamiga

# synchronous transfers for one target (GV_SYNC)
$(OUT)/gvhammer: tools/gvhammer.c
	@mkdir -p $(OUT)
	$(CC) -m68000 -Os -noixemul -Wall -Wno-pointer-sign -s -o $@ $<

$(OUT)/gvsync: tools/gvsync.c
	@mkdir -p $(OUT)
	$(CC) -m68000 -Os -noixemul -Wall -Wno-pointer-sign -s -o $@ $<

# does the board's DMA work? INQUIRY by PIO and by DMA in several set-ups
$(OUT)/gvdiag: tools/gvdiag.c
	@mkdir -p $(OUT)
	$(CC) -m68000 -Os -noixemul -Wall -Wno-pointer-sign -s -o $@ $<

$(OUT)/gvscan: tools/gvscan.c
	@mkdir -p $(OUT)
	$(CC) -m68000 -Os -noixemul -Wall -Wno-pointer-sign -s -o $@ $<

# the driver's counters (GV_STATS)
$(OUT)/gvstat: tools/gvstat.c
	@mkdir -p $(OUT)
	$(CC) -m68000 -Os -noixemul -Wall -Wno-pointer-sign -s -o $@ $<

# the board ROM: the DiagArea + loader (PC-relative), the packed driver behind it
$(OUT)/gvpscsi.rom: rom/diag.S $(OUT)/gvpscsi.device tools/mkrom.py tools/pack.py
	$(CC) -m68000 -nostartfiles -nostdlib -s -o $(OUT)/rom.hunk rom/diag.S
	python3 tools/mkrom.py $(OUT)/rom.hunk $(OUT)/gvpscsi.device $@

# test aid: the Kickstart's resident modules in init order
$(OUT)/resmods: tools/resmods.c
	@mkdir -p $(OUT)
	$(CC) -m68000 -Os -noixemul -Wall -Wno-pointer-sign -s -o $@ $<

# test aid: the ROM's hunk loader against dos's LoadSeg
$(OUT)/segtest: tools/segtest.c dev/rdbmountcore.h
	@mkdir -p $(OUT)
	$(CC) -m68000 -Os -noixemul -Wall -Wno-pointer-sign -s -o $@ $<

# test aid: a drive's RDB as the ROM would read it, its file systems loaded both ways
$(OUT)/rdbseg: tools/rdbseg.c dev/rdbmountcore.h
	@mkdir -p $(OUT)
	$(CC) -m68000 -Os -noixemul -Wall -Wno-pointer-sign -s -o $@ $<

$(OUT)/gvds: tools/gvds.c
	@mkdir -p $(OUT)
	$(CC) -m68000 -Os -noixemul -Wall -Wno-pointer-sign -s -o $@ $<

# the board's ROM as the Amiga reads it, and how far its boot code got
$(OUT)/romdump: tools/romdump.c
	@mkdir -p $(OUT)
	$(CC) -m68000 -Os -noixemul -Wall -Wno-pointer-sign -s -o $@ $<

# test aid: short transfers (more asked for than the target sends)
$(OUT)/shortxfer: tools/shortxfer.c
	@mkdir -p $(OUT)
	$(CC) -m68000 -Os -noixemul -Wall -Wno-pointer-sign -s -o $@ $<

