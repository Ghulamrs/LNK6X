; q41: as q41-coff-main.s without `lock`: `count` takes the program's own `_count`, and the library is still linked.
	.global _c_int00
	.global count
	.global libfn
	.text
_c_int00:
	MVKL count, A4
	MVKH count, A4
	CALLP libfn, B3
	B B3
	NOP 5
