// MIT License, see LICENSE
// AI-assisted (Claude), human review required.

// santa safe for assembly as text: AArch64 and x86-64 (AT&T), GNU and Apple syntax. The rules are those of santa/safe.py, which reads machine code; the two are held against each other in test_asm.py.
// Plain C++20, no part of ftlc: asm.cpp makes a plugin of it, asm_main.cpp a command.
//
//   wrong    balance  the stack pointer is not back when the function returns or leaves for another
//            grows    a loop takes stack in each round
//            below    a load or a store below the stack pointer (more than 128 bytes on x86-64 and macOS)
//            gets     has no limit
//   look     dynamic  stack of a computed size        frame  more than 64 KB of it        copy  strcpy, strcat, sprintf ..
//            ignored  the result of a call that can fail is thrown away        unseen  malloc's result is used before a look
//            passed   the same, unless the caller gets it: from the code alone one cannot tell
//            kernel   a system call, syscall(), a file mapped by mmap: I/O that is no call into the C library
//   usual    data     a loop that ends only by the data        alloc  a loop that allocates and frees nothing        self  recursion
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace santa {
using std::string;
using std::string_view;
using i64 = long long;
using u32 = unsigned;
using u64 = unsigned long long;

struct Call { int number; const char* name; const char* kind; };
#include "syscalls.inc"
#include "rules.inc"
inline const Rule& rule_of(const std::string& id) {
    const std::string n = id == "data-reads" ? "data" : id == "self" ? "recursion" : id;
    const Rule* r = rule_table;
    while (r[1].id && n != r->id) ++r;
    return *r;
}

enum class Level { Wrong, Look, Usual };
struct Finding {
    string rule;
    Level level;
    string call;       // what it calls, if that is what it is about
    string function;
    u32 at;            // byte in the text
    string text;
    string file;       // by .loc, if there is one
    u32 line = 0;
};
struct Ins {
    string mn;
    std::vector<string> ops;
    u32 at;
    u32 file = 0, line = 0;
    int target = -1;           // of a jump: the instruction, or -1 if it leaves the function
    string symbol;             // what a call or a jump out goes to
    bool piece = false;        // a jump to a part of this function that stands elsewhere (gcc: .text.unlikely)
};
struct Func {
    string name;
    std::vector<Ins> ins;
    std::vector<std::vector<int>> next, before;
    std::map<string, int> labels;
    bool piece = false;        // .cold, OUTLINED_FUNCTION_: code of another function
};

inline bool starts(string_view s, string_view p) { return s.substr(0, p.size()) == p; }
inline bool ends(string_view s, string_view p) { return s.size() >= p.size() && s.substr(s.size() - p.size()) == p; }
inline bool has(string_view s, string_view p) { return s.find(p) != string_view::npos; }
inline bool one_of(string_view s, std::initializer_list<string_view> v) { return std::find(v.begin(), v.end(), s) != v.end(); }
inline string_view trim(string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}
inline bool word(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '$' || c == '@'; }
inline bool digits(string_view s) { return !s.empty() && s.find_first_not_of("0123456789") == string_view::npos; }

// ---------------------------------------------------------------- the text
struct Line { string text; u32 at; };

struct Reader {
    bool arm = false, apple = false, win = false;        // win: the calling convention of Windows on x86-64
    std::vector<Func> funcs;
    std::vector<string> problems;              // what is not followed
    std::map<u32, string> files;
    std::map<string, string> folder;           // of those files, if it was said
    std::map<string, i64> sets;
    std::map<string, string> aka;              // .set f, g: another name for the same code

    struct Macro { std::vector<std::pair<string, string>> params; bool rest = false; std::vector<Line> body; };
    std::map<string, Macro> macros;
    u32 calls = 0;
    std::vector<Line> out;

    // numbers of .if, .rept and .set
    bool number(string_view s, i64& v) {
        struct P {
            string_view s;
            std::map<string, i64>& sets;
            bool ok = true;
            void sp() { while (!s.empty() && (s[0] == ' ' || s[0] == '\t')) s.remove_prefix(1); }
            bool eat(string_view t) { sp(); if (!starts(s, t)) return false; s.remove_prefix(t.size()); return true; }
            i64 atom() {
                sp();
                if (eat("(")) { i64 v = level(0); if (!eat(")")) ok = false; return v; }
                if (eat("-")) return -atom();
                if (eat("~")) return ~atom();
                if (eat("!")) return !atom();
                if (eat("+")) return atom();
                if (s.empty()) return ok = false, 0;
                if (s[0] >= '0' && s[0] <= '9') {
                    string t(s.substr(0, 40));
                    char* e;
                    i64 v = i64(std::strtoull(t.c_str(), &e, 0));
                    s.remove_prefix(size_t(e - t.c_str()));
                    if (!s.empty() && word(s[0])) ok = false;
                    return v;
                }
                size_t n = 0;
                while (n < s.size() && word(s[n])) ++n;
                auto it = sets.find(string(s.substr(0, n)));
                if (!n || it == sets.end()) return ok = false, 0;
                s.remove_prefix(n);
                return it->second;
            }
            i64 level(int l) {
                if (l == 6) return atom();
                static const std::vector<std::vector<string_view>> ops = {{"||"}, {"&&"}, {"==", "!=", "<>", "<=", ">=", "<", ">"}, {"|", "&", "^"}, {"+", "-"}, {"<<", ">>", "*", "/", "%"}};
                i64 a = level(l + 1);
                for (;;) {
                    sp();
                    string_view o;
                    for (string_view t : ops[size_t(l)])
                        if (starts(s, t) && !(l == 2 && (starts(s, "<<") || starts(s, ">>"))) && !(l == 3 && (starts(s, "||") || starts(s, "&&")))) { o = t; break; }
                    if (o.empty()) return a;
                    s.remove_prefix(o.size());
                    i64 b = level(l + 1);
                    if (o == "||") a = a || b; else if (o == "&&") a = a && b; else if (o == "==") a = -(a == b); else if (o == "!=" || o == "<>") a = -(a != b);
                    else if (o == "<=") a = -(a <= b); else if (o == ">=") a = -(a >= b); else if (o == "<") a = -(a < b); else if (o == ">") a = -(a > b);
                    else if (o == "|") a |= b; else if (o == "&") a &= b; else if (o == "^") a ^= b; else if (o == "+") a += b; else if (o == "-") a -= b;
                    else if (o == "*") a *= b; else if (o == "<<") a = i64(u64(a) << (b & 63)); else if (o == ">>") a = i64(u64(a) >> (b & 63));
                    else if (!b) ok = false; else a = o == "/" ? a / b : a % b;
                }
            }
        } p{s, sets};
        v = p.level(0);
        p.sp();
        return p.ok && p.s.empty();
    }
    static std::vector<string> split(string_view s, bool blanks = false) {       // operands, or the arguments of a macro
        std::vector<string> v;
        string cur;
        int depth = 0;
        bool str = false;
        for (size_t i = 0; i < s.size(); ++i) {
            char c = s[i];
            if (c == '"' && (!i || s[i - 1] != '\\')) str = !str;
            if (!str) {
                depth += c == '(' || c == '[' || c == '{';
                depth -= c == ')' || c == ']' || c == '}';
                if (depth <= 0 && (c == ',' || (blanks && (c == ' ' || c == '\t') && !cur.empty() && i + 1 < s.size() && s[i + 1] != ',' && s[i + 1] != ' ' && !std::strchr("+-*/=<>&|", s[i + 1]) && !std::strchr("+-*/=<>&|,", cur.back())))) {
                    v.push_back(string(trim(cur)));
                    cur.clear();
                    continue;
                }
            }
            cur += c;
        }
        if (!trim(cur).empty() || !v.empty()) v.push_back(string(trim(cur)));
        return v;
    }
    static string unquoted(string s) { return s.size() > 1 && s[0] == '"' && s.back() == '"' ? s.substr(1, s.size() - 2) : s; }
    void problem(string s) { if (problems.size() < 20 && std::find(problems.begin(), problems.end(), s) == problems.end()) problems.push_back(std::move(s)); }

    string filled(const string& s, const std::vector<std::pair<string, string>>& a, u32 n) {
        string r;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] != '\\' || i + 1 == s.size()) { r += s[i]; continue; }
            if (s[i + 1] == '@') { r += std::to_string(n), ++i; continue; }
            if (s[i + 1] == '(' && i + 2 < s.size() && s[i + 2] == ')') { i += 2; continue; }
            const std::pair<string, string>* best = nullptr;
            size_t e = i + 1;
            while (e < s.size() && word(s[e]) && s[e] != '.' && s[e] != '@') ++e;
            string_view w = string_view(s).substr(i + 1, e - i - 1);
            for (auto& p : a)
                if (p.first == w) best = &p;
            if (!best) { r += s[i]; continue; }
            r += best->second;
            i += best->first.size();
        }
        return r;
    }
    // macros, repetitions and conditions
    void expand(const std::vector<Line>& in, int depth) {
        if (depth > 40 || out.size() > 4000000) return problem("macros nested too deeply: the rest is not read");
        std::vector<std::pair<bool, bool>> on;   // now, was one side taken
        auto live = [&] { return std::all_of(on.begin(), on.end(), [](auto& x) { return x.first; }); };
        for (size_t i = 0; i < in.size(); ++i) {
            string_view l = trim(in[i].text);
            size_t e = l.find_first_of(" \t");
            string_view w = l.substr(0, e), rest = e == string_view::npos ? string_view() : trim(l.substr(e));
            if (starts(w, ".if")) {
                bool up = live(), v = false;
                if (up) {
                    i64 n = 0;
                    auto a = split(rest);
                    a.resize(std::max<size_t>(a.size(), 2));
                    if (w == ".ifc" || w == ".ifeqs") v = unquoted(a[0]) == unquoted(a[1]);
                    else if (w == ".ifnc" || w == ".ifnes") v = unquoted(a[0]) != unquoted(a[1]);
                    else if (w == ".ifb") v = rest.empty();
                    else if (w == ".ifnb") v = !rest.empty();
                    else if (w == ".ifdef") v = sets.count(string(rest));
                    else if (w == ".ifndef" || w == ".ifnotdef") v = !sets.count(string(rest));
                    else if (!number(rest, n)) problem("`" + string(l) + "`: the condition is not known, its code is left out");
                    else v = w == ".if" || w == ".ifne" ? n != 0 : w == ".ifeq" ? n == 0 : w == ".ifgt" ? n > 0 : w == ".ifge" ? n >= 0 : w == ".iflt" ? n < 0 : w == ".ifle" ? n <= 0 : false;
                }
                on.push_back({up && v, v || !up});
                continue;
            }
            if (w == ".else" || w == ".elseif") {
                if (on.empty()) continue;
                i64 n = 1;
                bool v = !on.back().second && (w == ".else" || (number(rest, n) && n));
                on.back() = {v, on.back().second || v};
                continue;
            }
            if (w == ".endif") { if (!on.empty()) on.pop_back(); continue; }
            bool macro = w == ".macro", rept = w == ".rept" || w == ".rep" || w == ".irp" || w == ".irpc";
            if (macro || rept) {
                std::vector<Line> body;
                int d = 1;
                size_t k = i + 1;
                for (; k < in.size(); ++k) {
                    string_view m = trim(in[k].text);
                    string_view mw = m.substr(0, m.find_first_of(" \t"));
                    if (macro) d += mw == ".macro", d -= mw == ".endm" || mw == ".endmacro";
                    else d += mw == ".rept" || mw == ".rep" || mw == ".irp" || mw == ".irpc", d -= mw == ".endr";
                    if (!d) break;
                    body.push_back(in[k]);
                }
                i = k;
                if (!live()) continue;
                if (macro) {
                    size_t n = 0;
                    while (n < rest.size() && word(rest[n])) ++n;
                    Macro m;
                    string_view ps = trim(rest.substr(n));
                    if (starts(ps, ",")) ps.remove_prefix(1);
                    for (string p : split(ps, true)) {
                        if (p.empty()) continue;
                        size_t q = p.find('=');
                        string name(trim(string_view(p).substr(0, q)));
                        if (size_t c = name.find(':'); c != string::npos) m.rest |= has(name, "vararg"), name.resize(c);
                        m.params.push_back({name, q == string::npos ? "" : string(trim(string_view(p).substr(q + 1)))});
                    }
                    m.body = std::move(body);
                    macros[string(rest.substr(0, n))] = std::move(m);
                } else if (w == ".rept" || w == ".rep") {
                    i64 n;
                    if (!number(rest, n) || n > 100000) { problem("`" + string(l) + "`: the number is not known"); continue; }
                    for (i64 r = 0; r < n; ++r) expand(body, depth + 1);
                } else {
                    auto a = split(rest, w == ".irp");
                    std::vector<string> vs(a.begin() + (a.empty() ? 0 : 1), a.end());
                    if (w == ".irpc" && !vs.empty()) { string s = vs[0]; vs.clear(); for (char c : s) vs.push_back(string(1, c)); }
                    for (auto& v : vs) {
                        std::vector<Line> b = body;
                        for (auto& x : b) x.text = filled(x.text, {{a[0], v}}, calls);
                        expand(b, depth + 1);
                    }
                }
                continue;
            }
            if (!live()) continue;
            if (w == ".purgem") { macros.erase(string(rest)); continue; }
            if (w == ".set" || w == ".equ" || w == ".equiv") {
                auto a = split(rest);
                if (i64 v; a.size() == 2 && number(a[1], v)) sets[a[0]] = v;
                else if (a.size() == 2 && a[0] != a[1]) aka[plain(a[0])] = plain(a[1]);
                continue;
            }
            // label: macro args
            size_t c = 0;
            while (c < l.size() && word(l[c])) ++c;
            if (c && c < l.size() && l[c] == ':' && macros.size()) {
                out.push_back({string(l.substr(0, c + 1)), in[i].at});
                l = trim(l.substr(c + 1));
                e = l.find_first_of(" \t");
                w = l.substr(0, e), rest = e == string_view::npos ? string_view() : trim(l.substr(e));
                if (l.empty()) continue;
            }
            if (size_t q = l.find('='); q != string_view::npos && q && !starts(l, ".") && !has(l.substr(0, q), "[") && !has(l.substr(0, q), "(") && !macros.count(string(w)) && !has(trim(l.substr(0, q)), " ") && !has(l.substr(0, q), ",")) {
                if (i64 v; number(l.substr(q + 1), v)) sets[string(trim(l.substr(0, q)))] = v;
                continue;
            }
            auto it = macros.find(string(w));
            if (it == macros.end()) { out.push_back({string(l), in[i].at}); continue; }
            const Macro m = it->second;
            auto given = split(rest, true);
            std::vector<std::pair<string, string>> a = m.params;
            size_t pos = 0;
            for (size_t g = 0; g < given.size(); ++g) {
                size_t q = given[g].find('=');
                auto named = q == string::npos ? a.end() : std::find_if(a.begin(), a.end(), [&](auto& x) { return x.first == trim(string_view(given[g]).substr(0, q)); });
                if (named != a.end()) { named->second = unquoted(string(trim(string_view(given[g]).substr(q + 1)))); continue; }
                if (pos >= a.size()) continue;
                if (m.rest && pos + 1 == a.size()) {
                    string s;
                    for (; g < given.size(); ++g) s += (s.empty() ? "" : ", ") + given[g];
                    a[pos++].second = s;
                    break;
                }
                if (!given[g].empty()) a[pos].second = unquoted(given[g]);
                ++pos;
            }
            u32 n = calls++;
            std::vector<Line> b = m.body;
            for (auto& x : b) x.text = filled(x.text, a, n), x.at = in[i].at;
            size_t stop = b.size();
            for (size_t k = 0; k < b.size(); ++k)
                if (trim(b[k].text) == ".exitm") { stop = k; break; }
            b.resize(stop);
            expand(b, depth + 1);
        }
    }

    void read(string_view s) {
        arm = true;                                                           // x86-64 has registers like %rax and %eax. A message may have a %e too, and a comment of clang %exit
        for (size_t k = s.find('%'); k != string_view::npos && arm; k = s.find('%', k + 1)) {
            size_t e = k + 1;
            while (e < s.size() && ((s[e] >= 'a' && s[e] <= 'z') || (s[e] >= '0' && s[e] <= '9') || s[e] == '_')) ++e;
            const string_view r = s.substr(k + 1, e - k - 1);
            if (one_of(r, {"rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rsp", "rbp", "eax", "ebx", "ecx", "edx", "esi", "edi", "esp", "ebp", "rip", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15", "r8d", "r9d", "r10d", "r11d", "r12d", "r13d", "r14d", "r15d"})) arm = false;
        }
        if (arm && !has(s, "x") && !has(s, "w")) arm = false;
        apple = has(s, "__TEXT,") || has(s, ".subsections_via_symbols") || has(s, ".build_version");
        win = !arm && !apple && (has(s, ".seh_proc") || has(s, ".scl\t") || has(s, ".scl ") || has(s, "pe-x86-64") || has(s, "pei-x86-64"));
        // comments go, and each statement gets a line; a line of the preprocessor cannot be followed
        std::vector<Line> lines;
        string cur;
        u32 from = 0;
        bool str = false, fresh = true;
        auto flush = [&] { if (!trim(cur).empty()) lines.push_back({cur, from}); cur.clear(); fresh = true; };
        for (size_t i = 0; i < s.size(); ++i) {
            char c = s[i];
            if (fresh && c != ' ' && c != '\t') from = u32(i), fresh = false;
            if (c == '\n') { flush(), str = false; continue; }
            if (str) { cur += c; if (c == '\\' && i + 1 < s.size()) cur += s[++i]; else if (c == '"') str = false; continue; }
            if (c == '"') { str = true, cur += c; continue; }
            if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
                size_t e = s.find("*/", i + 2);
                i = e == string_view::npos ? s.size() : e + 1;
                cur += ' ';
                continue;
            }
            bool note = arm ? c == '/' && i + 1 < s.size() && s[i + 1] == '/' : c == '#' && (trim(cur).empty() || i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t' || s[i - 1] == '#');
            if (arm && apple && c == ';') note = true;
            if (arm && c == '#' && trim(cur).empty()) note = true;
            if (note) {
                size_t e = s.find('\n', i);
                string_view r = trim(s.substr(i + 1, (e == string_view::npos ? s.size() : e) - i - 1));
                if (c == '#' && trim(cur).empty())
                    for (string_view d : {"if", "define", "include", "else", "endif"})
                        if (starts(r, d) && (r.size() == d.size() || r[d.size()] == ' ' || starts(r, "ifdef") || starts(r, "ifndef"))) problem("it has lines for the C preprocessor: run it through `cc -E` first");
                i = (e == string_view::npos ? s.size() : e) - 1;
                continue;
            }
            if (c == ';') { flush(); continue; }
            cur += c;
        }
        flush();
        expand(lines, 0);
        functions();
        tables();
    }

    static bool jump(const Ins& i, bool arm) {
        const string& m = i.mn;
        if (!arm) return m == "jmp" || m == "jmpq" || starts(m, "ret") || starts(m, "hlt") || starts(m, "ud2");
        return m == "b" || m == "br" || starts(m, "ret") || m == "brk" || m == "udf" || m == "braa" || m == "brab" || m == "eret";
    }
    static bool cond(const Ins& i, bool arm) {
        const string& m = i.mn;
        if (!arm) return (m[0] == 'j' && !starts(m, "jmp")) || starts(m, "loop");
        return starts(m, "b.") || starts(m, "bc.") || starts(m, "cbz") || starts(m, "cbnz") || starts(m, "tbz") || starts(m, "tbnz") || (m.size() == 3 && m[0] == 'b' && one_of(m.substr(1), {"eq", "ne", "cs", "hs", "cc", "lo", "mi", "pl", "vs", "vc", "hi", "ls", "ge", "lt", "gt", "le"}));
    }
    static bool call(const Ins& i, bool arm) { return arm ? i.mn == "bl" || starts(i.mn, "blr") : i.mn == "call" || i.mn == "callq"; }

    string plain(string_view s) const {                                     // the name of a symbol
        s = trim(s);
        if (size_t k = s.find('@'); k != string_view::npos) s = s.substr(0, k);
        if (s.size() > 1 && s[0] == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
        if (apple && !s.empty() && s[0] == '_') s.remove_prefix(1);
        if (apple) for (string_view x : {"$INODE64", "$UNIX2003", "$DARWIN_EXTSN", "$NOCANCEL", "$1050"}) if (size_t k = s.find(x); k != string_view::npos && k) s = s.substr(0, k);
        return string(s);
    }

    void functions() {
        std::set<string> known;                                               // labels that begin a function
        std::set<string> all;
        for (auto& l : out) {
            string_view t = l.text;
            if (starts(t, ".globl") || starts(t, ".global")) known.insert(string(trim(t.substr(t.find_first_of(" \t") == string_view::npos ? t.size() : t.find_first_of(" \t")))));
            if (starts(t, ".type") && (has(t, "function") || has(t, "gnu_indirect"))) { auto a = split(trim(t.substr(5))); if (!a.empty()) known.insert(a[0]); }
            if (starts(t, "call") || starts(t, "bl ") || starts(t, "bl\t")) { size_t k = t.find_first_of(" \t"); if (k != string_view::npos) { string n(trim(t.substr(k))); known.insert(n.substr(0, n.find('@'))); } }
        }
        bool text = true;
        std::vector<string> stack;
        u32 file = 0, line = 0;
        Func* f = nullptr;
        std::map<string, int> labels;                                         // of this function
        std::vector<std::pair<int, int>> numbered;                            // 1: 2:, and where
        auto local = [&](string_view n) { return digits(n) || (apple ? n[0] == 'L' || n[0] == 'l' : starts(n, ".L") || n[0] == '$'); };
        auto finish = [&] {
            if (!f) return;
            int n = int(f->ins.size());
            f->next.assign(size_t(n), {}), f->before.assign(size_t(n), {});
            for (int k = 0; k < n; ++k) {
                Ins& i = f->ins[size_t(k)];
                bool j = jump(i, arm), c = cond(i, arm);
                if ((j || c) && !i.ops.empty() && i.ops.back()[0] != '*' && !starts(i.mn, "ret") && !one_of(i.mn, {"br", "braa", "brab", "brk", "udf"})) {
                    string t = i.ops.back();
                    if (t.size() > 1 && digits(string_view(t).substr(0, t.size() - 1)) && (t.back() == 'b' || t.back() == 'f')) {
                        int w = std::atoi(t.c_str()), best = -1;
                        for (auto& [x, at] : numbered)
                            if (x == w && (t.back() == 'b' ? at <= k : at > k && best < 0)) best = at;
                        i.target = best;
                    } else if (auto it = labels.find(t); it != labels.end()) i.target = it->second;
                    else i.symbol = plain(t), i.piece = local(t);
                    if (i.target >= n) i.target = -1;
                    if (i.target >= 0) f->next[size_t(k)].push_back(i.target);
                }
                if (call(i, arm) && !i.ops.empty() && i.ops.back()[0] != '*' && !starts(i.mn, "blr")) i.symbol = plain(i.ops.back());
                if (!j && k + 1 < n) f->next[size_t(k)].push_back(k + 1);
            }
            for (int k = 0; k < n; ++k)
                for (int t : f->next[size_t(k)]) f->before[size_t(t)].push_back(k);
            f->labels = std::move(labels);
            labels.clear(), numbered.clear(), f = nullptr;
        };
        for (auto& l : out) {
            string_view t = trim(l.text);
            for (;;) {                                                        // labels
                size_t c = 0;
                if (!t.empty() && t[0] == '"') { c = t.find('"', 1); c = c == string_view::npos ? 0 : c + 1; }
                else while (c < t.size() && word(t[c])) ++c;
                if (!c || c >= t.size() || t[c] != ':' ) break;
                string n(t.substr(0, c));
                t = trim(t.substr(c + 1));
                if (!text) continue;
                if (!local(n) && (!f || known.count(n) || apple)) {
                    if (f && f->ins.empty()) funcs.back().name = plain(n);    // two names for one place
                    else { finish(); funcs.push_back({}), f = &funcs.back(), f->name = plain(n); }
                    f->piece = has(n, "OUTLINED_FUNCTION_") || has(n, ".cold");
                }
                if (f) { if (digits(n)) numbered.push_back({std::atoi(n.c_str()), int(f->ins.size())}); else labels[n] = int(f->ins.size()); }
            }
            if (t.empty()) continue;
            size_t e = t.find_first_of(" \t");
            string_view w = t.substr(0, e), rest = e == string_view::npos ? string_view() : trim(t.substr(e));
            if (w[0] == '.') {
                if (w == ".text") finish_section(finish, text, true);
                else if (one_of(w, {".data", ".bss", ".rodata", ".const", ".cstring", ".zerofill", ".literal4", ".literal8", ".literal16"})) finish_section(finish, text, false);
                else if (w == ".section" || w == ".pushsection") {
                    if (w == ".pushsection") stack.push_back(text ? "t" : "");
                    finish_section(finish, text, starts(rest, ".text") || has(rest, "__text") || has(rest, "\"ax"));
                } else if (w == ".popsection" && !stack.empty()) finish_section(finish, text, !stack.back().empty()), stack.pop_back();
                else if (w == ".file") {
                    char* q;
                    string r(rest);
                    u32 n = u32(std::strtoul(r.c_str(), &q, 10));
                    if (q != r.c_str()) {
                        std::vector<string> names;
                        for (size_t a = r.find('"'); a != string::npos;) { size_t b = r.find('"', a + 1); if (b == string::npos) break; names.push_back(r.substr(a + 1, b - a - 1)); a = r.find('"', b + 1); }
                        if (names.size() > 1) { if (n || !folder.count(names[1])) folder[names[1]] = names[0]; names[0] = names[1]; }      // the folder came first
                        if (!names.empty()) files[n] = names[0];
                    }
                } else if (w == ".loc") {
                    string r(rest);
                    char* q;
                    u32 a = u32(std::strtoul(r.c_str(), &q, 10)), b = u32(std::strtoul(q, nullptr, 10));
                    if (b) file = a, line = b;
                }
                continue;
            }
            if (!text || !f) continue;
            Ins i;
            i.mn = string(w), i.at = l.at, i.file = file, i.line = line;
            for (char& c : i.mn) if (c >= 'A' && c <= 'Z') c += 32;
            if (!arm && one_of(i.mn, {"lock", "notrack", "bnd", "data16", "rep", "repz", "repnz", "repe", "repne"}) && !rest.empty()) {
                bool r = i.mn[0] == 'r';
                size_t k = rest.find_first_of(" \t");
                if (!r) i.mn = string(rest.substr(0, k)), rest = k == string_view::npos ? string_view() : trim(rest.substr(k));
            }
            i.ops = split(rest);
            if (!arm && i.ops.size() == 1 && i.ops[0][0] == '*' && ends(i.ops[0], "@GOTPCREL(%rip)")) i.ops[0] = i.ops[0].substr(1, i.ops[0].size() - 16);      // rust, and -fno-plt: callq *write@GOTPCREL(%rip) is a call of write
            f->ins.push_back(std::move(i));
        }
        finish();
    }
    // a jump to a computed place goes by a table: the last one that was named before it. If none was, to any label of the function that data or an address names
    std::map<string, std::set<string>> table;  // what stands in each
    std::set<string> in_tables, in_pads;       // those labels, and those in the tables for exceptions
    void tables() {
        bool debug = false, pads = false;
        string at;
        std::map<string, std::set<string>> same;
        for (auto& [n, e] : aka) { const string w = e.substr(0, e.find('-')); same[n].insert(w), in_tables.insert(w); }
        for (auto& l : out) {
            string_view t = trim(l.text);
            for (size_t c; (c = t.find(':')) != string_view::npos && c && std::all_of(t.begin(), t.begin() + std::ptrdiff_t(c), word);) at = string(t.substr(0, c)), t = trim(t.substr(c + 1));
            if (starts(t, ".section") || starts(t, ".text") || starts(t, ".data") || starts(t, ".previous") || starts(t, ".popsection") || starts(t, ".pushsection")) debug = has(t, ".debug") || has(t, "__DWARF"), pads = has(t, "except_tab");
            const size_t sp = t.find_first_of(" \t");
            if (debug || sp == string_view::npos || starts(t, ".loc") || starts(t, ".cfi") || starts(t, ".size")) continue;
            const string_view m = t.substr(0, sp);
            if (m[0] == '.' && !one_of(m, {".long", ".quad", ".word", ".xword", ".byte", ".short", ".hword", ".int", ".2byte", ".4byte", ".8byte", ".set", ".uleb128"})) continue;
            if (m[0] != '.' && !starts(m, "lea") && !starts(m, "adr") && !starts(m, "mov") && !starts(m, "add") && !starts(m, "push") && !starts(m, "ldr")) continue;
            string set;
            for (size_t a = sp; a < t.size();) {
                while (a < t.size() && (!word(t[a]) || t[a] == '$' || t[a] == '@')) ++a;
                size_t b = a;
                while (b < t.size() && word(t[b]) && t[b] != '@') ++b;
                if (b > a) {
                    const string w(t.substr(a, b - a));
                    (pads ? in_pads : in_tables).insert(w);
                    if (m == ".set") { if (set.empty()) set = w; else same[set].insert(w); }
                    else if (m[0] == '.' && !pads) { if (auto it = same.find(w); it != same.end()) table[at].insert(it->second.begin(), it->second.end()); else if (w != at) table[at].insert(w); }
                }
                a = b;
            }
        }
        for (Func& f : funcs) {
            std::vector<int> to;
            for (auto& [n, at] : f.labels) if (at && size_t(at) < f.ins.size() && in_tables.count(n) && std::find(to.begin(), to.end(), at) == to.end()) to.push_back(at);
            auto named = [&](size_t k) -> const std::set<string>* {
                for (size_t q = k + 1; q-- > 0 && q + 60 > k;)
                    for (const string& o : f.ins[q].ops)
                        for (size_t a = 0; a < o.size();) {
                            while (a < o.size() && (!word(o[a]) || o[a] == '$' || o[a] == '@')) ++a;
                            size_t b = a;
                            while (b < o.size() && word(o[b]) && o[b] != '@') ++b;
                            if (b > a) if (auto it = table.find(o.substr(a, b - a)); it != table.end()) for (const string& w : it->second) if (f.labels.count(w)) return &it->second;
                            a = b;
                        }
                return nullptr;
            };
            const std::vector<int> any = to;
            for (size_t k = 0; k < f.ins.size(); ++k) {
                const Ins& i = f.ins[k];
                if (!f.next[k].empty() || !jump(i, arm) || i.target >= 0 || !i.symbol.empty() || i.ops.empty() || starts(i.mn, "ret") || one_of(i.mn, {"brk", "udf"})) continue;
                if (const auto* in = named(k)) {
                    to.clear();
                    for (const string& w : *in) if (auto it = f.labels.find(w); it != f.labels.end() && size_t(it->second) < f.ins.size() && std::find(to.begin(), to.end(), it->second) == to.end()) to.push_back(it->second);
                } else to = any;
                f.next[k] = to;
                for (int t : to) f.before[size_t(t)].push_back(int(k));
            }
        }
    }
    template <class F> void finish_section(F& finish, bool& text, bool now) {      // a function may go on in the same section: only leaving the text ends it
        (void)finish;
        text = now;
    }
};

// ---------------------------------------------------------------- registers
struct Machine {
    bool arm, apple, win = false;
    int sp() const { return arm ? 31 : 4; }
    int fp() const { return arm ? 29 : 5; }
    int zone() const { return win ? 0 : apple || !arm ? 128 : 0; }      // Windows has no red zone

    // the number of a register, -1 if it is none (or one for vectors)
    int reg(string_view r) const {
        r = trim(r);
        if (arm) {
            if (r == "sp" || r == "wsp") return 31;
            if (r == "fp") return 29;
            if (r == "lr") return 30;
            if (r.size() < 2 || r.size() > 3 || (r[0] != 'x' && r[0] != 'w') || !digits(r.substr(1))) return -1;
            int n = std::atoi(string(r.substr(1)).c_str());
            return n < 31 ? n : -1;
        }
        if (r.size() < 3 || r[0] != '%') return -1;
        r.remove_prefix(1);
        static const std::unordered_map<string_view, int> t = [] {
            std::unordered_map<string_view, int> m;
            static const char* const names[16][5] = {{"rax", "eax", "ax", "al", "ah"}, {"rcx", "ecx", "cx", "cl", "ch"}, {"rdx", "edx", "dx", "dl", "dh"}, {"rbx", "ebx", "bx", "bl", "bh"}, {"rsp", "esp", "sp", "spl", "spl"},
                {"rbp", "ebp", "bp", "bpl", "bpl"}, {"rsi", "esi", "si", "sil", "sil"}, {"rdi", "edi", "di", "dil", "dil"}, {"r8", "r8d", "r8w", "r8b", "r8b"}, {"r9", "r9d", "r9w", "r9b", "r9b"}, {"r10", "r10d", "r10w", "r10b", "r10b"},
                {"r11", "r11d", "r11w", "r11b", "r11b"}, {"r12", "r12d", "r12w", "r12b", "r12b"}, {"r13", "r13d", "r13w", "r13b", "r13b"}, {"r14", "r14d", "r14w", "r14b", "r14b"}, {"r15", "r15d", "r15w", "r15b", "r15b"}};
            for (int k = 0; k < 16; ++k) for (const char* n : names[k]) m[n] = k;
            return m;
        }();
        auto it = t.find(r);
        return it == t.end() ? -1 : it->second;
    }
    u32 regs(string_view s) const {                                       // all that a text names
        u32 m = 0;
        for (size_t i = 0; i < s.size(); ++i) {
            if (arm ? (s[i] == 'x' || s[i] == 'w' || s[i] == 's' || s[i] == 'f' || s[i] == 'l') && (!i || !word(s[i - 1])) : s[i] == '%') {
                size_t e = i + 1;
                while (e < s.size() && word(s[e])) ++e;
                if (int r = reg(s.substr(i, e - i)); r >= 0) m |= 1u << r;
                i = e - 1;
            }
        }
        return m;
    }
    u32 kept() const { return arm ? 0x9FF80000u | 1u << 29 : 1u << 3 | 1u << 5 | 1u << 4 | 0xF000u | (win ? 1u << 6 | 1u << 7 : 0u); }      // Windows: rsi and rdi too
    static bool number(string_view s, i64& v) {
        s = trim(s);
        while (!s.empty() && (s[0] == '#' || s[0] == '$')) s.remove_prefix(1);
        string t(s);
        if (t.empty()) return false;
        char* e;
        v = t[0] == '-' ? std::strtoll(t.c_str(), &e, 0) : i64(std::strtoull(t.c_str(), &e, 0));
        return *e == 0;
    }
    struct Mem { bool ok = false; int base = -1, index = -1; i64 off = 0; bool fixed = false, pre = false, post = false, known = true; i64 step = 0; };
    Mem mem(const Ins& i) const {                                          // the first operand in memory
        Mem m;
        for (size_t k = 0; k < i.ops.size(); ++k) {
            const string& o = i.ops[k];
            if (arm) {
                if (o[0] != '[') continue;
                size_t e = o.find(']');
                if (e == string::npos) return m;
                auto p = Reader::split(string_view(o).substr(1, e - 1));
                if (p.empty()) return m;
                m.ok = true, m.base = reg(p[0]), m.fixed = p.size() == 1;
                if (p.size() > 1) { if (int r = reg(p[1]); r >= 0) m.index = r; else m.fixed = m.known = number(p[1], m.off); }
                m.pre = e + 1 < o.size() && o[e + 1] == '!';
                if (m.pre) m.step = m.off;
                if (k + 1 < i.ops.size()) m.post = true, m.known = number(i.ops[k + 1], m.step);
                return m;
            }
            size_t b = o.find('(');
            if (b == string::npos) continue;
            size_t e = o.find(')', b);
            auto p = Reader::split(string_view(o).substr(b + 1, e == string::npos ? string::npos : e - b - 1));
            m.ok = true;
            if (!p.empty()) m.base = reg(p[0]);
            if (p.size() > 1) m.index = reg(p[1]);
            m.fixed = p.size() == 1 && (b == 0 || number(string_view(o).substr(0, b), m.off));
            return m;
        }
        return m;
    }
};

// ---------------------------------------------------------------- the rules
struct State {
    u32 known = 0;
    i64 v[32];
    State() { for (i64& x : v) x = 0; }
    bool has(int r) const { return r >= 0 && known >> r & 1; }
    void set(int r, i64 x) { known |= 1u << r, v[r] = x; }
    void drop(int r) { if (r >= 0) known &= ~(1u << r); }
};

struct Lint {
    const Reader& R;
    Machine M;
    std::vector<Finding> found;
    std::map<string, const Func*> by;
    std::map<string, int> ends_;                       // does a function never come back?

    explicit Lint(const Reader& r) : R(r), M{r.arm, r.apple, r.win} {
        for (auto& f : r.funcs) by.emplace(f.name, &f);
    }
    void add(const char* rule, Level l, const Func& f, int k, string text) {
        Finding x{rule, l, {}, f.name, k < 0 ? 0 : f.ins[size_t(k)].at, std::move(text), {}, 0};
        if (size_t a = x.text.find('`'); a != string::npos && !starts(x.text, "system")) x.call = x.text.substr(a + 1, x.text.find('`', a + 1) - a - 1);
        if (k >= 0 && f.ins[size_t(k)].line)
            if (auto it = R.files.find(f.ins[size_t(k)].file); it != R.files.end()) x.file = it->second, x.line = f.ins[size_t(k)].line;
        found.push_back(std::move(x));
    }
    static bool over_name(string_view n) {
        return one_of(n, {"__cxa_throw", "__cxa_rethrow", "_Unwind_Resume", "abort", "exit", "_exit", "__exit", "_Exit", "__stack_chk_fail", "longjmp", "siglongjmp", "_longjmp", "quick_exit", "_ZSt9terminatev", "err", "errx", "panic", "pthread_exit",
                   "__fortify_fail", "__libc_fatal", "exec", "execv", "execve"}) || starts(n, "__assert") || starts(n, "_assert") || (starts(n, "__") && has(n, "chk_fail")) || (starts(n, "_ZSt") && has(n, "__throw_")) || has(n, "fancy_abort") ||
               ((starts(n, "_R") || starts(n, "_ZN")) && (has(n, "9panicking") || has(n, "13unwrap_failed") || has(n, "13expect_failed") || has(n, "18handle_alloc_error") || has(n, "17capacity_overflow")));
    }
    bool over(const string& n) {
        if (n.empty()) return false;
        auto it = by.find(n);
        if (it == by.end()) if (auto a = R.aka.find(n); a != R.aka.end()) it = by.find(a->second);
        if (it == by.end()) return over_name(n);
        auto e = ends_.find(n);
        if (e != ends_.end()) return e->second;
        ends_[n] = false;
        const Func& f = *it->second;
        bool all = !f.ins.empty();
        for (size_t k = 0; k < f.ins.size() && all; ++k) {
            const Ins& i = f.ins[k];
            if (!Reader::jump(i, R.arm) || i.target >= 0 || starts(i.mn, "ud2") || starts(i.mn, "hlt") || i.mn == "udf" || i.mn == "brk") continue;
            all = !i.symbol.empty() && over(i.symbol);
        }
        ends_[n] = all;
        return all;
    }

    // what an instruction does to the stack pointer and to registers that hold a place on the stack. true: it takes a computed size
    bool step(State& s, const Ins& i, const i64* constant) const {
        const int SP = M.sp();
        const string& m = i.mn;
        const auto& p = i.ops;
        if (Reader::call(i, R.arm)) { s.known &= M.kept() | 1u << SP; return false; }
        const bool had = s.has(SP);
        const i64 sp = s.v[SP];
        auto move = [&](i64 by) { if (had) s.v[SP] = sp + by; };
        i64 n = 0;
        if (!R.arm) {
            if (starts(m, "push")) move(starts(m, "pushw") ? -2 : -8);
            else if (starts(m, "pop") && !starts(m, "popcnt")) { move(8); if (!p.empty()) if (int r = M.reg(p.back()); r != SP) s.drop(r); }
            else if (starts(m, "leave")) { if (s.has(5)) s.set(SP, s.v[5] + 8); else s.drop(SP); s.drop(5); }
            else if (p.size() == 2 && p[1][0] == '%' && !starts(m, "cmp") && !starts(m, "test")) {
                int d = M.reg(p[1]), a = M.reg(p[0]);
                if (d < 0) return false;
                bool ok = false;
                i64 v = 0;
                if (m == "mov" || m == "movq") { if (s.has(a)) ok = true, v = s.v[a]; }
                else if (starts(m, "sub") && d == SP && a >= 0 && constant) ok = had, v = sp - *constant;
                else if ((starts(m, "sub") || starts(m, "add")) && p[0][0] == '$') { if (s.has(d) && Machine::number(p[0], n)) ok = true, v = s.v[d] + (m[0] == 's' ? -n : n); }
                else if (starts(m, "lea")) { Machine::Mem q = M.mem(i); if (q.fixed && s.has(q.base)) ok = true, v = s.v[q.base] + q.off; }
                else if (starts(m, "and") && p[0][0] == '$' && s.has(d) && Machine::number(p[0], n) && n < 0) ok = true, v = s.v[d] + n + 1;
                else if (starts(m, "xchg")) s.drop(a);
                if (ok) s.set(d, v); else s.drop(d);
                return d == SP && !ok && had && !has(p[0], "(");
            }
            return false;
        }
        if (starts(m, "ld") || starts(m, "st")) {
            Machine::Mem q = M.mem(i);
            if (q.ok && (q.pre || q.post) && q.base >= 0) {
                if (q.base == SP) { if (q.known) move(q.step); else s.drop(SP); } else s.drop(q.base);
            }
            if (m[0] == 'l') for (size_t k = 0; k < (starts(m, "ldp") || starts(m, "ldn") ? 2u : 1u) && k < p.size(); ++k) if (int r = M.reg(p[k]); r != SP) s.drop(r);
            return false;
        }
        if (p.empty() || starts(m, "cmp") || starts(m, "cmn") || starts(m, "tst") || (m[0] == 'b' && !starts(m, "bic") && !starts(m, "bfi") && !starts(m, "bfx")) || starts(m, "cb") || starts(m, "tb") || starts(m, "ccmp") || starts(m, "prfm")) return false;
        int d = M.reg(p[0]);
        if (d < 0) return false;
        bool ok = false;
        i64 v = 0;
        int a = p.size() > 1 ? M.reg(p[1]) : -1;
        if (m == "mov" && p.size() == 2) { if (s.has(a)) ok = true, v = s.v[a]; }
        else if ((m == "add" || m == "sub") && p.size() >= 3 && s.has(a) && p[2][0] == '#' && Machine::number(p[2], n)) {
            if (p.size() > 3 && has(p[3], "12")) n <<= 12;
            ok = true, v = s.v[a] + (m == "add" ? n : -n);
        } else if ((m == "add" || m == "sub") && d == SP && a == SP && constant && had) ok = true, v = sp + (m == "add" ? *constant : -*constant);
        else if (m == "and" && p.size() == 3 && s.has(a) && p[2][0] == '#' && Machine::number(p[2], n) && n < 0) ok = true, v = s.v[a] + n + 1;
        if (ok) s.set(d, v); else s.drop(d);
        return d == SP && !ok && had;
    }

    struct Frame { i64 deep = 0; int at = 0; };
    std::map<const Func*, Frame> frames;

    void frame(const Func& f) {
        const int n = int(f.ins.size()), SP = M.sp();
        if (!n || n > 60000) return;
        std::vector<int> probe(size_t(n) + 1, -1);                            // compilers take a large frame page by page, up to a register
        std::vector<std::pair<int, int>> back, paged;
        for (int k = 0; k < n; ++k) {
            const Ins& i = f.ins[size_t(k)];
            if (starts(i.mn, "cmp") && k + 1 < n) {
                bool sp = false;
                int r = -1;
                for (auto& o : i.ops) if (int x = M.reg(o); x == SP) sp = true; else if (x >= 0 && r < 0) r = x;
                if (sp && r >= 0) probe[size_t(k) + 1] = r;
            }
            for (int t : f.next[size_t(k)]) if (t <= k) back.push_back({t, k});
        }
        std::vector<std::pair<int, int>> takes;                              // the small loops that take stack
        for (auto& b : back) {
            if (b.second >= b.first + 9) continue;
            for (int q = b.first; q <= b.second; ++q) {
                const Ins& s = f.ins[size_t(q)];
                if (starts(s.mn, "sub") && !s.ops.empty() && M.reg(R.arm ? s.ops.front() : s.ops.back()) == SP) { takes.push_back(b); break; }
            }
        }
        for (int p = 0; p < n; ++p) {
            if (probe[size_t(p)] < 0) continue;
            std::pair<int, int> best{-1, 1 << 30};
            bool front = false;
            for (auto& b : takes) {
                if (b.first <= p && p <= b.second && (best.first < 0 || b.second - b.first < best.second - best.first)) best = b;
                front |= b.first - 4 < p && p < b.first;
            }
            if (best.first >= 0) paged.push_back(best);
            else if (!front) probe[size_t(p)] = -1;                          // a list on the stack is compared with the pointer too: nothing takes stack there
        }
        auto cycle = [&](int t, bool program = false) {                      // program: without the loops of the probes
            std::vector<int> todo{t};
            std::set<int> got;
            while (!todo.empty()) {
                int q = todo.back();
                todo.pop_back();
                for (int x : f.next[size_t(q)]) {
                    if (program && std::find(takes.begin(), takes.end(), std::pair{x, q}) != takes.end()) continue;
                    if (x == t) return true;
                    if (got.insert(x).second) todo.push_back(x);
                }
            }
            return false;
        };
        std::vector<char> puts(size_t(n), 0);                                // sp from a register: a block with such an array in it gives it back so
        bool aligned = false;
        for (int k = 0; k < n; ++k) {
            const Ins& i = f.ins[size_t(k)];
            if (R.arm ? i.mn == "mov" && i.ops.size() == 2 && i.ops[0] == "sp" : starts(i.mn, "mov") && i.ops.size() == 2 && i.ops[1] == "%rsp") puts[size_t(k)] = 1;
            if (starts(i.mn, "and") && !i.ops.empty() && M.reg(R.arm ? i.ops[0] : i.ops.back()) == SP) aligned = true;
        }
        auto go = [&](int k, State s, State& after, bool& dyn, std::vector<std::pair<int, State>>& to) {
            const Ins& i = f.ins[size_t(k)];
            i64 c = 0;
            bool known = false;
            if (!R.arm && starts(i.mn, "sub") && i.ops.size() == 2 && i.ops[1] == "%rsp" && i.ops[0][0] == '%') {
                int r = M.reg(i.ops[0]);
                for (int q = k - 1; q >= 0 && q > k - 12; --q) {
                    const Ins& x = f.ins[size_t(q)];
                    if (Reader::jump(x, false) || Reader::cond(x, false)) break;
                    if (x.ops.size() == 2 && M.reg(x.ops[1]) == r) { known = starts(x.mn, "mov") && x.ops[0][0] == '$' && Machine::number(x.ops[0], c); break; }
                }
            }
            if (R.arm && (i.mn == "sub" || i.mn == "add") && i.ops.size() == 3 && i.ops[0] == "sp" && i.ops[1] == "sp" && M.reg(i.ops[2]) >= 0) known = constant(f, k, M.reg(i.ops[2]), c);      // a large frame of a fixed size, by way of a register
            dyn = step(s, i, known ? &c : nullptr);
            bool calls = Reader::call(i, R.arm);
            if (calls && (has(i.symbol, "OUTLINED_FUNCTION_") || has(i.symbol, ".cold"))) s.drop(SP);
            after = s;
            to.clear();
            if (calls && over(i.symbol)) return;
            for (int t : f.next[size_t(k)]) {
                State x = s;
                bool ne = one_of(i.mn, {"jne", "b.ne", "bne"}), eq = one_of(i.mn, {"je", "b.eq", "beq"});
                if (probe[size_t(k)] >= 0 && (ne || eq) && (t == k + 1) == ne) {
                    int r = probe[size_t(k)];
                    if (x.has(r)) x.set(SP, x.v[r]); else x.drop(SP), dyn = true;
                }
                to.push_back({t, x});
            }
        };
        struct Lower { i64 was; State s; };
        std::map<int, Lower> lower;
        std::vector<char> have, taken(size_t(n), 0);                         // taken: in a loop the stack pointer is known only in the first round
        std::vector<State> state;
        auto settle = [&](int first, const State& s0, bool ask) {
            have.assign(size_t(n), 0), state.assign(size_t(n), State());
            std::vector<int> todo{first}, seen(size_t(n), 0);
            have[size_t(first)] = 1, state[size_t(first)] = s0;
            State after;
            bool dyn;
            std::vector<std::pair<int, State>> to;
            while (!todo.empty()) {
                int k = todo.back();
                todo.pop_back();
                if (++seen[size_t(k)] > 40) continue;
                go(k, state[size_t(k)], after, dyn, to);
                if (dyn && !ask) taken[size_t(k)] = 1;
                for (auto& [t, s] : to) {
                    if (ask && t == first) { if (s.has(SP) && s.v[SP] < s0.v[SP]) return true; continue; }
                    if (!have[size_t(t)]) { have[size_t(t)] = 1, state[size_t(t)] = s, todo.push_back(t); continue; }
                    State& o = state[size_t(t)];
                    if (!ask && o.has(SP) && s.has(SP) && s.v[SP] < o.v[SP] && std::find(paged.begin(), paged.end(), std::pair{t, k}) == paged.end()) lower.try_emplace(t, Lower{o.v[SP], s});
                    u32 same = 0;
                    for (int r = 0; r < 32; ++r) if (o.has(r) && s.has(r) && o.v[r] == s.v[r]) same |= 1u << r;
                    if (same != o.known) o.known = same, todo.push_back(t);
                }
            }
            return false;
        };
        State s0;
        s0.set(SP, 0);
        settle(0, s0, false);
        auto have0 = have;
        auto state0 = state;
        bool given_back = false, grown = false;
        for (int k = 0; k < n; ++k) given_back |= puts[size_t(k)] && !taken[size_t(k)] && cycle(k);     // at the end of the function it is too late
        for (auto& [t, l] : lower)
            if (settle(t, l.s, true)) {
                if (has(f.name, "probestack") || has(f.name, "chkstk")) break;           // that is its job
                add("grows", Level::Wrong, f, t, "each round of the loop here takes " + std::to_string(l.was - l.s.v[SP]) + " bytes of stack");
                grown = true;
                break;
            }
        Frame F;
        int dynamic = -1;
        bool again = false;
        State after;
        bool dyn;
        std::vector<std::pair<int, State>> to;
        for (int k = 0; k < n; ++k) {
            if (!have0[size_t(k)]) continue;
            const Ins& i = f.ins[size_t(k)];
            const State& s = state0[size_t(k)];
            go(k, s, after, dyn, to);
            if (dyn || (taken[size_t(k)] && !s.has(SP) && !grown)) {
                bool loop = cycle(k, probe[size_t(k)] >= 0);
                dynamic = k, again |= loop && !given_back;
            }
            i64 d = after.has(SP) ? -after.v[SP] + (!R.arm && Reader::call(i, false) ? 8 : 0) : 0;
            if (d > F.deep) F.deep = d, F.at = k;
            if (s.has(SP) && after.has(SP)) {
                Machine::Mem q = M.mem(i);
                bool touch = q.ok && q.fixed && s.has(q.base) && !q.pre && (R.arm ? (starts(i.mn, "ld") || starts(i.mn, "st")) && !starts(i.mn, "stg") : !starts(i.mn, "lea") && !starts(i.mn, "nop") && !starts(i.mn, "prefetch") && !starts(i.mn, "call") && !starts(i.mn, "jmp"));
                if (touch) {
                    i64 low = std::min(after.v[SP], s.v[SP]);
                    if (s.v[q.base] + q.off < low - M.zone()) add("below", Level::Wrong, f, k, "touches " + std::to_string(low - s.v[q.base] - q.off) + " bytes below the stack pointer, where a signal handler may write");
                }
            }
            bool away = Reader::jump(i, R.arm) && f.next[size_t(k)].empty() && (starts(i.mn, "ret") || (!i.symbol.empty() && !i.piece && !has(i.symbol, "OUTLINED_FUNCTION_") && !has(i.symbol, ".cold")));
            if (away && after.has(SP) && after.v[SP] && !f.piece && !(aligned && std::llabs(after.v[SP]) < 64))
                add("balance", Level::Wrong, f, k, "leaves with the stack pointer " + std::to_string(std::llabs(after.v[SP])) + " bytes " + (after.v[SP] < 0 ? "below" : "above") + " where it was");
        }
        if (dynamic >= 0) add("dynamic", Level::Look, f, dynamic, string("takes stack of a size that is computed while it runs") + (again ? ", in a loop that does not give it back" : "") + ": nothing here limits it");
        if (F.deep > 64 << 10) add("frame", Level::Look, f, F.at, "needs " + std::to_string(F.deep) + " bytes of stack" + (F.deep > 512 << 10 ? ": more than a second thread on macOS has" : ""));
        frames[&f] = F;
    }

    // -------------------------------- loops
    struct Effect { u32 moved = 0; int made = -1; u32 from = 0; };
    std::vector<Effect> effects(const Func& f) const {
        std::vector<Effect> v(f.ins.size());
        for (size_t k = 0; k < f.ins.size(); ++k) {
            const Ins& i = f.ins[k];
            const auto& p = i.ops;
            Effect& e = v[k];
            if (p.empty()) continue;
            if (!R.arm) {
                bool add = false;
                for (string_view w : {"add", "sub", "inc", "dec", "lea", "adc", "sbb"}) add |= starts(i.mn, w);
                if (add && p.back()[0] == '%' && (!starts(i.mn, "lea") || M.regs(p[0]) & M.regs(p.back()))) e.moved |= M.regs(p.back());
                else if ((starts(i.mn, "lods") || starts(i.mn, "stos") || (starts(i.mn, "movs") && i.mn.size() == 5)) && has(p.back(), "es:")) e.moved |= 1u << 6 | 1u << 7;
            } else {
                string rest;
                for (size_t q = 1; q < p.size(); ++q) rest += p[q] + ",";
                if (one_of(i.mn, {"add", "sub", "adds", "subs"}) && p.size() > 2 && M.regs(p[0]) & M.regs(rest)) e.moved |= M.regs(p[0]);
                if (starts(i.mn, "ld") || starts(i.mn, "st")) if (Machine::Mem q = M.mem(i); (q.pre || q.post) && q.base >= 0 && q.base != 31) e.moved |= 1u << q.base;
            }
            if (p.size() > 1 && !starts(i.mn, "ld") && !starts(i.mn, "st") && !starts(i.mn, "cm") && !starts(i.mn, "test")) {
                const string& d = R.arm ? p[0] : p.back();
                u32 r = M.regs(d), from = 0;
                bool mem = false;
                for (auto& o : p) if (&o != &d) from |= M.regs(o), mem |= has(o, "(") || has(o, "[");
                if (r && (r & (r - 1)) == 0 && (starts(i.mn, "lea") || (!mem && !has(d, "(")))) e.made = __builtin_ctz(r), e.from = from;
            }
        }
        return v;
    }
    u32 flags(const Func& f, int k) const {                                 // the registers that the branch at k looks at
        const Ins& b = f.ins[size_t(k)];
        if (R.arm && (starts(b.mn, "cb") || starts(b.mn, "tb"))) { int r = b.ops.empty() ? -1 : M.reg(b.ops[0]); return r >= 0 ? 1u << r : 0; }
        for (int j = k - 1; j > std::max(k - 12, -1); --j) {
            const Ins& i = f.ins[size_t(j)];
            if (R.arm) {
                if (!one_of(i.mn, {"cmp", "cmn", "tst", "subs", "adds", "ands", "ccmp", "ccmn", "negs", "fcmp", "fcmpe"})) continue;
                u32 m = 0;
                for (auto& o : i.ops) if (int r = M.reg(o); r >= 0 && r != 31) m |= 1u << r;
                return m;
            }
            for (string_view w : {"cmp", "test", "sub", "add", "and", "or", "xor", "neg", "inc", "dec", "shl", "shr", "sal", "sar", "rol", "ror", "bt", "adc", "sbb", "mul", "imul", "div", "idiv"})
                if (starts(i.mn, w)) { u32 m = 0; for (auto& o : i.ops) m |= M.regs(o); return m; }
        }
        return 0;
    }
    static bool allocates(string_view n) { return one_of(n, {"malloc", "calloc", "realloc", "reallocf", "reallocarray", "valloc", "aligned_alloc", "posix_memalign", "memalign", "strdup", "strndup", "mmap", "mmap64"}) || starts(n, "_Znw") || starts(n, "_Zna"); }
    static bool frees(string_view n) { return one_of(n, {"free", "realloc", "reallocf", "munmap"}) || starts(n, "_Zdl") || starts(n, "_Zda"); }
    void loops(const Func& f) {
        std::vector<std::pair<int, int>> L;
        for (int k = 0; k < int(f.ins.size()); ++k)
            for (int t : f.next[size_t(k)]) if (t <= k) L.push_back({t, k});
        if (L.empty() || L.size() > 1500) return;
        std::stable_sort(L.begin(), L.end(), [](auto& a, auto& b) { return a.second - a.first < b.second - b.first; });
        auto e = effects(f);
        const u32 stack = R.arm ? 1u << 29 | 1u << 31 : 1u << 4 | 1u << 5;
        std::set<int> done, allocs;
        for (auto& [h, b] : L) {
            u32 go = 0, tested = 0;
            bool frees_ = false;
            for (int k = h; k <= b; ++k) {
                go |= e[size_t(k)].moved;
                auto& nx = f.next[size_t(k)];
                if (Reader::cond(f.ins[size_t(k)], R.arm)) {
                    bool leaves = nx.size() < 2;
                    for (int t : nx) leaves |= t < h || t > b;
                    if (leaves) tested |= flags(f, k);
                }
                if (Reader::call(f.ins[size_t(k)], R.arm)) frees_ |= frees(f.ins[size_t(k)].symbol);
            }
            if (!frees_) for (int k = h; k <= b; ++k) if (Reader::call(f.ins[size_t(k)], R.arm) && allocates(f.ins[size_t(k)].symbol)) allocs.insert(k);
            if (!tested || tested & stack || tested & go) continue;
            bool made = false;
            for (int k = h; k <= b; ++k) made |= e[size_t(k)].made >= 0 && tested >> e[size_t(k)].made & 1 && e[size_t(k)].from & go;
            if (made) continue;
            std::vector<char> inner(size_t(b - h + 1), 0);
            for (auto& [h2, b2] : L) if (h <= h2 && b2 <= b && (h2 != h || b2 != b)) for (int k = h2; k <= b2; ++k) inner[size_t(k - h)] = 1;
            int first[2] = {-1, -1};                                         // reads, writes
            for (int k = h; k <= b; ++k) {
                const Ins& i = f.ins[size_t(k)];
                if (inner[size_t(k - h)] || done.count(k)) continue;
                Machine::Mem q = M.mem(i);
                if (!q.ok || q.base < 0) continue;
                bool w = R.arm ? starts(i.mn, "st") : (starts(i.mn, "mov") || starts(i.mn, "stos") || starts(i.mn, "rep")) && has(i.ops.back(), "(");
                bool r = false;
                if (!w) { if (R.arm) r = starts(i.mn, "ldr") || starts(i.mn, "ldp") || starts(i.mn, "ldn") || starts(i.mn, "ldu") || starts(i.mn, "ld1");
                          else for (string_view x : {"mov", "vmov", "cmp", "add", "sub", "xor", "or", "and", "test", "vp", "p", "adc", "imul"}) r |= starts(i.mn, x); }
                if ((!w && !r) || (R.arm && q.base == 31) || !(q.pre || q.post || go >> q.base & 1 || (q.index >= 0 && go >> q.index & 1))) continue;
                done.insert(k);
                if (first[w] < 0) first[w] = k;
            }
            int k = first[1] >= 0 ? first[1] : first[0];
            if (k >= 0 && first[1] >= 0) add("data", Level::Usual, f, k, "the loop writes through a pointer that it moves, and ends only when the data says so");
            else if (k >= 0) add("data-reads", Level::Usual, f, k, "the loop reads through a pointer that it moves, and ends only when the data says so");
        }
        if (!allocs.empty()) add("alloc", Level::Usual, f, *allocs.rbegin(), "allocates in a loop that frees nothing");
    }

    // -------------------------------- calls
    static bool copies(string_view n) { return one_of(n, {"strcpy", "strcat", "stpcpy", "sprintf", "vsprintf", "wcscpy", "wcscat"}); }
    static int fails(string_view n) {                                         // 1: a number, 2: a pointer
        if (one_of(n, {"malloc", "calloc", "realloc", "reallocarray", "strdup", "strndup", "aligned_alloc", "fopen", "opendir", "realpath", "freopen", "fdopen", "popen", "tmpfile"})) return 2;
        if (one_of(n, {"mmap", "posix_memalign", "read", "pread", "fread", "write", "pwrite", "fwrite", "fclose", "fflush", "fsync", "rename", "ftruncate", "truncate", "open", "mkdir", "chdir", "fchdir", "chroot", "chmod", "fchmod", "chown", "fchown", "lchown",
                "stat", "fstat", "lstat", "link", "symlink", "setuid", "setgid", "seteuid", "setegid", "setreuid", "setregid", "setgroups", "initgroups", "lseek", "fseek", "fseeko", "mprotect", "pipe", "dup", "dup2", "socket", "bind", "listen", "sigaction", "fork",
                "system", "pthread_create", "pthread_mutex_init", "pthread_attr_init", "pthread_attr_setstacksize", "pthread_attr_setdetachstate", "sigaltstack", "setrlimit", "scanf", "fscanf", "sscanf"})) return 1;
        if (!starts(n, "uv_")) return 0;
        for (string_view x : {"uv_run", "uv_is_", "uv_has_ref", "uv_loop_alive", "uv_backend", "uv_handle_size", "uv_req_size", "uv_loop_size", "uv_version", "uv_stream_get", "uv_udp_get", "uv_try_", "uv_sem_try", "uv_mutex_try", "uv_rwlock_try", "uv_barrier_wait", "uv_os_getpid",
                 "uv_os_getppid", "uv_translate", "uv_thread_equal", "uv_cpumask", "uv_available", "uv_utf16", "uv_wtf8", "uv_tty_get", "uv_pipe_pending", "uv_gettimeofday",
                 // these return nothing
                 "uv_close", "uv_unref", "uv_ref", "uv_walk", "uv_freeaddrinfo", "uv_free_", "uv_fs_req_cleanup", "uv_mutex_", "uv_cond_", "uv_rwlock_", "uv_sem_", "uv_once", "uv_key_", "uv_stop", "uv_update_time", "uv_now", "uv_hrtime", "uv_sleep", "uv_loop_get", "uv_loop_set", "uv_handle_get",
                 "uv_handle_set", "uv_req_get", "uv_req_set", "uv_strerror", "uv_err_name", "uv_default_loop", "uv_get_", "uv_loadavg", "uv_library_shutdown", "uv_print_", "uv_setup_args", "uv_os_free", "uv_fs_get_", "uv_process_get", "uv_disable_stdio", "uv_buf_init", "uv_thread_self", "uv_timer_get", "uv_timer_set", "uv_dl"})
            if (starts(n, x)) return 0;
        if (ends(n, "_stop") || ends(n, "_t") || n == "uv_cancel" || n == "uv_fileno") return 0;
        return 1;
    }
    // what becomes of the result: "thrown away", "to the caller", "used" or, for a pointer, "unseen"
    int unseen_at = -1;
    string_view fate(const Func& f, int k, bool pointer) {
        const int R0 = 0;                                                     // x0, %rax
        const u32 clobber = ~M.kept();
        std::set<std::pair<int, u32>> seen;
        std::vector<std::pair<int, u32>> todo;
        for (int t : f.next[size_t(k)]) todo.push_back({t, 1u << R0});
        bool caller = false;
        while (!todo.empty()) {
            auto [q, h] = todo.back();
            todo.pop_back();
            if (!h || !seen.insert({q, h}).second) continue;
            if (seen.size() > 4000) return "used";
            const Ins& i = f.ins[size_t(q)];
            u32 read = 0, wrote = 0;
            if (Reader::call(i, R.arm)) {
                u32 args = R.arm ? 0xFFu : 1u << 7 | 1u << 6 | 1u << 2 | 1u << 1 | 1u << 8 | 1u << 9;
                if (h & args) { if (h & args & ~(R.arm ? 1u << R0 : 0u)) return "used"; if (R.arm && takes_first(f, q)) return "used"; }
                if (!i.ops.empty()) for (auto& o : i.ops) if (h & M.regs(o)) return "used";
                h &= ~clobber;
                if (over(i.symbol)) continue;
            } else if (Reader::jump(i, R.arm) && f.next[size_t(q)].empty()) {
                if (starts(i.mn, "ret") && h & (1u << R0 | (R.arm ? 1u << 1 : 1u << 2))) caller = true;      // or the second half of what it returns
                else if (!starts(i.mn, "ret") && i.target < 0) { if (h & (R.arm ? 1u : 1u << 7 | 1u << 6 | 1u << 2 | 1u << 1 | 1u << 8 | 1u << 9)) return "used"; }
                continue;
            } else {
                const auto& p = i.ops;
                bool zero = p.size() >= 2 && starts(i.mn, "xor") && p[0] == p[1];
                Machine::Mem m = M.mem(i);
                size_t d = R.arm ? 0 : p.empty() ? 0 : p.size() - 1;
                bool store = R.arm ? starts(i.mn, "st") : !p.empty() && has(p[d], "(");
                bool test = starts(i.mn, "cmp") || starts(i.mn, "test") || starts(i.mn, "tst") || starts(i.mn, "cb") || starts(i.mn, "tb") || starts(i.mn, "ccmp") || starts(i.mn, "cmn");
                bool copy = !store && p.size() == 2 && (i.mn == "mov" || i.mn == "movq" || i.mn == "movl");
                for (size_t x = 0; x < p.size(); ++x) {
                    if (x == d && !store && !test && !(m.ok && has(p[x], "(")) && !has(p[x], "[")) {
                        bool both = !R.arm && !copy && !starts(i.mn, "mov") && !starts(i.mn, "lea") && !starts(i.mn, "set") && !starts(i.mn, "pop") && !zero;
                        if (both) read |= M.regs(p[x]);
                        wrote |= M.regs(p[x]);
                    } else if (!zero) read |= M.regs(p[x]);
                }
                if (R.arm && starts(i.mn, "ldp") && p.size() > 1) wrote |= M.regs(p[1]), read &= ~(M.regs(p[1]) & ~M.regs(p.back()));
                if (starts(i.mn, "cqto") || starts(i.mn, "cltd") || starts(i.mn, "cltq")) read |= 1u;
                if (h & read) {
                    if (pointer && m.ok && m.base >= 0 && h >> m.base & 1 && !starts(i.mn, "lea") && !starts(i.mn, "prf")) { unseen_at = q; return "unseen"; }
                    if (!copy) return "used";
                    h = (h & ~wrote) | wrote;
                } else h &= ~wrote;
            }
            for (int t : f.next[size_t(q)]) todo.push_back({t, h});
        }
        return caller ? "to the caller" : "thrown away";
    }
    // does the call at q get x0 from before? Only if nothing says otherwise: a function of the C library without arguments
    static bool takes_first(const Func& f, int q) { return !one_of(f.ins[size_t(q)].symbol, {"abort", "getpid", "__errno_location", "__error", "fork", "rand", "clock"}); }

    bool constant(const Func& f, int k, int r, i64& v) const {                // of register r before instruction k, in straight code
        u64 high = 0;
        for (int q = k - 1; q >= 0 && q > k - 60; --q) {
            const Ins& i = f.ins[size_t(q)];
            if (Reader::jump(i, R.arm)) return false;
            if (Reader::call(i, R.arm)) { if (!(M.kept() >> r & 1)) return false; continue; }
            if (i.ops.empty()) continue;
            int d = M.reg(R.arm ? i.ops[0] : i.ops.back());
            if (d != r || starts(i.mn, "st") || starts(i.mn, "cmp") || starts(i.mn, "test") || starts(i.mn, "tst") || starts(i.mn, "cb") || starts(i.mn, "tb") || starts(i.mn, "push")) continue;
            if (!R.arm) {
                if (starts(i.mn, "xor") && i.ops.size() == 2 && i.ops[0] == i.ops[1]) return v = 0, true;
                if (!starts(i.mn, "mov") || i.ops.size() != 2) return false;
                if (i.ops[0][0] == '$') return Machine::number(i.ops[0], v);
                int s = M.reg(i.ops[0]);
                if (s < 0) return false;
                r = s;
                continue;
            }
            if (i.mn == "movk" && i.ops.size() >= 2) { i64 x; if (!Machine::number(i.ops[1], x)) return false; high |= u64(x) << (i.ops.size() > 2 ? std::atoi(i.ops[2].c_str() + i.ops[2].find_last_of("# ") + 1) : 0); continue; }
            if ((i.mn == "mov" || i.mn == "movz") && i.ops.size() >= 2) {
                if (one_of(i.ops[1], {"wzr", "xzr"})) return v = i64(high), true;
                if (Machine::number(i.ops[1], v)) { if (i.ops.size() > 2) v <<= std::atoi(i.ops[2].c_str() + i.ops[2].find_last_of("# ") + 1); return v |= i64(high), true; }
                int s = M.reg(i.ops[1]);
                if (s < 0 || high) return false;
                r = s;
                continue;
            }
            if (i.mn == "movn" && Machine::number(i.ops[1], v)) return v = ~v, true;
            return false;
        }
        return false;
    }
    // a call straight into the kernel whose answer says if it worked: its name, else nothing
    string_view answers(i64 n, bool known) const {
        if (!known || R.win) return {};                  // the numbers of Windows change with each build of it
        const Call* t = R.apple ? xnu_calls : R.arm ? linux_arm_calls : linux_x86_calls;
        if (R.apple && !R.arm) { if (n >> 24 == 1) return {}; n &= 0xFFFFFF; }
        for (; t->name; ++t) if (t->number == n) return one_of(t->kind, {"asks", "clock", "threads"}) || one_of(t->name, {"exit", "exit_group", "rt_sigreturn", "sigreturn", "brk", "close", "close_nocancel", "munmap"}) ? string_view() : string_view(t->name);
        return {};
    }
    void answer(const Func& f, int k, string_view name) {
        if (name.empty()) return;
        if (R.apple) for (int q = k + 1; q < std::min(int(f.ins.size()), k + 7) && !Reader::call(f.ins[size_t(q)], R.arm); ++q) {      // macOS says it with the carry flag
            const Ins& i = f.ins[size_t(q)];
            if (one_of(i.mn, {"b.cs", "b.cc", "b.hs", "b.lo", "bcs", "bcc", "bhs", "blo", "jb", "jae", "jc", "jnc", "jnb"}) || (starts(i.mn, "cs") && !i.ops.empty() && one_of(i.ops.back(), {"cs", "cc", "hs", "lo"})) || one_of(i.mn, {"setb", "setc", "setae", "setnc", "sbbl", "sbbq"})) return;
        }
        const string_view w = fate(f, k, false);
        if (w == "thrown away") add("ignored", Level::Look, f, k, "nobody looks at the result of the system call `" + string(name) + "`");
        else if (w == "to the caller") add("passed", Level::Usual, f, k, "nobody here looks at the result of the system call `" + string(name) + "`. If the function returns nothing itself, nobody sees whether that failed");
    }
    string named(i64 n, bool known) const {
        if (!known) return "system call with a computed number";
        if (R.win) return "system call " + std::to_string(n);
        const Call* t = R.apple ? xnu_calls : R.arm ? linux_arm_calls : linux_x86_calls;
        if (R.apple && !R.arm) { if (n >> 24 == 1) return "Mach trap " + std::to_string(n & 0xFFFFFF); n &= 0xFFFFFF; }
        if (R.apple && n < 0) return "Mach trap " + std::to_string(-n);
        for (; t->name; ++t) if (t->number == n) {
            string_view k = t->kind;
            string s = string("system call `") + t->name + "`";
            for (auto& [a, b] : {std::pair<string_view, string_view>{"output", "others can see what it does"}, {"input", "its answer comes from outside"}, {"memory", "it changes the memory of this process"}, {"process", "it starts, ends or signals a process"}, {"threads", "it waits for or wakes other threads"},
                                 {"clock", "another answer each time"}, {"settings", "it changes how this process is treated"}, {"asks", "it only asks about the process or the machine"}, {"ring", "it works through memory that the kernel reads"}})
                if (a == k) s += ", " + string(b);
            return s;
        }
        return "system call " + std::to_string(n);
    }
    void calls(const Func& f) {
        for (int k = 0; k < int(f.ins.size()); ++k) {
            const Ins& i = f.ins[size_t(k)];
            bool svc = R.arm ? i.mn == "svc" : i.mn == "syscall" || i.mn == "sysenter";
            i64 n = 0;
            if (svc) { bool ok = constant(f, k, R.arm ? (R.apple ? 16 : 8) : 0, n); add("kernel", Level::Look, f, k, named(n, ok)); answer(f, k, answers(n, ok)); continue; }
            bool c = Reader::call(i, R.arm), tail = !c && Reader::jump(i, R.arm) && !i.symbol.empty();
            if (!c && !tail) continue;
            const string& s = i.symbol;
            if (s == "gets") add("gets", Level::Wrong, f, k, "calls gets, which has no limit");
            else if (copies(s)) add("copy", Level::Look, f, k, "`" + s + "` does not know how large the target is");
            else if (s == "syscall") { bool ok = constant(f, k, R.arm ? 0 : 7, n); add("kernel", Level::Look, f, k, named(n, ok) + " (by syscall())"); if (c) answer(f, k, answers(n, ok)); }
            else if (s == "mmap" || s == "mmap64") { bool ok = constant(f, k, R.arm ? 4 : 8, n); if (!ok || i64(int(n)) != -1) add("kernel", Level::Look, f, k, "maps a file into memory: loads and stores there are I/O"); }
            if (const int kind = fails(s)) {
                const Level lost = one_of(s, {"fclose", "fflush", "fsync", "rename", "ftruncate", "write", "fwrite"}) ? Level::Look : Level::Usual;      // the end of a file may hang on it
                if (tail) { add("passed", lost, f, k, "`" + s + "` is the last thing it does. If it returns nothing itself, nobody sees whether that failed"); continue; }
                string_view w = fate(f, k, kind == 2);
                if (w == "thrown away") add("ignored", Level::Look, f, k, "nobody looks at the result of `" + s + "`");
                else if (w == "to the caller") add("passed", lost, f, k, "nobody here looks at the result of `" + s + "`. If the function returns nothing itself, nobody sees whether that failed");
                else if (w == "unseen") add("unseen", Level::Look, f, unseen_at, "the result of `" + s + "` is used before anybody looks at it");
            }
        }
    }
    void recursion() {
        std::map<const Func*, std::vector<const Func*>> edge;
        for (auto& f : R.funcs) {
            std::set<const Func*> s;
            for (auto& i : f.ins) if (!i.symbol.empty()) if (auto it = by.find(i.symbol); it != by.end()) s.insert(it->second);
            edge[&f].assign(s.begin(), s.end());
        }
        std::map<const Func*, int> num, low;                                  // Tarjan, with its own stack
        std::set<const Func*> on;
        std::vector<const Func*> st;
        for (auto& root : R.funcs) {
            if (num.count(&root)) continue;
            std::vector<std::pair<const Func*, size_t>> work{{&root, 0}};
            num[&root] = low[&root] = int(num.size()), st.push_back(&root), on.insert(&root);
            while (!work.empty()) {
                const Func* v = work.back().first;
                if (work.back().second < edge[v].size()) {
                    const Func* w = edge[v][work.back().second++];
                    if (!num.count(w)) num[w] = low[w] = int(num.size()), st.push_back(w), on.insert(w), work.push_back({w, 0});
                    else if (on.count(w)) low[v] = std::min(low[v], num[w]);
                    continue;
                }
                work.pop_back();
                if (!work.empty()) low[work.back().first] = std::min(low[work.back().first], low[v]);
                if (low[v] != num[v]) continue;
                std::vector<const Func*> g;
                for (;;) { const Func* w = st.back(); st.pop_back(); on.erase(w); g.push_back(w); if (w == v) break; }
                if (g.size() > 1 || std::find(edge[v].begin(), edge[v].end(), v) != edge[v].end())
                    for (const Func* w : g) if (!w->ins.empty()) add("self", Level::Usual, *w, 0, "can reach itself: how deep it goes depends on the data");
            }
        }
    }
    void run() {
        for (auto& f : R.funcs) frame(f), loops(f), calls(f);
        recursion();
    }
};


// ---------------------------------------------------------------- for people
// _ZN4leanL19io_handle_finalizerEPv -> lean::io_handle_finalizer(): the names, without parameters and template arguments; what is not understood stays as it is
// rust's names: _RNvNtCs68t2xpLHO2J_4core9panicking9panic_fmt -> core::panicking::panic_fmt. Of `<T as Trait>::f` it says T::f, and arguments in <> are left out
struct Rust {
    string_view all, s;
    int deep = 0;
    bool ok = true;
    bool eat(char c) { if (s.empty() || s[0] != c) return false; s.remove_prefix(1); return true; }
    size_t base62() {
        size_t v = 0;
        if (eat('_')) return 0;
        while (!s.empty() && s[0] != '_') { const char c = s[0]; v = v * 62 + size_t(c <= '9' ? c - '0' : c >= 'a' ? c - 'a' + 10 : c - 'A' + 36); s.remove_prefix(1); }
        if (!eat('_')) ok = false;
        return v + 1;
    }
    string ident() {
        if (eat('s')) base62();
        const bool puny = eat('u');
        size_t n = 0;
        if (!eat('0')) while (!s.empty() && s[0] >= '0' && s[0] <= '9') n = n * 10 + size_t(s[0] - '0'), s.remove_prefix(1);
        eat('_');
        if (n > s.size()) return ok = false, "";
        string r(s.substr(0, n));
        s.remove_prefix(n);
        return puny ? "{" + r + "}" : r;
    }
    template <class F> string again(F f) {                     // B: what stood at that place before
        const size_t at = base62();
        if (at >= all.size() || ++deep > 60) return ok = false, "";
        const string_view keep = s;
        s = all.substr(at);
        string r = f();
        s = keep, --deep;
        return r;
    }
    string path() {
        if (!ok || s.empty() || ++deep > 60) return ok = false, "";
        struct Out { int& d; ~Out() { --d; } } out{deep};
        const char c = s[0];
        s.remove_prefix(1);
        if (c == 'C') return ident();
        if (c == 'N') {
            const char space = s.empty() ? 0 : s[0];
            if (!space) return ok = false, "";
            s.remove_prefix(1);
            string a = path(), b = ident();
            if (space == 'C' || (b.empty() && space >= 'A' && space <= 'Z')) return a + "::{closure}";
            return b.empty() ? a : a.empty() ? b : a + "::" + b;
        }
        if (c == 'M' || c == 'X' || c == 'Y') {
            if (c != 'Y') { if (eat('s')) base62(); path(); }
            string t = type();
            if (c != 'M') path();
            return t;
        }
        if (c == 'I') { string p = path(); while (ok && !eat('E')) argument(); return p; }
        if (c == 'B') return again([&] { return path(); });
        return ok = false, "";
    }
    void argument() { if (eat('L')) base62(); else if (eat('K')) constant(); else type(); }
    void constant() {
        if (eat('B')) { again([&] { constant(); return string(); }); return; }
        if (eat('p')) return;
        type();
        while (!s.empty() && s[0] != '_') s.remove_prefix(1);
        if (!eat('_')) ok = false;
    }
    string type() {
        if (!ok || s.empty() || ++deep > 60) return ok = false, "";
        struct Out { int& d; ~Out() { --d; } } out{deep};
        const char c = s[0];
        for (auto& [k, name] : {std::pair<char, const char*>{'a', "i8"}, {'b', "bool"}, {'c', "char"}, {'d', "f64"}, {'e', "str"}, {'f', "f32"}, {'h', "u8"}, {'i', "isize"}, {'j', "usize"}, {'l', "i32"}, {'m', "u32"}, {'n', "i128"}, {'o', "u128"}, {'s', "i16"}, {'t', "u16"}, {'u', "()"}, {'v', "..."}, {'x', "i64"}, {'y', "u64"}, {'z', "!"}, {'p', "_"}})
            if (c == k) return s.remove_prefix(1), name;
        if (!one_of(s.substr(0, 1), {"R", "Q", "P", "O", "A", "S", "T", "F", "D", "B"})) return path();
        s.remove_prefix(1);
        if (c == 'B') return again([&] { return type(); });
        if (c == 'R' || c == 'Q') { if (eat('L')) base62(); return "&" + type(); }
        if (c == 'P' || c == 'O') return "*" + type();
        if (c == 'S') return "[" + type() + "]";
        if (c == 'A') { string t = type(); constant(); return "[" + t + "]"; }
        if (c == 'T') { string r; while (ok && !eat('E')) r += (r.empty() ? "" : ", ") + type(); return "(" + r + ")"; }
        if (c == 'F') { if (eat('G')) base62(); eat('U'); if (eat('K') && !eat('C')) ident(); while (ok && !eat('E')) type(); type(); return "fn"; }
        if (eat('G')) base62();                                // dyn A + B
        string r;
        while (ok && !eat('E')) { string p = path(); while (ok && eat('p')) ident(), type(); if (r.empty()) r = p; }
        if (eat('L')) base62();
        return "dyn " + r;
    }
};
inline string shown(const string& n) {
    if (starts(n, "_R") && n.size() > 2 && ((n[2] >= 'A' && n[2] <= 'Z'))) {
        Rust r{string_view(n).substr(2), string_view(n).substr(2)};
        const string p = r.path();
        if (r.ok && !p.empty()) return p + "()";
    }
    string_view s = n;
    string tail;
    if (size_t c = s.find(".cold"); c != string_view::npos) s = s.substr(0, c), tail = " (cold part)";
    else if (size_t d = s.find('.'); d != string_view::npos && d) s = s.substr(0, d);
    if (!starts(s, "_Z")) return string(s) + "()" + tail;
    string_view t = s.substr(2);
    if (starts(t, "Z") || starts(t, "TW") || starts(t, "GV")) {                  // something inside a function: name the function
        const bool in = t[0] == 'Z';
        string outer = shown("_Z" + string(t.substr(in ? 1 : 2)));
        return starts(outer, "_Z") ? n + "()" + tail : (in ? "a lambda in " : "") + outer + tail;
    }
    std::vector<string> v;
    bool nested = false;
    auto skip = [&](string_view& q) {                                         // template arguments: I .. E, with names, types and lambdas in them
        int d = 0;
        while (!q.empty()) {
            if (q[0] >= '0' && q[0] <= '9') { size_t k = 0, x = 0; while (k < q.size() && q[k] >= '0' && q[k] <= '9') x = x * 10 + size_t(q[k++] - '0'); if (k + x > q.size()) return false; q.remove_prefix(k + x); continue; }
            if (q[0] == 'S' && q.size() > 1) { size_t k = 1; while (k < q.size() && ((q[k] >= '0' && q[k] <= '9') || (q[k] >= 'A' && q[k] <= 'Z')) && q[k] != '_') ++k; q.remove_prefix(k < q.size() && q[k] == '_' ? k + 1 : 2); continue; }
            if (q[0] == 'L' && q.size() > 1 && q[1] >= 'a' && q[1] <= 'z') { size_t k = q.find('E'); if (k == string_view::npos) return false; q.remove_prefix(k + 1); continue; }
            if (q[0] == 'I' || q[0] == 'N' || q[0] == 'F' || q[0] == 'J' || q[0] == 'X' || q[0] == 'Z') ++d;
            if (q[0] == 'E' && --d == 0) { q.remove_prefix(1); return true; }
            q.remove_prefix(1);
        }
        return false;
    };
    if (starts(t, "N")) { nested = true; t.remove_prefix(1); while (!t.empty() && (t[0] == 'K' || t[0] == 'V' || t[0] == 'R' || t[0] == 'O')) t.remove_prefix(1); }
    while (!t.empty()) {
        if (t[0] == 'L') { t.remove_prefix(1); continue; }
        if (starts(t, "St")) { v.push_back("std"); t.remove_prefix(2); continue; }
        if (t[0] >= '0' && t[0] <= '9') {
            size_t k = 0, x = 0;
            while (k < t.size() && t[k] >= '0' && t[k] <= '9') x = x * 10 + size_t(t[k++] - '0');
            if (k + x > t.size()) return n + "()";
            string_view w = t.substr(k, x);
            if (!starts(w, "_GLOBAL__N")) v.push_back(string(w));
            t.remove_prefix(k + x);
            if (!nested && v.back() != "std") break;
            continue;
        }
        if (t[0] == 'B') { t.remove_prefix(1); size_t k = 0, x = 0; while (k < t.size() && t[k] >= '0' && t[k] <= '9') x = x * 10 + size_t(t[k++] - '0'); if (k + x > t.size()) return n + "()"; t.remove_prefix(k + x); continue; }
        if (t[0] == 'I') { if (!skip(t)) return n + "()"; continue; }
        if ((t[0] == 'C' || t[0] == 'D') && t.size() > 1 && t[1] >= '0' && t[1] <= '9' && !v.empty()) { v.push_back((t[0] == 'D' ? "~" : "") + v.back()); t.remove_prefix(2); continue; }
        const char* op = nullptr;
        for (auto& [c, name] : {std::pair<const char*, const char*>{"aS", "="}, {"cl", "()"}, {"eq", "=="}, {"ne", "!="}, {"lt", "<"}, {"gt", ">"}, {"le", "<="}, {"ge", ">="}, {"ls", "<<"}, {"rs", ">>"}, {"ix", "[]"}, {"pt", "->"}, {"de", "*"}, {"ml", "*"}, {"pl", "+"}, {"mi", "-"}, {"dv", "/"}, {"rm", "%"},
                                {"pL", "+="}, {"mI", "-="}, {"mL", "*="}, {"dV", "/="}, {"pp", "++"}, {"mm", "--"}, {"nt", "!"}, {"ng", "-"}, {"an", "&"}, {"or", "|"}, {"eo", "^"}, {"co", "~"}, {"aa", "&&"}, {"oo", "||"}, {"nw", " new"}, {"na", " new[]"}, {"dl", " delete"}, {"da", " delete[]"}, {"ss", "<=>"}})
            if (starts(t, c)) op = name;
        if (starts(t, "cv")) return n + "()" + tail;
        if (op) { v.push_back(string("operator") + op); t.remove_prefix(2); if (!nested) break; continue; }
        if (starts(t, "Ul") || starts(t, "Ut")) { v.push_back("{a lambda}"); break; }
        break;
    }
    if (v.empty() || (nested && !starts(t, "E"))) return n + "()" + tail;
    if (v.size() > 1 && v.back().size() == 17 && v.back()[0] == 'h' && v.back().find_first_not_of("0123456789abcdef", 1) == string::npos) v.pop_back();      // rust's older names end with a hash
    string r;
    for (auto& w : v) if (w != "__1" && w != "__cxx11") r += (r.empty() ? "" : "::") + w;
    return r + "()" + tail;
}
inline string sentence(string s) { if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = char(s[0] - 32); return s + "."; }
inline string plain_text(string s) {                                          // `write` -> write()
    string r;
    bool in = false;
    for (char c : s) if (c == '`') { if (in) r += "()"; in = !in; } else r += c;
    return r;
}
inline string why(const Finding& x) {
    if (x.rule == "ignored" || x.rule == "passed") for (const Why* w = why_table; w->call; ++w) if (x.call == w->call) return w->text;
    return {};
}
// what: file:line: warning: result lost: fclose() in lean::io_handle_finalizer()
inline string title(const Finding& x) {
    const Rule& r = rule_of(x.rule);
    return string(r.name) + (x.call.empty() ? "" : ": " + x.call + "()") + " in " + shown(x.function);
}

}
