/* Transient manual functions: Continuity, Live R, Potentiometer and
 * DHT11/DHT22 sensor test, opened from Tools → Measurements.
 *
 * Resistance modes use the bounded per-pair measure_manual_resistance()
 * primitive with stock settling selectors (one socket pair per main-loop
 * tick). PB3 is raised once on entering/resuming the active mode and lowered
 * on Hold/menu/Zener/IR/low-battery/power-off; probe
 * pins return to analog between readings.
 *
 * Potentiometer mode measures all three socket pairs into smoothed values,
 * detects the wiper/end mapping only while the wiper is clearly inside the
 * track, and then locks that mapping so pads/roles never flip near endpoints.
 * It reports total/legs/position with an incremental position bar, clamps
 * endpoint leg dropouts, flags WEAR on sustained leg-sum mismatch, WIPER when
 * the wiper path is lost and OPEN when the end-to-end path is lost, counts
 * fault episodes, and keeps span/mismatch/faults on the ZENER info page.
 *
 * DHT11/DHT22 mode probes all six pinout permutations (cached mapping first),
 * auto-detects DHT11 vs DHT22, shows a realistic sensor/pinout graphic and
 * value-only partial refresh, and exposes a ZENER-toggled info page with
 * type/pinout/raw
 * bytes/checksum/frame/error/last-status diagnostics.  Caveats: wrong
 * candidates briefly bias the sensor through the frontend resistors and pin
 * current/voltage is unverified; an external 4.7k-10k DATA pull-up is
 * recommended.  DHT/Pot toggle their Info page on short MODE/ZENER; resistance
 * modes ignore that press and stay on their main screen.
 */
#include "manual.h"

#include "board.h"
#include "config.h"
#include "dht.h"
#include "dht_decode.h"
#include "onewire.h"
#include "ui_strings.h"
#include "inputs.h"
#include "lcd.h"
#include "math.h"
#include "measure.h"
#include "measure_extra.h"
#include "probe.h"
#include "regs.h"
#include "settings.h"
#include "ui_text.h"

#define MANUAL_BG     0x0000U
#define MANUAL_FG     0xffffU
#define MANUAL_DIM    0xa534U
#define MANUAL_ACCENT 0x07e0U

#define MANUAL_SCAN_PERIOD_TICKS 2U /* 10 ms pace between completed manual scans */
#define LIVE_RESCAN_TICKS 400U      /* 2 s full-pair rescan for active Live R/Continuity */
#define DHT_SETTLE_TICKS  200U /* 1 s settle per pinout candidate */
#define DHT_OFF_TICKS      10U /* 50 ms power-off between candidates */
#define DHT11_PERIOD_TICKS 200U/* 1 s between DHT11 reads */
#define DHT22_PERIOD_TICKS 400U/* 2 s between DHT22 reads */
#define OW_PERIOD_TICKS    160U/* 800 ms conversion/read cycle */
#define DHT_DETECTING_STATUS 3U
#define PAIR_COUNT 3U
#define POT_MISS_LIMIT 3U
#define POT_LOCK_CYCLES 3U
#define POT_STABLE_CYCLES 3U
#define POT_WEAR_PCT 20U
#define POT_STATUS_NONE 0U
#define POT_STATUS_OK 1U
#define POT_STATUS_WEAR 2U
#define POT_STATUS_OPEN 3U
#define POT_STATUS_WIPER 4U
#define POT_BAR_X 11U
#define POT_BAR_Y 55U
#define POT_BAR_W 106U
#define POT_BAR_H 10U
#define POT_BAR_COLOR 0x05ffU

typedef struct {
    bool res_valid;
    uint64_t res_deci;
    uint8_t ra;
    uint8_t rb;
} manual_sample_t;

typedef struct {
    uint8_t valid[PAIR_COUNT];
    uint32_t value[PAIR_COUNT];
    uint8_t flag[PAIR_COUNT];
} manual_pairs_t;

static uint8_t g_active;
static uint8_t g_mode;
static uint8_t g_pc_mode;
static uint8_t g_hold;
static uint8_t g_redraw;
static uint8_t g_info_page;
static uint8_t g_dht_powered;
static uint32_t g_next_tick;

/* Fast manual resistance pair measurement state. */
static manual_pairs_t g_pairs;
static uint8_t g_pair_step; /* PAIR_COUNT = idle; set by activate/stop */
static uint8_t g_live_pair; /* active pair for Continuity/Live R, PAIR_COUNT = scan all */
static uint32_t g_live_rescan_tick;
static const uint8_t kPairR0[PAIR_COUNT] = {0U, 0U, 1U};
static const uint8_t kPairR1[PAIR_COUNT] = {1U, 2U, 2U};
static const uint8_t kPairR2[PAIR_COUNT] = {2U, 1U, 0U};

static uint8_t g_res_valid;
static uint64_t g_res_deci;
static uint8_t g_res_ra;
static uint8_t g_res_rb;

static uint8_t g_pot_valid;
static uint8_t g_pot_mapped;
static uint64_t g_pot_total;
static uint64_t g_pot_leg_l;
static uint64_t g_pot_leg_r;
static uint8_t g_pot_wiper;
static uint8_t g_pot_end_a;
static uint8_t g_pot_end_b;
static uint8_t g_pot_total_idx;
static uint8_t g_pot_leg_l_idx;
static uint8_t g_pot_leg_r_idx;
static uint64_t g_pot_pair_value[PAIR_COUNT];
static uint8_t g_pot_pair_miss[PAIR_COUNT];
static uint8_t g_pot_cand;
static uint8_t g_pot_cand_count;
static uint8_t g_pot_pos;
static uint8_t g_pot_track_status;
static uint16_t g_pot_faults;
static uint8_t g_pot_min_pos;
static uint8_t g_pot_max_pos;
static uint8_t g_pot_mismatch;
static uint8_t g_pot_wear_score;
static uint8_t g_pot_signal_miss;
static uint8_t g_pot_bad_active;
static uint8_t g_pot_stable;

/* DHT state. */
static uint8_t g_dht_status;
static uint8_t g_dht_type;
static uint32_t g_dht_humi_tenths;
static int32_t g_dht_temp_tenths;
static dht_pinout_t g_dht_pinout;
static dht_pinout_t g_dht_last_pinout;
static uint8_t g_dht_last_valid;
static uint8_t g_dht_detected;
static uint8_t g_dht_detect_step;
static uint8_t g_dht_off_pending;
static uint8_t g_dht_finished;
static uint8_t g_dht_raw[9];
static uint8_t g_ow_rom[OW_ROM_SIZE];
static uint8_t g_dht_have_raw;
static uint8_t g_dht_checksum_ok;
static uint8_t g_dht_last_status; /* 0 OK, 1 timeout, 2 checksum, 3 bad, 4 idle */
static uint32_t g_dht_frames;
static uint32_t g_dht_errors;

/* Screen incremental-draw state. */
static uint8_t g_res_bg_valid;
static uint8_t g_res_drawn_mode;
static uint8_t g_res_drawn_valid;
static uint8_t g_res_drawn_ra;
static uint8_t g_res_drawn_rb;
static char g_res_drawn_value[24];
static char g_res_drawn_status[24];

static uint8_t g_dht_bg_valid;
static uint8_t g_dht_drawn_type;
static uint8_t g_dht_drawn_detected;
static dht_pinout_t g_dht_drawn_pinout;
static uint8_t g_dht_drawn_state;
static uint8_t g_dht_drawn_recheck;
static char g_dht_drawn_hum[12];
static char g_dht_drawn_temp[12];

static uint8_t g_pot_bg_valid;
static uint8_t g_pot_drawn_mapped;
static uint8_t g_pot_drawn_wiper;
static uint8_t g_pot_drawn_ea;
static uint8_t g_pot_drawn_eb;
static uint8_t g_pot_bar_width;
static char g_pot_lines[4][24];

static uint8_t g_info_bg_valid;
static uint8_t g_info_pot_mapped;
static char g_info_lines[7][24];

/* Block-averaging accumulator (compile-time cycle count). */
static uint8_t g_acc_count;
static uint64_t g_acc_res;
static uint8_t g_acc_ra;
static uint8_t g_acc_rb;

static void text_at(uint8_t x, uint8_t y, const char *s, uint16_t fg)
{
    lcr_lcd_draw_text12(x, y, s, fg, MANUAL_BG);
}

static bool mode_is_dht(uint8_t mode)
{
    return mode == (uint8_t)MANUAL_MODE_DHT;
}

static bool mode_is_ow(uint8_t mode)
{
    return mode == (uint8_t)MANUAL_MODE_ONEWIRE;
}

static bool mode_is_sensor(uint8_t mode)
{
    return mode_is_dht(mode) || mode_is_ow(mode);
}

static void format_tenths(int32_t tenths, char out[12])
{
    uint8_t n = 0U;
    uint32_t mag;
    if (tenths < 0) {
        out[n++] = '-';
        mag = (uint32_t)(-tenths);
    } else {
        mag = (uint32_t)tenths;
    }
    char digits[11];
    ui_format_u32(udiv32(mag, 10UL), digits);
    for (uint8_t i = 0U; digits[i] != '\0' && n < 9U; ++i) {
        out[n++] = digits[i];
    }
    out[n++] = '.';
    out[n++] = (char)('0' + (mag % 10UL));
    out[n] = '\0';
}

static void format_ohms(uint64_t deciohm, char out[24])
{
    uint8_t n = 0U;
    uint32_t tenths;
    const char *unit;
    if (deciohm < 100000ULL) {
        tenths = (uint32_t)deciohm;
        unit = STR_UNIT_SP_OHM;
    } else if (deciohm < 100000000ULL) {
        tenths = udiv64_32(deciohm, 1000UL);
        unit = STR_UNIT_SP_KOHM;
    } else {
        tenths = udiv64_32(deciohm, 1000000UL);
        unit = STR_UNIT_SP_MOHM;
    }
    uint32_t whole = udiv32(tenths, 10UL);
    uint32_t frac = tenths - whole * 10UL;
    char digits[11];
    ui_format_u32(whole, digits);
    ui_text_append(out, &n, digits, 21U);
    ui_text_append(out, &n, ".", 21U);
    char f[2];
    f[0] = (char)('0' + (frac % 10UL));
    f[1] = '\0';
    ui_text_append(out, &n, f, 21U);
    ui_text_append(out, &n, unit, 21U);
}

static void build_labeled(char *out, const char *label, const char *value)
{
    uint8_t n = 0U;
    out[0] = '\0';
    ui_text_append(out, &n, label, 21U);
    ui_text_append(out, &n, " ", 21U);
    ui_text_append(out, &n, value, 21U);
}

static void build_pin_pos(char out[24], uint8_t wiper)
{
    uint8_t n = 0U;
    out[0] = '\0';
    ui_text_append(out, &n, "W", 21U);
    char pin[3];
    pin[0] = (char)('1' + wiper);
    pin[1] = '\0';
    ui_text_append(out, &n, pin, 21U);
    ui_text_append(out, &n, " ", 21U);
    ui_text_append(out, &n, STR_MANUAL_POS, 21U);
}

static void draw_badge(void)
{
    lcr_lcd_fill_rect(0U, 2U, 24U, 14U, MANUAL_BG);
    if (g_hold != 0U) {
        text_at(0U, 4U, STR_MANUAL_HOLD, MANUAL_DIM);
    }
}

static void frontend_enable(void)
{
    GPIOB_BSRR = (1UL << 3);
}

static void frontend_release(void)
{
    probe_configure(0x1000U);
    GPIOB_BRR = (1UL << 3);
}

static void patch_field_fg(char *drawn, uint8_t cap, const char *value,
                           uint8_t x, uint8_t y, uint16_t fg)
{
    if (ui_text_same(drawn, value)) {
        return;
    }
    uint8_t old_cells = (uint8_t)ui_text_cells(drawn);
    uint8_t new_cells = (uint8_t)ui_text_cells(value);
    uint8_t cells = (old_cells > new_cells) ? old_cells : new_cells;
    uint8_t keep = 0U;
    if (old_cells == new_cells) {
        /* Keep identical trailing unit/percent glyphs untouched when only
         * digits change and the field length is unchanged. */
        while (keep < cells
               && drawn[cells - 1U - keep] == value[cells - 1U - keep]) {
            ++keep;
        }
    }
    uint8_t changed = (uint8_t)(cells - keep);
    lcr_lcd_fill_rect(x, y, (uint8_t)(changed * 6U), 12U, MANUAL_BG);
    if (keep == 0U) {
        text_at(x, y, value, fg);
    } else {
        for (uint8_t i = 0U; i < changed; ++i) {
            lcr_lcd_draw_char12((uint8_t)(x + i * 6U), y, value[i], fg, MANUAL_BG);
        }
    }
    ui_text_copy(drawn, value, cap);
}

static void patch_field(char *drawn, uint8_t cap, const char *value,
                        uint8_t x, uint8_t y)
{
    patch_field_fg(drawn, cap, value, x, y, MANUAL_FG);
}

static void patch_centered_row(char *drawn, uint8_t cap, const char *value,
                               uint8_t y, uint16_t fg)
{
    if (ui_text_same(drawn, value)) {
        return;
    }
    lcr_lcd_fill_rect(0U, y, 128U, 12U, MANUAL_BG);
    ui_draw_text_centered(y, value, fg);
    ui_text_copy(drawn, value, cap);
}

/* -------------------- DHT pinout & sensor logic -------------------- */

static bool dht_mapping_equal(const dht_pinout_t *a, const dht_pinout_t *b)
{
    return a->vdd == b->vdd && a->data == b->data && a->gnd == b->gnd;
}

static bool dht_step_mapping(uint8_t step, dht_pinout_t *out)
{
    if (g_dht_last_valid != 0U && step == 0U) {
        *out = g_dht_last_pinout;
        return true;
    }
    uint8_t target = (uint8_t)(step - ((g_dht_last_valid != 0U) ? 1U : 0U));
    uint8_t seen = 0U;
    for (uint8_t i = 0U; i < DHT_PINOUT_CANDIDATES; ++i) {
        dht_pinout_t cand;
        if (!dht_pinout_candidate(i, &cand)) {
            continue;
        }
        if (g_dht_last_valid != 0U && dht_mapping_equal(&cand, &g_dht_last_pinout)) {
            continue;
        }
        if (seen == target) {
            *out = cand;
            return true;
        }
        ++seen;
    }
    return false;
}

static void dht_power_candidate(uint32_t now)
{
    dht_pinout_t map;
    if (!dht_step_mapping(g_dht_detect_step, &map) || !dht_power_on(&map)) {
        dht_power_off();
        g_dht_powered = 0U;
        g_dht_finished = 1U;
        g_dht_status = (uint8_t)DHT_TIMEOUT;
        return;
    }
    g_dht_pinout = map;
    g_dht_powered = 1U;
    g_next_tick = now + DHT_SETTLE_TICKS;
}

static void dht_begin_detection(uint32_t now)
{
    if (g_dht_powered != 0U) {
        dht_power_off();
        g_dht_powered = 0U;
    }
    g_dht_type = mode_is_ow(g_mode) ? OW_TYPE_FLAG : DHT_TYPE_UNKNOWN;
    for (uint8_t i = 0U; i < OW_ROM_SIZE; ++i) {
        g_ow_rom[i] = 0U;
    }
    g_dht_detected = 0U;
    g_dht_detect_step = 0U;
    g_dht_off_pending = 0U;
    g_dht_finished = 0U;
    g_dht_status = DHT_DETECTING_STATUS;
    dht_power_candidate(now);
}

static bool dht_update_values(const uint8_t bytes[5])
{
    uint8_t type = dht_detect_type(bytes);
    if (type == DHT_TYPE_UNKNOWN) {
        return false;
    }
    g_dht_type = type;
    g_dht_humi_tenths = (uint32_t)dht_humidity_tenths(type, bytes);
    g_dht_temp_tenths = (int32_t)dht_temperature_tenths(type, bytes);
    return true;
}

static uint32_t dht_period_ticks(void)
{
    return (g_dht_type == DHT_TYPE_DHT11) ? DHT11_PERIOD_TICKS : DHT22_PERIOD_TICKS;
}

static void dht_save_raw(const uint8_t bytes[5], bool checksum_ok)
{
    for (uint32_t i = 0U; i < 5U; ++i) {
        g_dht_raw[i] = bytes[i];
    }
    g_dht_have_raw = 1U;
    g_dht_checksum_ok = checksum_ok ? 1U : 0U;
}

static void dht_record_result(const uint8_t bytes[5], dht_status_t st)
{
    if (st == DHT_OK) {
        dht_save_raw(bytes, true);
        if (dht_update_values(bytes)) {
            g_dht_status = 0U;
            g_dht_last_status = 0U;
            ++g_dht_frames;
        } else {
            g_dht_status = 2U;
            g_dht_last_status = 3U;
            ++g_dht_errors;
        }
    } else if (st == DHT_CHECKSUM) {
        dht_save_raw(bytes, false);
        g_dht_status = 2U;
        g_dht_last_status = 2U;
        ++g_dht_errors;
    } else {
        g_dht_status = 1U;
        g_dht_last_status = 1U;
        ++g_dht_errors;
    }
}

static void ow_record_result(uint8_t st)
{
    if (st == 0U) {
        g_dht_have_raw = 1U;
        g_dht_checksum_ok = 1U;
        g_dht_status = 0U;
        g_dht_last_status = 0U;
        ++g_dht_frames;
        int32_t tenths = (int32_t)onewire_temperature_raw(
            (uint8_t)(g_dht_type & OW_FAMILY_MASK), g_dht_raw) * 10;
        uint32_t mag = (tenths < 0) ? (uint32_t)(-tenths) : (uint32_t)tenths;
        mag = (mag + 8U) >> 4;
        g_dht_temp_tenths = (tenths < 0) ? -(int32_t)mag : (int32_t)mag;
    } else if (st == 2U) {
        g_dht_have_raw = 1U;
        g_dht_checksum_ok = 0U;
        g_dht_status = 2U;
        g_dht_last_status = 2U;
        ++g_dht_errors;
    } else {
        g_dht_status = 1U;
        g_dht_last_status = 1U;
        ++g_dht_errors;
    }
}

/* -------------------- Fast manual resistance/Pot -------------------- */

static bool rl_to_deci(uint32_t value, uint8_t flag, uint64_t *out)
{
    if (flag == 0U) {
        *out = (uint64_t)value;
        return true;
    }
    if (flag == 1U) {
        *out = (uint64_t)value * 1000ULL;
        return true;
    }
    if (flag == 2U) {
        *out = (uint64_t)value * 1000000ULL;
        return true;
    }
    return false;
}

static bool pair_has(uint8_t r0, uint8_t r1, uint8_t a, uint8_t b)
{
    return (r0 == a && r1 == b) || (r0 == b && r1 == a);
}

static void parse_pairs(manual_sample_t *sample, uint8_t *best_pair)
{
    sample->res_valid = false;
    *best_pair = PAIR_COUNT;
    bool any = false;
    uint8_t best = 0U;
    uint64_t min = 0ULL;
    for (uint8_t i = 0U; i < PAIR_COUNT; ++i) {
        uint64_t val;
        if (g_pairs.valid[i] != 0U
            && rl_to_deci(g_pairs.value[i], g_pairs.flag[i], &val)
            && (!any || val < min)) {
            min = val;
            best = i;
            any = true;
        }
    }
    if (any) {
        sample->res_valid = true;
        sample->res_deci = min;
        sample->ra = kPairR0[best];
        sample->rb = kPairR1[best];
        *best_pair = best;
    }
}

static uint8_t pot_percent(uint64_t part, uint64_t whole)
{
    if (whole == 0ULL) {
        return 0U;
    }
    while (whole > 0xffffffffULL) {
        whole >>= 1;
        part >>= 1;
    }
    uint32_t pct = udiv64_32(part * 100ULL + (whole >> 1), (uint32_t)whole);
    return (uint8_t)((pct > 100UL) ? 100UL : pct);
}

static void pot_reset_state(void)
{
    g_pot_valid = 0U;
    g_pot_mapped = 0U;
    g_pot_total = 0ULL;
    g_pot_leg_l = 0ULL;
    g_pot_leg_r = 0ULL;
    g_pot_wiper = 0U;
    g_pot_end_a = 0U;
    g_pot_end_b = 0U;
    g_pot_total_idx = 0U;
    g_pot_leg_l_idx = 0U;
    g_pot_leg_r_idx = 0U;
    for (uint8_t i = 0U; i < PAIR_COUNT; ++i) {
        g_pot_pair_value[i] = 0ULL;
        g_pot_pair_miss[i] = POT_MISS_LIMIT;
    }
    g_pot_cand = 0U;
    g_pot_cand_count = 0U;
    g_pot_pos = 0U;
    g_pot_track_status = POT_STATUS_NONE;
    g_pot_faults = 0U;
    g_pot_min_pos = 0xffU;
    g_pot_max_pos = 0U;
    g_pot_mismatch = 0U;
    g_pot_wear_score = 0U;
    g_pot_signal_miss = 0U;
    g_pot_bad_active = 0U;
    g_pot_stable = 0U;
}

static void pot_lock_mapping(uint8_t total_idx)
{
    uint8_t ea = kPairR0[total_idx];
    uint8_t eb = kPairR1[total_idx];
    if (ea > eb) {
        uint8_t t = ea;
        ea = eb;
        eb = t;
    }
    g_pot_end_a = ea;
    g_pot_end_b = eb;
    g_pot_wiper = (uint8_t)(3U - ea - eb);
    g_pot_total_idx = total_idx;
    g_pot_leg_l_idx = 0U;
    g_pot_leg_r_idx = 0U;
    for (uint8_t i = 0U; i < PAIR_COUNT; ++i) {
        if (pair_has(kPairR0[i], kPairR1[i], g_pot_wiper, ea)) {
            g_pot_leg_l_idx = i;
        }
        if (pair_has(kPairR0[i], kPairR1[i], g_pot_wiper, eb)) {
            g_pot_leg_r_idx = i;
        }
    }
    g_pot_mapped = 1U;
    g_pot_valid = 0U;
    g_pot_cand_count = 0U;
    g_pot_wear_score = 0U;
    g_pot_mismatch = 0U;
    g_pot_faults = 0U;
    g_pot_bad_active = 0U;
    g_pot_min_pos = 0xffU;
    g_pot_max_pos = 0U;
    g_pot_stable = 0U;
    g_pot_track_status = POT_STATUS_OK;
}

static void pot_process_cycle(void)
{
    bool raw_ok[PAIR_COUNT];
    uint64_t raw[PAIR_COUNT];
    bool any_raw = false;
    for (uint8_t i = 0U; i < PAIR_COUNT; ++i) {
        uint64_t deci = 0ULL;
        bool ok = g_pairs.valid[i] != 0U
               && rl_to_deci(g_pairs.value[i], g_pairs.flag[i], &deci);
        raw_ok[i] = ok;
        raw[i] = ok ? deci : 0ULL;
        if (ok) {
            any_raw = true;
            if (g_pot_pair_miss[i] == 0U) {
                g_pot_pair_value[i] = (g_pot_pair_value[i] * 3ULL + deci + 2ULL) >> 2;
            } else {
                g_pot_pair_value[i] = deci;
            }
            g_pot_pair_miss[i] = 0U;
        } else if (g_pot_pair_miss[i] < POT_MISS_LIMIT) {
            ++g_pot_pair_miss[i];
        }
    }
    if (any_raw) {
        g_pot_signal_miss = 0U;
    } else if (g_pot_signal_miss < POT_MISS_LIMIT) {
        ++g_pot_signal_miss;
    }

    if (g_pot_mapped == 0U) {
        uint64_t det[PAIR_COUNT];
        for (uint8_t i = 0U; i < PAIR_COUNT; ++i) {
            if (raw_ok[i]) {
                det[i] = raw[i];
            } else if (g_pot_pair_miss[i] > 0U
                       && g_pot_pair_miss[i] < POT_MISS_LIMIT) {
                det[i] = g_pot_pair_value[i];
            } else {
                g_pot_cand_count = 0U;
                return;
            }
        }
        uint8_t best = 0xffU;
        uint64_t best_total = 0ULL;
        for (uint8_t t = 0U; t < PAIR_COUNT; ++t) {
            uint64_t total = det[t];
            if (total == 0ULL) {
                continue;
            }
            uint64_t l1 = det[(uint8_t)((t + 1U) % PAIR_COUNT)];
            uint64_t l2 = det[(uint8_t)((t + 2U) % PAIR_COUNT)];
            if (l1 * 100ULL >= total * 97ULL || l2 * 100ULL >= total * 97ULL) {
                continue;
            }
            uint64_t sum = l1 + l2;
            uint64_t diff = (sum > total) ? (sum - total) : (total - sum);
            if (diff * 100ULL > total * 50ULL) {
                continue;
            }
            if (best == 0xffU || total > best_total) {
                best = t;
                best_total = total;
            }
        }
        if (best != 0xffU) {
            if (g_pot_cand == best) {
                if (g_pot_cand_count < 255U) {
                    ++g_pot_cand_count;
                }
            } else {
                g_pot_cand = best;
                g_pot_cand_count = 1U;
            }
            if (g_pot_cand_count >= POT_LOCK_CYCLES) {
                pot_lock_mapping(best);
                for (uint8_t i = 0U; i < PAIR_COUNT; ++i) {
                    g_pot_pair_value[i] = det[i];
                    g_pot_pair_miss[i] = 0U;
                }
            }
        } else {
            g_pot_cand_count = 0U;
        }
        if (g_pot_mapped == 0U) {
            return;
        }
    }

    bool total_ok = g_pot_pair_miss[g_pot_total_idx] < POT_MISS_LIMIT;
    bool leg_l_ok = g_pot_pair_miss[g_pot_leg_l_idx] < POT_MISS_LIMIT;
    bool leg_r_ok = g_pot_pair_miss[g_pot_leg_r_idx] < POT_MISS_LIMIT;
    uint64_t total = g_pot_pair_value[g_pot_total_idx];
    uint64_t ll = g_pot_pair_value[g_pot_leg_l_idx];
    uint64_t rr = g_pot_pair_value[g_pot_leg_r_idx];
    if (total_ok && total != 0ULL) {
        if (!leg_l_ok && leg_r_ok && rr * 100ULL >= total * 80ULL) {
            ll = 0ULL;
            leg_l_ok = true;
        } else if (!leg_r_ok && leg_l_ok && ll * 100ULL >= total * 80ULL) {
            rr = 0ULL;
            leg_r_ok = true;
        }
    }
    bool bad = (!total_ok) || (!leg_l_ok) || (!leg_r_ok);
    if (bad && g_pot_bad_active == 0U) {
        if (g_pot_faults < 99U) {
            ++g_pot_faults;
        }
    }
    g_pot_bad_active = bad ? 1U : 0U;

    if (!total_ok) {
        g_pot_track_status = POT_STATUS_OPEN;
        g_pot_stable = 0U;
        return;
    }
    if (!leg_l_ok || !leg_r_ok) {
        g_pot_track_status = POT_STATUS_WIPER;
        g_pot_stable = 0U;
        return;
    }
    g_pot_total = total;
    g_pot_leg_l = ll;
    g_pot_leg_r = rr;
    uint64_t sum = ll + rr;
    uint8_t new_pos = pot_percent(ll, sum);
    if (g_pot_valid != 0U) {
        uint8_t delta = (new_pos > g_pot_pos) ? (uint8_t)(new_pos - g_pot_pos)
                                               : (uint8_t)(g_pot_pos - new_pos);
        if (delta > 1U) {
            g_pot_stable = 0U;
        } else if (g_pot_stable < POT_STABLE_CYCLES) {
            ++g_pot_stable;
        }
    } else {
        g_pot_stable = 0U;
    }
    g_pot_pos = new_pos;
    uint64_t diff = (sum > total) ? (sum - total) : (total - sum);
    uint32_t mis = pot_percent(diff, total);
    g_pot_mismatch = (uint8_t)((mis > 99UL) ? 99UL : mis);
    if (g_pot_stable >= POT_STABLE_CYCLES) {
        if (mis > POT_WEAR_PCT) {
            if (g_pot_wear_score < 4U) {
                ++g_pot_wear_score;
            }
        } else if (g_pot_wear_score > 0U) {
            --g_pot_wear_score;
        }
    }
    g_pot_track_status = (g_pot_wear_score >= 3U) ? POT_STATUS_WEAR : POT_STATUS_OK;
    if (g_pot_min_pos == 0xffU) {
        g_pot_min_pos = g_pot_pos;
        g_pot_max_pos = g_pot_pos;
    } else {
        if (g_pot_pos < g_pot_min_pos) {
            g_pot_min_pos = g_pot_pos;
        }
        if (g_pot_pos > g_pot_max_pos) {
            g_pot_max_pos = g_pot_pos;
        }
    }
    g_pot_valid = 1U;
}

static void reset_accumulator(void)
{
    g_acc_count = 0U;
    g_acc_res = 0ULL;
}

static bool accumulate_sample(const manual_sample_t *sample, bool *cleared)
{
    *cleared = false;
    uint8_t factor = (uint8_t)OPENLCR_MANUAL_AVG_CYCLES;
    if (factor == 0U) {
        factor = 1U;
    }
    if (factor > 4U) {
        factor = 4U;
    }
    if (!sample->res_valid) {
        g_res_valid = 0U;
        reset_accumulator();
        *cleared = true;
        return true;
    }
    if (g_acc_count == 0U || g_acc_ra != sample->ra || g_acc_rb != sample->rb) {
        g_acc_count = 0U;
        g_acc_res = 0ULL;
        g_acc_ra = sample->ra;
        g_acc_rb = sample->rb;
    }
    g_acc_res += sample->res_deci;
    ++g_acc_count;
    if (g_acc_count < factor) {
        return false;
    }
    g_res_deci = udiv64_32(g_acc_res, g_acc_count);
    g_res_ra = sample->ra;
    g_res_rb = sample->rb;
    g_res_valid = 1U;
    reset_accumulator();
    return true;
}

/* -------------------- Screen drawing -------------------- */

static const char *threshold_text(void)
{
    static const char *const ids[4] = {
        STR_CONT_5, STR_CONT_10, STR_CONT_50, STR_CONT_100
    };
    uint8_t code = settings_const()->continuity_code;
    if (code >= (uint8_t)SETTINGS_CONT_COUNT) {
        code = (uint8_t)SETTINGS_CONT_10OHM;
    }
    return ids[code];
}

static uint16_t resistance_status(char *status, uint8_t cap)
{
    if (g_mode == (uint8_t)MANUAL_MODE_CONTINUITY) {
        if (g_res_valid != 0U
            && g_res_deci <= (uint64_t)settings_continuity_ohms() * 10ULL) {
            ui_text_copy(status, STR_CONTINUITY, cap);
            return MANUAL_ACCENT;
        }
    } else if (g_res_valid != 0U) {
        ui_text_copy(status, g_hold ? STR_MANUAL_HOLD : STR_MANUAL_LIVE, cap);
        return g_hold ? MANUAL_DIM : MANUAL_ACCENT;
    }
    ui_text_copy(status, STR_MANUAL_OPEN, cap);
    return MANUAL_DIM;
}

static void resistance_screen_update(void)
{
    uint8_t valid = (g_res_valid != 0U) ? 1U : 0U;
    uint8_t ra = g_res_ra;
    uint8_t rb = g_res_rb;
    bool bg_changed = (g_res_bg_valid == 0U) || (g_res_drawn_mode != g_mode)
        || (g_res_drawn_valid != valid)
        || (valid != 0U && (g_res_drawn_ra != ra || g_res_drawn_rb != rb));
    if (bg_changed) {
        ui_draw_resistance_backdrop((g_mode == (uint8_t)MANUAL_MODE_CONTINUITY) ? 0U : 1U,
                                    valid, ra, rb);
        draw_badge();
        if (g_mode == (uint8_t)MANUAL_MODE_CONTINUITY) {
            char line[24];
            build_labeled(line, STR_MANUAL_THRESH, threshold_text());
            ui_draw_text_centered(70U, line, MANUAL_DIM);
        }
        text_at(5U, 86U, STR_VALUE, MANUAL_FG);
        ui_draw_text_centered(114U, STR_MANUAL_HINT, MANUAL_FG);
        g_res_bg_valid = 1U;
        g_res_drawn_mode = g_mode;
        g_res_drawn_valid = valid;
        g_res_drawn_ra = ra;
        g_res_drawn_rb = rb;
        g_res_drawn_value[0] = '\0';
        g_res_drawn_status[0] = '\0';
    }
    char val[24];
    if (valid != 0U) {
        format_ohms(g_res_deci, val);
    } else {
        val[0] = '-'; val[1] = '-'; val[2] = '-'; val[3] = '\0';
    }
    patch_field(g_res_drawn_value, sizeof(g_res_drawn_value), val, 42U, 86U);
    char status[24];
    uint16_t fg = resistance_status(status, sizeof(status));
    patch_centered_row(g_res_drawn_status, sizeof(g_res_drawn_status),
                       status, 100U, fg);
}

static const char *pot_status_text(void)
{
    if (g_pot_track_status == POT_STATUS_OK) {
        return STR_STATUS_OK;
    }
    if (g_pot_track_status == POT_STATUS_WEAR) {
        return STR_POT_WEAR;
    }
    if (g_pot_track_status == POT_STATUS_WIPER) {
        return STR_POT_WIPER;
    }
    return STR_MANUAL_OPEN;
}

static const char *pot_prompt(void)
{
    return (g_pot_signal_miss >= POT_MISS_LIMIT)
                  ? STR_MANUAL_OPEN : STR_POT_TURN;
}

static uint16_t pot_status_color(void)
{
    if (g_pot_track_status == POT_STATUS_OK) {
        return MANUAL_ACCENT;
    }
    if (g_pot_track_status == POT_STATUS_WEAR) {
        return 0xfc21U;
    }
    return 0xf800U;
}

static void pot_info_screen_update(void)
{
    bool mapped = (g_pot_mapped != 0U && g_pot_valid != 0U);
    if (g_info_bg_valid == 0U || g_info_pot_mapped != (mapped ? 1U : 0U)) {
        ui_draw_manual_info_backdrop(STR_POT_INFO, STR_ZENER_BACK_HINT);
        draw_badge();
        g_info_bg_valid = 1U;
        g_info_pot_mapped = mapped ? 1U : 0U;
        for (uint8_t i = 0U; i < 7U; ++i) {
            g_info_lines[i][0] = '\0';
        }
        if (mapped) {
            text_at(4U, 28U, STR_MANUAL_TOTAL, MANUAL_FG);
            text_at(4U, 42U, STR_L, MANUAL_FG);
            text_at(4U, 56U, STR_MANUAL_R, MANUAL_FG);
            char prefix[24];
            build_pin_pos(prefix, g_pot_wiper);
            text_at(4U, 70U, prefix, MANUAL_FG);
            text_at(4U, 84U, STR_POT_SPAN_LABEL, MANUAL_FG);
            text_at(4U, 98U, STR_POT_TRACK_LABEL, MANUAL_FG);
            text_at(76U, 98U, STR_POT_MIS, MANUAL_FG);
        }
    }
    if (!mapped) {
        patch_centered_row(g_info_lines[0], sizeof(g_info_lines[0]),
                           pot_prompt(), 84U, MANUAL_DIM);
        return;
    }
    char val[24];
    char num[12];
    format_ohms(g_pot_total, val);
    patch_field_fg(g_info_lines[0], sizeof(g_info_lines[0]), val,
                   46U, 28U, MANUAL_FG);
    format_ohms(g_pot_leg_l, val);
    patch_field_fg(g_info_lines[1], sizeof(g_info_lines[1]), val,
                   22U, 42U, MANUAL_FG);
    format_ohms(g_pot_leg_r, val);
    patch_field_fg(g_info_lines[2], sizeof(g_info_lines[2]), val,
                   22U, 56U, MANUAL_FG);
    uint8_t n = 0U;
    val[0] = '\0';
    ui_format_u32(g_pot_pos, num);
    ui_text_append(val, &n, num, 21U);
    ui_text_append(val, &n, "%", 21U);
    patch_field_fg(g_info_lines[3], sizeof(g_info_lines[3]), val,
                   52U, 70U, MANUAL_FG);
    n = 0U;
    val[0] = '\0';
    ui_format_u32(g_pot_min_pos, num);
    ui_text_append(val, &n, num, 21U);
    ui_text_append(val, &n, "-", 21U);
    ui_format_u32(g_pot_max_pos, num);
    ui_text_append(val, &n, num, 21U);
    ui_text_append(val, &n, "%", 21U);
    patch_field_fg(g_info_lines[4], sizeof(g_info_lines[4]), val,
                   40U, 84U, MANUAL_FG);
    patch_field_fg(g_info_lines[5], sizeof(g_info_lines[5]),
                   pot_status_text(), 46U, 98U, pot_status_color());
    n = 0U;
    val[0] = '\0';
    ui_format_u32(g_pot_mismatch, num);
    ui_text_append(val, &n, num, 21U);
    ui_text_append(val, &n, "%", 21U);
    patch_field_fg(g_info_lines[6], sizeof(g_info_lines[6]), val,
                   106U, 98U, MANUAL_FG);
}

static void pot_screen_update(void)
{
    if (g_info_page != 0U) {
        pot_info_screen_update();
        return;
    }
    bool mapped = g_pot_mapped != 0U;
    bool bg_changed = (g_pot_bg_valid == 0U)
        || (g_pot_drawn_mapped != (mapped ? 1U : 0U))
        || (mapped && (g_pot_drawn_wiper != g_pot_wiper
                       || g_pot_drawn_ea != g_pot_end_a
                       || g_pot_drawn_eb != g_pot_end_b));
    if (bg_changed) {
        ui_draw_pot_backdrop(mapped ? 1U : 0U, g_pot_wiper, g_pot_end_a, g_pot_end_b);
        draw_badge();
        ui_draw_text_centered(114U, STR_HOLD_INFO_HINT, MANUAL_FG);
        g_pot_bg_valid = 1U;
        g_pot_drawn_mapped = mapped ? 1U : 0U;
        g_pot_drawn_wiper = g_pot_wiper;
        g_pot_drawn_ea = g_pot_end_a;
        g_pot_drawn_eb = g_pot_end_b;
        g_pot_bar_width = 0U;
        for (uint8_t i = 0U; i < 4U; ++i) {
            g_pot_lines[i][0] = '\0';
        }
        if (mapped) {
            text_at(4U, 70U, STR_MANUAL_TOTAL, MANUAL_FG);
            char prefix[24];
            build_pin_pos(prefix, g_pot_wiper);
            text_at(4U, 84U, prefix, MANUAL_FG);
            text_at(4U, 98U, STR_POT_TRACK_LABEL, MANUAL_FG);
            text_at(76U, 98U, STR_POT_ERR, MANUAL_FG);
        }
    }
    if (!mapped || g_pot_valid == 0U) {
        patch_centered_row(g_pot_lines[1], sizeof(g_pot_lines[1]),
                           pot_prompt(), 84U, MANUAL_DIM);
        return;
    }
    uint8_t new_width = (uint8_t)(((uint16_t)g_pot_pos * POT_BAR_W + 50U) / 100U);
    if (new_width != g_pot_bar_width) {
        if (new_width > g_pot_bar_width) {
            lcr_lcd_fill_rect((uint8_t)(POT_BAR_X + g_pot_bar_width), POT_BAR_Y,
                              (uint8_t)(new_width - g_pot_bar_width), POT_BAR_H,
                              POT_BAR_COLOR);
        } else {
            lcr_lcd_fill_rect((uint8_t)(POT_BAR_X + new_width), POT_BAR_Y,
                              (uint8_t)(g_pot_bar_width - new_width), POT_BAR_H,
                              MANUAL_BG);
        }
        g_pot_bar_width = new_width;
    }
    char val[24];
    char num[12];
    format_ohms(g_pot_total, val);
    patch_field_fg(g_pot_lines[0], sizeof(g_pot_lines[0]), val,
                   46U, 70U, MANUAL_FG);
    uint8_t n = 0U;
    val[0] = '\0';
    ui_format_u32(g_pot_pos, num);
    ui_text_append(val, &n, num, 21U);
    ui_text_append(val, &n, "%", 21U);
    patch_field_fg(g_pot_lines[1], sizeof(g_pot_lines[1]), val,
                   52U, 84U, MANUAL_FG);
    patch_field_fg(g_pot_lines[2], sizeof(g_pot_lines[2]),
                   pot_status_text(), 46U, 98U, pot_status_color());
    ui_format_u32((uint32_t)g_pot_faults, num);
    patch_field_fg(g_pot_lines[3], sizeof(g_pot_lines[3]), num,
                   106U, 98U, MANUAL_FG);
}

/* -------------------- DHT screen updates -------------------- */

#define LABEL_VALUE_X(label) ((uint8_t)(4U + (sizeof(label) - 1U) * 6U + 6U))

static const char *sensor_type_text(void)
{
    if (g_dht_type == DHT_TYPE_DHT11) {
        return STR_TEST_DHT11;
    }
    if (g_dht_type == DHT_TYPE_DHT22) {
        return STR_TEST_DHT22;
    }
    return "--";
}

static void dht_info_screen_update(void)
{
    if (g_info_bg_valid == 0U) {
        const char *title = mode_is_ow(g_mode)
            ? onewire_model_name(g_dht_type)
            : STR_DHT_INFO_TITLE;
        ui_draw_manual_info_backdrop(title, STR_ZENER_BACK_HINT);
        draw_badge();
        g_info_bg_valid = 1U;
        for (uint8_t i = 0U; i < 6U; ++i) {
            g_info_lines[i][0] = '\0';
        }
        text_at(4U, 28U,
                mode_is_ow(g_mode) ? STR_DHT_SERIAL_LABEL
                                   : STR_DHT_TYPE_LABEL,
                MANUAL_FG);
        text_at(4U, 42U, STR_DHT_PINS_LABEL, MANUAL_FG);
        text_at(4U, 56U, STR_DHT_RAW_LABEL, MANUAL_FG);
        text_at(4U, 70U, STR_DHT_CHECK_LABEL, MANUAL_FG);
        text_at(4U, 84U, STR_DHT_FRAMES_ERR, MANUAL_FG);
        text_at(4U, 98U, STR_DHT_LAST_LABEL, MANUAL_FG);
    }
    char line[24];
    char val[24];
    uint8_t n = 0U;

    if (mode_is_ow(g_mode)) {
        if (g_dht_detected != 0U) {
            onewire_format_serial(g_ow_rom, val);
        } else {
            ui_text_append(val, &n, "--", 21U);
        }
        patch_field(g_info_lines[0], sizeof(g_info_lines[0]), val,
                    LABEL_VALUE_X(STR_DHT_SERIAL_LABEL), 28U);
    } else {
        const char *type_s = sensor_type_text();
        patch_field(g_info_lines[0], sizeof(g_info_lines[0]), type_s,
                    LABEL_VALUE_X(STR_DHT_TYPE_LABEL), 28U);
    }

    line[0] = '\0';
    n = 0U;
    if (g_dht_detected != 0U) {
        for (uint8_t role = 0U; role < 3U; ++role) {
            if (role != 0U) {
                ui_text_append(line, &n, " ", 21U);
            }
            char pin[3];
            pin[0] = (char)('1' + role);
            pin[1] = (char)((role == g_dht_pinout.vdd) ? 'V'
                          : (role == g_dht_pinout.data) ? 'D' : 'G');
            pin[2] = '\0';
            ui_text_append(line, &n, pin, 21U);
        }
    } else {
        ui_text_append(line, &n, "--", 21U);
    }
    patch_field(g_info_lines[1], sizeof(g_info_lines[1]), line,
                LABEL_VALUE_X(STR_DHT_PINS_LABEL), 42U);

    line[0] = '\0';
    n = 0U;
    if (g_dht_have_raw != 0U) {
        n = ui_format_hex(line, g_dht_raw, 5U);
    } else {
        ui_text_append(line, &n, "--", 21U);
    }
    patch_field(g_info_lines[2], sizeof(g_info_lines[2]), line,
                LABEL_VALUE_X(STR_DHT_RAW_LABEL), 56U);

    line[0] = '\0';
    n = 0U;
    if (g_dht_have_raw == 0U) {
        ui_text_append(line, &n, "--", 21U);
    } else {
        ui_text_append(line, &n, g_dht_checksum_ok ? STR_STATUS_OK : STR_STATUS_ERR, 21U);
    }
    patch_field(g_info_lines[3], sizeof(g_info_lines[3]), line,
                LABEL_VALUE_X(STR_DHT_CHECK_LABEL), 70U);

    line[0] = '\0';
    n = 0U;
    ui_format_u32(g_dht_frames, val);
    ui_text_append(line, &n, val, 21U);
    ui_text_append(line, &n, "/", 21U);
    ui_format_u32(g_dht_errors, val);
    ui_text_append(line, &n, val, 21U);
    patch_field(g_info_lines[4], sizeof(g_info_lines[4]), line,
                LABEL_VALUE_X(STR_DHT_FRAMES_ERR), 84U);

    line[0] = '\0';
    n = 0U;
    const char *last_s = "--";
    if (g_dht_last_status == 0U) {
        last_s = STR_STATUS_OK;
    } else if (g_dht_last_status == 1U) {
        last_s = STR_DHT_NO_RESP;
    } else if (g_dht_last_status == 2U) {
        last_s = STR_DHT_CHECKSUM;
    } else if (g_dht_last_status == 3U) {
        last_s = STR_DHT_BAD_DATA;
    }
    ui_text_append(line, &n, last_s, 21U);
    patch_field(g_info_lines[5], sizeof(g_info_lines[5]), line,
                LABEL_VALUE_X(STR_DHT_LAST_LABEL), 98U);
}

static void dht_screen_update(void)
{
    if (g_info_page != 0U) {
        dht_info_screen_update();
        return;
    }
    bool bg_changed = (g_dht_bg_valid == 0U)
        || (g_dht_drawn_type != g_dht_type)
        || (g_dht_drawn_detected != g_dht_detected)
        || ((g_dht_detected != 0U)
            && !dht_mapping_equal(&g_dht_drawn_pinout, &g_dht_pinout));
    if (bg_changed) {
        ui_draw_dht_background(g_dht_type, g_dht_detected,
                               g_dht_pinout.vdd, g_dht_pinout.data, g_dht_pinout.gnd);
        g_dht_bg_valid = 1U;
        g_dht_drawn_type = g_dht_type;
        g_dht_drawn_detected = g_dht_detected;
        g_dht_drawn_pinout = g_dht_pinout;
        g_dht_drawn_state = 0U;
        g_dht_drawn_recheck = 0xffU;
        g_dht_drawn_hum[0] = '\0';
        g_dht_drawn_temp[0] = '\0';
        draw_badge();
    }
    uint8_t state;
    if (g_dht_status == DHT_DETECTING_STATUS) {
        state = 1U;
    } else if (g_dht_status != 0U || g_dht_type == DHT_TYPE_UNKNOWN) {
        state = 2U;
    } else {
        state = 3U;
    }
    if (g_dht_drawn_state != state) {
        lcr_lcd_fill_rect(0U, 74U, 128U, 36U, MANUAL_BG);
        g_dht_drawn_state = state;
        g_dht_drawn_hum[0] = '\0';
        g_dht_drawn_temp[0] = '\0';
        if (state == 1U) {
            ui_draw_text_centered(86U,
                                  g_dht_detected ? STR_MEASURING
                                                 : STR_DHT_DETECTING,
                                  MANUAL_DIM);
        } else if (state == 2U) {
            const char *err = (g_dht_status == 2U) ? STR_DHT_CHECKSUM : STR_DHT_NO_RESP;
            ui_draw_text_centered(86U, err, MANUAL_FG);
        } else if (mode_is_ow(g_mode)) {
            text_at(4U, 95U, STR_DHT_TEMP, MANUAL_DIM);
            text_at(112U, 95U, "C", MANUAL_DIM);
        } else {
            text_at(4U, 80U, STR_DHT_HUMIDITY, MANUAL_DIM);
            text_at(4U, 95U, STR_DHT_TEMP, MANUAL_DIM);
            text_at(112U, 80U, "%", MANUAL_DIM);
            text_at(112U, 95U, "C", MANUAL_DIM);
        }
    }
    bool recheck = (g_dht_status == (uint8_t)DHT_TIMEOUT);
    uint8_t recheck_code = (uint8_t)(recheck ? 1U : 0U);
    if (g_dht_drawn_recheck != recheck_code) {
        lcr_lcd_fill_rect(0U, 112U, 128U, 15U, MANUAL_BG);
        ui_draw_text_centered(114U,
                              recheck ? STR_DHT_RECHECK_HINT
                                      : STR_HOLD_INFO_HINT,
                              MANUAL_FG);
        g_dht_drawn_recheck = recheck_code;
    }
    if (state != 3U) {
        return;
    }
    char num[12];
    if (!mode_is_ow(g_mode)) {
        format_tenths((int32_t)g_dht_humi_tenths, num);
        if (!ui_text_same(g_dht_drawn_hum, num)) {
            lcr_lcd_fill_rect(64U, 80U, 42U, 12U, MANUAL_BG);
            text_at(68U, 80U, num, MANUAL_FG);
            ui_text_copy(g_dht_drawn_hum, num, sizeof(g_dht_drawn_hum));
        }
    }
    format_tenths(g_dht_temp_tenths, num);
    if (!ui_text_same(g_dht_drawn_temp, num)) {
        lcr_lcd_fill_rect(64U, 95U, 42U, 12U, MANUAL_BG);
        text_at(68U, 95U, num, MANUAL_FG);
        ui_text_copy(g_dht_drawn_temp, num, sizeof(g_dht_drawn_temp));
    }
}

static void refresh_screen(void)
{
    if (g_pc_mode != 0U) {
        return;
    }
    if (mode_is_sensor(g_mode)) {
        dht_screen_update();
    } else if (g_mode == (uint8_t)MANUAL_MODE_POT) {
        pot_screen_update();
    } else {
        resistance_screen_update();
    }
}

static void service_dht(uint32_t now)
{
    if ((int32_t)(now - g_next_tick) < 0) {
        return;
    }
    if (g_dht_detected == 0U) {
        if (g_dht_finished != 0U) {
            return;
        }
        if (g_dht_off_pending != 0U) {
            g_dht_off_pending = 0U;
            dht_power_candidate(now);
            return;
        }
        if (mode_is_ow(g_mode)) {
            uint8_t rom[OW_ROM_SIZE];
            if (onewire_probe(rom)) {
                for (uint8_t i = 0U; i < OW_ROM_SIZE; ++i) {
                    g_ow_rom[i] = rom[i];
                }
                g_dht_last_pinout = g_dht_pinout;
                g_dht_last_valid = 1U;
                g_dht_detected = 1U;
                g_dht_type = (uint8_t)(OW_TYPE_FLAG | rom[0]);
                g_dht_status = DHT_DETECTING_STATUS;
                g_info_bg_valid = 0U;
                (void)onewire_start_convert();
                g_next_tick = board_tick_5ms() + OW_PERIOD_TICKS;
                refresh_screen();
                return;
            }
        } else {
            uint8_t bytes[5];
            dht_status_t st = DHT_TIMEOUT;
            bool ok = dht_read(bytes, &st);
            if (ok || st == DHT_CHECKSUM) {
                g_dht_last_pinout = g_dht_pinout;
                g_dht_last_valid = 1U;
                g_dht_detected = 1U;
                dht_record_result(bytes, st);
                g_next_tick = board_tick_5ms() + dht_period_ticks();
                refresh_screen();
                return;
            }
        }
        dht_power_off();
        g_dht_powered = 0U;
        if (g_dht_detect_step < 255U) {
            ++g_dht_detect_step;
        }
        dht_pinout_t dummy;
        if (!dht_step_mapping(g_dht_detect_step, &dummy)) {
            g_dht_finished = 1U;
            g_dht_status = (uint8_t)DHT_TIMEOUT;
            g_dht_last_status = 1U;
            ++g_dht_errors;
            refresh_screen();
            return;
        }
        g_dht_off_pending = 1U;
        g_next_tick = board_tick_5ms() + DHT_OFF_TICKS;
        return;
    }

    if (mode_is_ow(g_mode)) {
        uint8_t rom[OW_ROM_SIZE];
        if (!onewire_probe(rom)) {
            g_dht_status = (uint8_t)DHT_TIMEOUT;
            g_dht_last_status = 1U;
            ++g_dht_errors;
            g_next_tick = board_tick_5ms() + OW_PERIOD_TICKS;
            refresh_screen();
            return;
        }
        bool changed = false;
        for (uint8_t i = 0U; i < OW_ROM_SIZE; ++i) {
            if (g_ow_rom[i] != rom[i]) {
                changed = true;
                g_ow_rom[i] = rom[i];
            }
        }
        if (changed) {
            g_dht_type = (uint8_t)(OW_TYPE_FLAG | rom[0]);
            g_dht_have_raw = 0U;
            g_dht_checksum_ok = 0U;
            g_dht_temp_tenths = 0L;
            for (uint8_t i = 0U; i < 9U; ++i) {
                g_dht_raw[i] = 0U;
            }
            g_dht_status = DHT_DETECTING_STATUS;
            g_dht_last_status = 4U;
            g_info_bg_valid = 0U;
            (void)onewire_start_convert();
            g_next_tick = board_tick_5ms() + OW_PERIOD_TICKS;
            refresh_screen();
            return;
        }
        uint8_t st = onewire_read_scratchpad(g_dht_raw);
        ow_record_result(st);
        (void)onewire_start_convert();
        g_next_tick = board_tick_5ms() + OW_PERIOD_TICKS;
        refresh_screen();
        return;
    }
    uint8_t bytes[5];
    dht_status_t st = DHT_TIMEOUT;
    (void)dht_read(bytes, &st);
    dht_record_result(bytes, st);
    g_next_tick = board_tick_5ms() + dht_period_ticks();
    refresh_screen();
}

/* -------------------- Manual mode lifecycle -------------------- */

static void reset_screen_state(void)
{
    g_res_bg_valid = 0U;
    g_res_drawn_value[0] = '\0';
    g_res_drawn_status[0] = '\0';
    g_dht_bg_valid = 0U;
    g_dht_drawn_state = 0U;
    g_dht_drawn_recheck = 0xffU;
    g_dht_drawn_hum[0] = '\0';
    g_dht_drawn_temp[0] = '\0';
    g_pot_bg_valid = 0U;
    g_pot_drawn_mapped = 0U;
    g_pot_bar_width = 0U;
    for (uint8_t i = 0U; i < 4U; ++i) {
        g_pot_lines[i][0] = '\0';
    }
    g_info_bg_valid = 0U;
    g_info_pot_mapped = 0U;
}

static void activate(uint8_t mode, uint32_t now)
{
    g_mode = mode;
    g_active = 1U;
    g_hold = 0U;
    g_redraw = 0U;
    g_info_page = 0U;
    g_pair_step = PAIR_COUNT;
    g_live_pair = PAIR_COUNT;
    g_live_rescan_tick = 0UL;
    g_res_valid = 0U;
    g_res_deci = 0ULL;
    pot_reset_state();
    g_dht_frames = 0UL;
    g_dht_errors = 0UL;
    g_dht_have_raw = 0U;
    g_dht_checksum_ok = 0U;
    g_dht_last_status = 4U;
    g_dht_humi_tenths = 0UL;
    g_dht_temp_tenths = 0L;
    for (uint8_t i = 0U; i < 9U; ++i) {
        g_dht_raw[i] = 0U;
    }
    reset_accumulator();
    reset_screen_state();
    lcr_buzzer_hold(false);
    frontend_enable();
    lcr_delay_ms(5U);
    if (mode_is_sensor(mode)) {
        g_dht_powered = 0U;
        dht_begin_detection(now);
    } else {
        g_dht_powered = 0U;
        probe_configure(0x1000U);
        g_next_tick = now;
    }
    refresh_screen();
}

void manual_stop(void)
{
    if (g_active == 0U) {
        return;
    }
    lcr_buzzer_hold(false);
    if (g_dht_powered != 0U) {
        dht_power_off();
        g_dht_powered = 0U;
    }
    g_dht_type = DHT_TYPE_UNKNOWN;
    for (uint8_t i = 0U; i < OW_ROM_SIZE; ++i) {
        g_ow_rom[i] = 0U;
    }
    g_dht_detected = 0U;
    g_dht_detect_step = 0U;
    g_dht_off_pending = 0U;
    g_dht_finished = 0U;
    g_dht_bg_valid = 0U;
    frontend_release();
    g_active = 0U;
    g_mode = (uint8_t)MANUAL_MODE_NONE;
    g_hold = 0U;
    g_redraw = 0U;
    g_info_page = 0U;
    g_pair_step = PAIR_COUNT;
    g_live_pair = PAIR_COUNT;
    g_live_rescan_tick = 0UL;
    g_measure.sample_count = 10U;
    reset_accumulator();
}

void manual_request_redraw(void)
{
    g_redraw = 1U;
}

bool manual_handle_mode_short(void)
{
    if (g_active == 0U) {
        return false;
    }
    if (!(mode_is_sensor(g_mode) || g_mode == (uint8_t)MANUAL_MODE_POT)) {
        return false;
    }
    g_info_page = (g_info_page != 0U) ? 0U : 1U;
    g_dht_bg_valid = 0U;
    g_pot_bg_valid = 0U;
    g_info_bg_valid = 0U;
    g_redraw = 1U;
    return true;
}

static void set_hold_state(uint8_t want, uint32_t now)
{
    g_hold = (want != 0U) ? 1U : 0U;
    if (g_hold != 0U) {
        lcr_buzzer_hold(false);
        if (mode_is_sensor(g_mode) && g_dht_powered != 0U) {
            dht_power_off();
            g_dht_powered = 0U;
        }
        frontend_release();
    } else {
        reset_accumulator();
        g_pair_step = PAIR_COUNT;
        g_live_pair = PAIR_COUNT;
        g_live_rescan_tick = 0UL;
        frontend_enable();
        lcr_delay_ms(5U);
        if (mode_is_sensor(g_mode)) {
            g_dht_powered = 0U;
            dht_begin_detection(now);
        } else {
            probe_configure(0x1000U);
            g_next_tick = now;
        }
    }
    if (g_pc_mode == 0U) {
        draw_badge();
        refresh_screen();
    }
}

void manual_toggle_hold(void)
{
    if (g_active == 0U) {
        return;
    }
    uint32_t now = board_tick_5ms();
    if (mode_is_sensor(g_mode) && g_hold == 0U
        && g_dht_status == (uint8_t)DHT_TIMEOUT) {
        frontend_enable();
        lcr_delay_ms(5U);
        g_dht_powered = 0U;
        dht_begin_detection(now);
        refresh_screen();
        return;
    }
    set_hold_state(g_hold == 0U ? 1U : 0U, now);
}

void manual_set_pc_mode(bool on)
{
    g_pc_mode = on ? 1U : 0U;
}

bool manual_pc_set_hold(uint8_t hold)
{
    if (g_active == 0U) {
        return false;
    }
    uint8_t want = (hold != 0U) ? 1U : 0U;
    if (g_hold == want) {
        return true;
    }
    set_hold_state(want, board_tick_5ms());
    return true;
}

bool manual_hold_active(void)
{
    return g_active != 0U && g_hold != 0U;
}

__attribute__((noinline)) static uint8_t *mp_le(uint8_t *p, uint32_t lo, uint32_t hi, uint8_t n)
{
    uint8_t *end = p + n;
    while (p < end) {
        *p++ = (uint8_t)(lo & 0xffU);
        lo = (lo >> 8) | (hi << 24);
        hi >>= 8;
    }
    return p;
}

uint8_t manual_pc_payload(uint8_t function, uint8_t *out)
{
    uint8_t mode = (function == 8U) ? (uint8_t)MANUAL_MODE_ONEWIRE
                                    : (uint8_t)(function - 2U);
    if (g_active == 0U
        || ((function < 3U || function > 6U) && function != 8U)
        || g_mode != mode) {
        return 0U;
    }
    uint8_t *p = out;
    if (mode_is_sensor(g_mode)) {
        uint8_t flags = 0U;
        if (g_dht_status == DHT_DETECTING_STATUS) {
            flags |= 0x01U;
        }
        if (g_dht_detected != 0U) {
            flags |= 0x02U;
        }
        if (g_dht_have_raw != 0U) {
            flags |= 0x04U;
        }
        if (g_dht_checksum_ok != 0U) {
            flags |= 0x08U;
        }
        if (g_hold != 0U) {
            flags |= 0x10U;
        }
        *p++ = flags;
        *p++ = mode_is_ow(g_mode) ? (uint8_t)(g_dht_type & OW_FAMILY_MASK)
                                  : g_dht_type;
        *p++ = g_dht_last_status;
        if (g_dht_detected != 0U) {
            *p++ = g_dht_pinout.vdd;
            *p++ = g_dht_pinout.data;
            *p++ = g_dht_pinout.gnd;
        } else {
            *p++ = 0U;
            *p++ = 0U;
            *p++ = 0U;
        }
        if (!mode_is_ow(g_mode)) {
            p = mp_le(p, (uint16_t)g_dht_humi_tenths, 0U, 2U);
            p = mp_le(p, (uint16_t)(int16_t)g_dht_temp_tenths, 0U, 2U);
        }
        uint8_t raw_len = mode_is_ow(g_mode) ? 9U : 5U;
        for (uint8_t i = 0U; i < raw_len; ++i) {
            *p++ = g_dht_raw[i];
        }
        p = mp_le(p, g_dht_frames, 0U, 4U);
        p = mp_le(p, g_dht_errors, 0U, 4U);
        if (mode_is_ow(g_mode)) {
            for (uint8_t i = 0U; i < OW_ROM_SIZE; ++i) {
                *p++ = g_ow_rom[i];
            }
        }
        return (uint8_t)(p - out);
    }
    if (g_mode == (uint8_t)MANUAL_MODE_POT) {
        uint8_t flags = 0U;
        if (g_pot_mapped != 0U) {
            flags |= 0x01U;
        }
        if (g_pot_valid != 0U) {
            flags |= 0x02U;
        }
        if (g_pot_bad_active != 0U) {
            flags |= 0x04U;
        }
        if (g_pot_stable >= POT_STABLE_CYCLES) {
            flags |= 0x08U;
        }
        *p++ = flags;
        *p++ = g_pot_track_status;
        *p++ = g_pot_wiper;
        *p++ = g_pot_end_a;
        *p++ = g_pot_end_b;
        *p++ = g_pot_pos;
        *p++ = (g_pot_min_pos == 0xffU) ? 0U : g_pot_min_pos;
        *p++ = g_pot_max_pos;
        *p++ = g_pot_mismatch;
        *p++ = (uint8_t)g_pot_faults;
        *p++ = g_pot_wear_score;
        *p++ = g_pot_signal_miss;
        p = mp_le(p, (uint32_t)g_pot_total, (uint32_t)(g_pot_total >> 32), 8U);
        p = mp_le(p, (uint32_t)g_pot_leg_l, (uint32_t)(g_pot_leg_l >> 32), 8U);
        p = mp_le(p, (uint32_t)g_pot_leg_r, (uint32_t)(g_pot_leg_r >> 32), 8U);
        for (uint8_t i = 0U; i < PAIR_COUNT; ++i) {
            p = mp_le(p, (uint32_t)g_pot_pair_value[i], (uint32_t)(g_pot_pair_value[i] >> 32), 8U);
        }
        return (uint8_t)(p - out);
    }
    uint8_t flags = 0U;
    if (g_res_valid != 0U) {
        flags |= 0x01U;
    }
    if (g_hold != 0U) {
        flags |= 0x02U;
    }
    *p++ = flags;
    *p++ = (g_res_valid != 0U) ? g_res_ra : 0U;
    *p++ = (g_res_valid != 0U) ? g_res_rb : 0U;
    uint64_t res_deci = (g_res_valid != 0U) ? g_res_deci : 0ULL;
    p = mp_le(p, (uint32_t)res_deci, (uint32_t)(res_deci >> 32), 8U);
    return (uint8_t)(p - out);
}

static bool sample_pair_result(uint8_t idx, bool ok, uint32_t value, uint8_t flag,
                               manual_sample_t *sample)
{
    sample->res_valid = false;
    if (!ok || !rl_to_deci(value, flag, &sample->res_deci)) {
        return false;
    }
    sample->res_valid = true;
    sample->ra = kPairR0[idx];
    sample->rb = kPairR1[idx];
    return true;
}

static void finish_resistance_sample(const manual_sample_t *sample)
{
    bool cleared = false;
    if (accumulate_sample(sample, &cleared)) {
        refresh_screen();
        if (g_mode == (uint8_t)MANUAL_MODE_CONTINUITY) {
            bool continuity = (g_res_valid != 0U) && !cleared
                           && g_res_deci <= (uint64_t)settings_continuity_ohms() * 10ULL;
            lcr_buzzer_hold(g_pc_mode == 0U && continuity
                            && settings_const()->buzzer_on != 0U);
        } else {
            lcr_buzzer_hold(false);
        }
    }
    g_next_tick = board_tick_5ms() + MANUAL_SCAN_PERIOD_TICKS;
}

bool manual_mode_active(void)
{
    return g_active != 0U;
}

uint8_t manual_active_mode(void)
{
    return (g_active != 0U) ? g_mode : (uint8_t)MANUAL_MODE_NONE;
}

void manual_start(uint8_t mode)
{
    if (mode <= (uint8_t)MANUAL_MODE_NONE || mode > (uint8_t)MANUAL_MODE_ONEWIRE) {
        return;
    }
    manual_stop();
    activate(mode, board_tick_5ms());
}

void manual_service(uint32_t now)
{
    if (g_active == 0U) {
        return;
    }
    uint8_t mode = g_mode;
    if (g_redraw != 0U) {
        g_redraw = 0U;
        refresh_screen();
    }
    if (g_hold != 0U) {
        return;
    }
    if (mode_is_sensor(mode)) {
        service_dht(now);
        return;
    }

    /* Continuity and Live R repeatedly sample the active pair and rescan all
     * three pairs periodically (or immediately when the active pair fails). */
    if (mode != (uint8_t)MANUAL_MODE_POT && g_live_pair < PAIR_COUNT) {
        if ((int32_t)(now - g_next_tick) < 0
            || (g_pc_mode == 0U && input_test_pressed())) {
            return;
        }
        if ((int32_t)(now - g_live_rescan_tick) < 0) {
            uint32_t value = 0UL;
            uint8_t flag = 0U;
            bool ok = measure_manual_resistance(kPairR0[g_live_pair],
                                                kPairR1[g_live_pair],
                                                kPairR2[g_live_pair],
                                                &value, &flag);
            manual_sample_t sample;
            if (!sample_pair_result(g_live_pair, ok, value, flag, &sample)) {
                g_live_pair = PAIR_COUNT;
            }
            finish_resistance_sample(&sample);
            return;
        }
        g_live_pair = PAIR_COUNT; /* periodic full-pair rescan */
    }

    if (g_pair_step >= PAIR_COUNT) {
        if ((int32_t)(now - g_next_tick) < 0) {
            return;
        }
        if (g_pc_mode == 0U && input_test_pressed()) {
            return;
        }
        g_pair_step = 0U;
        for (uint8_t i = 0U; i < PAIR_COUNT; ++i) {
            g_pairs.valid[i] = 0U;
        }
    }
    uint8_t idx = g_pair_step;
    uint32_t value = 0UL;
    uint8_t flag = 0U;
    bool ok = measure_manual_resistance(kPairR0[idx], kPairR1[idx], kPairR2[idx],
                                        &value, &flag);
    if (ok) {
        g_pairs.valid[idx] = 1U;
        g_pairs.value[idx] = value;
        g_pairs.flag[idx] = flag;
    }
    ++g_pair_step;
    if (g_pair_step < PAIR_COUNT) {
        return;
    }
    g_pair_step = PAIR_COUNT;
    if (mode == (uint8_t)MANUAL_MODE_POT) {
        pot_process_cycle();
        refresh_screen();
        g_next_tick = board_tick_5ms() + MANUAL_SCAN_PERIOD_TICKS;
        return;
    }
    manual_sample_t sample;
    uint8_t best = PAIR_COUNT;
    parse_pairs(&sample, &best);
    if (sample.res_valid) {
        g_live_pair = best;
        g_live_rescan_tick = board_tick_5ms() + LIVE_RESCAN_TICKS;
    } else {
        g_live_pair = PAIR_COUNT;
    }
    finish_resistance_sample(&sample);
}
