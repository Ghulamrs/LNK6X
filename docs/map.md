# The map file, as TI's lnk6x writes it

LNK6x's `.map` is laid out line for line as TI's own C6000 linker writes it: the banner,
OUTPUT FILE NAME and ENTRY POINT, MEMORY CONFIGURATION (ranges by origin, used, unused, the
attribute letters in their places), SEGMENT ALLOCATION MAP, SECTION ALLOCATION MAP with every
input piece, hole, linker-made piece (`(.common:x)`, `(.cinit..fardata.load)`,
`(__TI_handler_table)`, `(.c6xabi.exidx.text:f:lib<member>)`) and library column, MODULE
SUMMARY, LINKER GENERATED COPY TABLES and HANDLER TABLE, FAR CALL TRAMPOLINES, and GLOBAL
SYMBOLS by name and by address with the symbol count - same widths, padding, trailing spaces,
blank lines and CRLF line ends. CCS 7.4's lnk6x 8.2.2 is the default; `--cgt=7.4.4` writes CCS
5.5's lnk6x 7.4.4 layout (below). `src/map.cpp` is the writer.

## The bed: tests/mapdiff.py

Run on the Windows box, which has both CCS installs:

    python tests\mapdiff.py --lnk build\lnk6x.exe [--show] [name ...]

It links, from one work folder and with the same arguments, every link of
`tests/probes/links.txt` (8.2.2) and `links744.txt` (7.4.4), and the four map probes of
`tests/mapprobes/` - a plain C program (`m1-plain`), C++ with exception tables (`m2-eh`), a
command file with five memory ranges and sections loaded in one range and run from another
(`m3-place`), and assembly whose names come through `.asg` (`m4-asg`) - each once with TI's
lnk6x and once with LNK6x, and diffs the maps. The probes are compiled there by cl6x 8.2.2.
Only the banner's tool line and its `>> Linked` date are left out of the comparison.

Measured 2026-12-18: **80 of 83 maps identical**; the three left are the section order below.
Those three are named in `tests/mapprobes/known-order.txt`, and the bed passes one of them only
when the two maps hold exactly the same lines in another order; a known map that comes to match,
or that differs by any line, fails - so the run exits 0 and still says what it does not reproduce.

## What cannot match, and what does not yet

1. **The banner's second line names LNK6x, and the `>> Linked` line carries the moment of the
   link.** Everything else is compared.
2. **The order of output sections in three maps** - q19-order-flat, m2-eh and m3-place. The
   blocks themselves are identical; only where a block stands in the list differs. LNK6x lists
   the command file's sections - every one it names, empty or not - sorted by insertion on the
   load address, an empty one holding its place with nothing moving past it; then the sections
   the file never names, in the order they were laid out. That reproduces 80 of the 83 maps and
   the box experiments g1-g6. lnk6x 8.2.2 also moves `.stack`, `.sysmem` and `.cio` (m2, m3) and
   a lone largest section (q19's `.neardata`) forward past empty sections, and whether it does
   depends on empty sections elsewhere in the list: m1-plain with its `.data` line removed (k1),
   or with `.bss` moved after `.rodata` (k3), lists `.stack` second where the unchanged file lists
   it eighth. Neither a local insertion rule, nor merge, binary-insertion or quick sorts with any
   key tried, reproduce all of them; the experiments are kept in the session notes.

## 7.4.4 (CCS 5.5) against 8.2.2 (CCS 7.4)

Under `--cgt=7.4.4` the map follows 7.4.4's: no MODULE SUMMARY (an extra blank line in its
place); GLOBAL SYMBOLS as `address    name` with no padding of the names; sections listed by
load address, an empty one as at 0; a section `--rom_model` copies from .cinit shown as
initialised, its init length its size; the padding behind a trampoline as `[fill = 0]`.

## What the probes changed in the linker itself

The maps showed these, and each is an image change towards lnk6x's:

- each COMMON name is a section of its own, `(.common:name)`, in .far (or .bss for the small
  COMMON), laid by size among the other pieces and dropped when nothing refers to it - they were
  one .bss of them all;
- the static base is the start of the near data (.bss, .neardata, .rodata, .data) where a live
  section has an SBR relocation;
- the inputs of .stack and .sysmem are kept (boot.obj's `_stack`), __TI_STACK_SIZE is defined
  wherever there is a stack, and the .cinit table's four names follow the model: defined under
  --rom_model, left undefined under --ram_model;
- `load = R1, run = R2` places the load image: every such image first in its load range, by size,
  and the segment's p_paddr is it; such a section gets no .cinit record;
- 7.4.4 aligns each .cinit load image to 4;
- a size tie between a command-line object's piece and a library member's of the same name goes
  to the object;
- a far call from compiled code (its build attributes carry Tag_ABI_wchar_t) goes through
  lnk6x's 16-byte B31 trampoline, from hand-written code through the 32-byte B10 one.

The image bed (`tests/run.sh`) still compares every loaded section byte for byte; its pins in
`tests/known-differ.txt` were re-measured for the two symbols the runtime images now carry.

LNK6x's own RELOCATIONS APPLIED table, which TI's map has no counterpart of, is written only
with `--map_relocations`. `tests/align.ps1`, which counts the ABI's three markers in that table,
asks for it now; it passed on the box with cl6x 8.2.2's `align-8.2.2.obj` (8.3.13 and 8.5.0 are
not installed there).

## `//` comments and `sym = expr;` in the command file (2026-12-18)

Measured on the box with lnk6x 8.2.2 and 7.4.4, which agree on every shape. Both take `//` to the
end of the line wherever a blank may stand: at a line's start, indented, after an option, glued to
an option, a number, a name or a brace (`-c//x`, `0x40000//x`, `SECTIONS//x`), inside MEMORY and
SECTIONS, after a directive, beside `/* */`, and inside an output section's braces; a `//` inside
`/* */` is part of that comment. Glued to a file name it ends the name (`-l rts6740_elf.lib//x`
looks for rts6740_elf.lib); inside quotes it is part of it (`-l "rts6740//elf.lib"` looks for
that file). LNK6x already read all of these the same way.

What the user's `... = 0x34A34F12//Hello` met was the assignment. LNK6x warned "not read" and
defined nothing; it now reads them as TI's linker does (`tests/mapprobes/m5-comments.cmd`, the map
identical under both versions):

- `sym = expr;` at the top level: C's operators and precedence, numbers and names assigned above;
  a global absolute symbol that wins over an object's own definition of the name (8.2.2 silent,
  7.4.4 warns); a second assignment wins, with TI's "absolute symbol ... being redefined".
- `sym = .;` inside an output section's braces, before every input or after them all: the
  section's start or end. `.text > RAM { ... }` - braces after the range - is read now; they were
  taken for more output sections.
- Refused with TI's words: a missing `;` (at the next line's first token, "operator expected
  instead of" a number, `expecting "";"" instead of` anything else), `^` ("illegal input
  character"), a name nothing assigned ("undefined symbol ... used in expression"), `sym += n`
  ("expecting filename, option, MEMORY, or SECTIONS instead of"), an assignment between output
  sections ("expecting output section, GROUP, or UNION instead of "=""). `tests/bad.sh` holds each.
- Refused by name where TI reads more than LNK6x does yet: `sym = .;` between two inputs, moving
  `.`, an operator-assignment inside an output section, a name from an object in an expression
  (TI resolves it; LNK6x calls it undefined). `sym = .;` at the top level stops both TI linkers
  with an internal error; LNK6x refuses it.
