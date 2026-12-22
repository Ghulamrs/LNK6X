; q43: the hand-written caller, and the callee 16 MB away in .fartext (far.cmd).
	.global acall, faraway
	.text
acall:
	CALLP faraway, B3
	B B3
	NOP 5
	.sect ".fartext"
faraway:
	MVK 15, A4
	B B3
	NOP 5
