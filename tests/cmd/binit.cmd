/* binit: .fast and .fast2 are loaded into flash and run from L2 RAM, each with table(BINIT), so
   lnk6x writes them a boot copy table in .binit, which the command file puts in flash. */
--stack_size=0x4000
--heap_size=0x1000
MEMORY
{
    FLASH : origin = 0x60000000, length = 0x00200000
    L2RAM : origin = 0x11800000, length = 0x00040000
    DDR   : origin = 0xC0000000, length = 0x04000000
}
SECTIONS
{
    .fast2        : load = FLASH, run = L2RAM, table(BINIT)
    .fast         : load = FLASH, run = L2RAM, table(BINIT)
    .binit        > FLASH
    .text         > L2RAM
    .const        > L2RAM
    .neardata     > L2RAM
    .bss          > L2RAM
    .stack        > L2RAM
    .data         > DDR
    .far          > DDR
    .cinit        > FLASH
    .init_array   > DDR
    .switch       > DDR
    .sysmem       > DDR
    .cio          > DDR
    .c6xabi.exidx > DDR
    .c6xabi.extab > DDR
}
