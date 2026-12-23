/*  lnk.h - what the passes of this linker say to each other.
 *
 *  The shape is TI's, not the PE linker's: input sections keep their own names, the command
 *  file decides which output section each one joins and which memory range that section is
 *  cut from, and a section nothing refers to is not in the image at all. docs/elf-observed.md
 *  holds the numbers, and every rule here was read off tests/ref rather than out of a manual.
 */
#ifndef LNK_H
#define LNK_H

#include <cstdio>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <vector>

typedef unsigned char      u8;
typedef unsigned short     u16;
typedef unsigned int       u32;
typedef signed int         i32;
typedef unsigned long long u64;
typedef signed long long   i64;

enum {
    SHT_NULL = 0, SHT_PROGBITS = 1, SHT_SYMTAB = 2, SHT_STRTAB = 3, SHT_RELA = 4,
    SHT_NOBITS = 8, SHT_REL = 9,
    SHT_TI_SYMALIAS = 0x7F000006,   /* .TI.symbol.alias: pairs of (alias, target) symbol */
    SHT_C6000_ATTRIBUTES = 0x70000003u,
    SHT_TI_SECTION_FLAGS = 0x7F000005u,
    SHT_TI_SYMBOL_ALIAS  = 0x7F000006u
};
enum { SHF_WRITE = 1, SHF_ALLOC = 2, SHF_EXECINSTR = 4, SHF_GROUP = 0x200 };
enum { EXIDX_CANTUNWIND = 1 };
enum { PF_X = 1, PF_W = 2, PF_R = 4 };
enum { STB_LOCAL = 0, STB_GLOBAL = 1, STB_WEAK = 2 };
enum { STT_NOTYPE = 0, STT_OBJECT = 1, STT_FUNC = 2, STT_SECTION = 3, STT_FILE = 4 };
enum { SHN_UNDEF = 0, SHN_ABS = 0xFFF1u, SHN_COMMON = 0xFFF2u };

/*  **The C6000 ABI has a small COMMON of its own**, in the processor's own range rather
 *  than SHN_COMMON: one index for an unstated alignment and four that state it. The
 *  runtime's `__dso_handle` is SHN_C6000_SCOMMON, and a linker that knows only
 *  SHN_COMMON leaves it with no storage and then refuses it as naming no section. */
enum {
    SHN_C6000_SCOMMON       = 0xFF00u,
    SHN_C6000_SCOMMON_BYTE  = 0xFF01u,
    SHN_C6000_SCOMMON_HALF  = 0xFF02u,
    SHN_C6000_SCOMMON_WORD  = 0xFF03u,
    SHN_C6000_SCOMMON_DWORD = 0xFF04u
};

/*  Every shape of COMMON: a request for storage the linker must place, not a definition. */
inline bool is_common(u16 shndx)
{
    return shndx == SHN_COMMON ||
           (shndx >= SHN_C6000_SCOMMON && shndx <= SHN_C6000_SCOMMON_DWORD);
}

/*  What it must be aligned to: the four sized indices say it, and the other two carry it
 *  in the symbol's value, which is what `st_value` means for a COMMON symbol. */
inline u32 common_align(u16 shndx, u32 value)
{
    switch (shndx) {
    case SHN_C6000_SCOMMON_BYTE:  return 1;
    case SHN_C6000_SCOMMON_HALF:  return 2;
    case SHN_C6000_SCOMMON_WORD:  return 4;
    case SHN_C6000_SCOMMON_DWORD: return 8;
    default:                      return value ? value : 1;
    }
}

/*  The C6000 relocations the bed produces. The numbering is the C6000 ELF ABI's; the three
 *  that appear in tests/ref are PCR_S21 for a branch, and ABS_L16 and ABS_H16 for the MVKL and
 *  MVKH that carry a 32-bit address in two halves. */
enum {
    R_C6000_NONE = 0, R_C6000_ABS32 = 1, R_C6000_ABS16 = 2, R_C6000_ABS8 = 3,
    R_C6000_PCR_S21 = 4, R_C6000_PCR_S12 = 5, R_C6000_PCR_S10 = 6, R_C6000_PCR_S7 = 7,
    R_C6000_ABS_S16 = 8, R_C6000_ABS_L16 = 9, R_C6000_ABS_H16 = 10,
    /*  1.9: DP-relative, from __TI_STATIC_BASE (B) - TI's compilers address every near global this way
     *  (LDW *+DP(x)), and GRIDE's never do, so lnk6x refused every object of TI's that had one. */
    R_C6000_SBR_U15_B = 11, R_C6000_SBR_U15_H = 12, R_C6000_SBR_U15_W = 13, R_C6000_SBR_S16 = 14,
    R_C6000_SBR_L16_B = 15, R_C6000_SBR_L16_H = 16, R_C6000_SBR_L16_W = 17,
    R_C6000_SBR_H16_B = 18, R_C6000_SBR_H16_H = 19, R_C6000_SBR_H16_W = 20,
    R_C6000_SBR_GOT_U15_W = 21, R_C6000_SBR_GOT_L16_W = 22, R_C6000_SBR_GOT_H16_W = 23,
    /*  Met in the runtime and in every C++ program, and not applied here: what each one
     *  computes has not been read off the oracle yet, and a relocation applied by guesswork
     *  is a wrong image written in silence. docs/known.md has the measurements so far. */
    R_C6000_PREL31 = 25, R_C6000_EHTYPE = 28, R_C6000_PCR_H16 = 29, R_C6000_PCR_L16 = 30,
    /*  1.11: **markers, not relocations** (SPRAB89A 13.5.1: operation "None", "markers for the C64+ compressor.
     *  They have no effect under the ABI"). As cl6x 8.2.2, 8.3.13 and 8.5.0 write them, each against its own
     *  section's symbol:
     *    ALIGN   where a code section has `.align` of 8 or more (`.align 4` writes none), the addend the
     *            alignment asked - never more than the section's sh_addralign; its offset may be the section's end
     *    FPHEAD  at the start of a fetch packet the source gave an explicit `.fphead` directive (the packets the
     *            assembler compacts itself carry none); the addend is the directive's fields, not an address
     *    NOCMP   once in a section that must not be compressed: `.nocmp`, or data placed in code
     *  They compute nothing and change no byte, and TI's own linker places and writes the same with them as
     *  without. lnk6x moves nothing inside an input section - each is placed whole, at its own sh_addralign - so
     *  every alignment the assembler laid out stays as it was, and the three are passed over.
     *  lnk6x 1.10 refused them ("relocation type 253 is not handled"). */
    R_C6000_ALIGN = 253, R_C6000_FPHEAD = 254, R_C6000_NOCMP = 255
};

struct Rel { u32 offset; u32 sym; u32 type; i32 addend; };

struct Sym {
    std::string name;
    u32 value, size;
    u8  info, other;
    u16 shndx;
    int out;            /* index in the output symbol table, -1 while it has none */
    /*  A name the linker defines itself is absolute while it is being resolved - its value is
     *  the address - but lnk6x writes it against an output section: q07 has __TI_STACK_END in
     *  .stack and __TI_CINIT_Base in .cinit. This says which, or -1 for an ordinary symbol. */
    int lnk_out;
    /*  .TI.symbol.alias: this name stands for that symbol of the same object - the runtime's
     *  `remove` is `unlink`, and lnk6x lays no .text:remove - or -1 for an ordinary symbol. */
    int alias;
    Sym() : value(0), size(0), info(0), other(0), shndx(0), out(-1), lnk_out(-1), alias(-1) {}
};

/* one input section, from one object */
struct InSec {
    std::string name;
    u32 type, flags, size, align, entsize;
    u32 link = 0;                /* sh_link: for .c6xabi.exidx, the code section it describes */
    std::vector<u8> data;        /* empty when SHT_NOBITS */
    std::vector<Rel> relocs;
    int  module;
    int  index;                  /* its section number inside that object */
    bool live;                   /* survived unused-section elimination */
    /*  **Initialised, because nothing else initialises it.** The two sections
     *  add_linker_symbols builds set every field it could think of and not this one, so
     *  take_module read uninitialised memory and skipped the linker's own COMMON symbols
     *  when it happened to be non-zero - which failed one program and not the next. */
    bool dropped = false;        /* a second copy of a group section: another object had it */
    bool exidx_synth = false;    /* the unwind index the linker composed: its relocations name no symbol */
    bool retain = false;         /* TI_SHF_RETAIN in .TI.section.flags: kept though nothing refers to it */
    u8   ti_flags = 0;           /* its byte in .TI.section.flags, carried into the output section's */
    /*  For the unwind index: the (module, symbol) each relocation is against, or (-1, 0) for an
     *  address that is final when composed. Resolved when written, after every section is placed. */
    std::vector<std::pair<int, u32> > exidx_src;
    int  tramp = -1;             /* a far-call trampoline the linker wrote: its index in Link::tramps */
    int  item = -1;              /* 1.16: the item of its output section's list that took it, -1: by its name */
    int  home = -1;              /* 1.16: the output section it was given to (a split one's shell), -1 = out */
    int  out;                    /* output section, -1 */
    u32  addr;                   /* run address, once allocated */
    u32  load;                   /* load address: the same unless the command file parts them */
};

struct Module {
    std::string name;            /* the file name, as the map and the symbol table show it */
    std::string lib;             /* the archive it came out of, as the map names it (found path), or empty */
    std::string dir;             /* the directory it was named with, or empty: the map's "<current directory>" */
    std::vector<InSec> secs;     /* secs[i] is section number i */
    std::vector<Sym>   syms;
    int file_sym;                /* the STT_FILE symbol, or -1 */
};

/* ------------------------------------------------------ the command file */

struct Range {
    std::string name;
    u32 origin, length, used;
    std::string attr = "RWIX";   /* as the map shows it: R, W, I, X in their places, blank where not given */
    /*  1.16: `fill = n` after the length - what the range holds where no section is: lnk6x writes each
     *  unused stretch as a section of its own, $fill000 and on. And PAGE n, 0 where the file has none. */
    u32  fill = 0;
    bool has_fill = false;
    int  page = 0;
    /*  allocation's own (link.cpp): the stretches alignment left free, the ones a fixed address or
     *  (HIGH) took before the rest were laid, and where (HIGH) placement has come down to */
    std::vector<std::pair<u32, u32> > gaps, blocks;
    u32  top = 0;
};

/*  1.16: where a section goes. `> A`, `> A | B` (the first of them it fits in whole), `>> A | B` (split
 *  across them), `> 0x11810000` (bound to the address), `(HIGH)` (from the top of the range), PAGE n. */
struct Place {
    std::vector<std::string> names;
    bool fixed = false; u32 addr = 0;
    bool high = false, split = false;
    int  page = -1;
    bool given() const { return fixed || !names.empty(); }
};

/*  1.16: one thing inside an output section's braces, in the order written:
 *    INPUT      file(sections): `*(.text:fast)`, `isr.obj(.text)`, `rts.lib<a.obj b.obj>(.text)`, `isr.obj`
 *    DOT_ADD    `. += n;`             a hole of n bytes
 *    DOT_ALIGN  `. = align(n);`       a hole up to the next multiple of n
 *    SYM        `sym = .;`            the address reached, for Cmd::assigns[assign] */
struct InItem {
    enum { INPUT, DOT_ADD, DOT_ALIGN, SYM };
    int kind = INPUT;
    std::string file;                  /* the object's or the library's name, wildcards * and ?; "*" every file */
    bool has_members = false;          /* lib<...>: `file` is a library and these are its members */
    std::vector<std::string> members;
    std::vector<std::string> secs;     /* section patterns; none: every section of the file */
    u32 n = 0;
    int assign = -1;
    unsigned line = 0;
    mutable bool used = false;         /* something matched it */
};

enum { SEC_NORMAL = 0, SEC_NOINIT, SEC_NOLOAD, SEC_DSECT, SEC_COPY };

struct SecSpec {
    std::string name;
    std::string load, run;       /* memory range names; run empty means the same as load */
    u32  align;  bool has_align;
    u32  fill;   bool has_fill;
    /*  The input-section list of a `.name : { *(.text:early) *(.text) } > RAM` entry, in the
     *  order it was written: that order is the order the parts are laid down in. A pattern
     *  may end in `*`. Empty when the entry has no list. */
    std::vector<InItem> items;
    bool has_list = false;       /* the entry has braces */
    bool binit = false;          /* table(BINIT): a record in the boot copy table, .binit */
    /*  1.16 */
    Place lp, rp;                /* where it is loaded and where it runs; rp not given: the same */
    u32  palign = 0;             /* palign(n): aligned to n and its size padded to a multiple of n */
    int  type = SEC_NORMAL;      /* type = NOINIT, NOLOAD, DSECT, COPY */
    std::vector<std::string> tables;   /* table(name): a copy table of the program's own, in .ovly */
    int  group = -1;             /* the GROUP or UNION it is a member of: an index into Cmd::groups */
    bool is_union = false;       /* for a Cmd::groups entry */
    std::vector<int> members;    /* for a Cmd::groups entry: indices into Cmd::secs, in the order written */
    unsigned line = 0;
};

/*  1.16: a section pattern against an input section's name, as TI's linker matches them: `.text` takes
 *  .text and every .text:sub, `.text:fast` not `.text:faster`; * and ? are wildcards. */
bool pattern_matches(const std::string &pattern, const std::string &name);
bool glob_ci(const std::string &pattern, const std::string &name);   /* a file name, case ignored */

/*  `*(.text:early)` against `.text:early`, and `*(.text:*)` against any subsection of .text.
 *  A pattern is a section name, optionally ending in `*`. */
bool sec_matches(const std::string &pattern, const std::string &name);
/*  main.cpp: an option a command file may hold too. False: not one of them, or - `why` says - a value it has not. */
bool apply_cmd_option(struct Options &o, const std::string &a, std::string &why);

/*  A subsection joins its base section: `.text:_outc` is part of `.text` unless the command
 *  file names `.text:_outc` itself. */
std::string base_section(const std::string &name);
bool zero_filled_section(const std::string &name);   /* link.cpp: an uninitialised section the boot zeroes */

struct Cmd {
    std::vector<Range>   mem;
    bool forms = false;          /* 1.16: SECTIONS has more in it than `name > RANGE` lines (Link::allocate's order) */
    std::vector<SecSpec> secs;
    u32 stack_size, heap_size;
    u32 args_size;               /* --args=N: a .args of N bytes, __c_args__ at its start; 0 = none */
    /*  Options written inside the command file. The IDE's ti-link.cmd puts --rom_model on its
     *  second line, and a linker that reads options only from its command line links the IDE's
     *  programs as --ram_model without saying so (the review's N4). 0 = the file said
     *  nothing, 1 = --ram_model, 2 = --rom_model. */
    int model;
    std::string entry;
    /*  1.6: what the file says beyond its MEMORY and SECTIONS, which was stepped over without a word -
     *  TI's board files name their libraries in it (`-l ..\..\lib\evmc6747bsl.lib`) and may name
     *  objects, and `-i dir` adds to where a library is looked for. The inputs are linked where the
     *  command file stands among the command line's; a relative name is the current directory's, then
     *  the command file's own. */
    std::vector<std::string> inputs, libdirs;
    /*  The names the preprocessor knows: --define=NAME[=value] on the command line, #define in the file. */
    std::map<std::string, std::string> defines;
    /*  2026-12-18: `sym = expr;` - a symbol the file gives a value, absolute, or `sym = .;` inside an
     *  output section's braces, its start or its end. TI's linker defines each as a global that
     *  wins over an object's own definition; the last of two assignments to one name wins. */
    /*  1.16: and the operators - START(), END(), SIZE(), LOAD_START() and their kin, after a section or a
     *  GROUP - and `sym = .;` anywhere in the braces. where: -1 absolute, 0 run start, 1 run end, 2 size,
     *  3 load start, 4 load end, 5 the place the layout reached at that point of the list. */
    struct Assign { std::string name, sec; u32 value; int where; unsigned line; int group = -1; };
    std::vector<Assign> assigns;
    std::vector<SecSpec> groups;          /* 1.16: GROUP { } and UNION { }: placement and members */
    std::vector<std::string> options;     /* 1.16: the -- options the file holds, for main to apply */
    std::vector<std::string> warnings;    /* said by main, after the options are known */
    /*  lnk6x's own defaults, 1 kB each, where neither the line nor the file names a size. */
    Cmd() : stack_size(0x400), heap_size(0x400), args_size(0), model(0) {}
    bool parse(const std::string &path, std::string &err);
    Range *range(const std::string &name, int page = -1);
};

/* ----------------------------------------------------- the output image */

struct OutSec {
    std::string name;
    u32 type, flags, addr, size, align, entsize, offset;
    u32 reserve;                 /* bytes the linker itself asks for: .stack, .sysmem */
    u32 pflags;                  /* the segment attributes, taken from the input sections */
    std::vector<int> parts;      /* indices into Link::all, in allocation order */
    bool progbits;               /* a fill makes an empty section initialised */
    bool unnamed = false;        /* the command file does not name it: laid after all it does */
    std::string beside;          /* 1.7: the named section whose range an unnamed one went into (.bss for .neardata) */
    bool debug = false;          /* .debug_line: not allocated, no address, carried into the file after the loaded sections */
    int  rank = -1;              /* its place in the last allocation order */
    u32  loadaddr = 0;           /* where it is loaded: its address, unless the command file parts load from run */
    std::string load, run;
    bool binit = false;          /* table(BINIT): copied from its load address by the boot code */
    /*  1.16 */
    int  spec = -1;              /* its entry in Cmd::secs, or -1 */
    int  group = -1;             /* the GROUP or UNION it is a member of */
    int  type_kind = SEC_NORMAL; /* type = ... */
    bool fixed_run = false, fixed_load = false;   /* bound to addr / loadaddr by the command file */
    u32  fixed_addr = 0, fixed_loadaddr = 0;
    int  shell = -1;             /* a piece of a split section (>>): the section it is a piece of */
    bool is_shell = false;       /* a split section: its parts are laid in its pieces, and it is not in the image */
    std::vector<int> pieces;     /* a split section's pieces, one for each range it may use */
    bool last = false;           /* `>> RANGE`, one range: placed as > places it, listed last in the section table */
    bool hidden = false;         /* not written to the image's section table: a shell, a piece nothing went to */
    std::string shown;           /* its name in the image and the map, where that is not `name` */
    bool filler = false;         /* $fillNNN: a range's unused stretch, written with the range's fill */
    u32  fill = 0; bool has_fill = false;
    u32  content = 0;            /* where its inputs and holes end: what follows to its size is padding, zero */
    bool apart() const { return fixed_load || (!load.empty() && !run.empty() && load != run); }
    const std::string &label() const { return shown.empty() ? name : shown; }
    OutSec() : type(SHT_NOBITS), flags(0), addr(0), size(0), align(1), entsize(0), offset(0),
               reserve(0), pflags(0), progbits(false) {}
};

struct Seg { u32 offset, vaddr, paddr, filesz, memsz, flags, align; };

struct Options {
    std::string out, map, entry, cmdfile;
    std::vector<std::string> inputs;
    size_t cmdpos = 0;                   /* how many inputs came before the command file: its own go there (1.6) */
    std::vector<std::pair<std::string, std::string> > defines;   /* --define=NAME[=value]; an empty value is --undefine (1.6) */
    std::vector<std::string> libdirs;
    std::vector<std::string> lnames;     /* the inputs named by -l: the map shows where the -i search found them */
    bool ram_model, rom_model, verbose;
    /*  --cgt=7.4.4: lay out what the two versions of lnk6x lay out differently as CCS 5.5's
     *  7.4.4 does, where the default is CCS 7.4's 8.2.2, the bed's oracle. Today that is only
     *  .cinit's alignment and its record table's: 4 against 8 (docs/known.md). */
    bool cgt744 = false;
    bool map_relocs = false;             /* --map_relocations: add lnk6x's own RELOCATIONS APPLIED table to the map */
    bool map_beside = true;              /* the map is <the output without its extension>.map unless -m names it:
                                            1.9 writes one for every link, refused or not (the user, 2026-12-16) */
    bool model_given, entry_given;       /* whether the command line said so itself */
    /*  1.16: the options a CCS project writes, on the line or in the command file */
    int  cinit_compression = 0;          /* --cinit_compression=: 0 rle (8.2.2's own), 1 off, 2 lzss */
    bool zero_init = true;               /* --zero_init=off: the uninitialised sections get no record */
    bool tramp = true;                   /* --trampolines=off: a call out of reach is refused */
    bool keep_unused = false;            /* --unused_section_elimination=off */
    bool warn_sections = false;          /* --warn_sections, -w: said in any case, since 1.6 */
    std::vector<std::string> retain;     /* --retain=sym, --retain='file(section)' */
    std::string xml;                     /* --xml_link_info=file */
    /*  1.16: --hex writes the image as Intel HEX beside the .out, under its name (.hex); --hex=name names it.
        Empty: none. What hex6x -i -memwidth 8 -romwidth 8 writes (hex.cpp). */
    std::string hex;
    long stack_size, heap_size, args_size; /* -1 unless the command line gave one */
    Options() : entry("_c_int00"), ram_model(true), rom_model(false), verbose(false),
                model_given(false), entry_given(false), stack_size(-1), heap_size(-1), args_size(-1) {}
};

/* hex.cpp (1.16): the .out just written, as Intel HEX at its load addresses - TI's hex6x -i -memwidth 8 -romwidth 8 */
/* crc_name: hex is the stem, and the file is written as <stem>_XXXX-XXXX.hex - its CRC-32 - which hex then
   holds; an older <stem>_XXXX-XXXX.hex is removed */
bool write_intel_hex(const std::string &elf, std::string &hex, bool crc_name, std::string &err);

/* demangle.cpp (1.9) */
std::string demangle(const std::string &mangled);   /* a C++ name as written, or the name as it came */
std::string base_name(const std::string &name);     /* its last plain identifier: f for _ZN1A1fEv, and for f */
std::string base_name_of(const std::string &path);  /* map.cpp: a path's last component */

/* archive.cpp */
struct Archive {
    std::string name;
    std::vector<u8> bytes;
    std::vector<std::pair<std::string, u32> > index;   /* symbol -> the member's offset */
    /*  The index hashed, each name to its *first* entry - the member the linear walk it
     *  replaces would have stopped at (the review's C2). */
    std::unordered_map<std::string, u32> first;
    std::unordered_set<u32> taken;                     /* members already pulled */
    const u32 *find(const std::string &sym) const {
        std::unordered_map<std::string, u32>::const_iterator i = first.find(sym);
        return i == first.end() ? 0 : &i->second;
    }
    size_t longnames_at;                               /* the `//` member's data, 0 when none */
    /*  1.6: a member that is TI COFF (CCS 3.x's ar6x, before EABI): its names carry COFF's leading
     *  underscore, so none matched what an EABI object asks for and the library was passed over in
     *  silence - the link then failed on the names as unresolved. Its leaf, or empty. */
    std::string coff_member;
    std::string shown;                                 /* its name in the map, as TI's lnk6x writes it */
    Archive() : longnames_at(0) {}
    bool load(const std::string &path, std::string &err);
    bool member(u32 off, Module &m, std::string &err) const;
};

/*  TI COFF, which CCS 3.x and TI's compilers before EABI write: COFF1 and COFF2 begin with their
 *  version, 0x00C1 or 0x00C2, and COFF0 with the C6000's target id, 0x0099 - little-endian, all of
 *  them. lnk6x links TI ELF alone (1.6). */
inline bool is_ti_coff(const u8 *p, size_t n)
{
    return n >= 20 && p[1] == 0 && (p[0] == 0xC1 || p[0] == 0xC2 || p[0] == 0x99);
}
const char *const coff_advice = " - TI COFF, which CCS 3.x and TI's compilers before EABI write, and lnk6x links TI ELF alone: "
                                "build it from its sources in the project (GRIDE's compilers write ELF), or with TI's compiler and --abi=eabi";

struct Link {
    Options opt;
    Cmd cmd;
    std::vector<Module>  mods;
    std::vector<InSec*>  all;
    std::vector<OutSec>  outs;
    std::vector<Seg>     segs;
    std::map<std::string, std::pair<int, int> > defined;   /* name -> module, symbol */
    std::map<std::string, bool> groups;   /* group section names already taken, by the first */
    size_t cmdMods = 0;                   /* the command line's objects: mods[0..cmdMods) - the rest came out of archives */
    u32 entry_addr, static_base;
    int lnk_mod;                 /* the module holding the names the linker defines, or -1 */
    std::string err;

    Link() : entry_addr(0), static_base(0), lnk_mod(-1),
             cinit_table_off(0), cinit_recs_off(0), cinit_in(-1) {}

    bool run();
    bool read_inputs();
    bool take_module(int mi);
    bool in_image(int mi, int sym) const;
    void resolve_alias(int &mod, int &sym) const;
    void add_linker_symbols();
    void set_linker_symbols();
    bool write_map();                  /* 1.17: whether it was written, for the notes that say "listed in" */
    /*  1.9: **a refused link still writes its map**, with the refusal at the head and whatever the link
     *  had reached by then - the inputs it read, and once laid out the sections and symbols. */
    bool write_refused_map();
    void write_relocations(FILE *f) const;
    std::string map_text();            /* map.cpp: the whole map, in lnk6x's layout */
    bool laid_out = false;
    /*  1.9: **every unresolved name is said, not the first**: each with the objects that refer to it, and
     *  the hints that the objects themselves give (a C++ name against a C definition, a helper TI's
     *  compilers call). eliminate() collects them; unresolved_report() writes the message. */
    std::map<std::string, std::vector<std::string> > unresolved;
    std::string unresolved_report() const;
    /*  1.13: **TI COFF's leading underscore, matched** (the user, 2026-12-18: assembly of COFF's days names its
     *  variables `_counter`, and C asks for `counter`). A name still undefined when the inputs are read is given
     *  its twin's definition - `counter` the `_counter` an assembly file defines, `_printf` the `printf` the
     *  runtime defines. match_coff_names() does it; coff_matches holds what it did - the name asked for, the
     *  definition taken and its module - for the note and the map.
     *  1.17 (2026-12-23; the user, of a correct link that said a line a name and a line a section, six in all,
     *  chose "two short notes"): **what a correct link did by itself is one short note a kind** - the names
     *  matched, the sections the command file does not place that went beside those it does - and the map
     *  holds each list in full (own_doings_text). say_own_doings() writes the notes once the map is written. */
    void match_coff_names();
    struct CoffMatch { std::string name, twin; int mod; };
    std::vector<CoffMatch> coff_matches;
    std::vector<int> unplaced() const;         /* the sections with something in them that the file does not name */
    std::string range_at(u32 addr) const;      /* the MEMORY range an address lies in, or empty */
    std::string own_doings_text(bool names, bool sections) const;   /* map.cpp: the two lists, as the map holds them */
    void say_own_doings(bool names, bool sections, bool mapped) const;
    /*  1.9: the relocations the final fix_up applied, by type, and the objects that carried them - for the map. */
    std::map<u32, std::pair<u32, std::vector<std::string> > > reloc_tally;
    std::vector<Archive> libs;                   /* the archives read_inputs opened */
    bool pull_symbol(const std::string &name);
    bool eliminate();
    bool follow(std::pair<int, int> at);
    std::vector<std::pair<int, int> > pending;   /* elimination's work list: module, section */
    
    bool build_sections();
    /*  --rom_model: the load images and the table that drives them. compose_cinit runs
     *  before allocation, because .cinit's size decides where everything after it goes;
     *  place_cinit runs after, when the addresses it must write down exist. */
    bool compose_cinit();
    void place_cinit();
    /*  Where each piece of .cinit sits, as offsets into it, and what the records say. */
    struct CinitRec { u32 image;      /* offset of the load image */
                      int out;        /* the output section it initialises */
                      u32 size = 0;   /* the load image's bytes */
                      bool zero = false;      /* a zero-fill record (7.4.4) rather than an rle image */
                      bool copy = false;      /* __TI_decompress_none's record: the bytes as they are */
                      bool lzss = false; };   /* 1.16: --cinit_compression=lzss */
    std::vector<CinitRec> cinit_recs;
    std::vector<std::string> cinit_handlers;
    u32 cinit_table_off, cinit_recs_off;
    bool zero_root = false;      /* __TI_zero_init was made a root: a .bss or .far needs zeroing */
    int cinit_in;                     /* index into `all` of the synthetic contribution */
    /*  table(BINIT): the boot copy table, .binit - a u16 record size (12) and record count, then
     *  load address, run address and size for each section, in load-address order. */
    bool compose_binit();
    void place_binit();
    int binit_in = -1;                /* index into `all` of the table, or -1 */
    std::vector<int> binit_recs;      /* the output sections it copies, in the table's order */
    bool allocate();
    /*  1.16 */
    u32  lay_out(OutSec &o, u32 base, bool commit);          /* a section's parts from base; where it ends */
    u32  lay_unit(int oi, int gi, u32 at, bool commit);      /* a section, or a GROUP's or UNION's members */
    /*  table(name): a copy table of the program's own, a piece of .ovly, for copy_in(&name) - the name and
     *  its index into `all`, in the order the command file first has them */
    std::vector<std::pair<std::string, int> > ovly_ins;
    /*  The section table as the image and the map have it, once everything is placed: a split section's
     *  pieces under their names (.text.1, .text.2) and the section itself gone, a filled range's unused
     *  stretches ($fill000). Every index into `outs` is renumbered. */
    void finalize_sections();
    void fill_bytes(const OutSec &o, u8 *d) const;           /* the fill value over [addr, content) */
    void write_xml();                                        /* --xml_link_info */
    /*  The unwind index, composed from the objects' entries once the code is placed: sorted
     *  by function address, an EXIDX_CANTUNWIND for every run of code with no entry, and
     *  entries carrying one word folded into the one before. */
    bool compose_exidx(OutSec &o);
    std::vector<int> exidx_input;                 /* the objects' entries, as build_sections found them */
    /*  The composed table as the map lists it: runs of entries from one input index section, or one
     *  entry the linker made for a run of code with none (`code`), each at an offset into the table. */
    struct ExidxLine { int in; const InSec *code; u32 off, size; };
    std::vector<ExidxLine> exidx_lines;
    /*  The pieces of .cinit as the map lists them: an image (or zero record), the handler table, the
     *  record table - kind 0, 1 and 2 - each at an offset into the section. */
    struct CinitPiece { u32 off, size; int kind; int rec; };
    std::vector<CinitPiece> cinit_pieces;
    std::map<std::string, int> common_owner;     /* a COMMON name -> the first module that declared it */
    std::vector<std::vector<int> > seg_outs;     /* each segment's output sections, as write_image grouped them */
    int exidx_in = -1;                            /* index into `all` of the composed table */
    bool fix_up(bool check_range = true);   /* false: a provisional pass, fields masked unchecked */
    /*  **Far-call trampolines**, lnk6x's `$Tramp$S$$callee` (docs/known.md): a PCR_S21 branch
     *  that cannot reach its target is sent to 32 bytes of code laid right after the calling
     *  input section, which load the target into B10 and branch there. `layout` is allocate()
     *  run to a fixed point with them: a pass that adds one moves everything after it, so the
     *  calls are asked again until no pass adds any. One is made per callee and reused by
     *  every later call that can reach it. */
    struct Tramp {
        u32 target;                      /* the callee's address, as last allocated */
        std::string name;                /* $Tramp$S$$faraway */
        int in;                          /* index into `all` of its section */
        int caller;                      /* index into `all` of the input section it follows */
        int tmod, tsec; u32 toff;        /* the callee's input section and offset: the map's name */
        std::vector<std::pair<int, u32> > calls;   /* (index into `all`, offset) sent through it */
        bool shortForm = false;          /* the callee is a function: the 16-byte B31 form */
    };
    std::vector<Tramp> tramps;
    bool layout();
    bool trampolines(bool &added);
    int  tramp_for(int tm, int tsec, u32 toff, u32 P, bool shortForm) const;   /* one of that form in reach of P, or -1 */
    bool compiled(int mod) const;                /* the module is compiled code: its far calls take the B31 form */
    bool short_call(const InSec *c, const Rel &rl) const;   /* 1.16: a compiled caller in a section of code alone: the 16-byte B31 form */
    std::map<std::string, bool> warned_fixed;                /* allocate runs more than once: each warning once */
    mutable std::vector<signed char> pure_code;             /* by output section: -1 not asked, 1 it holds code alone */
    mutable std::vector<signed char> compiled_mods;   /* compiled()'s answers, -1 not yet asked */
    void retarget_tramps();                      /* each one's target from its callee's place */
    /*  Whether a branch from `c` at P to V must go through a trampoline: out of reach, or its
     *  callee's output section laid after the caller's (q20), so not placed when lnk6x asked. */
    bool wants_tramp(const InSec *c, u32 P, u32 V, int tm, int ts) const;
    void callee_of(int mod, u32 sym, int &tm, int &ts) const;
    bool write_image();
    bool sym_addr(int mod, int sym, u32 &a);
    int  out_index(const std::string &name) const;
    /*  out_index's table, rebuilt when `outs` has grown: a section's name never changes once
     *  it is pushed, so the count alone says whether the table is current. */
    mutable std::unordered_map<std::string, int> out_by_name;
    mutable size_t out_by_name_n = 0;
};

/* elf.cpp */
bool elf_read(const u8 *p, size_t n, const std::string &name, Module &m, std::string &err);



/* where a `-l name` is looked for: as given, then each `-i` directory in order */
std::string find_library(const Options &o, const std::string &nm);
/*  How the map names a library: a -l name found through an -i directory is that directory, the
 *  separator and the name - `.\rts6740_elf_eh.lib` for `-i .` - as lnk6x writes it; else as given. */
std::string library_shown(const Options &o, const std::string &nm);

/* reloc.cpp */
/*  `range` is set when the refusal is a value that does not fit its field, so that the caller
 *  can name the symbol and the place; otherwise the message says everything. */
bool apply_reloc(u32 type, u8 *p, u32 P, u32 S, i32 A, u32 B, std::string &err, bool &range);
void apply_reloc_unchecked(u32 type, u8 *p, u32 P, u32 S, i32 A, u32 B);   /* a provisional pass */
const char *reloc_name(u32 type);       /* "R_C6000_PCR_S21", or 0 for a number not known here */
u32 reloc_width(u32 type);              /* the bytes the place occupies: 4, 2 for ABS16, 1 for ABS8 */
/*  A PCR_S21 branch at P reaches V: a whole number of words from P's fetch packet, and no
 *  more than 2^20 of them either way. Misaligned is "reaches" here - it is not a question a
 *  trampoline answers, and apply_reloc refuses it by name. */
bool pcr_s21_reaches(u32 P, u32 V);
/*  The 32 bytes of a trampoline at P to V: `B V` when it reaches, lnk6x's B10 form when not - or, for a
 *  callee that is a function, its B31 form: 16 bytes of MVK, MVKH, B and NOP 5, then 16 of zeros. */
void tramp_code(u8 *p, u32 V, u32 P, bool shortForm = false);

inline u16 rd16(const u8 *p) { return (u16)(p[0] | (p[1] << 8)); }
inline u32 rd32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
inline void wr16(u8 *p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
inline void wr32(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }
inline u32 align_up(u32 v, u32 a) { return (a > 1) ? ((v + a - 1) / a) * a : v; }

#endif
