// MIT License, see LICENSE
// AI-assisted (Claude), human review required.

// All My Pointers Undergo SMT: can it be proved that a function's memory is bounded? The assembly becomes formulas over 64-bit words, and an SMT solver (z3) looks for a way to go over the limit.
//
//   stack   at each call and wherever it changes, the stack pointer is at most --stack bytes below where it was when the function began, and never above: that is what a size below zero does
//   heap    what malloc, calloc, realloc, new .. are asked for is at most --heap bytes, and not again and again in a loop without a free
//   depth   a function that can reach itself has no bound on its stack here
//
// "Proved" holds for every input: what is not followed (memory that is read, the results of calls, what a loop changes, odd instructions) may be any value. So it errs to the other side: what cannot be proved may still be fine.
// Each function is looked at by itself: a limit that only its caller knows is not seen, nor what a called function outside of this file takes.
#pragma once
#include <cstdio>
#include <deque>
#include "asm.hpp"

namespace santa {

struct Prove {
    Lint& L;
    i64 stack = 256 << 10, heap = 16 << 20;            // bytes: half of what a second thread has on macOS; and a guess
    string solver = "z3 -t:3000 -smt2";
    string trouble;                                      // the solver is missing
    int proved = 0, asked = 0;

    explicit Prove(Lint& l) : L(l) {
        if (const char* e = std::getenv("KRAMPUS_SOLVER"); e && *e) solver = e;
        if (const char* e = std::getenv("KRAMPUS_STACK"); e && std::atoll(e) > 0) stack = std::atoll(e);
        if (const char* e = std::getenv("KRAMPUS_HEAP"); e && std::atoll(e) > 0) heap = std::atoll(e);
    }

    struct Goal { const Func* f; int k; bool heap; int id; string what; };
    std::vector<Goal> goals;
    struct Loop { int id; bool holds = true; };            // the stack pointer is the same in each round
    string text;
    int fresh_ = 0;

    // ------------------------------------------------------------ terms
    using T = string;                                    // a word of 64 bits
    static T num(i64 v, int w = 64) { char b[40]; std::snprintf(b, sizeof b, "(_ bv%llu %d)", w == 64 ? (unsigned long long)v : (unsigned long long)v & ((1ull << w) - 1), w); return b; }
    T any(const char* sort = "(_ BitVec 64)") { T n = "a" + std::to_string(++fresh_); text += "(declare-const " + n + " " + sort + ")\n"; return n; }
    T let(const T& e, const char* sort = "(_ BitVec 64)") {
        if (e.size() < 24) return e;
        T n = "t" + std::to_string(++fresh_);
        text += "(define-fun " + n + " () " + sort + " " + e + ")\n";
        return n;
    }
    static T op(const char* o, const T& a, const T& b) { return string("(") + o + " " + a + " " + b + ")"; }
    static T cut(const T& a, int w) { return w == 64 ? a : "((_ extract " + std::to_string(w - 1) + " 0) " + a + ")"; }
    static T zero(const T& a, int w) { return w == 64 ? a : "((_ zero_extend " + std::to_string(64 - w) + ") " + a + ")"; }
    static T sign(const T& a, int w) { return w == 64 ? a : "((_ sign_extend " + std::to_string(64 - w) + ") " + a + ")"; }

    struct Flags { int kind = 0, w = 64; T a, b, only = {}; int nzcv = 0; };      // 1: a compared with b, 2: a is the result of `and`, 3: of something else, only zero and sign are known. only: if this does not hold, the flags are nzcv (ccmp)
    struct Regs { T r[32]; Flags f; };

    T cond(const Flags& f, string_view c) {
        if (!f.only.empty()) {
            Flags g = f;
            g.only.clear();
            const bool N = f.nzcv & 8, Z = f.nzcv & 4, C = f.nzcv & 2, V = f.nzcv & 1;
            int v = one_of(c, {"eq"}) ? Z : one_of(c, {"ne"}) ? !Z : one_of(c, {"cs", "hs"}) ? C : one_of(c, {"cc", "lo"}) ? !C : one_of(c, {"mi"}) ? N : one_of(c, {"pl"}) ? !N : one_of(c, {"hi"}) ? C && !Z : one_of(c, {"ls"}) ? !C || Z
                  : one_of(c, {"ge"}) ? N == V : one_of(c, {"lt"}) ? N != V : one_of(c, {"gt"}) ? !Z && N == V : one_of(c, {"le"}) ? Z || N != V : -1;
            if (v < 0) return any("Bool");
            return "(ite " + f.only + " " + cond(g, c) + (v ? " true)" : " false)");
        }
        const T z = num(0, f.w);
        if (f.kind) {
            const bool cmp = f.kind == 1;
            const T d = cmp ? op("bvsub", f.a, f.b) : f.a;
            const T b = cmp ? f.b : z;
            if (one_of(c, {"e", "z", "eq"})) return op("=", f.a, b);
            if (one_of(c, {"ne", "nz"})) return "(not " + op("=", f.a, b) + ")";
            if (one_of(c, {"s", "mi"})) return op("bvslt", d, z);
            if (one_of(c, {"ns", "pl"})) return op("bvsge", d, z);
            if (f.kind < 3) {
                if (one_of(c, {"l", "nge", "lt"})) return op("bvslt", f.a, b);
                if (one_of(c, {"ge", "nl"})) return op("bvsge", f.a, b);
                if (one_of(c, {"le", "ng"})) return op("bvsle", f.a, b);
                if (one_of(c, {"g", "nle", "gt"})) return op("bvsgt", f.a, b);
            }
            if (cmp) {
                if (one_of(c, {"b", "c", "nae", "lo", "cc"}) && (L.R.arm || c != "cc")) return op("bvult", f.a, b);
                if (one_of(c, {"ae", "nb", "nc", "hs", "cs"})) return op("bvuge", f.a, b);
                if (one_of(c, {"be", "na", "ls"})) return op("bvule", f.a, b);
                if (one_of(c, {"a", "nbe", "hi"})) return op("bvugt", f.a, b);
            } else if (f.kind == 2 && !L.R.arm) {        // no carry
                if (one_of(c, {"be", "na"})) return op("=", f.a, b);
                if (one_of(c, {"a", "nbe"})) return "(not " + op("=", f.a, b) + ")";
            }
        }
        return any("Bool");
    }

    // ------------------------------------------------------------ instructions
    int width(string_view r) const {
        r = trim(r);
        if (L.R.arm) return r[0] == 'w' ? 32 : 64;
        if (r.size() < 3 || r[0] != '%') return 0;
        r.remove_prefix(1);
        if (r[0] == 'e') return 32;
        if (r[0] == 'r') { char c = r.back(); return r.size() > 2 && r[1] >= '0' && r[1] <= '9' ? c == 'd' ? 32 : c == 'w' ? 16 : c == 'b' ? 8 : 64 : r[1] >= '0' && r[1] <= '9' ? 64 : 64; }
        return r.back() == 'l' || r.back() == 'h' ? 8 : 16;
    }
    static bool high(string_view r) { return r.size() == 3 && r[2] == 'h' && r[0] == '%'; }
    static int suffix(string_view m) { return m.empty() ? 0 : m.back() == 'q' ? 64 : m.back() == 'l' ? 32 : m.back() == 'w' ? 16 : m.back() == 'b' ? 8 : 0; }

    bool plain_number(string_view o) const { return !o.empty() && (o[0] == '$' || o[0] == '#' || (L.R.arm && ((o[0] >= '0' && o[0] <= '9') || o[0] == '-'))); }      // gcc writes no # for arm
    // an operand as a word of w bits
    T value(const Regs& s, string_view o, int w) {
        i64 n;
        o = trim(o);
        if (L.R.arm && (o == "xzr" || o == "wzr")) return num(0, w);
        if (plain_number(o) && Machine::number(o, n)) return num(n, w);
        if (int r = L.M.reg(o); r >= 0 && !high(o)) return cut(s.r[r], w);
        return cut(any(), w);
    }
    void put(Regs& s, string_view o, const T& v, int w) {     // 32 bits: the upper half becomes zero. Less: the rest stays
        const int r = L.M.reg(o);
        if (r < 0) return;
        s.r[r] = w == 64 ? let(v) : w == 32 ? let(zero(v, 32)) : high(o) ? any() : let("(concat ((_ extract 63 " + std::to_string(w) + ") " + s.r[r] + ") " + v + ")");
    }
    void lose(Regs& s, u32 m) { for (int r = 0; r < 32; ++r) if (m >> r & 1) s.r[r] = any(); }

    // [base + index * scale + offset] as an address
    bool address(const Regs& s, string_view o, T& out) {
        size_t b = o.find('('), e = o.find(')');
        if (b == string_view::npos || e == string_view::npos) return false;
        i64 d = 0, by = 1;
        if (b && !Machine::number(o.substr(0, b), d)) return false;
        auto p = Reader::split(o.substr(b + 1, e - b - 1));
        T a = num(d);
        if (!p.empty() && !trim(p[0]).empty()) { int r = L.M.reg(p[0]); if (r < 0) return false; a = op("bvadd", s.r[r], a); }
        if (p.size() > 1) {
            int r = L.M.reg(p[1]);
            if (r < 0 || (p.size() > 2 && !Machine::number(p[2], by))) return false;
            a = op("bvadd", a, op("bvmul", s.r[r], num(by)));
        }
        out = a;
        return true;
    }

    void x86(Regs& s, const Ins& i) {
        const string& m = i.mn;
        const auto& p = i.ops;
        auto set = [&](std::initializer_list<string_view> v) { for (string_view x : v) if (m == x || (m.size() == x.size() + 1 && starts(m, x) && suffix(m))) return true; return false; };
        const string d = p.empty() ? string() : p.back();
        const bool to_reg = !d.empty() && L.M.reg(d) >= 0;
        int w = to_reg ? width(d) : 0;
        if (!w && !p.empty() && L.M.reg(p[0]) >= 0) w = width(p[0]);
        if (!w) w = suffix(m);
        if (!w) w = 64;
        if (starts(m, "push")) { s.r[4] = let(op("bvsub", s.r[4], num(starts(m, "pushw") ? 2 : 8))); return; }
        if (starts(m, "pop") && !starts(m, "popcnt")) { T sp = let(op("bvadd", s.r[4], num(8))); if (int r = L.M.reg(d); r >= 0) s.r[r] = any(); if (L.M.reg(d) != 4) s.r[4] = sp; return; }
        if (starts(m, "leave")) { s.r[4] = let(op("bvadd", s.r[5], num(8))), s.r[5] = any(); return; }
        if (starts(m, "nop") || starts(m, "endbr") || starts(m, "prefetch") || m == "ud2" || m == "pause" || starts(m, "ret") || starts(m, "jmp")) return;
        if (Reader::cond(i, false)) { if (starts(m, "loop")) s.r[1] = any(), s.f = {}; return; }
        if ((m == "cltq" || m == "cdqe") && p.empty()) { s.r[0] = let(sign(cut(s.r[0], 32), 32)); return; }
        if (one_of(m, {"cltd", "cdq", "cqto", "cqo"})) { s.r[2] = any(); return; }
        if (set({"cmp"}) && p.size() == 2) { s.f = {1, w, let2(value(s, p[1], w), w), let2(value(s, p[0], w), w)}; return; }
        if (set({"test"}) && p.size() == 2) { T a = value(s, p[1], w); s.f = {2, w, let2(p[0] == p[1] ? a : op("bvand", a, value(s, p[0], w)), w), {}}; return; }
        if (!to_reg) {                                   // to memory: only the flags change
            if (!set({"mov"}) && !starts(m, "mov") && !starts(m, "set") && !starts(m, "v")) s.f = {};
            if (starts(m, "xchg") || starts(m, "xadd") || starts(m, "cmpxchg") || starts(m, "mul") || starts(m, "imul") || starts(m, "div") || starts(m, "idiv") || starts(m, "rep") || starts(m, "stos") || starts(m, "movs") || p.empty()) lose(s, 0xFFFFu & ~(1u << 4));
            return;
        }
        if (one_of(m, {"mov", "movl", "movq", "movabsq", "movabs"}) && p.size() == 2 && !(m == "movq" && has(p[0], "xmm"))) { put(s, d, value(s, p[0], w), w); return; }
        if (starts(m, "movz") && p.size() == 2 && m.size() >= 5) {
            int from = m[4] == 'b' ? 8 : 16;
            put(s, d, w == from ? value(s, p[0], from) : cut(zero(value(s, p[0], from), from), w), w);
            return;
        }
        if (starts(m, "movs") && p.size() == 2 && m.size() >= 5 && one_of(string_view(m).substr(4, 1), {"b", "w", "l"})) {
            int from = m[4] == 'b' ? 8 : m[4] == 'w' ? 16 : 32;
            put(s, d, cut(sign(value(s, p[0], from), from), w), w);
            return;
        }
        if (set({"lea"}) && p.size() == 2) { T a; if (address(s, p[0], a)) put(s, d, cut(a, w), w); else put(s, d, cut(any(), w), w); return; }
        const char* o = set({"add"}) ? "bvadd" : set({"sub"}) ? "bvsub" : set({"and"}) ? "bvand" : set({"or"}) ? "bvor" : set({"xor"}) ? "bvxor" : set({"imul"}) && p.size() > 1 ? "bvmul" : nullptr;
        if (o && p.size() >= 2) {
            const T a = let2(p.size() == 3 ? value(s, p[1], w) : value(s, d, w), w), b = let2(value(s, p[0], w), w);
            const T v = let2(p[0] == d && o == string_view("bvxor") ? num(0, w) : op(o, a, b), w);
            s.f = o == string_view("bvsub") ? Flags{1, w, a, b} : one_of(o, {"bvand", "bvor", "bvxor"}) ? Flags{2, w, v, {}} : o == string_view("bvmul") ? Flags{} : Flags{3, w, v, {}};
            put(s, d, v, w);
            return;
        }
        if (set({"shl", "sal", "shr", "sar"})) {
            i64 n = 1;
            if (p.size() == 1 || (p.size() == 2 && p[0][0] == '$' && Machine::number(p[0], n))) {
                const T v = let2(op(starts(m, "sh") && m[2] == 'r' ? "bvlshr" : m[2] == 'r' ? "bvashr" : "bvshl", value(s, d, w), num(n & (w == 64 ? 63 : 31), w)), w);
                s.f = {3, w, v, {}};
                put(s, d, v, w);
            } else s.f = {}, put(s, d, cut(any(), w), w);
            return;
        }
        if (set({"inc", "dec"})) { const T v = let2(op(m[0] == 'i' ? "bvadd" : "bvsub", value(s, d, w), num(1, w)), w); s.f = {3, w, v, {}}; put(s, d, v, w); return; }
        if (set({"neg"}) && p.size() == 1) { const T v = let2("(bvneg " + value(s, d, w) + ")", w); s.f = {3, w, v, {}}; put(s, d, v, w); return; }
        if (set({"not"}) && p.size() == 1) { put(s, d, "(bvnot " + value(s, d, w) + ")", w); return; }
        if (starts(m, "cmov") && p.size() == 2) {
            string_view c = string_view(m).substr(4);
            if (!one_of(c, {"e", "z", "ne", "nz", "s", "ns", "l", "nge", "ge", "nl", "le", "ng", "g", "nle", "b", "c", "nae", "ae", "nb", "nc", "be", "na", "a", "nbe"}) && c.size() > 1) c.remove_suffix(1);      // clang writes the size: cmovel
            T k = cond(s.f, c);
            put(s, d, "(ite " + k + " " + value(s, p[0], w) + " " + value(s, d, w) + ")", w);
            return;
        }
        if (starts(m, "set")) { put(s, d, "(ite " + cond(s.f, string_view(m).substr(3)) + " " + num(1, 8) + " " + num(0, 8) + ")", 8); return; }
        if (starts(m, "xchg") && p.size() == 2) { lose(s, L.M.regs(p[0]) | L.M.regs(p[1])); return; }
        u32 all = 1u << L.M.reg(d);                      // odd: it lets go of what it writes, and of what some write in passing
        if (!starts(m, "v") && !starts(m, "cvt") && !starts(m, "pmov") && !starts(m, "movmsk") && !starts(m, "movd") && !starts(m, "movq")) { for (auto& x : p) all |= L.M.regs(x); all |= 0x7u | 1u << 6 | 1u << 7; s.f = {}; }
        lose(s, all);
    }
    T let2(const T& e, int w) { return let(e, w == 64 ? "(_ BitVec 64)" : w == 32 ? "(_ BitVec 32)" : w == 16 ? "(_ BitVec 16)" : "(_ BitVec 8)"); }

    // a register that is shifted or widened on the way: add x0, x1, w2, sxtw #3
    T bent(const Regs& s, const std::vector<string>& p, size_t k, int w) {
        i64 n = 0;
        if (k + 1 >= p.size()) return value(s, p[k], w);
        string_view how = trim(p[k + 1]);
        size_t c = how.find_first_of(" \t");
        string_view h = how.substr(0, c);
        if (c != string_view::npos && !Machine::number(how.substr(c), n)) return cut(any(), w);
        T v;
        if (h == "lsl" || h == "lsr" || h == "asr") return op(h == "lsl" ? "bvshl" : h == "lsr" ? "bvlshr" : "bvashr", value(s, p[k], w), num(n, w));
        int r = L.M.reg(p[k]);
        const T x = r < 0 ? any() : s.r[r];
        if (h == "uxtx" || h == "sxtx") v = x;
        else if (h == "uxtw" || h == "sxtw") v = h[0] == 'u' ? zero(cut(x, 32), 32) : sign(cut(x, 32), 32);
        else if (h == "uxth" || h == "sxth") v = h[0] == 'u' ? zero(cut(x, 16), 16) : sign(cut(x, 16), 16);
        else if (h == "uxtb" || h == "sxtb") v = h[0] == 'u' ? zero(cut(x, 8), 8) : sign(cut(x, 8), 8);
        else return cut(any(), w);
        return cut(op("bvshl", v, num(n)), w);
    }
    void a64(Regs& s, const Ins& i) {
        const string& m = i.mn;
        const auto& p = i.ops;
        if (p.empty() || m == "nop" || starts(m, "prfm") || starts(m, "hint") || starts(m, "dmb") || starts(m, "bti") || starts(m, "pac") || starts(m, "aut") || Reader::cond(i, true) || Reader::jump(i, true)) return;
        const bool ld = starts(m, "ld"), st = starts(m, "st");
        if ((ld || st) && !starts(m, "ldadd") && !starts(m, "ldset") && !starts(m, "ldclr") && !starts(m, "ldeor") && !starts(m, "ldsm") && !starts(m, "ldum")) {
            Machine::Mem q = L.M.mem(i);
            T base = q.base >= 0 && (q.pre || q.post) ? q.known ? let(op("bvadd", s.r[q.base], num(q.step))) : any() : T();
            if (ld) {
                const size_t many = starts(m, "ldp") || starts(m, "ldnp") || starts(m, "ldxp") || starts(m, "ldaxp") ? 2 : 1;
                for (size_t k = 0; k < many && k < p.size(); ++k) {
                    int r = L.M.reg(p[k]), w = width(p[k]);
                    if (r < 0 || r == 31) continue;
                    s.r[r] = ends(m, "rb") || m == "ldurb" ? let(zero(any("(_ BitVec 8)"), 8)) : ends(m, "rh") || m == "ldurh" ? let(zero(any("(_ BitVec 16)"), 16)) : ends(m, "sw") ? let(sign(any("(_ BitVec 32)"), 32)) : w == 32 ? let(zero(any("(_ BitVec 32)"), 32)) : any();
                }
            } else if (starts(m, "stx") || starts(m, "stlx")) if (int r = L.M.reg(p[0]); r >= 0) s.r[r] = any();
            if (!base.empty()) s.r[q.base] = base;
            return;
        }
        int w = width(p[0]);
        i64 n = 0;
        if (one_of(m, {"cmp", "subs", "sub", "add", "adds", "cmn", "and", "ands", "tst", "orr", "eor"})) {
            const bool two = one_of(m, {"cmp", "cmn", "tst"});
            if (p.size() < (two ? 2u : 3u)) { lose(s, L.M.regs(p[0])); s.f = {}; return; }
            const T a = let2(value(s, p[two ? 0 : 1], w), w), b = let2(bent(s, p, two ? 1 : 2, w), w);
            const bool sub = one_of(m, {"cmp", "subs", "sub"}), logic = one_of(m, {"and", "ands", "tst", "orr", "eor"});
            const char* o = sub ? "bvsub" : m == "orr" ? "bvor" : m == "eor" ? "bvxor" : logic ? "bvand" : "bvadd";
            const T v = let2(op(o, a, b), w);
            if (two || ends(m, "s")) s.f = sub ? Flags{1, w, a, b} : logic ? Flags{2, w, v, {}} : Flags{3, w, v, {}};
            if (!two) put(s, p[0], v, w);
            return;
        }
        if (one_of(m, {"mov", "movz"}) && p.size() >= 2) {
            if (L.M.reg(p[0]) < 0) return;
            if (p.size() == 2) { if (plain_number(p[1]) || L.M.reg(p[1]) >= 0 || p[1] == "xzr" || p[1] == "wzr") put(s, p[0], value(s, p[1], w), w); else s.r[L.M.reg(p[0])] = any(); return; }
            put(s, p[0], bent2(p, w), w);
            return;
        }
        if (m == "movk" && p.size() >= 2 && Machine::number(p[1], n)) {
            i64 by = 0;
            if (p.size() > 2) Machine::number(trim(string_view(p[2])).substr(3), by);
            put(s, p[0], op("bvor", op("bvand", value(s, p[0], w), num(~(i64(0xFFFF) << by), w)), num(n << by, w)), w);
            return;
        }
        if (one_of(m, {"lsl", "lsr", "asr"}) && p.size() == 3 && plain_number(p[2]) && Machine::number(p[2], n)) { put(s, p[0], op(m == "lsl" ? "bvshl" : m == "lsr" ? "bvlshr" : "bvashr", value(s, p[1], w), num(n, w)), w); return; }
        if (one_of(m, {"sxtw", "uxtw", "uxtb", "uxth", "sxtb", "sxth"}) && p.size() == 2) {
            const int from = m[3] == 'w' ? 32 : m[3] == 'h' ? 16 : 8, r = L.M.reg(p[1]);
            const T x = cut(r < 0 ? any() : s.r[r], from);
            put(s, p[0], cut(m[0] == 'u' ? zero(x, from) : sign(x, from), w), w);
            return;
        }
        if (one_of(m, {"ubfx", "sbfx", "ubfiz", "sbfiz"}) && p.size() == 4) {
            i64 lsb, many;
            if (Machine::number(p[2], lsb) && Machine::number(p[3], many) && lsb + many <= w && many > 0) {
                const T x = value(s, p[1], w);
                const char* back = m[0] == 'u' ? "bvlshr" : "bvashr";
                if (m[3] == 'x') put(s, p[0], op(back, op("bvshl", x, num(w - many - lsb, w)), num(w - many, w)), w);
                else put(s, p[0], op("bvshl", op(back, op("bvshl", x, num(w - many, w)), num(w - many, w)), num(lsb, w)), w);
            } else put(s, p[0], cut(any(), w), w);
            return;
        }
        if (one_of(m, {"neg", "mvn"}) && p.size() == 2) { put(s, p[0], string(m == "neg" ? "(bvneg " : "(bvnot ") + value(s, p[1], w) + ")", w); return; }
        if (m == "mul" && p.size() == 3) { put(s, p[0], op("bvmul", value(s, p[1], w), value(s, p[2], w)), w); return; }
        if ((m == "madd" || m == "msub") && p.size() == 4) { put(s, p[0], op(m == "madd" ? "bvadd" : "bvsub", value(s, p[3], w), op("bvmul", value(s, p[1], w), value(s, p[2], w))), w); return; }
        if (one_of(m, {"umull", "smull", "umaddl", "smaddl"}) && p.size() >= 3) {
            auto wide = [&](const T& x) { return m[0] == 'u' ? zero(x, 32) : sign(x, 32); };
            T v = op("bvmul", wide(value(s, p[1], 32)), wide(value(s, p[2], 32)));
            if (p.size() > 3) v = op("bvadd", v, value(s, p[3], 64));
            put(s, p[0], v, 64);
            return;
        }
        if (one_of(m, {"csel", "csinc", "csinv", "csneg"}) && p.size() == 4) {
            T b = value(s, p[2], w);
            b = m == "csinc" ? op("bvadd", b, num(1, w)) : m == "csinv" ? "(bvnot " + b + ")" : m == "csneg" ? "(bvneg " + b + ")" : b;
            put(s, p[0], "(ite " + cond(s.f, trim(p[3])) + " " + value(s, p[1], w) + " " + b + ")", w);
            return;
        }
        if (m == "cset" && p.size() == 2) { put(s, p[0], "(ite " + cond(s.f, trim(p[1])) + " " + num(1, w) + " " + num(0, w) + ")", w); return; }
        if (m == "ccmp" && p.size() == 4 && Machine::number(p[2], n)) {
            const T k = let(cond(s.f, trim(p[3])), "Bool");
            s.f = {1, w, let2(value(s, p[0], w), w), let2(value(s, p[1], w), w), k, int(n)};
            return;
        }
        if (starts(m, "ccmp") || starts(m, "ccmn") || starts(m, "fcmp")) { s.f = {}; return; }
        if (one_of(m, {"udiv", "adrp", "adr"})) { put(s, p[0], cut(any(), w), w); return; }
        u32 all = 0;
        for (auto& x : p) all |= L.M.regs(x);
        lose(s, (all & ~(1u << 31)) | (L.M.reg(p[0]) == 31 ? 1u << 31 : 0));
        if (ends(m, "s")) s.f = {};
    }
    T bent2(const std::vector<string>& p, int w) {       // movz x0, #1, lsl #16
        i64 n = 0, by = 0;
        if (Machine::number(p[1], n) && starts(trim(string_view(p[2])), "lsl") && Machine::number(trim(string_view(p[2])).substr(3), by)) return num(n << by, w);
        return cut(any(), w);
    }

    // ------------------------------------------------------------ what is asked of the heap
    // the size that a call asks for, as (over the limit?, the size)
    bool wants(const string& n, const Regs& s, T& over, T& size) {
        auto arg = [&](int k) { static const int x[] = {7, 6, 2, 1}, ms[] = {1, 2, 8, 9}; return s.r[L.R.arm ? k : L.R.win ? ms[k] : x[k]]; };
        const T most = num(heap);
        if (one_of(n, {"malloc", "valloc", "mi_malloc", "malloc_usable", "g_malloc", "xmalloc"}) || starts(n, "_Znwm") || starts(n, "_Znam") || starts(n, "_Znwy") || starts(n, "_Znay")) size = arg(0);
        else if (one_of(n, {"realloc", "reallocf", "aligned_alloc", "memalign", "strndup", "mi_realloc", "xrealloc", "g_realloc"})) size = arg(1);
        else if (n == "posix_memalign") size = arg(2);
        else if (one_of(n, {"calloc", "reallocarray", "mi_calloc", "xcalloc"})) {
            const int k = n == "reallocarray" ? 1 : 0;
            const T a = "((_ zero_extend 64) " + arg(k) + ")", b = "((_ zero_extend 64) " + arg(k + 1) + ")";
            size = op("bvmul", arg(k), arg(k + 1));
            over = op("bvugt", op("bvmul", a, b), "((_ zero_extend 64) " + most + ")");
            return true;
        } else return false;
        over = op("bvugt", size, most);
        return true;
    }
    static bool gives_back(const string& n) { return n == "free" || starts(n, "_Zd") || n == "mi_free" || n == "munmap" || n == "realloc" || n == "cfree"; }
    // what a call may change. On Windows rsi and rdi are kept, and the probe of new stack pages keeps all but r10 and r11: the size in rax is taken after it
    u32 lost(const Ins& i) const {
        if (L.R.arm) return 0x7FFFFu | 1u << 30;
        if (!L.R.win) return 0x7u | 0x3C0u | 0xC00u;
        return one_of(i.symbol, {"__chkstk", "___chkstk_ms"}) ? 0xC00u : 0x7u | 0x300u | 0xC00u;
    }

    // ------------------------------------------------------------ a function
    bool moves_sp(const Ins& i) const {
        const int SP = L.M.sp();
        if (i.ops.empty()) return false;
        if (L.R.arm) return !starts(i.mn, "st") && !starts(i.mn, "ld") && !starts(i.mn, "cmp") && !starts(i.mn, "cmn") && L.M.reg(i.ops[0]) == SP;
        return !starts(i.mn, "cmp") && !starts(i.mn, "test") && !starts(i.mn, "push") && !starts(i.mn, "pop") && L.M.reg(i.ops.back()) == SP;
    }
    void function(const Func& f) {
        const int n = int(f.ins.size()), SP = L.M.sp();
        if (!n || n > 20000) return;
        const bool computed = taking.count(f.name) > 0;
        bool any_heap = false;
        std::vector<char> grabs(size_t(n), 0);
        for (int k = 0; k < n; ++k) {
            const Ins& i = f.ins[size_t(k)];
            if (!i.symbol.empty()) { T a, b; Regs s; if (wants(i.symbol, s, a, b)) grabs[size_t(k)] = 1, any_heap = true; }
        }
        if (!computed && !any_heap) return;

        // the order: from the entry, without the edges that go back; heads: where those go to
        std::vector<int> state(size_t(n), 0), post;
        std::set<std::pair<int, int>> back;
        std::vector<std::vector<int>> nx(f.next), before(static_cast<size_t>(n));
        std::vector<char> root(size_t(n), 0), far(size_t(n), 0);       // begins with anything in the registers; jumps by a table
        for (auto& [name, at] : f.labels) if (at && at < n && L.R.in_pads.count(name)) root[size_t(at)] = 1;      // where exceptions land
        for (int k = 0; k < n; ++k) {
            const Ins& i = f.ins[size_t(k)];
            if (Reader::call(i, L.R.arm) && L.over(i.symbol)) nx[size_t(k)].clear();
            else if (Reader::jump(i, L.R.arm) && i.target < 0) far[size_t(k)] = 1;
            for (int t : nx[size_t(k)]) before[size_t(t)].push_back(k);
        }
        auto next = [&](int k) -> const std::vector<int>& { return nx[size_t(k)]; };
        for (int at = 0; at < n; ++at) {                 // what is not reached from the entry is not taken for dead
            if (state[size_t(at)]) continue;
            if (at) root[size_t(at)] = 1;
            std::vector<std::pair<int, size_t>> work{{at, 0}};
            state[size_t(at)] = 1;
            while (!work.empty()) {
                const int k = work.back().first;
                const auto& to = next(k);
                if (work.back().second < to.size()) {
                    const int t = to[work.back().second++], from = k;
                    if (state[size_t(t)] == 1) back.insert({from, t});
                    else if (!state[size_t(t)]) state[size_t(t)] = 1, work.push_back({t, 0});
                    continue;
                }
                state[size_t(k)] = 2, post.push_back(k), work.pop_back();
            }
        }
        std::reverse(post.begin(), post.end());
        // what is in a loop with a head: all that it reaches and that reaches it
        std::map<int, std::vector<char>> loop;
        for (auto& [u, h] : back) {
            if (loop.count(h)) continue;
            std::vector<char> down(size_t(n), 0), up(size_t(n), 0);
            auto walk = [&](std::vector<char>& got, bool fwd) { std::vector<int> todo{h}; got[size_t(h)] = 1; while (!todo.empty()) { int k = todo.back(); todo.pop_back(); const auto& to = fwd ? next(k) : before[size_t(k)]; for (int t : to) if (!got[size_t(t)] && (fwd || state[size_t(t)])) got[size_t(t)] = 1, todo.push_back(t); } };
            walk(down, true), walk(up, false);
            for (int k = 0; k < n; ++k) down[size_t(k)] = down[size_t(k)] && up[size_t(k)];
            loop[h] = std::move(down);
        }
        auto in_loop = [&](int k) { for (auto& [h, b] : loop) if (b[size_t(k)]) return true; return false; };
        // the small loops that touch new stack page by page: only where they end matters
        std::vector<char> probe(size_t(n), 0);
        for (auto& [u, h] : back) {
            if (u < h || u >= h + 9) continue;
            bool sub = false;
            for (int k = h; k <= u; ++k) sub |= starts(f.ins[size_t(k)].mn, "sub") && moves_sp(f.ins[size_t(k)]);
            if (sub) for (int k = h; k <= u; ++k) probe[size_t(k)] = 1;
        }

        std::map<int, bool> frees;                       // loops that give memory back
        for (auto& [h, b] : loop) for (int k = 0; k < n; ++k) if (b[size_t(k)] && gives_back(f.ins[size_t(k)].symbol)) frees[h] = true;

        const bool twice = computed && !loop.empty();
        const size_t first_goal = goals.size();
        for (int round = 0; round < (twice ? 2 : 1); ++round) {      // 0: the stack pointer comes back to the same place in each round of a loop, which is asked as well. 1: nothing is known of it
            const string mark = text;
            text += "(push)\n";
            std::vector<Regs> in(static_cast<size_t>(n));
            std::vector<T> reach(static_cast<size_t>(n));
            struct Edge { T c; Regs s; };
            std::map<int, std::vector<Edge>> edges;
            std::map<int, T> sp_of;
            Regs s0;
            for (auto& r : s0.r) r = any();
            const T top = s0.r[SP];
            size_t g = first_goal;
            auto ask = [&](int id, const T& what, const T& show) { text += "(push)\n(assert " + what + ")\n(echo \"@" + std::to_string(id) + "\")\n(check-sat)\n(get-value (" + show + "))\n(pop)\n"; };
            for (int k : post) {
                Regs s;
                auto& e = edges[k];
                if (root[size_t(k)]) {                   // the stack pointer is one that was asked about where it was set
                    Edge x;
                    for (auto& q : x.s.r) q = any();
                    x.c = let(op("and", any("Bool"), "(not " + op("bvugt", op("bvsub", top, x.s.r[SP]), num(stack)) + ")"), "Bool");
                    e.push_back(x);
                }
                T r = k == 0 ? T("true") : T("false");
                if (k == 0 && e.empty()) s = s0;
                else {
                    if (e.size() == 1 && k) s = e[0].s, r = e[0].c;
                    else {
                        T o = k == 0 ? "true" : "(or";
                        if (k) { for (auto& x : e) o += " " + x.c; o += ")"; }
                        r = e.empty() ? r : let(o, "Bool");
                        for (int q = 0; q < 32; ++q) {
                            T v = k == 0 ? s0.r[q] : e.back().s.r[q];
                            for (size_t x = k == 0 ? e.size() : e.size() - 1; x-- > 0;) if (e[x].s.r[q] != v) v = "(ite " + e[x].c + " " + e[x].s.r[q] + " " + v + ")";
                            s.r[q] = let(v);
                        }
                        s.f = {};
                    }
                }
                if (auto it = loop.find(k); it != loop.end()) {      // the next rounds: what the loop writes may be anything
                    u32 w = 0;
                    for (int q = 0; q < n; ++q) if (it->second[size_t(q)]) w |= writes(f.ins[size_t(q)]);
                    const T sp = s.r[SP];
                    lose(s, w);
                    s.f = {};
                    if (round == 0 && computed && !probe[size_t(k)]) s.r[SP] = sp;
                    sp_of[k] = s.r[SP];
                }
                reach[size_t(k)] = r;
                const Ins& i = f.ins[size_t(k)];
                const bool call = Reader::call(i, L.R.arm), tail = !call && !i.symbol.empty() && i.target < 0;
                T there = r;                             // jbe malloc: a jump out that is taken only now and then
                if (tail && Reader::cond(i, L.R.arm)) there = let(op("and", r, branch(s, i)), "Bool");
                auto goal = [&](bool h, const T& bad, const T& show, const string& what) {
                    if (round == 0) goals.push_back({&f, k, h, int(goals.size()), what});
                    ask(goals[g].id * 4 + round, op("and", there, bad), show);
                    ++g;
                };
                T bad, size;
                if (computed && (call || tail) && !probe[size_t(k)]) goal(false, op("bvugt", op("bvsub", top, s.r[SP]), num(stack)), op("bvsub", top, s.r[SP]), "stack");
                if (grabs[size_t(k)] && wants(i.symbol, s, bad, size)) goal(true, bad, size, i.symbol);
                if (call && piece_names.count(i.symbol)) lose(s, ~0u), s.f = {};
                else if (call) lose(s, lost(i)), s.f = {};
                else if (L.R.arm) a64(s, i);
                else x86(s, i);
                if (computed && moves_sp(i) && !probe[size_t(k)]) goal(false, op("bvugt", op("bvsub", top, s.r[SP]), num(stack)), op("bvsub", top, s.r[SP]), "stack");
                const auto& to = next(k);
                T c;
                if (to.size() > 1 && Reader::cond(i, L.R.arm)) c = let(branch(s, i), "Bool");
                for (int t : to) {
                    T way = far[size_t(k)] ? let(op("and", r, any("Bool")), "Bool") : r;
                    if (!c.empty() && !(i.target == k + 1)) way = let(op("and", r, t == i.target ? c : "(not " + c + ")"), "Bool");
                    if (back.count({k, t})) {
                        if (round == 0 && computed && !probe[size_t(t)] && sp_of[t] != s.r[SP]) ask(int(first_goal) * 4 + 2, op("and", way, "(not " + op("=", s.r[SP], sp_of[t]) + ")"), s.r[SP]);
                        continue;
                    }
                    edges[t].push_back({way, s});
                }
                e.clear();
            }
            text += "(pop)\n";
            if (goals.size() == first_goal) { text = mark; return; }
        }
        for (size_t q = first_goal; q < goals.size(); ++q) {
            loops_[int(q)] = int(first_goal);
            two_[int(q)] = twice;
            Goal& x = goals[q];
            if (x.heap && in_loop(x.k)) { bool ok = true; for (auto& [h, b] : loop) if (b[size_t(x.k)] && !frees.count(h)) ok = false; if (!ok) again_.insert(int(q)); }
        }
    }
    std::set<string> taking;                             // functions that take stack of a computed size
    std::map<int, int> loops_;
    std::map<int, bool> two_;
    std::set<int> again_;

    u32 writes(const Ins& i) {                           // the registers that an instruction may change
        if (Reader::call(i, L.R.arm)) return piece_names.count(i.symbol) ? ~0u : lost(i) | (!L.R.win && one_of(i.symbol, {"__chkstk", "___chkstk_ms"}) ? 1u << 4 : 0);
        Regs a;
        for (int r = 0; r < 32; ++r) a.r[r] = "r" + std::to_string(r);
        Regs b = a;
        string keep;
        std::swap(keep, text);
        const int was = fresh_;
        if (L.R.arm) a64(b, i); else x86(b, i);
        fresh_ = was;
        std::swap(keep, text);
        u32 m = 0;
        for (int r = 0; r < 32; ++r) if (a.r[r] != b.r[r]) m |= 1u << r;
        return m;
    }
    T branch(Regs& s, const Ins& i) {
        const string& m = i.mn;
        if (!L.R.arm) return starts(m, "j") && !has(m, "cxz") ? cond(s.f, string_view(m).substr(1)) : any("Bool");
        if (starts(m, "cb") && !i.ops.empty()) { const int w = width(i.ops[0]); T z = op("=", value(s, i.ops[0], w), num(0, w)); return m == "cbz" ? z : "(not " + z + ")"; }
        if (starts(m, "tb") && i.ops.size() > 1) {
            i64 n;
            const int r = L.M.reg(i.ops[0]);
            if (r < 0 || !Machine::number(i.ops[1], n) || n < 0 || n > 63) return any("Bool");
            T z = "(= ((_ extract " + std::to_string(n) + " " + std::to_string(n) + ") " + s.r[r] + ") #b0)";
            return m == "tbz" ? z : "(not " + z + ")";
        }
        return cond(s.f, string_view(m).substr(starts(m, "b.") ? 2 : starts(m, "bc.") ? 3 : 1));
    }

    std::deque<Func> whole;
    std::set<string> piece_names;
    const Func& join(const Func& f, const Func& p) {
        whole.push_back(f);
        Func& g = whole.back();
        const int n = int(f.ins.size());
        g.ins.insert(g.ins.end(), p.ins.begin(), p.ins.end());
        for (auto& [name, at] : p.labels) g.labels[name] = at + n;
        for (auto x : p.next) { for (int& t : x) t += n; g.next.push_back(x); }
        for (size_t k = 0; k < g.ins.size(); ++k) {
            Ins& i = g.ins[k];
            if (int(k) >= n && i.target >= 0) i.target += n;
            if (i.target >= 0 || i.symbol.empty() || Reader::call(i, L.R.arm)) continue;
            if (auto it = g.labels.find(i.symbol); it != g.labels.end() && size_t(it->second) < g.ins.size()) i.target = it->second, i.symbol.clear(), g.next[k].insert(g.next[k].begin(), i.target);
        }
        return g;
    }

    // ------------------------------------------------------------ all of it
    static string comma(unsigned long long v) { string s = std::to_string(v); for (int k = int(s.size()) - 3; k > 0; k -= 3) s.insert(size_t(k), ","); return s; }
    void run() {
        text = "(set-logic QF_BV)\n";
        for (auto& x : L.found) if (x.rule == "dynamic" || x.rule == "grows") taking.insert(x.function);
        std::map<string, const Func*> pieces;            // .cold: what gcc puts elsewhere is joined to its function again
        std::set<const Func*> joined;
        for (auto& f : L.R.funcs) if (f.piece) { piece_names.insert(f.name); for (auto& x : f.labels) pieces[x.first] = &f; }
        for (auto& f : L.R.funcs) {
            if (f.piece) continue;
            const Func* g = &f;
            for (int more = 1; more-- > 0;) {
                const Func* p = nullptr;
                for (auto& i : g->ins) if (i.target < 0 && !i.symbol.empty() && !Reader::call(i, L.R.arm)) if (auto it = pieces.find(i.symbol); it != pieces.end() && !g->labels.count(i.symbol)) { p = it->second; break; }
                if (p && g->ins.size() + p->ins.size() < 20000) g = &join(*g, *p), joined.insert(p), more = 1;
            }
            function(*g);
        }
        for (auto& f : L.R.funcs) if (f.piece && !joined.count(&f)) function(f);
        std::set<const Func*> deep;                      // recursion
        for (auto& x : L.found) if (x.rule == "self") if (auto it = L.by.find(x.function); it != L.by.end()) deep.insert(it->second);
        for (const Func* f : deep) ++asked, L.add("unproved", Level::Look, *f, 0, "cannot prove that its stack is bounded: it can reach itself, and how often depends on the data");
        if (goals.empty()) return;
#ifdef _WIN32
        const char* t = std::getenv("TEMP");             // and cmd.exe knows "..", not '..'
        if (!t || !*t) t = std::getenv("TMP");
        const char* const here = ".", * const mode = "wb", quote = '"';
#else
        const char* t = std::getenv("TMPDIR");
        const char* const here = "/tmp", * const mode = "wbx", quote = '\'';
#endif
        string file = string(t && *t ? t : here) + "/krampus_" + std::to_string(reinterpret_cast<std::uintptr_t>(this) ^ std::uintptr_t(std::rand())) + "_" + std::to_string(text.size()) + ".smt2";
        FILE* o = std::fopen(file.c_str(), mode);
        if (!o) { trouble = "cannot write " + file; return; }
        std::fwrite(text.data(), 1, text.size(), o);
        std::fclose(o);
        string out;
        if (FILE* q = popen((solver + " " + quote + file + quote + " 2>&1").c_str(), "r")) {
            char b[4096];
            for (size_t k; (k = std::fread(b, 1, sizeof b, q)) > 0;) out.append(b, k);
            pclose(q);
        }
        if (std::getenv("KRAMPUS_KEEP")) std::fprintf(stderr, "krampus: %s\n", file.c_str()); else std::remove(file.c_str());
        std::map<int, bool> open;                        // question: may it be true?
        std::map<int, string> shown_;
        for (size_t a = out.find('@'); a != string::npos; a = out.find('@', a + 1)) {
            const int id = std::atoi(out.c_str() + a + 1);
            size_t l = out.find('\n', a);
            if (l == string::npos) break;
            const string_view w = string_view(out).substr(l + 1, 7);
            const bool no = starts(w, "unsat"), yes = starts(w, "sat"), dunno = starts(w, "unknown") || starts(w, "timeout");
            if (!no && !yes && !dunno) continue;
            open[id] = (open.count(id) && open[id]) || !no;
            if (yes) if (size_t h = out.find("#x", l); h != string::npos && h < out.find('@', l)) shown_[id] = out.substr(h + 2, 16);
        }
        if (open.empty()) { trouble = "the solver gave no answer (" + solver + "): is z3 installed? " + out.substr(0, 200); return; }
        std::map<std::pair<const Func*, bool>, std::pair<int, const Goal*>> said;
        for (auto& x : goals) {
            const int base = loops_[x.id] * 4 + 2;
            const bool steady = !open.count(base) || !open[base];
            const int id = x.id * 4 + (two_[x.id] && !steady ? 1 : 0);
            const bool bad = !open.count(id) || open[id];      // no answer is no proof
            if (x.heap) {
                ++asked;
                if (!bad && !again_.count(x.id)) { ++proved; continue; }
                string t = "cannot prove that `" + x.what + "` is bounded: ";
                if (bad) { t += "nothing here keeps the size at " + comma((unsigned long long)heap) + " bytes or less"; if (shown_.count(id)) t += "; it could be " + comma(std::strtoull(shown_[id].c_str(), nullptr, 16)); }
                else t += "each is small enough, but it is in a loop that frees nothing";
                L.add("unproved", Level::Look, *x.f, x.k, t);
                continue;
            }
            auto& y = said[{x.f, false}];
            if (bad && (!y.second || (!moves_sp(y.second->f->ins[size_t(y.second->k)]) && moves_sp(x.f->ins[size_t(x.k)])))) y = {id, &x}; else if (!y.second && !bad) y.first = -1;
        }
        for (auto& [k, y] : said) {
            ++asked;
            if (!y.second) { ++proved; continue; }
            string t = "cannot prove that its stack is bounded: nothing here keeps it at " + comma((unsigned long long)stack) + " bytes or less";
            if (shown_.count(y.first)) {
                const unsigned long long v = std::strtoull(shown_[y.first].c_str(), nullptr, 16);
                t += v >> 63 ? "; a size below zero moves the stack pointer up instead, out of its frame (by " + comma(0 - v) + ")" : "; it could be " + comma(v);
            }
            L.add("unproved", Level::Look, *k.first, y.second->k, t);
        }
    }
};

}
