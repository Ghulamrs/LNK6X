/*  hex.cpp - the program as Intel HEX, beside the .out (lnk6x 1.16, --hex)
 *
 *  A device programmer, or a flash burner on the board, takes the image as Intel HEX rather than as ELF
 *  (the user, 2026-12-22: "an extra file along with the .out ... needed to burn on some device"). This is
 *  what TI's own converter writes for it, `hex6x -i -memwidth 8 -romwidth 8 image.out`: one file, every
 *  byte at its own address in memory order. hex6x's default, with no widths, is four files of one byte
 *  lane each, which no programmer here takes. Read off hex6x 8.2.2 on c6747-int3mb (3 MB, four sections
 *  across 73 blocks of 64 KB) and on the same program with its vectors loaded in DDR and run in L2:
 *
 *    - every initialised section that is loaded (SHF_ALLOC, not NOBITS, not empty), at its LOAD address -
 *      the segment's p_paddr where the command file parts load from run (vectors at C0000000, not 11809000)
 *    - in load-address order, each section starting records of its own, 32 bytes each, the last one short
 *    - a record never crosses a 64 KB boundary; an extended linear address record (04) comes before the
 *      first record and wherever the upper 16 bits change, and nowhere else
 *    - no start address record (05); the end of file record :00000001FF; upper-case digits, CRLF lines.
 *
 *  It reads the .out that was just written, not the linker's own tables: what is burnt is what is in the file.
 *
 *  The name carries the file's health (the user, 2026-12-22): --hex writes <out>_XXXX-XXXX.hex, the CRC-32 of the
 *  file's own bytes in two groups of four upper-case digits - the IEEE 802.3 CRC of zip, 7-Zip's "CRC-32" and
 *  crc32 - so that the file a programmer is given can be checked against its name. An older <out>_XXXX-XXXX.hex
 *  beside it, from a build before, is removed: two images of one program in one folder, one of them stale, would
 *  be burnt in error.
 *  --hex=name writes that name as given.
 */
#include "lnk.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dirent.h>
#endif

namespace {

struct Piece { u32 load; u32 off; u32 size; u32 index; };

void record(std::string &out, u8 type, u16 addr, const u8 *data, u32 n)
{
    static const char digits[] = "0123456789ABCDEF";
    u8 sum = (u8)(n + (addr >> 8) + (addr & 0xFF) + type);
    auto byte = [&](u8 b) { out += digits[b >> 4]; out += digits[b & 15]; };
    out += ':';
    byte((u8)n); byte((u8)(addr >> 8)); byte((u8)addr); byte(type);
    for (u32 k = 0; k < n; k++) { byte(data[k]); sum = (u8)(sum + data[k]); }
    byte((u8)(0x100 - sum));
    out += "\r\n";
}

/* CRC-32 of IEEE 802.3 (reflected, polynomial EDB88320, start and end inverted): zip's, 7-Zip's, crc32's */
u32 crc32_of(const std::string &s)
{
    static u32 table[256];
    static bool made = false;
    if (!made) {
        for (u32 i = 0; i < 256; i++) {
            u32 c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        made = true;
    }
    u32 c = 0xFFFFFFFFu;
    for (size_t i = 0; i < s.size(); i++) c = table[(c ^ (u8)s[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

/* every <stem>_XXXX-XXXX.hex beside keep (hex digits, any case), keep itself apart: an older build's image */
void remove_stale(const std::string &stem, const std::string &keep)
{
    const size_t sl = stem.find_last_of("/\\");
    const std::string dir = sl == std::string::npos ? std::string() : stem.substr(0, sl + 1);
    const std::string prefix = (sl == std::string::npos ? stem : stem.substr(sl + 1)) + "_";
    const std::string kept = keep.substr(dir.size());
    std::vector<std::string> names;
#ifdef _WIN32
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + prefix + "*.hex").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) names.push_back(fd.cFileName); } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir.empty() ? "." : dir.c_str());
    if (!d) return;
    while (struct dirent *e = readdir(d)) names.push_back(e->d_name);
    closedir(d);
#endif
    for (size_t i = 0; i < names.size(); i++) {
        const std::string &n = names[i];
        if (n.size() != prefix.size() + 13 || n.compare(0, prefix.size(), prefix) != 0 || n == kept) continue;
        bool digits = n[prefix.size() + 4] == '-';
        for (size_t k = prefix.size(); k < prefix.size() + 9; k++) if (k != prefix.size() + 4 && !isxdigit((unsigned char)n[k])) digits = false;
        const std::string ext = n.substr(prefix.size() + 9);
        if (!digits || (ext != ".hex" && ext != ".HEX")) continue;
        std::remove((dir + n).c_str());
    }
}

} // namespace

bool write_intel_hex(const std::string &elf, std::string &hex, bool crc_name, std::string &err)
{
    FILE *f = fopen(elf.c_str(), "rb");
    if (!f) { err = "cannot read " + elf + " back to write " + hex; return false; }
    std::vector<u8> b;
    u8 chunk[65536];
    for (size_t n; (n = fread(chunk, 1, sizeof chunk, f)) > 0; ) b.insert(b.end(), chunk, chunk + n);
    fclose(f);
    if (b.size() < 52 || memcmp(&b[0], "\x7f" "ELF", 4) != 0) { err = elf + " is not ELF - no " + hex + " written"; return false; }

    const u32 phoff = rd32(&b[0x1C]), shoff = rd32(&b[0x20]);
    const u16 phent = rd16(&b[0x2A]), phnum = rd16(&b[0x2C]), shent = rd16(&b[0x2E]), shnum = rd16(&b[0x30]);
    if ((u64)phoff + (u64)phent * phnum > b.size() || (u64)shoff + (u64)shent * shnum > b.size()) {
        err = elf + ": its headers run past its end - no " + hex + " written";
        return false;
    }
    std::vector<Piece> pieces;
    for (u32 i = 1; i < shnum; i++) {
        const u8 *s = &b[shoff + i * shent];
        const u32 type = rd32(s + 4), flags = rd32(s + 8), addr = rd32(s + 12), off = rd32(s + 16), size = rd32(s + 20);
        if (!(flags & SHF_ALLOC) || type == SHT_NOBITS || size == 0) continue;
        if ((u64)off + size > b.size()) { err = elf + ": a section runs past the file's end - no " + hex + " written"; return false; }
        /*  its load address: where the loaded segment that carries its bytes is loaded */
        u32 load = addr;
        for (u32 p = 0; p < phnum; p++) {
            const u8 *h = &b[phoff + p * phent];
            const u32 ptype = rd32(h), poff = rd32(h + 4), paddr = rd32(h + 12), filesz = rd32(h + 16);
            if (ptype == 1 && off >= poff && (u64)off + size <= (u64)poff + filesz) { load = paddr + (off - poff); break; }
        }
        Piece pc = { load, off, size, i };
        pieces.push_back(pc);
    }
    std::stable_sort(pieces.begin(), pieces.end(), [](const Piece &x, const Piece &y) { return x.load < y.load; });

    std::string out;
    bool have_upper = false;
    u16 upper = 0;
    for (size_t k = 0; k < pieces.size(); k++) {
        u32 at = pieces[k].load;
        const u8 *p = &b[pieces[k].off];
        for (u32 left = pieces[k].size; left; ) {
            if (!have_upper || (u16)(at >> 16) != upper) {
                upper = (u16)(at >> 16);
                have_upper = true;
                const u8 ext[2] = { (u8)(upper >> 8), (u8)upper };
                record(out, 4, 0, ext, 2);
            }
            u32 n = left < 32 ? left : 32;
            const u32 to_block = 0x10000 - (at & 0xFFFF);
            if (n > to_block) n = to_block;
            record(out, 0, (u16)at, p, n);
            at += n; p += n; left -= n;
        }
    }
    record(out, 1, 0, 0, 0);

    if (crc_name) {
        const std::string stem = hex;
        char tail[16];
        const u32 crc = crc32_of(out);
        snprintf(tail, sizeof tail, "_%04X-%04X.hex", (unsigned)(crc >> 16), (unsigned)(crc & 0xFFFF));
        hex = stem + tail;
        remove_stale(stem, hex);
    }
    FILE *h = fopen(hex.c_str(), "wb");
    if (!h) { err = "cannot write " + hex; return false; }
    const bool ok = fwrite(out.data(), 1, out.size(), h) == out.size();
    if (fclose(h) != 0 || !ok) { err = "cannot write " + hex; return false; }
    return true;
}
