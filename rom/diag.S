| GVPSCSI - the board ROM: a DiagArea for expansion.library (byte-wide, run
| at config time), the driver, a loader that puts it in RAM and the
| boot-time mount. GPL-3.0-only, see LICENSE.
|
| The Series II board shows its 16 KB EPROM at BoardBase+$8000, one ROM byte
| in the high byte of each word (the low byte is the board's version code):
| expansion's DAC_BYTEWIDE layout. Expansion copies da_Size bytes into RAM
| and calls DiagPoint there, so this code is position independent.
|
| The driver is not part of the DiagArea: it follows it in the ROM (put
| there by tools/mkrom.py, which has the format): three longs - the size of
| its segment, the length of its image, the length of image and relocation
| table - and then image and table, packed (tools/pack.py). The image is
| the driver's hunks laid out as one segment. DiagPoint unpacks it straight
| from the board into that segment, adds the segment's address at every
| place the table names and starts it like a loaded device (its ROMTag's
| rt_Init). The table lands where the BSS is and is cleared as it is read.
| Only this code stays in RAM as expansion's copy.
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
        .set    cd_BoardAddr, 32
        .set    er_InitDiagVec, 26  | ConfigDev: cd_Rom (16) + 10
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
        bne     HaveDev             | made by an earlier board: this one's drives all the same
        move.l  cd_BoardAddr(a3),a4 | the packed driver: behind this DiagArea in the
        moveq   #0,d0               | ROM, one ROM byte in every board word
        move.w  er_InitDiagVec(a3),d0
        add.l   d0,a4
        moveq   #0,d0
        move.w  DiagStart+2(pc),d0  | da_Size
        add.l   d0,d0
        add.l   d0,a4
        movep.l 0(a4),d5            | the segment's size, without its head
        movep.l 8(a4),d6            | the image's length
        movep.l 16(a4),d2           | image and relocation table
        lea     24(a4),a4
        move.l  d5,d0
        addq.l  #8,d0
        move.l  d0,d4
        move.l  #0x10001,d1         | MEMF_PUBLIC | MEMF_CLEAR
        jsr     _LVOAllocMem(a6)
        tst.l   d0
        beq     DiagFail
        move.l  d0,a5
        move.l  d4,(a5)+            | the segment: its length (for UnLoadSeg),
        move.l  a5,d4               | the next one (none), then the image
        addq.l  #4,a5
        move.l  a5,a1
        bsr     Unpack
        sub.l   a5,a1
        cmp.l   d2,a1               | as long as the ROM says?
        bne     DiagFail
        lea     0(a5,d6.l),a0       | the table, where the BSS will be
        lea     -4(a5),a2           | the place of the last relocation
        move.l  a5,d1
RelNext:
        moveq   #0,d0
        move.b  (a0),d0
        clr.b   (a0)+               | read and cleared
        subq.w  #1,d0
        beq.s   RelDone             | 1: the end
        bcs.s   RelFar              | 0: 508 bytes on
        addq.w  #1,d0
        add.w   d0,d0
        add.w   d0,a2
        add.l   d1,(a2)
        bra.s   RelNext
RelFar:
        lea     508(a2),a2
        bra.s   RelNext
RelDone:
        move.l  d4,d2
        lsr.l   #2,d2               | the seglist (BPTR)
        move.l  d2,cd_Unused+4(a3)
        jsr     _LVOCacheClearU(a6) | code written through the data cache
        moveq   #2,d0
        move.l  d0,cd_Unused(a3)    | 2: loaded
        move.l  d6,d3               | the ROMTag is looked for in the image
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

| Unpack - a4 = the packed data on the board (a byte every two), a1 = where
| to. Returns a1 behind the last byte written. The format and a model of
| this code are in tools/pack.py, which checks every ROM against the model.
| d7 = the bit queue (a sentinel bit below the bits left), d3 = minus the
| last offset. Trashes d0/d3/d7/a0/a4.
Unpack:
        moveq   #-128,d7            | no bits yet
        moveq   #-1,d3              | the last offset: 1
UnLits:
        bsr.s   UnGamma             | so many literal bytes
1:      move.b  (a4),(a1)+
        addq.l  #2,a4
        subq.l  #1,d0
        bne.s   1b
        bsr.s   UnBit               | then the last offset again (0) or a new one
        bcs.s   UnNew
        bsr.s   UnGamma
        bra.s   UnCopy
UnNew:
        bsr.s   UnGamma             | the offset's high part, 256 = the end
        cmp.w   #256,d0
        beq.s   UnDone
        subq.l  #1,d0
        lsl.l   #8,d0
        move.b  (a4),d0             | its low byte
        addq.l  #2,a4
        not.l   d0                  | -(offset): the offset is this + 1
        move.l  d0,d3
        bsr.s   UnGamma
        addq.l  #1,d0
UnCopy:
        lea     0(a1,d3.l),a0
1:      move.b  (a0)+,(a1)+
        subq.l  #1,d0
        bne.s   1b
        bsr.s   UnBit               | then literals (0) or a new offset
        bcc.s   UnLits
        bra.s   UnNew
UnDone:
        rts

| the next bit, in the carry and in X
UnBit:
        add.b   d7,d7
        bne.s   1f
        move.b  (a4),d7             | only the sentinel went out: 8 new bits,
        addq.l  #2,a4               | the sentinel (X) in below them
        addx.b  d7,d7
1:      rts

| d0 = 1, then a bit pair at a time: 0 and the next bit of the number, or 1 to stop
UnGamma:
        moveq   #1,d0
1:      bsr.s   UnBit
        bcs.s   2f
        bsr.s   UnBit
        addx.l  d0,d0
        bra.s   1b
2:      rts

        .balign 4
RomEnd:
