/*  main.cpp - the command line, in lnk6x's spelling, and the order of the passes.
 *
 *  Only what the bed uses is acted on. -mv, --abi and -i are accepted and ignored: this
 *  linker is the C674x's and EABI's, and has no library path to search until it reads
 *  archives at all.
 */
#include "lnk.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

/*  1.16: **the options a CCS project's link line holds**, which were "unknown option" and exit 2 - or, in a
 *  command file, read and left alone:
 *    --reread_libs, -x          libraries are read until nothing more resolves - which lnk6x does in any case
 *    --warn_sections, -w        a section the file does not place is said - which lnk6x says in any case (1.6)
 *    --display_error_number     TI's message numbers; lnk6x's messages have none
 *    --xml_link_info=file       what the link came to, as XML
 *    --retain=sym, --retain='file(section)'   kept though nothing refers to it
 *    --cinit_compression=off|rle|lzss, --zero_init=on|off   how .cinit holds the data (--rom_model)
 *    --trampolines=on|off       off: a call out of reach is refused
 *    --unused_section_elimination=on|off */
bool apply_cmd_option(Options &o, const std::string &a, std::string &why)
{
    auto on_off = [&](const char *name, bool &to) -> bool {
        const size_t n = strlen(name);
        if (a.compare(0, n, name) != 0 || (a.size() > n && a[n] != '=')) return false;
        const std::string v = a.size() > n ? a.substr(n + 1) : std::string("on");
        if (v == "on") to = true; else if (v == "off") to = false;
        else why = a + ": " + name + " is on or off";
        return true;
    };
    why.clear();
    if (a == "--reread_libs" || a == "-x" || a == "--display_error_number" || a == "--no_compress" ||
        a.compare(0, 6, "--diag") == 0 || a.compare(0, 3, "-mv") == 0 || a.compare(0, 6, "--abi=") == 0) return true;
    if (a == "--warn_sections" || a == "-w") { o.warn_sections = true; return true; }
    if (a.compare(0, 16, "--xml_link_info=") == 0) { o.xml = a.substr(16); return true; }
    if (a.compare(0, 9, "--retain=") == 0) { o.retain.push_back(a.substr(9)); return true; }
    if (a.compare(0, 20, "--cinit_compression=") == 0) {
        const std::string v = a.substr(20);
        if (v == "off") o.cinit_compression = 1;
        else if (v == "rle") o.cinit_compression = 0;
        else if (v == "lzss") o.cinit_compression = 2;
        else why = a + ": --cinit_compression is off, rle or lzss";
        return why.empty();
    }
    bool hit = false;
    if (on_off("--zero_init", o.zero_init)) hit = true;
    else if (on_off("--trampolines", o.tramp)) hit = true;
    else if (on_off("--unused_section_elimination", o.keep_unused)) { hit = true; o.keep_unused = !o.keep_unused; }
    return hit && why.empty();
}

bool Link::run()
{
    for (size_t i = 0; i < opt.defines.size(); i++) {
        if (opt.defines[i].second.empty()) cmd.defines.erase(opt.defines[i].first);
        else cmd.defines[opt.defines[i].first] = opt.defines[i].second;
    }
    if (!cmd.parse(opt.cmdfile, err)) return false;
    /*  1.6: what the file names is linked where the file stands among the line's inputs, and where
     *  it says to look is looked in after the line's own -i directories. */
    if (opt.cmdpos > opt.inputs.size()) opt.cmdpos = opt.inputs.size();
    opt.inputs.insert(opt.inputs.begin() + (std::ptrdiff_t)opt.cmdpos, cmd.inputs.begin(), cmd.inputs.end());
    opt.libdirs.insert(opt.libdirs.end(), cmd.libdirs.begin(), cmd.libdirs.end());
    /*  What the command file said, where the command line did not say it itself. The IDE writes
     *  the model into the file and passes none on the line. Which of the two wins when both
     *  speak is not something the bed shows; the line is taken to, as the nearer word. */
    if (!opt.model_given && cmd.model) {
        opt.rom_model = (cmd.model == 2);
        opt.ram_model = !opt.rom_model;
    }
    if (!opt.entry_given && !cmd.entry.empty()) opt.entry = cmd.entry;
    /*  1.16: the options the file holds. One lnk6x does not know is said and changes nothing. */
    for (size_t i = 0; i < cmd.options.size(); i++) {
        std::string why;
        if (apply_cmd_option(opt, cmd.options[i], why)) continue;
        if (!why.empty()) { err = opt.cmdfile + ": " + why; return false; }
        fprintf(stderr, "lnk6x: warning: %s: the option %s is not known to lnk6x, and changes nothing\n",
                opt.cmdfile.c_str(), cmd.options[i].c_str());
    }
    for (size_t i = 0; i < cmd.warnings.size(); i++)
        fprintf(stderr, cmd.warnings[i].compare(0, 6, "note: ") ? "lnk6x: warning: %s\n" : "lnk6x: %s\n", cmd.warnings[i].c_str());
    cmd.warnings.clear();
    if (opt.stack_size >= 0) cmd.stack_size = (u32)opt.stack_size;
    if (opt.heap_size >= 0)  cmd.heap_size  = (u32)opt.heap_size;
    if (opt.args_size >= 0)  cmd.args_size  = (u32)opt.args_size;
    /*  The map: beside the program and under its name, as a CCS project names its own (${ProjName}.map),
     *  unless -m names it - and since 1.9 for every link, so that what the link did, or where it stopped,
     *  is always there to read. Its name is settled first, so a refused link can write one too. */
    if (opt.map.empty() && opt.map_beside && !opt.out.empty()) {
        const size_t slash = opt.out.find_last_of("/\\"), dot = opt.out.rfind('.');
        opt.map = (dot != std::string::npos && (slash == std::string::npos || dot > slash) ? opt.out.substr(0, dot) : opt.out) + ".map";
    }
    if (!read_inputs())    return false;
    /*  1.13: a name matched to its twin across a leading underscore (link.cpp, match_coff_names) is said - since
     *  1.17 in one note for all of them, once the map that lists them is written (say_own_doings) */
    if (!eliminate())      return false;
    if (!build_sections()) return false;
    for (size_t i = 0; i < cmd.warnings.size(); i++)
        fprintf(stderr, cmd.warnings[i].compare(0, 6, "note: ") ? "lnk6x: warning: %s\n" : "lnk6x: %s\n", cmd.warnings[i].c_str());
    if (!compose_binit())  return false;
    if (!layout())         return false;
    /*  Under --rom_model this first pass is provisional - .cinit is not laid yet - so a
     *  field out of range here is not yet a refusal; the pass that writes the image checks. */
    if (!fix_up(!opt.rom_model)) return false;
    /*  **--rom_model runs the middle of the link twice, and it has to.** A load image is
     *  the section's bytes *after* relocation - .fardata is full of pointers - so the
     *  images cannot be made until fix_up has run; but .cinit's size moves everything
     *  after it, so once they are made the addresses are wrong and it must all be done
     *  again. Relocation is idempotent here: every type writes its field rather than
     *  adding to it, so the second pass computes the same words from the new addresses. */
    if (opt.rom_model) {
        if (!compose_cinit()) return false;
        if (cinit_in >= 0) {
            if (!layout()) return false;
            if (!fix_up())   return false;
            place_cinit();
        } else if (!fix_up()) return false;       /* nothing moved: the same words, checked */
    }
    finalize_sections();
    /*  1.6: **a section the command file does not place is said**, as TI's linker says it
     *  (#10247-D). It goes in the first range with room for it, which is whatever the file lists
     *  first - in TI's board files that is the reset vectors or the ARM's RAM - and was put there
     *  without a word. 1.7: one put beside its relative (link.cpp: .neardata with .bss) is a note,
     *  which says so. 1.17: the ones put beside a relative - .stack, which the linker makes (1.8), among
     *  them - are one note together, said once the map is written; the warning is as it was. */
    const std::vector<int> un = unplaced();
    for (size_t k = 0; k < un.size(); k++) {
        const OutSec &o = outs[un[k]];
        if (!o.beside.empty()) continue;
        const std::string in = range_at(o.addr);
        if (o.name == ".stack") {                 /* 1.8: made by the linker, as TI's makes it - here with no .bss to go beside */
            fprintf(stderr, "lnk6x: note: .stack is not placed by %s - it is made at 0x%08x%s%s, 0x%x bytes; "
                            ".stack > RANGE in SECTIONS says where\n",
                    base_name_of(opt.cmdfile).c_str(), o.addr, in.empty() ? "" : " in ", in.c_str(), o.size);
            continue;
        }
        fprintf(stderr, "lnk6x: warning: %s is not in %s's SECTIONS - it is put at 0x%08x%s%s, the first range with room for "
                        "it; name it there (%s > RANGE) to say where it goes\n",
                o.name.c_str(), opt.cmdfile.c_str(), o.addr, in.empty() ? "" : " in ", in.c_str(), o.name.c_str());
    }
    for (size_t i = 0; i < outs.size(); i++) if (!outs[i].loadaddr || !outs[i].size) outs[i].loadaddr = outs[i].addr;
    const bool ok = write_image();
    const bool mapped = !opt.map.empty() && write_map();
    if (ok) say_own_doings(true, true, mapped);
    if (ok && !opt.xml.empty()) write_xml();
    return ok;
}

std::vector<int> Link::unplaced() const
{
    std::vector<int> v;
    for (size_t i = 0; i < outs.size(); i++) {
        const OutSec &o = outs[i];
        if (o.unnamed && !o.debug && (o.size || !o.parts.empty())) v.push_back((int)i);
    }
    return v;
}

std::string Link::range_at(u32 addr) const
{
    for (size_t r = 0; r < cmd.mem.size(); r++)
        if (addr >= cmd.mem[r].origin && addr - cmd.mem[r].origin < cmd.mem[r].length) return cmd.mem[r].name;
    return std::string();
}

/*  One note of one screen line: what was done, the items in brackets while the line stays within 120
 *  characters - then "and N more" - and where the whole list is. */
static std::string short_note(const std::string &what, const std::vector<std::string> &items, const std::string &where)
{
    std::string list, shown;
    for (size_t k = 1; k <= items.size(); k++) {
        list += (k > 1 ? ", " : "") + items[k - 1];
        const std::string all = k < items.size() ? list + " and " + std::to_string(items.size() - k) + " more" : list;
        if (what.size() + 2 + all.size() + 1 + where.size() <= 120) shown = all;
    }
    return what + (shown.empty() ? std::string() : " (" + shown + ")") + where;
}

/*  1.17 (2026-12-23; the user, of a correct link that said a line a name and a line a section - six lines, each
 *  longer than the screen - chose "two short notes"): **what a correct link did by itself is one short note a
 *  kind**, with the files by their names alone, and the whole of it is in the map (map.cpp, own_doings_text):
 *    names     the names matched to their twins across a leading underscore (1.13), shown as the underscored one
 *    sections  the sections the command file does not place that went beside those it does (1.7, and .stack, 1.8)
 *  mapped: the map was written, so the note can say where the list is. A refused link says the names alone. */
void Link::say_own_doings(bool names, bool sections, bool mapped) const
{
    const std::string where = mapped ? " - listed in " + base_name_of(opt.map) : std::string();
    if (names && !coff_matches.empty()) {
        std::vector<std::string> v;
        for (size_t i = 0; i < coff_matches.size(); i++)
            v.push_back(coff_matches[i].name[0] == '_' ? coff_matches[i].name : coff_matches[i].twin);
        const std::string what = v.size() == 1 ? "1 name matched without its leading underscore"
                                               : std::to_string(v.size()) + " names matched without their leading underscore";
        fprintf(stderr, "lnk6x: note: %s\n", short_note(what, v, where).c_str());
    }
    if (!sections) return;
    std::vector<std::string> v;
    const std::vector<int> un = unplaced();
    for (size_t k = 0; k < un.size(); k++) if (!outs[un[k]].beside.empty()) v.push_back(outs[un[k]].name);
    if (v.empty()) return;
    const std::string cmdname = base_name_of(opt.cmdfile);
    const std::string what = v.size() == 1 ? "1 section not in " + cmdname + " was put beside one it places"
                                           : std::to_string(v.size()) + " sections not in " + cmdname + " were put beside those it places";
    fprintf(stderr, "lnk6x: note: %s\n", short_note(what, v, where).c_str());
}

/*  1.9: **what the relocations came to**: the static base the DP-relative ones count from and how far a near
 *  access reaches, then each type the last pass applied, how many, and the objects that carried it. */
void Link::write_relocations(FILE *f) const
{
    if (reloc_tally.empty()) return;
    fprintf(f, "\n\nRELOCATIONS APPLIED\n\n");
    fprintf(f, "static base (__TI_STATIC_BASE, DP = B14): %08x - a near byte reaches %08x, a near word %08x\n\n",
            static_base, static_base + 0x7FFFu, static_base + (0x7FFFu << 2));
    fprintf(f, "type                     count  objects\n");
    fprintf(f, "-----------------------  -----  -------\n");
    for (std::map<u32, std::pair<u32, std::vector<std::string> > >::const_iterator t = reloc_tally.begin(); t != reloc_tally.end(); ++t) {
        const char *nm = reloc_name(t->first);
        char ty[32];
        if (nm) snprintf(ty, sizeof ty, "%s", nm); else snprintf(ty, sizeof ty, "type %u", (unsigned)t->first);
        std::string objs;
        for (size_t k = 0; k < t->second.second.size() && k < 6; k++) objs += (k ? ", " : "") + t->second.second[k];
        if (t->second.second.size() > 6) objs += " and " + std::to_string(t->second.second.size() - 6) + " more";
        fprintf(f, "%-23s  %5u  %s\n", ty, (unsigned)t->second.first, objs.c_str());
    }
    /*  1.11: the three markers are counted with the rest, and the map says that nothing was written for them. */
    if (reloc_tally.count(R_C6000_ALIGN) || reloc_tally.count(R_C6000_FPHEAD) || reloc_tally.count(R_C6000_NOCMP))
        fprintf(f, "\nR_C6000_ALIGN, R_C6000_FPHEAD and R_C6000_NOCMP are markers: counted, passed over, no byte written\n");
}

/*  1.9: the map of a link that was refused: why, at the head, and then what the link had reached - the
 *  inputs it read, and when it had laid the sections out, the whole map as a finished link writes it. */
bool Link::write_refused_map()
{
    if (opt.map.empty()) return false;
    /*  the head, then - once the sections were laid out - the map a finished link writes, all with
     *  CRLF line ends as write_map writes them */
    std::string head = "******************************************************************************\n"
                       "               GRIDE lnk6x 1.17 - TMS320C6000 linker, TI ELF\n"
                       "******************************************************************************\n\n"
                       "OUTPUT FILE NAME:   <" + opt.out + "> - NOT WRITTEN, the link was refused:\n\n" + err + "\n\n"
                       "INPUT FILES READ\n\n";
    for (size_t m = 0; m < mods.size(); m++) {
        const std::string &lib = mods[m].lib;            // "memcpy.obj  (from rts6x.lib)"
        head += "  " + mods[m].name;
        if (!lib.empty()) head += "  (from " + base_name_of(lib) + ")";
        else if (m >= cmdMods) head += "  (from a library)";
        head += "\n";
    }
    head += "\n";
    if (laid_out) head += map_text();
    else head += own_doings_text(true, false);           /* 1.17: the names matched, which map_text lists otherwise */
    FILE *f = fopen(opt.map.c_str(), "wb");
    if (!f) return false;
    std::string out;
    for (size_t i = 0; i < head.size(); i++) { if (head[i] == '\n') out += '\r'; out += head[i]; }
    fwrite(out.data(), 1, out.size(), f);
    fclose(f);
    return true;
}

static bool starts(const std::string &a, const char *p) { return a.compare(0, strlen(p), p) == 0; }

int main(int argc, char **argv)
{
    Link lk;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        // As every program of the toolchain answers it: its name, its number and what it is, then the copyright.
        if (a == "--version") { printf("lnk6x 1.17 - TMS320C6000 linker, TI ELF\n\xc2\xa9" "2026 G. R. Akhtar\n"); return 0; }
        if (a == "-o" && i + 1 < argc)      { lk.opt.out = argv[++i]; continue; }
        if (starts(a, "--output_file="))    { lk.opt.out = a.substr(14); continue; }
        if (a == "-m" && i + 1 < argc)      { lk.opt.map = argv[++i]; continue; }
        /* 1.5: TI's other spellings - --map_file=name, and the name against the letter as CCS writes it
           (-m"Hello.map") - but not -mv6740, the compiler's silicon version, which is let pass below */
        if (starts(a, "--map_file="))       { lk.opt.map = a.substr(11); continue; }
        if (a == "--map")                   { lk.opt.map_beside = true; continue; }
        if (starts(a, "-m") && a.size() > 2 && !(a[2] == 'v' && a.size() > 3 && a[3] >= '0' && a[3] <= '9')) { lk.opt.map = a.substr(2); continue; }
        if (a == "-i" && i + 1 < argc)      { lk.opt.libdirs.push_back(argv[++i]); continue; }
        if (starts(a, "-i"))                { lk.opt.libdirs.push_back(a.substr(2)); continue; }
        if (a == "-e" && i + 1 < argc)      { lk.opt.entry = argv[++i]; lk.opt.entry_given = true; continue; }
        if (starts(a, "--entry_point="))    { lk.opt.entry = a.substr(14); lk.opt.entry_given = true; continue; }
        if (a == "--ram_model")             { lk.opt.ram_model = true;  lk.opt.rom_model = false; lk.opt.model_given = true; continue; }
        if (a == "--rom_model")             { lk.opt.rom_model = true;  lk.opt.ram_model = false; lk.opt.model_given = true; continue; }
        if (a == "--verbose" || a == "-v")  { lk.opt.verbose = true; continue; }
        if (starts(a, "--stack_size="))     { lk.opt.stack_size = strtol(a.c_str() + 13, 0, 0); continue; }
        if (starts(a, "--heap_size="))      { lk.opt.heap_size = strtol(a.c_str() + 12, 0, 0); continue; }
        if (starts(a, "--args="))           { lk.opt.args_size = strtol(a.c_str() + 7, 0, 0); continue; }
        if (a == "-stack" && i + 1 < argc)  { lk.opt.stack_size = strtol(argv[++i], 0, 0); continue; }
        if (a == "-heap" && i + 1 < argc)   { lk.opt.heap_size = strtol(argv[++i], 0, 0); continue; }
        /* 1.6: the command file's preprocessor names - DSP_CORE for CCS's OMAPL137.cmd; NAME alone is 1, as -D is */
        if (starts(a, "--define=")) {
            std::string d = a.substr(9);
            size_t eq = d.find('=');
            std::string n = d.substr(0, eq), v = eq == std::string::npos ? std::string("1") : d.substr(eq + 1);
            if (n.empty()) { fprintf(stderr, "lnk6x: --define= wants a name\n"); return 2; }
            lk.opt.defines.push_back(std::make_pair(n, v));
            continue;
        }
        if (starts(a, "--undefine=")) { lk.opt.defines.push_back(std::make_pair(a.substr(11), std::string())); continue; }
        if (a == "--cgt=7.4.4")             { lk.opt.cgt744 = true;  continue; }
        if (a == "--map_relocations")       { lk.opt.map_relocs = true; continue; }
        if (a == "--hex")                   { lk.opt.hex = "*"; continue; }      /* named once the output is known */
        if (starts(a, "--hex="))            { lk.opt.hex = a.substr(6); if (lk.opt.hex.empty()) lk.opt.hex = "*"; continue; }
        if (a == "--cgt=8.2.2")             { lk.opt.cgt744 = false; continue; }
        /*  1.16: -c and -cr are the model, as TI's linker reads them (--rom_model, --ram_model): they were
         *  passed over, and a line with -c alone linked as --ram_model (the review's 20). */
        if (a == "-c")  { lk.opt.rom_model = true;  lk.opt.ram_model = false; lk.opt.model_given = true; continue; }
        if (a == "-cr") { lk.opt.ram_model = true;  lk.opt.rom_model = false; lk.opt.model_given = true; continue; }
        {
            std::string why;
            if (apply_cmd_option(lk.opt, a, why)) continue;
            if (!why.empty()) { fprintf(stderr, "lnk6x: %s\n", why.c_str()); return 2; }
        }
        if (a == "-l" && i + 1 < argc)      { lk.opt.inputs.push_back(argv[++i]); lk.opt.lnames.push_back(lk.opt.inputs.back()); continue; }
        if (starts(a, "-l"))                { lk.opt.inputs.push_back(a.substr(2)); lk.opt.lnames.push_back(lk.opt.inputs.back()); continue; }
        if (a.size() > 1 && a[0] == '-')    { fprintf(stderr, "lnk6x: unknown option %s\n", argv[i]); return 2; }
        // a command file by its extension whatever its case (BOARD.CMD was taken for an object, and the usage printed);
        // this linker reads one: a second is said and left out, where the last one given silently replaced the rest (1.4)
        if (a.size() > 4 && a[a.size() - 4] == '.' && (a[a.size() - 3] | 0x20) == 'c' && (a[a.size() - 2] | 0x20) == 'm' && (a[a.size() - 1] | 0x20) == 'd') {
            if (lk.opt.cmdfile.empty()) { lk.opt.cmdfile = a; lk.opt.cmdpos = lk.opt.inputs.size(); }
            else fprintf(stderr, "lnk6x: warning: %s is not read - one command file is linked, and that is %s\n", a.c_str(), lk.opt.cmdfile.c_str());
            continue;
        }
        lk.opt.inputs.push_back(a);
    }
    if (lk.opt.cmdfile.empty() || lk.opt.inputs.empty()) {   /* a command file that names every input still wants one here */
        fprintf(stderr, "usage: lnk6x [-mv6740] [--abi=eabi] <command file> object...\n"
                        "             [--ram_model] [-e sym] -o image.out [-m image.map]\n");
        return 2;
    }
    if (lk.opt.out.empty()) lk.opt.out = "a.out";

    if (!lk.run()) {
        const std::string why = lk.err;
        const bool mapped = lk.write_refused_map();
        lk.say_own_doings(true, false, mapped);          /* 1.17: the names matched, said of a refused link too */
        fprintf(stderr, "lnk6x: %s\n", why.c_str());
        if (mapped) fprintf(stderr, "lnk6x: note: the map %s says what the link had reached\n", lk.opt.map.c_str());   /* 1.17: when it was written */
        return 1;
    }
    /*  1.16: the image as Intel HEX, for a device programmer. A refused link writes none, and a .hex that
        cannot be written fails the link - a stale one beside a new .out would be burnt without a word. */
    if (!lk.opt.hex.empty()) {
        std::string hex = lk.opt.hex;
        const bool crc_name = hex == "*";       /* --hex: <out>_XXXX-XXXX.hex, the file's CRC-32 in its name (hex.cpp) */
        if (crc_name) {
            const size_t sl = lk.opt.out.find_last_of("/\\"), dot = lk.opt.out.rfind('.');
            hex = dot == std::string::npos || (sl != std::string::npos && dot < sl) ? lk.opt.out : lk.opt.out.substr(0, dot);
        }
        std::string why;
        if (!write_intel_hex(lk.opt.out, hex, crc_name, why)) { fprintf(stderr, "lnk6x: %s\n", why.c_str()); return 1; }
    }
    if (lk.opt.verbose)
        for (size_t i = 0; i < lk.outs.size(); i++)
            if (lk.outs[i].size)
                printf("%-16s %08x  %6x bytes at file %6x\n", lk.outs[i].name.c_str(),
                       lk.outs[i].addr, lk.outs[i].size, lk.outs[i].offset);
    return 0;
}
