// m5: `//` comments everywhere TI's linker takes them, and `sym = expr;` assignments.
//
--stack_size=0x4000 // after an option
--heap_size=0x1000//glued to an option
value_hello = 0x34A34F12;//Hello
value_sum = value_hello + 0x10 * 2 - (8 >> 1); // C's precedence, an earlier name
value_mask = ~0 & 0xFF | 0x100;
MEMORY // after a directive name
{   // after a brace
    RAM : origin = 0xC0000000, length = 0x04000000//glued to a number
}
SECTIONS//glued to a directive name
{
    .text         > RAM { text_start = .; *(.text) text_end = .; }   // start and end of .text
    .const        > RAM /* a block comment // with a slash pair in it */
    .data         > RAM
    .bss          > RAM
    .far          > RAM
    .fardata      > RAM
    .neardata     > RAM
    .rodata       > RAM
    .cinit        > RAM
    .init_array   > RAM
    .switch       > RAM
    .cio          > RAM
    .stack        > RAM
    .sysmem       > RAM
    .c6xabi.exidx > RAM
    .c6xabi.extab > RAM
}
