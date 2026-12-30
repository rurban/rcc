// SPDX-License-Identifier: LGPL-2.1-or-later
// Plugins: shared objects that rcc loads, and that get the machine code of
// each file rcc compiles, as assembly text. A plugin is plugins/NAME/*.c or
// *.cpp with one RCC_PLUGIN = {...}; `make plugins` builds it as
// lib/rcc_plugin_NAME.so (.dylib on macOS, .dll on Windows), and `make
// install` puts it next to rcc_lib.so. See plugins/krampus/krampus.cpp.
//
// rcc loads rcc_plugin_NAME.so from its library directory for -fplugin=NAME
// and for -WNAME-.., -Wno-NAME-.. and -Werror=NAME-..; and all that are
// there when it meets another option that it does not know. -fplugin=FILE
// loads a file. A plugin needs nothing of rcc at link time: rcc gives it
// its functions when it loads it (RccPluginHost).
// Experimental: this interface may change, and RCC_PLUGIN_ABI with it.
#ifndef RCC_PLUGIN_H
#define RCC_PLUGIN_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Changes with every change to the structs and functions of this file: rcc
// does not load a plugin that was built for another one.
#define RCC_PLUGIN_ABI 1

// What became of the result of a call.
enum {
    RCC_RESULT_USED,
    RCC_RESULT_DROPPED, // the call is a statement of its own: `f(x);`
    RCC_RESULT_VOID, // dropped on purpose: `(void)f(x);`
};

// One call as the parser saw it, before any optimization.
typedef struct RccPluginCall {
    const char *name; // the function that is called; NULL: through a pointer
    const char *file;
    int line;
    int result; // RCC_RESULT_*
    long dest_size; // its first argument is an array of that many bytes; else 0
} RccPluginCall;

typedef struct RccPluginParam {
    const char *name;
    long size; // the bytes that are passed: of a struct by value, all of it
} RccPluginParam;

// A function with a body, as the parser saw it.
typedef struct RccPluginFunc {
    const char *name; // its symbol, as in the code
    const char *file;
    int line;
    int vla_line; // the line of its first array of a computed size, or 0
    const RccPluginParam *params;
    size_t nparams;
    const RccPluginCall *calls;
    size_t ncalls;
} RccPluginFunc;

// The code of one input file.
typedef struct RccPluginCode {
    const char *source; // the file that was compiled: a .c, .s or .S
    // Its code in GNU as syntax (AT&T on x86-64), NUL-terminated: functions
    // (.type), labels, calls and jumps by symbol, and .file/.loc for the
    // lines of the source (each instruction with -g, else each function).
    const char *text;
    size_t len;
    // text is source itself, a .s file: a byte in text is a place in source.
    bool is_source;
    // The -O level that source was compiled at, 0 to 3; -1: an assembly
    // file, which was not compiled.
    int opt;
    // The .loc are the lines of the instructions (-g, or an assembly file
    // that has them); else only that of each function.
    bool lines;
    // The functions of a C file; none for an assembly file.
    const RccPluginFunc *funcs;
    size_t nfuncs;
} RccPluginCode;

typedef struct RccPlugin {
    const char *name;
    const char *about; // one line, for --plugins
    const char *help; // its options, in the form of rcc --help, or NULL
    // An option that rcc does not know: true if it belongs to this plugin.
    // The plugin is on once it took an option; else it is never called.
    bool (*option)(const char *arg);
    // Called for each input file, after rcc has written its object file.
    void (*code)(const RccPluginCode *code);
} RccPlugin;

// What rcc gives a plugin: see rcc_plugin_warning and the others below.
typedef struct RccPluginHost {
    void (*warning)(const char *file, int line, const char *check, const char *text);
    void (*error)(const char *file, int line, const char *text);
    void (*note)(const char *file, int line, const char *text);
} RccPluginHost;

#ifndef RCC_H // a plugin: rcc itself has its rcc.h before this file

// What rcc looks for in a plugin. RCC_PLUGIN defines them.
#ifdef _WIN32
#define RCC_PLUGIN_EXPORT __declspec(dllexport)
#else
#define RCC_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif
RCC_PLUGIN_EXPORT extern const int rcc_plugin_abi;
RCC_PLUGIN_EXPORT extern const RccPluginHost *rcc_plugin_host; // set by rcc when it loads the plugin
RCC_PLUGIN_EXPORT extern const RccPlugin rcc_plugin;
#define RCC_PLUGIN \
    const int rcc_plugin_abi = RCC_PLUGIN_ABI; \
    const RccPluginHost *rcc_plugin_host; \
    const RccPlugin rcc_plugin

// Diagnostics of the plugin, in the form of rcc's own:
// "file:line: warning: text [-WNAME-check]". line 0: the file as a whole;
// file NULL: no place. `check` names what the plugin can turn on and off
// by itself (its option hook sees -WNAME-check and -Wno-NAME-check); NULL:
// [-Wplugin-NAME]. -Werror makes errors of the warnings; an error makes
// rcc fail after all files were looked at.
static inline void rcc_plugin_warning(const char *file, int line, const char *check, const char *text) {
    rcc_plugin_host->warning(file, line, check, text);
}
static inline void rcc_plugin_error(const char *file, int line, const char *text) {
    rcc_plugin_host->error(file, line, text);
}
static inline void rcc_plugin_note(const char *file, int line, const char *text) {
    rcc_plugin_host->note(file, line, text);
}

#else // rcc itself (main.c, plugin.c)

// The file of a plugin is rcc_plugin_NAME and this.
#ifdef _WIN32
#define RCC_PLUGIN_EXT ".dll"
#elif defined(__APPLE__)
#define RCC_PLUGIN_EXT ".dylib"
#else
#define RCC_PLUGIN_EXT ".so"
#endif

struct Program;
// Where the plugins are: rcc's library directory.
extern const char *rcc_plugins_dir;
// -fplugin=NAME or FILE. False, with an error, if it cannot be loaded.
bool rcc_plugins_load(const char *name);
// Offers an option that rcc does not know to the plugins, and loads those
// that it may belong to first.
bool rcc_plugins_option(const char *arg);
// --plugins and --help: of the plugins in the library directory and those
// that are loaded.
void rcc_plugins_list(void);
void rcc_plugins_help(void);
// Is a plugin on?
bool rcc_plugins_on(void);
// Takes from `prog`, as parsed and not yet optimized, what the plugins get
// of its functions (RccPluginFunc), for the rcc_plugins_object that follows.
void rcc_plugins_parsed(const struct Program *prog);
// Shows the code of `object`, compiled from `source`, to the plugins that
// are on: disassembled by `objdump`. Without -g the lines of the functions
// come from `prog`. `keep`: a file to write that listing to, or NULL.
// False if the code cannot be had.
bool rcc_plugins_object(const char *source, const char *object, const char *objdump, const struct Program *prog, const char *keep);
// The same for an assembly file: `text` is what was assembled, and
// `is_source` says that it is the bytes of `source` (.s, not .S).
void rcc_plugins_asm(const char *source, const char *text, bool is_source);

#endif // RCC_H

#ifdef __cplusplus
}
#endif

#endif // RCC_PLUGIN_H
