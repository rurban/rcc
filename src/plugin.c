// SPDX-License-Identifier: LGPL-2.1-or-later
// Plugins (plugin.h): loading them, their options and diagnostics, and the
// code of an object file as GNU as text for them.
#include "rcc.h"
#include "plugin.h"
#include "xalloc.h"
#include <ctype.h>
#include <stdarg.h>
#include <dirent.h>
#include <unistd.h>
#ifdef _WIN32
#include <windows.h>
#define popen _popen
#define pclose _pclose
#else
#include <dlfcn.h>
#endif

#define PLUGIN_PREFIX "rcc_plugin_"
#define PLUGIN_EXT RCC_PLUGIN_EXT

const char *rcc_plugins_dir = "lib";

typedef struct {
    const RccPlugin *p;
    char *path;
    bool on; // it took an option
} Loaded;

static Loaded *plugins;
static size_t nplugins;
static bool all_loaded; // all of rcc_plugins_dir
static const RccPlugin *cur; // the one that is running

//
// Diagnostics
//

// flag: "-W" or "-Werror=", for the [-WNAME-check] of a warning; or NULL.
static void say(const char *file, int line, const char *level, const char *text, const char *flag, const char *check) {
    if (file && line > 0)
        fprintf(stderr, "%s:%d: ", file, line);
    else
        fprintf(stderr, "%s: ", file ? file : "rcc");
    fprintf(stderr, "%s %s", level, text);
    if (flag && cur && check)
        fprintf(stderr, " [%s%s-%s]", flag, cur->name, check);
    else if (flag && cur)
        fprintf(stderr, " [%splugin-%s]", flag, cur->name);
    fputc('\n', stderr);
}

static void failed(const char *file, int line, const char *text, const char *flag, const char *check) {
    say(file, line, "\033[1;31merror:\033[0m", text, flag, check);
    error_count++;
    if (opt_Wfatal_errors || (opt_fmax_errors && error_count >= opt_fmax_errors)) exit(1);
}

static void host_error(const char *file, int line, const char *text) {
    failed(file, line, text, NULL, NULL);
}

static void host_warning(const char *file, int line, const char *check, const char *text) {
    if (opt_Werror)
        failed(file, line, text, "-Werror=", check);
    else
        say(file, line, "warning:", text, "-W", check);
}

static void host_note(const char *file, int line, const char *text) {
    say(file, line, "note:", text, NULL, NULL);
}

//
// Loading
//

static const RccPluginHost host = {host_warning, host_error, host_note};

// A shared object: dlopen, and LoadLibrary on Windows.
#ifdef _WIN32
typedef HMODULE Lib;

// With its full path: LoadLibrary looks for a name without a directory in
// the system, wants '\', and finds the DLLs that the plugin needs next to
// the plugin only so.
static Lib lib_open(const char *path) {
    char full[MAX_PATH];
    DWORD n = GetFullPathNameA(path, sizeof full, full, NULL);
    if (!n || n >= sizeof full) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return NULL;
    }
    return LoadLibraryExA(full, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
}

static void *lib_sym(Lib lib, const char *name) {
    return (void *)GetProcAddress(lib, name);
}

static void lib_close(Lib lib) {
    FreeLibrary(lib);
}

static const char *lib_error(void) {
    static char text[256];
    DWORD code = GetLastError();
    DWORD n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code, 0, text, sizeof text, NULL);
    while (n && (text[n - 1] == '\n' || text[n - 1] == '\r' || text[n - 1] == ' ' || text[n - 1] == '.')) text[--n] = '\0';
    if (!n) snprintf(text, sizeof text, "error %lu", (unsigned long)code);
    return text;
}

static bool has_dir(const char *name) {
    return strchr(name, '/') || strchr(name, '\\');
}
#else
typedef void *Lib;

static Lib lib_open(const char *path) {
    return dlopen(path, RTLD_NOW | RTLD_LOCAL);
}

static void *lib_sym(Lib lib, const char *name) {
    return dlsym(lib, name);
}

static void lib_close(Lib lib) {
    dlclose(lib);
}

static const char *lib_error(void) {
    return dlerror();
}

static bool has_dir(const char *name) {
    return strchr(name, '/') != NULL;
}
#endif

// Loads the plugin in the file `path`, if it is not loaded yet.
static bool load_file(const char *path) {
    for (size_t k = 0; k < nplugins; k++)
        if (!strcmp(plugins[k].path, path)) return true;
    Lib h = lib_open(path);
    if (!h) {
        fprintf(stderr, "rcc: error: cannot load the plugin %s: %s\n", path, lib_error());
        return false;
    }
    const int *abi = lib_sym(h, "rcc_plugin_abi");
    const RccPlugin *p = lib_sym(h, "rcc_plugin");
    const RccPluginHost **its_host = lib_sym(h, "rcc_plugin_host");
    if (!abi || !p || !its_host || !p->name) {
        fprintf(stderr, "rcc: error: %s is not a plugin of rcc\n", path);
    } else if (*abi != RCC_PLUGIN_ABI) {
        fprintf(stderr, "rcc: error: the plugin %s was built for another rcc (its interface is %d, this one is %d): build it again\n", path, *abi, RCC_PLUGIN_ABI);
    } else {
        // The same file by another name: -fplugin=./lib/.. and the directory.
        for (size_t k = 0; k < nplugins; k++)
            if (plugins[k].p == p) return true;
        *its_host = &host;
        plugins = xrealloc(plugins, (nplugins + 1) * sizeof *plugins);
        plugins[nplugins++] = (Loaded){p, xstrdup(path), false};
        return true;
    }
    lib_close(h);
    return false;
}

// rcc's library directory; and lib/ if that is not there, as for the other
// files of it (main.c): the rcc of a build tree that was moved, or built
// with the paths of another shell (MSYS2).
static const char *plugins_dir(void) {
    return access(rcc_plugins_dir, R_OK) && !access("lib", R_OK) ? "lib" : rcc_plugins_dir;
}

// The file of the plugin `name` in rcc's library directory.
static char *file_of(const char *name, size_t len) {
    return format("%s/" PLUGIN_PREFIX "%.*s" PLUGIN_EXT, plugins_dir(), (int)len, name);
}

// Loads all the plugins of rcc's library directory. One that cannot be
// loaded is an error, said once.
static bool load_all(void) {
    if (all_loaded) return true;
    all_loaded = true;
    const char *dir = plugins_dir();
    DIR *d = opendir(dir);
    if (!d) return true;
    bool ok = true;
    size_t pre = strlen(PLUGIN_PREFIX), ext = strlen(PLUGIN_EXT);
    for (struct dirent *e; (e = readdir(d));) {
        size_t len = strlen(e->d_name);
        if (len <= pre + ext || strncmp(e->d_name, PLUGIN_PREFIX, pre) || strcmp(e->d_name + len - ext, PLUGIN_EXT)) continue;
        ok &= load_file(format("%s/%s", dir, e->d_name));
    }
    closedir(d);
    return ok;
}

// A name with a directory or with the extension of a plugin is a file. One
// without a directory gets "./": else it is looked for in the system.
bool rcc_plugins_load(const char *name) {
    size_t len = strlen(name), ext = strlen(PLUGIN_EXT);
    if (has_dir(name)) return load_file(name);
    if (len > ext && !strcmp(name + len - ext, PLUGIN_EXT)) return load_file(format("./%s", name));
    return load_file(file_of(name, len));
}

// -Wkrampus-copy, -Wno-krampus-copy, -Werror=krampus-copy: "krampus". There
// are many -W options that rcc does not know, and one look for a file is
// all that each may cost.
static void load_named_in(const char *arg) {
    const char *name = arg + (!strncmp(arg, "-Wno-", 5) ? 5 : !strncmp(arg, "-Werror=", 8) ? 8
                                                                                           : 2);
    size_t len = 0;
    while (isalnum((unsigned char)name[len]) || name[len] == '_') len++;
    if (!len || name[len] != '-') return;
    char *file = file_of(name, len);
    if (!access(file, R_OK) && !load_file(file)) error_count++;
}

//
// Options
//

static bool offer(const char *arg, size_t from) {
    for (size_t k = from; k < nplugins; k++) {
        if (!plugins[k].p->option) continue;
        cur = plugins[k].p;
        bool taken = cur->option(arg);
        cur = NULL;
        if (taken) return plugins[k].on = true;
    }
    return false;
}

bool rcc_plugins_option(const char *arg) {
    if (offer(arg, 0)) return true;
    size_t had = nplugins;
    if (!strncmp(arg, "-W", 2))
        load_named_in(arg);
    else if (!load_all())
        error_count++;
    return offer(arg, had);
}

void rcc_plugins_list(void) {
    load_all();
    for (size_t k = 0; k < nplugins; k++) printf("%-8s %s\n", plugins[k].p->name, plugins[k].p->about ? plugins[k].p->about : "");
    if (!nplugins) printf("no plugins in %s: `make plugins` builds those of plugins/\n", plugins_dir());
}

void rcc_plugins_help(void) {
    load_all();
    for (size_t k = 0; k < nplugins; k++)
        if (plugins[k].p->help) fputs(plugins[k].p->help, stdout);
}

bool rcc_plugins_on(void) {
    for (size_t k = 0; k < nplugins; k++)
        if (plugins[k].on && plugins[k].p->code) return true;
    return false;
}

static void show(const RccPluginCode *code) {
    for (size_t k = 0; k < nplugins; k++) {
        if (!plugins[k].on || !plugins[k].p->code) continue;
        cur = plugins[k].p;
        cur->code(code);
        cur = NULL;
    }
}

void rcc_plugins_asm(const char *source, const char *text, bool is_source) {
    show(&(RccPluginCode){source, text, strlen(text), is_source, -1, strstr(text, "\t.loc\t") != NULL, NULL, 0});
}

//
// What the parser saw: the functions of a file and their calls.
//

static RccPluginFunc *funcs;
static size_t nfuncs;

typedef struct {
    RccPluginCall *p;
    size_t n, cap;
    int vla_line;
} Calls;

// result: what becomes of the value of `n`, RCC_RESULT_*.
static void calls_in(Node *n, Calls *c, int result);

static void calls_in_all(Node *n, Calls *c) {
    for (; n; n = n->next) calls_in(n, c, RCC_RESULT_USED);
}

static void calls_in(Node *n, Calls *c, int result) {
    if (!n) return;
    if (n->kind == ND_FUNCALL && n->tok && n->tok->filename) {
        // A name only for a function: `fp(x)` with a pointer `fp` has none.
        // One that was not declared has no variable, but its name.
        Node *f = n->lhs;
        const char *name = n->funcname;
        if (f && f->kind == ND_LVAR && f->var && f->var->is_function) name = f->var->asm_name ? f->var->asm_name : f->var->name;
        // `char b[16]; strcpy(b, s)`: the array, under the cast to a pointer.
        Node *a = n->args;
        if (a && a->kind == ND_CAST && a->lhs) a = a->lhs;
        bool array = a && a->ty && a->ty->kind == TY_ARRAY && a->ty->size > 0;
        if (c->n == c->cap) c->p = xrealloc(c->p, (c->cap = c->cap ? c->cap * 2 : 16) * sizeof *c->p);
        c->p[c->n++] = (RccPluginCall){name, n->tok->filename, n->tok->lineno, result, array ? (long)a->ty->size : 0};
    } else if ((n->kind == ND_ALLOCA || n->kind == ND_ALLOCA_ZINIT) && !c->vla_line && n->tok) {
        c->vla_line = n->tok->lineno;
    }
    int below = RCC_RESULT_USED;
    if (n->kind == ND_EXPR_STMT)
        below = RCC_RESULT_DROPPED;
    else if (n->kind == ND_CAST && result == RCC_RESULT_DROPPED && n->ty && n->ty->kind == TY_VOID)
        below = RCC_RESULT_VOID;
    calls_in(n->lhs, c, below);
    calls_in(n->rhs, c, RCC_RESULT_USED);
    calls_in_all(n->init, c);
    calls_in(n->cond, c, RCC_RESULT_USED);
    calls_in(n->inc, c, RCC_RESULT_USED);
    calls_in(n->then, c, RCC_RESULT_USED);
    calls_in(n->els, c, RCC_RESULT_USED);
    // A loop has its body in `then`, and `body` is the same.
    if (n->body != n->then) calls_in_all(n->body, c);
    calls_in_all(n->args, c);
}

static void funcs_free(void) {
    for (size_t k = 0; k < nfuncs; k++) {
        free((void *)funcs[k].params);
        free((void *)funcs[k].calls);
    }
    free(funcs);
    funcs = NULL;
    nfuncs = 0;
}

void rcc_plugins_parsed(const Program *prog) {
    funcs_free();
    size_t n = 0;
    for (TLItem *i = prog->items; i; i = i->next) n += i->kind == TL_FUNC;
    funcs = xmalloc((n + 1) * sizeof *funcs);
    for (TLItem *i = prog->items; i; i = i->next) {
        if (i->kind != TL_FUNC || !i->fn->tok || !i->fn->tok->filename) continue;
        Function *fn = i->fn;
        RccPluginFunc *f = &funcs[nfuncs++];
        *f = (RccPluginFunc){.name = fn->asm_name ? fn->asm_name : fn->name, .file = fn->tok->filename, .line = fn->tok->lineno};
        for (LVar *p = fn->params; p; p = p->param_next) f->nparams++;
        RccPluginParam *params = xmalloc((f->nparams + 1) * sizeof *params);
        size_t k = 0;
        for (LVar *p = fn->params; p; p = p->param_next) params[k++] = (RccPluginParam){p->name, p->ty ? (long)p->ty->size : 0};
        f->params = params;
        Calls c = {0};
        calls_in_all(fn->body, &c);
        f->calls = c.p;
        f->ncalls = c.n;
        f->vla_line = c.vla_line;
    }
}

//
// The code of an object file as GNU as text.
//
// objdump -d -r -l says it all, but not in a form that an assembler or a
// reader of assembly takes: addresses before each instruction, a call as
// "call 2c <f+0x12>" with the symbol in a relocation on the next line, and
// the lines of the source as "file:line". Here that becomes
//
//     .type g, %function
//   g:
//     .loc 1 4 0
//     call malloc
//     jbe .Lrcc1_1a        (a jump to a place without a symbol)
//

typedef struct {
    char *p;
    size_t len, cap;
} Buf;

static void put(Buf *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        b->cap = (b->len + n + 1) * 2;
        b->p = xrealloc(b->p, b->cap);
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = '\0';
}

static void puts_(Buf *b, const char *s) {
    put(b, s, strlen(s));
}

__attribute__((format(printf, 2, 3))) static void putf(Buf *b, const char *fmt, ...) {
    char tmp[4352]; // a line of the listing: a symbol or a path, and little else
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n > 0) put(b, tmp, (size_t)n < sizeof tmp ? (size_t)n : sizeof tmp - 1);
}

typedef struct {
    char kind; // 'S' section, 'L' label, 'I' instruction, 'F' line of the source
    int sec;
    uint64_t addr; // L, I
    char *text; // S, L: the name. I: mnemonic and operands. F: the file
    int line; // F
    char *rtype, *rsym; // I: its first relocation, or NULL
    long long radd;
    uint64_t roff; // where the relocated field is
} Rec;

typedef struct {
    int sec;
    uint64_t addr;
} Place;

static int place_cmp(const void *a, const void *b) {
    const Place *x = a, *y = b;
    if (x->sec != y->sec) return x->sec < y->sec ? -1 : 1;
    return x->addr < y->addr ? -1 : x->addr > y->addr;
}

typedef struct {
    const char *name, *file;
    int line;
} FnLine;

static int fnline_cmp(const void *a, const void *b) {
    return strcmp(((const FnLine *)a)->name, ((const FnLine *)b)->name);
}

static const char *skip_hex(const char *p, uint64_t *v) {
    const char *b = p;
    uint64_t x = 0;
    for (; isxdigit((unsigned char)*p); p++)
        x = x << 4 | (uint64_t)(*p <= '9' ? *p - '0' : (*p | 32) - 'a' + 10);
    *v = x;
    return p == b ? NULL : p;
}

// "malloc-0x4", ".rodata+0xc", "tab": the symbol stays in v.
static long long split_addend(char *v) {
    for (char *p = v + strlen(v); p-- > v + 1;) {
        if ((*p != '+' && *p != '-') || p[1] != '0' || p[2] != 'x') continue;
        char *end;
        unsigned long long a = strtoull(p + 3, &end, 16);
        if (*end || end == p + 3) return 0;
        bool neg = *p == '-';
        *p = '\0';
        return neg ? -(long long)a : (long long)a;
    }
    return 0;
}

// "jmp 4e <.L1>", "bl 0 <f+0x8>", "cbz x0, 30 <f+0x30>": where the address
// begins, the name in <>, and the address.
static bool branch_target(char *t, char **hex, char **name, uint64_t *addr) {
    size_t n = strlen(t);
    char *lt = strrchr(t, '<');
    if (!lt || lt - t < 2 || t[n - 1] != '>' || lt[-1] != ' ') return false;
    char *h = lt - 1;
    while (h > t && isxdigit((unsigned char)h[-1])) h--;
    if (h == lt - 1 || h == t || !strchr(" \t,", h[-1])) return false;
    skip_hex(h, addr);
    *hex = h;
    *name = lt + 1;
    return true;
}

static void symbol(Buf *o, const char *sym, long long off) {
    puts_(o, sym);
    if (off) putf(o, "%c0x%llx", off < 0 ? '-' : '+', off < 0 ? 0ull - (unsigned long long)off : (unsigned long long)off);
}

// One instruction. next: the address after it.
static void instruction(Buf *o, const Rec *r, uint64_t next, bool arm) {
    char *t = r->text, *hex, *name;
    size_t n = strlen(t);
    uint64_t addr;
    const char *ty = r->rsym ? r->rtype : "";
    // What the symbol of a relocation stands for is relative to the end
    // of the instruction on x86-64 (ELF: the addend is in the relocation).
    long long off = arm ? r->radd : 0;
    if (!strncmp(ty, "R_X86_64_", 9))
        off = strstr(ty, "PC") || strstr(ty, "PLT") || strstr(ty, "GOT") ? r->radd + (long long)(next - r->roff) : r->radd;
    puts_(o, "\t");
    if (branch_target(t, &hex, &name, &addr)) {
        put(o, t, (size_t)(hex - t));
        if (r->rsym) {
            if (strstr(ty, "ADR_GOT_PAGE")) puts_(o, ":got:");
            symbol(o, r->rsym, off);
        } else if (!strstr(name, "+0x"))
            put(o, name, (size_t)(t + n - 1 - name));
        else
            putf(o, ".Lrcc%d_%llx", r->sec, (unsigned long long)addr);
    } else if (r->rsym && !arm) {
        char *p = strstr(t, "(%rip)"), *imm = strstr(t, "$0x0");
        if (p) { // 0x0(%rip) -> sym(%rip)
            char *d = p;
            while (d > t && !strchr(" \t,*", d[-1])) d--;
            put(o, t, (size_t)(d - t));
            symbol(o, r->rsym, off);
            puts_(o, strstr(ty, "GOTPCREL") ? "@GOTPCREL" : strstr(ty, "GOTTPOFF") ? "@GOTTPOFF"
                                                                                   : "");
            puts_(o, p);
        } else if (imm && (imm[4] == ',' || !imm[4]) && (!strcmp(ty, "R_X86_64_64") || !strncmp(ty, "R_X86_64_32", 11))) { // $0x0 -> $sym
            put(o, t, (size_t)(imm + 1 - t));
            symbol(o, r->rsym, off);
            puts_(o, imm + 4);
        } else
            puts_(o, t);
    } else if (r->rsym && strstr(ty, "LO12")) { // add x0, x0, #0x0 -> :lo12:sym; ldr x0, [x0] -> [x0, :lo12:sym]
        const char *how = strstr(ty, "GOT") ? ":got_lo12:" : ":lo12:";
        if (n > 4 && !strcmp(t + n - 4, "#0x0")) {
            put(o, t, n - 4);
            puts_(o, how);
            symbol(o, r->rsym, off);
        } else if (t[n - 1] == ']') {
            put(o, t, n - 1);
            puts_(o, ", ");
            puts_(o, how);
            symbol(o, r->rsym, off);
            puts_(o, "]");
        } else
            puts_(o, t);
    } else
        puts_(o, t);
    puts_(o, "\n");
}

// The output of objdump, which is cut into lines in place, as a listing.
static char *listing(char *dump, const Program *prog, size_t *len) {
    Rec *recs = NULL;
    size_t nrecs = 0, cap = 0;
    Place *needs = NULL; // jumps to places without a symbol
    size_t nneeds = 0, needs_cap = 0;
    bool arm = false;
    int sec = 0;
    long last = -1; // the instruction that a relocation belongs to
#define REC(k, a, t) \
    do { \
        if (nrecs == cap) recs = xrealloc(recs, (cap = cap ? cap * 2 : 1024) * sizeof *recs); \
        recs[nrecs++] = (Rec){.kind = (k), .sec = sec, .addr = (a), .text = (t)}; \
    } while (0)

    for (char *l = dump, *nl; l && *l; l = nl) {
        if ((nl = strchr(l, '\n'))) *nl++ = '\0';
        size_t n = strlen(l);
        while (n && strchr(" \t\r", l[n - 1])) l[--n] = '\0';
        if (!n) continue;
        uint64_t a;
        const char *e;
        if (!strncmp(l, "Disassembly of section ", 23)) {
            if (l[n - 1] == ':') l[n - 1] = '\0';
            sec++, last = -1;
            REC('S', 0, l + 23);
            continue;
        }
        if (!sec) { // "a.o:     file format elf64-littleaarch64"
            if (strstr(l, "file format")) arm = strstr(l, "aarch64") || strstr(l, "arm64");
            continue;
        }
        if (l[0] != ' ' && l[0] != '\t') {
            if ((e = skip_hex(l, &a)) && e[0] == ' ' && e[1] == '<' && n > 2 && l[n - 2] == '>' && l[n - 1] == ':') { // 00000000000000a9 <g>:
                l[n - 2] = '\0';
                REC('L', a, (char *)e + 2);
                continue;
            }
            if (l[n - 1] == ':') continue; // g():
            char *d = strstr(l, " (discriminator"); // p.c:4 (discriminator 2)
            if (d) *d = '\0';
            char *c = strrchr(l, ':');
            if (!c || !c[1] || c[1 + strspn(c + 1, "0123456789")] || strchr(l, '"')) continue;
            *c = '\0';
            REC('F', 0, l);
            recs[nrecs - 1].line = atoi(c + 1);
            continue;
        }
        if (!(e = skip_hex(l + strspn(l, " \t"), &a)) || *e != ':') continue;
        // A relocation is indented by tabs; an instruction by spaces, and
        // after its address a tab, or two spaces in binutils 2.43.50 and
        // later with --no-show-raw-insn.
        bool reloc = l[0] == '\t' && e[1] == ' ';
        if (!reloc && (e[1] == '\t' || e[1] == ' ')) { //   c7:	call   cc <g+0x23>
            char *t = (char *)e + 1 + strspn(e + 1, " \t");
            char *c = arm ? strstr(t, "//") : strchr(t, '#'); // what objdump adds
            if (c) *c = '\0';
            for (size_t k = strlen(t); k && strchr(" \t", t[k - 1]);) t[--k] = '\0';
            if (!*t || *t == '(') continue; // (bad)
            REC('I', a, t);
            last = (long)nrecs - 1;
        } else if (reloc && last >= 0 && !recs[last].rsym) { // 			c8: R_X86_64_PLT32	malloc-0x4
            char *ty = (char *)e + 2, *v = ty + strcspn(ty, " \t");
            if (!*v) continue;
            *v++ = '\0';
            v += strspn(v, " \t");
            if (!*v) continue;
            recs[last].radd = split_addend(v);
            recs[last].rtype = ty, recs[last].rsym = v, recs[last].roff = a;
        }
    }
#undef REC
    for (size_t k = 0; k < nrecs; k++) {
        char *hex, *name;
        uint64_t a;
        if (recs[k].kind != 'I' || recs[k].rsym || !branch_target(recs[k].text, &hex, &name, &a) || !strstr(name, "+0x")) continue;
        if (nneeds == needs_cap) needs = xrealloc(needs, (needs_cap = needs_cap ? needs_cap * 2 : 256) * sizeof *needs);
        needs[nneeds++] = (Place){recs[k].sec, a};
    }
    if (nneeds) qsort(needs, nneeds, sizeof *needs, place_cmp);

    // The line of each function, from the parser: all there is without -g.
    // With -g it is for the first instructions of a function, which have
    // no row in the line table: objdump gives them the line of the code
    // before the function.
    FnLine *fns = NULL;
    size_t nfns = 0;
    bool at_fn = false; // after the label of a function with such a line
    if (prog) {
        for (TLItem *i = prog->items; i; i = i->next) nfns += i->kind == TL_FUNC;
        fns = xmalloc((nfns + 1) * sizeof *fns);
        nfns = 0;
        for (TLItem *i = prog->items; i; i = i->next) {
            if (i->kind != TL_FUNC || !i->fn->tok) continue;
            Token *tok = i->fn->tok;
            if (!tok->filename || tok->lineno <= 0 || strchr(tok->filename, '"')) continue;
            fns[nfns++] = (FnLine){i->fn->asm_name ? i->fn->asm_name : i->fn->name, tok->filename, tok->lineno};
        }
        qsort(fns, nfns, sizeof *fns, fnline_cmp);
    }

    Buf o = {0};
    const char **files = NULL;
    size_t nfiles = 0, files_cap = 0;
    for (size_t k = 0; k < nrecs; k++) {
        const Rec *r = &recs[k];
        const char *file = NULL;
        int line = 0;
        switch (r->kind) {
        case 'S':
            if (!strcmp(r->text, ".text") || r->text[0] != '.')
                puts_(&o, "\t.text\n");
            else
                putf(&o, "\t.section\t%s,\"ax\"\n", r->text);
            break;
        case 'L':
            if (r->text[0] == '.' || r->text[0] == '$') { // a label in a function
                putf(&o, "%s:\n", r->text);
                break;
            }
#ifdef __APPLE__
            putf(&o, "\t.globl\t%s\n%s:\n", r->text, r->text);
#else
            putf(&o, "\t.type\t%s, %%function\n%s:\n", r->text, r->text);
#endif
            if (nfns) {
                FnLine key = {r->text, NULL, 0};
#ifdef __APPLE__
                if (key.name[0] == '_') key.name++;
#endif
                FnLine *f = bsearch(&key, fns, nfns, sizeof *fns, fnline_cmp);
                if (f) file = f->file, line = f->line, at_fn = true;
            }
            break;
        case 'F':
            if (!at_fn) file = r->text, line = r->line;
            break;
        default: {
            at_fn = false;
            if (nneeds && bsearch(&(Place){r->sec, r->addr}, needs, nneeds, sizeof *needs, place_cmp))
                putf(&o, ".Lrcc%d_%llx:\n", r->sec, (unsigned long long)r->addr);
            uint64_t next = r->roff + 4;
            for (size_t j = k + 1; j < nrecs && recs[j].kind != 'S'; j++)
                if (recs[j].kind == 'I') {
                    next = recs[j].addr;
                    break;
                }
            instruction(&o, r, next, arm);
        }
        }
        if (!file) continue;
        size_t f = nfiles;
        if (nfiles && !strcmp(files[nfiles - 1], file)) f = nfiles - 1;
        for (size_t j = 0; f == nfiles && j < nfiles; j++)
            if (!strcmp(files[j], file)) f = j;
        if (f == nfiles) {
            if (nfiles == files_cap) files = xrealloc(files, (files_cap = files_cap ? files_cap * 2 : 16) * sizeof *files);
            files[nfiles++] = file;
            putf(&o, "\t.file\t%d \"%s\"\n", (int)f + 1, file); // not %zu: the printf of msvcrt has none
        }
        putf(&o, "\t.loc\t%d %d 0\n", (int)f + 1, line);
    }
#ifdef __APPLE__
    puts_(&o, "\t.subsections_via_symbols\n");
#endif
    if (!o.p) puts_(&o, "");
    free(recs), free(needs), free(fns), free(files);
    *len = o.len;
    return o.p;
}

bool rcc_plugins_object(const char *source, const char *object, const char *objdump, const Program *prog, const char *keep) {
    // codeql[cpp/command-line-injection]: main.c has checked `object` with
    // path_is_shell_safe(), as for -S.
    FILE *f = popen(format("%s -d -r -l --no-show-raw-insn \"%s\"", objdump, object), "r");
    Buf dump = {0};
    if (f) {
        char tmp[1 << 16];
        for (size_t n; (n = fread(tmp, 1, sizeof tmp, f)) > 0;) put(&dump, tmp, n);
        if (pclose(f) != 0) dump.len = 0;
    }
    if (!dump.len) {
        fprintf(stderr, "rcc: error: %s failed: the plugins need it for the code of %s\n", objdump, source);
        free(dump.p);
        return false;
    }
    size_t len;
    char *text = listing(dump.p, prog, &len);
    free(dump.p);
    if (keep) {
        // codeql[cpp/path-injection]: the listing of -save-temps, named after the input file.
        FILE *k = fopen(keep, "wb");
        if (k) {
            fwrite(text, 1, len, k);
            fclose(k);
        }
    }
    show(&(RccPluginCode){source, text, len, false, opt_O < 0 ? 0 : opt_O, opt_g, funcs, nfuncs});
    free(text);
    funcs_free();
    return true;
}
