/* Result formatting, diagrams and screen rendering.
 *
 * Layouts keep the familiar stock-style geometry (6x12 centered titles, data
 * rows near the bottom, green schematic symbols and coloured pin pads) while
 * fixing stock text/formatting defects, using the centralized English strings,
 * and avoiding redundant full-screen redraws.  Only clean C primitives from
 * lcd.c are used.
 */
#include "measure_extra.h"
#include "dht_decode.h"
#include "config.h"
#include "ui_strings.h"
#include "ir.h"
#include "lcd.h"
#include "math.h"
#include "measure.h"
#include "ui_assets.h"
#include "ui_text.h"

#define FG_WHITE 0xffffU
#define BG_BLACK 0x0000U
#define DIAGRAM_GREEN 0x07e0U
#define DIAGRAM_GRAY  0xa534U
#define PAD_LEFT_RED  0xf800U
#define PAD_RIGHT_AMB 0xfc21U
#define PAD_MID_BLUE  0x04dbU
#define PANEL_CYAN    0xaf3fU

static void text(uint8_t x, uint8_t y, const char *s)
{
    lcr_lcd_draw_text12(x, y, s, FG_WHITE, BG_BLACK);
}

static void title_centered(uint8_t y, const char *s)
{
    text(ui_center_x_cells(ui_text_cells(s)), y, s);
}

static void header_text(const char *title)
{
    title_centered(4U, title);
    lcr_lcd_fill_rect(0U, 18U, 128U, 1U, DIAGRAM_GRAY);
}

static void screen_header(const char *title)
{
    header_text(title);
}

static void stock_glyph_color(uint8_t x, uint8_t y, char c,
                              uint16_t fg, uint16_t bg)
{
    lcr_lcd_draw_char12(x, y, c, fg, bg);
}

static void stock_glyph(uint8_t x, uint8_t y, char c)
{
    stock_glyph_color(x, y, c, FG_WHITE, BG_BLACK);
}

static uint32_t p10_u32(uint8_t exp)
{
    static const uint32_t kPow10[7] = {
        1UL, 10UL, 100UL, 1000UL, 10000UL, 100000UL, 1000000UL
    };
    return (exp <= 6U) ? kPow10[exp] : kPow10[6];
}

/* Stock decimal_digit_count (0x0800B2F4) saturates at 7 digits. */
static uint8_t digit_count_u32(uint32_t value)
{
    if (value < 10UL) {
        return 1U;
    }
    if (value < 100UL) {
        return 2U;
    }
    if (value < 1000UL) {
        return 3U;
    }
    if (value < 10000UL) {
        return 4U;
    }
    if (value < 100000UL) {
        return 5U;
    }
    if (value < 1000000UL) {
        return 6U;
    }
    return 7U;
}

/* Stock sub_08005F50: fixed-width integer display (leading zero digits are
 * drawn as space glyphs; only the low `width` decimal digits are used). */
static void stock_int_right(uint8_t x, uint8_t y, uint32_t value, uint8_t width)
{
    bool started = false;
    for (uint8_t i = 0U; i < width; ++i) {
        uint32_t div = p10_u32((uint8_t)(width - 1U - i));
        uint8_t digit = (uint8_t)((value / div) % 10UL);
        if (!started) {
            if (i < (uint8_t)(width - 1U) && digit == 0U) {
                stock_glyph((uint8_t)(x + i * 6U), y, ' ');
                continue;
            }
            started = true;
        }
        stock_glyph((uint8_t)(x + i * 6U), y, (char)('0' + digit));
    }
}

/* One-decimal display: value is the already scaled integer (x10) truncated
 * to u16 and printed with a decimal point before the last digit.  Unlike the
 * original renderer, all glyphs share one baseline x coordinate (stock
 * shifted digits two pixels left, leaving uneven spacing around the point). */
static void stock_dec1(uint8_t x, uint8_t y, uint32_t value, uint8_t digits)
{
    uint16_t iv = (uint16_t)value;
    uint8_t width = (digits == 1U) ? 2U : digits;
    uint8_t pos = 0U;
    while (pos < width) {
        uint32_t div = p10_u32((uint8_t)(width - pos - 1U));
        uint8_t digit = (uint8_t)((iv / div) % 10U);
        if (pos == (uint8_t)(width - 1U)) {
            stock_glyph((uint8_t)(x + (uint8_t)(width - 1U) * 6U), y, '.');
            ++pos;
            ++width;
        }
        stock_glyph((uint8_t)(x + pos * 6U), y, (char)('0' + digit));
        ++pos;
    }
}

/* Stock sub_08005EB0: two-decimal display (f32 argument multiplied by 100,
 * truncated to u16; decimal point inserted before the final two digits). */
static void stock_dec2(uint8_t x, uint8_t y, uint32_t value, uint8_t digits)
{
    uint16_t iv = (uint16_t)value;
    uint8_t width = (digits == 1U || digits == 2U) ? 3U : digits;
    uint8_t pos = 0U;
    while (pos < width) {
        uint32_t div = p10_u32((uint8_t)(width - pos - 1U));
        uint8_t digit = (uint8_t)((iv / div) % 10U);
        if (width >= 2U && pos == (uint8_t)(width - 2U)) {
            stock_glyph((uint8_t)(x + (uint8_t)(width - 2U) * 6U), y, '.');
            ++pos;
            ++width;
        }
        stock_glyph((uint8_t)(x + pos * 6U), y, (char)('0' + digit));
        ++pos;
    }
}

/* Shared NPN/PNP/JFET/MOSFET/IGBT milli-unit formatter: raw integer with
 * the small unit while threshold_ref <= 1000; otherwise f32 value/1000
 * (truncated to two decimals) with the base unit.  Stock chooses the unit
 * x coordinate from the pre-decimal-slot width. */
static void draw_value_milli(uint8_t x, uint8_t y, uint32_t value,
                             const char *small_unit, const char *big_unit,
                             uint32_t threshold_ref)
{
    uint8_t digits = digit_count_u32(value);
    if (threshold_ref > 1000UL) {
        uint8_t width = (digits > 0U) ? (uint8_t)(digits - 1U) : 0U;
        stock_dec2(x, y, value / 10UL, width);
        text((uint8_t)(x + 6U * width + 8U), y, big_unit);
    } else {
        stock_int_right(x, y, value, digits);
        text((uint8_t)(x + 6U * digits + 2U), y, small_unit);
    }
}


/* -------- Green schematic drawing primitives (middle of screen) -------- */
static void line_color(int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                       uint16_t color)
{
    lcr_lcd_draw_line(x0, y0, x1, y1, color);
}

static void line(int16_t x0, int16_t y0, int16_t x1, int16_t y1)
{
    lcr_lcd_draw_line(x0, y0, x1, y1, DIAGRAM_GREEN);
}

/* Filled rounded rectangle in stock half-open coordinates [x0,x1) x [y0,y1). */
static void fill_rounded_rect(uint8_t x0, uint8_t y0, uint8_t x1, uint8_t y1,
                              uint8_t radius, uint16_t color)
{
    if (x1 <= x0 || y1 <= y0) {
        return;
    }
    uint8_t width = (uint8_t)(x1 - x0);
    uint8_t height = (uint8_t)(y1 - y0);
    for (uint8_t y = 0U; y < height; ++y) {
        uint8_t dy = (y < (uint8_t)(height - 1U - y)) ? y : (uint8_t)(height - 1U - y);
        uint8_t inset = 0U;
        if (radius != 0U && dy < radius) {
            inset = (uint8_t)((radius - dy + 1U) / 2U);
        }
        if (inset * 2U >= width) {
            continue;
        }
        lcr_lcd_fill_rect((uint8_t)(x0 + inset), (uint8_t)(y0 + y), (uint8_t)(width - inset * 2U), 1U, color);
    }
}

static void draw_pin_pad(uint8_t x0, uint8_t y0, uint16_t color, uint8_t role);

/* Stock 0x0800BD58 resistor connection diagram. */
static void diagram_resistor(uint8_t role_a, uint8_t role_b)
{
    line(46, 30, 83, 30);
    line(46, 37, 83, 37);
    line(46, 30, 46, 37);
    line(83, 30, 83, 38);
    line_color(15, 33, 46, 33, DIAGRAM_GRAY);
    line_color(15, 33, 15, 53, DIAGRAM_GRAY);
    line_color(83, 33, 114, 33, DIAGRAM_GRAY);
    line_color(114, 33, 114, 53, DIAGRAM_GRAY);
    uint8_t lo = (role_a <= role_b) ? role_a : role_b;
    uint8_t hi = (role_a <= role_b) ? role_b : role_a;
    draw_pin_pad(8U, 53U, PAD_LEFT_RED, lo);
    draw_pin_pad(107U, 53U, PAD_RIGHT_AMB, hi);
}

/* Stock 0x0800B340 inductor connection diagram: green four-peak coil from
 * x=43..83 between y=35 and y=28, gray leads x=13/113 down to y=55, and
 * red/amber role pads at (6,55)-(20,69) / (106,55)-(120,69). */
static void diagram_inductor(uint8_t role_a, uint8_t role_b)
{
    line(43, 35, 48, 28);
    line(48, 28, 53, 35);
    line(53, 35, 58, 28);
    line(58, 28, 63, 35);
    line(63, 35, 68, 28);
    line(68, 28, 73, 35);
    line(73, 35, 78, 28);
    line(78, 28, 83, 35);
    line_color(13, 35, 43, 35, DIAGRAM_GRAY);
    line_color(13, 35, 13, 55, DIAGRAM_GRAY);
    line_color(83, 35, 113, 35, DIAGRAM_GRAY);
    line_color(113, 35, 113, 55, DIAGRAM_GRAY);
    uint8_t lo = (role_a <= role_b) ? role_a : role_b;
    uint8_t hi = (role_a <= role_b) ? role_b : role_a;
    draw_pin_pad(6U, 55U, PAD_LEFT_RED, lo);
    draw_pin_pad(106U, 55U, PAD_RIGHT_AMB, hi);
}

static void draw_pad_number(uint8_t x, uint8_t y, uint8_t role,
                            uint16_t bg)
{
    char num[3];
    num[0] = (char)('0' + ((role + 1U) % 10U));
    num[1] = '\0';
    lcr_lcd_draw_text12(x, y, num, FG_WHITE, bg);
}

static void draw_pin_pad(uint8_t x0, uint8_t y0, uint16_t color, uint8_t role)
{
    fill_rounded_rect(x0, y0, (uint8_t)(x0 + 14U), (uint8_t)(y0 + 14U), 1U, color);
    draw_pad_number((uint8_t)(x0 + 4U), (uint8_t)(y0 + 1U), role, color);
}

/* Stock 0x08009B68 capacitor connection diagram: green plates, gray leads,
 * two colored pin pads showing the active role indices. */
static void diagram_capacitor(uint8_t role_left, uint8_t role_right)
{
    line(61, 28, 61, 41);
    line(62, 28, 62, 41);
    line(68, 28, 68, 41);
    line(69, 28, 69, 41);
    line_color(16, 34, 61, 34, DIAGRAM_GRAY);
    line_color(16, 34, 16, 54, DIAGRAM_GRAY);
    line_color(69, 34, 114, 34, DIAGRAM_GRAY);
    line_color(114, 34, 114, 54, DIAGRAM_GRAY);
    draw_pin_pad(9U, 54U, PAD_LEFT_RED, role_left);
    draw_pin_pad(107U, 54U, PAD_RIGHT_AMB, role_right);
}

/* -------- Stock symbol artwork and pin pads for semiconductor screens ------ */
static void fill_triangle(int16_t ax, int16_t ay, int16_t bx, int16_t by,
                          int16_t cx, int16_t cy, uint16_t color)
{
    int16_t min_x = ax;
    int16_t max_x = ax;
    int16_t min_y = ay;
    int16_t max_y = ay;
    if (bx < min_x) min_x = bx;
    if (bx > max_x) max_x = bx;
    if (cx < min_x) min_x = cx;
    if (cx > max_x) max_x = cx;
    if (by < min_y) min_y = by;
    if (by > max_y) max_y = by;
    if (cy < min_y) min_y = cy;
    if (cy > max_y) max_y = cy;
    if (min_x < 0) min_x = 0;
    if (min_y < 0) min_y = 0;
    if (max_x > 127) max_x = 127;
    if (max_y > 127) max_y = 127;

    int32_t area = (int32_t)(bx - ax) * (int32_t)(cy - ay)
                 - (int32_t)(by - ay) * (int32_t)(cx - ax);
    if (area == 0) {
        return;
    }
    for (int16_t y = min_y; y <= max_y; ++y) {
        int16_t run_start = -1;
        for (int16_t x = min_x; x <= max_x; ++x) {
            int32_t w0 = (int32_t)(bx - ax) * (int32_t)(y - ay)
                       - (int32_t)(by - ay) * (int32_t)(x - ax);
            int32_t w1 = (int32_t)(cx - bx) * (int32_t)(y - by)
                       - (int32_t)(cy - by) * (int32_t)(x - bx);
            int32_t w2 = (int32_t)(ax - cx) * (int32_t)(y - cy)
                       - (int32_t)(ay - cy) * (int32_t)(x - cx);
            bool inside = (area > 0) ? (w0 >= 0 && w1 >= 0 && w2 >= 0)
                                     : (w0 <= 0 && w1 <= 0 && w2 <= 0);
            if (inside) {
                if (run_start < 0) {
                    run_start = x;
                }
            } else if (run_start >= 0) {
                lcr_lcd_fill_rect((uint8_t)run_start, (uint8_t)y,
                                  (uint8_t)(x - run_start), 1U, color);
                run_start = -1;
            }
        }
        if (run_start >= 0) {
            lcr_lcd_fill_rect((uint8_t)run_start, (uint8_t)y,
                              (uint8_t)(max_x - run_start + 1), 1U, color);
        }
    }
}

static void symbol_pad(int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                       uint16_t color, uint8_t digit_x, uint8_t digit_y,
                       uint8_t role)
{
    fill_rounded_rect((uint8_t)x0, (uint8_t)y0, (uint8_t)(x1 + 1),
                      (uint8_t)(y1 + 1), 1U, color);
    char digit[2];
    digit[0] = (char)('0' + ((role + 1U) % 10U));
    digit[1] = '\0';
    lcr_lcd_draw_text12(digit_x, digit_y, digit, FG_WHITE, color);
}

static void symbol_role_text(uint8_t x, uint8_t y, const char *label)
{
    text(x, y, label);
}

/* Stock 0x08006164 (NPN) / 0x080063ec (PNP) BJT symbols. */
static void symbol_bjt(bool pnp)
{
    const uint8_t *roles = pnp ? g_measure.roles770 : g_measure.roles754;
    line(45, 59, 60, 59);
    line(60, 49, 60, 69);
    line(60, 59, 71, 48);
    line(71, 48, 71, 39);
    line(71, 39, 81, 39);
    line(60, 59, 71, 70);
    line(71, 70, 71, 79);
    line(71, 79, 81, 79);
    if (pnp) {
        fill_triangle(63, 62, 70, 63, 64, 69, DIAGRAM_GREEN);
    } else {
        fill_triangle(63, 67, 68, 60, 70, 68, DIAGRAM_GREEN);
    }
    symbol_role_text(50, 48, "B");
    symbol_role_text(71, 26, "C");
    symbol_role_text(63, 71, "E");
    symbol_pad(31, 52, 45, 66, PAD_LEFT_RED, pnp ? 36U : 35U, 53U, roles[0]);
    symbol_pad(81, 32, 95, 46, PAD_RIGHT_AMB, pnp ? 86U : 85U, 33U, roles[1]);
    symbol_pad(81, 72, 95, 86, 0x04dbU, pnp ? 86U : 85U, 73U, roles[2]);
}

/* Stock 0x0800ae14 N/P MOSFET symbol (body diode orientation follows type). */
static void symbol_mosfet(bool pnp)
{
    const uint8_t *roles = pnp ? g_measure.roles770 : g_measure.roles754;
    line(45, 78, 45, 48);
    line(45, 78, 35, 78);
    line(50, 48, 50, 56);
    line(50, 52, 60, 52);
    line(60, 52, 60, 37);
    line(50, 59, 50, 67);
    line(50, 63, 60, 63);
    line(60, 59, 60, 87);
    line(50, 70, 50, 78);
    line(50, 74, 61, 74);
    line(60, 37, 74, 37);
    line(61, 87, 74, 87);
    line(70, 37, 70, 87);
    symbol_role_text(37, 65, "G");
    symbol_pad(21, 71, 35, 85, PAD_LEFT_RED, 25U, 72U, roles[0]);
    symbol_role_text(52, 81, "S");
    symbol_pad(74, 80, 88, 94, 0x04dbU, 79U, 81U, roles[2]);
    symbol_role_text(52, 33, "D");
    symbol_pad(74, 30, 88, 44, PAD_RIGHT_AMB, 79U, 31U, roles[1]);
    if (pnp) {
        fill_triangle(60, 63, 55, 68, 55, 58, DIAGRAM_GREEN);
        line(66, 65, 74, 65);
        fill_triangle(65, 58, 75, 58, 70, 64, DIAGRAM_GREEN);
    } else {
        fill_triangle(55, 63, 60, 68, 60, 58, DIAGRAM_GREEN);
        line(66, 57, 74, 57);
        fill_triangle(65, 64, 75, 64, 70, 58, DIAGRAM_GREEN);
    }
}

/* Stock 0x0800a6d8 (N-JFET) / 0x0800abf4 (P-JFET) symbols. */
static void symbol_jfet(bool pnp)
{
    const uint8_t *roles = pnp ? g_measure.roles770 : g_measure.roles754;
    if (pnp) {
        line(42, 57, 60, 57);
        fill_triangle(48, 57, 54, 63, 54, 51, DIAGRAM_GREEN);
        line(60, 44, 60, 71);
        symbol_role_text(48, 40, "G");
        symbol_pad(28, 50, 42, 64, PAD_RIGHT_AMB, 32U, 51U, roles[0]);
    } else {
        line(41, 57, 60, 57);
        fill_triangle(50, 62, 55, 57, 50, 52, DIAGRAM_GREEN);
        symbol_role_text(49, 39, "G");
        line(60, 44, 60, 71);
        symbol_pad(27, 50, 41, 64, PAD_RIGHT_AMB, 31U, 51U, roles[0]);
    }
    line(60, 50, 75, 50);
    line(75, 50, 75, 37);
    line(75, 37, 90, 37);
    symbol_role_text(78, 42, "S");
    symbol_pad(90, 30, 104, 44, 0x04dbU, 95U, 31U, roles[2]);
    line(60, 64, 75, 64);
    line(75, 64, 75, 77);
    line(75, 77, 90, 77);
    symbol_role_text(78, 64, "D");
    symbol_pad(90, 70, 104, 84, PAD_LEFT_RED, 95U, 71U, roles[1]);
}

/* Stock 0x0800a8f4 N/P IGBT symbol. */
static void symbol_igbt(bool pnp)
{
    const uint8_t *roles = pnp ? g_measure.roles770 : g_measure.roles754;
    line(43, 65, 58, 65);
    line(58, 45, 58, 65);
    line(62, 45, 62, 65);
    symbol_role_text(52, 68, "G");
    symbol_pad(29, 58, 43, 72, PAD_LEFT_RED, 33U, 60U, roles[0]);
    line(62, 55, 72, 45);
    line(72, 45, 82, 45);
    line(82, 30, 82, 80);
    line(82, 30, 92, 30);
    line(82, 80, 92, 80);
    symbol_role_text(73, 30, "C");
    symbol_pad(92, 23, 106, 37, 0x04dbU, 96U, 24U, roles[2]);
    symbol_role_text(73, 70, "E");
    symbol_pad(92, 73, 106, 87, PAD_RIGHT_AMB, 96U, 74U, roles[1]);
    line(62, 55, 72, 65);
    line(72, 65, 82, 65);
    if (pnp) {
        line(77, 60, 87, 60);
        fill_triangle(77, 53, 87, 53, 82, 58, DIAGRAM_GREEN);
        fill_triangle(65, 65, 71, 59, 65, 58, DIAGRAM_GREEN);
    } else {
        line(77, 52, 87, 52);
        fill_triangle(77, 58, 87, 58, 82, 53, DIAGRAM_GREEN);
        fill_triangle(65, 64, 71, 58, 72, 65, DIAGRAM_GREEN);
    }
}

/* Stock 0x08009ef4 SCR symbol. */
static void symbol_scr(void)
{
    const uint8_t *roles = g_measure.roles754;
    line(45, 42, 79, 42);
    fill_triangle(53, 47, 58, 42, 53, 37, DIAGRAM_GREEN);
    line(65, 28, 65, 57);
    line(65, 49, 71, 55);
    line(71, 55, 71, 67);
    line(71, 67, 81, 67);
    symbol_role_text(81, 76, "G");
    symbol_pad(81, 60, 95, 74, 0x04dbU, 86U, 61U, roles[0]);
    symbol_role_text(79, 20, "K");
    symbol_pad(79, 35, 93, 49, PAD_LEFT_RED, 84U, 36U, roles[2]);
    symbol_role_text(31, 51, "A");
    symbol_pad(31, 35, 45, 49, PAD_RIGHT_AMB, 35U, 36U, roles[1]);
}

/* Stock 0x08009cbc TRIAC symbol. */
static void symbol_triac(void)
{
    const uint8_t *roles = g_measure.roles754;
    line(45, 45, 60, 45);
    line(60, 31, 60, 63);
    fill_triangle(60, 59, 67, 52, 60, 45, DIAGRAM_GREEN);
    line(68, 25, 68, 60);
    fill_triangle(61, 35, 68, 42, 68, 28, DIAGRAM_GREEN);
    line(68, 45, 92, 45);
    line(68, 50, 74, 56);
    line(74, 56, 74, 67);
    line(74, 67, 88, 67);
    symbol_role_text(31, 25, "T2");
    symbol_pad(31, 38, 45, 52, 0x04dbU, 35U, 38U, roles[1]);
    symbol_role_text(92, 25, "T1");
    symbol_pad(92, 38, 106, 52, PAD_LEFT_RED, 96U, 39U, roles[2]);
    symbol_role_text(88, 76, "G");
    symbol_pad(88, 59, 102, 74, PAD_RIGHT_AMB, 92U, 61U, roles[0]);
}


/* Stock 0x0800E98C dual-resistance diagram (two resistors and three pads).
 * The three label arguments are the already-incremented role digits 1..3
 * passed by the dispatch role-selection logic (5f50 width-1 prints them
 * verbatim). */
static void diagram_dual_resistor(uint8_t label_left, uint8_t label_mid,
                                  uint8_t label_right)
{
    line(35, 28, 55, 28);
    line(35, 35, 55, 35);
    line(35, 28, 35, 35);
    line(55, 28, 55, 36);
    line(35, 29, 35, 34);
    line_color(15, 31, 35, 31, DIAGRAM_GRAY);
    line_color(15, 31, 15, 51, DIAGRAM_GRAY);
    line_color(95, 31, 115, 31, DIAGRAM_GRAY);
    line_color(115, 31, 115, 51, DIAGRAM_GRAY);
    line_color(55, 31, 75, 31, DIAGRAM_GRAY);
    line_color(65, 31, 65, 51, DIAGRAM_GRAY);
    line(75, 28, 95, 28);
    line(75, 35, 95, 35);
    line(75, 28, 75, 35);
    line(95, 28, 95, 36);
    fill_rounded_rect(8U, 51U, 22U, 65U, 1U, PAD_LEFT_RED);
    fill_rounded_rect(108U, 51U, 122U, 65U, 1U, PAD_RIGHT_AMB);
    fill_rounded_rect(58U, 51U, 72U, 65U, 1U, PAD_MID_BLUE);
    stock_glyph_color(12U, 52U, (char)('0' + (label_left % 10U)),
                      FG_WHITE, PAD_LEFT_RED);
    stock_glyph_color(62U, 52U, (char)('0' + (label_mid % 10U)),
                      FG_WHITE, PAD_MID_BLUE);
    stock_glyph_color(112U, 52U, (char)('0' + (label_right % 10U)),
                      FG_WHITE, PAD_RIGHT_AMB);
}

/* Stock 0x0800A220 single-diode connection diagram.  The left pad shows
 * role+8 and the right pad role+9 from the selected candidate slot. */
static void diagram_diode(uint8_t role_left, uint8_t role_right)
{
    line(50, 38, 83, 38);
    line(60, 33, 60, 43);
    fill_triangle(61, 38, 67, 44, 67, 32, DIAGRAM_GREEN);
    line_color(15, 38, 50, 38, DIAGRAM_GRAY);
    line_color(15, 38, 15, 58, DIAGRAM_GRAY);
    draw_pin_pad(8U, 58U, PAD_LEFT_RED, role_left);
    line_color(83, 38, 113, 38, DIAGRAM_GRAY);
    line_color(113, 38, 113, 58, DIAGRAM_GRAY);
    draw_pin_pad(106U, 58U, PAD_MID_BLUE, role_right);
}

/* Stock 0x0800A370 two-diode connection diagram.  The stock helper resolves
 * the shared probe and both diode orientations from the two candidate role
 * pairs; the first matching branch determines the pad labels and symbols. */
static void diagram_dual_diode(uint8_t a9, uint8_t a8, uint8_t b9, uint8_t b8)
{
    line_color(17, 33, 32, 33, DIAGRAM_GRAY);
    line_color(57, 33, 67, 33, DIAGRAM_GRAY);
    line_color(92, 33, 107, 33, DIAGRAM_GRAY);
    line_color(17, 33, 17, 63, DIAGRAM_GRAY);
    line_color(62, 33, 62, 63, DIAGRAM_GRAY);
    line_color(107, 33, 107, 63, DIAGRAM_GRAY);

    uint8_t shared = 0U;
    uint8_t left_role = 0U;
    uint8_t right_role = 0U;
    bool left_is_l1 = true;
    bool right_is_r1 = true;
    if (a9 == b9) {
        shared = a9;
        left_role = a8;
        right_role = b8;
    } else if (a9 == b8) {
        shared = a9;
        left_role = a8;
        right_role = b9;
        left_is_l1 = true;
        right_is_r1 = false;
    } else if (a8 == b9) {
        shared = a8;
        left_role = a9;
        right_role = b8;
        left_is_l1 = false;
        right_is_r1 = true;
    } else if (a8 == b8) {
        shared = a8;
        left_role = a9;
        right_role = b9;
        left_is_l1 = false;
        right_is_r1 = false;
    }

    if (left_is_l1) {
        line(41, 28, 41, 38);
        fill_triangle(43, 33, 48, 38, 48, 28, DIAGRAM_GREEN);
    } else {
        line(50, 28, 50, 38);
        fill_triangle(48, 33, 43, 38, 43, 28, DIAGRAM_GREEN);
    }
    if (right_is_r1) {
        line(83, 28, 83, 38);
        fill_triangle(81, 33, 76, 38, 76, 28, DIAGRAM_GREEN);
    } else {
        line(74, 28, 74, 38);
        fill_triangle(76, 33, 81, 38, 81, 28, DIAGRAM_GREEN);
    }
    line(32, 33, 57, 33);
    line(67, 33, 92, 33);
    uint16_t right_color = (left_role == right_role) ? PAD_LEFT_RED : PAD_RIGHT_AMB;
    fill_rounded_rect(10U, 63U, 24U, 77U, 1U, PAD_LEFT_RED);
    fill_rounded_rect(55U, 63U, 69U, 77U, 1U, PAD_MID_BLUE);
    fill_rounded_rect(100U, 63U, 114U, 77U, 1U, right_color);
    stock_glyph_color(14U, 64U, (char)('0' + ((left_role + 1U) % 10U)),
                      FG_WHITE, PAD_LEFT_RED);
    stock_glyph_color(59U, 64U, (char)('0' + ((shared + 1U) % 10U)),
                      FG_WHITE, PAD_MID_BLUE);
    stock_glyph_color(104U, 64U, (char)('0' + ((right_role + 1U) % 10U)),
                      FG_WHITE, right_color);
}

/* Stock 0x0800EC0C Zener regulator symbol (K/A pads and breakdown icon). */
static void symbol_zener(void)
{
    lcr_lcd_fill_rect(43U, 45U, 39U, 1U, DIAGRAM_GREEN);
    line(54, 35, 57, 39);
    line(57, 39, 57, 45);
    line(57, 45, 57, 51);
    line(57, 51, 61, 55);
    fill_triangle(61, 45, 66, 50, 66, 40, DIAGRAM_GREEN);
    line_color(18, 45, 48, 45, DIAGRAM_GRAY);
    line_color(18, 45, 18, 70, DIAGRAM_GRAY);
    line_color(82, 45, 112, 45, DIAGRAM_GRAY);
    line_color(112, 45, 112, 70, DIAGRAM_GRAY);
    fill_rounded_rect(11U, 70U, 25U, 84U, 1U, PAD_LEFT_RED);
    fill_rounded_rect(105U, 70U, 119U, 84U, 1U, PAD_LEFT_RED);
    text(14U, 71U, "K");
    text(108U, 71U, "A");
}

/* Screen cache: lets the identification/status screen redraw only its top
 * text rows when the backdrop is already on the panel.  Any full-screen
 * clear or an external screen (menu) calls ui_invalidate_cache(). */
static uint8_t g_id_cache;
static bool g_id_cache_valid;
static uint32_t g_result_key;
static bool g_result_key_valid;
static bool g_ir_result_drawn;
static uint8_t g_ir_result_protocol;
static uint8_t g_ir_result_repeat;
static uint16_t g_ir_result_address;
static uint16_t g_ir_result_command;
static uint8_t g_ir_result_data[4];
static uint8_t g_ir_info_valid;
static uint8_t g_ir_info_layout;
static char g_ir_info_lines[6][24];
static uint8_t g_ir_history_valid;
static uint8_t g_ir_history_nonempty;
static char g_ir_history_lines[5][24];

enum {
    RK_NPN = 1, RK_JFET, RK_MOSFET, RK_IGBT, RK_DIODE, RK_DUAL_DIODE,
    RK_CAP, RK_INDUCTOR, RK_RES, RK_DUAL_RES, RK_THYRISTOR
};

static uint32_t result_key(uint8_t type, uint32_t bits)
{
    return ((uint32_t)type << 24) | (bits & 0x00ffffffUL);
}

static void reset_screen_cache(void)
{
    g_id_cache_valid = false;
    g_result_key_valid = false;
    g_ir_result_drawn = false;
    g_ir_info_valid = 0U;
    g_ir_history_valid = 0U;
}

void ui_invalidate_cache(void)
{
    reset_screen_cache();
}

static void clear_screen(void)
{
    lcr_lcd_clear(BG_BLACK);
    reset_screen_cache();
}

/* Result screens keep their title/diagram above the value rows.  When the
 * same layout is redrawn (repeated measurement of the same component/roles),
 * only the value region is cleared and the dynamic rows are redrawn.  The
 * first cleared row can be narrowed so a symbol pad that reaches that row
 * survives (IGBT); all other rows clear the full width. */
static bool result_begin_clear(uint32_t key, uint8_t value_y, uint8_t top_width)
{
    if (g_result_key_valid && key == g_result_key) {
        lcr_lcd_fill_rect(0U, value_y, top_width, 1U, BG_BLACK);
        if ((uint8_t)(value_y + 1U) < 128U) {
            lcr_lcd_fill_rect(0U, (uint8_t)(value_y + 1U), 128U,
                              (uint8_t)(127U - value_y), BG_BLACK);
        }
        return false;
    }
    clear_screen();
    g_result_key = key;
    g_result_key_valid = true;
    return true;
}

static bool result_begin(uint32_t key, uint8_t value_y)
{
    return result_begin_clear(key, value_y, 128U);
}

/* Encode the three role digits used by transistor/thyristor symbols. */
static uint32_t roles_key(const uint8_t *roles)
{
    return (uint32_t)(roles[0] & 3U)
         | ((uint32_t)(roles[1] & 3U) << 2)
         | ((uint32_t)(roles[2] & 3U) << 4);
}

static void draw_warning_green(void)
{
    lcr_lcd_draw_bitmap(58, 45, g_ui_warning_bits, 14, 22,
                        DIAGRAM_GREEN, BG_BLACK, true);
}

/* Stock MOSFET Rds field (0x0800D838 path): divmod(res[1], 10) with the
 * stock decimal coordinates and single-digit leading-zero layout. */
static void draw_mosfet_rds(uint16_t value)
{
    uint8_t digits = digit_count_u32(value);
    if (digits == 1U) {
        stock_int_right(31U, 113U, 0UL, 1U);
        text(38U, 113U, ".");
        stock_int_right(42U, 113U, value % 10U, 1U);
        text(50U, 113U, STR_UNIT_OHM);
        return;
    }
    uint32_t quotient = udiv32(value, 10UL);
    stock_int_right(31U, 113U, quotient, (uint8_t)(digits - 1U));
    uint8_t pos = (uint8_t)(digits * 6U);
    text((uint8_t)(pos + 26U), 113U, ".");
    stock_int_right((uint8_t)(pos + 30U), 113U, value % 10U, 1U);
    text((uint8_t)(pos + 38U), 113U, STR_UNIT_OHM);
}

/* --------------------------- Result renderers --------------------------- */
/* Shared milli-unit voltage/current formatter for the transistor screens:
 * values <= 1000 are printed raw with the small unit, larger values are
 * scaled by 1000 with two decimals and the base unit.  One consistent layout
 * is used on every row (stock had per-branch unit offsets). */
static void draw_jfet_gate(uint8_t y, uint32_t value)
{
    if (value > 1000UL) {
        uint8_t width = (uint8_t)(digit_count_u32(value) - 1U);
        stock_dec2(89U, y, value / 10UL, width);
        text((uint8_t)(89U + 6U * width + 8U), y, "V");
    } else {
        uint8_t digits = digit_count_u32(value);
        stock_int_right(89U, y, value, digits);
        text((uint8_t)(89U + 6U * digits + 2U), y, "mV");
    }
}

static void render_npn(bool pnp)
{
    const uint32_t *res = pnp ? g_measure.res770 : g_measure.res754;
    const uint8_t *roles = pnp ? g_measure.roles770 : g_measure.roles754;
    bool full = result_begin(result_key(RK_NPN,
                                        (pnp ? 0x40U : 0U) | roles_key(roles)), 87U);
    if (full) {
        screen_header(pnp ? STR_PNP_TRANSISTOR : STR_NPN_TRANSISTOR);
        symbol_bjt(pnp);
    }

    text(5U, 87U, STR_HFE);
    uint32_t hfe = udiv32(res[0], 100UL);
    stock_int_right(30U, 87U, hfe, digit_count_u32(hfe));

    text(5U, 100U, STR_IE);
    draw_value_milli(24U, 100U, res[2], "uA", "mA", res[2]);

    text(5U, 113U, STR_UBE);
    draw_value_milli(30U, 113U, res[1], "mV", "V", res[1]);
}

static void render_jfet(bool pnp)
{
    const uint32_t *res = pnp ? g_measure.res770 : g_measure.res754;
    const uint8_t *roles = pnp ? g_measure.roles770 : g_measure.roles754;
    bool full = result_begin(result_key(RK_JFET,
                                        (pnp ? 0x40U : 0U) | roles_key(roles)), 87U);
    if (full) {
        screen_header(pnp ? STR_P_JFET : STR_N_JFET);
        symbol_jfet(pnp);
    }

    text(5U, 87U, STR_ID);
    draw_value_milli(24U, 87U, res[2], "uA", "mA", res[2]);
    text(70U, 87U, STR_VG);
    draw_jfet_gate(87U, res[5]);

    /* Stock printed a literal "0 mA" for the second Id row although no
     * second current measurement exists; show an explicit placeholder. */
    text(5U, 100U, STR_ID);
    text(24U, 100U, "--");
    text(38U, 100U, "mA");
    text(70U, 100U, STR_VG);
    draw_jfet_gate(100U, res[3]);

    text(5U, 113U, STR_IDSS);
    uint32_t idss = res[1];
    uint8_t digits = digit_count_u32(idss);
    if (idss > 1000UL) {
        uint8_t width = (uint8_t)(digits - 2U);
        stock_dec2(36U, 113U, idss / 100UL, width);
        text((uint8_t)(36U + 6U * width + 8U), 113U, "mA");
    } else {
        stock_int_right(36U, 113U, idss, digits);
        text((uint8_t)(36U + 6U * digits + 2U), 113U, "uA");
    }
}

static void render_mosfet(bool pnp)
{
    const uint32_t *res = pnp ? g_measure.res770 : g_measure.res754;
    const uint8_t *roles = pnp ? g_measure.roles770 : g_measure.roles754;
    bool full = result_begin(result_key(RK_MOSFET,
                                        (pnp ? 0x40U : 0U) | roles_key(roles)), 95U);
    if (full) {
        screen_header(pnp ? STR_P_MOSFET : STR_N_MOSFET);
        symbol_mosfet(pnp);
    }

    text(5U, 95U, STR_VT);
    draw_value_milli(24U, 95U, res[5], "mV", "V", res[5]);
    text(72U, 95U, STR_CG);
    draw_value_milli(90U, 95U, (uint32_t)(g_measure.cg_value & 0xffffUL),
                     "pF", "nF", g_measure.cg_value & 0xffffUL);

    text(6U, 113U, STR_RDS);
    draw_mosfet_rds((uint16_t)(res[1] & 0xffffUL));
    text(71U, 113U, STR_UF);
    draw_value_milli(90U, 113U, (uint32_t)g_measure.diode_value[0],
                     "mV", "V", (uint32_t)g_measure.diode_value[0]);
}

static void render_igbt(bool pnp)
{
    const uint32_t *res = pnp ? g_measure.res770 : g_measure.res754;
    const uint8_t *roles = pnp ? g_measure.roles770 : g_measure.roles754;
    /* The E pad reaches y=87 at x=92..106; keep that edge on partial redraw. */
    bool full = result_begin_clear(result_key(RK_IGBT,
                                              (pnp ? 0x40U : 0U) | roles_key(roles)),
                                   87U, 90U);
    if (full) {
        screen_header(pnp ? STR_P_IGBT : STR_N_IGBT);
        symbol_igbt(pnp);
    }

    text(5U, 87U, STR_VT);
    draw_value_milli(24U, 87U, res[5], "mV", "V", res[5]);
    text(5U, 100U, STR_CG);
    draw_value_milli(24U, 100U, (uint32_t)(g_measure.cg_value & 0xffffUL),
                     "pF", "nF", g_measure.cg_value & 0xffffUL);
    text(5U, 113U, STR_UF);
    /* Stock's scaled-Uf branch displayed Vt at the Vt row; show the actual
     * forward voltage on the Uf row with the common formatter. */
    uint32_t uf = g_measure.diode_value[0];
    draw_value_milli(24U, 113U, uf, "mV", "V", uf);
}

static void render_diode(uint16_t ir_arg, uint16_t cap_arg)
{
    uint8_t role8 = (uint8_t)(g_measure.diode_role8[0] & 0xffU);
    uint8_t role9 = (uint8_t)(g_measure.diode_role9[0] & 0xffU);
    uint32_t key = result_key(RK_DIODE, ((uint32_t)role8 << 8) | role9);
    bool full = result_begin(key, 87U);
    if (full) {
        screen_header(STR_DIODE);
        diagram_diode(role8, role9);
    }

    uint32_t vf = g_measure.diode_value[0];
    uint8_t vf_w = digit_count_u32(vf);
    text(5U, 87U, STR_VF);
    if (vf > 1000UL) {
        --vf_w;
        stock_dec2(24U, 87U, vf / 10UL, vf_w);
        text((uint8_t)(6U * vf_w + 32U), 87U, "V:");
    } else {
        stock_int_right(24U, 87U, vf, vf_w);
        text((uint8_t)(6U * vf_w + 26U), 87U, "mV:");
    }

    uint8_t ir_w = digit_count_u32(ir_arg);
    text(5U, 100U, STR_IR);
    stock_dec1(24U, 100U, ir_arg, ir_w);
    if (ir_w == 1U) {
        text(43U, 100U, "nA");
    } else {
        text((uint8_t)(6U * ir_w + 32U), 100U, "nA");
    }

    uint8_t cap_w = digit_count_u32(cap_arg);
    cap_w = (cap_w <= 2U) ? 1U : (uint8_t)(cap_w - 2U);
    text(5U, 114U, STR_CAP);
    stock_int_right(30U, 114U, udiv32(cap_arg, 100UL), cap_w);
    text((uint8_t)(6U * cap_w + 32U), 114U, "pF");
}

/* Stock dual-diode value row layout: Vf1/Vf2 rows at y=87/100, value x=30,
 * scaled V uses two decimals and unit V at 6*width+38, raw mV at
 * 6*digits+32. */
static void draw_dual_diode_value(uint16_t value, uint8_t y)
{
    uint8_t digits = digit_count_u32(value);
    if (value > 1000U) {
        uint8_t width = (uint8_t)(digits - 1U);
        stock_dec2(30U, y, value / 10UL, width);
        text((uint8_t)(6U * width + 38U), y, "V");
    } else {
        stock_int_right(30U, y, value, digits);
        text((uint8_t)(6U * digits + 32U), y, "mV");
    }
}

/* Port of the dual-diode dispatch loop (class 3 count 2/3): after clearing
 * the largest candidate slot for count 3, the screen is cleared once and
 * each non-zero candidate is rendered in index order.  The first call draws
 * the title, diagram and Vf1 row; later calls draw only the Vf2 row. */
static void render_dual_diode_dispatch(void)
{
    uint8_t idx[2];
    uint8_t n = 0U;
    for (uint8_t i = 0U; i < g_measure.diode_count && i < 3U; ++i) {
        if (g_measure.diode_value[i] != 0U && n < 2U) {
            idx[n++] = i;
        }
    }
    if (n == 0U) {
        render_identification_status(1U, 0U); /* no valid candidate */
        return;
    }
    uint8_t a9 = 0U;
    uint8_t a8 = 0U;
    uint8_t b9 = 0U;
    uint8_t b8 = 0U;
    uint8_t zero = 2U;
    if (g_measure.diode_value[0] == 0U) {
        zero = 0U;
        a9 = (uint8_t)g_measure.diode_role9[1];
        a8 = (uint8_t)g_measure.diode_role8[1];
        b9 = (uint8_t)g_measure.diode_role9[2];
        b8 = (uint8_t)g_measure.diode_role8[2];
    } else if (g_measure.diode_value[1] == 0U) {
        zero = 1U;
        a9 = (uint8_t)g_measure.diode_role9[0];
        a8 = (uint8_t)g_measure.diode_role8[0];
        b9 = (uint8_t)g_measure.diode_role9[2];
        b8 = (uint8_t)g_measure.diode_role8[2];
    } else {
        zero = 2U;
        a9 = (uint8_t)g_measure.diode_role9[0];
        a8 = (uint8_t)g_measure.diode_role8[0];
        b9 = (uint8_t)g_measure.diode_role9[1];
        b8 = (uint8_t)g_measure.diode_role8[1];
    }
    uint32_t bits = (uint32_t)zero | ((uint32_t)a9 << 2) | ((uint32_t)a8 << 4)
                  | ((uint32_t)b9 << 6) | ((uint32_t)b8 << 8);
    bool full = result_begin(result_key(RK_DUAL_DIODE, bits), 87U);
    if (full) {
        screen_header(STR_DUAL_DIODE);
        diagram_dual_diode(a9, a8, b9, b8);
    }
    text(5U, 87U, STR_VF1);
    draw_dual_diode_value(g_measure.diode_value[idx[0]], 87U);
    if (n > 1U) {
        text(5U, 100U, STR_VF2);
        draw_dual_diode_value(g_measure.diode_value[idx[1]], 100U);
    }
}

/* Stock class-8 dispatch pre-scaling + draw_capacitance_esr_vloss
 * (0x0800D034).  The exponent bucket selects the unit letter and decimal
 * multiplier; the renderer then rotates p->n->u->m->blank while the value
 * is >= 100000. */
static void render_capacitor(void)
{
    uint8_t role0 = (uint8_t)(g_measure.timing_role_r0 & 0xffU);
    uint8_t role1 = (uint8_t)(g_measure.timing_role_r1 & 0xffU);
    bool full = result_begin(result_key(RK_CAP, ((uint32_t)role0 << 8) | role1), 87U);
    if (full) {
        screen_header(STR_CAPACITANCE);
        diagram_capacitor(role0, role1);
    }

    int8_t e = (int8_t)g_measure.timing_exponent;
    uint8_t unit_idx = 0U;
    uint8_t shift = 0U;
    if (e == -12) {
        unit_idx = 0U;
        shift = 0U;
    } else if (e > -12 && e <= -9) {
        unit_idx = 1U;
        shift = (uint8_t)(-9 - (uint8_t)e);
    } else if (e > -9 && e <= -6) {
        unit_idx = 2U;
        shift = (uint8_t)(-(uint8_t)e - 6U);
    } else if (e > -6 && e <= -3) {
        unit_idx = 3U;
        shift = (uint8_t)(-(uint8_t)e - 3U);
    } else {
        unit_idx = 0U;
        shift = 0U;
    }
    static const char kUnits[4] = {'p', 'n', 'u', 'm'};
    uint16_t mult = 1U;
    for (uint8_t i = 0U; i < shift; ++i) {
        mult = (uint16_t)(mult * 10U);
    }
    uint32_t numer = g_measure.cg_value * 100UL + (uint32_t)(mult / 2U);
    uint32_t value = udiv32(numer, mult);
    uint8_t unit = (uint8_t)kUnits[unit_idx];
    while (value >= 100000UL && unit != ' ') {
        value = udiv32(value + 500UL, 1000UL);
        if (unit == 'p') {
            unit = 'n';
        } else if (unit == 'n') {
            unit = 'u';
        } else if (unit == 'u') {
            unit = 'm';
        } else if (unit == 'm') {
            unit = ' ';
        } else {
            break;
        }
    }

    uint8_t loss = g_measure.loss_percent;
    uint16_t esr = g_measure.esr_centiohm;
    uint8_t esr_y;
    uint8_t cap_y;
    if (loss != 0U) {
        uint8_t w = digit_count_u32(loss);
        if (w <= 1U) {
            w = 2U;
        }
        text(5U, 87U, STR_VLOSS);
        stock_dec1(42U, 87U, loss, w);
        text((uint8_t)(6U * w + 49U), 87U, "%");
    }
    if (esr != 0U) {
        esr_y = (loss != 0U) ? 100U : 87U;
        uint8_t w = digit_count_u32(esr);
        if (w <= 2U) {
            w = 3U;
        }
        text(5U, esr_y, STR_ESR);
        stock_dec2(30U, esr_y, esr, w);
        text((uint8_t)(6U * w + 38U), esr_y, STR_UNIT_OHM);
    }
    cap_y = (loss != 0U && esr != 0U) ? 113U :
            ((loss != 0U || esr != 0U) ? 100U : 87U);
    text(5U, cap_y, STR_CAP);
    uint32_t quotient = udiv32(value, 100UL);
    uint32_t rem = urem32(value, 100UL);
    uint8_t digits = digit_count_u32(quotient);
    if (digits == 0U) {
        digits = 1U;
    }
    stock_int_right(30U, cap_y, quotient, digits);
    uint8_t unit_off = 1U;
    if (rem != 0UL) {
        uint8_t x = (uint8_t)(30U + 6U * digits);
        stock_glyph(x, cap_y, '.');
        stock_glyph((uint8_t)(x + 6U), cap_y, (char)('0' + (rem / 10UL)));
        stock_glyph((uint8_t)(x + 12U), cap_y, (char)('0' + (rem % 10UL)));
        unit_off = 18U;
    }
    const char *us = 0;
    if (unit == 'n') {
        us = "nF";
    } else if (unit == 'u') {
        us = "uF";
    } else if (unit == 'm') {
        us = "mF";
    } else if (unit == 'p') {
        us = "pF";
    } else if (unit == ' ') {
        us = "F";
    }
    if (us != 0) {
        text((uint8_t)(30U + 6U * digits + unit_off), cap_y, us);
    }
}

static void render_inductor(void)
{
    uint32_t value = g_measure.rl_value[0];
    uint32_t ind_value = g_measure.ind_value;
    uint8_t flag = g_measure.rl_flag[0];
    uint8_t role0 = (uint8_t)(g_measure.rl_role_r0[0] & 0xffU);
    uint8_t role1 = (uint8_t)(g_measure.rl_role_r1[0] & 0xffU);
    bool full = result_begin(result_key(RK_INDUCTOR, ((uint32_t)role0 << 8) | role1), 87U);
    if (full) {
        /* Stock passes character count 10 for the 8-character "Inductor". */
        screen_header(STR_INDUCTOR);
        diagram_inductor(role0, role1);
    }

    text(5U, 87U, STR_VALUE);
    uint8_t digits = digit_count_u32(value);
    uint32_t quotient = udiv32(value, 10UL);
    uint32_t remainder = urem32(value, 10UL);
    if (digits == 1U) {
        stock_int_right(42U, 87U, 0UL, 1U);
        text(49U, 87U, ".");
        stock_int_right(56U, 87U, remainder, 1U);
        if (flag != 0U) {
            text(64U, 87U, STR_UNIT_KOHM);
        } else {
            text(64U, 87U, STR_UNIT_OHM);
        }
    } else {
        uint8_t x_rem = (uint8_t)(6U * digits);
        stock_int_right(42U, 87U, quotient, (uint8_t)(digits - 1U));
        text((uint8_t)(x_rem + 36U), 87U, ".");
        stock_int_right((uint8_t)(x_rem + 40U), 87U, remainder, 1U);
        if (flag != 0U) {
            text((uint8_t)(x_rem + 48U), 87U, STR_UNIT_KOHM);
        } else {
            text((uint8_t)(x_rem + 48U), 87U, STR_UNIT_OHM);
        }
    }

    text(5U, 100U, STR_L);
    uint8_t idigits = digit_count_u32(ind_value);
    uint8_t iwidth = (idigits <= 1U) ? 2U : idigits;
    if (ind_value > 10009UL) {
        iwidth = (uint8_t)(iwidth - 3U);
        stock_dec1(18U, 100U, ind_value / 1000UL, iwidth);
        text((uint8_t)(6U * iwidth + 26U), 100U, "mH");
    } else {
        stock_dec1(18U, 100U, ind_value, iwidth);
        text((uint8_t)(6U * iwidth + 26U), 100U, "uH");
    }
}

static void render_resistance(void)
{
    uint32_t value = g_measure.rl_value[0];
    uint8_t mode = g_measure.rl_flag[0];
    uint8_t role0 = (uint8_t)(g_measure.rl_role_r0[0] & 0xffU);
    uint8_t role1 = (uint8_t)(g_measure.rl_role_r1[0] & 0xffU);
    bool full = result_begin(result_key(RK_RES, ((uint32_t)role0 << 8) | role1), 87U);
    if (full) {
        screen_header(STR_RESISTANCE);
        diagram_resistor(role0, role1);
    }
    text(5U, 87U, STR_VALUE);

    uint8_t digits = digit_count_u32(value);
    bool converted = false;
    if ((mode == 0U || mode == 1U) && value > 10000UL) {
        converted = true;
        mode = (uint8_t)(mode + 1U);
    }
    const char *unit;
    if (converted) {
        uint8_t width = (uint8_t)(digits - 2U);
        stock_dec2(42U, 87U, value / 100UL, width);
        unit = (mode == 1U) ? STR_UNIT_KOHM : STR_UNIT_MOHM;
        text((uint8_t)(6U * width + 50U), 87U, unit);
    } else if (digits == 1U) {
        stock_int_right(42U, 87U, 0UL, 1U);
        text(49U, 87U, ".");
        stock_int_right(56U, 87U, value % 10U, 1U);
        unit = (mode == 0U) ? STR_UNIT_OHM : ((mode == 1U) ? STR_UNIT_KOHM : STR_UNIT_MOHM);
        text(64U, 87U, unit);
    } else {
        uint8_t x = (uint8_t)(6U * digits);
        stock_int_right(42U, 87U, value / 10UL, (uint8_t)(digits - 1U));
        text((uint8_t)(x + 36U), 87U, ".");
        stock_int_right((uint8_t)(x + 40U), 87U, value % 10U, 1U);
        unit = (mode == 0U) ? STR_UNIT_OHM : ((mode == 1U) ? STR_UNIT_KOHM : STR_UNIT_MOHM);
        text((uint8_t)(x + 48U), 87U, unit);
    }
}

static void draw_dual_resistance_row(uint32_t value, uint8_t mode, uint8_t y)
{
    uint8_t digits = digit_count_u32(value);
    bool converted = false;
    if ((mode == 0U || mode == 1U) && value > 10000UL) {
        converted = true;
        mode = (uint8_t)(mode + 1U);
    }
    if (converted) {
        uint8_t width = (uint8_t)(digits - 2U);
        stock_dec2(54U, y, value / 100UL, width);
        const char *unit = (mode == 1U) ? STR_UNIT_KOHM : STR_UNIT_MOHM;
        text((uint8_t)(6U * width + 62U), y, unit);
        return;
    }
    stock_dec1(54U, y, value, digits);
    const char *unit = (mode == 0U) ? STR_UNIT_OHM : ((mode == 1U) ? STR_UNIT_KOHM : STR_UNIT_MOHM);
    uint8_t ux = (digits == 1U) ? 74U : (uint8_t)(6U * digits + 62U);
    text(ux, y, unit);
}

static void render_dual_resistance(uint8_t label_left, uint8_t label_mid,
                                   uint8_t label_right,
                                   uint32_t value_a, uint8_t mode_a,
                                   uint32_t value_b, uint8_t mode_b)
{
    uint32_t bits = (uint32_t)label_left | ((uint32_t)label_mid << 8)
                  | ((uint32_t)label_right << 16);
    bool full = result_begin(result_key(RK_DUAL_RES, bits), 87U);
    if (full) {
        screen_header(STR_DUAL_RESISTANCE);
        diagram_dual_resistor(label_left, label_mid, label_right);
    }
    text(5U, 87U, STR_L_VALUE);
    draw_dual_resistance_row(value_a, mode_a, 87U);
    text(5U, 100U, STR_R_VALUE);
    draw_dual_resistance_row(value_b, mode_b, 100U);
}

static void render_thyristor(bool bothway)
{
    bool full = result_begin(result_key(RK_THYRISTOR,
                                        (bothway ? 0x40U : 0U)
                                        | roles_key(g_measure.roles754)), 87U);
    if (full) {
        screen_header(bothway ? STR_THYRISTOR_TRIAC : STR_THYRISTOR_SCR);
        if (bothway) {
            symbol_triac();
        } else {
            symbol_scr();
        }
    }
    text(5U, 87U, STR_UF);
    uint32_t uf = g_measure.res754[1] & 0xffffUL;
    draw_value_milli(24U, 87U, uf, "mV", "V", uf);
}

/* Zener result screen: always fully redraw so a previous component diagram
 * or measurement text cannot remain behind the voltage result. */
static void draw_zener_value(void)
{
    uint16_t raw = g_measure.zener_value;
    uint8_t digits = digit_count_u32(raw);
    uint8_t width = (digits > 3U) ? (uint8_t)(digits - 1U) : 3U;
    stock_dec2(37U, 87U, raw / 10UL, width);
    text((uint8_t)(6U * width + 44U), 87U, "V");
}

void render_zener_result(void)
{
    clear_screen();
    screen_header(STR_ZENER_DIODE);
    symbol_zener();
    text(6U, 87U, STR_VZ);
    draw_zener_value();
    if ((g_measure.zener_flags & 2U) == 0U) {
        text(6U, 100U, STR_REVERSE_INSERTION);
        text(6U, 113U, STR_INSERTION);
    }
}


/* ------------------------- Identification screens ----------------------- */
/* Stock 0x0800DF10-style ZIF/pinout guide: warning icon above a compact
 * rounded panel with two rows of contact labels.  Used only on non-Zener
 * identification screens; Zener uses its own clean Diode screen. */
static void draw_stock_backdrop(void)
{
    draw_warning_green();
    fill_rounded_rect(6U, 79U, 121U, 121U, 3U, PANEL_CYAN);
    static const uint8_t box_x[7] = {19U, 32U, 44U, 62U, 74U, 87U, 99U};
    static const char top_lbl[7] = {'1', '2', '3', '1', '2', '3', '2'};
    static const char bot_lbl[7] = {'K', 'A', 'A', '1', '2', '3', '3'};
    for (uint8_t i = 0U; i < 7U; ++i) {
        uint8_t x = box_x[i];
        lcr_lcd_fill_rect(x, 84U, 8U, 13U, BG_BLACK);
        stock_glyph_color((uint8_t)(x + 1U), 85U, top_lbl[i], FG_WHITE, BG_BLACK);
        lcr_lcd_fill_rect(x, 102U, 8U, 13U, BG_BLACK);
        stock_glyph_color((uint8_t)(x + 1U), 103U, bot_lbl[i], FG_WHITE, BG_BLACK);
    }
}

static const char *identification_title(uint8_t status, uint8_t detail)
{
    if (status == 0U && detail == 2U) {
        return STR_IR_DECODING;
    }
    if (status == 0U && detail == 4U) {
        return STR_MEASURING;
    }
    return STR_UNKNOWN;
}

/* Identification/idle/IR/Zener/measuring screens.  Non-Zener screens use the
 * polished ZIF/pinout backdrop; Zener keeps a clean dedicated screen with
 * Vz: -- + TEST: Measure on idle and the measured Vz on result. */
void render_identification_status(uint8_t status, uint8_t detail)
{
    g_result_key_valid = false;
    bool zener_on = (g_measure.zener_flags & 1U) != 0U;
    bool zener_idle = (status == 0U && detail == 3U && zener_on);
    bool measuring_zener = (status == 0U && detail == 4U && zener_on);
    bool zener_screen = zener_idle || measuring_zener;
    bool stock_screen = g_id_cache_valid && (g_id_cache & 0x80U) == 0U;
    uint8_t key = (uint8_t)(((status & 0x0fU) << 4) | (detail & 0x0fU));
    if (zener_screen) {
        key |= 0x80U;
    }
    if (g_id_cache_valid && key == g_id_cache) {
        return; /* already on screen */
    }

    if (zener_screen) {
        clear_screen();
        screen_header(STR_ZENER_DIODE);
        symbol_zener();
        if (measuring_zener) {
            title_centered(100U, STR_MEASURING);
        } else {
            text(6U, 87U, STR_VZ);
            text(37U, 87U, "--");
            title_centered(112U, STR_TEST_MEASURE);
        }
    } else if (stock_screen) {
        /* Keep the shared warning/question-mark image, ZIF panel and divider
         * line on screen; only the title row changes. */
        const char *title = identification_title(status, detail);
        lcr_lcd_fill_rect(0U, 2U, 128U, 16U, BG_BLACK);
        title_centered(4U, title);
    } else {
        clear_screen();
        draw_stock_backdrop();
        screen_header(identification_title(status, detail));
    }
    g_id_cache = key;
    g_id_cache_valid = true;
}

void ui_draw_low_power_screen(uint8_t seconds)
{
    clear_screen();
    lcr_lcd_draw_bitmap(53, 25, g_ui_battery_bits, 21, 36,
                        0xf800U, BG_BLACK, true);
    title_centered(68U, STR_LOW_POWER);
    title_centered(84U, STR_POWER_OFF_IN);
    ui_update_low_power_seconds(seconds);
}

void ui_update_low_power_seconds(uint8_t seconds)
{
    /* Redraw only the centered "<digit>s" countdown; no overlap with text. */
    lcr_lcd_fill_rect(0U, 100U, 128U, 14U, BG_BLACK);
    uint8_t x = ui_center_x_cells(2U);
    stock_glyph_color(x, 100U, (char)('0' + (seconds % 10U)),
                      0xf800U, BG_BLACK);
    text((uint8_t)(x + 6U), 100U, "s");
}

void ui_draw_startup_screen(void)
{
    /* lcd_init already cleared the display black while the backlight was off,
     * so there is no redundant second full clear here.  The OpenLCR version
     * sits directly under the FNIRSI icon; no stock version line is shown. */
    reset_screen_cache();
    lcr_lcd_draw_bitmap(19, 44, g_ui_logo_bits, 93, 18, 0x04dbU, BG_BLACK, true);
    title_centered(78U, OPENLCR_VERSION_STRING);
}

/* Explicit PC-link mode: otherwise-empty screen with a framed label. */
void ui_draw_pc_mode_screen(void)
{
    clear_screen();
    lcr_lcd_draw_line(10, 44, 117, 44, DIAGRAM_GRAY);
    lcr_lcd_draw_line(10, 83, 117, 83, DIAGRAM_GRAY);
    lcr_lcd_draw_line(10, 44, 10, 83, DIAGRAM_GRAY);
    lcr_lcd_draw_line(117, 44, 117, 83, DIAGRAM_GRAY);
    title_centered(58U, STR_PC_MODE);
}

/* Open-socket calibration screens (steps 7..11).  Steps 10/11 distinguish a
 * failed calibration that fell back to defaults from one that kept the
 * previous valid calibration.  The old stock shorted-connector animation is
 * intentionally gone: those steps never contributed to the calibration
 * payload. */
void ui_draw_calibration_screen(uint8_t step)
{
    switch (step) {
    case 7U: /* open-socket calibration prompt */
        clear_screen();
        title_centered(8U, STR_CAL_PAGE);
        symbol_pad(32, 24, 46, 38, PAD_LEFT_RED, 37U, 26U, 0U);
        symbol_pad(57, 24, 71, 38, PAD_RIGHT_AMB, 62U, 26U, 1U);
        symbol_pad(82, 24, 96, 38, 0x04dbU, 87U, 26U, 2U);
        title_centered(48U, STR_REMOVE_PARTS);
        title_centered(70U, STR_KEEP_OPEN);
        title_centered(100U, STR_MODE_SKIP);
        break;
    case 8U: /* calibration running */
        clear_screen();
        title_centered(8U, STR_CAL_PAGE);
        symbol_pad(32, 24, 46, 38, PAD_LEFT_RED, 37U, 26U, 0U);
        symbol_pad(57, 24, 71, 38, PAD_RIGHT_AMB, 62U, 26U, 1U);
        symbol_pad(82, 24, 96, 38, 0x04dbU, 87U, 26U, 2U);
        title_centered(52U, STR_CAL_RUNNING);
        title_centered(68U, STR_KEEP_OPEN);
        break;
    case 9U: /* success */
        clear_screen();
        title_centered(8U, STR_CAL_PAGE);
        title_centered(50U, STR_CALIBRATED);
        title_centered(68U, STR_SAVED);
        break;
    case 10U: /* failed, defaults restored */
        clear_screen();
        title_centered(8U, STR_CAL_PAGE);
        title_centered(50U, STR_CAL_FAILED);
        title_centered(68U, STR_USING_DEFAULTS);
        break;
    case 11U: /* failed, previous valid calibration kept */
        clear_screen();
        title_centered(8U, STR_CAL_PAGE);
        title_centered(50U, STR_CAL_FAILED);
        title_centered(68U, STR_CAL_KEPT);
        break;
    default:
        break;
    }
}

static void ir_line_append_u32(char *out, uint8_t *n, uint32_t value)
{
    char num[11];
    ui_format_u32(value, num);
    ui_text_append(out, n, num, 21U);
}

/* Patch one 12-pixel-high row, skipping the LCD write when unchanged. */
static void patch_ir_line(char *drawn, uint8_t y, const char *line, bool centered)
{
    if (ui_text_same(drawn, line)) {
        return;
    }
    lcr_lcd_fill_rect(0U, y, 128U, 12U, BG_BLACK);
    if (centered) {
        lcr_lcd_draw_text12(ui_center_x_cells(ui_text_cells(line)), y, line,
                            FG_WHITE, BG_BLACK);
    } else {
        text(4U, y, line);
    }
    ui_text_copy(drawn, line, 24U);
}

static const char *ir_protocol_text(uint8_t protocol)
{
    switch (protocol) {
    case IR_PROTO_NEC: return STR_IR_NEC;
    case IR_PROTO_NEC_REPEAT: return STR_IR_NEC_REPEAT;
    case IR_PROTO_SAMSUNG: return STR_IR_SAMSUNG;
    case IR_PROTO_SONY12: return STR_IR_SONY12;
    case IR_PROTO_SONY15: return STR_IR_SONY15;
    case IR_PROTO_SONY20: return STR_IR_SONY20;
    case IR_PROTO_RC5: return STR_IR_RC5;
    case IR_PROTO_RC6: return STR_IR_RC6;
    default: return STR_IR_NO_FRAME;
    }
}

/* IR advanced-information page (toggled by MODE while in IR mode).  Only
 * changed value rows are repainted; a full clear happens when the page's
 * layout (decoded / failed / empty) changes or another screen was shown. */
void ui_draw_ir_info(const ir_info_t *info)
{
    uint8_t layout;
    if (info->have == 0U) {
        layout = 2U; /* no complete capture attempted yet */
    } else if (info->frames == 0UL) {
        layout = 1U; /* attempted, but decoded / checksum failed */
    } else {
        layout = 0U;
    }
    if (g_ir_info_valid == 0U || g_ir_info_layout != layout) {
        clear_screen();
        title_centered(4U, STR_IR_INFO_TITLE);
        lcr_lcd_fill_rect(0U, 18U, 128U, 1U, DIAGRAM_GRAY);
        title_centered(114U, STR_IR_NEXT_HINT);
        for (uint8_t i = 0U; i < 6U; ++i) {
            g_ir_info_lines[i][0] = '\0';
        }
        g_ir_info_layout = layout;
        g_ir_info_valid = 1U;
    }
    char line[24];
    uint8_t n = 0U;
    if (layout == 2U) {
        ui_text_copy(line, STR_IR_NO_FRAME, sizeof(line));
        patch_ir_line(g_ir_info_lines[0], 54U, line, true);
        return;
    }
    if (layout == 1U) {
        ui_text_copy(line, STR_IR_DECODE_FAILED, sizeof(line));
        patch_ir_line(g_ir_info_lines[0], 46U, line, true);
        line[0] = '\0';
        ui_text_append(line, &n, STR_IR_ERRORS, 21U);
        ir_line_append_u32(line, &n, info->errors);
        patch_ir_line(g_ir_info_lines[1], 64U, line, false);
        return;
    }
    line[0] = '\0';
    ui_text_append(line, &n, STR_IR_PROTOCOL, 21U);
    ui_text_append(line, &n, ir_protocol_text(info->protocol), 21U);
    patch_ir_line(g_ir_info_lines[0], 26U, line, false);
    line[0] = '\0'; n = 0U;
    ui_text_append(line, &n, STR_IR_BITS, 21U);
    ir_line_append_u32(line, &n, (uint32_t)info->bits);
    patch_ir_line(g_ir_info_lines[1], 40U, line, false);
    line[0] = '\0'; n = 0U;
    ui_text_append(line, &n, STR_IR_FRAMES, 21U);
    ir_line_append_u32(line, &n, info->frames);
    patch_ir_line(g_ir_info_lines[2], 54U, line, false);
    line[0] = '\0'; n = 0U;
    ui_text_append(line, &n, STR_IR_ERRORS, 21U);
    ir_line_append_u32(line, &n, info->errors);
    patch_ir_line(g_ir_info_lines[3], 68U, line, false);
    line[0] = '\0'; n = 0U;
    ui_text_append(line, &n, STR_IR_LEAD, 21U);
    ir_line_append_u32(line, &n, (uint32_t)info->lead_mark);
    ui_text_append(line, &n, "/", 21U);
    ir_line_append_u32(line, &n, (uint32_t)info->lead_space);
    patch_ir_line(g_ir_info_lines[4], 82U, line, false);
    line[0] = '\0'; n = 0U;
    ui_text_append(line, &n, STR_IR_BIT_TIMES, 21U);
    ir_line_append_u32(line, &n, (uint32_t)info->bit_mark);
    ui_text_append(line, &n, "/", 21U);
    ir_line_append_u32(line, &n, (uint32_t)info->bit_space);
    patch_ir_line(g_ir_info_lines[5], 96U, line, false);
}

static const char *ir_protocol_short_text(uint8_t protocol)
{
    switch (protocol) {
    case IR_PROTO_NEC_REPEAT: return STR_IR_REPEAT_SHORT;
    case IR_PROTO_SAMSUNG: return STR_IR_SAMSUNG;
    case IR_PROTO_SONY12: return STR_IR_SONY12;
    case IR_PROTO_SONY15: return STR_IR_SONY15;
    case IR_PROTO_SONY20: return STR_IR_SONY20;
    case IR_PROTO_RC5: return STR_IR_RC5;
    case IR_PROTO_RC6: return STR_IR_RC6;
    case IR_PROTO_NEC:
    default: return STR_IR_NEC;
    }
}

static void ir_append_hex4(char *out, uint8_t *n, uint16_t value)
{
    static const char hex[] = "0123456789ABCDEF";
    out[(*n)++] = hex[(value >> 12) & 0x0fU];
    out[(*n)++] = hex[(value >> 8) & 0x0fU];
    out[(*n)++] = hex[(value >> 4) & 0x0fU];
    out[(*n)++] = hex[value & 0x0fU];
}

/* Recent unique decoded-frame history (newest first, up to 5 rows). */
void ui_draw_ir_history(const ir_history_t *history)
{
    uint8_t nonempty = (history != 0 && history->count != 0U) ? 1U : 0U;
    if (g_ir_history_valid == 0U || g_ir_history_nonempty != nonempty) {
        clear_screen();
        title_centered(4U, STR_IR_HISTORY);
        lcr_lcd_fill_rect(0U, 18U, 128U, 1U, DIAGRAM_GRAY);
        if (nonempty == 0U) {
            title_centered(54U, STR_IR_NO_FRAME);
        }
        title_centered(114U, STR_IR_NEXT_HINT);
        for (uint8_t i = 0U; i < 5U; ++i) {
            g_ir_history_lines[i][0] = '\0';
        }
        g_ir_history_nonempty = nonempty;
        g_ir_history_valid = 1U;
    }
    if (nonempty == 0U) {
        return;
    }
    uint8_t rows = (history->count > IR_HISTORY_DEPTH)
                 ? (uint8_t)IR_HISTORY_DEPTH : history->count;
    for (uint8_t i = 0U; i < 5U; ++i) {
        char line[24];
        if (i < rows) {
            const ir_history_entry_t *e = &history->entries[i];
            uint8_t n = 0U;
            line[n++] = (char)('1' + i);
            line[n++] = ' ';
            const char *proto = ir_protocol_short_text(e->protocol);
            while (*proto != '\0' && n < 10U) {
                line[n++] = *proto++;
            }
            line[n++] = ' ';
            ir_append_hex4(line, &n, e->address);
            line[n++] = '/';
            ir_append_hex4(line, &n, e->command);
            line[n] = '\0';
        } else {
            line[0] = '\0';
        }
        patch_ir_line(g_ir_history_lines[i], (uint8_t)(25U + i * 17U), line, false);
    }
}

/* Manual-mode backdrops reuse the stock green schematic + colored numbered
 * pin-pad language.  Values are patched separately by manual.c. */
void ui_draw_resistance_backdrop(uint8_t mode, uint8_t valid,
                                 uint8_t role_a, uint8_t role_b)
{
    clear_screen();
    title_centered(4U, mode == 0U ? STR_CONTINUITY : STR_TEST_LIVER);
    lcr_lcd_fill_rect(0U, 18U, 128U, 1U, DIAGRAM_GRAY);
    if (valid != 0U && role_a <= 2U && role_b <= 2U && role_a != role_b) {
        diagram_resistor(role_a, role_b);
    }
}

void ui_draw_pot_backdrop(uint8_t mapped, uint8_t wiper,
                          uint8_t end_a, uint8_t end_b)
{
    clear_screen();
    title_centered(4U, STR_POT_TITLE);
    lcr_lcd_fill_rect(0U, 18U, 128U, 1U, DIAGRAM_GRAY);
    /* Rounded resistor track with a dark core. */
    fill_rounded_rect(30U, 22U, 98U, 34U, 3U, DIAGRAM_GREEN);
    fill_rounded_rect(32U, 24U, 96U, 32U, 2U, BG_BLACK);
    /* Gray end leads and wiper contact arrow. */
    line_color(32, 28, 15, 28, DIAGRAM_GRAY);
    line_color(15, 28, 15, 38, DIAGRAM_GRAY);
    line_color(96, 28, 113, 28, DIAGRAM_GRAY);
    line_color(113, 28, 113, 38, DIAGRAM_GRAY);
    line_color(64, 32, 64, 38, DIAGRAM_GRAY);
    fill_triangle(59, 35, 69, 35, 64, 28, DIAGRAM_GREEN);
    if (mapped != 0U && wiper <= 2U && end_a <= 2U && end_b <= 2U
        && wiper != end_a && wiper != end_b && end_a != end_b) {
        draw_pin_pad(6U, 38U, PAD_LEFT_RED, end_a);
        draw_pin_pad(57U, 38U, PAD_MID_BLUE, wiper);
        draw_pin_pad(108U, 38U, PAD_RIGHT_AMB, end_b);
    } else {
        static const uint8_t kPadX[3] = {6U, 57U, 108U};
        for (uint8_t i = 0U; i < 3U; ++i) {
            fill_rounded_rect(kPadX[i], 38U, (uint8_t)(kPadX[i] + 14U),
                              52U, 1U, DIAGRAM_GRAY);
            lcr_lcd_draw_text12((uint8_t)(kPadX[i] + 4U), 39U, "?",
                                FG_WHITE, DIAGRAM_GRAY);
        }
    }
    /* Empty position bar; manual.c fills the inner region incrementally. */
    lcr_lcd_fill_rect(10U, 54U, 108U, 12U, DIAGRAM_GRAY);
    lcr_lcd_fill_rect(11U, 55U, 106U, 10U, BG_BLACK);
}

void ui_draw_manual_info_backdrop(const char *title, const char *hint)
{
    clear_screen();
    header_text(title);
    title_centered(114U, hint);
}

/* DHT sensor/pinout backdrop.  Drawn once per detection/type/pinout change;
 * manual.c patches only the dynamic humidity/temperature value fields on
 * subsequent sensor refreshes.  Pads show socket pin number (1-3) and detected
 * function (V = VDD, D = DATA, G = GND), gray with '?' while unknown. */
void ui_draw_dht_background(uint8_t type, uint8_t detected,
                            uint8_t vdd, uint8_t data, uint8_t gnd)
{
    clear_screen();
    const char *title = STR_TEST_DHT;
    uint16_t body = DIAGRAM_GRAY;
    uint16_t title_fg = FG_WHITE;
    if (type == DHT_TYPE_DHT11) {
        title = STR_TEST_DHT11;
        body = PAD_MID_BLUE;
        title_fg = PAD_MID_BLUE;
    } else if (type == DHT_TYPE_DHT22) {
        title = STR_TEST_DHT22;
        body = FG_WHITE;
    }
    lcr_lcd_draw_text12(ui_center_x_cells(ui_text_cells(title)), 4U, title,
                        title_fg, BG_BLACK);
    lcr_lcd_fill_rect(0U, 18U, 128U, 1U, DIAGRAM_GRAY);

    /* Trapezoid top cap (y20..25) narrowing toward the top. */
    for (uint8_t row = 0U; row < 6U; ++row) {
        uint8_t half = (uint8_t)(14U + row);
        lcr_lcd_fill_rect((uint8_t)(64U - half), (uint8_t)(20U + row),
                           (uint8_t)(half * 2U), 1U, body);
    }
    /* Rounded circular opening in the cap. */
    fill_rounded_rect(59U, 20U, 69U, 25U, 2U, BG_BLACK);
    fill_rounded_rect(61U, 21U, 67U, 24U, 1U, body);
    /* Main rectangular housing (40 x 26 px, closer to a real DHT body). */
    fill_rounded_rect(44U, 26U, 84U, 52U, 1U, body);
    /* Grille: 4 rows x (3 center slots + 2 side slots). */
    for (uint8_t row = 0U; row < 4U; ++row) {
        uint8_t y = (uint8_t)(30U + row * 5U);
        lcr_lcd_fill_rect(48U, y, 6U, 3U, BG_BLACK);
        lcr_lcd_fill_rect(74U, y, 6U, 3U, BG_BLACK);
        lcr_lcd_fill_rect(56U, y, 4U, 3U, BG_BLACK);
        lcr_lcd_fill_rect(62U, y, 4U, 3U, BG_BLACK);
        lcr_lcd_fill_rect(68U, y, 4U, 3U, BG_BLACK);
    }
    static const uint8_t kPadX[3] = {36U, 56U, 76U};
    static const uint8_t kLeadX[3] = {44U, 64U, 84U};
    for (uint8_t role = 0U; role < 3U; ++role) {
        lcr_lcd_fill_rect((uint8_t)(kLeadX[role] - 1U), 51U, 2U, 5U, FG_WHITE);
        uint16_t color = DIAGRAM_GRAY;
        char fn = '?';
        if (detected != 0U) {
            if (role == vdd) {
                color = PAD_LEFT_RED;
                fn = 'V';
            } else if (role == data) {
                color = PAD_MID_BLUE;
                fn = 'D';
            } else if (role == gnd) {
                color = PAD_RIGHT_AMB;
                fn = 'G';
            }
        }
        uint8_t px = kPadX[role];
        fill_rounded_rect(px, 56U, (uint8_t)(px + 16U), 70U, 1U, color);
        char label[3];
        label[0] = (char)('1' + role);
        label[1] = fn;
        label[2] = '\0';
        lcr_lcd_draw_text12((uint8_t)(px + 2U), 57U, label, FG_WHITE, color);
    }
}

static void draw_ir_value_field(uint8_t y, uint16_t value)
{
    static const char hex[] = "0123456789ABCDEF";
    char buf[8];
    buf[0] = '0';
    buf[1] = 'x';
    if (value == 0U) {
        buf[2] = '0';
        buf[3] = '\0';
    } else {
        for (uint32_t i = 0U; i < 4U; ++i) {
            uint32_t sh = (3UL - i) * 4UL;
            buf[2U + i] = hex[(value >> sh) & 0x0fUL];
        }
        buf[6] = '\0';
    }
    text(84U, y, buf);
}

void ui_reset_ir_result_screen(void)
{
    g_ir_result_drawn = false;
}

/* IR decoded-result screen.  Top line shows the decoded protocol; Address/
 * Command values and the two waveform bands update for every decoded frame.
 * Non-32-bit protocols display their extracted address/command fields, and
 * NEC repeat frames show a centered "Repeat frame" message instead of stale
 * data.  Protocol/repeat changes force a full redraw. */
void ui_draw_ir_result(const ir_decoded_t *decoded, bool full_reset)
{
    const uint16_t wave_color = 0xffe0U;
    if (decoded == 0) {
        return;
    }
    if (full_reset) {
        g_ir_result_drawn = false;
    }
    bool repeat = (decoded->repeat != 0U);
    bool full = !g_ir_result_drawn
             || decoded->protocol != g_ir_result_protocol
             || (uint8_t)(repeat ? 1U : 0U) != g_ir_result_repeat;
    if (full) {
        clear_screen();
        screen_header(ir_protocol_text(decoded->protocol));
        g_ir_result_protocol = decoded->protocol;
        g_ir_result_repeat = repeat ? 1U : 0U;
        g_ir_result_drawn = true;
        if (repeat) {
            title_centered(54U, STR_IR_REPEAT_FRAME);
            return;
        }
        text(8U, 50U, STR_ADDRESS_CODE);
        text(8U, 100U, STR_COMMAND_CODE);
    } else {
        if (repeat) {
            return;
        }
        if (decoded->address == g_ir_result_address
            && decoded->command == g_ir_result_command
            && decoded->data[0] == g_ir_result_data[0]
            && decoded->data[1] == g_ir_result_data[1]
            && decoded->data[2] == g_ir_result_data[2]
            && decoded->data[3] == g_ir_result_data[3]) {
            return; /* identical frame already on screen */
        }
        /* Clear only the value fields and two waveform bands. */
        lcr_lcd_fill_rect(84U, 50U, 36U, 12U, BG_BLACK);
        lcr_lcd_fill_rect(84U, 100U, 36U, 12U, BG_BLACK);
        lcr_lcd_fill_rect(22U, 24U, 106U, 18U, BG_BLACK);
        lcr_lcd_fill_rect(22U, 74U, 106U, 18U, BG_BLACK);
    }

    g_ir_result_address = decoded->address;
    g_ir_result_command = decoded->command;
    for (uint32_t i = 0U; i < 4U; ++i) {
        g_ir_result_data[i] = decoded->data[i];
    }
    draw_ir_value_field(50U, decoded->address);
    draw_ir_value_field(100U, decoded->command);

    int16_t x_a = 22;
    int16_t x_b = 24;
    int16_t y_top = 25;
    int16_t y_bot = 40;
    for (uint32_t byte_idx = 0U; byte_idx < 4U; ++byte_idx) {
        if (byte_idx == 2U) {
            x_a = 22;
            x_b = 24;
            y_top = 75;
            y_bot = 90;
        }
        uint8_t value = decoded->data[byte_idx];
        for (uint32_t bit = 0U; bit < 8U; ++bit) {
            line_color(x_a, y_top, x_a, (int16_t)(y_bot + 1), wave_color);
            line_color(x_a, y_top, x_b, y_top, wave_color);
            line_color(x_b, y_top, x_b, (int16_t)(y_bot + 1), wave_color);
            x_a = (int16_t)(x_a + 2);
            if ((value & (uint8_t)(0x80U >> bit)) != 0U) {
                x_b = (int16_t)(x_b + 5);
                line_color(x_a, y_bot, x_b, y_bot, wave_color);
                x_a = (int16_t)(x_a + 5);
            } else {
                x_b = (int16_t)(x_b + 2);
                line_color(x_a, y_bot, x_b, y_bot, wave_color);
                x_a = (int16_t)(x_a + 2);
            }
            x_b = (int16_t)(x_b + 2);
        }
    }
}


/* ------------------------------ Dispatch --------------------------------
 * Acquisition already happened in measure_dispatch_acquire(); this switch is
 * purely a result renderer and can be skipped entirely in PC-link mode. */

void measure_dispatch_render(void)
{
    switch ((dispatch_kind_t)g_measure.dispatch_kind) {
    case DISPATCH_INDUCTOR:
        render_inductor();
        break;
    case DISPATCH_RESISTANCE:
        render_resistance();
        break;
    case DISPATCH_DUAL_RESISTANCE: {
        uint32_t v0 = g_measure.rl_value[0];
        uint32_t v1 = g_measure.rl_value[1];
        uint32_t v2 = g_measure.rl_value[2];
        uint8_t idx_a;
        uint8_t idx_b;
        if (v0 > v1) {
            idx_a = 1U;
            idx_b = (v0 > v2) ? 2U : 0U;
        } else {
            idx_a = 0U;
            idx_b = (v1 > v2) ? 2U : 1U;
        }
        uint8_t r0a = g_measure.rl_role_r0[idx_a];
        uint8_t r1a = g_measure.rl_role_r1[idx_a];
        uint8_t r0b = g_measure.rl_role_r0[idx_b];
        uint8_t r1b = g_measure.rl_role_r1[idx_b];
        uint8_t label0;
        uint8_t label1;
        uint8_t label2;
        if (r0a == r0b) {
            label0 = (uint8_t)(r1b + 1U);
            label1 = (uint8_t)(r0a + 1U);
            label2 = (uint8_t)(r1a + 1U);
        } else if (r0a == r1b) {
            label0 = (uint8_t)(r0b + 1U);
            label1 = (uint8_t)(r0a + 1U);
            label2 = (uint8_t)(r1a + 1U);
        } else {
            label0 = (uint8_t)(r1b + 1U);
            label1 = (uint8_t)(r1a + 1U);
            label2 = (uint8_t)(r0a + 1U);
        }
        render_dual_resistance(label0, label1, label2,
                               g_measure.rl_value[idx_a],
                               g_measure.rl_flag[idx_a],
                               g_measure.rl_value[idx_b],
                               g_measure.rl_flag[idx_b]);
        break;
    }
    case DISPATCH_DIODE:
        render_diode(g_measure.dispatch_arg0, g_measure.dispatch_arg1);
        break;
    case DISPATCH_DUAL_DIODE:
        render_dual_diode_dispatch();
        break;
    case DISPATCH_NPN:
        render_npn(false);
        break;
    case DISPATCH_PNP:
        render_npn(true);
        break;
    case DISPATCH_JFET_N:
        render_jfet(false);
        break;
    case DISPATCH_JFET_P:
        render_jfet(true);
        break;
    case DISPATCH_MOSFET_N:
        render_mosfet(false);
        break;
    case DISPATCH_MOSFET_P:
        render_mosfet(true);
        break;
    case DISPATCH_IGBT_N:
        render_igbt(false);
        break;
    case DISPATCH_IGBT_P:
        render_igbt(true);
        break;
    case DISPATCH_SCR:
        render_thyristor(false);
        break;
    case DISPATCH_TRIAC:
        render_thyristor(true);
        break;
    case DISPATCH_CAPACITOR:
        render_capacitor();
        break;
    case DISPATCH_MEASURING:
        render_identification_status(1U, 1U);
        break;
    case DISPATCH_ZENER:
        render_zener_result();
        break;
    case DISPATCH_UNKNOWN:
    default:
        /* Unknown/unsupported result: the shared backdrop already includes
         * the warning icon and key labels. */
        render_identification_status(1U, 0U);
        break;
    }
}
