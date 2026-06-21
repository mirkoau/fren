#include <stdio.h>
#include <wchar.h>
#include <math.h>
#include "calc.h"

#define ASSERT(cond, msg) do { \
    if (!(cond)) { \
        printf("  FAIL: %s (line %d)\n", msg, __LINE__); \
        fails++; \
    } \
} while(0)

/* Assert that `expr` evaluates and the result is within 1e-9 of `expect`. */
#define ASSERT_EVAL(expr, expect, msg) do { \
    double _v = 0.0; \
    bool _ok = calc_eval(expr, &_v); \
    ASSERT(_ok && fabs(_v - (expect)) < 1e-9, msg); \
} while(0)

/* Assert that `expr` is rejected (not a valid/complete math expression). */
#define ASSERT_REJECT(expr, msg) do { \
    double _v = 0.0; \
    ASSERT(!calc_eval(expr, &_v), msg); \
} while(0)

/* Assert that calc_format(value) produces exactly `expect`. */
#define ASSERT_FORMAT(value, expect, msg) do { \
    wchar_t _buf[64]; \
    calc_format((value), _buf, 64); \
    ASSERT(wcscmp(_buf, (expect)) == 0, msg); \
} while(0)

static int test_arithmetic_precedence(void)
{
    int fails = 0;
    printf("  test_arithmetic_precedence...\n");

    ASSERT_EVAL(L"2+2", 4.0, "2+2 = 4");
    ASSERT_EVAL(L"2+3*4", 14.0, "2+3*4 = 14");
    ASSERT_EVAL(L"(2+3)*4", 20.0, "(2+3)*4 = 20");
    ASSERT_EVAL(L"10-4-3", 3.0, "10-4-3 = 3 (left assoc)");

    return fails;
}

static int test_division_decimals(void)
{
    int fails = 0;
    printf("  test_division_decimals...\n");

    ASSERT_EVAL(L"7/2", 3.5, "7/2 = 3.5");
    ASSERT_EVAL(L"15*3.5", 52.5, "15*3.5 = 52.5");
    ASSERT_EVAL(L"0.1+0.2", 0.3, "0.1+0.2 = 0.3");

    return fails;
}

static int test_power(void)
{
    int fails = 0;
    printf("  test_power...\n");

    ASSERT_EVAL(L"2^10", 1024.0, "2^10 = 1024");
    ASSERT_EVAL(L"2^3^2", 512.0, "2^3^2 = 512 (right assoc)");

    return fails;
}

static int test_unary_negatives(void)
{
    int fails = 0;
    printf("  test_unary_negatives...\n");

    ASSERT_EVAL(L"-5+8", 3.0, "-5+8 = 3");
    ASSERT_EVAL(L"3*-2", -6.0, "3*-2 = -6");

    return fails;
}

static int test_percent(void)
{
    int fails = 0;
    printf("  test_percent...\n");

    ASSERT_EVAL(L"50%", 0.5, "50% = 0.5");
    ASSERT_EVAL(L"200*10%", 20.0, "200*10% = 20");
    ASSERT_EVAL(L"200+10%", 220.0, "200+10% = 220 (additive)");
    ASSERT_EVAL(L"200-10%", 180.0, "200-10% = 180 (additive)");
    ASSERT_EVAL(L"50% of 200", 100.0, "50% of 200 = 100");

    return fails;
}

static int test_whitespace(void)
{
    int fails = 0;
    printf("  test_whitespace...\n");

    ASSERT_EVAL(L"  2 +  2 ", 4.0, "whitespace tolerated");

    return fails;
}

static int test_errors_reject(void)
{
    int fails = 0;
    printf("  test_errors_reject...\n");

    ASSERT_REJECT(L"5/0", "div by zero -> false");
    ASSERT_REJECT(L"1/(1-1)", "div by zero via expr -> false");
    ASSERT_REJECT(L"9^9^9", "overflow -> false");

    return fails;
}

static int test_non_math_reject(void)
{
    int fails = 0;
    printf("  test_non_math_reject...\n");

    ASSERT_REJECT(L"firefox", "app name -> false");
    ASSERT_REJECT(L"7z", "7z -> false");
    ASSERT_REJECT(L"discord", "discord -> false");
    ASSERT_REJECT(L"7", "lone number -> false");
    ASSERT_REJECT(L"-5", "lone signed number -> false");
    ASSERT_REJECT(L"", "empty -> false");
    ASSERT_REJECT(L"2+", "trailing operator -> false");
    ASSERT_REJECT(L"2 2", "trailing garbage -> false");

    return fails;
}

static int test_formatting(void)
{
    int fails = 0;
    printf("  test_formatting...\n");

    ASSERT_FORMAT(4.0, L"4", "integral 4");
    ASSERT_FORMAT(-3.0, L"-3", "integral -3");
    ASSERT_FORMAT(220.0, L"220", "integral 220");
    ASSERT_FORMAT(0.3, L"0.3", "0.3 trimmed");
    ASSERT_FORMAT(1.0 / 3.0, L"0.3333333333", "1/3 -> 0.3333333333");

    return fails;
}

int test_calc_run(void)
{
    int fails = 0;
    printf("[calc]\n");

    fails += test_arithmetic_precedence();
    fails += test_division_decimals();
    fails += test_power();
    fails += test_unary_negatives();
    fails += test_percent();
    fails += test_whitespace();
    fails += test_errors_reject();
    fails += test_non_math_reject();
    fails += test_formatting();

    printf("[calc] %d failures\n\n", fails);
    return fails;
}
