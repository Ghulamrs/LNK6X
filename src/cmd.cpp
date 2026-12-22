/*  cmd.cpp - the linker command file.
 *
 *  TI's language, not cmd.exe's, and only the part the bed uses: option lines that begin with
 *  two dashes, a MEMORY block of named ranges, and a SECTIONS block in which each entry says
 *  where its section is loaded, where it is run if that is somewhere else, what it must be
 *  aligned to, and what to write into the gaps. The order of the SECTIONS block is not
 *  decoration: it is the order the output sections appear in the image.
 */
#include "lnk.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

struct Lex {
    std::string s;
    size_t i;
    std::string err;
    Lex(const std::string &t) : s(t), i(0) {}

    void skip() {
        for (;;) {
            while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) i++;
            if (i + 1 < s.size() && s[i] == '/' && s[i + 1] == '*') {
                i += 2;
                while (i + 1 < s.size() && !(s[i] == '*' && s[i + 1] == '/')) i++;
                i = (i + 2 < s.size()) ? i + 2 : s.size();
                continue;
            }
            if (i + 1 < s.size() && s[i] == '/' && s[i + 1] == '/') {
                while (i < s.size() && s[i] != '\n') i++;
                continue;
            }
            break;
        }
    }
    /* a token is a run of the characters a name, a number or an option can be made of,
       or one punctuation mark */
    /* 1.12: a comment ends a token. `.text > RAM//code` sent .text to a range "RAM//code";
       `SECTIONS//all` was no SECTIONS, and its block was passed over with a warning a line,
       the link going on with every section put where it fitted. TI's linker (8.2.2, 8.3.13
       and 8.5.0) takes a comment against a name, a number or a brace as it takes one after
       a blank. */
    std::string next() {
        skip();
        if (i >= s.size()) return std::string();
        char c = s[i];
        if (strchr("{}:,=><()|", c)) { i++; return std::string(1, c); }       /* 1.16: and | of `> A | B` */
        size_t b = i;
        while (i < s.size() && !strchr(" \t\r\n{}:,=><()|", s[i])) {
            if (s[i] == '/' && i + 1 < s.size() && (s[i + 1] == '*' || s[i + 1] == '/')) break;
            i++;
        }
        return s.substr(b, i - b);
    }
    std::string peek() { size_t k = i; std::string t = next(); i = k; return t; }
    /*  A file name or an option with one in it, read to the next blank: `C:\ti\lib` and
     *  `..\..\lib\x.lib` hold characters next() stops at. Quotes are taken off. */
    std::string word() {
        skip();
        if (i < s.size() && s[i] == '"') {
            size_t e = s.find('"', i + 1);
            if (e == std::string::npos) e = s.size();
            std::string w = s.substr(i + 1, e - i - 1);
            i = e < s.size() ? e + 1 : e;
            return w;
        }
        size_t b = i;
        while (i < s.size() && !strchr(" \t\r\n", s[i])) {
            if (s[i] == '/' && i + 1 < s.size() && (s[i + 1] == '*' || s[i + 1] == '/')) break;
            i++;
        }
        return s.substr(b, i - b);
    }
};

/* ------------------------------------------------------------------ the preprocessor
 *
 *  1.6: TI's linker runs a command file through a C preprocessor, and TI's own files use it -
 *  CCS's OMAPL137.cmd keeps the DSP's ranges under `#ifdef DSP_CORE` and the ARM's under
 *  `#ifndef DSP_CORE`, for `--define=DSP_CORE=1`. This linker read the directives as tokens and
 *  every range of both cores as the file's, so the ARM's ROM was the DSP program's. What is read:
 *  #define (object-like), #undef, #if, #ifdef, #ifndef, #elif, #else, #endif, #include "file",
 *  #error and #warn; in #if, integers, names (an undefined one is 0), defined(NAME), and C's
 *  operators. A name defined is replaced by its value in the lines kept. */

typedef std::map<std::string, std::string> Defines;

bool id_start(char c) { return isalpha((unsigned char)c) || c == '_'; }
bool id_char(char c) { return isalnum((unsigned char)c) || c == '_'; }

/*  A line's names replaced by their values, again until nothing changes. A name that is part of
 *  something else - `.text`, `$x`, a path's `lib` in `..\lib\x.lib`, `x` in `0x100` - is left. */
std::string expand(const std::string &s, const Defines &defs, int depth = 0)
{
    if (defs.empty() || depth > 32) return s;
    std::string out;
    bool changed = false;
    for (size_t i = 0; i < s.size(); ) {
        if (s[i] == '"') {
            size_t e = s.find('"', i + 1);
            e = (e == std::string::npos) ? s.size() : e + 1;
            out.append(s, i, e - i); i = e; continue;
        }
        if (s[i] == '/' && i + 1 < s.size() && s[i + 1] == '*') {
            size_t e = s.find("*/", i + 2);
            e = (e == std::string::npos) ? s.size() : e + 2;
            out.append(s, i, e - i); i = e; continue;
        }
        if (s[i] == '/' && i + 1 < s.size() && s[i + 1] == '/') { out.append(s, i, std::string::npos); break; }
        if (id_start(s[i]) && (i == 0 || !(id_char(s[i - 1]) || strchr(".$\\/", s[i - 1])))) {
            size_t b = i;
            while (i < s.size() && id_char(s[i])) i++;
            std::string id = s.substr(b, i - b);
            Defines::const_iterator d = defs.find(id);
            if (d != defs.end()) { out += d->second; changed = true; } else out += id;
            continue;
        }
        if (id_char(s[i])) {                       /* a number, `0x100` with its letters */
            while (i < s.size() && id_char(s[i])) out += s[i++];
            continue;
        }
        out += s[i++];
    }
    return changed ? expand(out, defs, depth + 1) : out;
}

/*  A number as TI's linker reads one (1.8): C's `0x100`, `256` and `0400`, and the assembler's
 *  `100h` - hex digits that start with a digit and end in h or H, as TI's own c6747.cmd writes
 *  `L1D: o = 00F00000h l = 00008000h`. Read in C's way, `00F00000h` was octal 0 and stopped at
 *  the F, and the range was refused as "not read as a range". `end`, when given, is left after
 *  the number. */
unsigned long long ti_number(const char *p, const char **end)
{
    size_t n = 0;
    while (isxdigit((unsigned char)p[n])) n++;
    if (n > 0 && isdigit((unsigned char)p[0]) && (p[n] == 'h' || p[n] == 'H') && !id_char(p[n + 1])) {
        unsigned long long v = 0;
        for (size_t k = 0; k < n; k++) {
            char c = (char)tolower((unsigned char)p[k]);
            v = v * 16 + (unsigned)(isdigit((unsigned char)c) ? c - '0' : c - 'a' + 10);
        }
        if (end) *end = p + n + 1;
        return v;
    }
    char *e = 0;
    unsigned long long v = strtoull(p, &e, 0);
    if (end) *end = e;
    return v;
}

/*  An #if's expression, C's precedence. */
struct Expr {
    const std::string &s;
    size_t i;
    const Defines &defs;
    int depth;
    std::string bad;
    Expr(const std::string &t, const Defines &d, int dp) : s(t), i(0), defs(d), depth(dp) {}

    void ws() {
        for (;;) {
            while (i < s.size() && isspace((unsigned char)s[i])) i++;
            if (i + 1 < s.size() && s[i] == '/' && s[i + 1] == '*') {
                size_t e = s.find("*/", i + 2);
                i = (e == std::string::npos) ? s.size() : e + 2;
                continue;
            }
            if (i + 1 < s.size() && s[i] == '/' && s[i + 1] == '/') { while (i < s.size() && s[i] != '\n') i++; continue; }
            break;
        }
    }
    bool eat(const char *op) {
        ws();
        size_t n = strlen(op);
        if (s.compare(i, n, op) != 0) return false;
        /* `<` is not the start of `<<` or `<=`, `&` not of `&&`, `|` not of `||`, `!` not of `!=` */
        if (n == 1 && i + 1 < s.size() && strchr("<>&|=!", op[0])) {
            char c = s[i + 1];
            if ((op[0] == '<' && (c == '<' || c == '=')) || (op[0] == '>' && (c == '>' || c == '=')) ||
                (op[0] == '&' && c == '&') || (op[0] == '|' && c == '|') || (op[0] == '!' && c == '='))
                return false;
        }
        i += n;
        return true;
    }
    std::string ident() {
        ws();
        size_t b = i;
        if (i < s.size() && id_start(s[i])) while (i < s.size() && id_char(s[i])) i++;
        return s.substr(b, i - b);
    }
    long long primary() {
        ws();
        if (i >= s.size()) { if (bad.empty()) bad = "the expression ends early"; return 0; }
        if (eat("(")) { long long v = cond(); if (!eat(")")) if (bad.empty()) bad = "a ( is not closed"; return v; }
        if (eat("!")) return !primary();
        if (eat("~")) return ~primary();
        if (eat("-")) return -primary();
        if (eat("+")) return primary();
        if (isdigit((unsigned char)s[i])) {
            const char *e = 0;
            long long v = (long long)ti_number(s.c_str() + i, &e);
            i = (size_t)(e - s.c_str());
            while (i < s.size() && strchr("uUlL", s[i])) i++;
            return v;
        }
        if (id_start(s[i])) {
            std::string id = ident();
            if (id == "defined") {
                bool paren = eat("(");
                std::string n = ident();
                if (n.empty()) { if (bad.empty()) bad = "defined wants a name"; return 0; }
                if (paren && !eat(")")) { if (bad.empty()) bad = "defined( is not closed"; }
                return defs.count(n) ? 1 : 0;
            }
            Defines::const_iterator d = defs.find(id);
            if (d == defs.end()) return 0;           /* C's rule: a name nothing defines is 0 */
            if (depth > 32) { if (bad.empty()) bad = id + " is defined in terms of itself"; return 0; }
            Expr sub(d->second, defs, depth + 1);
            long long v = sub.cond();
            sub.ws();
            if (!sub.bad.empty()) { if (bad.empty()) bad = sub.bad; }
            else if (sub.i < sub.s.size() || d->second.find_first_not_of(" \t") == std::string::npos)
                { if (bad.empty()) bad = id + " is \"" + d->second + "\", which is not a number"; }
            return v;
        }
        if (bad.empty()) bad = std::string("'") + s[i] + "' is not read in an #if";
        return 0;
    }
    static int prec(const std::string &op) {
        static const char *const ops[][4] = {
            { "||" }, { "&&" }, { "|" }, { "^" }, { "&" }, { "==", "!=" },
            { "<=", ">=", "<", ">" }, { "<<", ">>" }, { "+", "-" }, { "*", "/", "%" } };
        for (int p = 0; p < 10; p++)
            for (int k = 0; k < 4 && ops[p][k]; k++) if (op == ops[p][k]) return p + 1;
        return 0;
    }
    std::string binop() {
        static const char *const all[] = { "||", "&&", "==", "!=", "<=", ">=", "<<", ">>",
                                           "|", "^", "&", "<", ">", "+", "-", "*", "/", "%" };
        for (size_t k = 0; k < sizeof all / sizeof *all; k++) {
            size_t at = i;
            if (eat(all[k])) { i = at; return all[k]; }
            i = at;
        }
        return std::string();
    }
    long long binary(int min) {
        long long l = primary();
        for (;;) {
            size_t at = i;
            std::string op = binop();
            int p = op.empty() ? 0 : prec(op);
            if (!p || p < min) { i = at; return l; }
            eat(op.c_str());
            long long r = binary(p + 1);
            if (op == "||") l = l || r;       else if (op == "&&") l = l && r;
            else if (op == "|") l |= r;       else if (op == "^") l ^= r;   else if (op == "&") l &= r;
            else if (op == "==") l = l == r;  else if (op == "!=") l = l != r;
            else if (op == "<=") l = l <= r;  else if (op == ">=") l = l >= r;
            else if (op == "<") l = l < r;    else if (op == ">") l = l > r;
            else if (op == "<<") l <<= (r & 63); else if (op == ">>") l >>= (r & 63);
            else if (op == "+") l += r;       else if (op == "-") l -= r;   else if (op == "*") l *= r;
            else if (!r) { if (bad.empty()) bad = "division by zero"; l = 0; }
            else if (op == "/") l /= r;       else l %= r;
        }
    }
    long long cond() {
        long long c = binary(1);
        if (eat("?")) {
            long long a = cond();
            if (!eat(":")) { if (bad.empty()) bad = "a ? without its :"; return 0; }
            long long b = cond();
            return c ? a : b;
        }
        return c;
    }
};

std::string dir_of(const std::string &path)
{
    size_t sl = path.find_last_of("/\\");
    return sl == std::string::npos ? std::string() : path.substr(0, sl + 1);
}

bool read_file(const std::string &path, std::string &text)
{
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    char buf[4096]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
    fclose(f);
    return true;
}

/*  The file's text with its directives done: a line they leave out, and the directive itself,
 *  become empty lines, so that a line number still counts the file's lines. */
bool preprocess(const std::string &path, const std::string &text, Defines &defs, std::string &out,
                std::string &err, int depth)
{
    struct Cond { bool parent, taking, taken, seen_else; size_t line; };
    std::vector<Cond> conds;
    bool in_comment = false;
    size_t lineno = 0;
    char where[32];
    for (size_t at = 0; at <= text.size(); ) {
        size_t nl = text.find('\n', at);
        size_t end = (nl == std::string::npos) ? text.size() : nl;
        std::string line = text.substr(at, end - at);
        at = end + 1;
        lineno++;
        size_t first_line = lineno;
        bool active = conds.empty() || conds.back().taking;
        size_t k = line.find_first_not_of(" \t");
        bool directive = !in_comment && k != std::string::npos && line[k] == '#';
        if (directive) {
            /* a directive goes on past a line that ends in a backslash */
            for (;;) {
                if (!line.empty() && line[line.size() - 1] == '\r') line.erase(line.size() - 1);
                if (line.empty() || line[line.size() - 1] != '\\' || at > text.size()) break;
                line.erase(line.size() - 1);
                size_t nl2 = text.find('\n', at);
                size_t end2 = (nl2 == std::string::npos) ? text.size() : nl2;
                line += " " + text.substr(at, end2 - at);
                at = end2 + 1;
                lineno++;
                out += "\n";
            }
            snprintf(where, sizeof where, "(%u)", (unsigned)first_line);
            const std::string here = path + where + ": ";
            size_t p = k + 1;
            while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) p++;
            size_t q = p;
            while (q < line.size() && id_char(line[q])) q++;
            const std::string dir = line.substr(p, q - p);
            std::string rest = line.substr(q);
            /* the rest without a trailing comment or blank */
            {
                size_t c = std::string::npos;
                for (size_t r = 0; r + 1 < rest.size(); r++)
                    if (rest[r] == '/' && (rest[r + 1] == '*' || rest[r + 1] == '/')) { c = r; break; }
                if (c != std::string::npos) {
                    /* a comment that does not end on this line opens one the next lines are in */
                    if (rest[c + 1] == '*' && rest.find("*/", c + 2) == std::string::npos) in_comment = true;
                    rest.erase(c);
                }
                size_t b = rest.find_first_not_of(" \t\r");
                size_t e = rest.find_last_not_of(" \t\r");
                rest = (b == std::string::npos) ? std::string() : rest.substr(b, e - b + 1);
            }
            out += "\n";
            if (dir == "if" || dir == "ifdef" || dir == "ifndef") {
                bool v = false;
                if (active) {
                    if (dir == "if") {
                        Expr x(rest, defs, 0);
                        long long r = x.cond();
                        x.ws();
                        if (x.bad.empty() && x.i < rest.size()) x.bad = "'" + rest.substr(x.i) + "' is left over";
                        if (!x.bad.empty()) { err = here + "#if " + rest + ": " + x.bad; return false; }
                        v = r != 0;
                    } else {
                        Expr x(rest, defs, 0);
                        std::string n = x.ident();
                        if (n.empty()) { err = here + "#" + dir + " wants a name"; return false; }
                        v = (defs.count(n) != 0) == (dir == "ifdef");
                    }
                }
                Cond c = { active, active && v, active && v, false, first_line };
                conds.push_back(c);
                continue;
            }
            if (dir == "elif" || dir == "else" || dir == "endif") {
                if (conds.empty()) { err = here + "#" + dir + " without an #if"; return false; }
                Cond &c = conds.back();
                if (dir == "endif") { conds.pop_back(); continue; }
                if (c.seen_else) { err = here + "#" + dir + " after the #else"; return false; }
                if (dir == "else") { c.seen_else = true; c.taking = c.parent && !c.taken; c.taken = true; continue; }
                bool v = false;
                if (c.parent && !c.taken) {
                    Expr x(rest, defs, 0);
                    long long r = x.cond();
                    x.ws();
                    if (x.bad.empty() && x.i < rest.size()) x.bad = "'" + rest.substr(x.i) + "' is left over";
                    if (!x.bad.empty()) { err = here + "#elif " + rest + ": " + x.bad; return false; }
                    v = r != 0;
                }
                c.taking = c.parent && !c.taken && v;
                if (c.taking) c.taken = true;
                continue;
            }
            if (!active) continue;                 /* the other directives count only where lines are kept */
            if (dir == "define") {
                Expr x(rest, defs, 0);
                std::string n = x.ident();
                if (n.empty()) { err = here + "#define wants a name"; return false; }
                if (x.i < rest.size() && rest[x.i] == '(') {
                    err = here + "#define " + n + "(...): a macro with arguments is not read by lnk6x - define a value";
                    return false;
                }
                std::string v = rest.substr(x.i);
                size_t b = v.find_first_not_of(" \t");
                defs[n] = (b == std::string::npos) ? std::string() : v.substr(b);
                continue;
            }
            if (dir == "undef") {
                Expr x(rest, defs, 0);
                std::string n = x.ident();
                if (n.empty()) { err = here + "#undef wants a name"; return false; }
                defs.erase(n);
                continue;
            }
            if (dir == "include") {
                std::string name = expand(rest, defs);
                if (name.size() < 2 || !((name[0] == '"' && name[name.size() - 1] == '"') || (name[0] == '<' && name[name.size() - 1] == '>'))) {
                    err = here + "#include wants a \"file\"";
                    return false;
                }
                name = name.substr(1, name.size() - 2);
                if (depth >= 16) { err = here + "#include " + name + ": included sixteen deep"; return false; }
                /* as written, from the current directory, then beside the file that includes it */
                std::string inc, sub, full = name;
                const bool relative = !(name[0] == '/' || name[0] == '\\' || (name.size() > 1 && name[1] == ':'));
                if (!read_file(full, inc)) {
                    inc.clear();
                    full = dir_of(path) + name;
                    if (!relative || dir_of(path).empty() || !read_file(full, inc)) {
                        err = here + "#include " + name + ": cannot open";
                        return false;
                    }
                }
                if (!preprocess(full, inc, defs, sub, err, depth + 1)) return false;
                /* the included lines in place of the directive's empty one */
                out.erase(out.size() - 1);
                out += sub;
                if (out.empty() || out[out.size() - 1] != '\n') out += "\n";
                continue;
            }
            if (dir == "error") { err = here + "#error " + rest; return false; }
            if (dir == "warn" || dir == "warning") { fprintf(stderr, "lnk6x: warning: %s%s\n", here.c_str(), rest.c_str()); continue; }
            err = here + "#" + dir + " is not a directive lnk6x reads (#define, #undef, #if, #ifdef, #ifndef, #elif, #else, #endif, #include, #error, #warn)";
            return false;
        }
        /*  An ordinary line: kept, with its names replaced, or left out. Whether it ends inside a
         *  comment is followed either way, so a `#` in a comment's text is not a directive. */
        for (size_t r = 0; r < line.size(); r++) {
            if (in_comment) { if (line[r] == '*' && r + 1 < line.size() && line[r + 1] == '/') { in_comment = false; r++; } continue; }
            if (line[r] == '"') { size_t e = line.find('"', r + 1); if (e == std::string::npos) break; r = e; continue; }
            if (line[r] == '/' && r + 1 < line.size() && line[r + 1] == '/') break;
            if (line[r] == '/' && r + 1 < line.size() && line[r + 1] == '*') { in_comment = true; r++; }
        }
        if (active) out += expand(line, defs);
        if (nl != std::string::npos) out += "\n";
        if (nl == std::string::npos) break;
    }
    if (!conds.empty()) {
        snprintf(where, sizeof where, "(%u)", (unsigned)conds.back().line);
        err = path + where + ": this #if has no #endif";
        return false;
    }
    return true;
}

/*  TI's own C runtime, by the names its libraries go by: RTS6x stands for it in every GRIDE
 *  build of the C6747, on the command line already. */
bool ti_runtime_name(const std::string &leaf)
{
    std::string l;
    for (size_t i = 0; i < leaf.size(); i++) l += (char)tolower((unsigned char)leaf[i]);
    if (l == "libc.a") return true;
    return l.size() > 7 && l.compare(0, 3, "rts") == 0 && l.compare(l.size() - 4, 4, ".lib") == 0;
}

bool file_exists(const std::string &p)
{
    FILE *f = fopen(p.c_str(), "rb");
    if (f) fclose(f);
    return f != 0;
}

bool ends_with_ci(const std::string &s, const char *e)
{
    size_t n = strlen(e);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++) if (tolower((unsigned char)s[s.size() - n + i]) != e[i]) return false;
    return true;
}

u32 number(const std::string &t) { return (u32)ti_number(t.c_str(), 0); }

/*  2026-12-18: the value of `sym = expr;`, as TI's linker reads one: C's operators and precedence over
 *  numbers and the names the file has assigned above, ended by `;`. What TI's linker refuses is
 *  refused with its words: `^` is an illegal input character, a name nothing assigned is an
 *  undefined symbol, and a missing `;` is found at the next line's first token: "operator expected"
 *  where that is a number, `expecting ";"` otherwise. */
struct AsgExpr {
    const std::string &s;
    size_t i;
    const std::map<std::string, u32> &known;
    std::string bad, undef;
    size_t at;                                  /* where the first fault is, for its line */
    AsgExpr(const std::string &t, size_t from, const std::map<std::string, u32> &k)
        : s(t), i(from), known(k), at(0) {}
    void ws() {
        for (;;) {
            while (i < s.size() && isspace((unsigned char)s[i])) i++;
            if (i + 1 < s.size() && s[i] == '/' && s[i + 1] == '*') {
                size_t e = s.find("*/", i + 2);
                i = (e == std::string::npos) ? s.size() : e + 2;
                continue;
            }
            if (i + 1 < s.size() && s[i] == '/' && s[i + 1] == '/') { while (i < s.size() && s[i] != '\n') i++; continue; }
            break;
        }
    }
    void fail(const std::string &m) { if (bad.empty()) { bad = m; at = i; } }
    std::string token_here() {
        size_t e = i;
        while (e < s.size() && !isspace((unsigned char)s[e]) && s[e] != ';') e++;
        return s.substr(i, e - i);
    }
    bool eat(const char *op) {
        ws();
        size_t n = strlen(op);
        if (s.compare(i, n, op) != 0) return false;
        if (n == 1 && i + 1 < s.size()) {
            char c = s[i + 1];
            if ((op[0] == '<' && (c == '<' || c == '=')) || (op[0] == '>' && (c == '>' || c == '=')) ||
                (op[0] == '&' && c == '&') || (op[0] == '|' && c == '|') || (op[0] == '!' && c == '=') ||
                (op[0] == '=' && c == '='))
                return false;
        }
        i += n;
        return true;
    }
    long long primary() {
        ws();
        if (i >= s.size()) { fail("the expression ends early"); return 0; }
        if (s[i] == '^') { fail("illegal input character:  \"^\""); return 0; }
        if (eat("(")) { long long v = binary(1); if (!eat(")")) fail("a ( is not closed"); return v; }
        if (eat("!")) return !primary();
        if (eat("~")) return ~primary();
        if (eat("-")) return -primary();
        if (eat("+")) return primary();
        if (isdigit((unsigned char)s[i])) {
            const char *e = 0;
            long long v = (long long)ti_number(s.c_str() + i, &e);
            i = (size_t)(e - s.c_str());
            return v;
        }
        if (s[i] == '.' && (i + 1 >= s.size() || !id_char(s[i + 1]))) {
            fail("'.' is the current address, and lnk6x reads it only as `sym = .;` inside an output section's braces");
            return 0;
        }
        if (id_start(s[i]) || s[i] == '$' || s[i] == '.') {
            size_t b = i;
            while (i < s.size() && (id_char(s[i]) || s[i] == '$' || s[i] == '.')) i++;
            std::string id = s.substr(b, i - b);
            std::map<std::string, u32>::const_iterator k = known.find(id);
            if (k != known.end()) return (long long)k->second;
            if (undef.empty()) undef = id;
            return 0;
        }
        fail("illegal input character:  \"" + std::string(1, s[i]) + "\"");
        return 0;
    }
    static int prec(const std::string &op) {
        static const char *const ops[][4] = {
            { "||" }, { "&&" }, { "|" }, { "&" }, { "==", "!=" },
            { "<=", ">=", "<", ">" }, { "<<", ">>" }, { "+", "-" }, { "*", "/", "%" } };
        for (int p = 0; p < 9; p++)
            for (int k = 0; k < 4 && ops[p][k]; k++) if (op == ops[p][k]) return p + 1;
        return 0;
    }
    std::string binop() {
        static const char *const all[] = { "||", "&&", "==", "!=", "<=", ">=", "<<", ">>",
                                           "|", "&", "<", ">", "+", "-", "*", "/", "%" };
        for (size_t k = 0; k < sizeof all / sizeof *all; k++) {
            size_t b = i;
            if (eat(all[k])) { i = b; return all[k]; }
            i = b;
        }
        return std::string();
    }
    long long binary(int min) {
        long long l = primary();
        for (;;) {
            if (!bad.empty()) return l;
            size_t b = i;
            std::string op = binop();
            int p = op.empty() ? 0 : prec(op);
            if (!p || p < min) { i = b; return l; }
            eat(op.c_str());
            long long r = binary(p + 1);
            if (op == "||") l = l || r;       else if (op == "&&") l = l && r;
            else if (op == "|") l |= r;       else if (op == "&") l &= r;
            else if (op == "==") l = l == r;  else if (op == "!=") l = l != r;
            else if (op == "<=") l = l <= r;  else if (op == ">=") l = l >= r;
            else if (op == "<") l = l < r;    else if (op == ">") l = l > r;
            else if (op == "<<") l <<= (r & 63); else if (op == ">>") l = (long long)((unsigned long long)(u32)l >> (r & 63));
            else if (op == "+") l += r;       else if (op == "-") l -= r;   else if (op == "*") l *= r;
            else if (!r) { fail("division by zero"); l = 0; }
            else if (op == "/") l /= r;       else l %= r;
        }
    }
    /*  The whole statement, its `;` taken. */
    u32 statement() {
        long long v = binary(1);
        ws();
        if (bad.empty()) {
            if (i < s.size() && s[i] == ';') i++;
            else if (i < s.size() && s[i] == '^') fail("illegal input character:  \"^\"");
            /* TI's two words for it: a number after an operand wants an operator, anything else the `;`
               (its message doubles the quotes round the ;) */
            else if (i < s.size() && isdigit((unsigned char)s[i])) fail("operator expected instead of \"" + token_here() + "\"");
            else if (i < s.size()) fail("expecting \"\";\"\" instead of \"" + token_here() + "\"");
            else fail("the assignment has no ;");
        }
        if (bad.empty() && !undef.empty()) { bad = "undefined symbol \"" + undef + "\" used in expression"; at = i; }
        return (u32)v;
    }
};

unsigned line_at(const std::string &s, size_t pos)
{
    unsigned n = 1;
    for (size_t k = 0; k < pos && k < s.size(); k++) if (s[k] == '\n') n++;
    return n;
}

/*  An assignment's name, read from `at`: the identifier, and then whether `=` follows it (1), an
 *  operator-assignment that TI's linker does not read (2, `op` set to it), or neither (0). */
int assignment_at(const std::string &s, size_t at, std::string &name, std::string &op)
{
    size_t i = at;
    if (i >= s.size() || !(id_start(s[i]) || s[i] == '$')) return 0;
    while (i < s.size() && (id_char(s[i]) || s[i] == '$' || s[i] == '.')) i++;
    name = s.substr(at, i - at);
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
    if (i < s.size() && s[i] == '=' && (i + 1 >= s.size() || s[i + 1] != '=')) return 1;
    static const char *const ops[] = { "<<=", ">>=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", 0 };
    for (int k = 0; ops[k]; k++)
        if (s.compare(i, strlen(ops[k]), ops[k]) == 0) { op = ops[k]; return 2; }
    return 0;
}

std::string lower(const std::string &s)
{
    std::string l;
    for (size_t i = 0; i < s.size(); i++) l += (char)tolower((unsigned char)s[i]);
    return l;
}

std::map<std::string, u32> absolutes(const Cmd &cmd)
{
    std::map<std::string, u32> known;
    for (size_t k = 0; k < cmd.assigns.size(); k++)
        if (cmd.assigns[k].where < 0) known[cmd.assigns[k].name] = cmd.assigns[k].value;
    return known;
}

/*  The body of an output section's `{ ... }`, the opening brace already taken (1.16: every item
 *  of it, in the order written - lnk.h, InItem):
 *    *(.text:fast)  isr.obj(.text, .const)  isr.obj  rts.lib<a.obj b.obj>(.text)  -l rts.lib<a.obj>(.text)
 *    sym = .;   sym = expr;   . += n;   . = align(n);
 *  An input spec takes the input sections it names out of wherever their own names would send them
 *  (link.cpp, build_sections). Until 1.16 only `*(name)` was read, and only to order the parts of a
 *  section of that same name: a file, a library member or another section's name was passed over. */
bool input_list(Lex &lx, SecSpec &sp, Cmd &cmd, const std::string &path, std::string &err)
{
    sp.has_list = true;
    auto here = [&](size_t at) { return path + "(" + std::to_string(line_at(lx.s, at)) + "): "; };
    const std::string &s = lx.s;
    bool closed = false;
    for (;;) {
        lx.skip();
        if (lx.i >= s.size()) break;
        const size_t start = lx.i;
        const char c = s[start];
        if (c == '}') { lx.i++; closed = true; break; }
        if (c == ';' || c == ',') { lx.i++; continue; }
        if (c == '{') { err = here(start) + "a { inside the braces of " + sp.name + " is not read"; return false; }

        /*  `.` moved: a hole. TI's linker reads `. += n;`, `. = . + n;` and `. = align(n);`. */
        if (c == '.' && (start + 1 >= s.size() || !(id_char(s[start + 1]) || strchr(".:$*?", s[start + 1])))) {
            size_t j = start + 1;
            auto ws = [&]() { while (j < s.size() && isspace((unsigned char)s[j])) j++; };
            ws();
            InItem it;
            it.line = line_at(s, start);
            const std::map<std::string, u32> known = absolutes(cmd);
            const std::string only = here(start) + "lnk6x reads `. += n;` and `. = align(n);` in an output section (" + sp.name +
                                     "), and no other move of `.`";
            if (s.compare(j, 2, "+=") == 0) {
                AsgExpr x(s, j + 2, known);
                it.kind = InItem::DOT_ADD; it.n = x.statement();
                if (!x.bad.empty()) { err = here(x.at) + x.bad; return false; }
                lx.i = x.i;
            } else if (j < s.size() && s[j] == '=' && (j + 1 >= s.size() || s[j + 1] != '=')) {
                j++; ws();
                size_t e = j;
                while (e < s.size() && isalpha((unsigned char)s[e])) e++;
                if (lower(s.substr(j, e - j)) == "align") {
                    j = e; ws();
                    if (j >= s.size() || s[j] != '(') { err = only; return false; }
                    AsgExpr x(s, j, known);
                    it.kind = InItem::DOT_ALIGN; it.n = (u32)x.binary(1);
                    if (x.bad.empty() && !x.undef.empty()) { x.bad = "undefined symbol \"" + x.undef + "\" used in expression"; x.at = x.i; }
                    if (!x.bad.empty()) { err = here(x.at) + x.bad; return false; }
                    x.ws();
                    if (x.i < s.size() && s[x.i] == ';') x.i++;
                    lx.i = x.i;
                    if (it.n == 0) it.n = 1;
                } else if (j < s.size() && s[j] == '.' && (j + 1 >= s.size() || !id_char(s[j + 1]))) {
                    j++; ws();
                    if (j >= s.size() || s[j] != '+') { err = only; return false; }
                    AsgExpr x(s, j + 1, known);
                    it.kind = InItem::DOT_ADD; it.n = x.statement();
                    if (!x.bad.empty()) { err = here(x.at) + x.bad; return false; }
                    lx.i = x.i;
                } else { err = only; return false; }
            } else { err = only; return false; }
            sp.items.push_back(it);
            continue;
        }

        std::string name, op;
        const int asg = assignment_at(s, start, name, op);
        if (asg == 2) {
            err = here(start) + "lnk6x does not read \"" + op + "\" in an output section (" + sp.name + ") - write the value out";
            return false;
        }
        if (asg == 1) {
            lx.i = s.find('=', start) + 1;
            lx.skip();
            Cmd::Assign a;
            a.name = name; a.sec = sp.name; a.value = 0; a.where = -1; a.line = line_at(s, start);
            size_t j = lx.i;
            if (j < s.size() && s[j] == '.' && (j + 1 >= s.size() || !id_char(s[j + 1]))) {
                lx.i = j + 1;
                lx.skip();
                if (lx.i < s.size() && s[lx.i] == ';') lx.i++;
                else {
                    err = here(lx.i) + "lnk6x reads `" + name + " = .;` and nothing else after the `.` in an output section (" + sp.name + ")";
                    return false;
                }
                a.where = 5;
                InItem it;
                it.kind = InItem::SYM; it.assign = (int)cmd.assigns.size(); it.line = a.line;
                sp.items.push_back(it);
            } else {
                AsgExpr x(s, lx.i, absolutes(cmd));
                a.value = x.statement();
                if (!x.bad.empty()) { err = here(x.at) + x.bad; return false; }
                lx.i = x.i;
                a.sec.clear();
            }
            cmd.assigns.push_back(a);
            continue;
        }

        /*  An input spec. Read from the text itself: a file's name holds what a token ends at (`C:\o\isr.obj`),
         *  and a section's name its colons. */
        InItem it;
        it.line = line_at(s, start);
        if (s.compare(start, 10, "--library=") == 0) lx.i = start + 10;
        else if (s.compare(start, 2, "-l") == 0) { lx.i = start + 2; lx.skip(); }
        if (lx.i < s.size() && s[lx.i] == '"') {
            size_t e = s.find('"', lx.i + 1);
            if (e == std::string::npos) { err = here(start) + "a \" is not closed"; return false; }
            it.file = s.substr(lx.i + 1, e - lx.i - 1);
            lx.i = e + 1;
        } else {
            const size_t b = lx.i;
            while (lx.i < s.size() && !isspace((unsigned char)s[lx.i]) && !strchr("(<{};,", s[lx.i])) {
                if (s[lx.i] == '/' && lx.i + 1 < s.size() && (s[lx.i + 1] == '*' || s[lx.i + 1] == '/')) break;
                lx.i++;
            }
            it.file = s.substr(b, lx.i - b);
        }
        auto names = [&](char close, std::vector<std::string> &to) -> bool {
            lx.i++;
            for (;;) {
                lx.skip();
                if (lx.i >= s.size()) { err = here(start) + "a " + std::string(1, close == ')' ? '(' : '<') + " is not closed"; return false; }
                if (s[lx.i] == close) { lx.i++; return true; }
                if (s[lx.i] == ',') { lx.i++; continue; }
                const size_t b = lx.i;
                while (lx.i < s.size() && !isspace((unsigned char)s[lx.i]) && s[lx.i] != ',' && s[lx.i] != close) lx.i++;
                to.push_back(s.substr(b, lx.i - b));
            }
        };
        lx.skip();
        if (lx.i < s.size() && s[lx.i] == '<') { it.has_members = true; if (!names('>', it.members)) return false; lx.skip(); }
        bool paren = false;
        if (lx.i < s.size() && s[lx.i] == '(') { paren = true; if (!names(')', it.secs)) return false; }
        if (it.file.empty() && !paren) {
            err = here(start) + "\"" + s.substr(start, 1) + "\" is not read in the braces of " + sp.name;
            return false;
        }
        if (it.file.empty()) it.file = "*";
        if (paren && it.secs.empty()) continue;            /* `*()`: names nothing */
        sp.items.push_back(it);
    }
    if (!closed) { err = path + ": SECTIONS: the { of " + sp.name + " is not closed"; return false; }
    /*  `sym = .` before every input and every move of `.` is the section's start, and one after them
     *  all its end - as it was read before 1.16; between two it is the place the layout reaches there. */
    for (size_t k = 0; k < sp.items.size(); k++) {
        if (sp.items[k].kind != InItem::SYM) continue;
        bool before = false, after = false;
        for (size_t j = 0; j < sp.items.size(); j++) {
            if (sp.items[j].kind == InItem::SYM) continue;
            if (j < k) before = true; else after = true;
        }
        Cmd::Assign &a = cmd.assigns[sp.items[k].assign];
        a.where = !before ? 0 : !after ? 1 : 5;
    }
    return true;
}

/*  Where a section goes, after `>`, `>>`, `load =` or `run =`: a range, `A | B`, or an address; then
 *  `(HIGH)` and `PAGE n`. */
bool parse_place(Lex &lx, Place &p, const std::string &what, std::string &err)
{
    p = Place();
    for (;;) {
        const std::string t = lx.next();
        if (t.empty() || (t.size() == 1 && strchr("{}:,=><()|", t[0]))) {
            err = what + ": a memory range or an address is expected" + (t.empty() ? std::string() : " instead of \"" + t + "\"");
            return false;
        }
        if (isdigit((unsigned char)t[0])) {
            const char *e = 0;
            const unsigned long long v = ti_number(t.c_str(), &e);
            if (*e) { err = what + ": \"" + t + "\" is not an address"; return false; }
            if (!p.names.empty() || lx.peek() == "|") { err = what + ": an address cannot be one of several places (|)"; return false; }
            p.fixed = true; p.addr = (u32)v;
            break;
        }
        p.names.push_back(t);
        if (lx.peek() == "|") { lx.next(); continue; }
        break;
    }
    if (lx.peek() == "(") {
        const size_t at = lx.i;
        lx.next();
        const std::string h = lower(lx.next());
        if (h == "high" && lx.peek() == ")") { lx.next(); p.high = true; }
        else lx.i = at;
    }
    if (lower(lx.peek()) == "page") {
        lx.next(); p.page = (int)number(lx.next());
        if (p.page != 0) { err = what + ": PAGE " + std::to_string(p.page) + " - " + "lnk6x links the C6000's one address space, PAGE 0, and no other page"; return false; }
    }
    return true;
}

/*  An entry's properties, before its braces or after them: `> RANGE`, `load = `, `run = `, align(n),
 *  palign(n), fill = n, type = T, table(name), START(sym) and its kin, PAGE n. Stops in front of a `{`
 *  (brace set) or of what is no property - the next entry's name. `gi` is the GROUP's index when the
 *  entry is a GROUP or UNION itself, else -1. */
bool props(Lex &lx, SecSpec &sp, Cmd &cmd, int gi, const std::string &path, std::string &err, bool &brace)
{
    brace = false;
    bool comma = false;
    for (;;) {
        const size_t at = lx.i;
        const std::string k = lx.peek();
        const std::string kl = lower(k);
        const std::string where = path + "(" + std::to_string(line_at(lx.s, at + 1)) + "): " + sp.name;
        auto value = [&](u32 &to) -> bool {         /* `= n` or `(n)` */
            lx.next();
            bool par = false;
            if (lx.peek() == "=") lx.next();
            if (lx.peek() == "(") { lx.next(); par = true; }
            const std::string v = lx.next();
            if (v.empty() || !isdigit((unsigned char)v[0])) { err = where + ": " + kl + " wants a number" + (v.empty() ? std::string() : ", not \"" + v + "\""); return false; }
            to = number(v);
            if (par && lx.peek() == ")") lx.next();
            return true;
        };
        if (k == ",") { lx.next(); comma = true; continue; }
        if (k == ":") { lx.next(); continue; }
        if (k == "{") { brace = true; return true; }
        if (k == ">") {
            lx.next();
            bool split = false;
            if (lx.i < lx.s.size() && lx.s[lx.i] == '>') { lx.i++; split = true; }
            if (!parse_place(lx, sp.lp, where, err)) return false;
            sp.lp.split = split;
            comma = false; continue;
        }
        if (kl == "load" || kl == "run") {
            lx.next();
            bool split = false;
            if (lx.peek() == "=") lx.next();
            else if (lx.peek() == ">") {
                lx.next();
                if (lx.i < lx.s.size() && lx.s[lx.i] == '>') { lx.i++; split = true; }
            }
            Place &p = kl == "load" ? sp.lp : sp.rp;
            if (!parse_place(lx, p, where, err)) return false;
            p.split = split;
            comma = false; continue;
        }
        if (kl == "align") { if (!value(sp.align)) return false; sp.has_align = true; comma = false; continue; }
        if (kl == "palign") {
            if (!value(sp.palign)) return false;
            if (sp.palign > sp.align || !sp.has_align) { sp.align = sp.palign; sp.has_align = true; }
            comma = false; continue;
        }
        if (kl == "fill") { if (!value(sp.fill)) return false; sp.has_fill = true; comma = false; continue; }
        if (kl == "type") {
            lx.next();
            if (lx.peek() == "=") lx.next();
            const std::string v = lx.next();
            if (v == "NOINIT") sp.type = SEC_NOINIT;
            else if (v == "NOLOAD") sp.type = SEC_NOLOAD;
            else if (v == "DSECT") sp.type = SEC_DSECT;
            else if (v == "COPY") sp.type = SEC_COPY;
            else { err = where + ": type = " + v + " - lnk6x reads NOINIT, NOLOAD, DSECT and COPY"; return false; }
            comma = false; continue;
        }
        /*  table(BINIT): the boot copy table, which the startup code copies before main (link.cpp,
         *  compose_binit). table(name): a table of the program's own, in .ovly, for copy_in(&name). */
        if (kl == "table") {
            lx.next();
            std::string table;
            if (lx.next() != "(" || (table = lx.next()).empty() || table == ")") {
                err = where + ": table needs a name in parentheses, table(BINIT) or table(name)";
                return false;
            }
            if (lx.peek() == ",") {
                std::string rest;
                while (!lx.peek().empty() && lx.peek() != ")") rest += lx.next();
                err = where + ": table(" + table + rest + ") - lnk6x writes a copy table's sections as they are, "
                      "and does not read a table's own compression; write table(" + table + ")";
                return false;
            }
            if (lx.next() != ")") { err = where + ": table(" + table + " is not closed"; return false; }
            if (gi >= 0) { err = where + ": table() on a GROUP or UNION is not read by lnk6x - give it to each member"; return false; }
            if (table == "BINIT") sp.binit = true;
            else if (std::find(sp.tables.begin(), sp.tables.end(), table) == sp.tables.end()) sp.tables.push_back(table);
            comma = false; continue;
        }
        /*  crc_table(): TI's lnk6x for the C6000 (8.2.2, 8.3.13, 8.5.0) reads it, warns and makes no table.
         *  The same here, in its words. */
        if (kl == "crc_table") {
            lx.next();
            std::string inner;
            if (lx.peek() == "(") {
                lx.next();
                int depth = 1;
                while (depth) {
                    const std::string t = lx.next();
                    if (t.empty()) break;
                    if (t == "(") depth++;
                    if (t == ")") { if (!--depth) break; }
                    if (inner.empty() && t != "(") inner = t;
                }
            }
            cmd.warnings.push_back(where + ": crc_table(" + inner + ") operator ignored: TI's lnk6x makes no CRC table for the "
                                   "C6000 (\"linker will only generate a CRC table when creating an executable file\"), and neither does lnk6x");
            comma = false; continue;
        }
        {
            static const struct { const char *name; int where; } ops[] = {
                { "start", 0 }, { "end", 1 }, { "size", 2 }, { "run_start", 0 }, { "run_end", 1 }, { "run_size", 2 },
                { "load_start", 3 }, { "load_end", 4 }, { "load_size", 2 }, { 0, 0 } };
            int op = -1;
            for (int i = 0; ops[i].name; i++) if (kl == ops[i].name) op = i;
            if (op >= 0) {
                lx.next();
                std::string sym;
                if (lx.next() != "(" || (sym = lx.next()).empty() || sym == ")" || lx.next() != ")") {
                    err = where + ": " + k + " needs a symbol in parentheses, " + k + "(name)";
                    return false;
                }
                Cmd::Assign a;
                a.name = sym; a.sec = sp.name; a.value = 0; a.where = ops[op].where; a.line = line_at(lx.s, at + 1);
                a.group = gi;
                cmd.assigns.push_back(a);
                comma = false; continue;
            }
        }
        if (kl == "page") {
            lx.next(); sp.lp.page = (int)number(lx.next());
            if (sp.lp.page != 0) { err = where + ": PAGE " + std::to_string(sp.lp.page) + " - " + "lnk6x links the C6000's one address space, PAGE 0, and no other page"; return false; }
            comma = false; continue;
        }
        if (kl == "block") {
            err = where + ": block() is not read by lnk6x - align the section instead (align(n))";
            return false;
        }
        /*  TI's linker has no `retain` here (8.2.2, 8.3.13, 8.5.0: bad section property): a section is kept by
         *  .retain or #pragma RETAIN in its source, or by --retain. It was read as the next section's name. */
        if (comma || kl == "retain" || k == "(") {
            err = where + ": bad section property: \"" + k + "\"";
            if (kl == "retain") err += " - a section is kept by .retain or #pragma RETAIN in its source, or by --retain=";
            return false;
        }
        return true;
    }
}

/*  An entry's name: the lexer breaks on the colon of `.text:isr`, and a colon against the name and
 *  a name against the colon join it, as TI's linker reads it. */
void whole_name(Lex &lx, std::string &name)
{
    while (lx.i + 1 < lx.s.size() && lx.s[lx.i] == ':' && (id_char(lx.s[lx.i + 1]) || lx.s[lx.i + 1] == '.')) {
        lx.i++;
        name += ":" + lx.next();
    }
}

/*  One output section's entry, its name read: properties, braces, properties. */
bool section_entry(Lex &lx, SecSpec &sp, Cmd &cmd, const std::string &path, std::string &err)
{
    sp.align = 0; sp.has_align = false;
    sp.fill = 0;  sp.has_fill = false;
    sp.line = line_at(lx.s, lx.i);
    /*  `.text: _c_int00 > 0xC1000000`, a space after the colon and then a name and a placement: the subsection
     *  .text:_c_int00 is meant, and that is how it is read here. TI's linker reads two sections, .text with no
     *  placement (it warns) and one named _c_int00 - so the note says to write it without the space. */
    {
        Lex look = lx;
        if (look.peek() == ":") {
            look.next();
            const std::string id = look.next(), then = look.peek();
            static const char *const kw[] = { "load", "run", "align", "palign", "fill", "type", "table", "crc_table", "start", "end",
                                              "size", "run_start", "run_end", "run_size", "load_start", "load_end", "load_size",
                                              "page", "block", 0 };
            bool word = !id.empty() && (id_start(id[0]) || id[0] == '.');
            for (int k = 0; kw[k] && word; k++) if (lower(id) == kw[k]) word = false;
            if (word && (then == ">" || then == ">>" || lower(then) == "load" || lower(then) == "run")) {
                cmd.warnings.push_back("note: " + path + "(" + std::to_string(sp.line) + "): \"" + sp.name + ": " + id + "\" is read as the subsection " +
                                       sp.name + ":" + id + " and placed as the line says. TI's lnk6x reads that line as " + sp.name +
                                       " alone, with no placement, and warns - write " + sp.name + ":" + id + ", no space after the colon, for both");
                sp.name += ":" + id;
                lx = look;
            }
        }
    }
    bool brace = false;
    const size_t said = cmd.warnings.size(), named = cmd.assigns.size();
    if (!props(lx, sp, cmd, -1, path, err, brace)) return false;
    if (brace) {
        lx.next();
        if (!input_list(lx, sp, cmd, path, err)) return false;
        if (!props(lx, sp, cmd, -1, path, err, brace)) return false;
        if (brace) { err = path + "(" + std::to_string(line_at(lx.s, lx.i)) + "): " + sp.name + " has two { }"; return false; }
    }
    sp.load = sp.lp.names.empty() ? std::string() : sp.lp.names[0];
    sp.run = sp.rp.names.empty() ? std::string() : sp.rp.names[0];
    /*  Anything more than `name > RANGE` is a form: Link::allocate orders the sections of a file with one as
     *  TI's linker does, and those of a file of plain lines as 1.15 did. */
    if (sp.has_list || sp.has_align || sp.has_fill || sp.binit || sp.lp.names.size() > 1 || sp.lp.fixed || sp.lp.high || sp.lp.split ||
        sp.lp.page >= 0 || sp.rp.given() || sp.palign || sp.type != SEC_NORMAL || !sp.tables.empty() ||
        cmd.warnings.size() != said || cmd.assigns.size() != named)
        cmd.forms = true;
    return true;
}

} /* namespace */

/*  1.16: a section pattern against a name. */
static bool glob(const char *p, const char *n, bool ci)
{
    for (; *p; p++, n++) {
        if (*p == '*') {
            while (p[1] == '*') p++;
            for (const char *t = n; ; t++) { if (glob(p + 1, t, ci)) return true; if (!*t) return false; }
        }
        if (!*n) return false;
        if (*p == '?') continue;
        if (ci ? tolower((unsigned char)*p) != tolower((unsigned char)*n) : *p != *n) return false;
    }
    return !*n;
}

bool pattern_matches(const std::string &pattern, const std::string &name)
{
    if (glob(pattern.c_str(), name.c_str(), false)) return true;
    /* and each shorter name the colons make: `.text` takes `.text:isr:retain`, `.text:f*` takes `.text:fast:x` */
    for (size_t c = name.find(':'); c != std::string::npos; c = name.find(':', c + 1))
        if (c > 0 && glob(pattern.c_str(), name.substr(0, c).c_str(), false)) return true;
    return false;
}

bool glob_ci(const std::string &pattern, const std::string &name)
{
    return glob(pattern.c_str(), name.c_str(), true);
}

bool sec_matches(const std::string &pattern, const std::string &name)
{
    if (!pattern.empty() && pattern[pattern.size() - 1] == '*')
        return name.compare(0, pattern.size() - 1, pattern, 0, pattern.size() - 1) == 0;
    return pattern == name;
}

std::string base_section(const std::string &name)
{
    size_t c = name.find(':');
    return (c == std::string::npos) ? name : name.substr(0, c);
}

Range *Cmd::range(const std::string &name, int page)
{
    for (size_t i = 0; i < mem.size(); i++) if (mem[i].name == name && (page < 0 || mem[i].page == page)) return &mem[i];
    return 0;
}

bool Cmd::parse(const std::string &path, std::string &err)
{
    std::string raw, text;
    if (!read_file(path, raw)) { err = path + ": cannot open"; return false; }
    if (!preprocess(path, raw, defines, text, err, 0)) return false;

    /*  A file the command file names: as written, from the current directory, else beside the
     *  command file - TI's board files name theirs from the project, `..\..\lib\x.lib`. */
    const std::string here = dir_of(path);
    auto located = [&](const std::string &name) -> std::string {
        if (file_exists(name) || here.empty()) return name;
        const bool relative = !(name[0] == '/' || name[0] == '\\' || (name.size() > 1 && name[1] == ':'));
        if (relative && file_exists(here + name)) return here + name;
        return name;
    };
    auto library = [&](const std::string &name) {
        if (name.empty()) return;
        size_t sl = name.find_last_of("/\\");
        const std::string leaf = sl == std::string::npos ? name : name.substr(sl + 1);
        if (ti_runtime_name(leaf) && leaf != "rts6x.lib" && leaf != "rts6xd.lib") {
            fprintf(stderr, "lnk6x: note: %s names TI's runtime %s - not linked: RTS6x, GRIDE's runtime, stands for it\n",
                    path.c_str(), name.c_str());
            return;
        }
        inputs.push_back(located(name));
    };

    Lex lx(text);
    size_t unread = 0;                        /* lines with something this does not read */
    for (;;) {
        std::string t = lx.next();
        if (t.empty()) break;

        /*  1.6: libraries and where to look for them, and objects, named in the file. An option
         *  is read again as a whole word first: `-l..\..\lib\x.lib` and `--search_path=C:\x` hold
         *  characters a token ends at. */
        if (t[0] == '-' && t.size() > 1) {
            lx.i -= t.size();
            const std::string w = lx.word();
            if (w == "-l" || w == "--library") { library(lx.word()); continue; }
            if (w == "-i" || w == "--search_path") {
                std::string d = lx.word();
                if (!d.empty()) libdirs.push_back(located(d));
                continue;
            }
            if (w.compare(0, 10, "--library=") == 0) { library(w.substr(10)); continue; }
            if (w.compare(0, 14, "--search_path=") == 0) { libdirs.push_back(located(w.substr(14))); continue; }
            if (w.size() > 2 && w[1] == 'l') { library(w.substr(2)); continue; }
            if (w.size() > 2 && w[1] == 'i' && w != "-i") { libdirs.push_back(located(w.substr(2))); continue; }
            /*  1.16: the options that change the link are applied as the command line's are (main.cpp) - they
             *  were read and left alone. The ones this file has always read keep their own reading below. */
            if (w == "-x" || w == "-w" || (w.compare(0, 2, "--") == 0 && w.compare(0, 12, "--stack_size") != 0 &&
                w.compare(0, 11, "--heap_size") != 0 && w.compare(0, 6, "--args") != 0 && w != "--ram_model" &&
                w != "--rom_model" && w.compare(0, 13, "--entry_point") != 0)) {
                options.push_back(w);
                continue;
            }
            /* the other options as before, from their first token */
            lx.i -= w.size();
            t = lx.next();
        }

        /*  2026-12-18: `sym = expr;`, a symbol the file defines (`sym = 0x34A34F12;//Hello`). It was a line
         *  "not read", and the symbol was never defined. TI's linker refuses `sym += n` here. */
        if (t != "MEMORY" && t != "SECTIONS") {
            const size_t start = lx.i - t.size();
            std::string an, aop;
            const int asg = assignment_at(lx.s, start, an, aop);
            if (asg == 2) {
                err = path + "(" + std::to_string(line_at(lx.s, start)) + "): expecting filename, option, MEMORY, or SECTIONS instead of \"" + aop + "\"";
                return false;
            }
            if (asg == 1) {
                std::map<std::string, u32> known;
                for (size_t k = 0; k < assigns.size(); k++)
                    if (assigns[k].where < 0) known[assigns[k].name] = assigns[k].value;
                AsgExpr x(lx.s, lx.s.find('=', start) + 1, known);
                Assign a;
                a.name = an; a.value = x.statement(); a.where = -1; a.line = line_at(lx.s, start);
                if (!x.bad.empty()) { err = path + "(" + std::to_string(line_at(lx.s, x.at)) + "): " + x.bad; return false; }
                lx.i = x.i;
                bool again = false;
                for (size_t k = 0; k < assigns.size(); k++)
                    if (assigns[k].name == an) {
                        if (assigns[k].where < 0)
                            fprintf(stderr, "lnk6x: warning: %s(%u): absolute symbol \"%s\" being redefined\n", path.c_str(), a.line, an.c_str());
                        assigns[k] = a; again = true;
                    }
                if (!again) assigns.push_back(a);
                continue;
            }
        }

        /*  The single-dash spellings, which TI's own command files use: `-heap 0x1000`,
         *  `-stack 0x800`, `-e sym`, and `-c`/`-cr` for the model. */
        if (t == "-heap" || t == "-stack") {
            u32 v = number(lx.next());
            if (t == "-heap") heap_size = v; else stack_size = v;
            continue;
        }
        if (t == "-e") { entry = lx.next(); continue; }
        if (t == "-c") { model = 2; continue; }
        if (t == "-cr") { model = 1; continue; }
        if (t.size() > 2 && t[0] == '-' && t[1] == '-') {
            size_t eq = t.find('=');
            std::string k = (eq == std::string::npos) ? t : t.substr(0, eq);
            std::string v = (eq == std::string::npos) ? std::string() : t.substr(eq + 1);
            if (v.empty() && lx.peek() == "=") { lx.next(); v = lx.next(); }
            if (k == "--stack_size") stack_size = number(v);
            else if (k == "--heap_size") heap_size = number(v);
            else if (k == "--args") args_size = number(v);
            else if (k == "--ram_model") model = 1;
            else if (k == "--rom_model") model = 2;
            else if (k == "--entry_point") entry = v.empty() ? lx.next() : v;
            /*  Everything else in the file is read and left alone: --trampolines,
             *  --diag_*, and the rest have no effect on an image this linker writes yet. */
            continue;
        }

        if (t == "MEMORY") {
            if (lx.next() != "{") { err = path + ": MEMORY without a brace"; return false; }
            bool closed = false;
            int page = 0;
            for (;;) {
                std::string name = lx.next();
                if (name == "}") { closed = true; break; }
                /*  The file ended inside the block. Before this the loop simply stopped and
                 *  the refusal arrived much later as `.text: no memory range for it`, which
                 *  names the wrong thing entirely (the review's N17). */
                if (name.empty()) break;
                /*  1.16: `PAGE n:` - the ranges after it are that page's. */
                if (name == "PAGE" && !lx.peek().empty() && isdigit((unsigned char)lx.peek()[0])) {
                    page = (int)number(lx.next());
                    if (lx.peek() == ":") lx.next();
                    /*  TI's linker takes a second page for a second address space, which the C6000 has not: its
                     *  ranges may lie over page 0's, and the image says so in a .TI.phattrs this linker does not write. */
                    if (page != 0) { err = path + ": MEMORY: PAGE " + std::to_string(page) + " - " + "lnk6x links the C6000's one address space, PAGE 0, and no other page"; return false; }
                    continue;
                }
                Range r; r.name = name; r.origin = r.length = r.used = 0;
                r.page = page;
                /*  `NAME (RWX) : origin = ...`. The attributes and the colon are both optional
                 *  to lnk6x: TI's own C6747.cmd writes `DSPL2ROM o = 0x00700000 l = ...`. */
                if (lx.peek() == "(") {
                    std::string a;
                    lx.next();
                    while (!lx.peek().empty() && lx.peek() != ")") a += lx.next();
                    if (lx.peek() == ")") lx.next();
                    r.attr = "    ";
                    for (size_t k = 0; k < a.size(); k++) {
                        const char ch = (char)toupper((unsigned char)a[k]);
                        const char *at = strchr("RWIX", ch);
                        if (at && ch) r.attr[(size_t)(at - "RWIX")] = ch;
                    }
                }
                if (lx.peek() == ":") lx.next();
                /*  1.6: a value is a constant expression, as TI's linker reads it - `(BASE +
                 *  0x100000)` once the preprocessor has put BASE's value in. Before, the first
                 *  token was taken for the number and the rest for the names of more ranges. */
                auto value = [&](u32 &to) -> bool {
                    lx.skip();
                    static const Defines none;
                    Expr x(lx.s, none, 0);
                    x.i = lx.i;
                    long long v = x.cond();
                    if (!x.bad.empty() || x.i == lx.i) {
                        err = path + ": MEMORY " + name + ": the value is not a number or a constant expression" +
                              (x.bad.empty() ? std::string() : " (" + x.bad + ")");
                        return false;
                    }
                    lx.i = x.i;
                    to = (u32)v;
                    return true;
                };
                bool o_seen = false, l_seen = false;
                for (;;) {
                    std::string k = lx.peek();
                    if (k == "origin" || k == "o" || k == "ORIGIN" || k == "O" || k == "org") {
                        lx.next(); if (lx.peek() == "=") lx.next();
                        if (!value(r.origin)) return false;
                        o_seen = true;
                    } else if (k == "length" || k == "l" || k == "LENGTH" || k == "L" || k == "len") {
                        lx.next(); if (lx.peek() == "=") lx.next();
                        if (!value(r.length)) return false;
                        l_seen = true;
                    } else if (k == "fill" || k == "f" || k == "FILL" || k == "F") {
                        /*  1.16: what the range holds where no section is. It was refused as no range. */
                        lx.next(); if (lx.peek() == "=") lx.next();
                        if (!value(r.fill)) return false;
                        r.has_fill = true;
                    } else if (k == ",") {
                        lx.next();
                    } else break;
                }
                /*  A range with no origin or no length is something this did not read - it
                 *  was added as an empty range and the link went on (1.6). */
                if (!o_seen || !l_seen) {
                    err = path + ": MEMORY: \"" + name + "\" is not read as a range - each is NAME : origin = n, length = n";
                    return false;
                }
                mem.push_back(r);
            }
            if (!closed) { err = path + ": MEMORY block is not closed"; return false; }
            continue;
        }

        if (t == "SECTIONS") {
            if (lx.next() != "{") { err = path + ": SECTIONS without a brace"; return false; }
            bool closed = false;
            for (;;) {
                std::string name = lx.next();
                if (name == "}") { closed = true; break; }
                if (name.empty()) break;
                /*  2026-12-18: `sym = expr;` between output sections. TI's linker (8.2.2 and 7.4.4) refuses it
                 *  there, and so does this - it was read as an output section named sym. */
                {
                    std::string an, aop;
                    if (assignment_at(lx.s, lx.i - name.size(), an, aop)) {
                        lx.skip();
                        err = path + "(" + std::to_string(line_at(lx.s, lx.i)) +
                              "): expecting output section, GROUP, or UNION instead of \"" + (aop.empty() ? std::string("=") : aop) + "\"";
                        return false;
                    }
                }
                /*  1.16: what is no name. `.mydata : { } > SHRAM = 0x55aa` - a fill after the range - is refused by
                 *  TI's linker in these words (t9), and was read here as two sections named = and 0x55aa. */
                if ((name.size() == 1 && strchr("=,:(){}><|;", name[0])) || isdigit((unsigned char)name[0])) {
                    err = path + "(" + std::to_string(line_at(lx.s, lx.i)) +
                          "): expecting output section, GROUP, or UNION instead of \"" + name + "\"";
                    return false;
                }
                /*  1.16: GROUP { members } > R and UNION { members } > R, with a name or without. The members
                 *  are entries like any other, without a place of their own (a UNION's may have a load place). */
                if (name == "GROUP" || name == "UNION") {
                    SecSpec g;
                    g.is_union = name == "UNION";
                    g.name = name;
                    g.align = 0; g.has_align = false; g.fill = 0; g.has_fill = false;
                    g.line = line_at(lx.s, lx.i);
                    const std::string gat = path + "(" + std::to_string(g.line) + "): " + name;
                    const int gi = (int)groups.size();
                    if (lx.peek() == "(") {
                        lx.next();
                        g.name = lx.next();
                        if (g.name == ")" || lx.next() != ")") { err = gat + ": its name is written (NAME)"; return false; }
                    }
                    bool brace = false;
                    if (!props(lx, g, *this, gi, path, err, brace)) return false;
                    if (!brace) { err = gat + " has no { }"; return false; }
                    lx.next();
                    bool gclosed = false;
                    for (;;) {
                        std::string m = lx.next();
                        if (m == "}") { gclosed = true; break; }
                        if (m.empty()) break;
                        if (m == "GROUP" || m == "UNION") {
                            err = gat + ": a " + m + " inside a " + name + " is not read by lnk6x - write its sections as members";
                            return false;
                        }
                        whole_name(lx, m);
                        SecSpec sp;
                        sp.name = m;
                        sp.group = gi;
                        if (!section_entry(lx, sp, *this, path, err)) return false;
                        if (sp.rp.given() || (sp.lp.given() && !g.is_union)) {
                            err = path + "(" + std::to_string(sp.line) + "): " + m + " is a member of a " + name +
                                  " and is placed with it - it cannot have a place of its own" +
                                  (g.is_union ? " to run in" : "");
                            return false;
                        }
                        g.members.push_back((int)secs.size());
                        secs.push_back(sp);
                    }
                    if (!gclosed) { err = gat + ": its { is not closed"; return false; }
                    if (!props(lx, g, *this, gi, path, err, brace)) return false;
                    if (brace) { err = gat + " has two { }"; return false; }
                    if (g.lp.given() && g.rp.given() && !g.is_union) {
                        err = gat + ": a GROUP loaded in one place and run in another is not read by lnk6x - give load = and run = "
                              "to each of its sections, outside a GROUP";
                        return false;
                    }
                    if (g.rp.given() && !g.lp.given()) { g.lp = g.rp; g.rp = Place(); }
                    if (g.lp.split) { err = gat + ": a " + name + " cannot be split (>>)"; return false; }
                    g.load = g.lp.names.empty() ? std::string() : g.lp.names[0];
                    groups.push_back(g);
                    continue;
                }
                whole_name(lx, name);
                SecSpec sp;
                sp.name = name;
                if (!section_entry(lx, sp, *this, path, err)) return false;
                secs.push_back(sp);
            }
            if (!closed) { err = path + ": SECTIONS block is not closed"; return false; }
            continue;
        }
        /*  1.6: an object or a library named on a line of its own is linked, as TI's linker links
         *  it; anything else is said, where it used to be stepped over without a word. A `--`
         *  option above still is: --trampolines, --diag_* and the rest change nothing here. */
        {
            lx.i -= t.size();
            const std::string w = lx.word();
            if (ends_with_ci(w, ".obj") || ends_with_ci(w, ".o") || ends_with_ci(w, ".o64p") || ends_with_ci(w, ".oe674")) {
                inputs.push_back(located(w));
                continue;
            }
            if (ends_with_ci(w, ".lib") || ends_with_ci(w, ".a") || ends_with_ci(w, ".a64p") || ends_with_ci(w, ".ae674")) {
                library(w);
                continue;
            }
            if (w.empty()) { lx.next(); continue; }
            /*  Said once for its line, whose rest is stepped over with it; past ten lines, counted. */
            size_t ln = 1;
            for (size_t k = 0; k < lx.i && k < lx.s.size(); k++) if (lx.s[k] == '\n') ln++;
            while (lx.i < lx.s.size() && lx.s[lx.i] != '\n') lx.i++;
            if (++unread <= 10)
                fprintf(stderr, "lnk6x: warning: %s(%u): \"%s\" is not read - lnk6x does not know it in a command file\n",
                        path.c_str(), (unsigned)ln, w.c_str());
        }
    }
    if (unread > 10)
        fprintf(stderr, "lnk6x: warning: %s: %u more lines are not read\n", path.c_str(), (unsigned)(unread - 10));
    if (mem.empty()) { err = path + ": no MEMORY block"; return false; }
    /*  1.6: a section sent to a range MEMORY does not have - `.text > RAMX` where an #ifdef left
     *  RAMX out - went to the first range with room, without a word. */
    for (size_t i = 0; i < secs.size() + groups.size(); i++) {
        const SecSpec &sp = i < secs.size() ? secs[i] : groups[i - secs.size()];
        const Place *places[2] = { &sp.lp, &sp.rp };
        for (int k = 0; k < 2; k++)
            for (size_t q = 0; q < places[k]->names.size(); q++) {
                const std::string &n = places[k]->names[q];
                if (n.empty() || range(n, places[k]->page) || !id_start(n[0])) continue;
                std::string have;
                for (size_t m = 0; m < mem.size(); m++) have += (m ? ", " : "") + mem[m].name;
                err = path + ": SECTIONS: " + sp.name + " goes to " + n + (places[k]->page >= 0 ? " PAGE " + std::to_string(places[k]->page) : std::string()) +
                      ", and MEMORY has no " + n + (places[k]->page >= 0 ? " there" : "") + " (it has " + have + ")";
                return false;
            }
        /*  an address bound to must be in a range: the map and the image say where each section is */
        for (int k = 0; k < 2; k++) {
            if (!places[k]->fixed) continue;
            bool in = false;
            for (size_t m = 0; m < mem.size() && !in; m++) in = places[k]->addr >= mem[m].origin && places[k]->addr - mem[m].origin < mem[m].length;
            if (in) continue;
            char b[16]; snprintf(b, sizeof b, "0x%08x", places[k]->addr);
            err = path + ": SECTIONS: " + sp.name + " is bound to " + b + ", and no range of MEMORY holds that address";
            return false;
        }
    }
    return true;
}
