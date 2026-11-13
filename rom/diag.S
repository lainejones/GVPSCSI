| GVPSCSI - the board ROM: a DiagArea for expansion.library (byte-wide, run
| at config time), the driver as a hunk file, a loader that puts it in RAM
| and the boot-time mount. GPL-3.0-only, see LICENSE.
|
| The Series II board shows its 16 KB EPROM at BoardBase+$8000, one ROM byte
| in the high byte of each word (the low byte is the board's version code):
| expansion's DAC_BYTEWIDE layout. Expansion copies da_Size bytes into RAM
| and calls DiagPoint there, so this code is position independent; the
| driver is an ordinary hunk file, relocated by LoadHunk into memory of its
| own, and started like a loaded device (its ROMTag's rt_Init).

        .text
DiagStart:
        .byte   0x50                | da_Config: DAC_BYTEWIDE | DAC_CONFIGTIME
        .byte   0                   | da_Flags
        .word   RomEnd-DiagStart    | da_Size
        .word   DiagPoint-DiagStart
        .word   BootPoint-DiagStart
        .word   DevName-DiagStart   | da_Name
        .word   0, 0
DevName:
        .asciz  "gvpscsi.device"
DosName:
        .asciz  "dos.library"
        .even

        .set    DeviceList, 350     | ExecBase
        .set    RT_INIT, 22
        .set    GVD_ROMMOUNT, 34    | struct GVDevice: after struct Device
        .set    cd_Unused, 52       | ConfigDev: four longs for the driver - our progress marks
        .set    _LVOFindResident, -96
        .set    _LVOAllocMem, -198
        .set    _LVOFindName, -276
        .set    _LVOCacheClearU, -636

| DiagPoint - a0 = board, a2 = this copy in RAM, a3 = ConfigDev, a6 = ExecBase.
| d0 = 1 when the device is there. An emulated A530 shows two Series II
| boards with the same ROM: the device is made once; the second call finds
| it and offers its own board to the mount, which takes the first board whose
| chip answers and ignores the rest (a memory-only first board used to leave
| the real one unmounted).
DiagPoint:
        movem.l d2-d7/a2-a5,-(sp)
        moveq   #1,d0
        move.l  d0,cd_Unused(a3)    | 1: here
        lea     DevName(pc),a1
        lea     DeviceList(a6),a0
        jsr     _LVOFindName(a6)
        tst.l   d0
        bne.s   HaveDev             | made by an earlier board: this one's drives all the same
        lea     Hunk(pc),a0
        move.l  a3,a5               | the ConfigDev for LoadHunk's marks
        move.l  (a0),cd_Unused+4(a3)
        bsr     LoadHunk
        tst.l   d0
        beq.s   DiagFail
        move.l  d0,d2               | the seglist (BPTR)
        move.l  d0,cd_Unused+4(a3)
        jsr     _LVOCacheClearU(a6) | code written through the data cache
        moveq   #2,d0
        move.l  d0,cd_Unused(a3)    | 2: loaded
        move.l  d2,d0
        lsl.l   #2,d0
        move.l  d0,a4               | the first segment: length before it, next, code
        move.l  -4(a4),d3
        subq.l  #8,d3               | the code's length
        addq.l  #4,a4
        move.l  a4,a5
FindTag:                            | the ROMTag: $4AFC with its own address after it
        cmp.w   #0x4AFC,(a5)
        bne.s   NextTag
        cmpa.l  2(a5),a5
        beq.s   GotTag
NextTag:
        addq.l  #2,a5
        subq.l  #2,d3
        bhi.s   FindTag
        bra.s   DiagFail
GotTag:
        moveq   #3,d0
        move.l  d0,cd_Unused(a3)    | 3: the ROMTag found
        move.l  RT_INIT(a5),a1
        move.l  d2,d0               | Init: the seglist in d0 and a0, a6 = ExecBase
        move.l  d2,a0
        jsr     (a1)
        tst.l   d0
        beq.s   DiagFail
HaveDev:
        move.l  d0,a0
        move.l  d0,cd_Unused+8(a3)
        moveq   #4,d0
        move.l  d0,cd_Unused(a3)    | 4: the device made
        move.l  GVD_ROMMOUNT(a0),a1
        move.l  a3,-(sp)            | gv_rommount(ConfigDev): the drives' partitions on the boot list
        jsr     (a1)
        addq.l  #4,sp
        moveq   #5,d0
        move.l  d0,cd_Unused(a3)    | 5: mounted
DiagOk:
        moveq   #1,d0
        bra.s   DiagDone
DiagFail:
        moveq   #0,d0
DiagDone:
        movem.l (sp)+,d2-d7/a2-a5
        rts

| BootPoint - a2 = DiagArea copy, a3 = ConfigDev, a6 = ExecBase. Kickstart
| 1.3 calls it to boot from our node: dos's init does that from the boot
| list. Kickstart 2.0 and up boot the list themselves.
BootPoint:
        lea     DosName(pc),a1
        jsr     _LVOFindResident(a6)
        tst.l   d0
        beq.s   BootFail
        move.l  d0,a0
        move.l  RT_INIT(a0),a0
        jmp     (a0)
BootFail:
        rts

| LoadHunk - a0 = a hunk file (longword aligned), a6 = ExecBase. d0 = the
| seglist (BPTR), or 0 when the file is not plain CODE/DATA/BSS/RELOC32 (up
| to 8 hunks) or memory ran out (what was allocated stays: a boot failure).
| Each segment: length (for UnLoadSeg), next (BPTR), the hunk's data.
LoadHunk:
        movem.l d2-d7/a2-a5,-(sp)
        lea     -32(sp),sp
        move.l  sp,a2               | the segments (APTR), by hunk number
        move.l  a0,a4               | the file (a0 is AllocMem's to trash)
        cmp.l   #0x3F3,(a4)+        | HUNK_HEADER
        bne     LoadFail
        tst.l   (a4)+               | no resident library names
        bne     LoadFail
        move.l  (a4)+,d2            | hunks
        beq     LoadFail
        cmp.l   #8,d2
        bhi     LoadFail
        move.l  d2,d6
        moveq   #0x10,d0
        move.l  d0,cd_Unused+12(a5) | header read
        addq.l  #8,a4               | first, last
        moveq   #0,d3               | hunk number * 4
        sub.l   a3,a3               | the segment before this one
AllocLoop:
        move.l  (a4)+,d1            | size in longs, memory flags on top
        move.l  d1,d0
        and.l   #0x3FFFFFFF,d0
        lsl.l   #2,d0
        addq.l  #8,d0
        move.l  d0,d4
        move.l  #0x10001,d5         | MEMF_PUBLIC | MEMF_CLEAR
        btst    #30,d1
        beq.s   1f
        addq.l  #2,d5               | MEMF_CHIP
1:      move.l  d5,d1
        jsr     _LVOAllocMem(a6)
        tst.l   d0
        beq     LoadFail
        move.l  d0,a1
        move.l  d4,(a1)
        clr.l   4(a1)
        move.l  d0,0(a2,d3.w)
        move.l  a3,d0
        beq.s   2f
        move.l  a1,d0               | the one before points here
        addq.l  #4,d0
        lsr.l   #2,d0
        move.l  d0,4(a3)
2:      move.l  a1,a3
        addq.w  #4,d3
        subq.l  #1,d2
        bne.s   AllocLoop
        moveq   #0x11,d0
        move.l  d0,cd_Unused+12(a5) | segments allocated
        moveq   #0,d3               | the hunk being filled
BlockLoop:
        move.l  (a4)+,d0
        and.l   #0x3FFFFFFF,d0
        move.l  d0,cd_Unused+8(a5)  | the block in hand
        move.l  0(a2,d3.w),a3
        addq.l  #8,a3               | its data
        cmp.l   #0x3E9,d0           | HUNK_CODE
        beq.s   CopyBlock
        cmp.l   #0x3EA,d0           | HUNK_DATA
        beq.s   CopyBlock
        cmp.l   #0x3EB,d0           | HUNK_BSS: cleared already
        beq.s   SkipLong
        cmp.l   #0x3EC,d0           | HUNK_RELOC32
        beq.s   Reloc
        cmp.l   #0x3F2,d0           | HUNK_END
        beq.s   HunkEnd
        cmp.l   #0x3F1,d0           | HUNK_DEBUG
        beq.s   SkipBlock
        cmp.l   #0x3F0,d0           | HUNK_SYMBOL
        beq.s   SkipSymbols
        bra     LoadFail
SkipLong:
        addq.l  #4,a4
        bra.s   BlockLoop
CopyBlock:
        move.l  (a4)+,d1
        beq.s   BlockLoop
1:      move.l  (a4)+,(a3)+
        subq.l  #1,d1
        bne.s   1b
        bra.s   BlockLoop
SkipBlock:
        move.l  (a4)+,d1
        lsl.l   #2,d1
        add.l   d1,a4
        bra.s   BlockLoop
SkipSymbols:
        move.l  (a4)+,d1            | name length in longs, 0 = the end
        beq.s   BlockLoop
        addq.l  #1,d1               | + the value
        lsl.l   #2,d1
        add.l   d1,a4
        bra.s   SkipSymbols
Reloc:
        move.l  (a4)+,d1            | offsets to come, 0 = the end
        beq.s   BlockLoop
        move.l  (a4)+,d4            | the hunk they point into
        cmp.l   d6,d4
        bhs     LoadFail
        lsl.l   #2,d4
        move.l  0(a2,d4.w),d4
        addq.l  #8,d4
1:      move.l  (a4)+,d5
        add.l   d4,0(a3,d5.l)
        subq.l  #1,d1
        bne.s   1b
        bra.s   Reloc
HunkEnd:
        addq.w  #4,d3
        move.l  d3,d0
        lsr.l   #2,d0
        cmp.l   d6,d0
        blo     BlockLoop
        move.l  (a2),d0             | the first segment, as a BPTR
        addq.l  #4,d0
        lsr.l   #2,d0
        bra.s   LoadDone
LoadFail:
        moveq   #0x1f,d0
        move.l  d0,cd_Unused+12(a5)
        moveq   #0,d0
LoadDone:
        lea     32(sp),sp
        movem.l (sp)+,d2-d7/a2-a5
        rts

        .balign 4
Hunk:
        .incbin "out/gvpscsi.device"
RomEnd:
