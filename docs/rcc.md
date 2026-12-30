# rcc reference manual

Full command-line, warning, and language-extension reference for
**rcc**, the Regoshi C Compiler. For the project overview, benchmarks
and test results, see [../README.md](../README.md). This document is
the source of truth for the `rcc.1` man page — see
[rcc.pod](rcc.pod)/`make man` — and for every rcc-specific extension
beyond standard C23/C29.

- [Synopsis](#synopsis)
- [Supported standards and dialects](#supported-standards-and-dialects)
- [Contracts (`pre`/`post`, `contract_assert`, `contract_assume`)](#contracts-prepost-contract_assert-contract_assume)
- [Options](#options)
- [Debug information (`-g`)](#debug-information--g)
- [Warnings and diagnostics](#warnings-and-diagnostics)
- [`__attribute__` / `[[...]]` attributes](#attribute--attributes)
- [`__builtin_*` functions](#builtin_-functions)
- [`#pragma` directives](#pragma-directives)
- [Predefined macros](#predefined-macros)
- [Environment variables](#environment-variables)
- [ABI and target notes](#abi-and-target-notes)
- [Known limitations](#known-limitations)
- [Files](#files)

## Synopsis

    rcc [options] [-o outfile] [-c|-S|-E] infile...

rcc is a from-scratch, self-contained C23 (and draft C29/C2y) compiler
for x86-64 (Windows, Linux, and FreeBSD/NetBSD/OpenBSD) and
AArch64/ARM64 (ELF and Darwin), with its own integrated assembler and
linker — no external `as`/`ld` is invoked (on the BSDs, the native
linker falls back to the system `cc`/`ld` for a handful of cases it
doesn't special-case yet — `crt1.o` layout, `PT_INTERP`/`DT_NEEDED`
naming. rcc builds with either gcc or clang. It targets close
GCC/Clang command-line and language compatibility while compiling and
linking substantially faster, at execution speed close to `tcc`. See
[README.md#key-features](../README.md#key-features) for the codegen
and register-allocator design and benchmark numbers.

rcc is **native-only**: a single binary supports one word width/ABI.
`-m32`/`-mx32`/`-m16` are rejected with a fatal error rather than
silently miscompiling; separate cross-built binaries
(`rcc`, `rcc-arm64`, `rcc.exe`, `rcc-darwin`, `rcc-musl`) cover the
other targets (see [AGENTS.md](../AGENTS.md)).

## Supported standards and dialects

`-std=` accepts `c2y`/`gnu2y`/`c29`/`gnu29`/`iso9899:2029`,
`c23`/`gnu23`/`iso9899:2023`, `c17`/`gnu17`/`iso9899:2017`,
`c11`/`gnu11`/`iso9899:2011`, `c99`/`gnu99`/`iso9899:1999`, and
`c90`/`c89`/`gnu90`/`gnu89`/`iso9899:1990`. A `gnuNN` spelling keeps
GNU extensions enabled; a bare `cNN`/`iso9899:*` spelling additionally
defines `__STRICT_ANSI__`.

Importantly, **rcc's parser accepts the entire C23/C29 grammar
unconditionally**, regardless of `-std=`; the flag only changes what
`__STDC_VERSION__` and `__STRICT_ANSI__` report to version-gated
library headers. This is a deliberate compatibility choice: backwards
_incompatible_ changes (e.g. C23's `int nullptr;` becoming ill-formed)
are rejected regardless of `-std=`, but backwards-_compatible_
extensions are always available. C29/C2y is a moving WG14 draft with
no ratified `__STDC_VERSION__` yet; rcc reports `202500L` (matching
GCC's own placeholder; Clang instead uses `202400L`).

C29/C2y checklist items accepted unconditionally: `0o`/`0O` octal
literal prefix (with the legacy `0`-prefixed form now a pedantic
"obsolescent" warning, see [Warnings](#warnings-and-diagnostics)),
delimited universal-character-name escapes (`\u{...}`, `\N{...}`),
`_Countof`, `if`/`switch` init-declarations
(`if (int x = f(); x > 0)`), `case` ranges (`case 1 ... 3:`), labeled
`break`/`continue` on named loops, and `__COUNTER__`.

## Contracts (`pre`/`post`, `contract_assert`, `contract_assume`)

rcc accepts function contracts loosely following Jens Gustedt's
["Contracts for C"](https://gustedt.wordpress.com/2025/03/10/contracts-for-c/)
proposal — a C adaptation of C++26's contracts (`P2900`). This is an
rcc-specific extension, not part of accepted C23/C29.

A `pre(COND)` / `post([NAME:] COND)` contract-specifier trails a
function declarator's parameter list, before the `{` of a definition
or the `;` of a prototype-only declaration:

    void *my_malloc(long size) pre(size > 0) post(r: r != 0) {
        ...
    }

`pre(COND)` declares a precondition on the arguments; `post(COND)` and
`post(NAME: COND)` declare a postcondition on the function's exit,
optionally binding the return value to `NAME` for use inside `COND`.
Both accept any scalar conditional-expression (no assignment, no
top-level comma) and may repeat any number of times, in any order.

`contract_assert(COND[, "msg"])` and `contract_assume(COND[, "msg"])`
are the proposal's statement forms, used anywhere an ordinary statement
is: `contract_assert` is an always-on `assert()` (never disabled by
`NDEBUG`); `contract_assume` promises `COND` holds without checking it
— reaching it with `COND` false is undefined behavior, defined by the
proposal as `if (!(COND)) unreachable();` verbatim (rcc has no
assumption-propagating optimizer to exploit the promise for, so it
compiles to exactly that check — a real branch to
`__builtin_unreachable()`, not a no-op).

    int div10(int x) {
        contract_assert(x != 0, "divisor must not be zero");
        return 10 / x;
    }

`pre`/`post`/`contract_assert`/`contract_assume` are ordinary
identifiers, not keywords — `pre`/`post` are recognized only trailing a
function declarator's parameter list, `contract_assert`/
`contract_assume` only immediately followed by `(`, so existing code
using any of these as ordinary function or variable names is
unaffected. Because none of them need a statement or terminating token
of their own beyond an ordinary function-call syntax, the whole feature
is trivially hidden behind a feature-test macro for other compilers
(rcc predefines `__RCC__`):

    #ifndef __RCC__
    #define pre(...)
    #define post(...)
    #define contract_assert(...)
    #define contract_assume(...)
    #endif

**Semantics**: a contract on a function _definition_ is compiled once
against that definition's own parameters and (for a named `post`
binding) its return value — contracts on a separate prototype-only
declaration are not merged into a later definition; repeat them there
to enforce them. If a condition is an integer constant expression
(Gustedt's proposal draws the same line `static_assert` does), it is
discharged entirely at compile time: constant-true elides the runtime
check (for `contract_assume`, a constant-true condition is a no-op;
constant-false compiles to an unconditional `__builtin_unreachable()`,
not a compile error — the same as a bare `__builtin_unreachable()`
call), constant-false is a compile error for `pre`/`post`/
`contract_assert`. Otherwise the condition is checked at runtime — a
precondition at function entry, a postcondition at every `return` and,
for a `void` function, at the implicit fallthrough exit,
`contract_assert`/`contract_assume` inline at their own statement
position — and a violation prints a diagnostic (kind, condition text
or the message argument if given, function, file:line) to stderr and
calls `abort()`, matching `assert()`'s own failure behavior (except
`contract_assume`, whose violation is undefined behavior, not a
diagnosed abort). A `post(NAME: ...)` binding on a function returning
`void` is a compile error (there is no value to bind).

**`-O3` range prover**: `eval_const_expr`'s literal-constant fold above
runs at every optimization level; a separate, cheap, in-tree range
prover _additionally_ runs at `-O3` and above (never below — it costs
nothing at the default `-O0`/`-O1`/`-O2`). It propagates each in-scope
variable's own _declared type's_ value range (e.g. an `unsigned char`
parameter is provably in `[0,255]` regardless of what any caller
actually passes — no interprocedural/caller analysis, no SSA, no
escape/alias analysis, and deliberately no floating-point reasoning at
all: NaN/inf make "obviously true" float facts unsound without a real
IEEE-754 SMT theory) through straight-line integer arithmetic (`+ - *`,
unary `- !`, `< <= == !=`, `&& ||`, casts) to decide conditions the
literal fold alone can't:

    int g(unsigned char c) pre(c > 300) { // -O3: compile error -- no
        return c;                         // unsigned char can ever satisfy this
    }

A decided answer never changes program meaning, only whether a
no-longer-needed runtime check gets elided (provably true) or promoted
to the same compile error a literal `pre(0)` already gets (provably
false for `pre`/`post`/`contract_assert`) — except `contract_assume`,
which stays a warning (`-Wno-contract-assume-false` to suppress), not
an error, matching its constant-false case: it compiles to an
unconditional `__builtin_unreachable()`, silently discarding whatever
source follows it in the same block once codegen's existing
dead-code elision kicks in (`-O1`+).

## Options

Unrecognized flags are, by default, warned about and otherwise
tolerated (matching what real-world build systems expect from a
drop-in `cc`); `-Werror` promotes that to a hard error. An
unrecognized `-W`_name_ is always merely warned about unless
`-Werror=unknown-warning-option` is given (Clang's autoconf-probe
convention).

### Input, output and compilation mode

| Option                                     | Meaning                                                                     |
| ------------------------------------------ | --------------------------------------------------------------------------- |
| `-o file`                                  | Set the output filename.                                                    |
| `-E`                                       | Preprocess only; write to stdout (or `-o file`).                            |
| `-S`                                       | Compile only; emit assembly (`.s`).                                         |
| `-c`                                       | Compile and assemble only; do not link. Produces one `.o`/`.obj` per input. |
| `-x c`, `-x c-header`, `-xc`, `-xc-header` | Treat following inputs as C source/header regardless of extension.          |
| `-x none`                                  | Reset to extension-based language detection.                                |
| `-###`                                     | Dry run: print, don't run, assembler/linker invocations.                    |

### Preprocessor

| Option                                             | Meaning                                                                                         |
| -------------------------------------------------- | ----------------------------------------------------------------------------------------------- |
| `-I path`                                          | Add a `#include` search directory.                                                              |
| `-isystem path`, `-iquote path`, `-idirafter path` | Accepted like `-I` (system/quote-only/after search order not separately tracked).               |
| `-nostdinc`                                        | Do not search the built-in system include directories.                                          |
| `-Dname[=val]`                                     | Define a macro (default value `1`).                                                             |
| `-Uname`                                           | Undefine a macro.                                                                               |
| `-include file`                                    | Implicitly `#include` file before every translation unit's own source.                          |
| `-dM`                                              | Dump all macro definitions (use with `-E`) instead of preprocessed text.                        |
| `-fexec-charset=cs`                                | Set execution character set for string/char literal conversion (default UTF-8; requires iconv). |
| `-fmacro-prefix-map=old=new`                       | Remap a path prefix in diagnostics/`__FILE__` output (reproducible builds).                     |

### Language standard and dialect

| Option                               | Meaning                                                                                                                                    |
| ------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------ |
| `-std={c2y,c23,c17,c11,c99,c89,...}` | Sets `__STDC_VERSION__`/`__STRICT_ANSI__`; see [above](#supported-standards-and-dialects). Unrecognized value warns and falls back to C23. |
| `-funsigned-char` / `-fsigned-char`  | Make plain `char` unsigned/signed by default.                                                                                              |
| `-fwrapv`, `-fno-strict-overflow`    | Accepted no-ops (signed overflow already wraps in rcc's codegen).                                                                          |

### Warnings and error handling

See [Warnings and diagnostics](#warnings-and-diagnostics) for the message catalogue these flags gate.

| Option                                  | Meaning                                                                                                                                            |
| --------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------- |
| `-W`                                    | Enable rcc's additional (non-default) warnings.                                                                                                    |
| `-Werror`                               | Treat every warning as an error.                                                                                                                   |
| `-pedantic`, `-Wpedantic`               | Enable pedantic ISO C diagnostics.                                                                                                                 |
| `-pedantic-errors`, `--pedantic-errors` | Like `-pedantic`, and promotes _only_ those diagnostics to errors, independent of a bare `-Werror`.                                                |
| `-Wfatal-errors`                        | Stop at the first error instead of collecting up to `-fmax-errors`.                                                                                |
| `-fmax-errors=N`                        | Stop after N errors (default 20; `0` = unlimited).                                                                                                 |
| `-Werror=unknown-warning-option`        | Make an unrecognized `-Wname` a hard error (autoconf/CMake/meson warning-flag probes).                                                             |
| `-Wno-unknown-warning-option`           | Restore the default lenient handling.                                                                                                              |
| `-Wunknown-warning-option`              | No-op, accepted for autoconf probes.                                                                                                               |
| `-Wno-homoglyph`                        | Disable Unicode homoglyph/confusable identifier warnings.                                                                                          |
| `-Wno-c23-c2y-compat`                   | Suppress the pedantic C2Y labeled-`break`/`continue` diagnostic under an earlier `-std=`.                                                          |
| `-Wno-contract-assume-false`            | Suppress the warning when a `contract_assume()` is proven never-satisfiable (see [Contracts](#contracts-prepost-contract_assert-contract_assume)). |
| `-Wno-*`, `-Werror=*` (any other name)  | Silently accepted (no corresponding individually-named warning exists beyond the ones listed here).                                                |

### Optimizations

rcc has two independent optimization layers:

- **Codegen-level lowering** (`src/codegen.c`, `src/cg_opt.c`): the code
  generator's own choice of instructions for a given AST node. Most of it
  is emitted unconditionally — there is no separate "naive" codegen path
  to turn off — a few pieces are gated as noted below.
- **The AST-level pass**, called "the peephole optimizer" throughout this
  option table for historical reasons even though it runs on the AST, not
  machine code (`optimize()`/`optimize_node()` in `src/opt.c`). Gated by
  `-O1` and up.

#### Always on, at every `-O` level including `-O0`

- **Register allocation policy**: the 8 (x86-64) / 12 (ARM64) allocatable
  scratch registers are handed out caller-saved-first (`r10`, `r11`, ...,
  `rbx`, `r12`-`r15`, `rsi` last on x86-64; `x10`-`x15` before the
  callee-saved `x19`-`x24` on ARM64) so a function using only a couple of
  temporaries never pays for a push/pop it doesn't need.
- **Immediate-form arithmetic**: `add`/`sub`/`and`/`or`/`xor`/`cmp` (and,
  on x86-64, `imul`) against a small constant operand encode the constant
  directly in the instruction instead of first materializing it into a
  register (x86-64 imm8/imm32 forms; ARM64's imm12, optionally
  left-shifted-by-12, forms), falling back to a loaded register only when
  the constant doesn't fit.
- **Multiply by a power of two → shift**: `x * 8` becomes `shl $3` /
  `lsl #3` on both architectures. A non-power-of-two constant multiply
  stays a single `imul $imm, r, r` on x86-64 (already one fast
  instruction, nothing cheaper to reduce it to) or a load-into-scratch +
  `mul` on ARM64 (which has no multiply-immediate form).
- **Unreferenced `static inline` function elision**: a `static inline`
  function nothing in the translation unit calls or takes the address of
  never gets a body emitted at all (C11 6.7.4p7-permitted; real
  GCC/Clang do this unconditionally too, not just as an optimization).
- **`__attribute__((always_inline))` / GNU `extern inline` expansion**:
  expanded at every call site regardless of `-O`/`-finline` — this is a
  linkage requirement (such a function's "extern inline" definition never
  gets a standalone symbol emitted, so a call that fails to inline would
  link as "undefined reference"), not an optional optimization, matching
  real GCC's `always_inline` semantics.

#### On by default and at `-O1`/`-O2`/`-O3`, off only under an explicit `-O0`

- **Constant-divisor `/`/`%` strength reduction** (`src/cg_opt.c`):
  replaces a runtime `idiv`/`div` (x86-64: ~20-40 cycles, data-dependent)
  or `sdiv`/`udiv` (ARM64) by a compile-time-constant divisor with:
  - `/1`, `%1`, `/-1`, `%-1` folded to a no-op, negate, or zero;
  - a power-of-two divisor: a plain shift (unsigned), or an
    arithmetic-shift-with-bias-correction sequence (signed — rounds
    toward zero like C requires, instead of the hardware shift's round
    toward `-infinity`);
  - any other divisor: the Hacker's Delight / LLVM
    `DivisionByConstantInfo` magic-number technique (the same one gcc and
    clang use) — a single widening multiply by a precomputed constant
    plus a fixed shift (and, for a minority of divisors, one extra
    add-back step), replacing the divide with a multiply that retires in
    a handful of cycles. `%` reuses the computed quotient
    (`r = n - q*d`) rather than an independent remainder computation.
  - x86-64 signed 32-bit by a positive non-power-of-2 divisor: where the
    magic number above would need that add-back step, the Lemire 33-bit
    multiplier (`c = 2^s/d + 1`, `s = 31 + ceil(log2 d)`) is used instead
    — `|n| <= 2^31` and `c < 2^32` keep the product in signed 64-bit, so
    a plain 64-bit multiply needs no add-back correction.

  Skipped under an explicit `-O0` — that's the one level meant to emit
  the plain, predictable `idiv`/`div` every other codegen shortcut in
  this file still takes regardless of `-O` (matching gcc/clang, whose
  `-O0` also never substitutes magic-number division).

- **Jump threading** (`src/codegen.c`'s `cg_thread_jumps()`): runs once
  per function immediately after its body and epilogue are fully
  emitted. Any branch — conditional or not — that lands on a label
  defined immediately before an unconditional `jmp`/`b` is retargeted
  straight through that trampoline (following up to 64 hops, so a chain
  of several such labels collapses to one final jump) without
  re-walking or re-emitting anything; it's pure fixup-table surgery on
  the already-emitted machine code. Skipped under an explicit `-O0`,
  like the strength reduction above.
- **Register-copy and immediate-fold peephole**
  (`src/codegen_asm.h`'s `asm_peep_try()`, both architectures): after
  every emitted instruction, checks the last one or two for a fixed set
  of shapes and rewrites them in place directly in the just-emitted
  machine code — a byte-level truncate/re-encode, not a separate IR
  pass:
  - `mov ra, rb; mov rc, ra` → `mov rc, rb` (skip the dead intermediate
    register), when `rc != ra`.
  - `mov ra, #imm; mov rc, ra` → `mov rc, #imm` (fold a materialized
    immediate straight into its only consumer); skipped when the first
    move is itself a truncating/zero-extending cast, which would
    silently widen back to the second move's size.
  - `mov ra, #imm; add/sub/and/or/xor rb, ra` → the immediate form of
    that op, or deleted outright when `imm == 0` and the op is
    add/sub/or/xor (a no-op). ARM64 additionally requires the immediate
    to fit that op's own encoding (12-bit unshifted for add/sub, a
    logical bitmask immediate for and/or/xor) and leaves both
    instructions alone when it doesn't.
  - x86-64 only: a 3-instruction load-then-op-then-move chain — `load
rX; add/sub/and/or/xor rX, rY; mov rZ, rX`, where `rX` is dead
    after the move — fuses into `load rZ; op rZ, rY`, eliminating the
    now-redundant final move. ARM64 has no equivalent 3-instruction
    fusion.

  Every fold requires byte-adjacency between the recorded instructions
  (bails out, unfolded, if anything untracked slipped in between) and
  shifts any pending branch-fixup offsets past the folded/deleted
  region. Skipped under an explicit `-O0`, like the two passes above.
  Exercised end to end by `test/test_peep.c`, which drives each shape
  through both raw inline `asm` text and equivalent C source.

#### `-O1` and up: the peephole optimizer (`src/opt.c`)

Runs a fixed-point-free, single top-down/bottom-up walk over every
function's AST:

- **Integer constant folding** of `+ - * / %` between two literal
  operands (unsigned `/`/`%` correctly reads the operand's bit pattern as
  unsigned rather than through a signed 64-bit intermediate, so e.g.
  `UINT64_MAX / 8` folds to the right huge value instead of 0), plus
  bitwise/shift ops (`& | ^ << >>`), comparisons (`== != < <=`), unary
  `- ! ~`, and a ternary with a constant condition (`1 << 3`, `~0 ==
-1`, `x < 0 ? -x : x` once `x` is itself constant, ...) — reusing the
  exact same evaluator (`eval_const_expr()`) the dead-branch and
  short-circuit folds below already call on `if`/`&&`/`||` conditions,
  just extended to the expression position too. Skipped for `__int128`,
  `_BitInt`, and vector-typed operands (the evaluator is a single 64-bit
  accumulator, not a per-lane or wide-integer one).
- **Algebraic identities with one constant operand** (no dataflow
  needed): `x+0`, `x-0`, `x|0`, `x^0`, `x<<0`, `x>>0`, `x*1`, `x/1`, and
  `x &` (all-ones-at-width) fold to `x`; `x*0`, `x&0`, and `x%1` fold to
  `0` (only when `x` is side-effect-free and non-volatile, since these
  drop `x`'s evaluation entirely); double negation `-(-x)` folds to
  `x`. A left-hand-side constant on a commutative operator
  (`+ * & | ^ == !=`) is swapped to the right first, so `2 + x` gets
  the same treatment as `x + 2` and reaches codegen's RHS-immediate
  path either way.
- **Dead-branch elimination** for `if` with a compile-time-constant
  condition: the untaken branch is dropped from the AST entirely — not
  just "unreachable at runtime", never emitted or referenced at all.
  Needed for kernel-style `BUILD_BUG_ON`/`compiletime_assert` idioms that
  call a deliberately-undefined function only on the impossible branch
  (emitting even an unreachable reference to it would fail the link).
- **Short-circuit `&&`/`||` folding**: when one operand is a
  compile-time constant that alone determines the result (`0` for `&&`,
  nonzero for `||`), the other operand's subtree — including any calls
  inside it — is dropped, matching C's short-circuit evaluation rules
  (e.g. `ENABLE_FEATURE_X && only_defined_under_that_feature()`).
- **Pure built-in call folding** for a small table of known-pure
  functions (`strlen`, `abs`, `isdigit`, `strcmp`, `toupper`, ...) called
  with constant/string-literal arguments.
- **Unused pure-call statement elision**: an expression-statement that
  is nothing but a call to a known-pure function (the same table the
  fold above uses) — `strlen(x);` on its own line — is dropped
  entirely when every argument is side-effect-free and reads no
  `volatile`, since discarding an already-unused pure result changes
  nothing observable. Argument evaluation with real side effects is
  still preserved (`strlen(p++);` keeps the increment and drops only
  the call), matching real GCC.
- **CTFE** (compile-time function evaluation): a call to a user-defined
  function is replaced by its constant result when every argument is a
  compile-time constant, by literally interpreting the callee's AST (an
  integer-only mini-interpreter) at compile time — not just pattern
  matching a known table like the pure-call fold above.
- **Dead-statement elision** after a statement that always returns,
  within the same statement list (unless a `goto`/enclosing `switch` can
  still jump past it into later code).
- **`do { BODY } while (0)` flattening**: the condition is always false
  after the one iteration such a loop ever runs, so the whole wrapper —
  a label, a compare, and a conditional branch that's never taken — is
  pure overhead; `BODY` is spliced in directly in its place. This is the
  ubiquitous "statement-like macro" idiom
  (`#define X(...) do { ... } while (0)`); a `break` used as an
  early-exit from the macro body (very common) is retargeted to a
  `goto` past the end of the spliced-in code rather than block the fold,
  correctly re-scoping at any nested loop/switch in between.
- **Block-local copy/constant propagation and dead-store elimination**
  (`local_opt_stmt_list()`): a forward pass over each `{ }` block's
  statement list, plus one more over the whole function body, tracks
  the last known value stored into each eligible local — a
  non-`volatile`, non-`static`, non-`_Thread_local`, non-register-`asm`
  scalar integer up to 8 bytes whose address is never taken and that
  isn't a `__attribute__((cleanup))`/C23 `defer` target (whose implicit
  read/write at scope exit no AST walk can see). A later read of that
  local is replaced by its known value, and a store later overwritten
  without an intervening read is deleted outright unless the
  overwritten expression has side effects. Any function call, write
  through a pointer, or label conservatively clears every tracked value
  (no alias analysis); an `if`/`switch` condition (evaluated exactly
  once) may have a known value substituted in, but a `for`/`do`
  condition — re-evaluated after the body/increment mutates the
  variable — never is. Skipped entirely for a function containing
  inline `asm`.
- **Dense small-integer `switch` → jump table** (x86-64 only,
  `src/codegen.c`): when every `case` is an exact, non-range integer
  value fitting `int32_t`, there are at least 4 of them, and they span
  no more than 256 values with no more than 3x as many table slots as
  actual cases, the switch compiles to a bounds check plus an indirect
  jump through a generated label-address table instead of a linear
  chain of `cmp`/`jcc` per case. Any other shape (sparse values, ranges,
  too few cases, too wide a span) — and every switch on ARM64 — falls
  through to the sparse strategies below, and ultimately the linear
  compare chain if none of those apply either.
- **Sparse `switch` → perfect hash or binary search** (both
  architectures, `src/codegen.c`): a switch with zero case-ranges that
  doesn't qualify for the dense jump table above still skips the linear
  chain once there are enough cases — 150 or more — to make a smarter
  dispatch a measured win rather than a measured loss (see
  [README.md's benchmark](../README.md#switch-dispatch-lowering-binary-search--perfect-hash):
  below roughly 100-130 cases, a balanced tree's/hash's own far-less-
  predictable branches cost more in mispredictions than they save in
  instruction count, so both strategies are gated on this
  benchmark-derived floor rather than an "asymptotically better"
  handful of cases):
  - **150 to 256 cases**: a compile-time search first tries to build a
    _perfect hash_ — a 32-bit multiplicative constant
    (`idx = (key * k) >> shift`, tried against a bounded number of
    random-but-reproducible candidates, growing the power-of-two table
    size on repeated failure) that maps every case value to its own
    table slot with zero collisions. On success the switch compiles to:
    hash the (sign/zero-extended) input, load that slot's stored key
    from a read-only table and compare it against the input (rejecting
    an absent value that merely collides by hash with an occupied
    slot), then jump through a second table of one fixed-width
    unconditional jump per slot, indexed by the same hash — an O(1)
    dispatch after the one hash+compare. The random search is
    deterministic (a fixed PRNG seed, never wall-clock/PID-derived) so
    identical source always produces an identical binary.
  - **Above 256 cases, or whenever the hash search above fails**: a
    balanced binary search — `cmp`/`jcc` against the sorted median,
    recursing into the low or high half — replaces the linear chain's
    up-to-N compares with ~log2(N). Every leaf either matches or falls
    through to the default case/switch end; there is no shared "no
    match" tail to jump to, matching the dense table's no-fallthrough
    shape. A random multiplicative hash scales poorly past a few
    hundred keys (a fixed try budget increasingly rarely finds a
    collision-free assignment), so hash-search failure below 256 cases
    also lands here — never affecting correctness, only which strategy
    ran.

Note: passing `-finline` or `-funroll` **alone**, with no `-O` flag at
all, also turns on this _entire_ peephole pass (constant folding,
dead-branch elimination, CTFE, all of it) as a side effect, since
`optimize()` runs whenever `-O1`, `-finline`, or `-funroll` is present
and doesn't distinguish which one asked for it.

#### `-O2` and up: `-finline`, `-funroll`

Each is also independently toggleable via its own `-f`/`-fno-` flag
regardless of `-O` level (see the table below).

- **`-finline`**: a call to a function whose entire body is a single
  `return EXPR;` is replaced by `EXPR` with its parameters substituted,
  when every argument is a simple expression (no calls, no address-of),
  the callee isn't variadic or directly self-recursive, has at most 16
  parameters (all scalar/pointer/vector-typed), and `EXPR` neither writes
  a parameter nor references a non-parameter local. A rough cost estimate
  of `EXPR` (leaves free, each operator 1, calls 3, `/`/`%` 2) must stay
  under 20 for an ordinary function or 60 for one declared `inline`.
  (Independent of `-finline`/`-O`: `__attribute__((always_inline))` and
  GNU `extern inline` callees always inline, with no cost budget at all
  — see "Always on" above.)
- **`-funroll`**: a `for (i = START; i < END; i++) BODY` (or `i <= END`)
  loop, where `START`/`END` are compile-time integer constants and `BODY`
  contains no `break`/`continue`, is unrolled into up to 16 copies of
  `BODY` with `i` substituted by its per-iteration constant value —
  making each copy eligible for the constant-folding/dead-branch passes
  above. A trip count over 16, or any other loop shape, is left alone.

#### `-O2` and up: the SSA IR backend (`src/ir_*.c`)

On x86-64 ELF, x86-64 Windows (COFF) and AArch64 ELF/Darwin targets, `-O2`/`-O3` compile
every eligible function through a self-contained SSA IR instead of the
AST code generator:

```
ir_build (SSA construction)  ->  ir_inline (same-TU inlining)
  ->  ir_tailrec (tail recursion to loops)  ->  ir_opt (optimizer)
  ->  ir_emit_{x86,arm64} (linear-scan regalloc + machine emitter)
```

Each function is considered independently: anything the IR cannot
represent is compiled by the regular code generator, per function, so
one unsupported construct never downgrades the whole file.

- **Eligibility.** Scalar integer/pointer/float/double code: loops,
  branches, direct and indirect calls, `switch`, `goto`/labels, GNU
  statement expressions, struct/union/array access including aggregates
  by value. ABI classification mirrors the target AST backend: simplified
  SysV classes, `RAX:RDX` returns and sret on x86-64; VALUE8, HFA,
  pointer-class aggregates, `x0:x1` returns and sret in `x8` on AArch64.
  AArch64 variadic aggregate calls conservatively use the AST backend.
  Not eligible: inline asm, atomics, volatile aggregate copies /
  by-value volatile structs, complex/decimal/`__int128`/`long double`,
  C2y labeled loops, VLAs, cleanups (defer etc.), nested functions, and
  any sanitizer/`-g`/`-fstack-protector` TU. About 77% of the x86-64
  unit-test functions and 87% of the native ARM64 unit-test functions
  compile through the IR; rejected functions are reported with a reason
  under `-fdump-ir`. `abs`/`labs`/`llabs` are not calls: they lower to
  the branch-free `(x ^ (x>>w)) - (x>>w)` in the prototype's width,
  matching the AST codegen's builtin expansion.

- **Values and memory model.** Address-taken locals are `FRAMEADDR`
  (address `rbp - off` on x86-64 or `x29 - off` on AArch64, one per
  object, offset unique per local) reached through `LOAD`/`STORE` with
  explicit widths; globals are `GADDR` (direct PC/page-relative or GOT,
  flagged via `msign`) whose distinct symbols never alias each other.
  Narrow loads carry their extension in `msign`.
  A `volatile` access is a `LOAD`/`STORE` with `IRInstr.vol` set (bitfields:
  the storage-unit load and store of the read-modify-write). It is an
  observable side effect: never removed (an unused read is still emitted),
  duplicated, merged, forwarded, hoisted, sunk, narrowed or reordered
  relative to other volatile accesses, calls and stores. Passes treat it as
  a barrier that drops every available-memory fact and pending store, a
  frame slot it touches counts as escaped (no SROA, no dead-store removal),
  loops containing one are neither rotated (header) nor have loads hoisted,
  and the backend never folds a volatile load into an ALU/compare/extension
  operand. Volatile locals stay in memory (never SSA values).

- **Inliner (`ir_inline.c`).** Direct calls to small same-file callees
  are spliced into the caller before optimization: at most 25
  non-constant instructions at call sites outside loops, 60 inside,
  12 blocks, no frame slots, scalar args and return; multi-block and
  multi-return callees merge through phis; the callee template is
  `ir_opt`'d once so the size caps see optimized code. Never inlined:
  `__attribute__((noinline))`, weak, aliased, or asm-named callees, and
  non-static callees under `-fPIC`/`-shared` (interposition). IR for the
  whole TU is built up front, so callees defined later in the file
  inline too; each caller is then rebuilt fresh so templates stay
  pristine. `-fno-ir-inline` keeps the IR but skips inlining.

- **Tail recursion (`ir_tailrec`).** A self tail call — direct,
  non-variadic, scalar, last before the `ret` (possibly through an
  empty `jmp` chain or a merge-block phi) — becomes a back-edge into a
  new loop header whose phis take over the parameters. Functions with
  frame slots, aggregates, or an interposable self-reference (weak/
  aliased/non-static under PIC) keep their calls.

- **Optimizer (`ir_opt.c`)**, in fixpoint order (bounded rounds):
  constant folding/propagation, GVN with a dominator-tree value table
  (also folds branches a dominating single-entry edge already decided),
  loop rotation (header test cloned into the preheader as a guard,
  backward-read phis repair SSA), induction-variable widening
  (`i32` induction phis whose increment provably cannot wrap become
  `i64`; wrap-freedom is proven by a sound range analysis over
  constants, dominating conditional edges and phi hulls — no UB
  assumptions, so `i <= n` or unsigned compares correctly stay 32-bit),
  scaled strength reduction (when every use of `sext(i)` is `mul s, C`
  with `C ∉ {1,2,4,8}`, the widened IV carries `C*i` directly — exact,
  because a non-wrapping `i32` IV bounds `C*i` to ±C·2^31 ⊂ `i64`),
  loop-invariant code motion, invariant-load hoisting (only when the
  loop has no call and no trapping divide, no may-alias store, and the
  load's block dominates every exit so the hoisted load cannot fault
  where the original wouldn't), a memory pass — redundant-load
  elimination and same-width store→load forwarding (plus exact
  `TRUNC`/`SEXT`/`ZEXT` narrowings) over a dominator-tree
  available-memory table keyed by (base, index, scale, disp, width);
  invalidation by may-alias stores and by calls (except non-escaping
  frame slots, which escape analysis — a frame address used for
  anything but a load/store address — proves calls cannot touch);
  in-block dead-store elimination and dead local stores — and dead code
  elimination.

  Memory values deliberately do **not** flow through join points or
  loops: a block with several predecessors starts with an empty table,
  which keeps the analysis cheap and conservative.

- **Noreturn and shrink-wrapping.** `__attribute__((noreturn))` /
  `_Noreturn` / `[[noreturn]]` (e.g. glibc's `abort`, `exit`,
  `__assert_fail`) reaches the IR; a noreturn call is truncated with
  `__builtin_unreachable()`, its block's successors and phi inputs
  dropped, and cold blocks laid out last. The AArch64 emitter terminates
  the call with `brk`. On x86-64, when the hot path needs no callee-saved
  registers, spill slots, locals, or stack params, the function is emitted
  frameless and each cold block establishes its own frame (16-byte aligned
  at the call), so an `assert`-guarded function pays nothing on the hot path.

- **x86-64 backend (`ir_x86.c`).** Linear-scan register allocation over
  the block order, callee-saved registers only when live ranges demand
  them. The locals area is sized from the `FRAMEADDR`s that survived
  inlining and optimization — not the AST stack layout, which keeps
  slots SSA construction promoted to registers. Single-use loads fold
  into `add`/`sub`/`and`/`or`/`xor`/`imul`/`cmp` (also the `cmp`
  inside a branch) and the SSE `add/sub/mul/div/ucomis` ops as memory
  operands when no store, call, or trapping divide intervenes; the
  usual scaled-index addressing (`base + index*1/2/4/8 + disp`) absorbs
  `sext32` indices and constant offsets. Leaf functions that touch
  neither the frame nor callee-saved registers get no prologue at all.

- **AArch64 backend (`ir_arm64.c`).** Linear scan uses caller-saved
  temporaries and `x19`–`x28`/`v8`–`v15` when values cross calls; `x16`
  and `x17` remain scratch and Darwin's platform register `x18` is never
  allocated. Frames preserve 16-byte call alignment and pair adjacent
  callee-saved registers with `stp`/`ldp`. Selection covers scalar and FP
  arithmetic/conversions, compare values via `cset`, `cbz`/`cbnz` and
  `tbz`/`tbnz` branch fusion, `madd`/`msub`, base+immediate and
  base+extended/scaled-index memory operands, large frames/offsets, and
  direct/GOT `ADRP` relocations for Mach-O and ELF. Darwin unnamed
  variadic arguments follow its stack convention.

- **Debugging.** `-fdump-ir` prints each function's IR as built and
  after inlining + optimization (with `not eligible (reason)` lines);
  `-fno-ir` disables the backend entirely (per-function fallback is
  automatic); `-fno-ir-inline` isolates the inliner. Both suites and
  the AWFY benchmarks run with outputs verified against the other
  compilers at every level.

#### `-O3` only

Adds the [contract range prover](#contracts-prepost-contract_assert-contract_assume):
a bounded interval-arithmetic pass over `pre`/`post`/`contract_assert`
conditions that can prove some contracts always hold (or always fail)
purely from the ranges of their operands, without emitting a runtime
check. Never runs below `-O3`.

| Option                                                                                     | Meaning                                                                                                                                                       |
| ------------------------------------------------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `-O0`                                                                                      | Explicit only (not the default). Disables the peephole optimizer and is the one level that skips the constant-divisor codegen strength reduction (see above). |
| `-O1`                                                                                      | Enable the peephole optimizer + CTFE (compile-time evaluation of pure functions called with constant arguments).                                              |
| `-O2`                                                                                      | `-O1` plus `-finline` (tiny-function inlining) and `-funroll` (constant-trip-count loop unrolling).                                                           |
| `-O3`                                                                                      | `-O2` plus the [contract range prover](#contracts-prepost-contract_assert-contract_assume). Never runs below `-O3`.                                           |
| `-Os`, `-Ofast`, `-Og`, `-Oz`                                                              | Accepted as aliases for `-O1` (no separate size/fast/debug pipelines).                                                                                        |
| `-finline[-functions\|-small-functions]` / `-fno-inline[-functions\|-small-functions]`     | Force-enable/disable the tiny-function inliner independent of `-O`.                                                                                           |
| `-funroll[-loops]` / `-fno-unroll[-loops]`                                                 | Force-enable/disable the loop unroller independent of `-O`.                                                                                                   |
| `-fno-builtin[-name]`, `-fno-common`, `-fcommon`, `-fdata-sections`, `-ffunction-sections` | Accepted no-ops, kept for build-system compatibility.                                                                                                         |
| `-fdefer-ts`                                                                               | Internal `thread_local` destructor-ordering compatibility flag.                                                                                               |

### Debugging and diagnostic output

| Option                  | Meaning                                                                                                                          |
| ----------------------- | -------------------------------------------------------------------------------------------------------------------------------- |
| `-g`, `-g1`, `-ggdb[1]` | Emit DWARF line-number debug info only (line/function mapping). Plain `-g` means `-g1`.                                          |
| `-g2`, `-ggdb2`         | Full DWARF 4: functions, parameters, locals/lexical blocks, globals, types (ELF x86-64 with libdwarfp; elsewhere same as `-g1`). |
| `-g3`, `-ggdb3`         | `-g2` plus macro definitions (`#define`/`#undef`, `.debug_macinfo`).                                                             |
| `-time`                 | Print per-substage wall-clock timing (preprocess/parse/typecheck/opt/codegen/link) to stderr.                                    |
| `-save-temps`           | Keep the per-file objects of a compile+link as `<name>.o` in the current directory instead of deleting them.                     |
| `-v`                    | Be more verbose (echo assembler/linker invocations; with `-W` also enables dead-code notices).                                   |
| `-fdump-ast`            | Dump the parsed AST to stderr.                                                                                                   |
| `-print-search-dirs`    | Print install/include/library search paths, then exit.                                                                           |
| `-dumpmachine`          | Print the target triple, then exit.                                                                                              |
| `-dumpversion`          | Print a GCC-compatible version string, then exit.                                                                                |
| `-fplugin=name`         | Load the plugin `rcc_plugin_name.so` of rcc's library directory, or the file `name`. See [Plugins](#plugins).                    |
| `--plugins`             | List the plugins of rcc's library directory and of `-fplugin=`, then exit.                                                       |
| `--help`                | Print the built-in option summary, then exit.                                                                                    |
| `--version`             | Print rcc's version and target triple, then exit.                                                                                |

### Code generation and ABI

| Option                                                                     | Meaning                                                                                                                                                                                                                                                                              |
| -------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `-mms-bitfields`                                                           | MSVC-compatible bitfield layout (default on Windows).                                                                                                                                                                                                                                |
| `-mno-ms-bitfields`                                                        | GCC/System-V-compatible bitfield layout (default elsewhere).                                                                                                                                                                                                                         |
| `-fvisibility={default,hidden,internal,protected}`                         | Default ELF symbol visibility (also accepts the two-argv form). Unrecognized value warns and is ignored.                                                                                                                                                                             |
| `-m64`                                                                     | No-op (the x86-64 build is always 64-bit).                                                                                                                                                                                                                                           |
| `-m32`, `-mx32`, `-m16`                                                    | **Fatal error** — rcc is native-only, no cross-word-width compilation in one binary.                                                                                                                                                                                                 |
| `-pie`                                                                     | Generate a position-independent executable.                                                                                                                                                                                                                                          |
| `-fPIE`, `-fpie`                                                           | Generate PIE-suitable code.                                                                                                                                                                                                                                                          |
| `-fPIC`, `-fpic`                                                           | Generate shared-library-suitable position-independent code.                                                                                                                                                                                                                          |
| `-fsanitize={address,undefined,float-cast-overflow}`                       | Link libasan/libubsan and instrument the program. The `__asan_globals` table is a read-only (non-writable) segment unless `-fPIC`/`-fPIE`, where it must stay writable for dynamic relocations. See [Sanitizer checks](#sanitizer-checks).                                           |
| `-fstack-protector` / `-fstack-protector-strong` / `-fstack-protector-all` | Insert a stack-smashing canary at `[fp-96]` checked before every return. Fires when the function has a local array/VLA, an address-taken local, or frame > 8B. On x86 the canary is loaded from `%fs:0x28` (TLS); on arm64 via the GOT (`__stack_chk_guard` / `___stack_chk_guard`). |

### Sanitizer checks

`-fsanitize=address`/`-asan` and `-fsanitize=undefined`/`-ubsan` link the
matching GCC runtime (libasan / libubsan) and emit the check descriptors and
the `__asan_report_*` / `__ubsan_handle_*` calls natively. All checks are
supported on both x86-64 and arm64.

**AddressSanitizer** (`-fsanitize=address` / `-asan`):

- **Global redzone** — registers the TU's globals with `__asan_register_globals`
  (per-global `__asan_global` descriptor, 8-byte aligned) so libasan poisons
  each global's redzone (`global-buffer-overflow`).
- **Per-access shadow checks** — on out-of-bounds reads/writes at every global
  load, array element / pointer deref, and scalar store. Heap / stack checks
  come from libasan's interceptors, not rcc.

**UndefinedBehaviorSanitizer** (`-fsanitize=undefined` / `-ubsan`), each
emitting gcc's exact libubsan descriptor + handler:

- **`integer-divide-by-zero`** — `/` or `%` by a zero divisor
  (`__ubsan_handle_divrem_overflow`).
- **`signed-integer-overflow`** — signed `+` / `-` / `*`
  (`__ubsan_handle_{add,sub,mul}_overflow`).
- **`shift-out-of-bounds`** — shift count >= the type width, signed types
  (`__ubsan_handle_shift_out_of_bounds`).
- **`null`** — null pointer deref (`__ubsan_handle_type_mismatch_v1`, kind 0).
- **`alignment`** — misaligned access to a >1-byte power-of-2-aligned type
  (`__ubsan_handle_type_mismatch_v1`, kind 2).
- **`bounds`** — local-array index < 0 or >= length
  (`__ubsan_handle_out_of_bounds`).
- **`returns-nonnull`** — a `returns_nonnull` function returns NULL
  (`__ubsan_handle_nonnull_return_v1`).
- **`nonnull-attribute`** — a null C string passed to a `nonnull` string
  function (`strlen` / `strcmp` / `strchr` / …)
  (`__ubsan_handle_nonnull_arg`).
- **`pointer-overflow`** — pointer arithmetic with an integer offset wraps the
  address space: a non-negative offset past the top or a negative one past
  zero, as in GCC (`__ubsan_handle_pointer_overflow`). A subscript folded into
  a load (`p[i]`) is not checked.
- **`unreachable`** — execution reaches `__builtin_unreachable`
  (`__ubsan_handle_builtin_unreachable`).

**Float-cast-overflow** (`-fsanitize=float-cast-overflow`; a separate
`-fsanitize` value in rcc, unlike GCC where it rides on `-fsanitize=undefined`):

- **`float-cast-overflow`** — a float → int cast outside the integer's
  representable range, or NaN (`__ubsan_handle_float_cast_overflow`).

**Architecture / platform limitations**:

- **x86-64 (native Linux)** — full coverage: every check above is emitted and
  verified by the `test_ubsan_*` / ASan unit tests.
- **arm64** — full coverage: all 11 UBSan checks and the ASan per-access
  shadow check are emitted. The canary is loaded via the GOT
  (`__stack_chk_guard` / `___stack_chk_guard`); the dynamic shadow offset is
  read from `__asan_shadow_memory_dynamic_address` (macOS) or
  `__asan_shadow_offset` (Linux).
- The UBSan/ASan unit tests run on **native Linux and macOS (arm64)** —
  they are skipped on arm64-cross (qemu), Windows, and the BSDs.

### Linking

| Option                              | Meaning                                                                                                                                                                                                                                      |
| ----------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `-Lpath`                            | Add a linker library search directory.                                                                                                                                                                                                       |
| `-lname`                            | Link `lib`_name_.                                                                                                                                                                                                                            |
| `-pthread`                          | Link pthreads and define its feature-test macros.                                                                                                                                                                                            |
| `-shared`, `-dynamiclib`            | Produce a shared library instead of an executable (`-dynamiclib` is the Darwin spelling). On Darwin only a library is linked with `-undefined dynamic_lookup`.                                                                               |
| `-install_name name`                | Darwin: shared library install name (⇒ `-Wl,-install_name,name`), as GNU libtool passes it.                                                                                                                                                  |
| `-compatibility_version v`          | Darwin: shared library compatibility version (⇒ `-Wl,-compatibility_version,v`).                                                                                                                                                             |
| `-current_version v`                | Darwin: shared library current version (⇒ `-Wl,-current_version,v`).                                                                                                                                                                         |
| `-static`                           | Link statically.                                                                                                                                                                                                                             |
| `-rdynamic`                         | Export all symbols to the dynamic symbol table (⇒ `-Wl,-E`).                                                                                                                                                                                 |
| `-nodefaultlibs`, `-nostdlib`, `-r` | Do not link default runtime libraries.                                                                                                                                                                                                       |
| `-s`                                | Strip symbols/debug info from the linker output.                                                                                                                                                                                             |
| `-rpath path`                       | ⇒ `-Wl,-rpath,path`.                                                                                                                                                                                                                         |
| `-soname name`                      | ⇒ `-Wl,-soname,name`.                                                                                                                                                                                                                        |
| `-Wl,opt[,opt...]`                  | Pass options through to the linker. Recognized sub-options include `--whole-archive`/`--no-whole-archive`, `--out-implib,path` (Windows/mingw PE import library), `-undefined,dynamic_lookup` (Darwin), `-E`, `-rpath,path`, `-soname,name`. |
| `-Xlinker opt`                      | ⇒ `-Wl,opt` (one linker option per `-Xlinker`; `-Xlinker -export-dynamic` ⇒ `-rdynamic`).                                                                                                                                                    |
| `--as-needed`, `--no-as-needed`     | No-ops.                                                                                                                                                                                                                                      |
| `-z keyword`                        | Pass a linker `-z` sub-option through.                                                                                                                                                                                                       |

### Dependency generation (Make/Ninja)

| Option                          | Meaning                                                                                                                      |
| ------------------------------- | ---------------------------------------------------------------------------------------------------------------------------- |
| `-M`, `-MM`                     | Emit a Make dependency rule only (no compile). rcc does not distinguish system vs. user headers, so `-MM` behaves like `-M`. |
| `-MD`, `-MMD`                   | Generate a `.d` file as a side effect of compiling (same caveat re: `-MMD`).                                                 |
| `-MF file`                      | Set the dependency output file.                                                                                              |
| `-MT target`                    | Set/append the rule's target name (repeatable, space-joined).                                                                |
| `-MQ target`                    | Like `-MT` with Make-metacharacter quoting (rcc's targets never need it).                                                    |
| `-MP`                           | Add a phony target per prerequisite.                                                                                         |
| `-MG`                           | No-op (rcc always resolves includes).                                                                                        |
| `-Wp,-MD,file`, `-Wp,-MMD,file` | Equivalent to `-MD -MF file` / `-MMD -MF file` (Kbuild-style driver spelling).                                               |

## Debug information (`-g`)

rcc emits DWARF 4 for `-g`, in three levels that follow gcc's meaning:

| Option                  | `-g` level | Emitted                                                                                                           |
| ----------------------- | ---------- | ----------------------------------------------------------------------------------------------------------------- |
| `-g0`                   | 0          | Nothing (default).                                                                                                |
| `-g`, `-g1`, `-ggdb[1]` | 1          | Line table only: `.debug_line`, a bare compile-unit DIE in `.debug_info`, `.debug_abbrev`, `.debug_aranges`.      |
| `-g2`, `-ggdb2`         | 2          | Level 1 plus functions, parameters, local variables in lexical blocks, globals, typedefs and the full type graph. |
| `-g3`, `-ggdb3`         | 3          | Level 2 plus macro definitions (`#define`/`#undef`) in `.debug_macinfo`.                                          |

Plain `-g` means `-g1`, so existing builds that pass `-g` keep the cheap
line-table-only output. The last `-g*` option on the command line wins; `-g0`
turns debug info off again.

### Availability

Levels 2 and 3 are produced through the libdwarf _producer_ library
(`libdwarfp`), and only for ELF x86-64 targets (Linux/BSD). The Makefile probes
for libdwarfp at build time (`make HAVE_LIBDWARF=0|1` overrides the probe).
Where full DWARF is unavailable — rcc built without libdwarfp, or an AArch64,
Mach-O or Windows target — `-g2` and `-g3` behave like `-g1`, silently. If
libdwarfp is present but fails while generating a particular object, rcc prints
one `rcc: libdwarf -g3: ... failed` note to stderr and writes the line table
instead; the compile itself still succeeds.

Level 1 uses libdwarfp too when available, and otherwise a built-in
line-table emitter; the output is equivalent.

### What the debugger sees (levels 2 and 3)

- **Functions** (`DW_TAG_subprogram`): name, declaration file/line, `external`
  and `prototyped` flags, return type, `low_pc`/`high_pc`, formal parameters
  (and `unspecified_parameters` for variadic functions).
- **Variables**: parameters and locals with a `DW_OP_fbreg` location,
  globals with a `DW_OP_addr` location (relocated, so it survives linking).
  Locals declared in compound statements and `for` initializers are children of
  a `DW_TAG_lexical_block` with its own PC range, so `info locals` shows only
  what is in scope.
- **Types**: base types, pointers, arrays (multi-dimensional), function types,
  `const`/`volatile`/`restrict`, structs and unions (members, offsets,
  bit-fields), enums with their enumerators, and typedefs that the program
  actually uses.
- **Macros** (`-g3` only): every `#define` and `#undef` in the translation
  unit, grouped by the file that contains it, so gdb's `info macro NAME` and
  `macro expand` work.

The frame base is the CFA (`DW_OP_call_frame_cfa`) and locals are
`DW_OP_fbreg` offsets from it; the CFA is described by the `.eh_frame` CFI
below, so locals resolve correctly at every instruction, including before the
prologue has run.

### Call-frame information (`.eh_frame`)

Every `-g` level (1, 2 and 3) on ELF x86-64 also emits `.eh_frame`: one CIE and
one FDE per function compiled by the AST backend (the only backend under `-g`).
rcc functions keep `rbp` as the frame pointer, so each FDE is a handful of
rules: `CFA = rsp+8` at entry, `rsp+16` after `push %rbp`, `rbp+16` after
`mov %rsp,%rbp`, callee-saved registers (`rbx`, `r12`-`r15`) saved at their
slots below the locals, and `rsp+8` again between the final `pop %rbp` and
`ret` (or the tail-call `jmp`). This is what makes `backtrace()`, C++
exceptions, `pthread_exit()`/`pthread_cancel()` forced unwinding, `perf
--call-graph dwarf` and gdb's `bt`/`finish`/`up` work through rcc frames, even
from a function's first instruction.

rcc's own linker merges the `.eh_frame` sections of its inputs and also writes
`.eh_frame_hdr` with a `PT_GNU_EH_FRAME` program header (the lookup table
libgcc's unwinder finds through `dl_iterate_phdr`) for executables and shared
objects, provided every CIE uses GCC's standard pc-relative 32-bit pointer
encoding; otherwise the table is skipped. Without `-g` no `.eh_frame` is
generated for rcc's own code, as before. `.debug_frame` is not emitted: it
would only duplicate `.eh_frame`, which gdb and `readelf -wF` read directly.

`-g` does not change the generated code: the SSA IR backend compiles eligible
functions even under `-g2`/`-g3` (verified: `-O2 -g` output is byte-identical
to `-O2`), and the IR emitter produces line rows, `.eh_frame` and location
lists itself. Only without `-g` is there no CFI, as before. On the other
targets the IR backend compiles under `-g` too and writes the line rows: the
unwind rules there do not depend on `-g` (the SEH codes on Windows, none on
AArch64 and Mach-O), and without location lists the code of `-O2 -g` is that
of `-O2`.

### Linking and sections

Every section-relative reference in the debug sections (`DW_AT_stmt_list`,
the abbreviation offset, `.debug_aranges` to `.debug_info`) and every address
(function and block ranges, global locations) carries a real relocation. Several
`-g` objects therefore link into one executable or shared object with GNU `ld`,
`gcc` or rcc's own linker, which keeps the non-allocated `.debug*` sections and
`.symtab`/`.strtab`.

### Checking the result

    rcc -g3 -c prog.c -o prog.o
    readelf --debug-dump=info prog.o       # DIEs
    readelf --debug-dump=macro prog.o      # .debug_macinfo
    dwarfdump -i prog.o                    # libdwarf's view
    rcc -g3 prog.c -o prog
    gdb -batch -ex 'break main' -ex run -ex 'info locals' -ex 'ptype struct S' \
        -ex 'macro expand MAX(1,2)' ./prog

### Known gaps

- Only compound statements and `for` initializers open lexical blocks; the
  scope of `if`/`switch`/`while` init declarations is not recorded.
- Variables without a plain stack slot get no location: block-scope `static`
  locals, variable-length arrays and `__thread` variables. Register-promoted
  locals of IR-compiled functions get `.debug_loc` location lists instead
  (register and spill ranges, so gdb shows `<optimized out>` only where the
  value is truly dead).
- A typedef name is not kept on the type of a variable or member (it resolves
  to the underlying type); tagged types and enums that nothing references are
  not emitted.
- CFI covers every user function under `-g`, AST or IR backend; helper routines
  rcc generates itself (the `alloca` helper, ASan constructors)
  have no FDE. No CFI at all on AArch64, Mach-O and Windows targets.
- Macros given with `-D` or predefined by rcc are not recorded, and the line of
  an `#include` is recorded as 0.
- No DWARF 5 (`-gdwarf-N` is not a version selector) and no split DWARF.

## Warnings and diagnostics

rcc has two severities: **fatal errors** (`error:`, abort the
translation unit — well over a thousand distinct ISO-C
constraint/unsupported-construct checks across the lexer, parser,
type checker and code generator; these are rcc's ordinary error
surface, not individually named/toggleable) and **warnings**
(`warning:`, non-fatal unless `-Werror`/`-pedantic-errors`).

Unlike GCC/Clang, rcc does not implement individually-named
`-Wsomething` categories. `-W` is a single switch for the additional,
non-default diagnostics below.

Always active (regardless of `-W`), unless noted:

| Message                                                                                                | Condition                                                                                                                                                    | Suppress with                                                       |
| ------------------------------------------------------------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------ | ------------------------------------------------------------------- |
| Homoglyph/confusable Unicode identifier (TR39 check via bundled libu8ident)                            | any confusable identifier                                                                                                                                    | `-Wno-homoglyph`                                                    |
| `[[attributes]] before C23 are not supported`                                                          | `[[...]]` used pre-C23 mode                                                                                                                                  | —                                                                   |
| `type defaults to int`                                                                                 | implicit-`int` declaration                                                                                                                                   | —                                                                   |
| `declaration of '%s' shadows a global declaration`                                                     | local shadows a global                                                                                                                                       | requires `-W`                                                       |
| `'%s' is static but used in inline function '%s' which is not static`                                  | ODR-risk `static` reference from a non-`static inline` function                                                                                              | —                                                                   |
| `assignment of read-only location`                                                                     | assignment through a `const`-qualified lvalue                                                                                                                | —                                                                   |
| `assignment makes integer from pointer without a cast`                                                 | pointer→integer implicit assignment                                                                                                                          | —                                                                   |
| `assignment from incompatible pointer type`                                                            | incompatible pointer-type assignment                                                                                                                         | —                                                                   |
| `pointer/integer mismatch in conditional expression`                                                   | `?:` operand type mismatch                                                                                                                                   | —                                                                   |
| `'_Alignof' applied to a function type` / `an incomplete type` / `an expression`                       | GNU `_Alignof` extension misuse                                                                                                                              | —                                                                   |
| `static_assert condition is not an integer constant expression`                                        | floating-point `static_assert` condition                                                                                                                     | —                                                                   |
| `contract_assume(%s) can never hold[...]; code after this point is unreachable and will be eliminated` | `contract_assume()` proven never-satisfiable (literal fold at any `-O`, or the [range prover](#contracts-prepost-contract_assert-contract_assume) at `-O3`+) | `-Wno-contract-assume-false`                                        |
| `octal constants with a leading zero and no 'o'/'O' are obsolescent in C2Y; use 0o... instead`         | legacy `0NNN` octal literal                                                                                                                                  | —                                                                   |
| `missing terminating "` character                                                                      | unterminated string literal (lexer recovers)                                                                                                                 | —                                                                   |
| `call to '%s': %s`                                                                                     | call to a function tagged `__attribute__((warning("...")))`                                                                                                  | — (its fatal sibling `__attribute__((error("...")))` always aborts) |
| `asm: warning: %d unresolved fixups`                                                                   | internal assembler pass                                                                                                                                      | —                                                                   |
| `rcc: link warning: unhandled relocation %u`                                                           | internal linker, unrecognized relocation type                                                                                                                | —                                                                   |
| `rcc: warning: -Wl,--out-implib,%s: %s has no exports, ...`                                            | `--out-implib` requested on a DLL with no exports                                                                                                            | —                                                                   |
| `rcc: warning: unsupported -std=%s, using C23`                                                         | unrecognized `-std=` value                                                                                                                                   | —                                                                   |
| `rcc: warning: ignored unknown visibility '%s'`                                                        | unrecognized `-fvisibility=` value                                                                                                                           | —                                                                   |
| `rcc: warning: ignored unknown option %s`                                                              | unrecognized CLI flag                                                                                                                                        | `-Werror` promotes to a hard error                                  |
| `%s:%d: warning: %s`                                                                                   | `#warning` directive text                                                                                                                                    | promoted to a fatal error+exit under bare `-Werror`                 |

Gated on `-W`:

| Message                                                          | Condition                                                                                                                                                                                  |
| ---------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `declaration of '%s' shadows a global declaration`               | see above                                                                                                                                                                                  |
| `spilling %s to stack in %s` / `spilling %s (%s) to stack in %s` | register allocator ran out of the fixed 8 (x86-64) / 12 (ARM64) general-purpose registers for a live function and used a stack spill slot instead — informational, not a correctness issue |
| `unreachable statement elided`                                   | dead-code elision after a `noreturn` call (also requires `-v`)                                                                                                                             |
| `note: eliminate dead function %s`                               | a block-scope `static` global is dropped because its owning `static`/`inline` function was itself DCE-omitted as unreferenced (also requires `-v`)                                         |

Gated on `-pedantic` (promoted to an error only by `-pedantic-errors`, independent of bare `-Werror`):

| Message                                                                                     | Condition                                                             | Suppress with         |
| ------------------------------------------------------------------------------------------- | --------------------------------------------------------------------- | --------------------- |
| `ISO C does not support 'break'/'continue' statement with an identifier operand before C2Y` | named-loop `break`/`continue` used under an earlier `-std=`           | `-Wno-c23-c2y-compat` |
| `static_assert condition is not an integer`                                                 | non-constant-expression `static_assert` condition (non-floating case) | —                     |

## `__attribute__` / `[[...]]` attributes

Legacy `__attribute__((...))` GNU syntax (and its `__name__`
double-underscore alias, where both are shown below):

| Attribute           | Effect                                                                                                                      |
| ------------------- | --------------------------------------------------------------------------------------------------------------------------- |
| `cleanup`           | Scope-exit cleanup function call.                                                                                           |
| `aligned`           | Set/raise declaration alignment.                                                                                            |
| `weak`              | Emit as a weak (`STB_WEAK`) symbol.                                                                                         |
| `visibility`        | `hidden`/`internal`/`protected`/`default` ELF visibility.                                                                   |
| `common`            | COMMON-symbol emulation (treated as `weak`).                                                                                |
| `used`              | Force emission of an otherwise-dead `static`/`static inline` symbol.                                                        |
| `always_inline`     | Force inlining regardless of `-O`.                                                                                          |
| `gnu_inline`        | GNU (pre-C99) `inline` semantics.                                                                                           |
| `ms_struct`         | MSVC bitfield layout for this struct.                                                                                       |
| `gcc_struct`        | GCC/System-V bitfield layout for this struct.                                                                               |
| `packed`            | Pack the struct/member (alignment 1).                                                                                       |
| `transparent_union` | Transparent-union call-ABI semantics.                                                                                       |
| `constructor`       | Run before `main` (`.init_array` entry).                                                                                    |
| `destructor`        | Run after `main` (`.fini_array` entry).                                                                                     |
| `alias`             | Emit as an alias to another (string-literal-named) symbol.                                                                  |
| `section`           | Place the symbol in a named section.                                                                                        |
| `target_clones`     | Multi-target function-multi-versioning (FMV) clones with an IFUNC resolver; comma-separated target list.                    |
| `target`            | Per-function target string (feature/tuning override).                                                                       |
| `warning`           | Non-fatal diagnostic at every call site (`call to '%s': %s`).                                                               |
| `error`             | Fatal diagnostic at every call site.                                                                                        |
| `diagnose_if`       | Parsed and stored; the diagnostic message is emitted unconditionally at call sites (the condition itself is not evaluated). |
| `mode`              | `QI`/`HI`/`SI`/`DI`/`TI` integer-mode override.                                                                             |
| `pure`              | Maps to rcc's "reproducible" (no-side-effect) attribute.                                                                    |
| `const`             | Maps to rcc's "unsequenced" (no-side-effect, no-memory-read) attribute.                                                     |
| `vector_size`       | SIMD vector type of the given byte size.                                                                                    |

C23 `[[...]]` syntax (a separate, only partially overlapping name set
from the legacy list above):

| Attribute                                 | Effect                                                   |
| ----------------------------------------- | -------------------------------------------------------- |
| `[[noreturn]]`                            | Function never returns.                                  |
| `[[deprecated]]`, `[[deprecated("msg")]]` | Deprecation diagnostic, with optional message.           |
| `[[reproducible]]`                        | No-side-effect (maps to legacy `pure`).                  |
| `[[unsequenced]]`                         | No-side-effect, no-memory-read (maps to legacy `const`). |

`[[gnu::packed]]`/`[[__gnu__::packed]]` namespace-qualified syntax is
accepted as an alias for legacy `packed`. `_Noreturn` (the C11/C23
_keyword_, not an attribute) is handled separately and is always
available.

`__has_attribute(name)` recognizes: `alias`, `aligned`, `cleanup`,
`const`, `constructor`, `deprecated`, `destructor`, `diagnose_if`,
`error`, `gcc_struct`, `gnu_inline`, `mode`, `ms_struct`, `noreturn`,
`packed`, `pure`, `reproducible`, `unsequenced`, `vector_size`,
`warning`, `weak` (this query list is independent of, though close to,
the implemented set above).

**Not implemented** (silently ignored — parsed and discarded, no
diagnostic): `format`, `nonnull`, `malloc`, `returns_nonnull`,
`sentinel`, `may_alias`, `artificial`, `naked`, `interrupt`,
`no_stack_protector`, `hot`, `cold`, `flatten`, `ifunc`, `optimize`,
`no_sanitize`, `fallthrough`, `unused`.

`__declspec(...)` is accepted only on Windows builds, and only as an
opaque parenthesized-content skip — no individual MS declspec keyword
(`dllexport`/`dllimport`/`novtable`/etc.) is separately recognized.

The C99 `_Pragma("string")` operator is accepted as a syntactic no-op
wherever attributes are parsed; it is consumed and discarded.

## `__builtin_*` functions

**Ordinary-call-syntax builtins** (type-checked like a normal
function call): `__builtin_abs`, `__builtin_add_overflow`,
`__builtin_add_overflow_p`, `__builtin_apply`, `__builtin_apply_args`,
`__builtin_bswap16`, `__builtin_bswap32`, `__builtin_bswap64`,
`__builtin_choose_expr`, `__builtin_classify_type`,
`__builtin_clrsb[l][l]`, `__builtin_clz[l][l]`,
`__builtin_constant_p`, `__builtin_copysign[f][l]`,
`__builtin_ctz[l][l]`, `__builtin_ffs[l][l]`,
`__builtin_fpclassify[f][l]`, `__builtin_frame_address`,
`__builtin_isinf[f][l]`, `__builtin_isfinite[f][l]`,
`__builtin_isnormal[f][l]`, `__builtin_labs`, `__builtin_llabs`,
`__builtin_longjmp`, `__builtin_memcmp`, `__builtin_memcpy`,
`__builtin_memset`, `__builtin_mul_overflow`,
`__builtin_mul_overflow_p`, `__builtin_parity[l][l]`,
`__builtin_popcount[l][l]`, `__builtin_prefetch`, `__builtin_return`,
`__builtin_return_address`, `__builtin_setjmp`,
`__builtin_signbit[f][l]`, `__builtin_strchr`, `__builtin_strcmp`,
`__builtin_strlen`, `__builtin_sub_overflow`,
`__builtin_sub_overflow_p`, `__builtin_thread_pointer`,
`__builtin_types_compatible_p`. (`__builtin_choose_expr` and
`__builtin_types_compatible_p` are resolved/const-folded at parse
time, not lowered in codegen.)

**Special-grammar builtins** (dedicated parsing, take a type or
`va_list` argument): `__builtin_offsetof`, `__builtin_va_start`,
`__builtin_va_arg`, `__builtin_va_arg_pack`,
`__builtin_va_arg_pack_len`, `__builtin_va_copy`, `__builtin_va_end`.

**Checked-arithmetic family** (sized `__builtin_{s,u}{add,sub,mul}{,l,ll}_overflow`):
`__builtin_sadd_overflow`, `__builtin_saddl_overflow`,
`__builtin_saddll_overflow`, `__builtin_uadd_overflow`,
`__builtin_uaddl_overflow`, `__builtin_uaddll_overflow`,
`__builtin_ssub_overflow`, `__builtin_ssubl_overflow`,
`__builtin_ssubll_overflow`, `__builtin_usub_overflow`,
`__builtin_usubl_overflow`, `__builtin_usubll_overflow`,
`__builtin_smul_overflow`, `__builtin_smull_overflow`,
`__builtin_smulll_overflow`, `__builtin_umul_overflow`,
`__builtin_umull_overflow`, `__builtin_umulll_overflow`.

**Recognized by name, not lexer-keyworded**: `__builtin_alloca`
(expands via `#define alloca(size) __builtin_alloca(size)`),
`__builtin_unreachable` (also drives the `-v -W` dead-code-elision
notice), the libm renames `__builtin_pow[f]`, `__builtin_fmax[f]`,
`__builtin_fmin[f]`, `__builtin_fma[f]`, `__builtin_fabs[f]`,
`__builtin_copysign[f]`, `__builtin_creal[f]`, `__builtin_cimag[f]`,
`__builtin_nextafter[f][l]` (rewritten to their non-`__builtin_` libm
names), `__builtin_cpu_supports`, `__builtin_object_size` and
`__builtin_dynamic_object_size` (see
[README.md#key-features](../README.md#key-features) for their exact
semantics — the latter reads glibc's malloc chunk header at runtime),
`__printf_chk`/`__vprintf_chk`/`__fprintf_chk`/`__vfprintf_chk`
(`_FORTIFY_SOURCE` shims). `__builtin_offsetof`, `__has_attribute`,
`__has_builtin`, `__has_include`, `__has_include_next` and
`__has_c_attribute` are handled as preprocessor pseudo-macros.

**Atomic builtins** — GCC "generic" `__atomic_*`: `__atomic_add_fetch`,
`__atomic_and_fetch`, `__atomic_clear`, `__atomic_compare_exchange[_n]`,
`__atomic_exchange[_n]`, `__atomic_fetch_add`, `__atomic_fetch_and`,
`__atomic_fetch_nand`, `__atomic_fetch_or`, `__atomic_fetch_sub`,
`__atomic_fetch_xor`, `__atomic_is_lock_free`, `__atomic_load[_n]`,
`__atomic_nand_fetch`, `__atomic_or_fetch`, `__atomic_signal_fence`,
`__atomic_store[_n]`, `__atomic_sub_fetch`, `__atomic_test_and_set`,
`__atomic_thread_fence`, `__atomic_xor_fetch` (the libatomic
`__atomic_<op>_<N>`, N=1/2/4/8/16, helper-symbol spelling is also
recognized and lowered to the same node). Legacy `__sync_*`:
`__sync_bool_compare_and_swap`, `__sync_fetch_and_add`,
`__sync_fetch_and_and`, `__sync_fetch_and_nand`,
`__sync_fetch_and_or`, `__sync_fetch_and_sub`, `__sync_fetch_and_xor`,
`__sync_lock_release`, `__sync_lock_test_and_set`,
`__sync_synchronize`, `__sync_val_compare_and_swap`.

**x86 SIMD intrinsics** — `__builtin_ia32_*`: a large name-dispatch
table covering SSE/SSE2/SSSE3/SSE4.x, the full AVX/AVX2 `*256` family,
and the AVX-512 `*512`/`*512_mask` family, plus `rdtsc`/`rdtscp` and
vector lane insert/extract. x86-only: on the ARM64 target any
`__builtin_ia32_*` name is a fatal
`__builtin_ia32_%s: not implemented on this target` error; an
unrecognized `__builtin_ia32_*` name on x86 is a fatal
`intrinsic not yet implemented` error (as opposed to the silent-ignore
behavior of unknown attributes). See
[README.md](../README.md#key-features) for the higher-level
`__attribute__((vector_size(N)))` NEON/SSE vector-type API most user
code should prefer over calling `__builtin_ia32_*` directly.

## `#pragma` directives

| Pragma                                                     | Behavior                                                                                                                 |
| ---------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------ |
| `#pragma once`                                             | Include-guard equivalent; scoped per translation unit.                                                                   |
| `#pragma pack(N)`, `pack(push[,N])`, `pack(pop)`, `pack()` | Struct packing alignment stack; bare `pack()` and `pack(0)` both reset to the compiler default.                          |
| `#pragma STDC FENV_ACCESS ON\|OFF\|DEFAULT`                | Sets the floating-point environment access mode.                                                                         |
| `#pragma push_macro("NAME")`                               | Saves NAME's current macro definition on an internal stack.                                                              |
| `#pragma pop_macro("NAME")`                                | Restores it.                                                                                                             |
| `#pragma unicode ScriptName`                               | Whitelists a Unicode script for the homoglyph/confusable-identifier checker (see [Warnings](#warnings-and-diagnostics)). |

Any other `#pragma` (e.g. `GCC diagnostic`, `GCC visibility`,
`message`, `comment`, `weak`, `pack(show)`, other `#pragma STDC ...`
forms) is tolerated and silently ignored — it is not a syntax error,
it simply has no effect.

## Predefined macros

rcc defines a GCC-compatible predefined-macro set (compiler identity
`__GNUC__`/`__VERSION__`, target triple, ABI/size macros
`__SIZEOF_*`/`__CHAR_BIT__`/`__LP64__`, every fixed-width-integer
`__<TYPE>_MAX__`/`__<TYPE>_C()` macro, IEEE-754 float/double/long
double/`_Float16/32/64/128`/`__bf16` limits, `_Decimal32/64/128`
limits, atomic lock-free feature macros, endianness macros, and ISO
conformance macros), plus rcc-specific macros:

| Macro                                                                       | Meaning                                                                                               |
| --------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------- |
| `__RCC__`                                                                   | Always `1` — rcc's self-identification macro (parallel to Clang's `__clang__`, tcc's `__TINYC__`).    |
| `__MUSL__`                                                                  | Defined when rcc itself was built against musl libc.                                                  |
| `__STDC_VERSION__`                                                          | Set from `-std=`, or left at the C23 baseline / undefined for `-std=c89`.                             |
| `__STRICT_ANSI__`                                                           | Defined only for an explicit strict (non-`gnu`) `-std=`.                                              |
| `__STDC_FENV_ACCESS__`                                                      | `1` if not already defined.                                                                           |
| `bool`, `__bool_true_false_are_defined`                                     | Macros, only under C23+ (`-std=` ≥ `202311L`).                                                        |
| `__OPTIMIZE__`                                                              | `1` when `-O1` or higher is active.                                                                   |
| `__USE_FORTIFY_LEVEL`                                                       | `0` if not already defined.                                                                           |
| `__has_include`, `__has_include_next`, `__has_c_attribute`, `__has_builtin` | Pseudo-macro markers; actual evaluation is special-cased in the preprocessor, not textual expansion.  |
| `__SSIZE_TYPE__`                                                            | `long int`.                                                                                           |
| `__COUNTER__`                                                               | Always expands to `1` (present only so `#ifdef __COUNTER__` gates pass — not a true per-use counter). |
| `__builtin_atomic_arith_add/sub/or`                                         | Redirected to `__atomic_{add,sub,or}_fetch` (libgit2/libgc compatibility).                            |
| `__APPLE__`, `__leading_underscore`, `__MACH__`                             | Only when rcc itself is host-compiled on Apple.                                                       |
| `__LLP64__`                                                                 | Only on `_WIN32` host builds.                                                                         |

## Plugins

A plugin is a shared object that rcc loads, and that looks at the
machine code of each file that rcc compiles. rcc itself is built
without them:

```sh
make plugins           # lib/rcc_plugin_NAME.so of each plugins/NAME/ (.dylib on macOS, .dll on Windows)
make check-plugins     # their tests
make install-plugins   # into rcc's library directory, next to rcc_lib.so
```

`make install` installs those that were built, too. rcc looks for
plugins in its library directory (`/usr/local/lib/rcc`; `lib/` for the
`rcc` of the build tree) and loads them only when they are asked for:

- `-fplugin=NAME` loads `rcc_plugin_NAME.so` from there, and
  `-fplugin=FILE` a file (a name with a directory, or with the
  extension of a plugin).
- `-WNAME-..`, `-Wno-NAME-..` and `-Werror=NAME-..` load
  `rcc_plugin_NAME.so` if there is one.
- Any other option that rcc does not know loads all that are there, to
  ask them whether it is theirs: `rcc --prove` works as it is.

An option of a plugin turns it on; without one a compile loads no
plugin and costs nothing. `rcc --plugins` lists them. Plugins are
experimental: how they are written may change between releases, and
rcc refuses one that was built for another interface.

The file of a plugin ends in `.so`, on macOS in `.dylib` and on Windows
in `.dll`. A DLL is linked with `-static`: it has the C and C++
libraries in it. To get the code of a C file, rcc runs `objdump`, which
on Windows comes with binutils (MSYS2).

### krampus: memory checks, and `--prove`

[KRAMPUS](https://github.com/chadbrewbaker/krampus) warns of memory
trouble at the line of the source. It looks at each file from two
sides: at the source as rcc parsed it, and at the code that rcc made of
it (or at a `.s` file as it is). What both sides see is said once.
With `--prove` an SMT solver (`z3`, which must be installed) tries to
prove for each function that its stack and what it asks of `malloc`,
`calloc` or `realloc` are bounded, and there is a warning where it
cannot.

```sh
rcc --prove -O2 -g main.c -o main   # --prove needs -O2 or higher
```

```
main.c:4: warning: memory not proved bounded: malloc() in g(). Cannot prove that malloc() is bounded: nothing here keeps the size at 16,777,216 bytes or less; it could be 16,777,224. Fix: check the size against a limit first, below zero too. [-Wkrampus-unproved]
main.c: note: 1 of 4 uses of memory proved bounded
```

| Option                | Meaning                                                                                |
| --------------------- | -------------------------------------------------------------------------------------- |
| `--krampus`           | The checks of the table below that are on by default.                                  |
| `--krampus=all`       | `--krampus`, and what is usual in C: the checks and cases marked "all".                |
| `--prove`             | `--krampus`, and warn where memory is not proved bounded. Needs `-O2` or higher.       |
| `--prove-stack=BYTES` | `--prove` with that bound for the stack of a function (default 262144).                |
| `--prove-heap=BYTES`  | `--prove` with that bound for one allocation (default 16777216).                       |
| `-Wkrampus-CHECK`     | Turn one check on, in all its cases. Without `--krampus` it is the only one that runs. |
| `-Wno-krampus-CHECK`  | Turn one check off.                                                                    |

Each warning ends in the option of its check, as `[-Wkrampus-copy]`.

| CHECK       | Warns of                                                                    | Seen in      | On with     |
| ----------- | --------------------------------------------------------------------------- | ------------ | ----------- |
| `gets`      | `gets`, which has no limit                                                  | source, code | `--krampus` |
| `copy`      | `strcpy`, `strcat`, `stpcpy`, `sprintf`, `vsprintf`, `wcscpy`, `wcscat`     | source, code | `--krampus` |
| `dynamic`   | stack of a computed size: `alloca`, `T a[n]`                                | source, code | `--krampus` |
| `ignored`   | a result that nobody looks at: `fclose(f);`, `write`, `rename`, `malloc` .. | source, code | `--krampus` |
| `byvalue`   | an argument of more than 16384 bytes passed by value                        | source       | `--krampus` |
| `recursion` | a function that can reach itself, also by way of others in the file         | source, code | `--krampus` |
| `balance`   | a stack pointer that is not restored on a way out                           | code         | `--krampus` |
| `grows`     | stack that is taken in a loop                                               | code         | `--krampus` |
| `below`     | reads and writes below the stack pointer                                    | code         | `--krampus` |
| `frame`     | more than 64 KB of stack in one function                                    | code         | `--krampus` |
| `unseen`    | the result of `malloc`, `fopen` .. used before it is checked                | code         | `--krampus` |
| `kernel`    | system calls by number, `syscall()`, `mmap` of a file (a note)              | code         | `--krampus` |
| `passed`    | a result of `fclose`, `write` .. that only the caller could look at         | code         | `--krampus` |
| `data`      | a loop over a pointer that ends only when the data says so                  | code         | all         |
| `alloc`     | allocation in a loop that frees nothing                                     | code         | all         |
| `unproved`  | stack or heap that z3 cannot prove bounded                                  | code         | `--prove`   |

- The checks of the source are exact at every `-O` and without `-g`:
  the line is that of the call. `(void)fclose(f);` says that a result
  is dropped on purpose, and there is no warning. Only the calls that
  KRAMPUS lists count, of the C library, POSIX and libuv: not those of
  a function that the file defines.
- `passed` is for a result that the function hands to its caller. With
  `--krampus` it is said of `fclose`, `fflush`, `fsync`, `rename`,
  `ftruncate`, `write` and `fwrite`, and not where the source shows
  that the function returns it (`return fclose(f);`); with
  `--krampus=all` or `-Wkrampus-passed` of every such call.
- The checks of the code see what the source does not show: what the
  compiler made of it, and hand-written assembly.
- `--prove` on a C file needs `-O2` or higher and is an error without
  (`--prove needs -O2 or higher`). The prover follows registers, not
  memory: below `-O2` values are read back from the stack, so a check
  of the size in the source is not seen and the allocation after it is
  not proved. Assembly files (`.s`, `.S`) are proved as they are.
- "Proved" holds for every input. What is not proved may still be fine:
  each function is looked at by itself, without what its callers know.
- With `-g` a warning of the code is at the line of the instruction,
  without it at the line of the function.
- `-Werror` makes errors of the warnings. `-save-temps` keeps the code
  that the plugin got as `<name>.plugins.s`.
- The code is read back from the object file with `objdump`, as for
  `-S`. Tested on x86-64 and arm64 Linux, and on x86-64 Windows, with
  its calling convention; `objdump.exe`, and for `--prove` `z3.exe`,
  must be in the `PATH` there.
- `KRAMPUS_SOLVER` names another solver command (default
  `z3 -t:3000 -smt2`).

The plugin is C++20 (rcc is not, and does not link it). The files of
KRAMPUS that it is built from are in `plugins/krampus/krampus/` (MIT),
at the commit that `COMMIT` there names, with `plugins/krampus/win64.patch`
(the calling convention of Windows, offered upstream) on top:
`sh plugins/krampus/update.sh` takes them from a newer one, and
`make plugins KRAMPUS=dir` builds with those of a checkout. The Fedora
and Debian package is `rcc-krampus`.

### Writing a plugin

A plugin is `plugins/NAME/` with C or C++ files that include
`src/plugin.h` and define one `RCC_PLUGIN`:

```c
#include "plugin.h"
#include <string.h>
static bool option(const char *arg) { return !strcmp(arg, "--count-calls"); }
static void code(const RccPluginCode *c) {
    int n = 0;
    for (const char *p = c->text; (p = strstr(p, "\tcall")); p++) n++;
    rcc_plugin_note(c->source, 0, n ? "has calls" : "has no calls");
}
RCC_PLUGIN = {.name = "calls", .about = "says whether a file calls anything", .option = option, .code = code};
```

`option` gets each option that rcc does not know and says whether it is
its own, which turns the plugin on. `code` gets the code of each input
file in GNU as syntax (AT&T on x86-64): functions, labels, calls and
jumps by symbol, and `.loc` for the lines. For a C file it also gets
what the parser saw of each function, before any optimization: its
line, its parameters and their sizes, and its calls, each with its
line and what becomes of the result. `rcc_plugin_warning`,
`rcc_plugin_error` and `rcc_plugin_note` report at a file and line; a
warning names its check, and `-WNAME-check` and `-Wno-NAME-check` come
to `option` like any other option. A plugin links nothing of rcc: rcc
hands it these functions when it loads it. `plugins/NAME/test.sh`, if
there, is run by `make check-plugins`, and `plugins/NAME/plugin.mk` is
included by the Makefile (`plugins/krampus/plugin.mk` sets
`PLUGIN_FLAGS_krampus` to an include path there).

## Environment variables

| Variable        | Effect                                                                                  |
| --------------- | --------------------------------------------------------------------------------------- |
| `RCC_ASM_DEBUG` | If set, dump the generated assembly text for every function to stderr as it is emitted. |

## ABI and target notes

- **x86-64 SystemV** (Linux/BSD/Darwin): no shadow space; standard
  amd64 calling convention; SSE2 (xmm0–xmm7) for float/double args;
  80-bit x87 long double (truncated to 64 bits on store).
- **x86-64 Windows**: 32-byte caller-allocated shadow space (elided
  for calls with ≤4 args); volatile/non-volatile register set per the
  Win64 ABI; 16-byte stack alignment; long double aliases `double`
  (SSE2).
- **ARM64 (AAPCS64)**: x29 frame pointer, x30 link register, x0–x7
  args/return, x8 indirect-result register, x9–x15 caller-saved,
  x19–x28 callee-saved, NEON v0–v7 for FP/SIMD args, variadic args on
  the stack, 16-byte stack alignment. ELF long double is a true
  128-bit quad passed in even-odd register pairs; Apple ARM64 long
  double is 8 bytes (aliases `double`).
- **Register allocator**: 8 general-purpose registers on x86-64
  (r10, r11, rbx, r12–r15, rsi), 12 on ARM64 (x10–x15, x19–x24); a
  simple first-fit bitmask allocator with no register-to-register
  spilling beyond a small set of predefined spill slots — see the
  `-W` register-spill warning above.
- **Bitfields**: GCC/System-V layout by default on non-Windows,
  MSVC layout by default on Windows; override with
  `-mms-bitfields`/`-mno-ms-bitfields` or the `ms_struct`/`gcc_struct`
  attributes.

## Known limitations

(See [README.md](../README.md#old-known-limitations) for the full,
up-to-date list, including the GNU-Assembler-≥2.45-with-Intel-syntax
workaround.) Notable unsupported constructs, intentionally skipped in
the torture-test suite rather than silently miscompiled:

- GNU nested functions with escaping function pointers: supported on
  Linux (x86-64 and ARM64) via a runtime trampoline written into the
  enclosing function's own stack frame; **not yet implemented on
  Darwin (Mach-O) or Windows (PE)**.
- VLA struct member `offsetof`: rcc stores VLA array members as fat
  pointers (size 16, align 8), giving different member offsets than
  GCC's flat in-struct layout.
- `__attribute__((scalar_storage_order(...)))`,
  `__attribute__((mode(...)))` beyond the integer-mode subset listed
  above.
- `-finstrument-functions` — use `perf` instead.
- Full `_Float16`/`_Float32`/`_Float64`/`_Float128` as distinct types
  (currently aliased to `float`/`double`/`long double`);
  `__STDC_IEC_60559_TYPES__`/`__STDC_DEC_FP__` feature macros not yet
  defined.

## Files

- `include/` — rcc's bundled minimal C standard library headers,
  installed to `$PREFIX/include/rcc` and searched automatically unless
  `-nostdinc` is given.
- `rcc_lib.so`/`rcc_lib.dll`, `lib/libdfp*` — runtime support
  libraries (the `_Decimal32/64/128` libbid/libdfp runtime, and the
  loadable-library form of rcc), installed to `$PREFIX/lib/rcc`.
- `$PREFIX/share/doc/rcc/` (Unix) / `$PREFIX/doc/` (Windows) —
  `README.md`, this file, and the test/benchmark reports, installed
  alongside the compiler.
- [`rcc.pod`](rcc.pod) — POD source for the `rcc(1)` man page;
  generate with `make man` (`pod2man docs/rcc.pod > docs/rcc.1`).
