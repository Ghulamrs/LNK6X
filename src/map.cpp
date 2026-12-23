/*  map.cpp - the map file, laid out line for line as TI's lnk6x writes it.
 *
 *  Every column, heading, blank line and trailing space here was read off lnk6x's own maps -
 *  8.2.2 (CCS 7.4) by default and 7.4.4 (CCS 5.5) under --cgt=7.4.4 - and tests/mapdiff.py links
 *  the bed's probes with both linkers and diffs the two maps. Only the banner's tool line and its
 *  date name this linker rather than TI's; docs/known.md lists what else can differ and why.
 *  1.17: after TI's last line come two lists of lnk6x's own, in a link that did what they list and in no
 *  other - the names it matched across a leading underscore, the sections the command file does not place
 *  (own_doings_text).
 */
#include "lnk.h"
#include <algorithm>
#include <cstdarg>
#include <cctype>
#include <cstdio>
#include <set>
#include <cstring>
#include <ctime>

namespace {

std::string fmt(const char *f, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;
std::string fmt(const char *f, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, f);
    int n = vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    if (n < (int)sizeof buf) return std::string(buf, n > 0 ? (size_t)n : 0);
    std::string s((size_t)n + 1, '\0');
    va_start(ap, f);
    vsnprintf(&s[0], s.size(), f, ap);
    va_end(ap);
    s.resize((size_t)n);
    return s;
}

std::string pad(const std::string &s, size_t w) { return s.size() >= w ? s : s + std::string(w - s.size(), ' '); }

/*  One line of an output section's list: its address and size, and what it says. */
struct Item { u32 addr, size; std::string text; std::string lib; bool generated; };

/*  The per-module tally of the module summary. */
struct Tally { u32 code = 0, ro = 0, rw = 0; u32 total() const { return code + ro + rw; } };

} // namespace

std::string base_name_of(const std::string &p)
{
    size_t s = p.find_last_of("/\\");
    return s == std::string::npos ? p : p.substr(s + 1);
}

std::string Link::map_text()
{
    const bool v744 = opt.cgt744;
    std::string m;
    auto line = [&](const std::string &s) { m += s; m += '\n'; };

    /* ------------------------------------------------------------------ the banner */
    char date[64] = "";
    {
        time_t t = time(0);
        struct tm *lt = localtime(&t);
        if (lt) strftime(date, sizeof date, "%a %b %d %H:%M:%S %Y", lt);
    }
    line("******************************************************************************");
    line("               " + pad("GRIDE lnk6x v1.17 - TMS320C6x linker", 48));
    line("******************************************************************************");
    line(std::string(">> Linked ") + date);
    line("");
    line("OUTPUT FILE NAME:   <" + opt.out + ">");
    line(fmt("ENTRY POINT SYMBOL: \"%s\"  address: %08x", opt.entry.c_str(), entry_addr));
    line("");
    line("");

    /* ------------------------------------------------------------ memory configuration */
    line("MEMORY CONFIGURATION");
    line("");
    line("         name            origin    length      used     unused   attr    fill");
    line("----------------------  --------  ---------  --------  --------  ----  --------");
    {
        std::vector<size_t> by(cmd.mem.size());
        for (size_t i = 0; i < by.size(); i++) by[i] = i;
        std::stable_sort(by.begin(), by.end(), [&](size_t a, size_t b) { return cmd.mem[a].origin < cmd.mem[b].origin; });
        for (size_t k = 0; k < by.size(); k++) {
            const Range &r = cmd.mem[by[k]];
            /*  used is what the sections in the range add up to - each once where it runs and once
             *  more where it is loaded, if that is elsewhere - not the span alignment leaves */
            u32 used = 0;
            auto in = [&](u32 a) { return a >= r.origin && a - r.origin < r.length; };
            for (size_t i = 0; i < outs.size(); i++) {
                const OutSec &o = outs[i];
                if (o.debug || !o.size) continue;
                if (in(o.addr)) used += o.size;
                if (o.loadaddr != o.addr && in(o.loadaddr)) used += o.size;
            }
            line(fmt("  %-20s  %08x   %08x  %08x  %08x  %-4s", r.name.c_str(), r.origin, r.length, used,
                     r.length >= used ? r.length - used : 0, r.attr.c_str()));
        }
    }
    line("");
    line("");

    /* ---------------------------------------------------------- segment allocation map */
    auto attrs = [](u32 pf) {
        std::string a = "---";
        if (pf & PF_R) a[0] = 'r';
        if (pf & PF_W) a[1] = 'w';
        if (pf & PF_X) a[2] = 'x';
        return a;
    };
    auto loadOf = [&](const OutSec &o) { return o.loadaddr; };
    /*  7.4.4 shows a section --rom_model copies from .cinit as initialised, its init length its size;
     *  8.2.2 shows it as what it is in the image, uninitialised. */
    auto viaCinit = [&](int oi) {
        if (!v744) return false;
        for (size_t i = 0; i < cinit_recs.size(); i++) if (cinit_recs[i].out == oi && !cinit_recs[i].zero) return true;
        return false;
    };
    auto initLen = [&](int oi) { return (outs[oi].type != SHT_NOBITS || viaCinit(oi)) ? outs[oi].size : 0u; };
    line("SEGMENT ALLOCATION MAP");
    line("");
    line("run origin  load origin   length   init length attrs members");
    line("----------  ----------- ---------- ----------- ----- -------");
    for (size_t s = 0; s < segs.size() && s < seg_outs.size(); s++) {
        const Seg &g = segs[s];
        u32 extra = 0;
        for (size_t k = 0; k < seg_outs[s].size(); k++) if (outs[seg_outs[s][k]].type == SHT_NOBITS) extra += initLen(seg_outs[s][k]);
        line(fmt("%08x    %08x    %08x   %08x    %s", g.vaddr, g.paddr, g.memsz, g.filesz + extra, attrs(g.flags).c_str()));
        for (size_t k = 0; k < seg_outs[s].size(); k++) {
            const OutSec &o = outs[seg_outs[s][k]];
            line(fmt("  %08x    %08x    %08x   %08x    %s %s", o.addr, loadOf(o), o.size,
                     initLen(seg_outs[s][k]), attrs(o.pflags).c_str(), o.name.c_str()));
        }
    }
    line("");
    line("");

    /* ---------------------------------------------------------- section allocation map */
    line("SECTION ALLOCATION MAP");
    line("");
    line(" output                                  attributes/");
    line("section   page    origin      length       input sections");
    line("--------  ----  ----------  ----------   ----------------");

    /*  Which sections are listed: every one with something in it, and .cinit and .init_array
     *  whatever they hold - lnk6x makes those two itself and lists them empty. */
    std::vector<int> listed;
    for (size_t i = 0; i < outs.size(); i++) {
        const OutSec &o = outs[i];
        if (o.debug) continue;
        if (o.size || !o.parts.empty() || o.name == ".cinit" || o.name == ".init_array") listed.push_back((int)i);
    }
    auto shownAddr = [&](const OutSec &o) -> u32 {
        if (o.size || !o.parts.empty()) return o.loadaddr;
        const Range *r = o.run.empty() ? 0 : const_cast<Cmd &>(cmd).range(o.run);
        return r ? r->origin : 0;
    };
    if (v744) {
        /*  7.4.4 lists them by address, an empty one before a full one at the same place */
        /*  7.4.4 lists them by load address, an empty one as at 0 - ahead of everything (m3-place-744) */
        std::stable_sort(listed.begin(), listed.end(), [&](int a, int b) {
            const bool ea = !outs[a].size && outs[a].parts.empty(), eb = !outs[b].size && outs[b].parts.empty();
            const u32 x = ea ? 0 : shownAddr(outs[a]), y = eb ? 0 : shownAddr(outs[b]);
            return x < y;
        });
    } else {
        /*  8.2.2: the command file's list - every section it names, empty or not - sorted by
         *  insertion on the address, where an empty section holds its place and nothing moves past
         *  it; then the sections the file never names, in the order they were laid out. Read off
         *  the bed's maps and the box experiments in docs/map.md, which name the cases this rule
         *  does not yet reproduce (.stack and .sysmem moving ahead of a lone empty section). */
        std::vector<int> unnamed, order;
        for (size_t i = 0; i < outs.size(); i++) {
            const OutSec &o = outs[i];
            if (o.debug) continue;
            if (o.unnamed) { if (o.size || !o.parts.empty()) unnamed.push_back((int)i); continue; }
            const bool hole = !o.size && o.parts.empty();
            size_t at = order.size();
            while (!hole && at > 0) {
                const OutSec &y = outs[order[at - 1]];
                if ((!y.size && y.parts.empty()) || !(o.loadaddr < y.loadaddr)) break;
                at--;
            }
            order.insert(order.begin() + (std::ptrdiff_t)at, (int)i);
        }
        std::stable_sort(unnamed.begin(), unnamed.end(), [&](int x, int y) { return outs[x].rank < outs[y].rank; });
        std::vector<char> want(outs.size(), 0);
        for (size_t k = 0; k < listed.size(); k++) want[listed[k]] = 1;
        listed.clear();
        for (size_t k = 0; k < order.size(); k++) if (want[order[k]]) listed.push_back(order[k]);
        listed.insert(listed.end(), unnamed.begin(), unnamed.end());
    }

    Tally linkerGen;
    std::map<int, Tally> perMod;
    u32 heap = 0, stack = 0;
    int countTimes = 1;                    /* a section loaded apart from where it runs counts at both places */
    auto count = [&](Tally &t, u32 flags, u32 n) {
        n *= (u32)countTimes;
        if (flags & SHF_EXECINSTR) t.code += n;
        else if (flags & SHF_WRITE) t.rw += n;
        else t.ro += n;
    };
    auto moduleText = [&](int mi, const std::string &sec, std::string &lib) {
        const Module &md = mods[mi];
        lib = md.lib.empty() ? std::string() : base_name_of(md.lib);
        return md.name + " (" + sec + ")";
    };

    for (size_t li = 0; li < listed.size(); li++) {
        const int oi = listed[li];
        const OutSec &o = outs[oi];
        const bool empty = !o.size && o.parts.empty();
        const bool nobits = (o.type == SHT_NOBITS) && !viaCinit(oi);
        const SecSpec *spec = 0;
        for (size_t k = 0; k < cmd.secs.size(); k++) if (cmd.secs[k].name == o.name) { spec = &cmd.secs[k]; break; }
        const bool parted = !empty && o.loadaddr != o.addr;
        countTimes = parted ? 2 : 1;
        std::string attr = nobits ? "UNINITIALIZED" : "";
        if (parted) attr = fmt("RUN ADDR = %08x", o.addr);
        const u32 at = shownAddr(o);
        if (o.name.size() <= 8) line(fmt("%-10s 0    %08x    %08x     %s", o.name.c_str(), at, o.size, attr.c_str()));
        else { line(o.name + " "); line(fmt("*          0    %08x    %08x     %s", at, o.size, attr.c_str())); }

        const bool isStack = (o.name == ".stack"), isHeap = (o.name == ".sysmem");
        if (isStack) stack += o.size;
        if (isHeap) heap += o.size;

        /*  The section's lines, by address: each contribution, a linker-made piece, a COMMON name. */
        std::vector<Item> items;
        const i32 shift = (i32)(o.loadaddr - o.addr);     /* listed at the load address */
        for (size_t p = 0; p < o.parts.size(); p++) {
            const InSec *c = all[o.parts[p]];
            const u32 base = c->addr + (u32)shift;
            if (c->tramp >= 0) {
                const Tramp &tr = tramps[c->tramp];
                /*  the B31 form is 16 bytes and the rest of its 32 padding, which lnk6x lists as a hole */
                const bool nearB = pcr_s21_reaches(c->addr, tr.target) && !((tr.target - (c->addr & ~0x1Fu)) & 3);
                const u32 sz = (tr.shortForm && !nearB) ? 16u : c->size;
                Item it; it.addr = base; it.size = sz; it.generated = false;
                it.text = moduleText(tr.tmod, tr.name, it.lib);
                items.push_back(it);
                if (!isStack && !isHeap) count(perMod[tr.tmod], c->flags, sz);
                continue;
            }
            if ((int)o.parts[p] == cinit_in) {
                for (size_t k = 0; k < cinit_pieces.size(); k++) {
                    const CinitPiece &cp = cinit_pieces[k];
                    Item it; it.addr = base + cp.off; it.size = cp.size; it.generated = true;
                    if (cp.kind == 0) {
                        const CinitRec &r = cinit_recs[cp.rec];
                        it.text = "(.cinit." + outs[r.out].name + ".load) [load image" +
                                  (r.copy ? std::string("]") : std::string(", compression = ") + (r.zero ? "zero_init" : r.lzss ? "lzss" : "rle") + "]");
                    } else it.text = cp.kind == 1 ? "(__TI_handler_table)" : "(__TI_cinit_table)";
                    items.push_back(it);
                    count(linkerGen, c->flags, cp.size);
                }
                continue;
            }
            if ((int)o.parts[p] == exidx_in) {
                for (size_t k = 0; k < exidx_lines.size(); k++) {
                    const ExidxLine &e = exidx_lines[k];
                    Item it; it.addr = base + e.off; it.size = e.size; it.generated = (e.in < 0);
                    if (e.in >= 0) {
                        const InSec *s = all[e.in];
                        it.text = moduleText(s->module, s->name, it.lib);
                        count(perMod[s->module], c->flags, e.size);
                    } else {
                        const Module &cm = mods[e.code->module];
                        const std::string who = cm.lib.empty() ? cm.name : base_name_of(cm.lib) + "<" + cm.name + ">";
                        it.text = "(.c6xabi.exidx" + e.code->name + ":" + who + ")";
                        count(linkerGen, c->flags, e.size);
                    }
                    items.push_back(it);
                }
                continue;
            }
            if (c->module == lnk_mod) {
                /*  a COMMON name is a section of the linker's own, and its bytes belong to the module that declared it */
                const size_t cm = c->name.find(".common:");
                Item it; it.addr = base; it.size = c->size; it.generated = true;
                it.text = "(" + (cm == std::string::npos ? c->name : c->name.substr(cm)) + ")";
                items.push_back(it);
                if (!isStack && !isHeap) {
                    std::map<std::string, int>::const_iterator ow = cm == std::string::npos ? common_owner.end() : common_owner.find(c->name.substr(cm + 8));
                    if (ow != common_owner.end()) count(perMod[ow->second], c->flags, c->size);
                    else count(linkerGen, c->flags, c->size);
                }
                continue;
            }
            Item it; it.addr = base; it.size = c->size; it.generated = false;
            it.text = moduleText(c->module, c->name, it.lib);
            items.push_back(it);
            if (!isStack && !isHeap) count(perMod[c->module], c->flags, c->size);
        }
        std::stable_sort(items.begin(), items.end(), [](const Item &a, const Item &b) { return a.addr < b.addr; });

        std::string hole = "--HOLE--", holeLong = hole;
        if (!nobits) {
            /*  the padding behind a trampoline lnk6x writes as eight digits; every other hole as the fill */
            holeLong += fmt(" [fill = %08x]", spec && spec->has_fill ? spec->fill : 0u);
            hole += spec && spec->has_fill ? fmt(" [fill = %08x]", spec->fill) : std::string(" [fill = 0]");
        }
        bool afterTramp = false;
        u32 cur = at;
        std::string prevLib;                   /* the library the last listed contribution came from */
        bool prevSet = false;
        for (size_t k = 0; k <= items.size(); k++) {
            const u32 next = k < items.size() ? items[k].addr : at + o.size;
            if (next > cur && !empty) line(fmt("                  %08x    %08x     %s", cur, next - cur, (afterTramp && !v744 ? holeLong : hole).c_str()));
            if (k == items.size()) break;
            const Item &it = items[k];
            std::string who;
            if (it.generated) who = it.text;
            else if (it.lib.empty()) { who = it.text; prevLib.clear(); prevSet = true; }
            else {
                who = (prevSet && prevLib == it.lib ? std::string(it.lib.size(), ' ') : it.lib) + " : " + it.text;
                prevLib = it.lib; prevSet = true;
            }
            line(fmt("                  %08x    %08x     %s", it.addr, it.size, who.c_str()));
            afterTramp = it.text.find("($Tramp$") != std::string::npos;
            if (it.addr + it.size > cur) cur = it.addr + it.size;
        }
        line("");
    }

    /* ------------------------------------------------------------------ module summary */
    if (v744) line("");
    if (!v744) {
        struct Row { std::string name; Tally t; };
        struct Group { std::string head; std::vector<Row> rows; Tally sum; };
        std::vector<Group> sumGroups;
        auto groupOf = [&](const std::string &head) -> Group & {
            for (size_t g = 0; g < sumGroups.size(); g++) if (sumGroups[g].head == head) return sumGroups[g];
            sumGroups.push_back(Group()); sumGroups.back().head = head; return sumGroups.back();
        };
        for (size_t mi = 0; mi < mods.size(); mi++) {
            if ((int)mi == lnk_mod) continue;
            std::map<int, Tally>::const_iterator t = perMod.find((int)mi);
            if (t == perMod.end() || !t->second.total()) continue;
            const Module &md = mods[mi];
            Group &g = groupOf(!md.lib.empty() ? md.lib : md.dir.empty() ? "<current directory>" : md.dir);
            Row r; r.name = md.name; r.t = t->second;
            g.rows.push_back(r);
            g.sum.code += r.t.code; g.sum.ro += r.t.ro; g.sum.rw += r.t.rw;
        }
        Tally grand;
        for (size_t g = 0; g < sumGroups.size(); g++) {
            std::stable_sort(sumGroups[g].rows.begin(), sumGroups[g].rows.end(), [](const Row &a, const Row &b) {
                return a.t.total() != b.t.total() ? a.t.total() > b.t.total() : a.name < b.name;
            });
            grand.code += sumGroups[g].sum.code; grand.ro += sumGroups[g].sum.ro; grand.rw += sumGroups[g].sum.rw;
        }
        grand.rw += heap + stack;
        grand.code += linkerGen.code; grand.ro += linkerGen.ro; grand.rw += linkerGen.rw;

        size_t W = strlen("Grand Total:"), C = 4, R = 7, V = 7;
        auto digits = [](u32 v) { return fmt("%u", v).size(); };
        auto widen = [&](const std::string &n, const Tally &t) {
            W = std::max(W, n.size()); C = std::max(C, digits(t.code)); R = std::max(R, digits(t.ro)); V = std::max(V, digits(t.rw));
        };
        for (size_t g = 0; g < sumGroups.size(); g++) for (size_t r = 0; r < sumGroups[g].rows.size(); r++) widen(sumGroups[g].rows[r].name, sumGroups[g].rows[r].t);
        Tally hp, sk; hp.rw = heap; sk.rw = stack;
        if (heap) widen("Heap:", hp);
        if (stack) widen("Stack:", sk);
        if (linkerGen.total()) widen("Linker Generated:", linkerGen);
        widen("Grand Total:", grand);
        W += 3; C += 3; R += 3;
        auto row = [&](const std::string &n, const Tally &t) {
            line("       " + pad(n, W) + pad(fmt("%u", t.code), C) + pad(fmt("%u", t.ro), R) + pad(fmt("%u", t.rw), V));
        };
        const std::string plus = "    +--+" + std::string(W - 1, '-') + "+" + std::string(C - 1, '-') + "+" +
                                 std::string(R - 1, '-') + "+" + std::string(V + 2, '-') + "+";
        const std::string blank(7 + W + C + R + V, ' ');
        line("MODULE SUMMARY");
        line("");
        line("       " + pad("Module", W) + pad("code", C) + pad("ro data", R) + "rw data");
        line("       " + pad("------", W) + pad("----", C) + pad("-------", R) + "-------");
        for (size_t g = 0; g < sumGroups.size(); g++) {
            line("    " + sumGroups[g].head);
            for (size_t r = 0; r < sumGroups[g].rows.size(); r++) row(sumGroups[g].rows[r].name, sumGroups[g].rows[r].t);
            line(plus);
            row("Total:", sumGroups[g].sum);
            line(blank);
        }
        if (heap) row("Heap:", hp);
        if (stack) row("Stack:", sk);
        if (linkerGen.total()) row("Linker Generated:", linkerGen);
        line(plus);
        row("Grand Total:", grand);
        line("");
        line("");
    }

    /* ------------------------------------------------------- linker generated tables */
    const bool cinit_table = cinit_in >= 0 && !cinit_recs.empty();
    if (cinit_table || binit_in >= 0) {
        line("LINKER GENERATED COPY TABLES");
        line("");
    }
    if (cinit_table) {
        const u32 base = all[cinit_in]->addr;
        line(fmt("__TI_cinit_table @ %08x records: %u, size/record: 8, table size: %u", base + cinit_recs_off,
                 (unsigned)cinit_recs.size(), 8u * (unsigned)cinit_recs.size()));
        for (size_t i = 0; i < cinit_recs.size(); i++) {
            const CinitRec &r = cinit_recs[i];
            const OutSec &o = outs[r.out];
            line(fmt("\t%s: load addr=%08x, load size=%08x bytes, run addr=%08x, run size=%08x bytes, compression=%s",
                     o.name.c_str(), base + r.image, r.size, o.addr, o.size, r.zero ? "zero_init" : r.copy ? "copy" : "rle"));
        }
    }
    if (binit_in >= 0) {
        line(fmt("binit @ %08x records: %u, size/record: 12, table size: %u", all[binit_in]->addr,
                 (unsigned)binit_recs.size(), 4u + 12u * (unsigned)binit_recs.size()));
        for (size_t i = 0; i < binit_recs.size(); i++) {
            const OutSec &o = outs[binit_recs[i]];
            line(fmt("\t%s: load addr=%08x, load size=%08x, run addr=%08x, run size=%08x, compression=none",
                     o.name.c_str(), o.loadaddr ? o.loadaddr : o.addr, o.size, o.addr, o.size));
        }
    }
    if (cinit_table || binit_in >= 0) {
        line("");
        line("");
    }
    if (cinit_table) {
        const u32 base = all[cinit_in]->addr;
        line("LINKER GENERATED HANDLER TABLE");
        line("");
        line(fmt("__TI_handler_table @ %08x records: %u, size/record: 4, table size: %u", base + cinit_table_off,
                 (unsigned)cinit_handlers.size(), 4u * (unsigned)cinit_handlers.size()));
        for (size_t i = 0; i < cinit_handlers.size(); i++) line(fmt("\tindex: %u, handler: %s", (unsigned)i, cinit_handlers[i].c_str()));
        line("");
        line("");
    }

    /* ------------------------------------------------------------ far call trampolines */
    if (!tramps.empty()) {
        size_t ncalls = 0;
        line("FAR CALL TRAMPOLINES");
        line("");
        line("callee name               trampoline name");
        line("   callee addr  tramp addr   call addr  call info");
        line("--------------  -----------  ---------  ----------------");
        std::vector<size_t> tord(tramps.size());
        for (size_t t = 0; t < tord.size(); t++) tord[t] = t;
        std::stable_sort(tord.begin(), tord.end(), [&](size_t a, size_t b) { return all[tramps[a].in]->addr < all[tramps[b].in]->addr; });
        for (size_t ti = 0; ti < tord.size(); ti++) {
            const Tramp &tr = tramps[tord[ti]];
            const Module &tm = mods[tr.tmod];
            std::string sec = tr.tsec < (int)tm.secs.size() ? tm.secs[tr.tsec].name : "?";
            const std::string who = tm.lib.empty() ? tm.name : base_name_of(tm.lib) + "<" + tm.name + ">";
            line(fmt("%-24s  %s", fmt("$%s:%s$0x%x", sec.c_str(), who.c_str(), (unsigned)tr.toff).c_str(), tr.name.c_str()));
            for (size_t k = 0; k < tr.calls.size(); k++) {
                const InSec *c = all[tr.calls[k].first];
                std::string head = k == 0 ? fmt("   %08x     %08x     ", tr.target, all[tr.in]->addr) : std::string(29, ' ');
                line(head + fmt("%08x   %s (%s)", c->addr + tr.calls[k].second, mods[c->module].name.c_str(), c->name.c_str()));
            }
            ncalls += tr.calls.size();
        }
        line("");
        line(fmt("[%u trampolines]", (unsigned)tramps.size()));
        line(fmt("[%u trampoline calls]", (unsigned)ncalls));
        line("");
        line("");
    }

    /* ------------------------------------------------------------------ global symbols */
    struct G { std::string name; u32 addr; bool undef; };
    std::vector<G> syms;
    {
        const std::string kept = err;
        for (std::map<std::string, std::pair<int, int> >::const_iterator d = defined.begin(); d != defined.end(); ++d) {
            u32 a = 0;
            if (d->first.empty() || !in_image(d->second.first, d->second.second)) continue;
            if (!sym_addr(d->second.first, d->second.second, a)) continue;
            G g; g.name = d->first; g.addr = a; g.undef = false;
            syms.push_back(g);
        }
        err = kept;
        std::set<std::string> weak;
        for (size_t mi = 0; mi < mods.size(); mi++)
            for (size_t si = 0; si < mods[mi].secs.size(); si++) {
                const InSec &c = mods[mi].secs[si];
                if (!c.live || c.dropped) continue;
                for (size_t r = 0; r < c.relocs.size(); r++) {
                    if (c.relocs[r].sym >= mods[mi].syms.size()) continue;
                    const Sym &y = mods[mi].syms[c.relocs[r].sym];
                    if (y.shndx == SHN_UNDEF && (y.info >> 4) == STB_WEAK && !y.name.empty() && !defined.count(y.name)) weak.insert(y.name);
                }
            }
        for (std::set<std::string>::const_iterator w = weak.begin(); w != weak.end(); ++w) {
            G g; g.name = *w; g.addr = 0; g.undef = true;
            syms.push_back(g);
        }
    }
    std::stable_sort(syms.begin(), syms.end(), [](const G &a, const G &b) { return a.name < b.name; });
    std::vector<G> byAddr = syms;
    std::stable_sort(byAddr.begin(), byAddr.end(), [](const G &a, const G &b) {
        if (a.undef != b.undef) return b.undef;
        return a.addr < b.addr;
    });
    size_t nw = 4;
    for (size_t i = 0; i < syms.size(); i++) nw = std::max(nw, syms[i].name.size());
    auto symLine = [&](const G &g) {
        if (v744) line(g.undef ? "UNDEFED    " + g.name : fmt("%08x   %s", g.addr, g.name.c_str()));
        else line((g.undef ? std::string("UNDEFED   ") : fmt("%08x  ", g.addr)) + pad(g.name, nw));
    };
    auto table = [&](const char *head, const std::vector<G> &v) {
        line(head);
        line("");
        if (v744) { line("address    name"); line("--------   ----"); }
        else { line("address   " + pad("name", nw)); line("-------   " + pad("----", nw)); }
        for (size_t i = 0; i < v.size(); i++) symLine(v[i]);
    };
    table("GLOBAL SYMBOLS: SORTED ALPHABETICALLY BY Name ", syms);
    line("");
    line("");
    table("GLOBAL SYMBOLS: SORTED BY Symbol Address ", byAddr);
    line("");
    line(fmt("[%u symbols]", (unsigned)syms.size()));
    /*  1.17: after TI's layout, what this link did by itself - when it did any of it */
    const std::string own = own_doings_text(true, true);
    if (!own.empty()) { line(""); line(""); m += own; }
    return m;
}

/*  1.17 (2026-12-23; the user chose "two short notes" for what a correct link says of these, the full list in
 *  the map only): **what the link did by itself, in full.** Two lists of lnk6x's own, written after TI's layout
 *  and only when there is something in them:
 *    NAMES MATCHED WITHOUT THEIR LEADING UNDERSCORE (1.13)   each name asked for, the definition it was given
 *                                                            and the object that holds it (library : member)
 *    SECTIONS THE COMMAND FILE DOES NOT PLACE (1.6, 1.7, 1.8) each with its address, its length, the MEMORY
 *                                                            range and why there: beside the section the file
 *                                                            does place, or the first range with room
 *  On screen each is one short note (main.cpp, say_own_doings); the section with no relative keeps its warning. */
std::string Link::own_doings_text(bool names, bool sections) const
{
    std::string m;
    auto line = [&](const std::string &s) { m += s; m += '\n'; };
    if (names && !coff_matches.empty()) {
        size_t a = strlen("name asked for"), b = strlen("definition taken");
        for (size_t i = 0; i < coff_matches.size(); i++) {
            a = std::max(a, coff_matches[i].name.size());
            b = std::max(b, coff_matches[i].twin.size());
        }
        line("NAMES MATCHED WITHOUT THEIR LEADING UNDERSCORE");
        line("");
        line(pad("name asked for", a) + "  " + pad("definition taken", b) + "  defined in");
        line(std::string(a, '-') + "  " + std::string(b, '-') + "  ----------");
        for (size_t i = 0; i < coff_matches.size(); i++) {
            const CoffMatch &c = coff_matches[i];
            const Module &md = mods[c.mod];
            line(pad(c.name, a) + "  " + pad(c.twin, b) + "  " + (md.lib.empty() ? md.name : base_name_of(md.lib) + " : " + md.name));
        }
        line("");
        line(coff_matches.size() == 1 ? std::string("[1 name]") : fmt("[%u names]", (unsigned)coff_matches.size()));
    }
    const std::vector<int> un = sections ? unplaced() : std::vector<int>();
    if (!un.empty()) {
        if (!m.empty()) { line(""); line(""); }
        size_t a = strlen("section"), b = strlen("range");
        for (size_t k = 0; k < un.size(); k++) {
            a = std::max(a, outs[un[k]].name.size());
            b = std::max(b, range_at(outs[un[k]].addr).size());
        }
        line("SECTIONS THE COMMAND FILE DOES NOT PLACE");
        line("");
        line(pad("section", a) + "  origin    length    " + pad("range", b) + "  placed");
        line(std::string(a, '-') + "  --------  --------  " + std::string(b, '-') + "  ------");
        for (size_t k = 0; k < un.size(); k++) {
            const OutSec &o = outs[un[k]];
            std::string how = o.beside.empty() ? std::string("the first range with room") : "beside " + o.beside;
            if (o.name == ".stack") how += ", made by the linker";
            line(pad(o.name, a) + fmt("  %08x  %08x  ", o.addr, o.size) + pad(range_at(o.addr), b) + "  " + how);
        }
        line("");
        line(un.size() == 1 ? std::string("[1 section]") : fmt("[%u sections]", (unsigned)un.size()));
    }
    return m;
}

/*  The map, as lnk6x writes it: CRLF line ends on every host, as the Windows tool does. */
bool Link::write_map()
{
    std::string text = map_text();
    if (opt.map_relocs) {
        FILE *t = tmpfile();
        if (t) {
            write_relocations(t);
            long n = ftell(t);
            rewind(t);
            std::string r((size_t)(n > 0 ? n : 0), '\0');
            if (n > 0 && fread(&r[0], 1, (size_t)n, t) == (size_t)n) text += r;
            fclose(t);
        }
    }
    FILE *f = fopen(opt.map.c_str(), "wb");
    if (!f) { fprintf(stderr, "lnk6x: warning: the map %s cannot be written\n", opt.map.c_str()); return false; }
    std::string out;
    out.reserve(text.size() + text.size() / 16);
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] == '\n' && (i == 0 || text[i - 1] != '\r')) out += '\r';
        out += text[i];
    }
    fwrite(out.data(), 1, out.size(), f);
    fclose(f);
    return true;
}

/*  1.16: --xml_link_info=file - what the link came to, in the elements TI's linker writes: the input files,
 *  each input section placed (object_component), the output sections (logical_group), the memory ranges with
 *  what lies in them (placement_map) and the global symbols. */
void Link::write_xml()
{
    FILE *f = fopen(opt.xml.c_str(), "wb");
    if (!f) { fprintf(stderr, "lnk6x: warning: cannot write %s\n", opt.xml.c_str()); return; }
    auto esc = [](const std::string &s) {
        std::string r;
        for (size_t i = 0; i < s.size(); i++) {
            if (s[i] == '&') r += "&amp;"; else if (s[i] == '<') r += "&lt;"; else if (s[i] == '>') r += "&gt;";
            else if (s[i] == '"') r += "&quot;"; else r += s[i];
        }
        return r;
    };
    fprintf(f, "<?xml version=\"1.0\" encoding=\"ISO-8859-1\" ?>\r\n<link_info>\r\n");
    fprintf(f, "   <banner>GRIDE lnk6x v1.17 - TMS320C6x linker</banner>\r\n");
    fprintf(f, "   <link_errors>0x0</link_errors>\r\n");
    fprintf(f, "   <output_file>%s</output_file>\r\n", esc(opt.out).c_str());
    fprintf(f, "   <entry_point>\r\n      <name>%s</name>\r\n      <address>0x%x</address>\r\n   </entry_point>\r\n",
            esc(opt.entry).c_str(), entry_addr);
    fprintf(f, "   <input_file_list>\r\n");
    for (size_t m = 0; m < mods.size(); m++) {
        if ((int)m == lnk_mod) continue;
        const Module &md = mods[m];
        fprintf(f, "      <input_file id=\"fl-%u\">\r\n", (unsigned)m + 1);
        if (!md.lib.empty())
            fprintf(f, "         <kind>archive</kind>\r\n         <file>%s</file>\r\n", esc(base_name_of(md.lib)).c_str());
        else
            fprintf(f, "         <kind>object</kind>\r\n         <file>%s</file>\r\n", esc(md.name).c_str());
        fprintf(f, "         <name>%s</name>\r\n      </input_file>\r\n", esc(md.name).c_str());
    }
    fprintf(f, "   </input_file_list>\r\n   <object_component_list>\r\n");
    for (size_t i = 0; i < all.size(); i++) {
        const InSec *c = all[i];
        if (c->out < 0 || outs[c->out].debug) continue;
        const OutSec &o = outs[c->out];
        const u32 load = c->addr + ((o.loadaddr ? o.loadaddr : o.addr) - o.addr);
        fprintf(f, "      <object_component id=\"oc-%u\">\r\n         <name>%s</name>\r\n", (unsigned)i + 1, esc(c->name).c_str());
        fprintf(f, "         <load_address>0x%x</load_address>\r\n         <run_address>0x%x</run_address>\r\n"
                   "         <size>0x%x</size>\r\n", load, c->addr, c->size);
        if (c->module >= 0 && c->module != lnk_mod) fprintf(f, "         <input_file_ref idref=\"fl-%u\"/>\r\n", (unsigned)c->module + 1);
        fprintf(f, "      </object_component>\r\n");
    }
    fprintf(f, "   </object_component_list>\r\n   <logical_group_list>\r\n");
    for (size_t i = 0; i < outs.size(); i++) {
        const OutSec &o = outs[i];
        if (o.debug) continue;
        fprintf(f, "      <logical_group id=\"lg-%u\" display=\"on\" color=\"black\">\r\n         <name>%s</name>\r\n",
                (unsigned)i + 1, esc(o.name).c_str());
        fprintf(f, "         <load_address>0x%x</load_address>\r\n         <run_address>0x%x</run_address>\r\n"
                   "         <size>0x%x</size>\r\n         <contents>\r\n", o.loadaddr ? o.loadaddr : o.addr, o.addr, o.size);
        for (size_t p = 0; p < o.parts.size(); p++)
            fprintf(f, "            <object_component_ref idref=\"oc-%u\"/>\r\n", (unsigned)o.parts[p] + 1);
        fprintf(f, "         </contents>\r\n      </logical_group>\r\n");
    }
    fprintf(f, "   </logical_group_list>\r\n   <placement_map>\r\n");
    for (size_t m = 0; m < cmd.mem.size(); m++) {
        const Range &r = cmd.mem[m];
        std::vector<std::pair<u32, std::pair<u32, int> > > in;      /* address, size, section */
        u32 used = 0;
        for (size_t i = 0; i < outs.size(); i++) {
            const OutSec &o = outs[i];
            if (o.debug || !o.size || o.type_kind == SEC_DSECT || o.type_kind == SEC_COPY) continue;
            const u32 at[2] = { o.addr, (o.loadaddr && o.loadaddr != o.addr) ? o.loadaddr : o.addr };
            for (int k = 0; k < (at[1] != at[0] ? 2 : 1); k++)
                if (at[k] >= r.origin && at[k] - r.origin < r.length) { in.push_back(std::make_pair(at[k], std::make_pair(o.size, (int)i))); used += o.size; }
        }
        std::sort(in.begin(), in.end());
        fprintf(f, "      <memory_area display=\"on\" color=\"green\">\r\n         <name>%s</name>\r\n         <page_id>0x0</page_id>\r\n",
                esc(r.name).c_str());
        fprintf(f, "         <origin>0x%x</origin>\r\n         <length>0x%x</length>\r\n         <used_space>0x%x</used_space>\r\n"
                   "         <unused_space>0x%x</unused_space>\r\n", r.origin, r.length, used, r.length > used ? r.length - used : 0);
        std::string attr;
        for (size_t k = 0; k < r.attr.size(); k++) if (r.attr[k] != ' ') attr += r.attr[k];
        fprintf(f, "         <attributes>%s</attributes>\r\n         <usage_details>\r\n", attr.c_str());
        u32 cur = r.origin;
        for (size_t k = 0; k <= in.size(); k++) {
            const u32 next = k < in.size() ? in[k].first : r.origin + r.length;
            if (next > cur)
                fprintf(f, "            <available_space>\r\n               <start_address>0x%x</start_address>\r\n"
                           "               <size>0x%x</size>\r\n            </available_space>\r\n", cur, next - cur);
            if (k == in.size()) break;
            fprintf(f, "            <allocated_space>\r\n               <start_address>0x%x</start_address>\r\n"
                       "               <size>0x%x</size>\r\n               <logical_group_ref idref=\"lg-%u\"/>\r\n"
                       "            </allocated_space>\r\n", in[k].first, in[k].second.first, (unsigned)in[k].second.second + 1);
            if (in[k].first + in[k].second.first > cur) cur = in[k].first + in[k].second.first;
        }
        fprintf(f, "         </usage_details>\r\n      </memory_area>\r\n");
    }
    fprintf(f, "   </placement_map>\r\n   <symbol_table>\r\n");
    unsigned n = 0;
    for (std::map<std::string, std::pair<int, int> >::const_iterator d = defined.begin(); d != defined.end(); ++d) {
        u32 a = 0;
        std::string keep = err;
        if (!sym_addr(d->second.first, d->second.second, a)) { err = keep; continue; }
        fprintf(f, "      <symbol id=\"sm-%u\">\r\n         <name>%s</name>\r\n         <value>0x%x</value>\r\n      </symbol>\r\n",
                ++n, esc(d->first).c_str(), a);
    }
    fprintf(f, "   </symbol_table>\r\n   <title>Link successful</title>\r\n</link_info>\r\n");
    fclose(f);
}
