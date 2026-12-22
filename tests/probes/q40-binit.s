; q40: table(BINIT) - two sections loaded in FLASH and run from L2 RAM, and the boot copy table
; lnk6x builds for them in .binit: a 16-bit record size and record count, then load address,
; run address and size per section, in load-address order. binit and __binit__ name the table.
	.global _c_int00
	.global binit
	.text
_c_int00:
	MVKL binit, A4
	MVKH binit, A4
	MVKL fast1, A5
	MVKH fast1, A5
	MVKL fast2, A6
	MVKH fast2, A6
	B B3
	NOP 5
	.sect ".fast"
fast1:
	.word 0xF0F0F0F0
	.word 0x0F0F0F0F
	.sect ".fast2"
fast2:
	.word 0x11111111
	.word 0x22222222
	.word 0x33333333
