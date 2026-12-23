/*  link.cpp - what is in the image, and where.
 *
 *  The order of a link, in the order this file does it:
 *
 *    read        every object named on the command line
 *    resolve     the global names, so a reference can be followed across objects
 *    eliminate   from the entry point, follow every relocation and keep what it reaches.
 *                This is not an optimisation to be switched on: lnk6x does it by default for
 *                EABI, and q02 is the proof - three sections of data the command file names
 *                and nothing refers to are not in the image at all
 *    sections    the output list is the SECTIONS block in its own order, and then whichever
 *                of the sixteen standard sections it did not name, in theirs
 *    allocate    .bss first, because it is what the static base points at, then the rest in
 *                SECTIONS order, each from the memory range its entry asks for
 *    offsets     file offsets in address order, not in section-table order
 */
#include "lnk.h"

#include <algorithm>
#include <set>
#include <cstdio>
#include <cstring>

/*  The sixteen sections lnk6x writes whether or not anything asked for them, in the order it
 *  appends the ones the command file left out - q08 leaves out .fardata and .rodata and gets
 *  them back in exactly this order - with the flags it gives each when it is empty. */
static const struct { const char *name; u32 flags; u32 entsize; } standard[] = {
    { ".text",          SHF_ALLOC | SHF_EXECINSTR,  0 },
    { ".const",         0,                          0 },
    { ".data",          SHF_ALLOC | SHF_WRITE,      0 },
    { ".bss",           SHF_ALLOC | SHF_WRITE,      0 },
    { ".far",           SHF_ALLOC | SHF_WRITE,      0 },
    { ".fardata",       SHF_ALLOC | SHF_WRITE,      0 },
    { ".neardata",      SHF_ALLOC | SHF_WRITE,      0 },
    { ".rodata",        SHF_ALLOC,                  0 },
    { ".cinit",         SHF_ALLOC,                  0 },
    { ".init_array",    SHF_ALLOC | SHF_WRITE,      0 },
    { ".switch",        0,                          0 },
    { ".cio",           0,                          0 },
    { ".stack",         0,                          0 },
    { ".sysmem",        0,                          0 },
    { ".c6xabi.exidx",  SHF_ALLOC | 0x80,           8 },
    { ".c6xabi.extab",  SHF_ALLOC,                  0 }
};
static const int nstandard = (int)(sizeof standard / sizeof standard[0]);

static bool standard_flags(const std::string &n, u32 &flags, u32 &entsize)
{
    for (int i = 0; i < nstandard; i++)
        if (n == standard[i].name) { flags = standard[i].flags; entsize = standard[i].entsize; return true; }
    flags = 0; entsize = 0;
    return false;
}

static bool slurp(const std::string &path, std::vector<u8> &out, std::string &err)
{
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) { err = path + ": cannot open"; return false; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    out.resize((size_t)(n > 0 ? n : 0));
    if (n > 0 && fread(&out[0], 1, (size_t)n, f) != (size_t)n) { fclose(f); err = path + ": short read"; return false; }
    fclose(f);
    return true;
}

/* the name the map and the symbol table use: the file's own, without its directory */
static std::string basename_of(const std::string &p)
{
    size_t s = p.find_last_of("/\\");
    return (s == std::string::npos) ? p : p.substr(s + 1);
}

/*  What one module brings: its sections get their module number, and its global definitions
 *  go into the table. A strong definition wins over a weak one wherever it is met - q14 links
 *  the weak object first and lnk6x still gives `wk` the strong object's address - and two
 *  weak definitions keep the first. */
/*  Whether a definition is one the image will carry: a symbol in a section that is not
 *  allocated - debug information, the attribute records - is not. */
bool Link::in_image(int mi, int sym) const
{
    const Sym &y = mods[mi].syms[sym];
    if (y.shndx == SHN_ABS || is_common(y.shndx)) return true;
    if (y.shndx >= mods[mi].secs.size()) return false;
    return (mods[mi].secs[y.shndx].flags & SHF_ALLOC) != 0;
}

/*  An alias stands for its target: the target of the same object where that defines it, and
 *  the table's definition where it does not (remove.obj's unlink is lowlev.obj's). */
void Link::resolve_alias(int &mod, int &sym) const
{
    for (int hops = 0; hops < 8; hops++) {
        const Sym &y = mods[mod].syms[sym];
        if (y.alias < 0) return;
        const Sym &t = mods[mod].syms[y.alias];
        std::map<std::string, std::pair<int, int> >::const_iterator d = defined.find(t.name);
        if (t.shndx == SHN_UNDEF && d != defined.end()) { mod = d->second.first; sym = d->second.second; }
        else if (t.shndx != SHN_UNDEF) sym = y.alias;
        else return;
    }
}

bool Link::take_module(int mi)
{
    for (size_t si = 0; si < mods[mi].secs.size(); si++) mods[mi].secs[si].module = mi;
    /*  A section marked SHF_GROUP is C++'s vague linkage: the same definition compiled into
     *  every object that needed it, for the linker to keep once. The runtime's `_ZTSv` is in
     *  `.const:.typeinfo:_ZTSv`, flags 0x202, in both tdeh_cpp_abi.obj and typeinfo_.obj, and
     *  lnk6x links them without a word - so the first copy of a group section name is kept and
     *  every later one is dropped, with the symbols in it. */
    for (size_t si = 1; si < mods[mi].secs.size(); si++) {
        InSec &c = mods[mi].secs[si];
        if (!(c.flags & SHF_GROUP) || c.name.empty()) continue;
        if (groups[c.name]) c.dropped = true;
        else groups[c.name] = true;
    }
    for (size_t k = 0; k < mods[mi].syms.size(); k++) {
        const Sym &y = mods[mi].syms[k];
        if ((y.info >> 4) == STB_LOCAL || y.name.empty()) continue;
        if (y.shndx == SHN_UNDEF) continue;
        if (y.shndx < mods[mi].secs.size() && mods[mi].secs[y.shndx].dropped) continue;
        std::map<std::string, std::pair<int, int> >::iterator d = defined.find(y.name);
        if (d == defined.end()) { defined[y.name] = std::make_pair(mi, (int)k); continue; }
        const Sym &had = mods[d->second.first].syms[d->second.second];
        /*  **COMMON is a request for storage, not a definition**, so a real one replaces
         *  it and two of them are not a redefinition. in_image counts SHN_COMMON as a
         *  definition - which is what puts it in this table at all - and without this the
         *  linker's own .bss allocation of parmbuf read as a second definition of it, and
         *  take_module gave up there. Every symbol after it was then never recorded, so
         *  __TI_STACK_END and the rest of the linker's own names went missing. */
        if (is_common(had.shndx) && !is_common(y.shndx)) {
            d->second = std::make_pair(mi, (int)k);
            continue;
        }
        if (is_common(y.shndx)) continue;
        if ((had.info >> 4) == STB_WEAK && (y.info >> 4) == STB_GLOBAL) {
            d->second = std::make_pair(mi, (int)k);
            continue;
        }
        if ((had.info >> 4) == STB_GLOBAL && (y.info >> 4) == STB_GLOBAL &&
            in_image(d->second.first, d->second.second) && in_image(mi, (int)k)) {
            /*  Two strong definitions of one name, both of them in the image. lnk6x says
             *  "symbol redefined" and stops; this linker kept the first and said nothing, so
             *  two objects that both defined _c_int00 linked quietly (the review's N16).
             *
             *  Only definitions that are in the image count. The runtime's objects share
             *  debug-information symbols by design - boot.obj and args_main.obj both define
             *  __TI_DW.debug_info.$base_types.<hash>, in a section that is not allocated and
             *  never reaches an image - and lnk6x links them without a word. */
            err = "symbol redefined: " + y.name + ", in " +
                  mods[d->second.first].name + " and in " + mods[mi].name;
            return false;
        }
    }
    return true;
}

bool Link::read_inputs()
{
    /*  The command line's objects, in its order - that order is the layout order - and its
     *  archives kept aside. A `-l name` is looked for through the `-i` directories; a name
     *  given with a directory, or an object, is opened as it stands. */
    libs.clear();
    for (size_t i = 0; i < opt.inputs.size(); i++) {
        std::string path = opt.inputs[i];
        std::vector<u8> b;
        if (!slurp(path, b, err)) {
            std::string found = find_library(opt, opt.inputs[i]);
            if (found.empty()) { err = opt.inputs[i] + ": cannot open"; return false; }
            path = found;
            if (!slurp(path, b, err)) return false;
        }
        if (b.size() >= 8 && memcmp(&b[0], "!<arch>\n", 8) == 0) {
            Archive a;
            if (!a.load(path, err)) return false;
            a.shown = library_shown(opt, opt.inputs[i]);
            if (!a.coff_member.empty()) { err = path + coff_advice + " (its first member, " + a.coff_member + ", is COFF)"; return false; }
            libs.push_back(a);
            continue;
        }
        if (is_ti_coff(b.empty() ? (const u8 *)"" : &b[0], b.size())) { err = path + coff_advice; return false; }
        Module m;
        if (!elf_read(b.empty() ? (const u8 *)"" : &b[0], b.size(), basename_of(path), m, err)) return false;
        { size_t s = path.find_last_of("/\\"); if (s != std::string::npos) m.dir = path.substr(0, s); }
        mods.push_back(m);
    }
    cmdMods = mods.size();
    for (size_t mi = 0; mi < mods.size(); mi++) if (!take_module((int)mi)) return false;
    if (libs.empty()) { add_linker_symbols(); match_coff_names(); return true; }

    /*  **An archive is scanned in passes, each pass a walk over its members in the archive's
     *  order, and a member is taken the moment the walk reaches it with a name that is still
     *  undefined** - so a member taken early in a pass can make a later one wanted in the
     *  same pass. That is lnk6x's order, read off its 7.4.4 image of the cbs C++ program:
     *  its STT_FILE names come as two alphabetical runs, boot ... vars and then _lock ...,
     *  with exit (boot's), newhandler (new_'s) and tdeh_unwinder (tdeh_pr_c6000's) in the
     *  first run though nothing on the command line names them - one pass, not one round of
     *  direct references. It matters because a size tie between two contributions of one
     *  name goes to the one loaded first (q07's two 4-byte `.const:.string`). The entry point
     *  is asked for first, since with a runtime it is the library that has it, and the
     *  decompressors the cinit table names with it. A weak undefined name does not pull a
     *  member - that is what weak means - which is why the runtime's optional hooks do not
     *  drag their implementations in. Not __TI_zero_init: a pulled member's symbols reach the
     *  image even when its code is eliminated, and lnk6x has none of that one's unless it is
     *  used - so it is pulled by eliminate(), once a zero-fill record is known to need it. */
    std::set<std::string> undef;                   /* strong undefined names, as of now */
    size_t scanned = 0;                            /* modules whose undefineds are in `undef` */
    std::vector<std::string> extra;
    if (defined.find(opt.entry) == defined.end()) extra.push_back(opt.entry);
    if (opt.rom_model) { extra.push_back("__TI_decompress_rle24"); extra.push_back("__TI_decompress_none"); }
    for (;;) {
        bool took = false;
        for (size_t a = 0; a < libs.size(); a++) {
            Archive &ar = libs[a];
            /*  the members in archive order, each with the names the index gives it */
            std::map<u32, std::vector<std::string> > members;
            for (size_t k = 0; k < ar.index.size(); k++) members[ar.index[k].second].push_back(ar.index[k].first);
            for (std::map<u32, std::vector<std::string> >::iterator m = members.begin(); m != members.end(); ++m) {
                if (ar.taken.count(m->first)) continue;
                for (; scanned < mods.size(); scanned++)
                    for (size_t k = 0; k < mods[scanned].syms.size(); k++) {
                        const Sym &y = mods[scanned].syms[k];
                        if (y.shndx == SHN_UNDEF && !y.name.empty() && (y.info >> 4) == STB_GLOBAL) undef.insert(y.name);
                    }
                bool wanted = false;
                for (size_t k = 0; k < m->second.size() && !wanted; k++) {
                    const std::string &n = m->second[k];
                    if (defined.find(n) != defined.end()) continue;
                    if (undef.count(n) || std::find(extra.begin(), extra.end(), n) != extra.end()) wanted = true;
                    /*  1.13: assembly of COFF's days asks for `_printf`, the runtime defines `printf` (match_coff_names) */
                    else if (undef.count("_" + n) && defined.find("_" + n) == defined.end()) wanted = true;
                }
                if (!wanted) continue;
                Module md;
                if (!ar.member(m->first, md, err)) return false;
                md.lib = ar.shown;
                ar.taken.insert(m->first);
                mods.push_back(md);
                if (!take_module((int)mods.size() - 1)) return false;
                took = true;
            }
        }
        if (!took) break;
    }
    add_linker_symbols();
    match_coff_names();
    return true;
}

/*  1.13: **TI COFF's leading underscore, matched.** Under TI's COFF ABI (CCS 3.x, cl6x before 8.0) the C name
 *  `counter` is `_counter` in assembly, so hand-written assembly of those days defines `_counter` and calls
 *  `_printf`. Under EABI, which lnk6x links, C's name is `counter`, and the link stopped on "unresolved symbols:
 *  counter". TI's own cl6x 8.2.2, 8.3.13 and 8.5.0 stop there too (COFF ABI support ended with 8.0), and TI's
 *  migration notes have the assembly changed; GRIDE takes it as it is (the user, 2026-12-18).
 *  Only a strong reference that nothing defines is matched, once every input and the runtime's members are read,
 *  so a real definition always wins: `counter` takes the definition of `_counter`, and `_name` that of `name`.
 *  A name of two leading underscores is the toolchain's own (__c6xabi_divi, __TI_STACK_END) and is not touched
 *  either way. The matches are said (main.cpp: one note for all of them since 1.17, each one in the map), so it is
 *  never silent.
 *  **C's `name` takes `_name` only from an object on the command line**, the program's own assembly: the runtime
 *  keeps its private objects under a leading underscore (_lock.obj's `_lock`, defs.obj's `_ftable`), and a C name
 *  that is simply missing was bound to them where TI stops with "unresolved symbols remain" (the review of
 *  2026-12-21, z6). Assembly's `_printf` still takes the runtime's `printf`. */
void Link::match_coff_names()
{
    std::set<std::string> asked;
    for (size_t mi = 0; mi < mods.size(); mi++)
        for (size_t k = 0; k < mods[mi].syms.size(); k++) {
            const Sym &y = mods[mi].syms[k];
            if (y.shndx == SHN_UNDEF && !y.name.empty() && (y.info >> 4) == STB_GLOBAL) asked.insert(y.name);
        }
    for (std::set<std::string>::const_iterator a = asked.begin(); a != asked.end(); ++a) {
        const std::string &n = *a;
        if (defined.find(n) != defined.end() || n.compare(0, 2, "__") == 0) continue;
        std::string twin;
        if (n[0] == '_' && n.size() > 1) twin = n.substr(1);       /* assembly's `_printf`, C's `printf` */
        else twin = "_" + n;                                         /* C's `counter`, assembly's `_counter` */
        if (twin.compare(0, 2, "__") == 0) continue;
        std::map<std::string, std::pair<int, int> >::const_iterator d = defined.find(twin);
        if (d == defined.end()) continue;
        if (n[0] != '_' && (size_t)d->second.first >= cmdMods) continue;
        defined[n] = d->second;
        CoffMatch cm; cm.name = n; cm.twin = twin; cm.mod = d->second.first;
        coff_matches.push_back(cm);
    }
}

/*  The names lnk6x defines itself. It defines each one only when something asks for it - a
 *  link with no runtime has none of them, and q09's map lists only the six it invents whatever
 *  happens - and it writes them against an output section rather than as absolutes, except the
 *  three that are sizes. All of this is read off q07's image and map (the review's N5).
 *
 *  __TI_INITARRAY_Base and _Limit bracket .init_array, the constructors _c_int00 runs before
 *  main. They are defined only where an object brings an .init_array: q07 has none and lnk6x
 *  leaves them weak undefined there, where a C++ static constructor gets them (cbs, 03-10).
 */
void Link::add_linker_symbols()
{
    static const struct { const char *name; const char *sec; int which; } table[] = {
        { "__TI_STACK_END",           ".stack",         1 },   /* the end of the section */
        { "__TI_STACK_SIZE",          "",               2 },   /* --stack_size, absolute */
        { "__TI_SYSMEM_SIZE",         "",               3 },   /* --heap_size, absolute */
        { "__TI_UNWIND_TABLE_START",  ".c6xabi.exidx",  0 },
        { "__TI_UNWIND_TABLE_END",    ".c6xabi.exidx",  1 },
        { "__TI_INITARRAY_Base",      ".init_array",    0 },
        { "__TI_INITARRAY_Limit",     ".init_array",    1 },
        { "__TI_CINIT_Base",          ".cinit",         0 },
        { "__TI_CINIT_Limit",         ".cinit",         1 },
        { "__TI_Handler_Table_Base",  ".cinit",         0 },
        { "__TI_Handler_Table_Limit", ".cinit",         1 },
        { "__TI_STATIC_BASE",         ".bss",           0 },   /* last: lnk6x writes it last */
        { 0, 0, 0 }
    };
    /*  The six lnk6x invents whether or not anything wants them: they are absolute and
     *  0xFFFFFFFF, image.cpp writes them at the head of the globals, and they are registered
     *  here as well so that a runtime's reference to `__binit__` resolves. */
    static const char *const always[] = {
        "binit", "__binit__", "__c_args__",
        "__TI_pprof_out_hndl", "__TI_prof_data_start", "__TI_prof_data_size", 0
    };
    std::map<std::string, bool> wanted;
    wanted["__TI_STATIC_BASE"] = true;      /* this one is in every image the bed has */
    for (size_t mi = 0; mi < mods.size(); mi++)
        for (size_t k = 0; k < mods[mi].syms.size(); k++) {
            const Sym &y = mods[mi].syms[k];
            if (y.shndx == SHN_UNDEF && !y.name.empty() && defined.find(y.name) == defined.end())
                wanted[y.name] = true;
        }
    bool init_array = false;
    for (size_t mi = 0; mi < mods.size() && !init_array; mi++)
        for (size_t si = 0; si < mods[mi].secs.size() && !init_array; si++)
            if (base_section(mods[mi].secs[si].name) == ".init_array" && mods[mi].secs[si].size) init_array = true;
    if (!init_array) wanted["__TI_INITARRAY_Base"] = wanted["__TI_INITARRAY_Limit"] = false;
    /*  **The .cinit table's four names are defined by the model, not by who asks**: under --rom_model
     *  lnk6x defines them whether or not anything names them (q05's map), and under --ram_model it
     *  defines none of them, leaving the runtime's weak references undefined (q30-initarray-ram's map:
     *  UNDEFED) - which a relocation reads as 0, as it read the 0 LNK6x gave them before. */
    {
        static const char *const ct[] = { "__TI_CINIT_Base", "__TI_CINIT_Limit", "__TI_Handler_Table_Base", "__TI_Handler_Table_Limit", 0 };
        for (int i = 0; ct[i]; i++) wanted[ct[i]] = opt.rom_model;
    }
    /*  __TI_STACK_SIZE wherever there is a stack - an input .stack (boot.obj's) - asked for or not (q07). */
    for (size_t mi = 0; mi < mods.size(); mi++)
        for (size_t si = 0; si < mods[mi].secs.size(); si++)
            if (base_section(mods[mi].secs[si].name) == ".stack") wanted["__TI_STACK_SIZE"] = true;

    /*  COMMON: a symbol with no section and a size, which is what `st_shndx` 0xFFF2 means.
     *  The runtime has four - parmbuf, __TI_tmpnams, _ZSt16__dummy_typeinfo, __dso_handle -
     *  and sym_addr used to refuse them as "names no section". The largest size wins, the
     *  alignment is the symbol's value, and they are allocated together in .bss (N7). Where
     *  lnk6x puts that run inside .bss is not something the bed shows. */
    std::map<std::string, std::pair<u32, u32> > common;      /* name -> size, alignment */
    std::map<std::string, bool> common_near;                 /* the C6000's small COMMON: near data, .bss */
    for (size_t mi = 0; mi < mods.size(); mi++)
        for (size_t k = 0; k < mods[mi].syms.size(); k++) {
            const Sym &y = mods[mi].syms[k];
            if (!is_common(y.shndx) || y.name.empty()) continue;
            /*  **A real definition takes precedence, and COMMON is not one.** in_image
             *  counts SHN_COMMON as a definition, so take_module has already put every
             *  one of these in `defined` - skipping on that alone left the runtime's
             *  parmbuf with no storage, and sym_addr then refused it as "names no
             *  section". Only a definition that has a section wins here. */
            std::map<std::string, std::pair<int, int> >::const_iterator d =
                defined.find(y.name);
            if (d != defined.end() &&
                !is_common(mods[d->second.first].syms[d->second.second].shndx))
                continue;
            if (!common_owner.count(y.name)) common_owner[y.name] = (int)mi;
            std::map<std::string, std::pair<u32, u32> >::iterator it = common.find(y.name);
            u32 al = common_align(y.shndx, y.value);
            if (it == common.end()) { common[y.name] = std::make_pair(y.size, al); common_near[y.name] = (y.shndx != SHN_COMMON); }
            else {
                if (y.size > it->second.first)  it->second.first = y.size;
                if (al > it->second.second) it->second.second = al;
            }
        }

    Module m;
    m.name = "<linker>";
    m.file_sym = -1;
    m.syms.push_back(Sym());                /* the null symbol every module's table starts with */
    {
        InSec null_sec;
        null_sec.name = ""; null_sec.type = SHT_NULL; null_sec.flags = 0; null_sec.size = 0;
        null_sec.align = 1; null_sec.entsize = 0; null_sec.module = -1; null_sec.index = 0;
        null_sec.live = false; null_sec.dropped = false;
        null_sec.out = -1; null_sec.addr = 0; null_sec.load = 0;
        m.secs.push_back(null_sec);
        /*  **Each COMMON name is a section of its own** - lnk6x's `(.common:name)` in its map - in .far,
         *  or in .bss for the C6000's small COMMON: laid among that section's other contributions by
         *  size like any of them (m1-plain: __TI_tmpnams 0x140, big 0x100, zeroed 0x40, the object's
         *  .far:buf 0x20, parmbuf 8), and kept only where something refers to it - typeinfo_.obj's
         *  _ZSt16__dummy_typeinfo is in no image of lnk6x's. They were one .bss of them all. */
        InSec bss;
        bss.name = ".bss"; bss.type = SHT_NOBITS; bss.flags = SHF_ALLOC | SHF_WRITE;
        bss.size = 0; bss.align = 1; bss.entsize = 0; bss.module = -1; bss.index = 1;
        bss.live = false; bss.dropped = false;
        bss.out = -1; bss.addr = 0; bss.load = 0;
        m.secs.push_back(bss);                   /* index 1, empty: .args keeps index 2 */
        /*  --args=N: lnk6x lays a PROGBITS .args of N zero bytes, writable, aligned 4, with
         *  __c_args__ at its start for the loader to fill (iop.map, 7.4.4); without the option
         *  __c_args__ stays the absolute -1 args_main.c reads as "no arguments". */
        if (cmd.args_size > 0) {
            InSec args = bss;
            args.name = ".args"; args.type = SHT_PROGBITS; args.size = cmd.args_size;
            args.align = 4; args.index = 2; args.data.assign(cmd.args_size, 0);
            Sym y;
            y.name = "__c_args__"; y.value = 0; y.size = 0;
            y.info = (u8)((STB_GLOBAL << 4) | STT_NOTYPE); y.other = 2; y.shndx = 2;
            m.syms.push_back(y);
            m.secs.push_back(args);
        }
        for (std::map<std::string, std::pair<u32, u32> >::iterator it = common.begin(); it != common.end(); ++it) {
            InSec cs = bss;
            cs.name = std::string(common_near[it->first] ? ".bss" : ".far") + ":.common:" + it->first;
            cs.size = it->second.first; cs.align = it->second.second ? it->second.second : 1;
            cs.index = (int)m.secs.size();
            Sym y;
            y.name = it->first; y.value = 0; y.size = it->second.first;
            y.info = (u8)((STB_GLOBAL << 4) | STT_OBJECT); y.other = 2; y.shndx = (u16)cs.index;
            m.syms.push_back(y);
            m.secs.push_back(cs);
        }
    }
    for (int i = 0; always[i]; i++) {
        if (defined.find(always[i]) != defined.end()) continue;   /* an object got there first */
        if (cmd.args_size > 0 && !strcmp(always[i], "__c_args__")) continue;
        Sym y;
        y.name = always[i]; y.value = 0xFFFFFFFFu;
        y.info = (u8)((STB_GLOBAL << 4) | STT_NOTYPE); y.other = 2; y.shndx = SHN_ABS;
        m.syms.push_back(y);
    }
    for (int i = 0; table[i].name; i++) {
        if (opt.verbose)
            fprintf(stderr, "linker symbol %s: wanted=%d defined=%d\n", table[i].name,
                    (int)wanted[table[i].name],
                    (int)(defined.find(table[i].name) != defined.end()));
        if (!wanted[table[i].name]) continue;
        Sym y;
        y.name = table[i].name;
        y.info = (u8)((STB_GLOBAL << 4) | STT_NOTYPE);
        y.other = 2;
        y.shndx = SHN_ABS;              /* an address while it is resolved; see lnk_out */
        y.lnk_out = -1;
        m.syms.push_back(y);
    }
    /*  table(BINIT) anywhere in the file: lnk6x names the table __TI_table_binit as well as binit and
     *  __binit__ (q40-binit). place_binit gives the three its address; with no records they stay -1. */
    bool any_binit = false;
    for (size_t i = 0; i < cmd.secs.size(); i++) any_binit = any_binit || cmd.secs[i].binit;
    if (any_binit && defined.find("__TI_table_binit") == defined.end()) {
        Sym y;
        y.name = "__TI_table_binit"; y.value = 0xFFFFFFFFu;
        y.info = (u8)((STB_GLOBAL << 4) | STT_NOTYPE); y.other = 2; y.shndx = SHN_ABS;
        y.lnk_out = -1;
        m.syms.push_back(y);
    }
    /*  1.16: table(name) - the table is `name` and __TI_table_name, as lnk6x names it (lr1: mytab, __TI_table_mytab) */
    {
        std::vector<std::string> tabs;
        for (size_t i = 0; i < cmd.secs.size(); i++)
            for (size_t t = 0; t < cmd.secs[i].tables.size(); t++)
                if (std::find(tabs.begin(), tabs.end(), cmd.secs[i].tables[t]) == tabs.end()) tabs.push_back(cmd.secs[i].tables[t]);
        for (size_t t = 0; t < tabs.size(); t++) {
            const std::string names[2] = { tabs[t], "__TI_table_" + tabs[t] };
            for (int k = 0; k < 2; k++) {
                if (defined.find(names[k]) != defined.end()) continue;
                Sym y;
                y.name = names[k]; y.value = 0xFFFFFFFFu;
                y.info = (u8)((STB_GLOBAL << 4) | STT_NOTYPE); y.other = 2; y.shndx = SHN_ABS;
                y.lnk_out = -1;
                m.syms.push_back(y);
            }
        }
    }
    /*  2026-12-18: the command file's `sym = expr;` and `sym = .;`. Each wins over an object's own
     *  definition of the name, as TI's linker has it (main = 0x100 in a command file is main, and
     *  8.2.2 says nothing; 7.4.4 warns). */
    for (size_t k = 0; k < cmd.assigns.size(); k++) {
        const Cmd::Assign &as = cmd.assigns[k];
        bool mine = false;
        for (size_t j = 0; j < m.syms.size() && !mine; j++) if (m.syms[j].name == as.name) { m.syms[j].value = as.value; mine = true; }
        if (mine) continue;
        defined.erase(as.name);
        Sym y;
        y.name = as.name; y.value = as.value;
        y.info = (u8)((STB_GLOBAL << 4) | STT_NOTYPE); y.other = 2; y.shndx = SHN_ABS;
        y.lnk_out = -1;
        m.syms.push_back(y);
    }
    mods.push_back(m);
    lnk_mod = (int)mods.size() - 1;
    /*  **Its result is checked.** It was not, and a `return false` inside it - which is
     *  how it reports a redefinition - stopped it partway through this module's symbols
     *  and left the rest unrecorded, with no message at all. */
    /*  A redefinition here would be the linker's own name against an object's, which
     *  the `always` and `wanted` guards above already rule out - but if it ever happens
     *  it is reported, not swallowed: the ignored result left every symbol after the
     *  first collision unrecorded, and said nothing. */
    if (!take_module(lnk_mod)) fprintf(stderr, "lnk6x: %s\n", err.c_str());
}

/*  Their values, once the sections have addresses. `.stack` and `.sysmem` are the linker's
 *  own too: q07's are 0x4000 and 0x1000, which are --stack_size and --heap_size, and no input
 *  section contributes to either. A link that asks for neither leaves both at zero, which is
 *  what q01 through q14 show (the review's N10). */
void Link::set_linker_symbols()
{
    if (lnk_mod < 0) return;
    Module &m = mods[lnk_mod];
    for (size_t k = 0; k < m.syms.size(); k++) {
        Sym &y = m.syms[k];
        /*  2026-12-18: a name the command file assigned. An absolute keeps its value; `sym = .;` is the
         *  start or the end of its output section, written against it. */
        {
            const Cmd::Assign *as = 0;
            for (size_t j = 0; j < cmd.assigns.size(); j++) if (cmd.assigns[j].name == y.name) as = &cmd.assigns[j];
            if (as) {
                /*  1.16: START(), END(), SIZE(), LOAD_START() and the rest, of a section or of a GROUP, and
                 *  `sym = .` between two items. A section's start and end are written against it and its size
                 *  absolute; a GROUP's are all absolute (g3, lr2). */
                if (as->where >= 0) {
                    std::vector<int> os, real;
                    if (as->group >= 0) os = cmd.groups[as->group].members;
                    else { const int oi = out_index(as->sec); if (oi >= 0) os.push_back(oi); }
                    for (size_t j = 0; j < os.size(); j++) {
                        if (!outs[os[j]].is_shell) { real.push_back(os[j]); continue; }
                        for (size_t q = 0; q < outs[os[j]].pieces.size(); q++)
                            if (!outs[outs[os[j]].pieces[q]].hidden) real.push_back(outs[os[j]].pieces[q]);
                    }
                    u32 lo = 0, hi = 0, llo = 0, lhi = 0;
                    for (size_t j = 0; j < real.size(); j++) {
                        const OutSec &x = outs[real[j]];
                        const u32 la = x.loadaddr ? x.loadaddr : x.addr;
                        if (!j || x.addr < lo) lo = x.addr;
                        if (!j || x.addr + x.size > hi) hi = x.addr + x.size;
                        if (!j || la < llo) llo = la;
                        if (!j || la + x.size > lhi) lhi = la + x.size;
                    }
                    if (!real.empty()) {
                        y.value = as->where == 0 ? lo : as->where == 1 ? hi : as->where == 2 ? hi - lo :
                                  as->where == 3 ? llo : as->where == 4 ? lhi : as->value;
                        y.lnk_out = (as->group >= 0 || as->where == 2) ? -1 : real[0];
                    }
                }
                continue;
            }
        }
        if (y.name == "__TI_STACK_SIZE")  { y.value = cmd.stack_size; continue; }
        if (y.name == "__TI_SYSMEM_SIZE") { y.value = cmd.heap_size;  continue; }
        if (y.name == "__TI_STATIC_BASE") {
            int b = out_index(".bss");
            y.value = static_base;
            y.lnk_out = b;                  /* .bss when there is one, absolute otherwise */
            continue;
        }
        std::string sec = ".cinit";
        int end = 1;
        if (y.name == "__TI_STACK_END")                 sec = ".stack";
        else if (y.name.compare(0, 17, "__TI_UNWIND_TABLE") == 0) sec = ".c6xabi.exidx";
        else if (y.name.compare(0, 15, "__TI_INITARRAY_") == 0) sec = ".init_array";
        /*  **Only the .cinit table's own names default to .cinit.** The rest - binit and
         *  __binit__ among them - keep the value add_linker_symbols gave them: 0xFFFFFFFF,
         *  which _auto_init_elf reads as "no boot copy table". Moved to .cinit's end, it
         *  called copy_in on whatever lay there, and hello never reached main. */
        else if (y.name != "__TI_CINIT_Base" && y.name != "__TI_CINIT_Limit" &&
                 y.name != "__TI_Handler_Table_Base" && y.name != "__TI_Handler_Table_Limit") continue;
        if (y.name == "__TI_UNWIND_TABLE_START" || y.name == "__TI_CINIT_Base" ||
            y.name == "__TI_Handler_Table_Base" || y.name == "__TI_INITARRAY_Base") end = 0;
        int oi = out_index(sec);
        if (oi < 0) continue;
        y.value = outs[oi].addr + (end ? outs[oi].size : 0);
        y.lnk_out = oi;
        /*  **The .cinit table's names point inside it, and must before fix_up runs.** They
         *  were given .cinit's start and end here and corrected only by place_cinit, after
         *  relocation - so _auto_init_elf was patched with the start of .cinit for both
         *  bases and read the compressed image as its record table. */
        if (sec == ".cinit" && cinit_in >= 0) {
            u32 base = all[cinit_in]->addr;
            if (y.name == "__TI_Handler_Table_Base")       y.value = base + cinit_table_off;
            else if (y.name == "__TI_Handler_Table_Limit") y.value = base + cinit_table_off + 4 * (u32)cinit_handlers.size();
            else if (y.name == "__TI_CINIT_Base")          y.value = base + cinit_recs_off;
            else if (y.name == "__TI_CINIT_Limit")         y.value = base + cinit_recs_off + 8 * (u32)cinit_recs.size();
        }
    }
}

/* ------------------------------------------------- unused section elimination */

static bool file_matches(const InItem &it, const Module &m);

bool Link::eliminate()
{
    std::map<std::string, std::pair<int, int> >::iterator e = defined.find(opt.entry);
    if (e == defined.end()) { err = "entry point not found: " + opt.entry; return false; }

    std::vector<std::pair<int, int> > &work = pending;   /* module, section */
    work.clear();
    Module &em = mods[e->second.first];
    Sym &es = em.syms[e->second.second];
    if (es.shndx >= em.secs.size()) { err = opt.entry + ": defined in no section"; return false; }
    em.secs[es.shndx].live = true;
    work.push_back(std::make_pair(e->second.first, (int)es.shndx));

    /*  The decompressors are roots of their own under --rom_model: the handler table the
     *  linker writes is the only thing that reaches them, and elimination cannot see it. */
    if (opt.rom_model) {
        /*  1.16: --cinit_compression=lzss asks for its own, which nothing in the program names: taken from
         *  the run-time library here, and the link refused where that has none. */
        if (opt.cinit_compression == 2 && defined.find("__TI_decompress_lzss") == defined.end() &&
            (!pull_symbol("__TI_decompress_lzss") || defined.find("__TI_decompress_lzss") == defined.end())) {
            if (err.empty()) err = "--cinit_compression=lzss: no object or library of this link has __TI_decompress_lzss, "
                                   "which unpacks .cinit at startup";
            return false;
        }
        static const char *const kHandlers[] = { "__TI_decompress_rle24", "__TI_decompress_lzss",
                                                 "__TI_decompress_none", 0 };
        for (int h = 0; kHandlers[h]; h++) {
            /*  each where the table will name it: rle24 is not in an image of --cinit_compression=off or lzss (cz) */
            if ((h == 0 && opt.cinit_compression != 0) || (h == 1 && opt.cinit_compression != 2)) continue;
            std::map<std::string, std::pair<int, int> >::iterator d = defined.find(kHandlers[h]);
            if (d == defined.end()) continue;
            Module &hm = mods[d->second.first];
            u16 hx = hm.syms[d->second.second].shndx;
            if (hx == 0 || hx >= hm.secs.size() || hm.secs[hx].live) continue;
            hm.secs[hx].live = true;
            work.push_back(std::make_pair(d->second.first, (int)hx));
        }
    }

    /*  1.16: --retain=sym keeps the section that defines the name (wildcards * and ?), --retain='file(section)'
     *  the sections it names - `*(.intvecs)`, `rts.lib<boot.obj>(.text)` - as #pragma RETAIN does in the source. */
    for (size_t r = 0; r < opt.retain.size(); r++) {
        std::string spec = opt.retain[r];
        if (spec.size() > 1 && (spec[0] == '\'' || spec[0] == '"') && spec[spec.size() - 1] == spec[0]) spec = spec.substr(1, spec.size() - 2);
        const size_t par = spec.find('(');
        bool any = false;
        if (par != std::string::npos && spec[spec.size() - 1] == ')') {
            InItem it;
            it.file = spec.substr(0, par);
            const size_t lt = it.file.find('<');
            if (lt != std::string::npos && it.file[it.file.size() - 1] == '>') {
                std::string ms = it.file.substr(lt + 1, it.file.size() - lt - 2);
                it.file.erase(lt); it.has_members = true;
                for (size_t b = 0; b < ms.size(); ) {
                    size_t e2 = ms.find_first_of(" ,", b);
                    if (e2 == std::string::npos) e2 = ms.size();
                    if (e2 > b) it.members.push_back(ms.substr(b, e2 - b));
                    b = e2 + 1;
                }
            }
            if (it.file.empty()) it.file = "*";
            std::string ss = spec.substr(par + 1, spec.size() - par - 2);
            for (size_t b = 0; b < ss.size(); ) {
                size_t e2 = ss.find_first_of(" ,", b);
                if (e2 == std::string::npos) e2 = ss.size();
                if (e2 > b) it.secs.push_back(ss.substr(b, e2 - b));
                b = e2 + 1;
            }
            for (size_t mi = 0; mi < mods.size(); mi++) {
                if (!file_matches(it, mods[mi])) continue;
                for (size_t si = 1; si < mods[mi].secs.size(); si++) {
                    InSec &x = mods[mi].secs[si];
                    if (!(x.flags & SHF_ALLOC) || x.dropped) continue;
                    for (size_t q = 0; q < it.secs.size(); q++)
                        if (pattern_matches(it.secs[q], x.name)) { x.retain = true; any = true; break; }
                }
            }
        } else {
            if (spec.find_first_of("*?") == std::string::npos && defined.find(spec) == defined.end()) pull_symbol(spec);
            for (std::map<std::string, std::pair<int, int> >::iterator d = defined.begin(); d != defined.end(); ++d) {
                if (d->first != spec && !(spec.find_first_of("*?") != std::string::npos && pattern_matches(spec, d->first))) continue;
                Module &rm = mods[d->second.first];
                const u16 rx = rm.syms[d->second.second].shndx;
                if (rx == 0 || rx >= rm.secs.size()) continue;
                rm.secs[rx].retain = true; any = true;
            }
        }
        if (!any) fprintf(stderr, "lnk6x: warning: --retain=%s names nothing of this link\n", opt.retain[r].c_str());
    }
    /*  1.16: --unused_section_elimination=off - every section of every object read is in the image */
    if (opt.keep_unused)
        for (size_t mi = 0; mi < mods.size(); mi++)
            for (size_t si = 1; si < mods[mi].secs.size(); si++) {
                InSec &x = mods[mi].secs[si];
                if (x.live || x.dropped || !(x.flags & SHF_ALLOC)) continue;
                x.live = true;
                work.push_back(std::make_pair((int)mi, (int)si));
            }

    /*  **.init_array is a root**: nothing names a constructor's entry but the startup's walk
     *  between __TI_INITARRAY_Base and _Limit, which elimination cannot see. lnk6x keeps it -
     *  the section of that exact name: a `.init_array:late` subsection is dropped by both
     *  linkers like any other section nothing names (q36). */
    for (size_t mi = 0; mi < mods.size(); mi++)
        for (size_t si = 0; si < mods[mi].secs.size(); si++) {
            InSec &x = mods[mi].secs[si];
            /*  and .stack and .sysmem: lnk6x keeps every input of those two, and the names in them -
             *  boot.obj's `_stack` is in its map though nothing refers to it (q07) */
            const std::string bx = base_section(x.name);
            /*  and a section marked TI_SHF_RETAIN - by `.retain` or #pragma RETAIN, not by its name: an input
             *  .text:keep1:retain with no flag is dropped by lnk6x like any other (q44-retain) */
            if (x.live || x.dropped || (x.name != ".init_array" && bx != ".stack" && bx != ".sysmem" && !x.retain)) continue;
            x.live = true;
            work.push_back(std::make_pair((int)mi, (int)si));
        }

    /*  **An unwind index entry lives as long as the code it describes.** `.c6xabi.exidx`
     *  is SHF_LINK_ORDER with sh_link naming its function's section; nothing refers to it,
     *  so following references alone drops every one - and with them the personality
     *  routine they name and the whole unwinder behind it, which is what lnk6x keeps. */
    for (;;) {
        while (!work.empty()) {
            std::pair<int, int> at = work.back(); work.pop_back();
            if (!follow(at)) return false;
        }
        for (size_t mi = 0; mi < mods.size(); mi++) {
            std::vector<InSec> &ss = mods[mi].secs;
            for (size_t si = 0; si < ss.size(); si++) {
                InSec &x = ss[si];
                if (x.live || x.dropped || x.name.compare(0, 13, ".c6xabi.exidx") != 0) continue;
                if (x.link == 0 || x.link >= ss.size() || !ss[x.link].live) continue;
                x.live = true;
                work.push_back(std::make_pair((int)mi, (int)si));
            }
        }
        if (work.empty()) {
            /*  **__TI_zero_init is a root only under 7.4.4, and only when something will be
             *  zero-filled**: a live, uninitialised .bss or .far piece under --rom_model. 7.4.4
             *  zeroes one with the handler and an 8-byte record (hello's .far, q31-q33-744);
             *  8.2.2 never pulls the handler and writes an rle image of zeros instead (q31-q33,
             *  ti74's isort and sieve) - which is what q30's first version met (docs/known.md). */
            /*  1.16: and under --cinit_compression=off or lzss, where 8.2.2 writes the records too (cz) */
            if (opt.rom_model && (opt.cgt744 || opt.cinit_compression) && opt.zero_init && !zero_root) {
                bool need = false;
                for (size_t mi = 0; mi < mods.size() && !need; mi++)
                    for (size_t si = 0; si < mods[mi].secs.size() && !need; si++) {
                        const InSec &x = mods[mi].secs[si];
                        if (x.live && x.type == SHT_NOBITS && x.size && (x.flags & SHF_WRITE) &&
                            zero_filled_section(x.name)) need = true;
                    }
                if (need && defined.find("__TI_zero_init") == defined.end() && !pull_symbol("__TI_zero_init"))
                    return false;
                std::map<std::string, std::pair<int, int> >::iterator d = defined.find("__TI_zero_init");
                if (need && d != defined.end()) {
                    zero_root = true;
                    Module &hm = mods[d->second.first];
                    u16 hx = hm.syms[d->second.second].shndx;
                    if (hx && hx < hm.secs.size() && !hm.secs[hx].live) {
                        hm.secs[hx].live = true;
                        work.push_back(std::make_pair(d->second.first, (int)hx));
                        continue;
                    }
                }
            }
            break;
        }
    }
    if (!unresolved.empty()) { err = unresolved_report(); return false; }
    return true;
}

/*  1.9: **the unresolved names, all of them, each with what refers to it and what the link knows of it.**
 *  The hints are only what the objects show:
 *    - a C++ name (_Z...) whose plain name some object defines as C: the referring file was compiled as
 *      C++ and the defining one as C, or the other way about - a mixed project compiles its .c files as
 *      C++ (compile 1.12), so the header wants extern "C";
 *    - a C name that some object defines only as C++: the same, from the other side;
 *    - the same name defined as C++ with other parameter types: the declaration and the definition differ;
 *    - __c6xabi_...: a helper TI's compilers call (SPRAB89A 8), which RTS6x does not have;
 *    - _name where name is defined: TI COFF's leading underscore, in an object of COFF's days. */
std::string Link::unresolved_report() const
{
    /*  1.10: the first line names them - it is the one line an IDE's error list shows, and "unresolved symbol:" alone
     *  left the user to open the output to learn which (Black, a CCS project's libraries not linked, 2026-12-16). */
    std::string r = unresolved.size() == 1 ? "unresolved symbol: " : std::to_string(unresolved.size()) + " unresolved symbols: ";
    {
        size_t k = 0;
        for (std::map<std::string, std::vector<std::string> >::const_iterator u = unresolved.begin(); u != unresolved.end() && k < 6; ++u, ++k)
            r += (k ? ", " : "") + demangle(u->first);
        if (unresolved.size() > 6) r += " and " + std::to_string(unresolved.size() - 6) + " more";
    }
    for (std::map<std::string, std::vector<std::string> >::const_iterator u = unresolved.begin(); u != unresolved.end(); ++u) {
        const std::string &n = u->first;
        const std::string shown = demangle(n);
        r += "\n  " + shown;
        if (shown != n) r += "  [" + n + "]";
        r += "\n      referred to by ";
        for (size_t k = 0; k < u->second.size() && k < 4; k++) r += (k ? ", " : "") + u->second[k];
        if (u->second.size() > 4) r += " and " + std::to_string(u->second.size() - 4) + " more";
        const std::string base = base_name(n);
        std::string hint;
        if (n.compare(0, 2, "_Z") == 0) {
            std::map<std::string, std::pair<int, int> >::const_iterator c = defined.find(base);
            if (c != defined.end())
                hint = "defined with C linkage - '" + base + "' - in " + mods[c->second.first].name + ", and asked for here by its C++ "
                       "name: this file was compiled as C++ (a mixed project compiles .c as C++) without extern \"C\" on the "
                       "declaration; give it extern \"C\" in the header both include";
            else
                for (std::map<std::string, std::pair<int, int> >::const_iterator d = defined.begin(); d != defined.end(); ++d)
                    if (d->first.compare(0, 2, "_Z") == 0 && base_name(d->first) == base) {
                        hint = "defined as " + demangle(d->first) + " in " + mods[d->second.first].name +
                               " - the declaration and the definition differ in their parameters or scope";
                        break;
                    }
        } else if (n.compare(0, 9, "__c6xabi_") == 0) {
            hint = "a helper TI's compilers call (SPRAB89A 8) that RTS6x does not have - say which compiler and options made it";
        } else {
            for (std::map<std::string, std::pair<int, int> >::const_iterator d = defined.begin(); d != defined.end(); ++d)
                if (d->first.compare(0, 2, "_Z") == 0 && base_name(d->first) == n) {
                    hint = "defined with C++ linkage - " + demangle(d->first) + " - in " + mods[d->second.first].name + ", and asked "
                           "for here by its C name: the definition was compiled as C++ (a mixed project compiles .c as C++) without "
                           "extern \"C\"; give its declaration extern \"C\" in the header both include";
                    break;
                }
            if (hint.empty() && n.size() > 1 && n[0] == '_' && defined.count(n.substr(1)))
                hint = "'" + n.substr(1) + "' is defined: the leading underscore is TI COFF's, from an object or library of "
                       "COFF's days - rebuild it with --abi=eabi";
        }
        if (!hint.empty()) r += "\n      " + hint;
    }
    return r;
}

/*  The archive member that defines one name, taken as read_inputs takes members - for the
 *  one handler that is only wanted once elimination has seen what it would zero. */
bool Link::pull_symbol(const std::string &name)
{
    for (size_t a = 0; a < libs.size(); a++) {
        Archive &ar = libs[a];
        const u32 *hit = ar.find(name);
        if (!hit) continue;
        if (ar.taken.count(*hit)) return true;
        Module m;
        if (!ar.member(*hit, m, err)) return false;
        m.lib = ar.shown;
        ar.taken.insert(*hit);
        mods.push_back(m);
        return take_module((int)mods.size() - 1);
    }
    return true;
}

/*  One kept section's references, each target made live and queued. */
bool Link::follow(std::pair<int, int> at)
{
    std::vector<std::pair<int, int> > &work = pending;
    {
        InSec &c = mods[at.first].secs[at.second];
        for (size_t r = 0; r < c.relocs.size(); r++) {
            const Rel &rl = c.relocs[r];
            if (rl.sym >= mods[at.first].syms.size()) { err = c.name + ": a relocation names no symbol"; return false; }
            const Sym &y = mods[at.first].syms[rl.sym];
            int tm = at.first, ts = (int)rl.sym; u16 tx = y.shndx;
            /*  A name that is not the object's own goes through the table of definitions,
             *  even when this object defines it too: q14's weak `wk` is defined in the
             *  referring object and lnk6x still reaches the strong one in the other. */
            if ((y.info >> 4) != STB_LOCAL && !y.name.empty()) {
                std::map<std::string, std::pair<int, int> >::iterator d = defined.find(y.name);
                if (d != defined.end()) {
                    tm = d->second.first; ts = d->second.second;
                    resolve_alias(tm, ts);
                    tx = mods[tm].syms[ts].shndx;
                } else if (y.shndx == SHN_UNDEF) {
                    /*  An undefined weak reference is not an error: it is zero, and it pulls
                     *  nothing in with it (q14 - lnk6x keeps it as UNDEF WEAK). */
                    if ((y.info >> 4) == STB_WEAK) continue;
                    std::vector<std::string> &by = unresolved[y.name];     /* 1.9: said with the rest, after */
                    if (std::find(by.begin(), by.end(), mods[at.first].name) == by.end()) by.push_back(mods[at.first].name);
                    continue;
                }
            } else if (y.shndx == SHN_UNDEF) {
                std::vector<std::string> &by = unresolved[y.name];
                if (std::find(by.begin(), by.end(), mods[at.first].name) == by.end()) by.push_back(mods[at.first].name);
                continue;
            }
            if (tx == SHN_ABS || tx == SHN_UNDEF || tx >= mods[tm].secs.size()) continue;
            InSec &t = mods[tm].secs[tx];
            if (t.live || t.dropped) continue;
            t.live = true;
            work.push_back(std::make_pair(tm, (int)tx));
        }
    }
    return true;
}

/* --------------------------------------------------------- output sections */

int Link::out_index(const std::string &name) const
{
    if (out_by_name_n != outs.size()) {
        for (size_t i = out_by_name_n; i < outs.size(); i++) out_by_name.emplace(outs[i].name, (int)i);
        out_by_name_n = outs.size();
    }
    std::unordered_map<std::string, int>::const_iterator i = out_by_name.find(name);
    return i == out_by_name.end() ? -1 : i->second;
}

static bool has_dots(const SecSpec *sp);

/*  1.16: a file spec against an input's object. `*` is every file. An object of the command line is
 *  matched by its own name, a library's member by the library's - `rts6740_elf.lib(.text)` - and, where the
 *  spec names members, `rts.lib<memcpy.obj strcpy.obj>`, by its own as well. Case is not looked at, nor the
 *  directory: Windows' file names. */
static bool file_matches(const InItem &it, const Module &m)
{
    if (it.file == "*" && !it.has_members) return true;
    const std::string pat = base_name_of(it.file);
    if (m.lib.empty()) return !it.has_members && glob_ci(pat, base_name_of(m.name));
    if (!glob_ci(pat, base_name_of(m.lib))) return false;
    if (!it.has_members) return true;
    for (size_t k = 0; k < it.members.size(); k++) if (glob_ci(base_name_of(it.members[k]), m.name)) return true;
    return false;
}

bool Link::build_sections()
{
    auto range_of = [&](u32 a) -> std::string {
        for (size_t m = 0; m < cmd.mem.size(); m++)
            if (a >= cmd.mem[m].origin && a - cmd.mem[m].origin < cmd.mem[m].length) return cmd.mem[m].name;
        return std::string();
    };
    for (size_t i = 0; i < cmd.secs.size(); i++) {
        const SecSpec &sp = cmd.secs[i];
        OutSec o;
        o.name = sp.name;
        o.load = sp.load;
        o.run  = sp.run.empty() ? sp.load : sp.run;
        o.binit = sp.binit;
        o.progbits = sp.has_fill;
        o.type = SHT_NOBITS; o.addr = 0; o.size = 0; o.align = 1; o.offset = 0; o.pflags = 0;
        standard_flags(o.name, o.flags, o.entsize);
        /*  1.16 */
        o.spec = (int)i;
        o.group = sp.group;
        o.type_kind = sp.type;
        o.fill = sp.fill; o.has_fill = sp.has_fill;
        if (sp.group >= 0) {
            /*  a GROUP's or UNION's member is where its GROUP is; a UNION's may be loaded elsewhere */
            const SecSpec &g = cmd.groups[sp.group];
            o.run = g.lp.fixed ? range_of(g.lp.addr) : g.load;
            o.load = sp.lp.given() ? (sp.lp.fixed ? range_of(sp.lp.addr) : sp.load) : o.run;
            if (sp.lp.fixed) { o.fixed_load = true; o.fixed_loadaddr = sp.lp.addr; }
            if (g.has_fill && !sp.has_fill) { o.fill = g.fill; o.has_fill = true; o.progbits = true; }
        } else if (sp.rp.fixed) {                    /* run = 0x...: bound where it runs */
            o.fixed_run = true; o.fixed_addr = sp.rp.addr; o.run = range_of(sp.rp.addr);
            if (sp.lp.fixed) { o.fixed_load = true; o.fixed_loadaddr = sp.lp.addr; o.load = range_of(sp.lp.addr); }
        } else if (sp.lp.fixed && sp.rp.given()) {   /* load = 0x..., run = RANGE */
            o.fixed_load = true; o.fixed_loadaddr = sp.lp.addr; o.load = range_of(sp.lp.addr);
        } else if (sp.lp.fixed) {                    /* > 0x...: bound, loaded where it runs */
            o.fixed_run = true; o.fixed_addr = sp.lp.addr; o.run = o.load = range_of(sp.lp.addr);
        }
        outs.push_back(o);
    }
    /*  **Only two standard sections are added that the command file does not name**: .fardata
     *  beside a named .far and .rodata beside a named .const, in that order after the named
     *  ones. q08 and q09 name .far and .const and get both back; q16 leaves out the
     *  unwind sections and does not; q26 and q27 name only their code sections and get
     *  nothing else at all - no .bss, and __TI_STATIC_BASE absolute. The table's order and
     *  flags still hold for what is added. */
    const bool named_far = out_index(".far") >= 0, named_const = out_index(".const") >= 0;
    for (int i = 0; i < nstandard; i++) {
        if (out_index(standard[i].name) >= 0) continue;
        std::string sn = standard[i].name;
        /*  7.4.4 adds an empty .cinit as well: q26 and q27, linked by it, have one no file named. */
        if (!((sn == ".fardata" && named_far) || (sn == ".rodata" && named_const) ||
              (sn == ".cinit" && opt.cgt744))) continue;
        OutSec o;
        o.name = standard[i].name;
        o.flags = standard[i].flags; o.entsize = standard[i].entsize;
        o.type = SHT_NOBITS; o.addr = 0; o.size = 0; o.align = 1; o.offset = 0; o.pflags = 0;
        o.progbits = false;
        outs.push_back(o);
    }

    for (size_t mi = 0; mi < mods.size(); mi++) {
        for (size_t si = 1; si < mods[mi].secs.size(); si++) {
            InSec &c = mods[mi].secs[si];
            if (!c.live || c.dropped || !(c.flags & SHF_ALLOC)) continue;
            /*  1.16: **what the braces of an output section name is that section's**, whatever its own name:
             *  `.mycode : { *(.text:fast) *(.farcode) }`, `.hot : { isr.obj(.text) }`, `rts.lib<memcpy.obj>(.text)`.
             *  As TI's lnk6x matches them (8.2.2, 8.3.13, 8.5.0): a spec in braces wins over a section the file
             *  names without them (`.hot : { *(.text) }` takes .text:isr though `.text:isr > L2RAM` is there);
             *  among the specs the one whose section pattern says most wins (`*(.text:fast)` over `*(.text)`,
             *  wherever each stands, and whatever files they name), and of two that say as much, the first. */
            int oi = -1;
            {
                /*  a COMMON name is its object's: `.hot : { isr.obj }` takes isr.obj's (t5: (.common:isrcount)) */
                const Module *owner = &mods[mi];
                const size_t cm = (int)mi == lnk_mod ? c.name.find(".common:") : std::string::npos;
                if (cm != std::string::npos) {
                    std::map<std::string, int>::const_iterator ow = common_owner.find(c.name.substr(cm + 8));
                    if (ow != common_owner.end()) owner = &mods[ow->second];
                }
                int best = -3;
                for (size_t s = 0; s < cmd.secs.size(); s++) {
                    const SecSpec &sp = cmd.secs[s];
                    for (size_t k = 0; k < sp.items.size(); k++) {
                        const InItem &it = sp.items[k];
                        if (it.kind != InItem::INPUT || !file_matches(it, *owner)) continue;
                        int score = it.secs.empty() ? -1 : -3;       /* the file alone: every section of it */
                        for (size_t q = 0; q < it.secs.size(); q++) {
                            if (!pattern_matches(it.secs[q], c.name)) continue;
                            int n = 0;
                            for (size_t ch = 0; ch < it.secs[q].size(); ch++) if (it.secs[q][ch] != '*' && it.secs[q][ch] != '?') n++;
                            if (n > score) score = n;
                        }
                        if (score > best) { best = score; oi = (int)s; c.item = (int)k; }
                    }
                }
                if (oi >= 0) cmd.secs[oi].items[c.item].used = true;
            }
            /*  A subsection joins its base section: the runtime's 2,731 `.text:name` sections
             *  and the corpus's `.c6xabi.extab:*` are part of `.text` and `.c6xabi.extab`,
             *  not sections of their own - unless the command file names the full name, which
             *  is what is asked first (the review's N6). */
            /*  1.16: and an unwind index entry cl6x names after its code's section - `.c6xabi.exidx.clean:.text`,
             *  a dot after exidx - is the unwind index's, as TI's linker has it: it was a section of its own, and
             *  the entry a cannot-unwind of the linker's making. */
            const std::string nm = c.name.compare(0, 14, ".c6xabi.exidx.") == 0 ? std::string(".c6xabi.exidx") : c.name;
            if (oi < 0) oi = out_index(nm);
            /*  Then each shorter name, as TI's linker matches them: cl6x writes a CODE_SECTION
             *  function as `.text:isr:retain`, which a command file's `.text:isr` takes. */
            for (size_t cut = nm.rfind(':'); oi < 0 && cut != std::string::npos && cut > 0; cut = nm.rfind(':', cut - 1))
                oi = out_index(nm.substr(0, cut));
            if (oi < 0) {
                OutSec o;
                o.name = base_section(nm); o.flags = 0; o.entsize = 0;
                o.type = SHT_NOBITS; o.addr = 0; o.size = 0; o.align = 1; o.offset = 0;
                o.pflags = 0; o.progbits = false;
                outs.push_back(o);
                oi = (int)outs.size() - 1;
            }
            c.out = c.home = oi;
            outs[oi].parts.push_back((int)all.size());
            all.push_back(&c);
        }
    }
    /*  1.16: a spec that took nothing is said, as TI's linker says it (#10068-D, no matching section) */
    for (size_t s = 0; s < cmd.secs.size(); s++)
        for (size_t k = 0; k < cmd.secs[s].items.size(); k++) {
            const InItem &it = cmd.secs[s].items[k];
            if (it.kind != InItem::INPUT || it.used) continue;
            std::string what = it.file;
            if (it.has_members) { what += "<"; for (size_t q = 0; q < it.members.size(); q++) what += (q ? " " : "") + it.members[q]; what += ">"; }
            if (!it.secs.empty()) { what += "("; for (size_t q = 0; q < it.secs.size(); q++) what += (q ? ", " : "") + it.secs[q]; what += ")"; }
            cmd.warnings.push_back(opt.cmdfile + "(" + std::to_string(it.line) + "): " + cmd.secs[s].name + ": " + what +
                                   " names no section of this link, or only ones another line says more exactly");
        }

    /*  **.debug_line is carried, not allocated**            c.out = oi;
            outs[oi].parts.push_back((int)all.size());
            all.push_back(&c);
        }
    }

    /*  **.debug_line is carried, not allocated** - as lnk6x carries every input's into the image
     *  (t.out, 7.4.4: 13,968 bytes, boot.c's unit first), concatenated in input order with the
     *  DW_LNE_set_address relocations applied against the final addresses, so a debugger on the
     *  image (sim6747 --run --debug) stops on a source line. It takes no memory, no segment and
     *  no address: its bytes follow the loaded sections in the file. Elimination is not asked -
     *  the units of a dropped section relocate to 0, and no row of theirs is ever reached. */
    /*  **Only where an object on the command line carries one.** lnk6x carries the runtime's
     *  DWARF into every image, debug build or not, and keeps or drops its compile units by a
     *  reachability over .debug_info that this linker does not model - so an image built from
     *  objects without a line table stays exactly as it was (the bed's references, the referee's
     *  images), and a -g build carries every unit whose own code is in the image, a grouped
     *  (header-file) unit once per group signature. docs/known.md names the residue. */
    bool anyLines = false;
    for (size_t mi = 0; mi < cmdMods && mi < mods.size() && !anyLines; mi++)
        for (size_t si = 1; si < mods[mi].secs.size() && !anyLines; si++) {
            const InSec &c = mods[mi].secs[si];
            anyLines = !(c.flags & SHF_ALLOC) && c.type == SHT_PROGBITS && c.name == ".debug_line" && c.size != 0;
        }
    std::map<std::string, bool> dwGroups;
    for (size_t mi = 0; mi < mods.size() && anyLines; mi++) {
        std::map<u32, std::string> signature;         /* a group member's section index -> the group's name */
        for (size_t si = 1; si < mods[mi].secs.size(); si++) {
            const InSec &g = mods[mi].secs[si];
            if (g.type != 17 || g.data.size() < 8) continue;        /* SHT_GROUP: flags, then the members */
            for (size_t k = 4; k + 4 <= g.data.size(); k += 4)
                signature[rd32(&g.data[k])] = g.name;
        }
        for (size_t si = 1; si < mods[mi].secs.size(); si++) {
            InSec &c = mods[mi].secs[si];
            if ((c.flags & SHF_ALLOC) || c.type != SHT_PROGBITS || c.name != ".debug_line" || c.size == 0) continue;
            if (c.flags & SHF_GROUP) {
                std::map<u32, std::string>::const_iterator sg = signature.find((u32)si);
                const std::string key = sg == signature.end() ? c.name : sg->second;
                if (dwGroups[key]) continue;
                dwGroups[key] = true;
            }
            bool dead = false;                            /* its code was never pulled, or was eliminated */
            for (size_t r = 0; r < c.relocs.size() && !dead; r++) {
                const Sym &y = mods[mi].syms[c.relocs[r].sym];
                if (y.shndx == SHN_ABS || y.shndx == SHN_UNDEF) continue;
                dead = y.shndx >= mods[mi].secs.size() || !mods[mi].secs[y.shndx].live || mods[mi].secs[y.shndx].out < 0;
            }
            if (dead) continue;
            int oi = out_index(".debug_line");
            if (oi < 0) {
                OutSec o;
                o.name = ".debug_line"; o.flags = 0; o.entsize = 0;
                o.type = SHT_PROGBITS; o.addr = 0; o.size = 0; o.align = 1; o.offset = 0;
                o.pflags = 0; o.progbits = true; o.debug = true;
                outs.push_back(o);
                oi = (int)outs.size() - 1;
            }
            c.out = oi;
            c.live = true;
            outs[oi].parts.push_back((int)all.size());
            all.push_back(&c);
        }
    }

    /*  **.gride.dwtag is carried the same way** - the variables c90, cpp11 and shalimar name with
     *  .dwtag (-g), kept by asm6x as text: no relocations, the parts one after another, for
     *  sim6747 --run --debug to show a function's locals. Only the objects on the command line
     *  carry one; an image built without -g stays as it was. */
    for (size_t mi = 0; mi < cmdMods && mi < mods.size(); mi++)
        for (size_t si = 1; si < mods[mi].secs.size(); si++) {
            InSec &c = mods[mi].secs[si];
            if ((c.flags & SHF_ALLOC) || c.type != SHT_PROGBITS || c.name != ".gride.dwtag" || c.size == 0) continue;
            int oi = out_index(".gride.dwtag");
            if (oi < 0) {
                OutSec o;
                o.name = ".gride.dwtag"; o.flags = 0; o.entsize = 0;
                o.type = SHT_PROGBITS; o.addr = 0; o.size = 0; o.align = 1; o.offset = 0;
                o.pflags = 0; o.progbits = true; o.debug = true;
                outs.push_back(o);
                oi = (int)outs.size() - 1;
            }
            c.out = oi;
            c.live = true;
            outs[oi].parts.push_back((int)all.size());
            all.push_back(&c);
        }

    for (size_t i = 0; i < outs.size(); i++) {
        OutSec &o = outs[i];
        if (o.debug) continue;
        for (size_t k = 0; k < o.parts.size(); k++) {
            InSec *c = all[o.parts[k]];
            if (c->align > o.align) o.align = c->align;
            /*  Bytes are anything not NOBITS: .c6xabi.exidx is SHT_C6000_UNWIND in every
             *  object and PROGBITS in lnk6x's image - written NOBITS, the index was never
             *  loaded and the unwinder had nothing to search. */
            if (c->type != SHT_NOBITS) o.progbits = true;
            /*  The flags of a section that has input come from that input, not from the table
             *  above: the table was read off *empty* sections, where lnk6x writes 0 for
             *  .const, .switch, .cio, .stack and .sysmem, and q13 shows all three of .const,
             *  .rodata and .switch with ALLOC once they hold bytes. A name the table does not
             *  know had 0 and was therefore never laid out at all - its bytes went to file
             *  offset 0, over the ELF header (the review's N3). */
            o.flags |= c->flags & (u32)(SHF_WRITE | SHF_ALLOC | SHF_EXECINSTR);
            o.pflags |= PF_R;
            if (c->flags & SHF_WRITE) o.pflags |= PF_W;
            if (c->flags & SHF_EXECINSTR) o.pflags |= PF_X;
        }
        o.type = o.progbits ? SHT_PROGBITS : SHT_NOBITS;
        o.unnamed = o.run.empty() && o.group < 0 && !o.fixed_run;
        const SecSpec *sp = o.spec >= 0 ? &cmd.secs[o.spec] : 0;
        /*  1.16: align(n) and palign(n) are the section's alignment, in its header too (a3: .far al4096) */
        if (sp && sp->has_align && sp->align > o.align) o.align = sp->align;
        /*  and `. = align(n)` inside it makes it n-aligned (a6: .mydata al64) */
        for (size_t k = 0; sp && k < sp->items.size(); k++)
            if (sp->items[k].kind == InItem::DOT_ALIGN && sp->items[k].n > o.align) o.align = sp->items[k].n;
        /*  a section of holes alone is allocated: `.holes : { . += 0x100; }` is NOBITS, flags A (d1) */
        if (has_dots(sp) && o.parts.empty()) { o.flags |= SHF_ALLOC; o.pflags |= PF_R; }
        /*  **A section whose name begins `.far` is writable**, code or not - lnk6x takes it for
         *  far data, like .far and .fardata. q15's and q26's .fartext hold nothing but a
         *  function and are flags 7, where q26's .midtext and q20's .mycode, code in sections
         *  just as unknown to it, are 6 and q20's .myconst is 2. */
        if (!o.parts.empty() && o.name.compare(0, 4, ".far") == 0) o.flags |= SHF_WRITE;
        /*  1.16: type = NOLOAD and DSECT are in the section table and not in the image - NOBITS, no flags, no
         *  segment (a7b, a7c); COPY keeps its bytes in the file and is not loaded either (a7d). NOINIT keeps
         *  everything but its record in .cinit (compose_cinit). */
        if (o.type_kind == SEC_NOLOAD || o.type_kind == SEC_DSECT) { o.type = SHT_NOBITS; o.progbits = false; o.flags = 0; o.pflags = 0; }
        if (o.type_kind == SEC_COPY) { o.flags = 0; o.pflags = 0; }
    }
    /*  1.16: a section split across its ranges (>>) is laid in pieces, one for each range it may use; what
     *  the image has is the pieces - .text.1, .text.2 - at the end of the section table (s1, s3). */
    for (size_t i = 0, n = outs.size(); i < n; i++) {
        if (outs[i].spec < 0) continue;
        const SecSpec &sp = cmd.secs[outs[i].spec];
        if (!sp.lp.split && !sp.rp.split) continue;
        const std::string at = opt.cmdfile + "(" + std::to_string(sp.line) + "): " + sp.name;
        if (sp.group >= 0 || sp.rp.given() || sp.lp.fixed || sp.lp.high || has_dots(&sp) || sp.binit || !sp.tables.empty() ||
            sp.palign || sp.type != SEC_NORMAL) {
            err = at + ": a section split across ranges (>>) is placed by its ranges alone - lnk6x does not split one that "
                       "is in a GROUP, is loaded apart from where it runs, has holes (. += n), palign, a type or a copy table";
            return false;
        }
        if (opt.rom_model && (outs[i].flags & SHF_WRITE) && !(outs[i].flags & SHF_EXECINSTR)) {
            err = at + ": lnk6x splits code and constants (>>), not a section the startup code initialises from .cinit - "
                       "its record there is of one address and one size; place it whole (> A | B takes the first range it fits)";
            return false;
        }
        /*  one range alone: placed as `>` places it, and listed last in the section table (s5) */
        if (sp.lp.names.size() < 2) { outs[i].last = true; continue; }
        outs[i].is_shell = outs[i].hidden = true;
        for (size_t q = 0; q < sp.lp.names.size(); q++) {
            OutSec pc = outs[i];
            pc.name = outs[i].name + "." + std::to_string(q + 1);
            pc.parts.clear();
            pc.spec = -1; pc.is_shell = false; pc.shell = (int)i; pc.hidden = true;
            pc.run = pc.load = sp.lp.names[q];
            pc.unnamed = false;
            outs[i].pieces.push_back((int)outs.size());
            outs.push_back(pc);
        }
    }
    /*  **A .stack the command file does not name is made all the same** (1.8), as TI's linker
     *  makes it (#10247-D), wherever the runtime asks for __TI_STACK_END or __TI_STACK_SIZE.
     *  No input contributes to it, so no output section came of it above, and set_linker_symbols
     *  found none: __TI_STACK_END stayed 0 and the program started with its stack pointer
     *  there (the user's TI c6747.cmd less its .stack line). allocate() sizes it --stack_size
     *  and puts it beside .bss. */
    if (lnk_mod >= 0 && out_index(".stack") < 0) {
        bool asked = false;
        for (size_t k = 0; k < mods[lnk_mod].syms.size() && !asked; k++)
            asked = mods[lnk_mod].syms[k].name == "__TI_STACK_END" || mods[lnk_mod].syms[k].name == "__TI_STACK_SIZE";
        if (asked) {
            OutSec o;
            o.name = ".stack";
            standard_flags(o.name, o.flags, o.entsize);
            o.type = SHT_NOBITS; o.addr = 0; o.size = 0; o.align = 8; o.offset = 0; o.pflags = 0;
            o.progbits = false;
            o.unnamed = true;
            outs.push_back(o);
        }
    }
    return true;
}

namespace {

/*  **Descending size, and a tie goes to the name.** The size is q07's map, plain enough.
 *  The tie-break was not - it is neither the archive's order (46% of 171 ties, which is
 *  chance) nor the module summary's - and it turned out to be the name after the colon,
 *  ascending, and for a bare `.text` or `.fardata` the *object's* name in its place: q07's
 *  tdeh_uwentry_c6000.obj (.text) follows fseek.obj (.text:fseek) and fib's fib.obj (.text)
 *  precedes memory.obj (.text:malloc), both at 0x180. 116 of 116 tie groups across six maps
 *  of lnk6x 7.4.4 and 8.2.2 agree; the one exclusion is `.c6xabi.exidx`, which lnk6x sorts
 *  by function address instead and this linker does not sort at all yet (docs/known.md). */
struct NameKey {
    std::string key, object;
    NameKey(const std::string &n, const std::string &obj)
        : key(n.find(':') == std::string::npos ? obj : n.substr(n.find(':') + 1)), object(obj) {}
    /*  Two contributions of one name from two objects go by the object's name, not by the
     *  order the objects came: q37 links q37-tie-input before q37-tie-aaa and lnk6x lays
     *  aaa's `.const:yy` before input's, and q07's two 4-byte `.const:.string` are
     *  exception_.obj's then typeinfo_.obj's (both linkers). */
    bool operator<(const NameKey &o) const { return key != o.key ? key < o.key : object < o.object; }
};

/*  The same question for whole output sections: bigger first, a tie by name. */
struct BiggerOut {
    const std::vector<OutSec> &outs;
    explicit BiggerOut(const std::vector<OutSec> &o) : outs(o) {}
    bool operator()(const std::pair<u32, int> &x, const std::pair<u32, int> &y) const {
        if (x.first != y.first) return x.first < y.first;    /* ~size: smaller ~ is bigger */
        return outs[x.second].name < outs[y.second].name;
    }
};

struct BiggerPart {
    const std::vector<InSec *> &all;
    const std::vector<Module> &mods;
    BiggerPart(const std::vector<InSec *> &a, const std::vector<Module> &m) : all(a), mods(m) {}
    bool operator()(int x, int y) const {
        if (all[x]->size != all[y]->size) return all[x]->size > all[y]->size;
        const NameKey kx(all[x]->name, mods[all[x]->module].name), ky(all[y]->name, mods[all[y]->module].name);
        /*  and between an object of the command line and a library's member with one name, the object
         *  first: m3-place.obj's 4-byte `.const:.string` before exception_.obj's (lnk6x 8.2.2) */
        if (kx.key == ky.key && mods[all[x]->module].lib.empty() != mods[all[y]->module].lib.empty())
            return mods[all[x]->module].lib.empty();
        return kx < ky;
    }
};
} // namespace

/* ------------------------------------------------------------- allocation */

/*  1.16: whether a section's parts are laid as one run by size - no braces, or braces with one input
 *  spec and no move of `.` (TI's lnk6x: `.text : { *(.text:fast) }` lays .text exactly as `.text` alone) -
 *  or the list's items in the order written, each item's parts by size, and the parts no item names
 *  after them (`.text : { *(.text:fast) two.obj(.text) }`: those two, then the rest). */
static bool one_run(const SecSpec *sp)
{
    if (!sp || !sp->has_list) return true;
    int inputs = 0;
    for (size_t k = 0; k < sp->items.size(); k++) {
        if (sp->items[k].kind == InItem::INPUT) inputs++;
        else if (sp->items[k].kind != InItem::SYM) return false;
    }
    return inputs <= 1;
}

static bool has_dots(const SecSpec *sp)
{
    for (size_t k = 0; sp && k < sp->items.size(); k++)
        if (sp->items[k].kind == InItem::DOT_ADD || sp->items[k].kind == InItem::DOT_ALIGN) return true;
    return false;
}

/*  **A piece goes into the first gap alignment left behind it, if it fits** - lnk6x
 *  fills its holes. q07's .const puts two 4-byte strings at 0x905c and 0x9084, in
 *  front of 8-aligned typeinfo names, where appending left them at the end and made
 *  the section 8 bytes longer than the oracle's. Gaps are tried lowest first.
 *
 *  **And where the parts land is asked before the section is put anywhere**, of every
 *  place it might go: their sum in input order can be less than they take laid out. q39's
 *  .const fitted a 28-byte gap by its input order (26), then took 32 laid by size, and its
 *  last word went over .text's first instruction - which lnk6x lays its .const after.
 *
 *  1.16: the list's moves of `.` make holes where they stand, a `sym = .` between two items is the
 *  place reached there, palign pads the end, and code that ends in a 16-byte trampoline or a hole is
 *  padded to a fetch packet, as lnk6x pads it. */
u32 Link::lay_out(OutSec &o, u32 base, bool commit)
{
    const SecSpec *sp = o.spec >= 0 ? &cmd.secs[o.spec] : 0;
    const bool run = one_run(sp);
    const int nitems = sp ? (int)sp->items.size() : 0;
    u32 end = base;
    std::vector<std::pair<u32, u32> > holes;        /* [start, end) */
    int passed = 0;                                 /* the list's items up to here are done */
    bool odd = false;                               /* something not a whole fetch packet is in it */
    auto pass = [&](int upto) {
        for (; !run && passed < upto && passed < nitems; passed++) {
            const InItem &it = sp->items[passed];
            if (it.kind == InItem::DOT_ADD) { end += it.n; holes.clear(); odd = true; }
            else if (it.kind == InItem::DOT_ALIGN) { end = align_up(end, it.n); holes.clear(); odd = true; }
            else if (it.kind == InItem::SYM && commit && cmd.assigns[it.assign].where == 5) cmd.assigns[it.assign].value = end;
        }
    };
    int last = -2;
    for (size_t p = 0; p < o.parts.size(); p++) {
        InSec *c = all[o.parts[p]];
        if (!run && c->tramp < 0) {                 /* a trampoline stays with what it follows */
            const int key = c->item < 0 ? nitems : c->item;
            if (key != last) { pass(key); holes.clear(); last = key; }
        }
        bool placed = false;
        /*  Never into a hole: trampolines stay at the section's end, as every probe has them. */
        for (size_t h = 0; h < holes.size() && !placed && c->tramp < 0; h++) {
            u32 s = align_up(holes[h].first, c->align);
            if (s + c->size > holes[h].second) continue;
            std::pair<u32, u32> was = holes[h];
            holes.erase(holes.begin() + (long)h);
            if (s + c->size < was.second) holes.insert(holes.begin() + (long)h, std::make_pair(s + c->size, was.second));
            if (was.first < s) holes.insert(holes.begin() + (long)h, std::make_pair(was.first, s));
            if (commit) c->addr = s;
            placed = true;
        }
        if (!placed) {
            u32 s = align_up(end, c->align);
            if (s > end) holes.push_back(std::make_pair(end, s));
            if (commit) c->addr = s;
            end = s + c->size;
        }
        if (commit) c->load = c->addr;
        if (c->tramp >= 0 && c->size == 16) odd = true;
    }
    /*  and code that ends in data: `.hot : { isr.obj }` ends in isr.obj's COMMON, 4 bytes, and is 0x60 (t5) */
    if (!o.parts.empty() && (o.flags & SHF_EXECINSTR) && !(all[o.parts.back()]->flags & SHF_EXECINSTR)) odd = true;
    pass(nitems);
    /*  A reservation is a floor, not an addition: .sysmem holds memory.obj's own 8 bytes
     *  and is still exactly --heap_size in q07's reference image. */
    if (end - base < o.reserve) end = base + o.reserve;
    if (commit) o.content = end;
    if (odd && (o.flags & SHF_EXECINSTR)) end = base + align_up(end - base, 32);
    if (sp && sp->palign > 1) end = base + align_up(end - base, sp->palign);
    return end;
}

/*  1.16: a section, or a GROUP's or UNION's members - one after another in the order written, or
 *  all at one address - laid from `at`; where it ends. */
u32 Link::lay_unit(int oi, int gi, u32 at, bool commit)
{
    if (gi < 0) {
        OutSec &o = outs[oi];
        const u32 e = lay_out(o, at, commit);
        if (commit) { o.addr = at; o.size = e - at; }
        return e;
    }
    const SecSpec &g = cmd.groups[gi];
    u32 cur = at, end = at;
    for (size_t k = 0; k < g.members.size(); k++) {
        OutSec &o = outs[g.members[k]];
        const u32 a = align_up(g.is_union ? at : cur, o.align);
        const u32 e = lay_out(o, a, commit);
        if (commit) { o.addr = a; o.size = e - a; }
        cur = e;
        if (e > end) end = e;
    }
    return end;
}

bool Link::allocate()
{
    /*  **Every range starts empty.** allocate() is run twice under --rom_model - once to
     *  learn the sizes compose_cinit needs, and again once .cinit has its own - and `used`
     *  accumulates, so without this the second pass would lay everything after the first. */
    for (size_t i = 0; i < cmd.mem.size(); i++) {
        Range &r = cmd.mem[i];
        r.used = 0; r.gaps.clear(); r.blocks.clear(); r.top = r.origin + r.length;
    }
    pure_code.clear();
    /*  .stack and .sysmem are the linker's: nothing contributes to them, and their size is
     *  --stack_size and --heap_size - but only in a link that asked for the names, which is
     *  the runtime's doing. Without one both stay at zero, as every bare probe shows. */
    if (lnk_mod >= 0) {
        for (size_t k = 0; k < mods[lnk_mod].syms.size(); k++) {
            const std::string &n = mods[lnk_mod].syms[k].name;
            int oi = -1;
            if (n == "__TI_STACK_END" || n == "__TI_STACK_SIZE") oi = out_index(".stack");
            else if (n == "__TI_SYSMEM_SIZE") oi = out_index(".sysmem");
            if (oi < 0) continue;
            outs[oi].reserve = (n == "__TI_SYSMEM_SIZE") ? cmd.heap_size : cmd.stack_size;
        }
    }
    /*  **The heap is sized when the allocator is linked**, whoever names what: TI's
     *  memory.obj brings an input .sysmem of its own and never asks for __TI_SYSMEM_SIZE,
     *  and lnk6x makes the section --heap_size all the same (q07: 0x1000). */
    int hs = out_index(".sysmem");
    if (hs >= 0 && !outs[hs].parts.empty() && outs[hs].reserve == 0) outs[hs].reserve = cmd.heap_size;
    /*  A section the linker alone sizes is writable, allocated and 8-aligned in its
     *  header - q07's .stack, f3/al8 - where an empty one keeps the table's 0. */
    for (size_t i = 0; i < outs.size(); i++) {
        OutSec &o = outs[i];
        if (!o.parts.empty() || !o.reserve || o.type_kind >= SEC_NOLOAD) continue;
        o.flags = SHF_ALLOC | SHF_WRITE; o.pflags = PF_R | PF_W;
        if (o.align < 8) o.align = 8;
    }

    /*  **The order output sections are allocated in is descending size**, not the order
     *  the command file names them. q07's run is .stack 0x4000, .text 0x3FC0, .sysmem
     *  0x1000, .const 0x26A, .c6xabi.extab 0x7C, .fardata 0x20, .switch 0x14, and q18's
     *  is the same with .data 0x80 in its place.
     *
     *  Two are held back to the end whatever their size, in the order the file names
     *  them: `.cinit` and `.c6xabi.exidx`. Both are tables that describe the rest of the
     *  image - the load images carry run addresses, the index is sorted by function
     *  address - so a linker that placed them among the others would be deciding their
     *  contents from their own position. q07 puts .cinit at 0x30 and .exidx at 0x148
     *  after .switch at 0x14, which no size rule explains and this one does.
     *
     *  `.bss` is not a case of its own: q03 and q12 lay it first because it is the largest
     *  section there, and sieve's 0x4E21 .bss follows its 0x9180 .text (lnk6x 7.4.4).
     *
     *  1.16: **a GROUP or a UNION is one of them, by what its members take together** (g1-g5: a
     *  12-byte GROUP of .neardata, .rodata and .bss after .text:isr's 0x20, a 0x300 one of .const and
     *  .farcode between .stack and .cio). Before any of them, the sections bound to an address, and
     *  those sent to the top of their range, (HIGH), the largest highest (a1, a2); after them all the
     *  sections split across ranges (s1, s3), and then the two held back. */
    struct Unit { int out, group; int loadof = -1; };
    auto unit_outs = [&](const Unit &u) -> std::vector<int> {
        if (u.group < 0) return std::vector<int>(1, u.out);
        return cmd.groups[u.group].members;
    };
    auto unit_name = [&](const Unit &u) -> std::string {
        if (u.group < 0) return outs[u.out].name;
        const SecSpec &g = cmd.groups[u.group];
        return g.name + " (" + outs[g.members[0]].name + (g.members.size() > 1 ? ", ..." : "") + ")";
    };
    auto unit_align = [&](const Unit &u) -> u32 {
        u32 al = 1;
        const std::vector<int> os = unit_outs(u);
        for (size_t k = 0; k < os.size(); k++) if (outs[os[k]].align > al) al = outs[os[k]].align;
        if (u.group >= 0 && cmd.groups[u.group].has_align && cmd.groups[u.group].align > al) al = cmd.groups[u.group].align;
        return al;
    };
    auto unit_place = [&](const Unit &u) -> const Place & {
        if (u.group >= 0) return cmd.groups[u.group].lp;
        static const Place none;
        const OutSec &o = outs[u.out];
        if (o.spec < 0) return none;
        const SecSpec &sp = cmd.secs[o.spec];
        return sp.rp.given() ? sp.rp : sp.lp;
    };
    bool forms116 = cmd.forms || !cmd.groups.empty();
    for (size_t i = 0; i < cmd.mem.size() && !forms116; i++) forms116 = cmd.mem[i].has_fill;
    auto want_of = [&](const OutSec &o) -> u32 {
        /*  The reservation is a floor under the parts, not a term added to them: .sysmem is
         *  0x800 with memory.obj's 8 bytes inside it, and lnk6x lays .stack, a tie by name, first. */
        /*  1.16: **and it is the sum of the parts' sizes, without the holes alignment leaves between them**:
         *  lnk6x 8.2.2 lays a .far of 0x2d8 before a .const whose parts come to 0x2d7 and which takes 0x2de
         *  laid out (the probes' base, DDR: .fardata, .far, .const). The parts were added up in input order
         *  with their alignment, which made that .const the larger. */
        /*  That is the order of a command file with a form of 1.16 in it. One that 1.15 linked keeps 1.15's
         *  order, the parts added up with their alignment, so that its image is the one 1.15 made. */
        if (!forms116) {
            u32 at = 0;
            for (size_t p = 0; p < o.parts.size(); p++) {
                const InSec *c = all[o.parts[p]];
                at = align_up(at, c->align) + c->size;
            }
            return at < o.reserve ? o.reserve : at;
        }
        u32 want = 0;
        /*  nor the trampolines, which are made after the order is: t8's .hot3 is 0x100 of code and 0x40 of
         *  trampolines, and lnk6x lays it after a .cio of 0x120 */
        for (size_t p = 0; p < o.parts.size(); p++) if (all[o.parts[p]]->tramp < 0) want += all[o.parts[p]]->size;
        /*  but the holes the file itself makes count (`. += 0x100`: a6, d1) */
        for (size_t k = 0; o.spec >= 0 && k < cmd.secs[o.spec].items.size(); k++)
            if (cmd.secs[o.spec].items[k].kind == InItem::DOT_ADD) want += cmd.secs[o.spec].items[k].n;
        if (want < o.reserve) want = o.reserve;
        return want;
    };

    std::vector<Unit> fixed, high, held, unnamed, split, order;
    std::vector<std::pair<u32, int> > rest;      /* -size, so a sort puts the big first */
    std::vector<Unit> rest_units;
    int binit_held = -1, ovly_held = -1;
    std::vector<char> group_seen(cmd.groups.size(), 0);
    for (size_t i = 0; i < outs.size(); i++) {
        OutSec &o = outs[i];
        if (o.debug) {                            /* carried, not allocated: its parts one after another from 0 */
            u32 at = 0;
            for (size_t p = 0; p < o.parts.size(); p++) { InSec *c = all[o.parts[p]]; c->addr = c->load = at; at += c->size; }
            o.addr = 0; o.size = at; o.rank = 1 << 30;
            continue;
        }
        if (o.shell >= 0 || o.filler) continue;   /* a split section's piece: laid with it */
        Unit u; u.out = (int)i; u.group = o.group;
        if (o.group >= 0) {
            if (group_seen[o.group]) continue;
            group_seen[o.group] = 1;
            const SecSpec &g = cmd.groups[o.group];
            bool tables = false;
            u32 want = 0;
            for (size_t k = 0; k < g.members.size(); k++) {
                const OutSec &m = outs[g.members[k]];
                tables = tables || m.name == ".cinit" || m.name == ".c6xabi.exidx" || m.name == ".binit" || m.name == ".ovly";
                const u32 w = want_of(m);
                if (g.is_union) { if (w > want) want = w; } else want += w;
            }
            /*  a UNION's member loaded elsewhere has its load place at its own turn, by its own size (u3:
             *  .mydata's 0x20 in DDR after .farcode's 0x20, not at DDR's head) */
            for (size_t k = 0; k < g.members.size() && g.is_union; k++) {
                const OutSec &m = outs[g.members[k]];
                if (m.fixed_load || m.load.empty() || m.load == m.run) continue;
                Unit lu; lu.out = g.members[k]; lu.group = -1; lu.loadof = g.members[k];
                rest_units.push_back(lu);
                rest.push_back(std::make_pair(~want_of(m), -(int)rest_units.size()));
            }
            if (g.lp.fixed) fixed.push_back(u);
            else if (tables) held.push_back(u);
            else if (g.lp.high) { high.push_back(u); rest.push_back(std::make_pair(~want, (int)high.size() - 1)); }
            else if (!g.lp.given()) unnamed.push_back(u);
            else { rest_units.push_back(u); rest.push_back(std::make_pair(~want, -(int)rest_units.size())); }
            continue;
        }
        /*  A section the command file never names comes after every one it does, whatever
         *  its size - q12's `.mybss` is 0x20 and still follows `.neardata` at 4 (N12). */
        if (o.unnamed) { unnamed.push_back(u); continue; }
        if (o.fixed_run) { fixed.push_back(u); continue; }
        if (o.name == ".cinit" || o.name == ".c6xabi.exidx") { held.push_back(u); continue; }
        /*  .binit follows them: a table of load and run addresses, laid after .cinit wherever the
         *  file names it (e15: .binit > DDR written before .cinit > DDR, and laid after it). */
        if (o.name == ".binit" && binit_in >= 0) { binit_held = (int)i; continue; }
        if (o.name == ".ovly" && !ovly_ins.empty()) { ovly_held = (int)i; continue; }
        if (o.is_shell) { split.push_back(u); continue; }
        const Place &pl = unit_place(u);
        if (pl.high) { high.push_back(u); rest.push_back(std::make_pair(~want_of(o), (int)high.size() - 1)); continue; }
        rest_units.push_back(u);
        rest.push_back(std::make_pair(~want_of(o), -(int)rest_units.size()));
    }
    /*  **A tie between two output sections goes to the name, ascending** - q19 has .const
     *  and .text both 0x40 and lnk6x puts .const first. It cannot be the command file's
     *  order: q19 is linked twice, from flat.cmd and from order.cmd, which name the six
     *  sections differently, and lnk6x lays them out identically both times. */
    {
        struct Bigger {
            const std::vector<OutSec> &outs; const std::vector<Unit> &hi, &re;
            bool operator()(const std::pair<u32, int> &x, const std::pair<u32, int> &y) const {
                if (x.first != y.first) return x.first < y.first;    /* ~size: smaller ~ is bigger */
                const Unit &a = x.second >= 0 ? hi[x.second] : re[-x.second - 1], &b = y.second >= 0 ? hi[y.second] : re[-y.second - 1];
                return outs[a.out].name < outs[b.out].name;
            }
        };
        const Bigger bigger = { outs, high, rest_units };
        std::stable_sort(rest.begin(), rest.end(), bigger);
    }
    std::vector<Unit> high_sorted, rest_sorted;
    for (size_t i = 0; i < rest.size(); i++) {
        if (rest[i].second >= 0) high_sorted.push_back(high[rest[i].second]);
        else rest_sorted.push_back(rest_units[-rest[i].second - 1]);
    }
    /*  **A section loaded in one range and run from another is given its load place first**: lnk6x
     *  lays every such load image at the head of its range, by size, before anything is laid there
     *  to run (m3-place: .fast 0x60 at FLASH's origin, .fastdata 4 after it, and only then .lut and
     *  .cinit, which run there) - and its run place in the ordinary order below. Each at its own
     *  alignment: q40-binit's .fast (aligned 4) is loaded at 0xC, straight after .fast2's 12 bytes.
     *  1.16: one whose load place is an address is loaded there (`load = 0xC0100000, run = L2RAM`). */
    for (size_t i = 0; i < outs.size(); i++) outs[i].loadaddr = 0;
    {
        std::vector<int> apart;                  /* in the order they are laid: fixed, high, the rest - each by size */
        std::vector<Unit> seq = fixed;
        seq.insert(seq.end(), high_sorted.begin(), high_sorted.end());
        std::vector<Unit> bysize = rest_sorted;
        for (size_t k = 0; k < bysize.size(); k++) {
            const std::vector<int> os = unit_outs(bysize[k]);
            apart.insert(apart.end(), os.begin(), os.end());
        }
        for (size_t k = 0; k < seq.size(); k++) {
            const std::vector<int> os = unit_outs(seq[k]);
            apart.insert(apart.end(), os.begin(), os.end());
        }
        for (size_t k = 0; k < apart.size(); k++) {
            OutSec &o = outs[apart[k]];
            u32 want = 0, al = o.align ? o.align : 1;
            for (size_t p = 0; p < o.parts.size(); p++) {
                InSec *c = all[o.parts[p]];
                want = align_up(want, c->align) + c->size;
                if (c->align > al) al = c->align;
            }
            if (o.fixed_load) {
                if (!want) continue;
                o.loadaddr = o.fixed_loadaddr;
                for (size_t m = 0; m < cmd.mem.size(); m++)
                    if (o.loadaddr >= cmd.mem[m].origin && o.loadaddr - cmd.mem[m].origin < cmd.mem[m].length)
                        cmd.mem[m].blocks.push_back(std::make_pair(o.loadaddr, o.loadaddr + want));
                continue;
            }
            if (o.load.empty() || o.run.empty() || o.load == o.run) continue;
            if (o.group >= 0 && cmd.groups[o.group].is_union) continue;      /* at its own turn, below */
            Range *lr = cmd.range(o.load);
            if (!lr) continue;
            if (!want) continue;
            const u32 at = align_up(lr->origin + lr->used, al);
            o.loadaddr = at;
            lr->used = at + want - lr->origin;
        }
    }
    /*  The sections the file never names go by size among themselves as well: q20's .mycode
     *  (0x20) is laid before its .myconst (4), though the object has .myconst first. */
    {
        std::vector<std::pair<u32, int> > un;
        for (size_t i = 0; i < unnamed.size(); i++) {
            u32 want = 0;
            const std::vector<int> os = unit_outs(unnamed[i]);
            for (size_t k = 0; k < os.size(); k++) want += want_of(outs[os[k]]);
            un.push_back(std::make_pair(~want, (int)i));
        }
        struct BiggerU {
            const std::vector<OutSec> &outs; const std::vector<Unit> &un;
            bool operator()(const std::pair<u32, int> &x, const std::pair<u32, int> &y) const {
                if (x.first != y.first) return x.first < y.first;
                return outs[un[x.second].out].name < outs[un[y.second].out].name;
            }
        };
        const BiggerU bigger = { outs, unnamed };
        std::stable_sort(un.begin(), un.end(), bigger);
        std::vector<Unit> sorted;
        for (size_t i = 0; i < un.size(); i++) sorted.push_back(unnamed[un[i].second]);
        unnamed.swap(sorted);
    }
    if (binit_held >= 0) { Unit u; u.out = binit_held; u.group = -1; held.push_back(u); }
    if (ovly_held >= 0) { Unit u; u.out = ovly_held; u.group = -1; held.push_back(u); }
    {
        std::vector<std::pair<u32, size_t> > fx;
        for (size_t i = 0; i < fixed.size(); i++) {
            u32 w = 0;
            const std::vector<int> os = unit_outs(fixed[i]);
            for (size_t k = 0; k < os.size(); k++) w += want_of(outs[os[k]]);
            fx.push_back(std::make_pair(~w, i));
        }
        std::stable_sort(fx.begin(), fx.end());
        std::vector<Unit> sorted;
        for (size_t i = 0; i < fx.size(); i++) sorted.push_back(fixed[fx[i].second]);
        fixed.swap(sorted);
    }
    const size_t n_fixed = fixed.size(), n_high = high_sorted.size();
    order = fixed;
    order.insert(order.end(), high_sorted.begin(), high_sorted.end());
    order.insert(order.end(), rest_sorted.begin(), rest_sorted.end());
    const size_t first_split = order.size();
    order.insert(order.end(), split.begin(), split.end());
    const size_t first_held = order.size();
    order.insert(order.end(), held.begin(), held.end());
    order.insert(order.end(), unnamed.begin(), unnamed.end());
    {
        int rk = 0;
        for (size_t k = 0; k < order.size(); k++) {
            if (order[k].loadof >= 0) continue;
            const std::vector<int> os = unit_outs(order[k]);
            for (size_t j = 0; j < os.size(); j++) {
                outs[os[j]].rank = rk;
                for (size_t q = 0; q < outs[os[j]].pieces.size(); q++) outs[outs[os[j]].pieces[q]].rank = rk;
                rk++;
            }
        }
    }

    /*  **A program too large for its memory is said with both numbers** (1.3). The first section
     *  that finds no room used to end the link under its own name alone - `.stack: does not fit
     *  in SHRAM` for a program whose code had grown, which reads as a stack to enlarge. The
     *  allocation now runs to its end, so that the range's `used` is what the whole program
     *  asks of it, and the message gives that beside what the range has. */
    std::string unfit;
    Range *unfit_in = 0;
    std::vector<std::pair<std::pair<u32, u32>, std::string> > bound;     /* what is bound to an address, and its name */

    /*  A section's parts in the order they are laid, at its turn. */
    auto prepare = [&](int oi) -> bool {
        OutSec &o = outs[oi];
        /*  **lnk6x places a section's contributions in descending size**, not in the order
         *  they were read - q07's `.text` runs 0x640, 0x580, 0x4C0, 0x440, ... for the
         *  whole of the run, and its map is the evidence. A tie goes to the name - see
         *  BiggerPart, which is where the reading of it is written down. The unwind index
         *  is the one exception: its order is its functions' addresses, and it is
         *  composed here, once the code it describes has been placed. */
        if (o.name == ".c6xabi.exidx") { if (!o.parts.empty() && !compose_exidx(o)) return false; }
        /*  **8.2.2 keeps .init_array in input order** - q35 links a (one entry) then b (two)
         *  and gets a, b; reversed with a third it gets b, a, 0 - where 7.4.4 lays it by size
         *  like everything else: 0, b, a both times. The order is the order the
         *  constructors run in, which 8.2.2 leaves to the objects' order on the line. */
        else if (!(o.name == ".init_array" && !opt.cgt744))
            std::stable_sort(o.parts.begin(), o.parts.end(), BiggerPart(all, mods));
        /*  1.16: and where the braces hold more than one item, the items in the order written (t4, t14) */
        const SecSpec *sp = o.spec >= 0 ? &cmd.secs[o.spec] : 0;
        if (!one_run(sp)) {
            const int nitems = (int)sp->items.size();
            const std::vector<InSec *> &a = all;
            std::stable_sort(o.parts.begin(), o.parts.end(), [&a, nitems](int x, int y) {
                const int kx = a[x]->item < 0 ? nitems : a[x]->item, ky = a[y]->item < 0 ? nitems : a[y]->item;
                return kx < ky;
            });
        }
        /*  **Trampolines go at the end of their caller's output section**, after every input
         *  section of it, in the order they were made: q21's follows .text:small, not the
         *  .text:caller that called for it, and q24's follows the second object's .text. */
        if (!tramps.empty()) {
            std::vector<int> ps;
            for (size_t p = 0; p < o.parts.size(); p++)
                if (all[o.parts[p]]->tramp < 0) ps.push_back(o.parts[p]);
            /*  1.16: where the braces list several items and the last of them are data, the trampolines follow
             *  the code (c4: after main.obj's .text:fast, in front of the COMMON names of `*(.far)`) */
            size_t at = ps.size();
            if (!one_run(sp)) {
                while (at > 0 && !(all[ps[at - 1]]->flags & SHF_EXECINSTR)) at--;
                if (at == 0) at = ps.size();
            }
            std::vector<int> tr;
            for (size_t t = 0; t < tramps.size(); t++)
                if (all[tramps[t].in]->home == oi) tr.push_back(tramps[t].in);
            ps.insert(ps.begin() + (std::ptrdiff_t)at, tr.begin(), tr.end());
            o.parts.swap(ps);
        }
        return true;
    };

    /*  **An output section goes into the first gap alignment left between the ones
     *  before it, if it fits** - lnk6x's throw probe puts its 4-byte .bss at 8000aab4,
     *  between .const's end at 8000aab2 and .fardata's 8-aligned start at 8000aab8. It
     *  fits by the size its parts take laid out there, not by their sum in input order.
     *  1.16: and it is laid past what a bound section or a (HIGH) one has taken, the stretch in
     *  front of that left as a gap for the smaller ones (a1b: .stack after .cio's bound 0x120, .bss
     *  in front of it). `must` false asks only whether it fits - `> A | B` - and leaves the range
     *  as it was if not. */
    auto put = [&](const Unit &u, Range *r, bool no_gap, bool must) -> bool {
        const std::vector<std::pair<u32, u32> > gaps0 = r->gaps;
        const u32 used0 = r->used;
        const u32 al = unit_align(u);
        std::vector<std::pair<u32, u32> > &gap = r->gaps;
        bool in_gap = false;
        u32 at = 0;
        for (size_t h = 0; h < gap.size() && !in_gap && !no_gap; h++) {
            u32 s = align_up(gap[h].first, al);
            if (s > gap[h].second) continue;
            u32 e = lay_unit(u.out, u.group, s, false);
            if (e > gap[h].second) continue;
            std::pair<u32, u32> was = gap[h];
            gap.erase(gap.begin() + (long)h);
            if (e < was.second) gap.insert(gap.begin() + (long)h, std::make_pair(e, was.second));
            if (was.first < s) gap.insert(gap.begin() + (long)h, std::make_pair(was.first, s));
            at = s;
            in_gap = true;
        }
        while (!in_gap) {
            const u32 cur = r->origin + r->used;
            at = align_up(cur, al);
            const u32 e = lay_unit(u.out, u.group, at, false);
            const std::pair<u32, u32> *hit = 0;
            for (size_t b = 0; b < r->blocks.size() && !hit; b++)
                if (r->blocks[b].first < (e > at ? e : at + 1) && r->blocks[b].second > at) hit = &r->blocks[b];
            if (!hit) { if (at > cur && !no_gap) gap.push_back(std::make_pair(cur, at)); break; }
            if (hit->first > cur) gap.push_back(std::make_pair(cur, hit->first));
            r->used = hit->second - r->origin;
        }
        const u32 end = lay_unit(u.out, u.group, at, true);
        const bool fits = in_gap || (end <= r->top && end >= r->origin);
        if (!fits && !must) { r->gaps = gaps0; r->used = used0; return false; }
        if (!fits && unfit.empty()) { unfit = unit_name(u); unfit_in = r; }
        if (!in_gap) r->used = end - r->origin;
        const std::vector<int> os = unit_outs(u);
        for (size_t k = 0; k < os.size(); k++) {
            OutSec &o = outs[os[k]];
            if (o.load == o.run || o.load.empty()) o.load = r->name;
            o.run = r->name;
        }
        return true;
    };
    auto range_at = [&](u32 a) -> Range * {
        for (size_t m = 0; m < cmd.mem.size(); m++)
            if (a >= cmd.mem[m].origin && a - cmd.mem[m].origin < cmd.mem[m].length) return &cmd.mem[m];
        return 0;
    };

    for (size_t k = 0; k < order.size(); k++) {
        const Unit &u = order[k];
        if (u.loadof >= 0) {                    /* where a UNION's member is loaded */
            OutSec &o = outs[u.loadof];
            Range *lr = cmd.range(o.load);
            if (!lr) { err = o.name + ": no memory range to load it in"; return false; }
            if (!prepare(u.loadof)) return false;
            const u32 at = align_up(lr->origin + lr->used, o.align);
            const u32 end = lay_out(o, at, false);
            if (end == at) continue;
            o.loadaddr = at;
            if (end > lr->top && unfit.empty()) { unfit = o.name; unfit_in = lr; }
            lr->used = end - lr->origin;
            continue;
        }
        const std::vector<int> members = unit_outs(u);
        for (size_t j = 0; j < members.size(); j++) if (!prepare(members[j])) return false;
        char hex[16];

        /*  1.16: bound to an address. It must be on the section's alignment, and clear of the others bound. */
        if (k < n_fixed) {
            const u32 at = u.group >= 0 ? cmd.groups[u.group].lp.addr : outs[u.out].fixed_addr;
            snprintf(hex, sizeof hex, "0x%08x", at);
            const u32 al = unit_align(u);
            /*  the address wins over the alignment, and lnk6x says so (o4) */
            if (al > 1 && at % al && !warned_fixed[unit_name(u)]) {
                warned_fixed[unit_name(u)] = true;
                fprintf(stderr, "lnk6x: warning: specific address %s overrides alignment of %u for \"%s\"\n", hex, (unsigned)al, unit_name(u).c_str());
            }
            const u32 end = lay_unit(u.out, u.group, at, true);
            if (end == at) {                     /* nothing in it: no address, as lnk6x shows it */
                for (size_t j = 0; j < members.size(); j++) outs[members[j]].addr = 0;
                continue;
            }
            Range *r = range_at(at);
            if (r) {
                /*  two bound to one place: the larger keeps it, and the link is refused for the other, in the
                 *  words of TI's linker (o1: .text and .fardata both > 0xC0000000) */
                for (size_t b = 0; b < bound.size(); b++)
                    if (bound[b].first.first < end && bound[b].first.second > at) {
                        char sz[2][16];
                        snprintf(sz[0], sizeof sz[0], "0x%x", (unsigned)(end - at));
                        snprintf(sz[1], sizeof sz[1], "0x%x", (unsigned)(bound[b].first.second - bound[b].first.first));
                        err = "program will not fit into available memory. placement with alignment fails for section \"" + unit_name(u) +
                              "\" size " + sz[0] + ", bound to " + hex + ": it overlaps with \"" + bound[b].second + "\", size " + sz[1] +
                              ", which is bound there too";
                        return false;
                    }
                bound.push_back(std::make_pair(std::make_pair(at, end), unit_name(u)));
                if (end > at) r->blocks.push_back(std::make_pair(at, end));
                if (end > r->origin + r->length && unfit.empty()) { unfit = unit_name(u); unfit_in = r; r->used = end - r->origin; }
            }
            continue;
        }
        /*  1.16: (HIGH) - from the top of the range down, on its alignment. */
        if (k < n_fixed + n_high) {
            const Place &pl = unit_place(u);
            Range *r = pl.names.empty() ? 0 : cmd.range(pl.names[0], pl.page);
            if (!r) { err = unit_name(u) + ": no memory range for it"; return false; }
            const u32 al = unit_align(u);
            const u32 probe = align_up(r->origin, al);
            const u32 size = lay_unit(u.out, u.group, probe, false) - probe;
            u32 at = r->top >= size ? r->top - size : r->origin;
            if (al > 1) at -= at % al;
            while (at >= al && at > r->origin && lay_unit(u.out, u.group, at, false) > r->top) at -= al;
            const u32 end = lay_unit(u.out, u.group, at, true);
            if ((at < r->origin + r->used || end > r->top) && unfit.empty()) { unfit = unit_name(u); unfit_in = r; }
            r->top = at;
            continue;
        }
        /*  1.16: split across its ranges (>>): the parts by size, each into the first range it fits in
         *  whole, the last range taking what is left (s3: .const.1 is ctab, exactly TINY's 0x100; the rest
         *  .const.2 in SHRAM, after everything else there). A piece that nothing went to is not in the
         *  image, and one piece alone keeps the section's name. A trampoline goes with its caller. */
        if (k >= first_split && k < first_held) {
            OutSec &s = outs[u.out];
            const size_t n = s.pieces.size();
            std::vector<int> body, tr;
            for (size_t p = 0; p < s.parts.size(); p++) (all[s.parts[p]]->tramp < 0 ? body : tr).push_back(s.parts[p]);
            std::vector<Range *> rg(n, (Range *)0);
            for (size_t i = 0; i < n; i++) {
                rg[i] = cmd.range(outs[s.pieces[i]].run);
                if (!rg[i]) { err = s.name + ": no memory range for it"; return false; }
            }
            std::vector<u32> cut(n, 0), base(n, 0), cur(n, 0);
            std::vector<std::vector<int> > in(n);
            for (int round = 0; round < 16; round++) {
                std::map<int, size_t> where;                       /* a part's index in `all` -> its piece */
                for (size_t i = 0; i < n; i++) { in[i].clear(); base[i] = cur[i] = align_up(rg[i]->origin + rg[i]->used, s.align); }
                for (size_t p = 0; p < body.size(); p++) {
                    const InSec *c = all[body[p]];
                    for (size_t i = 0; i < n; i++) {
                        const u32 at = align_up(cur[i], c->align);
                        if (i + 1 < n && (at + c->size > rg[i]->top - cut[i] || at + c->size < at)) continue;
                        in[i].push_back(body[p]); cur[i] = at + c->size; where[body[p]] = i;
                        break;
                    }
                }
                for (size_t t = 0; t < tr.size(); t++) {
                    const std::map<int, size_t>::const_iterator w = where.find(tramps[all[tr[t]]->tramp].caller);
                    const size_t i = w == where.end() ? n - 1 : w->second;
                    in[i].push_back(tr[t]);
                    cur[i] = align_up(cur[i], all[tr[t]]->align) + all[tr[t]]->size;
                }
                bool over = false;
                for (size_t i = 0; i + 1 < n; i++)
                    if (cur[i] > rg[i]->top) { cut[i] += cur[i] - rg[i]->top; over = true; }
                if (!over) break;
            }
            size_t used_pieces = 0, number = 0;
            for (size_t i = 0; i < n; i++) if (!in[i].empty()) used_pieces++;
            for (size_t i = 0; i < n; i++) {
                OutSec &pc = outs[s.pieces[i]];
                pc.parts = in[i];
                pc.hidden = in[i].empty();
                pc.addr = pc.size = 0;
                if (in[i].empty()) continue;
                u32 at = base[i];
                bool odd = false;
                for (size_t p = 0; p < in[i].size(); p++) {
                    InSec *c = all[in[i][p]];
                    at = align_up(at, c->align);
                    c->addr = c->load = at; c->out = s.pieces[i];
                    at += c->size;
                    if (c->tramp >= 0 && c->size == 16) odd = true;
                }
                pc.content = at;
                if (odd) at = base[i] + align_up(at - base[i], 32);
                pc.addr = base[i]; pc.size = at - base[i];
                ++number;
                pc.shown = used_pieces == 1 ? s.name : s.name + "." + std::to_string(number);
                if (at > rg[i]->top && unfit.empty()) { unfit = s.name; unfit_in = rg[i]; }
                rg[i]->used = at - rg[i]->origin;
            }
            s.addr = s.size = 0;
            continue;
        }

        if (u.group >= 0) {
            const SecSpec &g = cmd.groups[u.group];
            Range *r = 0;
            bool done = false;
            for (size_t q = 0; q < g.lp.names.size() && !done; q++) {
                Range *cand = cmd.range(g.lp.names[q], g.lp.page);
                if (!cand) continue;
                if (!r) r = cand;
                if (g.lp.names.size() > 1) done = put(u, cand, false, false);
            }
            if (!r) {                            /* a GROUP with no place: the first range with room */
                for (size_t m = 0; m < cmd.mem.size() && !r; m++) {
                    const u32 at = align_up(cmd.mem[m].origin + cmd.mem[m].used, unit_align(u));
                    if (lay_unit(u.out, u.group, at, false) - cmd.mem[m].origin <= cmd.mem[m].length) r = &cmd.mem[m];
                }
                if (!r) { err = unit_name(u) + ": no memory range for it"; return false; }
            }
            if (!done) put(u, r, false, true);
            continue;
        }

        OutSec &o = outs[u.out];
        Range *r = o.run.empty() ? 0 : cmd.range(o.run);
        const SecSpec *osp = o.spec >= 0 ? &cmd.secs[o.spec] : 0;
        if (o.parts.empty() && !o.reserve && !has_dots(osp)) {
            /*  An empty section still has an address when it holds bytes - a fill makes it
             *  initialised - and none at all when it does not. */
            o.addr = (o.progbits && r) ? r->origin : 0;
            continue;
        }
        if (o.parts.empty() && !has_dots(osp)) {     /* .stack, .sysmem: size without input */
            /*  1.8: one the file does not name goes beside .bss, as the unnamed data sections
             *  below do, or else into the first range with room - not into the first range
             *  whatever its size, which in TI's c6747.cmd is L1D, the data cache. */
            if (!r && o.unnamed) {
                for (size_t j = 0; j < outs.size() && !r; j++) {
                    if (outs[j].name != ".bss" || outs[j].unnamed || outs[j].run.empty()) continue;
                    Range *m = cmd.range(outs[j].run);
                    if (m && align_up(m->origin + m->used, 8) + o.reserve - m->origin <= m->length) { r = m; o.beside = ".bss"; }
                }
                for (size_t m = 0; m < cmd.mem.size() && !r; m++)
                    if (align_up(cmd.mem[m].origin + cmd.mem[m].used, 8) + o.reserve - cmd.mem[m].origin <= cmd.mem[m].length)
                        r = &cmd.mem[m];
                if (r) o.run = o.load = r->name;
            }
            if (!r) r = cmd.mem.empty() ? 0 : &cmd.mem[0];
            if (!r) { err = o.name + ": no memory range for it"; return false; }
            const Place &pl = unit_place(u);
            bool done = false;
            for (size_t q = 0; q < pl.names.size() && pl.names.size() > 1 && !done; q++) {
                Range *cand = cmd.range(pl.names[q], pl.page);
                if (cand) done = put(u, cand, true, false);
            }
            if (!done) put(u, r, true, true);
            continue;
        }
        if (!r) {
            /*  A section this command file never names - q12's `.mybss`, from a `.usect` -
             *  is allocated after the named ones, in the first range that still has room for
             *  it. q12 puts it at 0xC0000064, after `.neardata`, in the only range there is
             *  (the review's N12).
             *
             *  1.7: **an EABI section a COFF-era command file does not know goes with its relative**
             *  where the file names that one: .neardata, .data and .rodata with .bss (the data page
             *  the compiler reaches them through), .fardata with .far, .c6xabi.exidx and .extab with
             *  .const, .init_array with .cinit. The EVM-C6747 BSL's linker.cmd, written for CCS 3.3,
             *  puts all it names in SHAREDRAM, and the first range with room was the ARM's RAM at
             *  0xFFFF0000, where the DSP's program does not load. */
            static const char *const kin[][2] = {
                { ".neardata", ".bss" }, { ".data", ".bss" }, { ".rodata", ".bss" }, { ".fardata", ".far" },
                { ".c6xabi.exidx", ".const" }, { ".c6xabi.extab", ".const" }, { ".init_array", ".cinit" } };
            for (size_t kn = 0; kn < sizeof kin / sizeof kin[0] && !r; kn++) {
                if (o.name != kin[kn][0]) continue;
                for (size_t j = 0; j < outs.size() && !r; j++) {
                    if (outs[j].name != kin[kn][1] || outs[j].unnamed || outs[j].run.empty()) continue;
                    Range *m = cmd.range(outs[j].run);
                    if (!m) continue;
                    u32 at = align_up(m->origin + m->used, o.align);
                    if (lay_out(o, at, false) - m->origin <= m->length) { r = m; o.beside = kin[kn][1]; }
                }
            }
            for (size_t m = 0; m < cmd.mem.size() && !r; m++) {
                u32 at = align_up(cmd.mem[m].origin + cmd.mem[m].used, o.align);
                if (lay_out(o, at, false) - cmd.mem[m].origin <= cmd.mem[m].length) r = &cmd.mem[m];
            }
            if (!r) { err = o.name + ": no memory range for it"; return false; }
            o.run = o.load = r->name;
        }
        /*  1.16: type = DSECT and type = COPY take no memory: laid at the head of their range, as lnk6x
         *  shows them (a7c, a7d: 0x80000000, where .sysmem is), for their symbols to have addresses. */
        if (o.type_kind == SEC_DSECT || o.type_kind == SEC_COPY) {
            lay_unit(u.out, -1, align_up(r->origin, o.align), true);
            continue;
        }
        /*  1.16: `> A | B` - the first of them it fits in whole, asked at its turn (s2). */
        const Place &pl = unit_place(u);
        bool done = false;
        for (size_t q = 0; q < pl.names.size() && pl.names.size() > 1 && !done; q++) {
            Range *cand = cmd.range(pl.names[q], pl.page);
            if (cand) done = put(u, cand, false, false);
        }
        if (!done) put(u, r, false, true);
    }
    if (!unfit.empty()) {
        char b[200];
        snprintf(b, sizeof b, " - the program needs %lu bytes there and %s has %lu (%lu too many); %s is the first section without room",
                 (unsigned long)unfit_in->used, unfit_in->name.c_str(), (unsigned long)unfit_in->length,
                 (unsigned long)(unfit_in->used - unfit_in->length), unfit.c_str());
        err = unfit + ": does not fit in " + unfit_in->name + b;
        return false;
    }

    /*  **The static base is the start of the near data**: the lowest of .bss, .neardata, .rodata and
     *  .data where any live section addresses data from it (an SBR relocation) - m1-plain's
     *  .neardata, m4-asg's .data, with no .bss in either - and else .bss, or 0 where there is none:
     *  the hand-written probes have .data and .neardata, no DP access and lnk6x's 0 (q04, q19). */
    int sb = out_index(".bss");
    static_base = (sb >= 0) ? outs[sb].addr : 0;
    {
        bool sbr = false;
        for (size_t i = 0; i < all.size() && !sbr; i++) {
            const InSec *c = all[i];
            if (c->out < 0) continue;
            for (size_t r = 0; r < c->relocs.size() && !sbr; r++)
                sbr = c->relocs[r].type >= R_C6000_SBR_U15_B && c->relocs[r].type <= R_C6000_SBR_GOT_H16_W;
        }
        if (sbr) {
            static const char *const nearSecs[] = { ".bss", ".neardata", ".rodata", ".data", 0 };
            bool any = false;
            for (int k = 0; nearSecs[k]; k++) {
                const int oi = out_index(nearSecs[k]);
                if (oi < 0 || !outs[oi].size) continue;
                if (!any || outs[oi].addr < static_base) static_base = outs[oi].addr;
                any = true;
            }
            /*  1.16: and a section the command file collected near data into: `.hot : { isr.obj }` holds
             *  isr.obj's near COMMON, and lnk6x's static base is .hot's start (t5) */
            for (size_t oi = 0; oi < outs.size(); oi++) {
                const OutSec &o = outs[oi];
                if (o.spec < 0 || !cmd.secs[o.spec].has_list || !o.size || o.debug) continue;
                bool nearPart = false;
                for (size_t p = 0; p < o.parts.size() && !nearPart; p++) {
                    const std::string b = base_section(all[o.parts[p]]->name);
                    for (int k = 0; nearSecs[k] && !nearPart; k++) nearPart = b == nearSecs[k];
                }
                if (!nearPart) continue;
                if (!any || o.addr < static_base) static_base = o.addr;
                any = true;
            }
        }
    }
    set_linker_symbols();
    place_binit();

    std::map<std::string, std::pair<int, int> >::iterator e = defined.find(opt.entry);
    if (!sym_addr(e->second.first, e->second.second, entry_addr)) return false;
    return true;
}

/* ------------------------------------------------------------- the unwind index */

/*  **The index is one table the linker composes**, not the objects' sections laid end to
 *  end - read off lnk6x 7.4.4's fib, whose 58 entries are 34 of the objects' and 24 of the
 *  linker's own. Each entry is two words: a PREL31 to its function, and either a PREL31 to
 *  its .c6xabi.extab record, EXIDX_CANTUNWIND, or the unwind instructions themselves with
 *  the top bit set. lnk6x sorts them by function address - the unwinder finds a PC's entry
 *  by binary search - gives every run of code with no entry one that says cantunwind, at
 *  the run's first byte, and folds an entry into the one before it when both carry the
 *  same word: `__c6xabi_unwind_cpp_pr1` through `_pr4` sit behind `_pr0` under its
 *  83000207, and the objects' own cantunwind entries vanish into the runs. An entry
 *  covers the code up to the next entry's function, so the folding changes nothing the
 *  unwinder reads. The objects' entries were followed by eliminate() already, which is
 *  what keeps the personality routines and the extab records they name; here they are
 *  taken apart and their sections leave the image. Run once per allocation pass. */
namespace {
struct ExidxEntry {
    u32  fn;          /* the function's address */
    bool prel;        /* the second word is a PREL31 to `target`; else `word` as it stands */
    u32  target, word;
    /*  What fn and target were read from - kept, because an address taken here can still move:
     *  a map that names neither unwind section lays .c6xabi.extab after this table is composed. */
    int  fmod, tmod;
    u32  fsym, tsym;
    i32  fadd, tadd;
    bool alone;       /* the only entry of its section - the ones lnk6x folds */
    u32  unit, seq;   /* its section's code address, and its place in that section */
    int  src = -1;    /* index into `all` of the input index section it came from, or -1 */
    const InSec *code = 0;   /* the code a linker-made cantunwind entry covers */
    bool operator<(const ExidxEntry &o) const { return unit != o.unit ? unit < o.unit : seq < o.seq; }
};
} // namespace

bool Link::compose_exidx(OutSec &o)
{
    const int oi = (int)(&o - &outs[0]);
    if (exidx_input.empty() && exidx_in < 0) exidx_input = o.parts;

    /*  **An input index section is one unit, kept in its own order, and the units go by
     *  the address of the code each describes** - not every entry by its function. cpp11
     *  writes one `.c6xabi.exidx:.text` for all of a file's functions, and lnk6x 7.4.4 lays
     *  its 98 entries first and whole, four of them naming the runtime's own `std::exception`
     *  members at the far end of .text (their weak definitions in the file's .text lost to
     *  the library's), where sorting every entry by its function put those four last and
     *  the cbs C++ image 465 bytes of index away from lnk6x's. The runtime's one-entry
     *  sections sort the same either way. */
    std::vector<ExidxEntry> entries;
    std::map<std::pair<int, int>, bool> covered;    /* (module, code section) with an entry */
    for (size_t k = 0; k < exidx_input.size(); k++) {
        InSec *c = all[exidx_input[k]];
        c->out = -1;                                /* its bytes go into the composed table */
        if (c->link) covered[std::make_pair(c->module, (int)c->link)] = true;
        u32 unit = 0;
        if (c->link && c->link < mods[c->module].secs.size()) unit = mods[c->module].secs[c->link].addr;
        for (size_t at = 0; at + 8 <= c->data.size(); at += 8) {
            ExidxEntry e;
            e.fn = 0; e.prel = false; e.target = 0; e.word = rd32(&c->data[at + 4]);
            e.fmod = e.tmod = -1; e.fsym = e.tsym = 0; e.fadd = e.tadd = 0;
            e.alone = (c->data.size() == 8);
            e.unit = unit; e.seq = (u32)(at / 8); e.src = exidx_input[k];
            bool has_fn = false;
            for (size_t r = 0; r < c->relocs.size(); r++) {
                const Rel &rl = c->relocs[r];
                /*  Only the PREL31s: an entry also carries an R_C6000_NONE against its
                 *  personality routine, at offset 0, which is there to be followed by
                 *  eliminate() and writes nothing. */
                if ((rl.offset != at && rl.offset != at + 4) || rl.type != R_C6000_PREL31) continue;
                u32 S;
                if (!sym_addr(c->module, rl.sym, S)) return false;
                if (rl.offset == at) { e.fn = S + (u32)rl.addend; has_fn = true; e.fmod = c->module; e.fsym = rl.sym; e.fadd = rl.addend; }
                else { e.prel = true; e.target = S + (u32)rl.addend; e.tmod = c->module; e.tsym = rl.sym; e.tadd = rl.addend; }
            }
            if (!has_fn) { err = c->name + ": an unwind index entry names no function"; return false; }
            if (!c->link) e.unit = e.fn;
            entries.push_back(e);
        }
    }

    /* every placed piece of code, in address order, and a cantunwind for each run without one */
    std::vector<InSec *> code;
    for (size_t i = 0; i < outs.size(); i++) {
        if (!(outs[i].flags & SHF_EXECINSTR) || (int)i == oi) continue;
        for (size_t p = 0; p < outs[i].parts.size(); p++)
            if (all[outs[i].parts[p]]->size) code.push_back(all[outs[i].parts[p]]);
    }
    struct ByAddr { bool operator()(const InSec *a, const InSec *b) const { return a->addr < b->addr; } };
    std::stable_sort(code.begin(), code.end(), ByAddr());
    bool was = true;
    for (size_t k = 0; k < code.size(); k++) {
        bool has = covered.find(std::make_pair(code[k]->module, code[k]->index)) != covered.end();
        if (!has && was) {
            ExidxEntry e;
            e.fn = code[k]->addr; e.prel = false; e.target = 0; e.word = EXIDX_CANTUNWIND; e.alone = true;
            e.fmod = e.tmod = -1; e.fsym = e.tsym = 0; e.fadd = e.tadd = 0;
            e.unit = e.fn; e.seq = 0; e.code = code[k];
            entries.push_back(e);
        }
        was = has;
    }
    std::stable_sort(entries.begin(), entries.end());

    /*  The same word as the entry before, and not a pointer: one entry serves both. Only
     *  an entry that is its section's whole index is folded - cpp11 writes one section for
     *  all of a file's functions, and lnk6x keeps `main`'s entry behind `fib`'s identical
     *  one where it folds tdeh_cpp_abi.obj's one-entry sections into each other. */
    std::vector<ExidxEntry> kept;
    exidx_lines.clear();
    for (size_t k = 0; k < entries.size(); k++) {
        const ExidxEntry &e = entries[k];
        if (!kept.empty() && e.alone && !e.prel && !kept.back().prel && e.word == kept.back().word) continue;
        const u32 off = 8 * (u32)kept.size();
        if (e.src >= 0 && !exidx_lines.empty() && exidx_lines.back().in == e.src && exidx_lines.back().off + exidx_lines.back().size == off)
            exidx_lines.back().size += 8;
        else { ExidxLine ln; ln.in = e.src; ln.code = e.code; ln.off = off; ln.size = 8; exidx_lines.push_back(ln); }
        kept.push_back(e);
    }

    InSec *c;
    if (exidx_in < 0) {
        c = new InSec();
        c->name = ".c6xabi.exidx"; c->type = SHT_PROGBITS; c->flags = SHF_ALLOC | 0x80;
        c->align = 4; c->entsize = 8; c->module = lnk_mod; c->index = 0;
        c->live = true; c->dropped = false; c->exidx_synth = true;
        all.push_back(c);
        exidx_in = (int)all.size() - 1;
    } else c = all[exidx_in];
    c->out = oi;
    c->addr = c->load = 0;
    c->size = 8 * (u32)kept.size();
    c->data.assign(c->size, 0);
    c->relocs.clear();
    c->exidx_src.clear();
    for (size_t k = 0; k < kept.size(); k++) {
        /*  Carried as relocations of the linker's own, so fix_up writes them like any
         *  others once the table has an address: PREL31 in halfwords, the flag bit kept. Each
         *  names the symbol it was read from, resolved then and not now (exidx_src). */
        const ExidxEntry &e = kept[k];
        Rel r; r.offset = (u32)(8 * k); r.type = R_C6000_PREL31;
        r.sym = e.fsym; r.addend = e.fmod >= 0 ? e.fadd : (i32)e.fn;
        c->relocs.push_back(r); c->exidx_src.push_back(std::make_pair(e.fmod, e.fsym));
        if (e.prel) {
            r.offset += 4; r.sym = e.tsym; r.addend = e.tmod >= 0 ? e.tadd : (i32)e.target;
            c->relocs.push_back(r); c->exidx_src.push_back(std::make_pair(e.tmod, e.tsym));
        } else wr32(&c->data[8 * k + 4], e.word);
    }
    o.parts.clear();
    if (!kept.empty()) o.parts.push_back(exidx_in);
    if (o.align < 4) o.align = 4;
    return true;
}

bool Link::sym_addr(int mod, int sym, u32 &a)
{
    const Sym &y = mods[mod].syms[sym];
    /* the same rule as in eliminate: a name that is not the object's own is the table's */
    if ((y.info >> 4) != STB_LOCAL && !y.name.empty()) {
        std::map<std::string, std::pair<int, int> >::iterator d = defined.find(y.name);
        if (d != defined.end() &&
            (d->second.first != mod || d->second.second != sym))
            return sym_addr(d->second.first, d->second.second, a);
    }
    if (y.alias >= 0) {
        int am = mod, as = sym;
        resolve_alias(am, as);
        if (am != mod || as != sym) return sym_addr(am, as, a);
    }
    if (y.shndx == SHN_ABS) { a = y.value; return true; }
    if (y.shndx == SHN_UNDEF) {
        if ((y.info >> 4) == STB_WEAK) { a = 0; return true; }
        err = "unresolved symbol: " + y.name; return false;
    }
    if (y.shndx >= mods[mod].secs.size()) { err = y.name + ": names no section"; return false; }
    const InSec &c = mods[mod].secs[y.shndx];
    if (!c.live) { err = y.name + ": in a section that was eliminated"; return false; }
    a = c.addr + y.value;
    return true;
}

/* ------------------------------------------------------------- far-call trampolines */

/*  A trampoline is to a place - an input section and an offset - not to an address, which
 *  moves with every pass of the layout. */
int Link::tramp_for(int tm, int tsec, u32 toff, u32 P, bool shortForm) const
{
    for (size_t t = 0; t < tramps.size(); t++) {
        const Tramp &r = tramps[t];
        const InSec *c = all[r.in];
        if (r.tmod == tm && r.tsec == tsec && r.toff == toff && r.shortForm == shortForm && c->out >= 0 &&
            pcr_s21_reaches(P, c->addr))
            return (int)t;
    }
    return -1;
}

void Link::retarget_tramps()
{
    for (size_t t = 0; t < tramps.size(); t++) {
        Tramp &r = tramps[t];
        const Module &m = mods[r.tmod];
        r.target = (r.tsec > 0 && r.tsec < (int)m.secs.size()) ? m.secs[r.tsec].addr + r.toff : r.toff;
    }
}

/*  The symbol a relocation names, followed to its definition as sym_addr follows it. */
void Link::callee_of(int mod, u32 sym, int &tm, int &ts) const
{
    tm = mod; ts = (int)sym;
    const Sym &y = mods[mod].syms[sym];
    if ((y.info >> 4) != STB_LOCAL && !y.name.empty()) {
        std::map<std::string, std::pair<int, int> >::const_iterator d = defined.find(y.name);
        if (d != defined.end()) { tm = d->second.first; ts = d->second.second; }
    }
    resolve_alias(tm, ts);
}

/*  **lnk6x decides a call as it lays the caller's section out**, so a callee in an output
 *  section laid later has no address yet and gets a trampoline however near it lands: q20's
 *  call to .mycode, unnamed and so laid after .text, goes through $Tramp$S$$near, 0x38
 *  bytes from its target - and q29's to a *named* section laid after .text by size, so it is
 *  the order of allocation. */
bool Link::wants_tramp(const InSec *c, u32 P, u32 V, int tm, int ts) const
{
    if (!pcr_s21_reaches(P, V)) return true;
    const Sym &t = mods[tm].syms[ts];
    if (t.shndx == SHN_UNDEF || t.shndx >= mods[tm].secs.size()) return false;
    int co = mods[tm].secs[t.shndx].out;
    if (co < 0 || co == c->out) return false;
    return outs[co].rank > outs[c->out].rank;
}

/*  One pass over every PCR_S21 in the placed code. A branch that needs no trampoline, or
 *  reaches one to its callee, is left; for the rest, one trampoline per callee per pass - the
 *  next call to the same callee may well reach it once it has an address, and the next pass
 *  asks. **Made in descending order of each callee's lowest call** and **named by that call's
 *  symbol**: q28's faraway2 (called at 0x4) goes before faraway (0x0 and 0x8), and q23's
 *  shared one is $Tramp$S$$faralias, the name only its call at 0x0 used. */
/*  **Whether the calling object is compiled C**, which is what decides the trampoline's form: lnk6x
 *  sends a compiled caller's far call through B31, which the ABI leaves free across a call (m3-place,
 *  8.2.2 and 7.4.4), and a hand-written one through B10, saved and restored around it (q15-q28). What
 *  tells the two apart in the object is its build attributes: cl6x writes Tag_ABI_wchar_t (6) for a C
 *  or C++ file and never for assembly. */
static bool compiled_caller(const Module &m)
{
    for (size_t si = 0; si < m.secs.size(); si++) {
        const InSec &c = m.secs[si];
        if (c.type != SHT_C6000_ATTRIBUTES || c.data.size() < 6 || c.data[0] != 'A') continue;
        size_t at = 1;
        while (at + 4 <= c.data.size()) {
            const u32 len = rd32(&c.data[at]);
            if (len < 4 || at + len > c.data.size()) break;
            const size_t end = at + len;
            size_t v = at + 4;
            std::string vendor;
            while (v < end && c.data[v]) vendor += (char)c.data[v++];
            v++;
            if (vendor == "c6xabi") {
                while (v + 5 <= end) {                  /* sub-subsections: tag, length, attributes */
                    const u8 kind = c.data[v];
                    const u32 sl = rd32(&c.data[v + 1]);
                    if (sl < 5 || v + sl > end) break;
                    for (size_t q = v + 5; kind == 1 && q < v + sl; ) {
                        u32 tag = 0, sh = 0;
                        do { tag |= (u32)(c.data[q] & 0x7F) << sh; sh += 7; } while (c.data[q++] & 0x80 && q < v + sl);
                        if (tag == 6) return true;
                        if (tag == 32 || tag == 67) { while (q < v + sl && c.data[q]) q++; q++; continue; }   /* strings */
                        while (q < v + sl && (c.data[q++] & 0x80)) {}                                        /* the value */
                    }
                    v += sl;
                }
            }
            at = end;
        }
    }
    return false;
}

/*  1.16: **and its output section must hold code alone** for the B31 form. Where the command file puts data
 *  among the code - `.hot : { *<printf.obj>(.text) two.obj(.const) }` - lnk6x sends every far call of that
 *  section through B10, 32 bytes each (x9, f5), and through B31, 16 bytes, without the .const (x6, x10) or
 *  with uninitialised data there (c4: `*(.far)`). A
 *  branch that is no CALLP makes no difference (x1: a compiled tail call, `B two`, 16 bytes). */
bool Link::short_call(const InSec *c, const Rel &) const
{
    if (!compiled(c->module)) return false;
    const int oi = c->home >= 0 ? c->home : c->out;
    if (oi < 0) return false;
    if (pure_code.size() < outs.size()) pure_code.resize(outs.size(), -1);
    if (pure_code[oi] < 0) {
        pure_code[oi] = 1;
        for (size_t p = 0; p < outs[oi].parts.size() && pure_code[oi]; p++)
            if (!(all[outs[oi].parts[p]]->flags & SHF_EXECINSTR) && all[outs[oi].parts[p]]->type != SHT_NOBITS) pure_code[oi] = 0;
    }
    return pure_code[oi] != 0;
}

bool Link::compiled(int mod) const
{
    if (compiled_mods.size() < mods.size()) compiled_mods.resize(mods.size(), -1);
    if (compiled_mods[mod] < 0) compiled_mods[mod] = compiled_caller(mods[mod]) ? 1 : 0;
    return compiled_mods[mod] != 0;
}

/*  **One trampoline per callee and form**: a compiled caller's goes through B31, a hand-written one's
 *  through B10, and lnk6x never sends one kind through the other's, whichever call comes first (q43-form,
 *  the compiled call lower; e26's acall, the hand-written one higher). Each form is ordered, named and
 *  placed by its own calls, as one callee alone is. */
bool Link::trampolines(bool &added)
{
    added = false;
    retarget_tramps();
    struct Far { u32 P; int in; u32 V; u32 sym; int tm, ts; bool form; };
    std::vector<Far> far;
    for (size_t i = 0; i < all.size(); i++) {
        InSec *c = all[i];
        if (c->data.empty() || c->out < 0 || c->tramp >= 0 || c->exidx_synth) continue;
        for (size_t r = 0; r < c->relocs.size(); r++) {
            const Rel &rl = c->relocs[r];
            if (rl.type != R_C6000_PCR_S21) continue;
            u32 S;
            if (!sym_addr(c->module, rl.sym, S)) return false;
            u32 V = S + (u32)rl.addend, P = c->addr + rl.offset;
            Far f; f.P = P; f.in = (int)i; f.V = V; f.sym = rl.sym;
            callee_of(c->module, rl.sym, f.tm, f.ts);
            f.form = short_call(c, rl);
            if (!wants_tramp(c, P, V, f.tm, f.ts) ||
                tramp_for(f.tm, mods[f.tm].syms[f.ts].shndx, mods[f.tm].syms[f.ts].value, P, f.form) >= 0) continue;
            far.push_back(f);
        }
    }
    /*  1.16: --trampolines=off - none is made, and a call out of reach is refused, with its place */
    if (!opt.tramp) {
        size_t k = 0, n = 0;
        for (size_t i = far.size(); i-- > 0; ) if (!pcr_s21_reaches(far[i].P, far[i].V)) { k = i; n++; }
        if (!n) return true;
        std::swap(far[0], far[k]);
        far.resize(n > 1 ? 2 : 1);
        const InSec *c = all[far[0].in];
        const Sym &y = mods[c->module].syms[far[0].sym];
        char b[96];
        snprintf(b, sizeof b, "+0x%x, address 0x%08x", (unsigned)(far[0].P - c->addr), (unsigned)far[0].P);
        err = "--trampolines=off: the call to " + (y.name.empty() ? std::string("a local label") : "\"" + y.name + "\"") + " at " +
              mods[c->module].name + "(" + c->name + ")" + b + " does not reach it, and wants a trampoline" +
              (n > 1 ? " (" + std::to_string(n) + " such calls)" : std::string());
        return false;
    }
    struct ByP { bool operator()(const Far &a, const Far &b) const { return a.P < b.P; } };
    std::stable_sort(far.begin(), far.end(), ByP());
    /* per callee and form: the lowest call names and orders it; the highest is the caller it follows */
    std::map<std::pair<u32, bool>, size_t> lowest, highest;
    for (size_t k = 0; k < far.size(); k++) {
        const std::pair<u32, bool> key(far[k].V, far[k].form);
        if (!lowest.count(key)) lowest[key] = k;
        highest[key] = k;
    }
    for (size_t kk = far.size(); kk-- > 0; ) {
        const std::pair<u32, bool> key(far[kk].V, far[kk].form);
        if (lowest[key] != kk) continue;
        const Far &f = far[kk];
        const Far &h = far[highest[key]];
        /*  Its own section has one already and still cannot reach it - a caller past 4 MB.
         *  Another would be no nearer: fix_up refuses it by name, and the loop ends. */
        bool own = false;
        for (size_t t = 0; t < tramps.size() && !own; t++)
            own = tramps[t].tmod == f.tm && tramps[t].tsec == (int)mods[f.tm].syms[f.ts].shndx &&
                  tramps[t].toff == mods[f.tm].syms[f.ts].value && tramps[t].shortForm == f.form && tramps[t].caller == h.in;
        if (own) continue;
        InSec *caller = all[h.in];
        const Module &m = mods[all[f.in]->module];
        Tramp t;
        t.target = f.V;
        /*  Named by the symbol the call was written against: q15's CALLP names `faraway`,
         *  q25's a local label, `localfar`. */
        const Sym &y = m.syms[f.sym];
        std::string nm = y.name;
        if (nm.empty() && y.shndx < m.secs.size()) nm = m.secs[y.shndx].name;
        t.name = "$Tramp$S$$" + nm;
        t.caller = h.in;
        /*  The map names the callee by its input section and offset, `$.fartext:q15-far.obj$0x0`. */
        t.tmod = f.tm; t.tsec = mods[f.tm].syms[f.ts].shndx; t.toff = mods[f.tm].syms[f.ts].value;
        InSec *c = new InSec();
        c->name = t.name; c->type = SHT_PROGBITS; c->flags = SHF_ALLOC | SHF_EXECINSTR;
        /*  1.16: **a compiled caller's is 16 bytes, and they are laid 16 apart** - lnk6x's t8 has four at
         *  0x2220, 0x2230, 0x2240 and 0x2250, and pads the section's end to a fetch packet; each was 32 bytes
         *  here, the second half padding. The B10 form is 32. */
        t.shortForm = f.form;
        c->size = t.shortForm ? 16 : 32; c->align = c->size; c->entsize = 0;
        c->data.assign(c->size, 0);
        { u8 code[32]; tramp_code(code, f.V, 0, t.shortForm); memcpy(&c->data[0], code, c->size); }
        /*  In the callee's module: q24's in q24-two-b.obj, which defines faraway, though q24-two-a.obj's
         *  call is the lower; q43-form's two both in q43-form-asm.obj, the compiled caller's included. */
        c->module = f.tm; c->index = -1;
        c->live = true; c->out = caller->out; c->addr = c->load = 0;
        c->home = caller->home >= 0 ? caller->home : caller->out;      /* a split section's parts are its shell's */
        c->tramp = (int)tramps.size();
        all.push_back(c);
        t.in = (int)all.size() - 1;
        outs[c->home].parts.push_back(t.in);
        tramps.push_back(t);
        added = true;
    }
    return true;
}

bool Link::layout()
{
    laid_out = true;                             /* 1.9: a refused link's map has sections to show from here on */
    if (!allocate()) return false;
    for (;;) {
        bool added = false;
        if (!trampolines(added)) return false;
        if (!added) return true;
        if (!allocate()) return false;
    }
}

bool Link::fix_up(bool check_range)
{
    /*  Every relocation out of range is named before the link stops, not only the first. */
    int bad = 0;
    err.clear();
    reloc_tally.clear();                        /* 1.9: the map's, from the last pass */
    retarget_tramps();
    for (size_t t = 0; t < tramps.size(); t++) {
        tramps[t].calls.clear();
        u8 code[32];
        tramp_code(code, tramps[t].target, all[tramps[t].in]->addr, tramps[t].shortForm);
        memcpy(&all[tramps[t].in]->data[0], code, all[tramps[t].in]->data.size());
    }
    for (size_t i = 0; i < all.size(); i++) {
        InSec *c = all[i];
        if (c->data.empty() || c->out < 0) continue;
        for (size_t r = 0; r < c->relocs.size(); r++) {
            const Rel &rl = c->relocs[r];
            if (rl.offset + reloc_width(rl.type) > c->data.size()) { err = c->name + ": a relocation falls past its section"; return false; }
            /*  A relocation of the linker's own - the unwind index it composed - is against the
             *  symbol exidx_src names, or, where that is none, its addend is the address itself. */
            u32 S = 0;
            i32 A = rl.addend;
            if (!c->exidx_synth && !sym_addr(c->module, rl.sym, S)) {
                if (!outs[c->out].debug) return false;
                S = 0; err.clear();                  /* a line-table row of a section that was eliminated */
            }
            if (c->exidx_synth && r < c->exidx_src.size() && c->exidx_src[r].first >= 0 &&
                !sym_addr(c->exidx_src[r].first, c->exidx_src[r].second, S)) return false;
            /*  A far call goes to its trampoline instead. */
            int ctm, cts;
            if (rl.type == R_C6000_PCR_S21 && !c->exidx_synth && c->tramp < 0 &&
                (callee_of(c->module, rl.sym, ctm, cts),
                 wants_tramp(c, c->addr + rl.offset, S + (u32)A, ctm, cts))) {
                int t = tramp_for(ctm, mods[ctm].syms[cts].shndx, mods[ctm].syms[cts].value, c->addr + rl.offset,
                                  short_call(c, rl));
                /*  Only a branch out of reach is sent there: q20's call to .mycode made a
                 *  trampoline and the map lists it, but the CALLP goes straight to `near`. */
                if (t >= 0) {
                    tramps[t].calls.push_back(std::make_pair((int)i, rl.offset));
                    if (!pcr_s21_reaches(c->addr + rl.offset, S + (u32)A)) { S = all[tramps[t].in]->addr; A = 0; }
                }
            }
            {
                std::pair<u32, std::vector<std::string> > &t = reloc_tally[rl.type];
                t.first++;
                const std::string &mn = mods[c->module].name;
                if (t.second.empty() || t.second.back() != mn) {
                    if (std::find(t.second.begin(), t.second.end(), mn) == t.second.end()) t.second.push_back(mn);
                }
            }
            /*  A marker (ALIGN, FPHEAD, NOCMP) or R_C6000_NONE writes nothing, and its place may be the section's
             *  very end: a code section closed by `.align 32` on a boundary carries an ALIGN whose offset is the
             *  section's size, where `c->data[rl.offset]` is past the last byte. Counted above, then left. */
            if (reloc_width(rl.type) == 0) continue;
            std::string e2; bool range = false;
            if (!apply_reloc(rl.type, &c->data[rl.offset], c->addr + rl.offset, S, A, static_base, e2, range)) {
                if (!range) { err = c->name + ": " + e2; return false; }
                if (!check_range) {                  /* write it masked; the next pass decides */
                    apply_reloc_unchecked(rl.type, &c->data[rl.offset], c->addr + rl.offset, S, A, static_base);
                    continue;
                }
                /*  Named the way lnk6x's own diagnostics name a place: the symbol, the
                 *  relocation, the object and section and offset, then what did not fit. A
                 *  far call wants a trampoline, which this linker does not write yet
                 *  (docs/known.md has lnk6x's). */
                const Module &m = mods[c->module];
                std::string who;
                if (c->exidx_synth) who = "the unwind index";
                else {
                    const Sym &y = m.syms[rl.sym];
                    if (!y.name.empty()) who = "\"" + y.name + "\"";
                    else if (y.shndx < m.secs.size()) who = "section " + m.secs[y.shndx].name;
                    else who = "symbol " + std::to_string(rl.sym);
                }
                char b[160];
                snprintf(b, sizeof b, " (0x%08x) at %s(%s)+0x%x, address 0x%08x: ",
                         S + (u32)A, m.name.c_str(), c->name.c_str(),
                         (unsigned)rl.offset, (unsigned)(c->addr + rl.offset));
                if (!err.empty()) err += "\nlnk6x: ";
                err += std::string("relocation ") + reloc_name(rl.type) + " to " + who + b + e2;
                if (rl.type == R_C6000_PCR_S21) err += " - and its trampoline is out of reach too";
                ++bad;
            }
        }
    }
    return bad == 0;
}

/* ------------------------------------------------------------- .cinit, --rom_model */

/*  **Which uninitialised sections the boot zeroes.** TI's linker zero-fills every writable
 *  NOBITS section but those it leaves to their owners - the stack, the heap, the CIO buffer,
 *  the program's arguments, and the sections asked not to be initialised. Not .bss and .far
 *  alone: a DATA_SECTION object, `hot[]` in `.hotdata`, has its zero-init record in lnk6x
 *  7.4.4's table (int3mb, 2026-12-21: 4 records, where this wrote 3). */
bool zero_filled_section(const std::string &name)
{
    const std::string b = base_section(name);
    if (b == ".stack" || b == ".sysmem" || b == ".cio" || b == ".args") return false;
    return name.compare(0, 10, ".TI.noinit") != 0 && name.compare(0, 14, ".TI.persistent") != 0;
}


namespace {

/*  **lnk6x's escape byte is the least frequent value in the data, the smallest on a tie**
 *  - which is the smallest absent value whenever one is absent: 0x00 for q05 (44 33 22 11),
 *  0x40 for q18. The review's probe holds every value 0..255 and 7.4.4 picks 0x0A, the
 *  smallest of those that occur once. */
u8 escape_for(const std::vector<u8> &d)
{
    size_t n[256];
    for (int i = 0; i < 256; i++) n[i] = 0;
    for (size_t i = 0; i < d.size(); i++) n[d[i]]++;
    int best = 0;
    for (int i = 1; i < 256; i++) if (n[i] < n[best]) best = i;
    return (u8)best;
}

/*  The rle24 stream `__TI_decompress_rle_core` reads (rts6740 7.4.4, read off dis6x): the
 *  escape byte, then literals, and the escape introducing a count. A count of 1 to 3 is
 *  that many copies of the escape itself and no value follows; 4 to 255 is a run of the
 *  value after it; 0 is the long form - a 16-bit big-endian length, a run of 256 to 65535,
 *  or, when that is below 256, the top of a 24-bit one with two more bytes - then the
 *  value. A long length of 0 ends the stream: `E 00 00 00`, four bytes (q18).
 *
 *  A run costs three bytes and saves one per byte beyond that, so four identical bytes are
 *  where it starts to pay; below that literals are shorter (q18, and the review's probe:
 *  `04 04 00` for four zeros, three zeros left as literals). */
void rle24_encode(const std::vector<u8> &d, u8 E, std::vector<u8> &out)
{
    out.push_back(E);
    size_t i = 0;
    while (i < d.size()) {
        size_t j = i;
        while (j < d.size() && d[j] == d[i] && j - i < 0xFFFFFF) j++;
        size_t run = j - i;
        const u8 v = d[i];
        if (v == E && run < 4) {                      /* the escape itself, 1 to 3 times */
            out.push_back(E); out.push_back((u8)run);
        } else if (run < 4) {
            for (size_t k = 0; k < run; k++) out.push_back(v);
        } else if (run < 256) {
            out.push_back(E); out.push_back((u8)run); out.push_back(v);
        } else if (run < 65536) {                     /* 300 x 7 is 0a 00 01 2c 07 */
            out.push_back(E); out.push_back(0);
            out.push_back((u8)(run >> 8)); out.push_back((u8)run); out.push_back(v);
        } else {                                      /* 70,000 x 0 is 0a 00 00 01 11 70 00 */
            out.push_back(E); out.push_back(0);
            out.push_back(0); out.push_back((u8)(run >> 16));
            out.push_back((u8)(run >> 8)); out.push_back((u8)run); out.push_back(v);
        }
        i = j;
    }
    out.push_back(E);
    out.push_back(0);
    out.push_back(0);
    out.push_back(0);
}

/*  1.16: the LZSS stream __TI_decompress_lzss reads (TI's copy_decompress_lzss.c, and RTS6x's): a flag byte
 *  for the eight items after it, lowest bit first - 1 a byte as it is, 0 two bytes that say "copy from what
 *  is already written": twelve bits of how far back less one, four of the length less three; a length field
 *  of 15 is 18 and more, the rest in one byte (to 127) or two (the low seven bits with 0x80, then the high).
 *  A distance field of 4095 ends the stream. The longest match is taken at each place; TI's own packer may
 *  choose otherwise, so an image's bytes need not be TI's, only what they unpack to. */
void lzss_encode(const std::vector<u8> &d, std::vector<u8> &out)
{
    const size_t n = d.size();
    std::vector<int> head(1 << 16, -1), prev(n ? n : 1, -1);
    auto key = [&](size_t i) { return (size_t)(((d[i] << 8) ^ (d[i + 1] << 4) ^ d[i + 2]) & 0xFFFF); };
    auto enter = [&](size_t i) { if (i + 2 < n) { const size_t k = key(i); prev[i] = head[k]; head[k] = (int)i; } };
    size_t flag_at = 0;
    int items = 8;
    auto item = [&](bool literal) {
        if (items == 8) { flag_at = out.size(); out.push_back(0); items = 0; }
        if (literal) out[flag_at] |= (u8)(1 << items);
        items++;
    };
    size_t i = 0;
    while (i < n) {
        size_t best = 0, dist = 0;
        if (i + 2 < n) {
            int tries = 256;
            for (int c = head[key(i)]; c >= 0 && i - (size_t)c <= 4095 && tries--; c = prev[c]) {
                size_t l = 0;
                while (i + l < n && d[(size_t)c + l] == d[i + l] && l < 18 + 0x3FFF) l++;
                if (l > best) { best = l; dist = i - (size_t)c; }
            }
        }
        if (best < 3) { item(true); out.push_back(d[i]); enter(i); i++; continue; }
        item(false);
        const u32 off = (u32)dist - 1;
        const u32 lf = best >= 18 ? 15u : (u32)best - 3;
        out.push_back((u8)(off >> 4));
        out.push_back((u8)(((off & 15) << 4) | lf));
        if (best >= 18) {
            const u32 more = (u32)best - 18;
            if (more < 128) out.push_back((u8)more);
            else { out.push_back((u8)((more & 0x7F) | 0x80)); out.push_back((u8)(more >> 7)); }
        }
        for (size_t k = 0; k < best; k++) enter(i + k);
        i += best;
    }
    item(false);
    out.push_back(0xFF);
    out.push_back(0xF0);
}

} // namespace

/*  1.16: `fill = n` - what a section's holes hold, and the whole of a filled range's unused stretch: the
 *  value as four bytes, low first, over and over from the section's start (d1, d3: 0x11223344 is 44 33 22 11,
 *  0xCAFE is fe ca 00 00). The padding after its last input or hole is not filled (d2). */
void Link::fill_bytes(const OutSec &o, u8 *d) const
{
    if (!o.has_fill || !o.fill || o.content <= o.addr) return;
    const u32 n = o.content - o.addr < o.size ? o.content - o.addr : o.size;
    for (u32 k = 0; k < n; k++) d[k] = (u8)(o.fill >> (8 * (k & 3)));
}

/*  **The load images, and room for the table that drives them.** Under --rom_model an
 *  initialised writable section is not in the image at its run address: its bytes go into
 *  .cinit as a load image and the section itself becomes SHT_NOBITS, which is what q05's
 *  `.data` is. This runs before allocation because .cinit's size moves everything after it.
 */
bool Link::compose_cinit()
{
    cinit_recs.clear();
    cinit_handlers.clear();
    std::vector<u8> image;
    /*  What .cinit is made of before it is laid out: a load image, the handler table
     *  (out -1) or a zero-fill record. */
    struct Piece { std::vector<u8> bytes; u32 align; int out; bool zero = false, copy = false, lzss = false; };
    std::vector<Piece> pieces;

    /*  **An uninitialised .bss or .far is zeroed through .cinit too** - .cio, also
     *  uninitialised, is not. 7.4.4 zeroes it with __TI_zero_init and an 8-byte record;
     *  8.2.2 writes an rle image of zeros, 9 bytes for a word and 0xD for 0x20000 (q31-q33,
     *  both linkers). A zero section is one that the zero handler was pulled for (7.4.4,
     *  zero_root), or any such section at all (8.2.2). */
    std::vector<int> zero_outs;
    /*  1.16: --zero_init=off leaves them alone, and so does type = NOINIT; under --cinit_compression=off and
     *  =lzss 8.2.2 too writes the 8-byte records (cz). */
    const int mode = opt.cinit_compression;
    if ((zero_root || (!opt.cgt744 && mode == 0)) && opt.zero_init)
        for (size_t oi = 0; oi < outs.size(); oi++) {
            const OutSec &o = outs[oi];
            if ((o.flags & SHF_ALLOC) && (o.flags & SHF_WRITE) && o.type == SHT_NOBITS && o.size && o.type_kind == SEC_NORMAL &&
                zero_filled_section(o.name)) zero_outs.push_back((int)oi);
        }
    const bool zero_records = (opt.cgt744 || mode != 0) && !zero_outs.empty();
    /*  What the boot initialises from .cinit: a writable section with bytes - and .rodata, read-only and
     *  near, which lnk6x makes NOBITS with a record all the same (the review's 18). Not code, whatever its
     *  name (.farcode is writable by its name, and loaded in place: 17), not .TI.persistent, which is loaded
     *  in place so that it outlives a restart (15), nor a section of type = NOINIT. */
    auto through_cinit = [&](const OutSec &o) {
        if (!(o.flags & SHF_ALLOC) || o.size == 0 || (o.flags & SHF_EXECINSTR) || o.type_kind != SEC_NORMAL) return false;
        if (!(o.flags & SHF_WRITE) && o.name != ".rodata") return false;
        if (o.name == ".cinit" || o.name == ".args" || o.name == ".init_array") return false;
        if (o.name.compare(0, 14, ".TI.persistent") == 0) return false;
        return !o.apart();                        /* copied by the program, not by .cinit */
    };

    /*  **The handler table is in the command file's order of the sections that need
     *  each handler**: the first that wants an rle image enters rle24 and none as a pair,
     *  the first that wants a zero record enters __TI_zero_init. 7.4.4's kernels name .far
     *  before .fardata in C6747.cmd and put zero_init at 0; hello.c and the Compiler++
     *  harness have a .data, named before .far, and put rle24 at 0, none 1, zero_init 2;
     *  q31-q33-744 under flat.cmd (.bss and .far before .fardata) put zero_init at 0. 8.2.2's
     *  table is rle24 then none in every image. */
    for (size_t oi = 0; oi < outs.size() && zero_records && mode == 0; oi++) {
        const OutSec &o = outs[oi];
        if (!through_cinit(o)) continue;
        const bool zero = std::find(zero_outs.begin(), zero_outs.end(), (int)oi) != zero_outs.end();
        if (o.type == SHT_PROGBITS && cinit_handlers.empty()) {
            cinit_handlers.push_back("__TI_decompress_rle24");
            cinit_handlers.push_back("__TI_decompress_none");
        } else if (zero && std::find(cinit_handlers.begin(), cinit_handlers.end(), "__TI_zero_init") == cinit_handlers.end())
            cinit_handlers.push_back("__TI_zero_init");
    }
    /*  1.16: --cinit_compression=off: __TI_zero_init, __TI_decompress_none; =lzss: __TI_zero_init,
     *  __TI_decompress_lzss, __TI_decompress_none (cz, 8.2.2) - the zero handler only where it has a record. */
    if (mode != 0) {
        if (zero_records) cinit_handlers.push_back("__TI_zero_init");
        if (mode == 2) cinit_handlers.push_back("__TI_decompress_lzss");
        cinit_handlers.push_back("__TI_decompress_none");
    } else
    if (cinit_handlers.empty() || cinit_handlers[0] == "__TI_zero_init") {
        cinit_handlers.push_back("__TI_decompress_rle24");
        cinit_handlers.push_back("__TI_decompress_none");
    }
    u8 rle_index = 0, none_index = 1, zero_index = 0;
    for (size_t h = 0; h < cinit_handlers.size(); h++) {
        if (cinit_handlers[h] == "__TI_decompress_rle24" || cinit_handlers[h] == "__TI_decompress_lzss") rle_index = (u8)h;
        if (cinit_handlers[h] == "__TI_decompress_none") none_index = (u8)h;
        if (cinit_handlers[h] == "__TI_zero_init") zero_index = (u8)h;
    }

    /*  **The records go in descending size of the section**, not in output-section order:
     *  7.4.4's isort puts .fardata (0x320) before .neardata (4), though .neardata is the
     *  lower, and the Compiler++ harness runs .fardata 0x6F0, .data 0x74, .neardata 0x1C. */
    std::vector<std::pair<u32, size_t> > by_size;
    for (size_t oi = 0; oi < outs.size(); oi++) by_size.push_back(std::make_pair(~outs[oi].size, oi));
    std::stable_sort(by_size.begin(), by_size.end());
    for (size_t bi = 0; bi < by_size.size(); bi++) {
        const size_t oi = by_size[bi].second;
        OutSec &o = outs[oi];
        /*  .args is the loader's to fill: 7.4.4 keeps it PROGBITS under --rom_model (iop.map), and
         *  .init_array is loaded as it is, the startup reading it before .cinit is copied (cbs).
         *  Nor one the command file loads apart from where it runs: its load image is its own, in the
         *  load range, and the program copies it (m3-place's .fastdata has no record in lnk6x's table) */
        if (!through_cinit(o)) continue;
        const bool zero = std::find(zero_outs.begin(), zero_outs.end(), (int)oi) != zero_outs.end();
        if (o.type != SHT_PROGBITS && !(zero && !zero_records)) continue;

        /*  The section's bytes, laid out as they will be at run time. A hole between two
         *  contributions is zero, as it is in the image - and a zero section under 8.2.2 is
         *  all hole, its image the rle stream of that many zeros (q31: 00 01 01 04 00 01 00 00 00). */
        std::vector<u8> d(o.size, 0);
        if (o.type == SHT_PROGBITS) fill_bytes(o, &d[0]);
        for (size_t k = 0; k < o.parts.size() && o.type == SHT_PROGBITS; k++) {
            InSec *c = all[o.parts[k]];
            if (c->data.empty()) continue;
            u32 at = c->addr - o.addr;
            if (at + c->data.size() > d.size()) { err = o.name + ": a part lands outside it"; return false; }
            memcpy(&d[at], &c->data[0], c->data.size());
        }

        Piece pc;
        pc.out = (int)oi;
        pc.align = opt.cgt744 ? 4 : 1;            /* q18's second image begins at 0x49; 7.4.4 aligns each to 4 (m4-asg-744) */
        pc.bytes.push_back(rle_index);            /* the handler index, rle24 */
        bool lzss = false;
        if (mode == 2) { lzss_encode(d, pc.bytes); lzss = true; }
        else rle24_encode(d, escape_for(d), pc.bytes);
        /*  **A copy where the runs do not pay**: data with no runs - int3mb's 256 KB of random
         *  words - grows under rle24 (0x40427 for 0x40320), and lnk6x 7.4.4 writes it as
         *  __TI_decompress_none's record instead: the index, three bytes of padding, the length
         *  as a word, then the bytes (`compression=copy`, load 0x40324 for 0x4031c). At the tie too: an
         *  rle image of exactly the copy's size is written as the copy, by both versions (q42-copy-tie). */
        if (mode == 1 || (!(zero && !zero_records) && d.size() + 8 <= pc.bytes.size())) {
            lzss = false;
            pc.bytes.assign(8, 0);
            pc.bytes[0] = none_index;
            const u32 n = (u32)d.size();
            pc.bytes[4] = (u8)n; pc.bytes[5] = (u8)(n >> 8); pc.bytes[6] = (u8)(n >> 16); pc.bytes[7] = (u8)(n >> 24);
            pc.bytes.insert(pc.bytes.end(), d.begin(), d.end());
            pc.align = 4;
            pc.copy = true;
        }
        pc.lzss = lzss;
        pieces.push_back(pc);

        o.type = SHT_NOBITS;                      /* its bytes live in .cinit now */
        o.progbits = false;
    }
    if (pieces.empty() && !zero_records) { cinit_handlers.clear(); return true; }

    {
        Piece h;
        h.out = -1;                               /* the handler table: no record of its own */
        h.align = 4;
        h.bytes.resize(4 * cinit_handlers.size(), 0);
        pieces.push_back(h);
    }
    /*  A zero-fill record (7.4.4): the handler's index, three bytes of padding, and the
     *  section's size - hello's `.far` is 00 00 00 00 48 01 00 00, hello.c's, with rle24 and
     *  none in front of the handler, 02 00 00 00 48 01 00 00. */
    for (size_t z = 0; z < zero_outs.size() && zero_records; z++) {
        Piece pc;
        pc.out = zero_outs[z];
        pc.align = 4;
        u32 sz = outs[zero_outs[z]].size;
        const u8 w[8] = { zero_index, 0, 0, 0, (u8)sz, (u8)(sz >> 8), (u8)(sz >> 16), (u8)(sz >> 24) };
        pc.bytes.assign(w, w + 8);
        pc.zero = true;
        pieces.push_back(pc);
    }

    /*  **Every piece but the record table goes in descending size, the handler table
     *  among them**, each at its own alignment - and the record table last, at eight.
     *  7.4.4's isort is `.fardata` image 0x72, a hole of 2, the handler table 0xC, the
     *  `.neardata` image 0xA, a hole of 2, `.bss` and `.far` zero records, the table: 0xBC,
     *  where laying the images together and the handler table after them made 0xB8 and
     *  moved every address after .cinit by 4. The other 7.4.4 maps of the review, the
     *  harness (0x412, 0x25, 0x21, 0xC, 8) and 8.2.2's q05, q18 and isort (0x37, 0xB,
     *  0xB, 0xA, 8) all read the same way. A tie keeps the order the pieces were made in.
     *  The records follow the pieces' order, which is the table 7.4.4 writes. */
    if (mode != 0) {                              /* cz: the zero records in front of an image or a table as long, by name */
        const std::vector<OutSec> &os = outs;
        std::stable_sort(pieces.begin(), pieces.end(), [&os](const Piece &x, const Piece &y) {
            if (x.zero != y.zero) return x.zero;
            return x.zero && os[x.out].name < os[y.out].name;
        });
    }
    std::stable_sort(pieces.begin(), pieces.end(),
                     [](const Piece &x, const Piece &y) { return x.bytes.size() > y.bytes.size(); });
    cinit_pieces.clear();
    for (size_t k = 0; k < pieces.size(); k++) {
        while (image.size() % pieces[k].align) image.push_back(0);
        CinitPiece cp; cp.off = (u32)image.size(); cp.size = (u32)pieces[k].bytes.size(); cp.rec = -1;
        if (pieces[k].out < 0) { cinit_table_off = (u32)image.size(); cp.kind = 1; }
        else {
            CinitRec r;
            r.image = (u32)image.size();
            r.out = pieces[k].out;
            r.size = (u32)pieces[k].bytes.size(); r.zero = pieces[k].zero; r.copy = pieces[k].copy; r.lzss = pieces[k].lzss;
            cp.kind = 0; cp.rec = (int)cinit_recs.size();
            cinit_recs.push_back(r);
        }
        cinit_pieces.push_back(cp);
        image.insert(image.end(), pieces[k].bytes.begin(), pieces[k].bytes.end());
    }
    /*  **The record table is 8-aligned by 8.2.2 and 4-aligned by 7.4.4**, and so is .cinit
     *  itself: q05 and q18 (8.2.2) pad the table to eight, 7.4.4's isort puts it at 0x9C.
     *  The bed's oracle is 8.2.2, so that is the default; --cgt=7.4.4 asks for the other. */
    const u32 cinit_align = opt.cgt744 ? 4 : 8;
    while (image.size() % cinit_align) image.push_back(0);
    cinit_recs_off = (u32)image.size();
    { CinitPiece cp; cp.off = cinit_recs_off; cp.size = 8 * (u32)cinit_recs.size(); cp.kind = 2; cp.rec = -1; cinit_pieces.push_back(cp); }
    image.resize(image.size() + 8 * cinit_recs.size(), 0);

    /*  A contribution of the linker's own, so write_image copies it like any other. */
    InSec *c = new InSec();
    c->name = ".cinit";
    c->type = SHT_PROGBITS;
    c->flags = SHF_ALLOC;
    c->size = (u32)image.size();
    c->align = cinit_align;
    c->entsize = 0;
    c->module = lnk_mod;
    c->index = 0;
    c->live = true;
    c->dropped = false;
    c->out = -1;
    c->addr = 0;
    c->load = 0;
    c->data.swap(image);
    all.push_back(c);
    cinit_in = (int)all.size() - 1;

    /*  It has to join the output section like any other contribution, or allocate() will
     *  not place it and write_image() will not copy it. `.cinit` is in the section table
     *  build_sections works from, so it exists; it is simply empty until now. */
    int oi = out_index(".cinit");
    if (oi < 0) {
        OutSec o;
        o.name = ".cinit";
        o.run = outs.empty() ? std::string() : outs[0].run;
        outs.push_back(o);
        oi = (int)outs.size() - 1;
    }
    OutSec &o = outs[oi];
    o.parts.push_back(cinit_in);
    c->out = c->home = oi;        /* write_image copies by this, and skips a -1 */
    o.progbits = true;
    o.type = SHT_PROGBITS;
    o.flags |= SHF_ALLOC;
    o.pflags |= PF_R;
    if (o.align < cinit_align) o.align = cinit_align;
    return true;
}

/*  **The addresses, once there are any.** The handler table's pointers, each record's
 *  {load, run}, and the four names that bracket the two - which are not the section's own
 *  bounds, so set_linker_symbols' rule for them is overridden here. */
void Link::place_cinit()
{
    if (cinit_in < 0) return;
    InSec *c = all[cinit_in];
    std::vector<u8> &d = c->data;
    const u32 base = c->addr;

    for (size_t i = 0; i < cinit_handlers.size(); i++) {
        u32 a = 0;
        std::map<std::string, std::pair<int, int> >::const_iterator it =
            defined.find(cinit_handlers[i]);
        if (it != defined.end()) sym_addr(it->second.first, it->second.second, a);
        wr32(&d[cinit_table_off + 4 * i], a);
    }
    for (size_t i = 0; i < cinit_recs.size(); i++) {
        wr32(&d[cinit_recs_off + 8 * i],     base + cinit_recs[i].image);
        wr32(&d[cinit_recs_off + 8 * i + 4], outs[cinit_recs[i].out].addr);
    }
    if (lnk_mod < 0) return;
    Module &m = mods[lnk_mod];
    const int oi = out_index(".cinit");
    for (size_t k = 0; k < m.syms.size(); k++) {
        Sym &y = m.syms[k];
        u32 v = 0;
        if (y.name == "__TI_Handler_Table_Base")       v = base + cinit_table_off;
        else if (y.name == "__TI_Handler_Table_Limit") v = base + cinit_table_off + 4 * (u32)cinit_handlers.size();
        else if (y.name == "__TI_CINIT_Base")          v = base + cinit_recs_off;
        else if (y.name == "__TI_CINIT_Limit")         v = base + cinit_recs_off + 8 * (u32)cinit_recs.size();
        else continue;
        y.value = v;
        y.lnk_out = oi;
    }
}

/*  1.16: the section table as it is written. A split section is its pieces, under the names lnk6x gives
 *  them, and a range with `fill =` has its unused stretches as sections, $fill000 and on in address order
 *  (d3). A link with neither keeps its table as it stood. */
void Link::finalize_sections()
{
    std::vector<OutSec> fills;
    for (size_t m = 0; m < cmd.mem.size(); m++) {
        const Range &r = cmd.mem[m];
        if (!r.has_fill) continue;
        std::vector<std::pair<u32, u32> > taken;
        for (size_t i = 0; i < outs.size(); i++) {
            const OutSec &o = outs[i];
            if (o.hidden || o.debug || !o.size || o.type_kind == SEC_DSECT || o.type_kind == SEC_COPY) continue;
            const u32 at[2] = { o.addr, (o.loadaddr && o.loadaddr != o.addr) ? o.loadaddr : o.addr };
            for (int k = 0; k < (at[1] != at[0] ? 2 : 1); k++)
                if (at[k] >= r.origin && at[k] - r.origin < r.length) taken.push_back(std::make_pair(at[k], at[k] + o.size));
        }
        std::sort(taken.begin(), taken.end());
        taken.push_back(std::make_pair(r.origin + r.length, r.origin + r.length));
        u32 cur = r.origin;
        for (size_t k = 0; k < taken.size(); k++) {
            if (taken[k].first > cur) {
                OutSec f;
                char nm[16];
                snprintf(nm, sizeof nm, "$fill%03u", (unsigned)fills.size());
                f.name = nm;
                f.type = SHT_PROGBITS; f.flags = SHF_ALLOC; f.pflags = PF_R; f.align = 1; f.progbits = true;
                f.addr = cur; f.size = taken[k].first - cur; f.content = taken[k].first;
                f.fill = r.fill; f.has_fill = true; f.filler = true;
                f.run = f.load = r.name;
                fills.push_back(f);
            }
            if (taken[k].second > cur) cur = taken[k].second;
        }
    }
    bool change = !fills.empty();
    for (size_t i = 0; i < outs.size() && !change; i++) change = outs[i].hidden || outs[i].last || !outs[i].shown.empty();
    if (!change) return;
    std::vector<int> to(outs.size(), -1);
    std::vector<OutSec> table;
    for (int pass = 0; pass < 2; pass++)
        for (size_t i = 0; i < outs.size(); i++) {
            if (outs[i].hidden || outs[i].last != (pass == 1)) continue;
            to[i] = (int)table.size();
            table.push_back(outs[i]);
            if (!outs[i].shown.empty()) table.back().name = outs[i].shown;
        }
    table.insert(table.end(), fills.begin(), fills.end());
    for (size_t i = 0; i < all.size(); i++) {
        if (all[i]->out >= 0) all[i]->out = to[all[i]->out];
        if (all[i]->home >= 0) all[i]->home = to[all[i]->home];
    }
    for (size_t mi = 0; mi < mods.size(); mi++)
        for (size_t k = 0; k < mods[mi].syms.size(); k++)
            if (mods[mi].syms[k].lnk_out >= 0) mods[mi].syms[k].lnk_out = to[mods[mi].syms[k].lnk_out];
    for (size_t i = 0; i < cinit_recs.size(); i++) cinit_recs[i].out = to[cinit_recs[i].out];
    for (size_t i = 0; i < binit_recs.size(); i++) binit_recs[i] = to[binit_recs[i]];
    outs.swap(table);
    out_by_name.clear();
    out_by_name_n = 0;
}

/* ------------------------------------------------------------- .binit, table(BINIT) */

/*  **The boot copy table.** A section the command file gives table(BINIT) is loaded at one address
 *  and copied to its run address by the startup code - _auto_init_elf calls copy_in(binit) before
 *  main - and the table is what tells it to. lnk6x writes it as .binit: 12 and the record count as
 *  two 16-bit words, then load address, run address and size per section, sorted by load address
 *  (e15, b2 against b6 and b8 against b9). An empty section has no record, and with none there is
 *  no table (q40 with both sections eliminated: .binit empty, binit -1). It is built under either
 *  model, and for a section whose load and run address are one, which copies onto itself (b4). */
bool Link::compose_binit()
{
    /*  1.16: table(name) - a copy table of the program's own, which it hands to copy_in() when it wants the
     *  sections where they run. Each is a piece of .ovly, `.ovly:name`, 8-aligned, in the same form as .binit
     *  (lr1: mytab 0x1c for two sections, tab2 0x10 for one). */
    ovly_ins.clear();
    for (size_t i = 0; i < outs.size(); i++) {
        if (outs[i].spec < 0 || outs[i].parts.empty()) continue;
        const std::vector<std::string> &ts = cmd.secs[outs[i].spec].tables;
        for (size_t t = 0; t < ts.size(); t++) {
            size_t k = 0;
            while (k < ovly_ins.size() && ovly_ins[k].first != ts[t]) k++;
            if (k == ovly_ins.size()) ovly_ins.push_back(std::make_pair(ts[t], 0));
            ovly_ins[k].second++;                 /* the count, until the piece is made below */
        }
    }
    for (size_t k = 0; k < ovly_ins.size(); k++) {
        InSec *c = new InSec();
        c->name = ".ovly:" + ovly_ins[k].first;
        c->type = SHT_PROGBITS; c->flags = SHF_ALLOC;
        c->size = 4 + 12 * (u32)ovly_ins[k].second;
        c->align = 8; c->entsize = 0;
        c->module = lnk_mod; c->index = 0;
        c->live = true; c->dropped = false; c->addr = 0; c->load = 0;
        c->data.assign(c->size, 0);
        all.push_back(c);
        ovly_ins[k].second = (int)all.size() - 1;
        int oi = out_index(".ovly");
        if (oi < 0) {
            OutSec o;
            o.name = ".ovly";
            o.unnamed = true;
            outs.push_back(o);
            oi = (int)outs.size() - 1;
        }
        OutSec &o = outs[oi];
        o.parts.push_back(ovly_ins[k].second);
        c->out = c->home = oi;
        o.progbits = true; o.type = SHT_PROGBITS; o.flags = SHF_ALLOC; o.pflags |= PF_R;
        if (o.align < 8) o.align = 8;
    }
    binit_in = -1;
    u32 n = 0;
    for (size_t i = 0; i < outs.size(); i++) if (outs[i].binit && !outs[i].parts.empty()) n++;
    if (!n) return true;
    InSec *c = new InSec();
    c->name = ".binit";
    c->type = SHT_PROGBITS;
    c->flags = SHF_ALLOC;
    c->size = 4 + 12 * n;
    c->align = 8;                 /* q40-binit: 8, though its words need 4 */
    c->entsize = 0;
    c->module = lnk_mod;
    c->index = 0;
    c->live = true;
    c->dropped = false;
    c->addr = 0;
    c->load = 0;
    c->data.assign(c->size, 0);
    all.push_back(c);
    binit_in = (int)all.size() - 1;
    /*  Where the file does not name .binit, it is placed as any section the file does not name. */
    int oi = out_index(".binit");
    if (oi < 0) {
        OutSec o;
        o.name = ".binit";
        o.unnamed = true;
        outs.push_back(o);
        oi = (int)outs.size() - 1;
    }
    OutSec &o = outs[oi];
    o.parts.push_back(binit_in);
    c->out = c->home = oi;
    o.progbits = true;
    o.type = SHT_PROGBITS;
    o.flags = SHF_ALLOC;
    o.pflags |= PF_R;
    if (o.align < 8) o.align = 8;
    return true;
}

/*  The addresses, once allocate() has made them: each record, and binit, __binit__ and
 *  __TI_table_binit at the table. */
void Link::place_binit()
{
    for (size_t t = 0; t < ovly_ins.size(); t++) {
        InSec *c = all[ovly_ins[t].second];
        std::vector<std::pair<u32, int> > recs;
        for (size_t i = 0; i < outs.size(); i++) {
            const OutSec &o = outs[i];
            if (o.spec < 0 || o.parts.empty()) continue;
            const std::vector<std::string> &ts = cmd.secs[o.spec].tables;
            if (std::find(ts.begin(), ts.end(), ovly_ins[t].first) == ts.end()) continue;
            recs.push_back(std::make_pair(o.loadaddr ? o.loadaddr : o.addr, (int)i));
        }
        std::stable_sort(recs.begin(), recs.end());
        std::vector<u8> &d = c->data;
        wr16(&d[0], 12);
        wr16(&d[2], (u16)recs.size());
        for (size_t k = 0; k < recs.size() && 16 + 12 * k <= d.size(); k++) {
            const OutSec &o = outs[recs[k].second];
            wr32(&d[4 + 12 * k], recs[k].first);
            wr32(&d[8 + 12 * k], o.addr);
            wr32(&d[12 + 12 * k], o.size);
        }
        if (lnk_mod < 0) continue;
        Module &m = mods[lnk_mod];
        for (size_t k = 0; k < m.syms.size(); k++) {
            Sym &y = m.syms[k];
            if (y.name != ovly_ins[t].first && y.name != "__TI_table_" + ovly_ins[t].first) continue;
            y.value = c->addr;
            y.lnk_out = c->out;
        }
    }
    if (binit_in < 0) return;
    InSec *c = all[binit_in];
    std::vector<std::pair<u32, int> > recs;
    for (size_t i = 0; i < outs.size(); i++) {
        const OutSec &o = outs[i];
        if (!o.binit || o.parts.empty() || (int)i == c->out) continue;
        recs.push_back(std::make_pair(o.loadaddr ? o.loadaddr : o.addr, (int)i));
    }
    std::stable_sort(recs.begin(), recs.end());
    std::vector<u8> &d = c->data;
    wr16(&d[0], 12);
    wr16(&d[2], (u16)recs.size());
    binit_recs.clear();
    for (size_t k = 0; k < recs.size(); k++) {
        const OutSec &o = outs[recs[k].second];
        wr32(&d[4 + 12 * k], recs[k].first);
        wr32(&d[8 + 12 * k], o.addr);
        wr32(&d[12 + 12 * k], o.size);
        binit_recs.push_back(recs[k].second);
    }
    if (lnk_mod < 0) return;
    Module &m = mods[lnk_mod];
    for (size_t k = 0; k < m.syms.size(); k++) {
        Sym &y = m.syms[k];
        if (y.name != "binit" && y.name != "__binit__" && y.name != "__TI_table_binit") continue;
        y.value = c->addr;
        y.lnk_out = c->out;
    }
}
