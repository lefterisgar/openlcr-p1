#include "ui_text.h"

uint8_t ui_text_cells(const char *text)
{
    uint8_t cells = 0U;
    while (text[cells] != '\0' && cells < 255U) {
        ++cells;
    }
    return cells;
}

uint8_t ui_center_x_cells(uint8_t cells)
{
    if (cells > 21U) {
        return 0U;
    }
    uint8_t rem = (uint8_t)(21U - cells);
    uint8_t x = (uint8_t)((rem / 2U) * 6U);
    if ((rem & 1U) != 0U) {
        x = (uint8_t)(x + 3U);
    }
    return x;
}

uint8_t ui_format_u32(uint32_t value, char out[11])
{
    char rev[10];
    uint8_t n = 0U;
    if (value == 0UL) {
        rev[n++] = '0';
    } else {
        while (value != 0UL && n < 10U) {
            rev[n++] = (char)('0' + (value % 10UL));
            value /= 10UL;
        }
    }
    for (uint8_t i = 0U; i < n; ++i) {
        out[i] = rev[n - 1U - i];
    }
    out[n] = '\0';
    return n;
}

bool ui_text_same(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

void ui_text_copy(char *dst, const char *src, uint8_t cap)
{
    uint8_t i = 0U;
    while (i + 1U < cap && src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

void ui_text_append(char *dst, uint8_t *length, const char *src, uint8_t limit)
{
    uint8_t n = *length;
    while (n < limit && *src != '\0') {
        dst[n++] = *src++;
    }
    dst[n] = '\0';
    *length = n;
}

uint8_t ui_format_hex(char *dst, const uint8_t *data, uint8_t count)
{
    static const char hex[] = "0123456789ABCDEF";
    uint8_t n = 0U;
    for (uint8_t i = 0U; i < count; ++i) {
        uint8_t b = data[i];
        dst[n++] = hex[b >> 4];
        dst[n++] = hex[b & 0x0fU];
    }
    dst[n] = '\0';
    return n;
}

void ui_append_hex4(char *out, uint8_t *n, uint16_t value)
{
    static const char hex[] = "0123456789ABCDEF";
    out[(*n)++] = hex[(value >> 12) & 0x0fU];
    out[(*n)++] = hex[(value >> 8) & 0x0fU];
    out[(*n)++] = hex[(value >> 4) & 0x0fU];
    out[(*n)++] = hex[value & 0x0fU];
}
