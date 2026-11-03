# GVPSCSI - a driver for GVP's Series II SCSI (A530, A2000 HC+8, G-Force/Combo).
# Build under WSL with amiga-gcc:  PATH=/opt/amiga/bin:$PATH make
CC      = m68k-amigaos-gcc
CFLAGS  = -m68000 -Os -noixemul -Wall -Wno-pointer-sign -fomit-frame-pointer $(if $(DEBUG),-DGVDEBUG)
OUT     = out

all: $(OUT)/gvpscsi.device $(OUT)/gvbench $(OUT)/gvstat

# 68000: the A530 is an A500 board, the HC+8 sits in 68000 A2000s too
$(OUT)/gvpscsi.device: dev/start.S dev/gvp.c
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -ffreestanding -fno-builtin -nostartfiles -nostdlib -s -o $@ dev/start.S dev/gvp.c -L/opt/amiga/m68k-amigaos/libnix/lib -lnix13 -lgcc
	@ls -l $@

clean:
	rm -rf $(OUT)

# benchmark: speed by request size, and the CPU left to other tasks
$(OUT)/gvbench: tools/gvbench.c
	@mkdir -p $(OUT)
	$(CC) -m68000 -Os -noixemul -Wall -Wno-pointer-sign -s -o $@ $< -lamiga

# the driver's counters (GV_STATS)
$(OUT)/gvstat: tools/gvstat.c
	@mkdir -p $(OUT)
	$(CC) -m68000 -Os -noixemul -Wall -Wno-pointer-sign -s -o $@ $<
