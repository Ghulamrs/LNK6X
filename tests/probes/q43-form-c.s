; q43: one far callee, called from a compiled object and from a hand-written one. This file carries
; the build attributes cl6x writes for C (Tag_ABI_wchar_t, Tag_Tramps_Use_SOC), so lnk6x takes it for
; compiled code and sends its call through the 16-byte B31 trampoline; q43-form-asm.s has neither,
; and its call to the same callee goes through a 32-byte B10 trampoline of its own, which keeps B31
; for the caller. This .text is the larger, so it is laid first and its call is the lower - and still
; the hand-written call does not share its trampoline.
	.battr "c6xabi", Tag_File, 1, Tag_ABI_wchar_t(1)
	.battr "TI", Tag_File, 1, Tag_Tramps_Use_SOC(1)
	.global _c_int00, acall, faraway
	.text
_c_int00:
	CALLP faraway, B3
	CALLP acall, B3
	B B3
	NOP 5
	NOP
	NOP
	NOP
	NOP
	NOP
	NOP
	NOP
	NOP
