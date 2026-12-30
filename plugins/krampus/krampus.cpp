// SPDX-License-Identifier: LGPL-2.1-or-later
// KRAMPUS (https://github.com/chadbrewbaker/krampus, MIT) as a plugin of rcc.
// Its checks come from two sides, as warnings at the lines of the source:
//
//   - the code that rcc made of each file, or a .s file as it is: the rules
//     for assembly of its asm.hpp;
//   - the source, as rcc parsed it: those of its safe.cpp, the plugin for
//     FTLC, on what plugin.h says of each function. Calls without a limit,
//     results that are dropped, large arguments by value, recursion.
//
// What both sides see is said once, at the line that the source gives.
// --prove adds the prover (prove.hpp): z3 is asked whether the stack and
// each malloc of a function are bounded, and where that cannot be proved
// there is a warning.
//
//     rcc --prove -O2 -g main.c -o main
//
// The prover follows registers, not memory: at -O0 every value is read back
// from the stack, so a check of the size in the source is not seen. So
// --prove on a C file needs -O2 or higher, and is an error without.
// The KRAMPUS_SOLVER, KRAMPUS_STACK and KRAMPUS_HEAP of prove.hpp work too.
#include <algorithm>
#include <map>
#include <set>
#include "asm.hpp"
#include "prove.hpp"
#include "plugin.h"

namespace {

// Each check has a switch: -Wkrampus-ID turns it on, -Wno-krampus-ID off.
// The ids are those of KRAMPUS's rules.inc, and byvalue of its safe.cpp.
struct Check {
    const char *id;
    int state; // 0: as --krampus and --prove say, 1: on, -1: off
};
Check checks[] = {{"balance"}, {"grows"}, {"below"}, {"gets"}, {"dynamic"}, {"frame"}, {"recursion"}, {"data"}, {"copy"}, {"alloc"}, {"ignored"}, {"passed"}, {"unseen"}, {"kernel"}, {"byvalue"}, {"unproved"}};
constexpr long large = 16384; // bytes by value, as in safe.cpp

int mode = 0; // 1: --krampus, 2: --krampus=all
bool prove = false;
long long stack_bytes = 0, heap_bytes = 0;

Check *check_of(std::string_view id) {
    for (Check &c : checks)
        if (id == c.id) return &c;
    return nullptr;
}
// usual: what is usual in C, and only said when asked for.
bool shown(std::string_view id, bool usual) {
    const Check *c = check_of(id);
    if (!c) return false;
    if (c->state) return c->state > 0;
    if (id == "unproved") return prove;
    return mode == 2 || (mode == 1 && !usual);
}

bool option(const char *arg) {
    const std::string_view a = arg;
    if (a == "--krampus") return mode = std::max(mode, 1);
    if (a == "--krampus=all") return mode = 2;
    if (a == "--prove") return mode = std::max(mode, 1), prove = true;
    const bool off = santa::starts(a, "-Wno-krampus-");
    if (off || santa::starts(a, "-Wkrampus-")) {
        if (Check *c = check_of(a.substr(off ? 13 : 10))) c->state = off ? -1 : 1;
        else
            rcc_plugin_error(nullptr, 0, (std::string(a) + ": KRAMPUS has no such check, see --help").c_str());
        return true;
    }
    const bool stack = santa::starts(a, "--prove-stack="), heap = santa::starts(a, "--prove-heap=");
    if (!stack && !heap) return false;
    const long long v = std::strtoll(arg + a.find('=') + 1, nullptr, 0);
    if (v <= 0) rcc_plugin_error(nullptr, 0, (std::string(a.substr(0, a.find('='))) + "=BYTES: how many bytes?").c_str());
    else
        (stack ? stack_bytes : heap_bytes) = v;
    return mode = std::max(mode, 1), prove = true;
}

// The findings of one file. What the source says comes first; the code says
// the same thing again, and that is left out.
struct Out {
    const RccPluginCode *c;
    std::set<std::string> said; // file:line:check:call
    std::map<std::string, int> told; // check:function:call -> how often, for code without the lines of -g
    std::set<std::string> dynamic; // the functions with alloca or `T a[n]` in the source
    std::set<std::string> handed; // function:call, where the source takes the result

    // A result is lost in the source (ignored), and the same call is a jump in the code (passed).
    static std::string kind(std::string_view id) { return std::string(id == "passed" ? "ignored" : id); }
    static std::string place(std::string_view id, const std::string &file, int line, const std::string &call) { return file + ":" + std::to_string(line) + ":" + kind(id) + ":" + call; }
    static std::string in(std::string_view id, const std::string &function, const std::string &call) { return kind(id) + ":" + function + ":" + call; }
    static std::string words(const santa::Finding &x, const char *fix = nullptr) {
        std::string t = santa::title(x) + ". " + santa::plain_text(santa::sentence(x.text));
        if (const std::string w = santa::why(x); !w.empty()) t += " " + w;
        if (!fix) fix = santa::rule_of(x.rule).fix;
        return *fix ? t + " Fix: " + fix + "." : t;
    }
    static void say(const char *id, const std::string &file, int line, const std::string &t) {
        if (std::string_view(id) == "kernel") rcc_plugin_note(file.c_str(), line, t.c_str());
        else
            rcc_plugin_warning(file.c_str(), line, id, t.c_str());
    }

    // What the source says. quiet: nothing to warn of, but the code shows the same and must not either: `(void)fclose(f);`
    void source(const char *id, const RccPluginFunc &f, const char *file, int line, const std::string &call, const std::string &text, const char *fix = nullptr, bool quiet = false) {
        const std::string key = id == std::string_view("dynamic") ? std::string() : call; // the code takes stack in one place, by whatever
        if (!said.insert(place(id, file, line, key)).second) return;
        ++told[in(id, f.name, key)];
        if (key.empty() && id == std::string_view("dynamic")) dynamic.insert(f.name);
        if (quiet || !shown(id, false)) return;
        const santa::Finding x{id, santa::Level::Look, call, f.name, 0, text, file, unsigned(line)};
        say(id, file, line, id == std::string_view("byvalue") ? "large argument by value in " + santa::shown(f.name) + ". " + santa::plain_text(santa::sentence(text)) + " Fix: " + fix + "." : words(x, fix));
    }

    // What the code says.
    void code(const santa::Finding &x, std::string_view text) {
        const std::string rule = x.rule == "self" ? "recursion" : x.rule == "data-reads" ? "data"
                                                                                         : x.rule;
        // `return fclose(f);`: the code cannot know that the function returns it, the source does. The caller has it: usual.
        const bool usual = x.level == santa::Level::Usual || (rule == "passed" && handed.count(x.function + ":" + x.call));
        if (!shown(rule, usual)) return;
        const std::string file = x.line ? x.file : c->source;
        const int line = x.line ? int(x.line) : c->is_source ? 1 + int(std::count(text.begin(), text.begin() + std::min<size_t>(x.at, text.size()), '\n'))
                                                             : 0;
        const std::string call = rule == "dynamic" ? std::string() : x.call;
        // rcc takes the stack of alloca a page at a time, and touches each: that loop ends, and `dynamic` says the rest.
        if (rule == "grows" && dynamic.count(x.function) && santa::has(x.text, " 4096 bytes")) return;
        if (!said.insert(place(rule, file, line, call)).second) return;
        if (!c->lines)
            if (const auto it = told.find(in(rule, x.function, call)); it != told.end() && it->second > 0) {
                --it->second;
                return;
            }
        say(check_of(rule)->id, file, line, words(x));
    }
};

// Tarjan: the functions that can reach themselves, by the calls in the source.
struct Cycles {
    const std::map<std::string_view, const RccPluginFunc *> &by;
    std::map<const RccPluginFunc *, int> num, low;
    std::set<const RccPluginFunc *> on;
    std::vector<const RccPluginFunc *> stack;
    std::vector<std::vector<const RccPluginFunc *>> found;
    void visit(const RccPluginFunc *d) {
        const int k = int(num.size()) + 1;
        num[d] = low[d] = k;
        stack.push_back(d), on.insert(d);
        bool self = false;
        for (size_t i = 0; i < d->ncalls; ++i) {
            const auto it = d->calls[i].name ? by.find(d->calls[i].name) : by.end();
            if (it == by.end()) continue;
            const RccPluginFunc *t = it->second;
            self |= t == d;
            if (!num.count(t)) visit(t), low[d] = std::min(low[d], low[t]);
            else if (on.count(t))
                low[d] = std::min(low[d], num[t]);
        }
        if (low[d] != k) return;
        std::vector<const RccPluginFunc *> g;
        for (;;) {
            const RccPluginFunc *t = stack.back();
            stack.pop_back(), on.erase(t);
            g.push_back(t);
            if (t == d) break;
        }
        if (g.size() > 1 || self) found.push_back(std::move(g));
    }
};

// The checks of safe.cpp, on what rcc parsed.
void source(const RccPluginCode *c, Out &out) {
    std::map<std::string_view, const RccPluginFunc *> by; // the functions with a body here
    for (size_t k = 0; k < c->nfuncs; ++k) by[c->funcs[k].name] = &c->funcs[k];
    Cycles cycles{by};
    const char *const dynamic = "takes stack of a size that is computed while it runs";
    for (size_t k = 0; k < c->nfuncs; ++k) {
        const RccPluginFunc &f = c->funcs[k];
        if (f.vla_line) out.source("dynamic", f, f.file, f.vla_line, "", dynamic);
        for (size_t i = 0; i < f.ncalls; ++i) {
            const RccPluginCall &s = f.calls[i];
            if (!s.name) continue;
            std::string n = s.name;
            if (santa::starts(n, "__builtin_")) n.erase(0, 10);
            if (n == "gets") out.source("gets", f, s.file, s.line, n, "calls gets, which has no limit");
            else if (n == "alloca")
                out.source("dynamic", f, s.file, s.line, n, dynamic);
            else if (santa::Lint::copies(n))
                out.source("copy", f, s.file, s.line, n, "`" + n + "` does not know how large the target is" + (s.dest_size ? " (here " + std::to_string(s.dest_size) + " bytes)" : ""));
            if (!santa::Lint::fails(n) || by.count(s.name)) continue;
            if (s.result == RCC_RESULT_USED) out.handed.insert(std::string(f.name) + ":" + n);
            else
                out.source("ignored", f, s.file, s.line, n, "nobody looks at the result of `" + n + "`", "check the result, or write (void) before it if that is on purpose", s.result == RCC_RESULT_VOID);
        }
        for (size_t i = 0; i < f.nparams; ++i)
            if (f.params[i].size > large)
                out.source("byvalue", f, f.file, f.line, f.params[i].name ? f.params[i].name : "", "the argument " + std::string(f.params[i].name ? f.params[i].name : "") + " puts " + std::to_string(f.params[i].size) + " bytes on the stack at each call", "pass a pointer");
        if (!cycles.num.count(&f)) cycles.visit(&f);
    }
    for (const auto &g : cycles.found) {
        const RccPluginFunc &d = *g.back();
        std::string t = "can reach itself";
        const size_t others = g.size() - 1, named = std::min<size_t>(others, 4);
        for (size_t k = 0; k < named; ++k) t += std::string(k ? ", `" : " by `") + g[g.size() - 2 - k]->name + "`";
        if (others > named) t += " and " + std::to_string(others - named) + " more";
        out.source("recursion", d, d.file, d.line, "", t + ": how deep it goes depends on the data");
        for (size_t k = 0; k + 1 < g.size(); ++k) out.source("recursion", *g[k], g[k]->file, g[k]->line, "", "", nullptr, true); // the others of it: said with `d`
    }
}

void code(const RccPluginCode *c) try {
    const bool proving = shown("unproved", false);
    if (proving && c->opt >= 0 && c->opt < 2)
        return rcc_plugin_error(c->source, 0, "--prove needs -O2 or higher: below that the code reads its values back from the stack, where the prover cannot follow them");
    if (!mode && std::none_of(std::begin(checks), std::end(checks), [](const Check &k) { return k.state > 0; })) return; // only -Wno-krampus-..
    Out out{c};
    source(c, out);
    const std::string_view text(c->text, c->len);
    santa::Reader r;
    r.read(text);
#ifdef _WIN32
    r.win = !r.arm; // rcc for Windows: its calling convention, which the listing does not say
#endif
    for (const std::string &p : r.problems) rcc_plugin_note(c->source, 0, ("not followed: " + p).c_str());
    santa::Lint l(r);
    l.run();
    int proved = 0, asked = 0;
    if (proving) {
        santa::Prove p(l);
        if (stack_bytes) p.stack = stack_bytes;
        if (heap_bytes) p.heap = heap_bytes;
        p.run();
        if (!p.trouble.empty()) return rcc_plugin_error(c->source, 0, ("--prove: " + p.trouble).c_str());
        proved = p.proved, asked = p.asked;
    }
    for (const santa::Finding &x : l.found) out.code(x, text);
    if (proving) rcc_plugin_note(c->source, 0, (std::to_string(proved) + " of " + std::to_string(asked) + " uses of memory proved bounded").c_str());
} catch (const std::exception &e) {
    rcc_plugin_error(c->source, 0, e.what());
}

} // namespace

RCC_PLUGIN = {
    .name = "krampus",
    .about = "memory checks on the source and the code of each file; --prove: bounds by z3",
    .help = "--krampus           KRAMPUS: warn of memory trouble in the source and the code of each file\n"
            "--krampus=all       --krampus, and what is usual in C: loops that end by the data, allocation in a loop, results left to the caller\n"
            "--prove             --krampus, and warn where z3 cannot prove that stack and heap are bounded; needs -O2 or higher\n"
            "--prove-stack=BYTES --prove with that bound for the stack of a function (default 262144)\n"
            "--prove-heap=BYTES  --prove with that bound for one allocation (default 16777216)\n"
            "-Wkrampus-CHECK     one check of KRAMPUS, also without --krampus; -Wno-krampus-CHECK turns it off. CHECK is one of:\n"
            "                    balance grows below gets dynamic frame recursion data copy alloc ignored passed unseen kernel byvalue unproved\n",
    .option = option,
    .code = code,
};
