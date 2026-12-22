; q41: TI COFF's leading underscore. _c_int00 asks for `count`, which q41-coff-def.s - the program's own
; assembly - defines as `_count`, and for `lock`, which nothing defines: q41.lib's member defines `_lock`,
; a library's private name, and is pulled for `libfn`. lnk6x (EABI) refuses both; LNK6x matches `count`
; and must not bind `lock` to the library's `_lock`.
	.global _c_int00
	.global count
	.global lock
	.global libfn
	.text
_c_int00:
	MVKL count, A4
	MVKH count, A4
	MVKL lock, A5
	MVKH lock, A5
	CALLP libfn, B3
	B B3
	NOP 5
