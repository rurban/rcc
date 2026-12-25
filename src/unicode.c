// SPDX-License-Identifier: LGPL-2.1-or-later
/*
  Minor parts derived from slimcc by fuhsnn.
  Optimized by Reini Urban 2026
  Secure identifier checking with the libu8ident 0.7 TR39 amalgam:
  u8ident-tr39.c and unitr39.h are verbatim copies from libu8ident.
*/

#include "rcc.h"
#if defined(__SSE2__)
#include <emmintrin.h>
#elif defined(__ARM_NEON)
#include <arm_neon.h>
#endif

// libu8ident_c as one translation unit with this glue. Its static utf8_len
// would clash with ours.
#define utf8_len u8id_utf8_len
#include "u8ident-tr39.c"
#undef utf8_len

// ===== Compiler-facing Unicode API =====

#define MASK(bits) (uint8_t)((1 << (bits)) - 1)
#define MASK2(bits, shift) (uint8_t)(MASK(bits) << (shift))

typedef struct {
    uint32_t first;
    uint32_t last;
} UTF32Range;

// clang-format off
// Math symbols allowed in C identifiers (universal character names)
// These augment the TR39 script-based ranges.
static UTF32Range math_start[] = {
  {0x2202, 0x2202},   {0x2207, 0x2207},   {0x221E, 0x221E},   {0x1D6C1, 0x1D6C1},
  {0x1D6DB, 0x1D6DB}, {0x1D6FB, 0x1D6FB}, {0x1D715, 0x1D715}, {0x1D735, 0x1D735},
  {0x1D74F, 0x1D74F}, {0x1D76F, 0x1D76F}, {0x1D789, 0x1D789}, {0x1D7A9, 0x1D7A9},
  {0x1D7C3, 0x1D7C3},
};

static UTF32Range math_cont[] = {
  {0xB2, 0xB3}, {0xB9, 0xB9}, {0x2070, 0x2070}, {0x2074, 0x207E}, {0x2080, 0x208E},
};
// clang-format on

int encode_utf8(char *buf, uint32_t c) {
    if (c <= 0x7F) {
        buf[0] = c;
        return 1;
    }

    if (c <= 0x7FF) {
        buf[0] = MASK2(2, 6) | (c >> 6);
        buf[1] = MASK2(1, 7) | (c & MASK(6));
        return 2;
    }

    if (c <= 0xFFFF) {
        buf[0] = MASK2(3, 5) | (c >> 12);
        buf[1] = MASK2(1, 7) | ((c >> 6) & MASK(6));
        buf[2] = MASK2(1, 7) | (c & MASK(6));
        return 3;
    }

    buf[0] = MASK2(4, 4) | (c >> 18);
    buf[1] = MASK2(1, 7) | ((c >> 12) & MASK(6));
    buf[2] = MASK2(1, 7) | ((c >> 6) & MASK(6));
    buf[3] = MASK2(1, 7) | (c & MASK(6));
    return 4;
}

// Read a UTF-8-encoded Unicode code point from a source file.
// We assume that source files are always in UTF-8.
uint32_t decode_utf8(char **new_pos, char *p) {
    if ((unsigned char)*p < 128) {
        *new_pos = p + 1;
        return *p;
    }

    char *start = p;
    int len = 0;
    uint32_t c = 0;

    if ((unsigned char)*p >= MASK2(4, 4)) {
        len = 4;
        c = *p & MASK(3);
    } else if ((unsigned char)*p >= MASK2(3, 5)) {
        len = 3;
        c = *p & MASK(4);
    } else if ((unsigned char)*p >= MASK2(2, 6)) {
        len = 2;
        c = *p & MASK(5);
    } else {
        error_at(start, "invalid UTF-8 sequence");
    }

    for (int i = 1; i < len; i++) {
        if ((unsigned char)p[i] >> 6 != MASK2(1, 1))
            error_at(start, "invalid UTF-8 sequence");
        c = (c << 6) | (p[i] & MASK(6));
    }

    *new_pos = p + len;
    return c;
}

static int compare_range(const void *key, const void *elem) {
    uint32_t c = *(const uint32_t *)key;
    const UTF32Range *r = elem;
    if (c < r->first)
        return -1;
    if (c > r->last)
        return 1;
    return 0;
}

static bool in_range(uint32_t c, UTF32Range *range, int len) {
    UTF32Range *result = bsearch(&c, range, len, sizeof(UTF32Range), compare_range);
    return result != NULL;
}
bool is32_ident1(uint32_t c) {
    return isTR39_start(c) ||
        in_range(c, math_start, sizeof(math_start) / sizeof(UTF32Range));
}

bool is32_ident2(uint32_t c) {
    return is32_ident1(c) ||
        isTR39_cont(c) ||
        in_range(c, math_cont, sizeof(math_cont) / sizeof(UTF32Range));
}
static bool u8ident_initialized = false;
// Greek was declared with `#pragma unicode Greek`
static bool u8ident_greek_allowed = false;

// No Latin letter in the identifier: only then a declared Greek may have
// letters which are confusable with Latin.
static bool u8ident_has_latin(const char *name, int len) {
    char *s = (char *)name;
    const char *e = name + len;
    while (s < e) {
        if (u8ident_get_script(dec_utf8(&s)) == SC_Latin)
            return true;
    }
    return false;
}

static void ensure_u8ident_init(void) {
    if (!u8ident_initialized) {
        u8ident_init(U8ID_PROFILE_TR39_4, U8ID_NFC, 0);
        u8ident_initialized = true;
    }
}

void u8ident_allow_script(const char *name) {
    ensure_u8ident_init();
    if (!strcmp(name, "reset")) {
        u8ident_free_ctx(0); // forgets the scripts of the default context
        u8ident_greek_allowed = false;
        return;
    }
    // the Recommended scripts: Latin .. Tibetan
    for (int scr = SC_Latin; scr < FIRST_EXCLUDED_SCRIPT; scr++) {
        if (!strcmp(name, u8ident_script_name(scr))) {
            u8ident_add_script((uint8_t)scr);
            if (scr == SC_Greek)
                u8ident_greek_allowed = true;
            return;
        }
    }
}

const char *u8ident_check_ident_align16(const char *name, int len) {
    // Fast path: pure ASCII identifiers are always valid (no homoglyph risk).
    // Scan using SIMD if available; fall back to scalar.
    bool has_non_ascii = false;
#if defined(__SSE2__)
    {
        const unsigned char *p = (const unsigned char *)name;
        int n = len;
        __m128i hi = _mm_set1_epi8((char)0x80);
        for (; n >= 16; p += 16, n -= 16) {
            __m128i v = _mm_loadu_si128((const __m128i *)p);
            if (_mm_movemask_epi8(_mm_and_si128(v, hi))) {
                has_non_ascii = true;
                break;
            }
        }
        if (!has_non_ascii)
            for (; n > 0; p++, n--)
                if (*p & 0x80) {
                    has_non_ascii = true;
                    break;
                }
    }
#elif defined(__ARM_NEON)
    {
        const unsigned char *p = (const unsigned char *)name;
        int n = len;
        for (; n >= 16; p += 16, n -= 16) {
            if (vmaxvq_u8(vld1q_u8(p)) >= 0x80) {
                has_non_ascii = true;
                break;
            }
        }
        if (!has_non_ascii)
            for (; n > 0; p++, n--)
                if (*p & 0x80) {
                    has_non_ascii = true;
                    break;
                }
    }
#else
    {
        const unsigned char *p = (const unsigned char *)name;
        for (int i = 0; i < len; i++)
            if (p[i] & 0x80) {
                has_non_ascii = true;
                break;
            }
    }
#endif
    if (!has_non_ascii) {
        // Pure ASCII: register Latin in context so later Cyrillic/etc. triggers
        // a script-mixing warning, then skip the full scan.
        ensure_u8ident_init();
        // codeql[cpp/local-variable-hides-global-variable]: local ptr from accessor u8ident_ctx(), not the global ctx[] pool
        struct ctx_t *ctx = u8ident_ctx();
        u8ident_begin_ctx(ctx); // drops the scripts of a rejected identifier
        if (!u8ident_has_script_ctx(SC_Latin, ctx))
            u8ident_add_script_ctx(SC_Latin, ctx);
        return NULL;
    }
    ensure_u8ident_init();
    enum u8id_errors ret = u8ident_check_buf(name, len, NULL);
    switch (ret) {
    case U8ID_ERR_SCRIPT:
    case U8ID_ERR_SCRIPTS: {
        static char msg[128];
        const char *sc = u8ident_failed_script_name(0);
        uint32_t cp = u8ident_failed_char(0);
        if (sc)
            snprintf(msg, sizeof(msg), "disallowed script %s (U+%04X) in identifier",
                     sc, cp);
        else
            snprintf(msg, sizeof(msg), "identifier mixes scripts in a confusable way");
        return msg;
    }
    case U8ID_ERR_COMBINE: return "identifier has invalid combining mark sequence";
    case U8ID_ERR_CONFUS:
        if (u8ident_greek_allowed && !u8ident_has_latin(name, len))
            return NULL;
        return "identifier contains confusable characters";
    case U8ID_EOK_WARN_CONFUS:
        return "identifier may contain confusable characters";
    default: return NULL;
    }
}
int utf8_len(char *str) {
    int count = 0;
    unsigned char *p = (unsigned char *)str;
    while (*p) {
        // Count only lead bytes (not continuation bytes 0x80-0xBF)
        if ((*p & 0xC0) != 0x80)
            count++;
        p++;
    }
    return count;
}
