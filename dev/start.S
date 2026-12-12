| GVPSCSI - ROMTag, strings and the interrupt entry for gvpscsi.device.
| GPL-3.0-only, see LICENSE.
|
| No RTF_AUTOINIT: rt_Init points at Init, which calls the C initialiser
| (gv_init: MakeLibrary + AddDevice). Exec passes the segment list in a0 for a
| non-autoinit resident (some loaders also in d0).

    .text

| Executing the device as a program just returns -1.
Start:
    moveq   #-1,d0
    rts
    .even

RomTag:
    .word   0x4AFC              | RTC_MATCHWORD
    .long   RomTag              | rt_MatchTag
    .long   EndSkip             | rt_EndSkip
    .byte   0                   | rt_Flags (no RTF_AUTOINIT)
    .byte   1                   | rt_Version
    .byte   3                   | rt_Type = NT_DEVICE
    .byte   0                   | rt_Pri
    .long   _gv_devname         | rt_Name
    .long   _gv_idstring        | rt_IdString
    .long   Init                | rt_Init
EndSkip:
    .even

    .globl  _gv_devname
_gv_devname:
    .ascii  "gvpscsi.device"
    .byte   0
    .even

| one string for both: "$VER: " in front of the id string (version finds
| it; the ROM has no room for a second copy and a comment)
    .ascii  "$VER: "
    .globl  _gv_idstring
_gv_idstring:
    .ascii  "gvpscsi.device 1.0b13 (12.12.2026)"
    .byte   13,10,0
    .even

| d0/a0 = segment list, a6 = ExecBase
Init:
    tst.l   d0
    bne.s   1f
    move.l  a0,d0
1:
    jmp     _gv_init

| ---- the board's interrupt (INT2, PORTS) ---------------------------------
| The C side answers 1 when the interrupt was the board's; exec goes by the
| Z flag (clear = handled, the chain stops).
    .globl  _gv_isr
_gv_isr:
    movem.l d2-d7/a2-a6,-(sp)
    jsr     _gv_isr_c
    movem.l (sp)+,d2-d7/a2-a6
    tst.l   d0
    rts
