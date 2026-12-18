/*  cmd.cpp - the linker command file.
 *
 *  TI's language, not cmd.exe's, and only the part the bed uses: option lines that begin with
 *  two dashes, a MEMORY block of named ranges, and a SECTIONS block in which each entry says
 *  where its section is loaded, where it is run if that is somewhere else, what it must be
 *  aligned to, and what to write into the gaps. The order of the SECTIONS block is not
 *  decoration: it is the order the output sections appear in the image.
 */
#include "lnk.h"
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
        if (strchr("{}:,=><()", c)) { i++; return std::string(1, c); }
        size_t b = i;
        while (i < s.size() && !strchr(" \t\r\n{}:,=><()", s[i])) {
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

/*  The body of a `{ ... }` input-section list, the opening brace already taken. Every
 *  `*(name)` - and a bare `name` - is recorded in the order it appears, because that order
 *  is the order lnk6x lays the parts down in. Anything else inside is stepped over. */
void input_list(Lex &lx, SecSpec &sp)
{
    int depth = 1;
    std::string prev;
    while (depth) {
        std::string k = lx.next();
        if (k.empty()) break;
        if (k == "{") { depth++; prev.clear(); continue; }
        if (k == "}") { depth--; prev.clear(); continue; }
        if (k == "(") {
            /*  The lexer breaks on `:`, so `.text:early` arrives as three tokens; the name is
             *  whatever stands between the parentheses, put back together. */
            std::string inner;
            for (;;) {
                std::string t = lx.next();
                if (t.empty() || t == ")") break;
                inner += t;
            }
            if (!inner.empty()) sp.inputs.push_back(inner);
            prev.clear();
            continue;
        }
        prev = k;
    }
}

} /* namespace */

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

Range *Cmd::range(const std::string &name)
{
    for (size_t i = 0; i < mem.size(); i++) if (mem[i].name == name) return &mem[i];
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
            /* the other options as before, from their first token */
            lx.i -= w.size();
            t = lx.next();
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
            for (;;) {
                std::string name = lx.next();
                if (name == "}") { closed = true; break; }
                /*  The file ended inside the block. Before this the loop simply stopped and
                 *  the refusal arrived much later as `.text: no memory range for it`, which
                 *  names the wrong thing entirely (the review's N17). */
                if (name.empty()) break;
                Range r; r.name = name; r.origin = r.length = r.used = 0;
                /*  `NAME (RWX) : origin = ...`. The attributes and the colon are both optional
                 *  to lnk6x: TI's own C6747.cmd writes `DSPL2ROM o = 0x00700000 l = ...`. */
                if (lx.peek() == "(") { while (!lx.peek().empty() && lx.next() != ")") {} }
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
                SecSpec sp;
                sp.name = name;
                sp.align = 0; sp.has_align = false;
                sp.fill = 0;  sp.has_fill = false;
                std::string t2 = lx.next();
                if (t2 == ">") {                       /* .name > RANGE */
                    sp.load = lx.next();
                } else if (t2 == ":") {                /* .name : load = R, run = R, align = n */
                    for (;;) {
                        std::string k = lx.peek();
                        if (k == "," ) { lx.next(); continue; }
                        if (k == ">") { lx.next(); sp.load = lx.next(); continue; }
                        /*  `.text : { *(.text:early) *(.text) } > RAM`. The list used to fall
                         *  through to the break below, leaving the braces for the outer loop
                         *  to read as section names and this entry with no range at all - the
                         *  review's N6, which stopped q09-subsect-named. */
                        if (k == "{") { lx.next(); input_list(lx, sp); continue; }
                        if (k == "load" || k == "LOAD") {
                            lx.next(); if (lx.peek() == "=" || lx.peek() == ">") lx.next();
                            sp.load = lx.next(); continue;
                        }
                        if (k == "run" || k == "RUN") {
                            lx.next(); if (lx.peek() == "=" || lx.peek() == ">") lx.next();
                            sp.run = lx.next(); continue;
                        }
                        if (k == "align" || k == "ALIGN") {
                            lx.next(); if (lx.peek() == "=") lx.next();
                            if (lx.peek() == "(") lx.next();
                            sp.align = number(lx.next()); sp.has_align = true;
                            if (lx.peek() == ")") lx.next();
                            continue;
                        }
                        if (k == "fill" || k == "FILL") {
                            lx.next(); if (lx.peek() == "=") lx.next();
                            if (lx.peek() == "(") lx.next();
                            sp.fill = number(lx.next()); sp.has_fill = true;
                            if (lx.peek() == ")") lx.next();
                            continue;
                        }
                        break;
                    }
                } else if (t2 == "{") {
                    input_list(lx, sp);
                    if (lx.peek() == ">") { lx.next(); sp.load = lx.next(); }
                }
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
    for (size_t i = 0; i < secs.size(); i++) {
        const std::string *names[2] = { &secs[i].load, &secs[i].run };
        for (int k = 0; k < 2; k++) {
            const std::string &n = *names[k];
            if (n.empty() || range(n) || !id_start(n[0])) continue;
            std::string have;
            for (size_t m = 0; m < mem.size(); m++) have += (m ? ", " : "") + mem[m].name;
            err = path + ": SECTIONS: " + secs[i].name + " goes to " + n + ", and MEMORY has no " + n + " (it has " + have + ")";
            return false;
        }
    }
    return true;
}
