/* _Decimal32/64/128 (IEEE 754-2008 decimal floating point, BID encoding).
 *
 * Before the decimal codegen existed, _Decimal32/64/128 were aliased to
 * float/double/long double: literals were converted to binary doubles at
 * lex time, so e.g. 0.1dd lost its exact decimal representation and
 * decimal arithmetic used binary FP. Now they are real types whose values
 * are IEEE 754-2008 BID bit patterns, every operation goes through the
 * bundled libbid runtime (lib/libdfp.a, __bid_*3/__bid_*2 calls), and
 * literals are folded exactly at compile time.
 *
 * All tests are pure decimal arithmetic/compare/cast — no printf of
 * decimal values (glibc's %Hf/%Df/%DDf hooks are not wired).
 */

typedef _Decimal32 D32;
typedef _Decimal64 D64;
typedef _Decimal128 D128;

static D64 add64(D64 a, D64 b) { return a + b; }
static D32 add32(D32 a, D32 b) { return a + b; }
static D128 add128(D128 a, D128 b) { return a + b; }
static D128 mul128(D128 a, D128 b) { return a * b; }

static int test_basics(void)
{
    D64 a = 1.25dd, b = 3.75dd;
    if (a + b != 5.0dd) return 1;
    if (b - a != 2.5dd) return 2;
    if (a * b != 4.6875dd) return 3;
    if (b / a != 3.0dd) return 4;
    return 0;
}

static int test_decimal32(void)
{
    D32 a = 1.5df, b = 2.25df;
    if (a + b != 3.75df) return 1;
    if (a * b != 3.375df) return 2;
    if (b / a != 1.5df) return 3;
    if (a > 1.4df && a < 1.6df) return 0;
    return 4;
}

static int test_decimal128(void)
{
    D128 c = 1.5dl, d = 2.5dl;
    if (c + d != 4.0dl) return 1;
    if (c * d != 3.75dl) return 2;
    if (3.75dl / 1.5dl != 2.5dl) return 3;
    if (mul128(1.5dl, 2.5dl) != 3.75dl) return 4;
    return 0;
}

static int test_compare(void)
{
    D64 x = 5.0dd, y = 3.0dd;
    if (!(x > y)) return 1;
    if (!(x >= 5.0dd)) return 2;
    if (!(x == 5.0dd)) return 3;
    if (!(y < x)) return 4;
    if (!(y <= 3.0dd)) return 5;
    if (!(x != y)) return 6;
    return 0;
}

static int test_casts(void)
{
    /* decimal -> int truncates toward zero */
    D64 d = 3.75dd;
    if ((long)d != 3) return 1;
    if ((int)(-3.75dd) != -3) return 2;
    /* int -> decimal */
    D64 e = 7;
    if (e != 7.0dd) return 3;
    D128 f = 42;
    if (f != 42.0dl) return 4;
    /* decimal <-> binary float */
    double g = (double)d;
    if (g != 3.75) return 5;
    D64 h = (D64)2.5;
    if (h != 2.5dd) return 6;
    /* decimal size changes */
    D128 i = (D128)d;
    if (i != 3.75dl) return 7;
    D32 j = (D32)d;
    if (j != 3.75df) return 8;
    return 0;
}

static int test_decimal128_trunc(void)
{
    /* _Decimal128 truncated DIRECTLY to _Decimal32/_Decimal64 -- a
     * separate codegen path from dd->sd (td source keeps the value in a
     * 16-byte slot instead of a GP register; ARM64's helper mis-copied
     * the truncated low word via a wrong register index). */
    D128 x = 3.75dl;
    D64 y = (D64)x;
    if (y != 3.75dd) return 1;
    D32 z = (D32)x;
    if (z != 3.75df) return 2;
    return 0;
}

static int test_decimal_bool(void)
{
    /* decimal -> _Bool: nonzero BID bits are truthy. */
    D32 a = 0.0df;
    D64 b = 1.5dd;
    D128 c = 0.0dl;
    D128 d = -2.5dl;
    _Bool ba = (_Bool)a;
    _Bool bb = (_Bool)b;
    _Bool bc = (_Bool)c;
    _Bool bd = (_Bool)d;
    if (ba) return 1;
    if (!bb) return 2;
    if (bc) return 3;
    if (!bd) return 4;
    return 0;
}

static int test_neg(void)
{
    D64 x = 1.25dd;
    if (-x != -1.25dd) return 1;
    if (-(-x) != x) return 2;
    D128 y = 2.5dl;
    if (-y != -2.5dl) return 3;
    return 0;
}

static int test_funcall(void)
{
    /* decimal32/64 pass in GP regs; decimal128 in 2 GP regs */
    if (add64(1.25dd, 3.75dd) != 5.0dd) return 1;
    if (add32(1.5df, 2.25df) != 3.75df) return 2;
    if (add128(1.5dl, 2.5dl) != 4.0dl) return 3;
    if (mul128(1.5dl, 2.5dl) != 3.75dl) return 4;
    return 0;
}

/* Integer and narrower-decimal operands convert to the decimal type:
 * x * 2 used the int's bits as a BID value (C23 6.3.1.8). */
static int test_mixed_int(void)
{
    D64 x = 1.5dd;
    int two = 2;
    unsigned u = 4;
    long long big = 3000000000LL;
    if (x * 2 != 3.0dd) return 1;
    if (2 * x != 3.0dd) return 2;
    if (x * two != 3.0dd) return 3;
    if (x / two != 0.75dd) return 4;
    if (30 / x != 20.0dd) return 5;
    if (x * u != 6.0dd) return 6;
    if (x * big != 4500000000.0dd) return 7;
    D32 f = 2.5df;
    if (f * 2 != 5.0df) return 8;
    if (f * x != 3.75dd) return 9;
    D128 q = 10.0dl;
    if (q / 4 != 2.5dl) return 10;
    if (q * f != 25.0dl) return 11;
    /* comparisons against integers */
    if (!(x * 2 == 3)) return 12;
    if (!(x < 2)) return 13;
    if (!(two > x)) return 14;
    if (q != 10) return 15;
    return 0;
}

/* compound assignment, ?:, assignment value, ++/-- */
static int test_assign_ops(void)
{
    D64 y = 1.5dd;
    int two = 2;
    y *= 4;
    if (y != 6.0dd) return 1;
    y /= two;
    if (y != 3.0dd) return 2;
    y += 1;
    if (y != 4.0dd) return 3;
    y -= 4u;
    if (y != 0.0dd) return 4;
    D32 a = 2.5df;
    a *= two;
    if (a != 5.0df) return 5;
    D128 q = 10.0dl;
    q -= 1;
    if (q != 9.0dl) return 6;
    D64 x = 1.5dd;
    if ((two ? x * 2 : 0) != 3.0dd) return 7;
    if ((!two ? x : 5) != 5.0dd) return 8;
    if ((two ? q * 2 : 0) != 18.0dl) return 9;
    D64 w;
    if ((w = x * 2) != 3.0dd) return 10;
    if ((y = 3) + 1 != 4.0dd) return 11;
    if (x++ != 1.5dd || x != 2.5dd) return 12;
    if (--x != 1.5dd || x != 1.5dd) return 13;
    D128 q2 = 2.5dl;
    if (q2-- != 2.5dl || q2 != 1.5dl) return 14;
    D64 v[2] = {1.5dd, 2.5dd};
    int i = 0;
    if (v[i++]++ != 1.5dd || i != 1 || v[0] != 2.5dd) return 15;
    return 0;
}

/* static initializers: decimal constant expressions fold at compile time */
static D64 g_mul = 7.5dd * 2, g_expr = -(1.25dd + 3) / 2, g_int = 4, g_narrow = 1.5df;
static D32 g_d32 = 2.5df * 4;
static D128 g_d128 = 10.5dl * 3 - 0.5dl;
static D64 g_arr[] = {1.5dd, 2, 3.0dd};
static struct { int i; D32 d; D128 t; } g_st = {1, 2.5df * 2, 7};

static int test_static_init(void)
{
    if (g_mul != 15.0dd) return 1;
    if (g_expr != -2.125dd) return 2;
    if (g_int != 4.0dd) return 3;
    if (g_narrow != 1.5dd) return 4;
    if (g_d32 != 10.0df) return 5;
    if (g_d128 != 31.0dl) return 6;
    if (g_arr[0] != 1.5dd || g_arr[1] != 2.0dd || g_arr[2] != 3.0dd) return 7;
    if (g_st.d != 5.0df || g_st.t != 7.0dl) return 8;
    static D64 local = 2.5dd * 2;
    if (local != 5.0dd) return 9;
    return 0;
}

int main(void)
{
    int rc;
    if ((rc = test_basics())) return rc;
    if ((rc = test_decimal32())) return 100 + rc;
    if ((rc = test_decimal128())) return 200 + rc;
    if ((rc = test_compare())) return 300 + rc;
    if ((rc = test_casts())) return 400 + rc;
    if ((rc = test_decimal128_trunc())) return 450 + rc;
    if ((rc = test_decimal_bool())) return 470 + rc;
    if ((rc = test_neg())) return 500 + rc;
    if ((rc = test_funcall())) return 600 + rc;
    if ((rc = test_mixed_int())) return 700 + rc;
    if ((rc = test_assign_ops())) return 800 + rc;
    if ((rc = test_static_init())) return 900 + rc;
    return 0;
}
