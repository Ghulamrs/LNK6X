/* m3: several memory ranges, with attributes, and sections loaded in one and run in another. */
--stack_size=0x2000
--heap_size=0x800
MEMORY
{
    VECS  (RX)   : origin = 0x11800000, length = 0x00000200
    L2RAM (RWIX) : origin = 0x11800200, length = 0x0003FE00
    SHRAM (RW)   : origin = 0x80000000, length = 0x00020000
    FLASH (RX)   : origin = 0x60000000, length = 0x00400000
    DDR          : origin = 0xC0000000, length = 0x08000000
}
SECTIONS
{
    .fast         : load = FLASH, run = L2RAM
    .fastdata     : load = FLASH, run = SHRAM
    .lut          > FLASH
    .text         > DDR
    .const        > DDR
    .data         > DDR
    .bss          > SHRAM
    .far          > DDR
    .fardata      > DDR
    .neardata     > SHRAM
    .rodata       > DDR
    .cinit        > FLASH
    .init_array   > DDR
    .switch       > DDR
    .cio          > SHRAM
    .stack        > L2RAM
    .sysmem       > DDR
    .c6xabi.exidx > DDR
    .c6xabi.extab > DDR
}
