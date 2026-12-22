; q41: q41.lib's one member - `libfn`, which the program calls, and `_lock`, the library's own object.
	.global libfn
	.global _lock
	.bss _lock,4,4
	.text
libfn:
	B B3
	NOP 5
