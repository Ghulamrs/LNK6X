; align.asm - code as TI's cl6x assembles it, with the three markers of the C6000 ABI in it: R_C6000_ALIGN (253)
; at each .align of 8 or more in a code section, R_C6000_NOCMP (255) in a section under .nocmp, R_C6000_FPHEAD
; (254) at a fetch packet the source gave an explicit .fphead. lnk6x 1.10 refused the object ("relocation type
; 253 is not handled"); 1.11 passes the markers over and leaves the code as the assembler laid it out. The
; three align-<version>.obj are this file through each cl6x (build.cmd); align-main.c calls every function
; and reads tbl; align.ps1 checks every code section's place and bytes.
        .sect ".text"
        .global add3                    ; two .align 32 round a compact fetch packet the assembler made
        .align 32
add3:   ADD     .L1     A4,3,A4
        NOP
        .align 32
        BNOP    .S2     B3,5

        .sect ".text:tail"              ; closed by .align on a boundary: the ALIGN's offset is the section's size
        .global tail0
tail0:  BNOP    .S2     B3,5
        NOP
        NOP
        NOP
        NOP
        NOP
        NOP
        NOP
        .align 32

        .sect ".text:big7"              ; two sections aligned 128: a linker that packs its pieces 32 by 32
        .global big7                    ; cannot have both on their boundaries
        .align 128
big7:   ADD     .L1x    A4,B4,A4
        BNOP    .S2     B3,5

        .sect ".text:big9"
        .global big9
        .align 128
big9:   SUB     .L1x    A4,B4,A4
        BNOP    .S2     B3,5

        .sect ".text:nc"                ; not to be compressed: one R_C6000_NOCMP, the ADD stays 32 bits wide
        .nocmp
        .global nc5
nc5:    ADD     .L1     A4,5,A4
        BNOP    .S2     B3,5

        .sect ".text:fp"                ; a fetch packet with the header the source wrote: one R_C6000_FPHEAD
        .global fp3
        .fphead n, l, W, BU, nobr, nosat, 0000001b
fp3:    ADD     .L1     A4,3,A4
        NOP
        NOP
        NOP
        NOP
        NOP
        NOP
        NOP
        BNOP    .S2     B3,5

        .global tbl
        .sect ".const"
        .align 8
tbl:    .word 11, 22, 33
