/*  demangle.cpp - a C++ name as its source spells it, for lnk6x's diagnostics (1.9).
 *
 *  The Itanium C++ ABI's mangling (which the C6000 EABI takes, SPRAB89A 9) in the part an
 *  unresolved function or variable needs: a plain or nested name (N ... E), the operators new
 *  and delete, constructors and destructors, the built-in types, pointers, references, const,
 *  class types by name and the S_ substitutions. Anything further - templates, function types,
 *  arrays - and the name is given back as it came: a diagnostic says what it can, and never
 *  a wrong name. base_name() is the last plain identifier, which the hints compare with C's.
 */
#include "lnk.h"
#include <cctype>
#include <cstdlib>

namespace {

struct Demangler {
    const std::string &s;
    size_t i = 0;
    bool bad = false;
    std::vector<std::string> subs;     /* S_, S0_, ... : the prefixes and types already met */
    std::string last;                  /* the last source name: what a constructor is called */
    explicit Demangler(const std::string &n) : s(n) {}

    bool at(char c) const { return i < s.size() && s[i] == c; }
    bool eat(const char *p) {
        size_t n = 0; while (p[n]) n++;
        if (s.compare(i, n, p) != 0) return false;
        i += n; return true;
    }
    std::string source_name() {
        if (i >= s.size() || !isdigit((unsigned char)s[i])) { bad = true; return ""; }
        size_t n = 0;
        while (i < s.size() && isdigit((unsigned char)s[i])) n = n * 10 + (size_t)(s[i++] - '0');
        if (i + n > s.size()) { bad = true; return ""; }
        std::string r = s.substr(i, n); i += n; last = r; return r;
    }
    std::string substitution() {       /* after the S */
        if (eat("t")) return "std::" + unqualified();
        if (eat("a")) return "std::allocator";
        if (eat("b")) return "std::basic_string";
        if (eat("s")) return "std::string";
        size_t k = 0;
        if (!at('_')) {
            if (i >= s.size()) { bad = true; return ""; }
            size_t v = 0;
            while (i < s.size() && s[i] != '_') {
                char c = s[i++];
                if (isdigit((unsigned char)c)) v = v * 36 + (size_t)(c - '0');
                else if (c >= 'A' && c <= 'Z') v = v * 36 + (size_t)(c - 'A' + 10);
                else { bad = true; return ""; }
            }
            k = v + 1;
        }
        if (!eat("_") || k >= subs.size()) { bad = true; return ""; }
        return subs[k];
    }
    std::string unqualified() {
        if (eat("nw")) return "operator new";
        if (eat("na")) return "operator new[]";
        if (eat("dl")) return "operator delete";
        if (eat("da")) return "operator delete[]";
        if (eat("C1") || eat("C2") || eat("C3")) return last;
        if (eat("D0") || eat("D1") || eat("D2")) return "~" + last;
        return source_name();
    }
    std::string name() {
        if (eat("N")) {
            std::string q, cv;
            if (eat("K")) cv = " const";
            while (!bad && !eat("E")) {
                if (i >= s.size()) { bad = true; break; }
                std::string part = eat("S") ? substitution() : unqualified();
                q = q.empty() ? part : q + "::" + part;
                if (!at('E')) subs.push_back(q);
            }
            return q + cv;
        }
        if (eat("St")) return "std::" + unqualified();
        if (at('S')) { i++; return substitution(); }
        return unqualified();
    }
    std::string type() {
        if (i >= s.size()) { bad = true; return ""; }
        static const char *const builtin[][2] = {
            { "v", "void" }, { "b", "bool" }, { "c", "char" }, { "a", "signed char" }, { "h", "unsigned char" },
            { "s", "short" }, { "t", "unsigned short" }, { "i", "int" }, { "j", "unsigned int" },
            { "l", "long" }, { "m", "unsigned long" }, { "x", "long long" }, { "y", "unsigned long long" },
            { "f", "float" }, { "d", "double" }, { "e", "long double" }, { "w", "wchar_t" },
            { "Ds", "char16_t" }, { "Di", "char32_t" }, { "Dn", "std::nullptr_t" }, { "z", "..." }, { 0, 0 } };
        for (int k = 0; builtin[k][0]; k++) if (eat(builtin[k][0])) return builtin[k][1];
        std::string r;
        if (eat("P")) r = type() + "*";
        else if (eat("R")) r = type() + "&";
        else if (eat("O")) r = type() + "&&";
        else if (eat("K")) r = type() + " const";
        else if (eat("V")) r = type() + " volatile";
        else if (at('S') && i + 1 < s.size() && (s[i + 1] == '_' || isdigit((unsigned char)s[i + 1]) || isupper((unsigned char)s[i + 1]))) {
            i++; return substitution();           /* a substitution is not itself a candidate */
        } else if (at('N') || isdigit((unsigned char)s[i]) || at('S')) r = name();
        else { bad = true; return ""; }
        subs.push_back(r);
        return r;
    }
};

}

std::string demangle(const std::string &n)
{
    if (n.compare(0, 2, "_Z") != 0) return n;
    Demangler d(n);
    d.i = 2;
    std::string f = d.name();
    if (d.bad) return n;
    if (d.i == n.size()) return f;                 /* a variable */
    std::string args;
    if (d.eat("v") && d.i == n.size()) return f + "()";
    while (!d.bad && d.i < n.size()) {
        std::string t = d.type();
        args = args.empty() ? t : args + ", " + t;
    }
    if (d.bad) return n;
    return f + "(" + args + ")";
}

std::string base_name(const std::string &n)
{
    std::string d = demangle(n);
    size_t p = d.find('(');
    if (p != std::string::npos) d = d.substr(0, p);
    size_t c = d.rfind("::");
    return c == std::string::npos ? d : d.substr(c + 2);
}
