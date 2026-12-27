#include "math.h"

uint32_t udivmod32(uint32_t dividend, uint32_t divisor, uint32_t *remainder)
{
    /* Stock has no zero-divisor shortcut: divisor 0 gives quotient
       0xFFFFFFFF and leaves the dividend as the remainder. */
    uint32_t quotient = 0;
    uint32_t rem = 0;
    for (uint32_t bit = 32UL; bit-- > 0UL;) {
        rem = (rem << 1) | ((dividend >> bit) & 1UL);
        if (rem >= divisor) {
            rem -= divisor;
            quotient |= (1UL << bit);
        }
    }
    if (remainder != 0) {
        *remainder = rem;
    }
    return quotient;
}

uint32_t udiv32(uint32_t dividend, uint32_t divisor)
{
    return udivmod32(dividend, divisor, 0);
}

uint32_t urem32(uint32_t dividend, uint32_t divisor)
{
    uint32_t remainder = 0;
    (void)udivmod32(dividend, divisor, &remainder);
    return remainder;
}

int32_t sdiv32(int32_t dividend, int32_t divisor)
{
    if (divisor == 0) {
        return 0;
    }
    uint32_t a = (dividend < 0) ? (uint32_t)(-(int64_t)dividend) : (uint32_t)dividend;
    uint32_t b = (divisor < 0) ? (uint32_t)(-(int64_t)divisor) : (uint32_t)divisor;
    uint32_t q = udiv32(a, b);
    return ((dividend < 0) != (divisor < 0)) ? -(int32_t)q : (int32_t)q;
}

uint32_t udiv64_32(uint64_t numerator, uint32_t denominator)
{
    if (denominator == 0UL) {
        return 0;
    }
    uint64_t rem = 0;
    uint32_t quotient = 0;
    for (int bit = 63; bit >= 0; --bit) {
        rem = (rem << 1) | ((numerator >> (uint32_t)bit) & 1ULL);
        if (rem >= denominator) {
            rem -= denominator;
            if (bit < 32) {
                quotient |= (1UL << (uint32_t)bit);
            }
        }
    }
    return quotient;
}

/* Full 32x32->64 multiply using 16-bit partial products only. */
static uint64_t mul32x32(uint32_t a, uint32_t b)
{
    uint32_t al = a & 0xffffUL;
    uint32_t ah = a >> 16;
    uint32_t bl = b & 0xffffUL;
    uint32_t bh = b >> 16;

    uint32_t p0 = al * bl;
    uint32_t p1 = al * bh;
    uint32_t p2 = ah * bl;
    uint32_t p3 = ah * bh;

    uint32_t mid = (p0 >> 16) + (p1 & 0xffffUL) + (p2 & 0xffffUL);
    uint32_t lo = (p0 & 0xffffUL) | (mid << 16);
    uint32_t hi = p3 + (p1 >> 16) + (p2 >> 16) + (mid >> 16);
    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

/* Portable 64-bit low product using 32-bit partial products. */
uint64_t lmul64(uint64_t a, uint64_t b)
{
    uint32_t a0 = (uint32_t)a;
    uint32_t a1 = (uint32_t)(a >> 32);
    uint32_t b0 = (uint32_t)b;
    uint32_t b1 = (uint32_t)(b >> 32);

    uint64_t p00 = mul32x32(a0, b0);
    uint64_t p01 = mul32x32(a0, b1);
    uint64_t p10 = mul32x32(a1, b0);
    uint32_t mid = (uint32_t)(p01 + p10);
    return p00 + ((uint64_t)mid << 32);
}
