/* Tools overlay: Measurements and Settings submenus, PC Mode, diagnostics
 * and about. The five transient manual functions (Continuity, Live R,
 * Potentiometer, DHT and 1-Wire) live in the Measurements submenu; Threshold,
 * Buzzer, Auto-off and Restore defaults live in the Settings submenu. They
 * have no On/Off state and are never stored in settings.
 *
 * Layout is one six-row Tools list plus the five-row Measurements and
 * four-row Settings submenus. Moving within the list or a submenu repaints only the
 * two affected rows. Tools <-> submenu and detail/confirm transitions repaint
 * only the title/body, leaving the divider untouched and patching just the
 * Next/Back footer suffix when it changes. A full clear is used only when
 * entering the menu.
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

#define MENU_ROW_Y0       22U
#define MENU_ROW_STEP     15U
#define MENU_REPEAT_TICKS 18U /* ~90 ms while ZENER is held in the list */
#define HINT_PREFIX_CELLS 14U /* "TEST:OK ZENER:" shared by both hints */
#define HINT_SUFFIX_X     94U /* centered 18-cell hint starts at x=10 */
_Static_assert(sizeof(STR_MENU_HINT) == 19U
               && sizeof(STR_DETAIL_HINT) == 19U,
               "menu hint layout must remain 14-cell prefix + 4-cell suffix");

/* List order; must match kMenuItems[]. */
enum {
    ITEM_MEASUREMENTS = 0,
    ITEM_PC_MODE,
    ITEM_DIAGNOSTICS,
    ITEM_SETTINGS,
    ITEM_ABOUT,
    ITEM_COUNT
};

typedef enum {
    SCREEN_LIST = 0,
    SCREEN_MEASUREMENTS,
    SCREEN_SETTINGS,
    SCREEN_DIAGNOSTICS,
    SCREEN_CONFIRM_RESET,
    SCREEN_ABOUT
} menu_screen_t;

static const char *const kMenuItems[ITEM_COUNT] = {
    STR_MENU_MEASUREMENTS,
    STR_PC_MODE,
    STR_MENU_DIAGNOSTICS,
    STR_MENU_SETTINGS,
    STR_MENU_ABOUT,
};

#define MEASUREMENT_COUNT 5U
static const char *const kMeasurementItems[MEASUREMENT_COUNT] = {
    STR_CONTINUITY, STR_TEST_LIVER, STR_POT_TITLE, STR_TEST_DHT,
    STR_TEST_ONEWIRE
};
_Static_assert((uint8_t)MANUAL_MODE_CONTINUITY == 1U
               && (uint8_t)MANUAL_MODE_ONEWIRE == MEASUREMENT_COUNT,
               "measurement menu order must match manual_mode_t");

/* Settings submenu order; must match kSettingItems[]. */
enum {
    SETTING_THRESH = 0,
    SETTING_BUZZER,
    SETTING_AUTO_OFF,
    SETTING_DEFAULTS,
    SETTING_COUNT
};

static const char *const kSettingItems[SETTING_COUNT] = {
    STR_MANUAL_THRESH, STR_MENU_BUZZER, STR_MENU_AUTO_OFF, STR_MENU_DEFAULTS
};
#define SETTING_ITEM_COUNT ((uint8_t)SETTING_COUNT)

#define MENU_ITEM_COUNT ((uint8_t)ITEM_COUNT)

static uint8_t g_selected;
static uint8_t g_sub_sel;
static uint8_t g_open_mode;
static menu_screen_t g_screen;
static bool g_dirty;
static bool g_nav_repeat;
static uint8_t g_nav_repeat_ticks;
static uint8_t g_hint_state; /* 0 = absent, 1 = Next, 2 = Back */

static void text_at(uint8_t x, uint8_t y, const char *s, uint16_t fg, uint16_t bg)
{
    lcr_lcd_draw_text12(x, y, s, fg, bg);
}

static void screen_begin(void)
{
    ui_begin_screen();
    g_hint_state = 0U;
}

/* Shared hints have the 14-cell prefix "TEST:OK ZENER:" and a 4-cell suffix.
 * Patch only the suffix unless the footer was cleared by screen_begin(). */
static void draw_hint(bool back)
{
    uint8_t state = back ? 2U : 1U;
    if (g_hint_state == state) {
        return;
    }
    const char *hint = back ? STR_DETAIL_HINT : STR_MENU_HINT;
    if (g_hint_state == 0U) {
        ui_draw_text_centered(114U, hint, MENU_FG);
    } else {
        /* Text rendering paints both glyph foreground and background, so the
         * 4-cell suffix is fully replaced without a separate clear. */
        text_at(HINT_SUFFIX_X, 114U, hint + HINT_PREFIX_CELLS, MENU_FG, MENU_BG);
    }
    g_hint_state = state;
}

/* Replace only the title row, keeping the divider and footer intact. */
static void draw_title_only(const char *title)
{
    lcr_lcd_fill_rect(0U, 2U, 128U, 16U, MENU_BG);
    ui_draw_text_centered(4U, title, MENU_FG);
}

static void clear_body(void)
{
    lcr_lcd_fill_rect(0U, 21U, 128U, 90U, MENU_BG);
}

static void draw_page(const char *title)
{
    draw_title_only(title);
    clear_body();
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

static const char *setting_value_text(uint8_t item)
{
    static const char *const kContinuityText[SETTINGS_CONT_COUNT] = {
        STR_CONT_5, STR_CONT_10, STR_CONT_50, STR_CONT_100
    };
    static const char *const kAutoOffText[SETTINGS_AUTO_OFF_COUNT] = {
        STR_AUTO_30S, STR_AUTO_60S, STR_AUTO_120S, STR_AUTO_300S, STR_OFF
    };
    const openlcr_settings_t *s = settings_const();
    switch (item) {
    case SETTING_THRESH: {
        uint8_t code = s->continuity_code;
        return (code < (uint8_t)SETTINGS_CONT_COUNT) ? kContinuityText[code]
                                                    : STR_CONT_10;
    }
    case SETTING_BUZZER:
        return (s->buzzer_on != 0U) ? STR_ON : STR_OFF;
    case SETTING_AUTO_OFF: {
        uint8_t code = s->auto_off_code;
        return (code < (uint8_t)SETTINGS_AUTO_OFF_COUNT) ? kAutoOffText[code]
                                                        : STR_OFF;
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

static void draw_row(uint8_t item, bool selected, bool bg_cleared)
{
    draw_menu_row(row_y(item), kMenuItems[item], 0, selected, bg_cleared);
}

/* Repaint only the top-level list rows. Rows occupy y=21..110; title/divider
 * at the top and the hint at y=114 stay untouched, so no full-screen clear is
 * needed. */
static void draw_list_rows(void)
{
    clear_body();
    for (uint8_t item = 0U; item < MENU_ITEM_COUNT; ++item) {
        draw_row(item, item == g_selected, true);
    }
}

static void draw_list_chrome(const char *title)
{
    screen_begin();
    ui_draw_header(title);
    draw_hint(false);
}

static void draw_list_full(void)
{
    draw_list_chrome(STR_MENU_TITLE);
    draw_list_rows();
}

static void advance_selection(void)
{
    uint8_t old_item = g_selected;
    g_selected = (uint8_t)((g_selected + 1U) % MENU_ITEM_COUNT);
    draw_row(old_item, false, false);
    draw_row(g_selected, true, false);
}

static uint8_t submenu_count(void)
{
    return (g_screen == SCREEN_MEASUREMENTS) ? MEASUREMENT_COUNT
                                             : SETTING_ITEM_COUNT;
}

static void draw_sub_row(uint8_t slot, bool bg_cleared)
{
    if (g_screen == SCREEN_MEASUREMENTS) {
        draw_menu_row(row_y(slot), kMeasurementItems[slot], 0,
                      g_sub_sel == slot, bg_cleared);
    } else {
        draw_menu_row(row_y(slot), kSettingItems[slot],
                      setting_value_text(slot), g_sub_sel == slot, bg_cleared);
    }
}

static void draw_sub_rows(void)
{
    clear_body();
    uint8_t count = submenu_count();
    for (uint8_t slot = 0U; slot < count; ++slot) {
        draw_sub_row(slot, true);
    }
}

static void open_submenu(menu_screen_t screen, const char *title)
{
    g_screen = screen;
    g_sub_sel = 0U;
    g_nav_repeat = false;
    g_nav_repeat_ticks = 0U;
    draw_title_only(title);
    draw_sub_rows();
}

static void advance_sub(void)
{
    uint8_t old_slot = g_sub_sel;
    g_sub_sel = (uint8_t)((g_sub_sel + 1U) % submenu_count());
    draw_sub_row(old_slot, false);
    draw_sub_row(g_sub_sel, false);
}

static void advance_current(void)
{
    if (g_screen == SCREEN_LIST) {
        advance_selection();
    } else {
        advance_sub();
    }
}

static menu_result_t back_to_tools(void)
{
    g_screen = SCREEN_LIST;
    g_nav_repeat = false;
    draw_title_only(STR_MENU_TITLE);
    draw_list_rows();
    return MENU_RESULT_CONTINUE;
}

static menu_result_t back_to_settings(void)
{
    g_screen = SCREEN_SETTINGS;
    g_nav_repeat = false;
    draw_title_only(STR_MENU_SETTINGS);
    draw_sub_rows();
    draw_hint(false);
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
    draw_page(STR_MENU_DIAGNOSTICS);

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
    draw_hint(true);
}

static void draw_confirm_reset(void)
{
    draw_page(STR_MENU_DEFAULTS);
    ui_draw_text_centered(50U, STR_CONFIRM_RESET, MENU_FG);
    draw_hint(true);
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
    ui_draw_text_centered(y, line, MENU_DIM);
}

static void draw_about(void)
{
    draw_page(STR_MENU_ABOUT);
    ui_draw_text_centered(32U, OPENLCR_VERSION_STRING, MENU_FG);
    draw_built_line(46U);
    ui_draw_text_centered(62U, STR_ABOUT_CREATED_BY, MENU_DIM);
    ui_draw_text_centered(74U, STR_ABOUT_AUTHOR, MENU_FG);
    ui_draw_text_centered(86U, STR_ABOUT_GITHUB, MENU_ACCENT);
    draw_hint(true);
}

static void open_list(uint8_t selected)
{
    g_selected = selected;
    g_sub_sel = 0U;
    g_open_mode = (uint8_t)MANUAL_MODE_NONE;
    g_screen = SCREEN_LIST;
    g_nav_repeat = false;
    g_nav_repeat_ticks = 0U;
    draw_list_full();
}

void menu_open(void)
{
    open_list(0U);
}

void menu_reopen_pc(void)
{
    open_list(ITEM_PC_MODE);
}

void menu_reopen_measurement(uint8_t manual_mode)
{
    uint8_t slot = (manual_mode >= (uint8_t)MANUAL_MODE_CONTINUITY
                    && manual_mode <= (uint8_t)MANUAL_MODE_ONEWIRE)
                 ? (uint8_t)(manual_mode - (uint8_t)MANUAL_MODE_CONTINUITY) : 0U;
    g_selected = ITEM_MEASUREMENTS;
    g_sub_sel = slot;
    g_open_mode = (uint8_t)MANUAL_MODE_NONE;
    g_screen = SCREEN_MEASUREMENTS;
    g_nav_repeat = false;
    g_nav_repeat_ticks = 0U;
    draw_list_chrome(STR_MENU_MEASUREMENTS);
    draw_sub_rows();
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
    if ((g_screen != SCREEN_LIST && g_screen != SCREEN_MEASUREMENTS
         && g_screen != SCREEN_SETTINGS) || !input_mode_pressed()) {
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

static void setting_test_short(void)
{
    switch (g_sub_sel) {
    case SETTING_THRESH:
        settings_step_continuity();
        break;
    case SETTING_BUZZER:
        settings_toggle_buzzer();
        if (settings_const()->buzzer_on != 0U) {
            lcr_beep_schedule(50U);
        }
        break;
    case SETTING_AUTO_OFF:
        settings_step_auto_off();
        break;
    case SETTING_DEFAULTS:
        g_screen = SCREEN_CONFIRM_RESET;
        draw_confirm_reset();
        return;
    default:
        return;
    }
    g_dirty = true;
    draw_sub_row(g_sub_sel, true);
}

static menu_result_t list_test_short(void)
{
    switch (g_selected) {
    case ITEM_MEASUREMENTS:
        open_submenu(SCREEN_MEASUREMENTS, STR_MENU_MEASUREMENTS);
        break;
    case ITEM_SETTINGS:
        open_submenu(SCREEN_SETTINGS, STR_MENU_SETTINGS);
        break;
    case ITEM_DIAGNOSTICS:
        g_screen = SCREEN_DIAGNOSTICS;
        draw_diagnostics_detail();
        break;
    case ITEM_PC_MODE:
        return MENU_RESULT_PC;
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
    draw_title_only(STR_MENU_TITLE);
    draw_list_rows();
    draw_hint(false);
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
        if (g_screen == SCREEN_MEASUREMENTS || g_screen == SCREEN_SETTINGS) {
            return back_to_tools();
        }
        if (g_screen == SCREEN_CONFIRM_RESET) {
            return back_to_settings();
        }
        return back_to_list();
    }
    if (g_screen == SCREEN_LIST || g_screen == SCREEN_MEASUREMENTS
        || g_screen == SCREEN_SETTINGS) {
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
            g_open_mode = (uint8_t)(g_sub_sel + (uint8_t)MANUAL_MODE_CONTINUITY);
            return MENU_RESULT_OPEN;
        }
        return MENU_RESULT_CONTINUE;
    }
    if (g_screen == SCREEN_SETTINGS) {
        if (event == INPUT_EVENT_TEST_SHORT) {
            setting_test_short();
        }
        return MENU_RESULT_CONTINUE;
    }
    if (g_screen == SCREEN_CONFIRM_RESET) {
        if (event == INPUT_EVENT_TEST_SHORT) { /* OK = yes, wipe user data */
            (void)storage_erase_page();
            settings_reset_defaults();
            g_dirty = false;
            return MENU_RESULT_RECALIBRATE;
        }
        if (event == INPUT_EVENT_MODE_SHORT || event == INPUT_EVENT_MODE_LONG) {
            return back_to_settings(); /* back = no */
        }
        return MENU_RESULT_CONTINUE;
    }
    /* Diagnostics and about detail pages: ZENER long backs out to the list. */
    if (event == INPUT_EVENT_MODE_LONG) {
        return back_to_list();
    }
    /* Diagnostics and about detail pages: OK or back returns. */
    if (event == INPUT_EVENT_TEST_SHORT || event == INPUT_EVENT_MODE_SHORT) {
        return back_to_list();
    }
    return MENU_RESULT_CONTINUE;
}
