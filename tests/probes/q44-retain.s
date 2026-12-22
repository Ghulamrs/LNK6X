; q44: sections nothing refers to. lnk6x keeps the ones the object marks TI_SHF_RETAIN - set by `.retain`
; here, and by #pragma RETAIN in C - and drops the rest, whatever their names: .text:keep1:retain and
; .mydata:retain carry the word and not the flag, and go with .text:gone.
	.global _c_int00
	.text
_c_int00:
	B B3
	NOP 5
	.sect ".text:keep1:retain"
keep1:	.word 0x11111111
	.sect ".text:keep2"
	.retain
keep2:	.word 0x22222222
	.space 28
	.sect ".text:gone"
gone:	.word 0x33333333
	.sect ".mydata:retain"
keep3:	.word 0x44444444
	.sect ".mydata2"
	.retain
keep4:	.word 0x55555555
