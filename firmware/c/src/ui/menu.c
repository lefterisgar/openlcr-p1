/* Tools overlay: Measurements submenu, settings, diagnostics, restore
 * defaults and about.  The four transient manual functions (Continuity,
 * Live R, DHT and Potentiometer) live in the Measurements submenu; they have
 * no On/Off state and are never stored in settings.
 *
 * Layout is a single vertical list with six visible rows per page (8 items ->
 * two pages: 6 + 2), plus the four-row Measurements submenu.  Moving within a
 * page repaints only the two affected rows; a page change repaints only the list
 * rows and the page badge.  Tools <-> Measurements switches repaint only the
 * title/badge/rows, leaving the divider and shared footer untouched.  Full
 * redraws are used only for detail pages.
 *
 * Editing settings updates the RAM copy immediately; flash is written once on
 * exit (or before a power-off path) through storage_save_all(), which also
 * rewrites the calibration payload because the persistence page erases as a
 * unit.
 */
#include "menu.h"

#include "adc.h"
#include "board.h"
#include "calibration.h"
#include "config.h"
#include "ui_strings.h"
#include "inputs.h"
#include "lcd.h"
#include "manual.h"
#include "measure_extra.h"
#include "settings.h"
#include "storage.h"
#include "ui_text.h"

#define MENU_FG        0xffffU
#define MENU_BG        0x0000U
#define MENU_DIM       0xa534U
#define MENU_ACCENT    0x04dbU

#define MENU_VISIBLE_ROWS 6U
#define MENU_ROW_Y0       22U
#define MENU_ROW_STEP     15U
#define MENU_REPEAT_TICKS 18U /* ~90 ms while ZENER is held in the list */

/* List order; must match kMenuItems[]. */
enum {
    ITEM_MEASUREMENTS = 0,
    ITEM_PC_MODE,
    ITEM_CONT_THRESH,
    ITEM_BUZZER,
    ITEM_AUTO_OFF,
    ITEM_DIAGNOSTICS,
    ITEM_DEFAULTS,
    ITEM_ABOUT,
    ITEM_COUNT
};

typedef enum {
    SCREEN_LIST = 0,
    SCREEN_MEASUREMENTS,
    SCREEN_DIAGNOSTICS,
    SCREEN_CONFIRM_RESET,
    SCREEN_ABOUT
} menu_screen_t;

static const char *const kMenuItems[ITEM_COUNT] = {
    STR_MENU_MEASUREMENTS,
    STR_PC_MODE,
    STR_MANUAL_THRESH,
    STR_MENU_BUZZER,
    STR_MENU_AUTO_OFF,
    STR_MENU_DIAGNOSTICS,
    STR_MENU_DEFAULTS,
    STR_MENU_ABOUT,
};

static const char *const kMeasurementItems[4] = {
    STR_CONTINUITY, STR_TEST_LIVER, STR_TEST_DHT, STR_POT_TITLE
};
static const uint8_t kManualModes[4] = {
    MANUAL_MODE_CONTINUITY, MANUAL_MODE_LIVE_R, MANUAL_MODE_DHT, MANUAL_MODE_POT
};
#define MEASUREMENT_COUNT ((uint8_t)4)

#define MENU_ITEM_COUNT ((uint8_t)ITEM_COUNT)
#define MENU_PAGES \
    ((uint8_t)((MENU_ITEM_COUNT + MENU_VISIBLE_ROWS - 1U) / MENU_VISIBLE_ROWS))

static uint8_t g_selected;
static uint8_t g_page;
static uint8_t g_sub_sel;
static uint8_t g_open_mode;
static menu_screen_t g_screen;
static bool g_dirty;
static bool g_nav_repeat;
static uint8_t g_nav_repeat_ticks;

static void text_at(uint8_t x, uint8_t y, const char *s, uint16_t fg, uint16_t bg)
{
    lcr_lcd_draw_text12(x, y, s, fg, bg);
}

static void text_centered(uint8_t y, const char *s, uint16_t fg)
{
    text_at(ui_center_x_cells(ui_text_cells(s)), y, s, fg, MENU_BG);
}

static void screen_begin(void)
{
    ui_invalidate_cache();
    lcr_lcd_clear(MENU_BG);
}

static void draw_title_divider(const char *title)
{
    text_at(4U, 4U, title, MENU_FG, MENU_BG);
    lcr_lcd_fill_rect(0U, 18U, 128U, 1U, MENU_DIM);
}

/* Replace only the title/badge row, keeping the divider and footer intact. */
static void draw_title_only(const char *title)
{
    lcr_lcd_fill_rect(0U, 2U, 128U, 16U, MENU_BG);
    text_at(4U, 4U, title, MENU_FG, MENU_BG);
}

static void draw_label_value(uint8_t y, const char *label, uint32_t value)
{
    char num[11];
    ui_format_u32(value, num);
    text_at(4U, y, label, MENU_FG, MENU_BG);
    uint8_t x = (uint8_t)(4U + ui_text_cells(label) * 6U + 6U);
    text_at(x, y, num, MENU_FG, MENU_BG);
}

static uint8_t row_y(uint8_t slot)
{
    return (uint8_t)(MENU_ROW_Y0 + slot * MENU_ROW_STEP);
}

static const char *item_value_text(uint8_t item)
{
    const openlcr_settings_t *s = settings_const();
    switch (item) {
    case ITEM_CONT_THRESH:
        switch ((settings_continuity_t)s->continuity_code) {
        case SETTINGS_CONT_5OHM: return STR_CONT_5;
        case SETTINGS_CONT_50OHM: return STR_CONT_50;
        case SETTINGS_CONT_100OHM: return STR_CONT_100;
        case SETTINGS_CONT_10OHM:
        default: return STR_CONT_10;
        }
    case ITEM_BUZZER:
        return settings_buzzer_text();
    case ITEM_AUTO_OFF:
        switch ((settings_auto_off_t)s->auto_off_code) {
        case SETTINGS_AUTO_OFF_30S:
            return STR_AUTO_30S;
        case SETTINGS_AUTO_OFF_60S:
            return STR_AUTO_60S;
        case SETTINGS_AUTO_OFF_120S:
            return STR_AUTO_120S;
        case SETTINGS_AUTO_OFF_300S:
            return STR_AUTO_300S;
        case SETTINGS_AUTO_OFF_OFF:
        default:
            return STR_OFF;
        }
    default:
        return 0;
    }
}

static void draw_menu_row(uint8_t y, const char *label, const char *value,
                          bool selected, bool bg_cleared)
{
    uint16_t fg = selected ? MENU_BG : MENU_FG;
    uint16_t bg = selected ? MENU_FG : MENU_BG;
    if (!bg_cleared || selected) {
        lcr_lcd_fill_rect(0U, (uint8_t)(y - 1U), 128U, 14U, bg);
    }
    text_at(4U, y, label, fg, bg);
    if (value != 0) {
        uint8_t cells = ui_text_cells(value);
        uint8_t x = (uint8_t)(128U - 4U - cells * 6U);
        text_at(x, y, value, fg, bg);
    }
}

static void draw_row_ex(uint8_t item, bool selected, bool bg_cleared)
{
    if (item >= MENU_ITEM_COUNT) {
        return;
    }
    uint8_t slot = (uint8_t)(item - (uint8_t)(g_page * MENU_VISIBLE_ROWS));
    if (slot >= MENU_VISIBLE_ROWS) {
        return;
    }
    draw_menu_row(row_y(slot), kMenuItems[item], item_value_text(item),
                  selected, bg_cleared);
}

static void draw_row(uint8_t item, bool selected)
{
    draw_row_ex(item, selected, false);
}

static void draw_page_badge(uint8_t page, uint8_t pages)
{
    char badge[4];
    badge[0] = (char)('1' + page);
    badge[1] = '/';
    badge[2] = (char)('0' + pages);
    badge[3] = '\0';
    text_at((uint8_t)(128U - 3U * 6U - 3U), 4U, badge, MENU_FG, MENU_BG);
}

/* Repaint only the six list rows and the page badge (used on page changes).
 * Rows occupy y=21..110; the title/divider at the top and hint at y=114 stay
 * untouched, so no full-screen clear is needed. */
static void draw_page_rows(void)
{
    lcr_lcd_fill_rect(0U, 21U, 128U, 90U, MENU_BG);
    draw_page_badge(g_page, MENU_PAGES);

    uint8_t first = (uint8_t)(g_page * MENU_VISIBLE_ROWS);
    for (uint8_t i = 0U; i < MENU_VISIBLE_ROWS; ++i) {
        uint8_t item = (uint8_t)(first + i);
        if (item >= MENU_ITEM_COUNT) {
            break;
        }
        draw_row_ex(item, item == g_selected, true);
    }
}

static void draw_list_chrome(const char *title)
{
    screen_begin();
    draw_title_divider(title);
    text_centered(114U, STR_MENU_HINT, MENU_FG);
}

static void draw_list_full(void)
{
    draw_list_chrome(STR_MENU_TITLE);
    draw_page_rows();
}

static void advance_selection(void)
{
    uint8_t old_item = g_selected;
    g_selected = (uint8_t)((g_selected + 1U) % MENU_ITEM_COUNT);
    uint8_t new_page = (uint8_t)(g_selected / MENU_VISIBLE_ROWS);
    if (new_page != g_page) {
        g_page = new_page;
        draw_page_rows();
    } else {
        draw_row(old_item, false);
        draw_row(g_selected, true);
    }
}

static void draw_measure_row(uint8_t slot, bool bg_cleared)
{
    draw_menu_row(row_y(slot), kMeasurementItems[slot], 0,
                  g_sub_sel == slot, bg_cleared);
}

static void draw_measure_rows(void)
{
    lcr_lcd_fill_rect(0U, 21U, 128U, 90U, MENU_BG);
    draw_page_badge(0U, 1U);
    for (uint8_t slot = 0U; slot < MEASUREMENT_COUNT; ++slot) {
        draw_measure_row(slot, true);
    }
}

static void open_measurements(void)
{
    g_screen = SCREEN_MEASUREMENTS;
    g_sub_sel = 0U;
    g_nav_repeat = false;
    g_nav_repeat_ticks = 0U;
    draw_title_only(STR_MENU_MEASUREMENTS);
    draw_measure_rows();
}

static void advance_measure(void)
{
    uint8_t old_slot = g_sub_sel;
    g_sub_sel = (uint8_t)((g_sub_sel + 1U) % MEASUREMENT_COUNT);
    draw_measure_row(old_slot, false);
    draw_measure_row(g_sub_sel, false);
}

static void advance_current(void)
{
    if (g_screen == SCREEN_LIST) {
        advance_selection();
    } else {
        advance_measure();
    }
}

static menu_result_t back_from_measurements(void)
{
    g_screen = SCREEN_LIST;
    g_nav_repeat = false;
    draw_title_only(STR_MENU_TITLE);
    draw_page_rows();
    return MENU_RESULT_CONTINUE;
}

/* Approximate 4-segment battery gauge drawn from the stock battery ADC
 * reading.  Thresholds are indicative (3.3 V low-battery floor; 3-step
 * bands up to 4.2 V), not a calibrated fuel gauge. */
static void draw_battery_icon(uint8_t x, uint8_t y, uint32_t mv)
{
    uint16_t color = (mv <= 3300UL) ? 0xf800U : MENU_FG;
    lcr_lcd_fill_rect(x, y, 22U, 1U, color);
    lcr_lcd_fill_rect(x, (uint8_t)(y + 10U), 22U, 1U, color);
    lcr_lcd_fill_rect(x, y, 1U, 11U, color);
    lcr_lcd_fill_rect((uint8_t)(x + 21U), y, 1U, 11U, color);
    lcr_lcd_fill_rect((uint8_t)(x + 22U), (uint8_t)(y + 3U), 2U, 5U, color);
    uint8_t bars;
    if (mv <= 3300UL) {
        bars = 1U;
    } else if (mv < 3600UL) {
        bars = 2U;
    } else if (mv < 3900UL) {
        bars = 3U;
    } else {
        bars = 4U;
    }
    for (uint8_t i = 0U; i < bars; ++i) {
        lcr_lcd_fill_rect((uint8_t)(x + 3U + i * 4U), (uint8_t)(y + 2U),
                          3U, 7U, color);
    }
}

static void draw_diagnostics_detail(void)
{
    screen_begin();
    draw_title_divider(STR_MENU_DIAGNOSTICS);

    uint16_t scaled = adc_average_scaled(LCR_ADC_CH_BATTERY, 12U, 10U);
    uint32_t battery_mv = (uint32_t)scaled * 2UL;
    const char *bat_lbl = STR_BAT;
    char num[11];
    ui_format_u32(battery_mv, num);
    text_at(4U, 34U, bat_lbl, MENU_FG, MENU_BG);
    uint8_t x = (uint8_t)(4U + ui_text_cells(bat_lbl) * 6U + 6U);
    text_at(x, 34U, num, MENU_FG, MENU_BG);
    text_at((uint8_t)(x + ui_text_cells(num) * 6U + 2U), 34U, "mV", MENU_FG, MENU_BG);
    draw_battery_icon(96U, 32U, battery_mv);

    draw_label_value(52U, STR_DIAG_SCALE, (uint32_t)adc_get_scale());
    draw_label_value(66U, STR_DIAG_T21, (uint32_t)g_cal_payload[8]);
    draw_label_value(80U, STR_DIAG_T20, (uint32_t)g_cal_payload[7]);
    draw_label_value(94U, STR_DIAG_T10, (uint32_t)g_cal_payload[6]);
    text_centered(114U, STR_DETAIL_HINT, MENU_FG);
}

static void draw_confirm_reset(void)
{
    screen_begin();
    draw_title_divider(STR_MENU_DEFAULTS);
    text_centered(50U, STR_CONFIRM_RESET, MENU_FG);
    text_centered(114U, STR_HINT_NO_YES, MENU_FG);
}

/* Convert the compiler __DATE__ format ("Mmm dd yyyy") to ISO "yyyy-mm-dd".
 * Accepts an already-ISO string unchanged; falls back to a bounded copy. */
static void format_iso_date(const char *src, char out[11])
{
    static const char kMonths[12][4] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    uint8_t month = 0U;
    for (uint8_t i = 0U; i < 12U; ++i) {
        if (src[0] == kMonths[i][0] && src[1] == kMonths[i][1] && src[2] == kMonths[i][2]) {
            month = (uint8_t)(i + 1U);
            break;
        }
    }
    if (month != 0U && src[3] == ' ' && src[6] == ' '
        && src[7] >= '0' && src[7] <= '9') {
        out[0] = src[7];
        out[1] = src[8];
        out[2] = src[9];
        out[3] = src[10];
        out[4] = '-';
        out[5] = (char)('0' + (month / 10U));
        out[6] = (char)('0' + (month % 10U));
        out[7] = '-';
        out[8] = (src[4] == ' ') ? '0' : src[4];
        out[9] = src[5];
        out[10] = '\0';
        return;
    }
    uint8_t n = 0U;
    while (src[n] != '\0' && n < 10U) {
        out[n] = src[n];
        ++n;
    }
    out[n] = '\0';
}

/* Draw "Built: <compile date>" centered in ISO yyyy-mm-dd format. */
static void draw_built_line(uint8_t y)
{
    char iso[11];
    format_iso_date(OPENLCR_BUILD_DATE, iso);
    char line[24];
    uint8_t n = 0U;
    line[0] = '\0';
    ui_text_append(line, &n, STR_ABOUT_BUILT, 21U);
    ui_text_append(line, &n, " ", 21U);
    ui_text_append(line, &n, iso, 21U);
    text_centered(y, line, MENU_DIM);
}

static void draw_about(void)
{
    screen_begin();
    draw_title_divider(STR_MENU_ABOUT);
    text_centered(32U, OPENLCR_VERSION_STRING, MENU_FG);
    draw_built_line(46U);
    text_centered(62U, STR_ABOUT_CREATED_BY, MENU_DIM);
    text_centered(74U, STR_ABOUT_AUTHOR, MENU_FG);
    text_centered(86U, STR_ABOUT_GITHUB, MENU_ACCENT);
    text_centered(114U, STR_DETAIL_HINT, MENU_FG);
}

void menu_open(void)
{
    g_selected = 0U;
    g_page = 0U;
    g_sub_sel = 0U;
    g_open_mode = (uint8_t)MANUAL_MODE_NONE;
    g_screen = SCREEN_LIST;
    g_nav_repeat = false;
    g_nav_repeat_ticks = 0U;
    draw_list_full();
}

void menu_flush_settings(void)
{
    if (g_dirty && storage_save_all()) {
        g_dirty = false;
    }
}

void menu_tick_5ms(void)
{
    if (!g_nav_repeat) {
        return;
    }
    if ((g_screen != SCREEN_LIST && g_screen != SCREEN_MEASUREMENTS)
        || !input_mode_pressed()) {
        g_nav_repeat = false;
        g_nav_repeat_ticks = 0U;
        return;
    }
    ++g_nav_repeat_ticks;
    if (g_nav_repeat_ticks >= MENU_REPEAT_TICKS) {
        g_nav_repeat_ticks = 0U;
        advance_current();
        if (settings_const()->buzzer_on != 0U) {
            lcr_beep_schedule(15U);
        }
    }
}

static menu_result_t list_test_short(void)
{
    switch (g_selected) {
    case ITEM_MEASUREMENTS:
        open_measurements();
        break;
    case ITEM_CONT_THRESH:
        settings_step_continuity();
        g_dirty = true;
        draw_row(g_selected, true);
        break;
    case ITEM_BUZZER:
        settings_toggle_buzzer();
        g_dirty = true;
        draw_row(g_selected, true);
        if (settings_const()->buzzer_on != 0U) {
            lcr_beep_schedule(50U);
        }
        break;
    case ITEM_AUTO_OFF:
        settings_step_auto_off();
        g_dirty = true;
        draw_row(g_selected, true);
        break;
    case ITEM_DIAGNOSTICS:
        g_screen = SCREEN_DIAGNOSTICS;
        draw_diagnostics_detail();
        break;
    case ITEM_PC_MODE:
        return MENU_RESULT_PC;
    case ITEM_DEFAULTS:
        g_screen = SCREEN_CONFIRM_RESET;
        draw_confirm_reset();
        break;
    case ITEM_ABOUT:
        g_screen = SCREEN_ABOUT;
        draw_about();
        break;
    default:
        break;
    }
    return MENU_RESULT_CONTINUE;
}

static menu_result_t back_to_list(void)
{
    g_screen = SCREEN_LIST;
    g_nav_repeat = false;
    draw_list_full();
    return MENU_RESULT_CONTINUE;
}

uint8_t menu_open_mode(void)
{
    return g_open_mode;
}

menu_result_t menu_handle_event(uint8_t event)
{
    if (event == INPUT_EVENT_TEST_LONG) {
        if (g_screen == SCREEN_LIST) {
            return MENU_RESULT_EXIT;
        }
        if (g_screen == SCREEN_MEASUREMENTS) {
            return back_from_measurements();
        }
        return back_to_list();
    }
    if (g_screen == SCREEN_LIST || g_screen == SCREEN_MEASUREMENTS) {
        if (event == INPUT_EVENT_MODE_SHORT || event == INPUT_EVENT_MODE_LONG) {
            g_nav_repeat = (event == INPUT_EVENT_MODE_LONG);
            g_nav_repeat_ticks = 0U;
            advance_current();
            return MENU_RESULT_CONTINUE;
        }
        if (event == INPUT_EVENT_MODE_REL) {
            g_nav_repeat = false;
            g_nav_repeat_ticks = 0U;
            return MENU_RESULT_CONTINUE;
        }
    }
    if (g_screen == SCREEN_LIST) {
        return (event == INPUT_EVENT_TEST_SHORT) ? list_test_short()
                                                 : MENU_RESULT_CONTINUE;
    }
    if (g_screen == SCREEN_MEASUREMENTS) {
        if (event == INPUT_EVENT_TEST_SHORT) {
            if (input_ir_switch_high()) {
                return MENU_RESULT_EXIT;
            }
            g_open_mode = kManualModes[g_sub_sel];
            return MENU_RESULT_OPEN;
        }
        return MENU_RESULT_CONTINUE;
    }
    /* ZENER long in other detail pages acts as Back to the list. */
    if (event == INPUT_EVENT_MODE_LONG) {
        return back_to_list();
    }
    if (g_screen == SCREEN_CONFIRM_RESET) {
        if (event == INPUT_EVENT_TEST_SHORT) { /* OK = yes, wipe user data */
            (void)storage_erase_page();
            settings_reset_defaults();
            g_dirty = false;
            return MENU_RESULT_RECALIBRATE;
        }
        if (event == INPUT_EVENT_MODE_SHORT) { /* back = no */
            return back_to_list();
        }
        return MENU_RESULT_CONTINUE;
    }
    /* Diagnostics and about detail pages: OK or back returns. */
    if (event == INPUT_EVENT_TEST_SHORT || event == INPUT_EVENT_MODE_SHORT) {
        return back_to_list();
    }
    return MENU_RESULT_CONTINUE;
}
