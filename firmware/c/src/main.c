/* OpenLCR-P1 application entry point and main loop.
 *
 * Flow:
 *   - boot: settings defaults/load, board/clock/timers, inputs, ADC, read-only
 *     calibration load, boot splash, then open-socket calibration if needed
 *   - 5 ms TIM6-paced loop, 20 ms debounced inputs, battery supervision
 *     (5 s low-battery countdown, two consecutive low samples), runtime
 *     configurable auto-off paused while a button is held
 *   - state machine: idle / busy-check / measure / zener-measure / dispatch
 *   - Tools menu on long-press MODE while idle (Measurements submenu, settings,
 *     calibration, diagnostics, restore defaults, about)
 *   - Zener Diode mode (PF6, reverse-insertion warning) and IR capture;
 *     IR History TEST resets IR info/history memory
 *   - PB3 brackets measurement and the complete calibration flow (including
 *     the open-socket check)
 *
 * No probe code calls stock machine code.
 */
#include "adc.h"
#include "board.h"
#include "calibration.h"
#include "inputs.h"
#include "ir.h"
#include "lcd.h"
#include "manual.h"
#include "math.h"
#include "measure.h"
#include "measure_extra.h"
#include "config.h"
#include "menu.h"
#if OPENLCR_FEATURE_PC_LINK
#include "pc_link.h"
#endif
#include "probe.h"
#include "regs.h"
#include "settings.h"
#include "storage.h"

#define BATTERY_PERIOD_TICKS 200UL /* 1 s at 5 ms */

typedef enum {
    APP_STATE_IDLE = 0,
    APP_STATE_BUSY_CHECK = 1,
    APP_STATE_MEASURE = 2,
    APP_STATE_ZENER_MEASURE = 3,
    APP_STATE_DISPATCH = 4,
} app_state_t;

static uint8_t g_state;
static uint8_t g_busy;
static uint8_t g_screen_state; /* 0 = idle/status screen needs drawing */
static uint8_t g_ir_active;
static uint32_t g_idle_ticks;
static uint8_t g_auto_expired;
static uint32_t g_bat_last_tick;
static uint8_t g_low_power;
static uint8_t g_low_seconds;
static uint8_t g_bat_low_count;
static uint8_t g_menu_active;
static uint8_t g_menu_switch_state;
#define IR_SCREEN_WAVE    0U
#define IR_SCREEN_INFO    1U
#define IR_SCREEN_HISTORY 2U
#define IR_SCREEN_COUNT   3U
static ir_decoded_t g_ir_last;
static uint8_t g_ir_has_last;
static uint8_t g_ir_screen;
#if OPENLCR_FEATURE_PC_LINK
static uint8_t g_pc_mode;
static uint8_t g_pc_function;
#endif

static void draw_boot_splash(void)
{
    ui_draw_startup_screen();
    /* Backlight stays blank through panel init/clear and splash drawing;
     * light the already-complete splash, then hold it for 1 s like stock. */
    lcr_lcd_backlight(true);
    lcr_delay_ms(1000U);
}

/* Calibration flow used at first boot (missing/invalid record) and by
 * Tools -> Calibration.  Stock's "insert short connector / pull out short
 * connector" steps do not contribute any measurement to the stored payload:
 * only the open-probe ADC reference and the three open-probe timed paths are
 * used.  The prompt therefore asks the user to keep all sockets open, verify
 * all three pairs read open, and let MODE skip.  All values are validated;
 * an implausible result falls back to stock defaults (scale 4940, zero timing
 * offsets) instead of persisting corrupted calibration. */
static void calibration_wait_buttons_release(void)
{
    while (input_mode_pressed() || input_test_pressed()) {
        lcr_delay_ms(10U);
    }
}

static bool calibration_save_current(bool valid)
{
    g_cal_valid = valid;
    return calibration_save_safe_record();
}

static void calibration_restore_payload(const uint8_t payload[16],
                                        uint16_t scale, bool valid)
{
    for (uint32_t i = 0U; i < 16U; ++i) {
        g_cal_payload[i] = payload[i];
    }
    adc_set_scale(scale);
    g_cal_valid = valid;
}

static bool run_calibration_flow(void)
{
    g_measure.sample_count = 10U;
    measure_reset_all_results();
    uint8_t prev_payload[16];
    for (uint32_t i = 0U; i < 16U; ++i) {
        prev_payload[i] = g_cal_payload[i];
    }
    uint16_t prev_scale = adc_get_scale();
    bool had_valid_record = g_cal_valid;

    ui_draw_calibration_screen(7U);
    /* PB3 brackets the whole calibration flow, including the open-probe
     * check.  Without this, the first post-flash boot could see floating
     * probe readings inside the pair-shorted window and wait forever. */
    GPIOB_BSRR = (1UL << 3);
    lcr_delay_ms(20U);
    uint8_t open_hits = 0U;
    for (;;) {
        if (input_mode_pressed()) {
            calibration_wait_buttons_release();
            GPIOB_BRR = (1UL << 3);
            if (had_valid_record) {
                calibration_restore_payload(prev_payload, prev_scale, true);
            } else {
                /* Remember a boot-time skip so the prompt does not recur. */
                calibration_apply_defaults();
                (void)calibration_save_current(true);
            }
            return false;
        }
        if (calibration_short_state() == 0U) {
            ++open_hits;
            if (open_hits >= 3U) {
                break;
            }
        } else {
            open_hits = 0U;
        }
        lcr_delay_ms(100U);
    }

    ui_draw_calibration_screen(8U);
    bool ok = calibration_run_open_calibration(10U);
    if (ok) {
        (void)calibration_save_current(true);
        ui_draw_calibration_screen(9U);
    } else if (had_valid_record) {
        calibration_restore_payload(prev_payload, prev_scale, true);
        ui_draw_calibration_screen(11U);
    } else {
        calibration_apply_defaults();
        (void)calibration_save_current(true);
        ui_draw_calibration_screen(10U);
    }
    GPIOB_BRR = (1UL << 3); /* PB3 low after calibration */
    lcr_delay_ms(800U);
    return ok;
}

static void set_pf6(bool high)
{
    if (high) {
        GPIOF_BSRR = LCR_ZENER_EN_PIN;
    } else {
        GPIOF_BRR = LCR_ZENER_EN_PIN;
    }
}

static bool zener_enabled(void)
{
    return (g_measure.zener_flags & 1U) != 0U;
}

#if OPENLCR_FEATURE_PC_LINK
static void pc_release_activity(void)
{
    manual_stop();
    ir_disable();
    g_ir_active = 0U;
    g_measure.zener_flags &= (uint8_t)~1U;
    set_pf6(false);
    GPIOB_BRR = (1UL << 3);
}

static void pc_reset_runtime(void)
{
    g_state = (uint8_t)APP_STATE_IDLE;
    g_busy = 0U;
    g_screen_state = 0U;
    g_idle_ticks = 0UL;
    g_auto_expired = 0U;
    g_low_power = 0U;
    g_low_seconds = OPENLCR_LOW_BATTERY_SECONDS;
    g_bat_low_count = 0U;
    g_bat_last_tick = board_tick_5ms();
    inputs_set_busy(false);
    input_clear_events();
}

static void pc_mode_exit(void)
{
    pc_link_end();
    lcr_uart_shutdown();
    pc_release_activity();
    manual_set_pc_mode(false);
    g_pc_mode = 0U;
    g_pc_function = PC_FUNCTION_NONE;
    g_ir_screen = IR_SCREEN_WAVE;
    g_ir_has_last = 0U;
    pc_reset_runtime();
}

static void pc_service_ir(void)
{
    ir_decoded_t decoded;
    ir_poll_result_t poll = ir_poll(&decoded);
    if (poll != IR_POLL_ACTIVE) {
        ir_arm();
    }
}

uint8_t pc_link_app_get_function(void)
{
    return g_pc_function;
}

static void pc_acquire(bool zener)
{
    g_busy = 1U;
    inputs_set_busy(true);
    if (zener) {
        g_measure.zener_flags |= 1U;
        set_pf6(true);
    }
    GPIOB_BSRR = (1UL << 3);
    measure_reset_all_results();
    if (zener) {
        g_state = (uint8_t)APP_STATE_ZENER_MEASURE;
        g_measure.sample_count = (uint8_t)OPENLCR_ZENER_SAMPLES;
        zener_sample_and_scale();
        g_measure.sample_count = 10U;
    } else {
        g_state = (uint8_t)APP_STATE_MEASURE;
        measure_component_scan();
    }
    g_state = (uint8_t)APP_STATE_DISPATCH;
    measure_dispatch_acquire();
    pc_link_latch_result();
    GPIOB_BRR = (1UL << 3);
    if (zener) {
        set_pf6(false);
        g_measure.zener_flags &= (uint8_t)~1U;
    }
    g_state = (uint8_t)APP_STATE_IDLE;
    g_busy = 0U;
    inputs_set_busy(false);
}

uint8_t pc_link_app_function_start(uint8_t function)
{
    pc_release_activity();
    g_pc_function = PC_FUNCTION_NONE;
    g_idle_ticks = 0UL;
    g_auto_expired = 0U;
    if (function == PC_FUNCTION_COMPONENT || function == PC_FUNCTION_ZENER) {
        g_pc_function = function;
        pc_acquire(function == PC_FUNCTION_ZENER);
        return PC_STATUS_OK;
    }
    if (function < PC_FUNCTION_CONTINUITY || function > PC_FUNCTION_IR) {
        return PC_STATUS_BAD_ARG;
    }
    if (function == PC_FUNCTION_IR) {
        ir_reset_info();
        ir_arm();
    } else {
        manual_start((uint8_t)(function - 2U));
    }
    g_pc_function = function;
    return PC_STATUS_OK;
}

uint8_t pc_link_app_function_stop(void)
{
    pc_release_activity();
    g_pc_function = PC_FUNCTION_NONE;
    g_state = (uint8_t)APP_STATE_IDLE;
    g_idle_ticks = 0UL;
    g_auto_expired = 0U;
    return PC_STATUS_OK;
}

static void pc_mode_enter(void)
{
    g_menu_active = 0U;
    g_pc_mode = 1U;
    manual_set_pc_mode(true);
    pc_release_activity();
    g_pc_function = PC_FUNCTION_NONE;
    pc_reset_runtime();
    ui_draw_pc_mode_screen();
    lcr_lcd_backlight(true);
    lcr_uart_init(LCR_UART_BAUD);
    pc_link_begin();
}
#endif

static void draw_ir_current_page(bool wave_full)
{
    if (g_ir_screen == IR_SCREEN_INFO) {
        ir_info_t info;
        ir_get_info(&info);
        ui_draw_ir_info(&info);
    } else if (g_ir_screen == IR_SCREEN_HISTORY) {
        ir_history_t history;
        ir_get_history(&history);
        ui_draw_ir_history(&history);
    } else if (g_ir_has_last != 0U) {
        if (wave_full) {
            ui_reset_ir_result_screen();
        }
        ui_draw_ir_result(&g_ir_last, wave_full);
    } else if (wave_full) {
        ui_reset_ir_result_screen();
        render_identification_status(0U, 2U);
    }
}

static void ir_handle_poll(void)
{
    ir_decoded_t decoded;
    ir_poll_result_t poll = ir_poll(&decoded);
    if (poll == IR_POLL_OK) {
        g_ir_last = decoded;
        g_ir_has_last = 1U;
        if (decoded.repeat == 0U && settings_const()->buzzer_on != 0U) {
            lcr_beep_schedule(30U);
        }
        if (g_ir_screen == IR_SCREEN_WAVE) {
            ui_draw_ir_result(&decoded, false);
        } else {
            draw_ir_current_page(false);
        }
        ir_arm();
    } else if (poll == IR_POLL_BAD) {
        /* Stock failure path silently re-arms and leaves the waveform screen
         * alone; the info page refreshes its error count. */
        if (g_ir_screen == IR_SCREEN_INFO) {
            draw_ir_current_page(false);
        }
        ir_arm();
    } else if (poll == IR_POLL_DUPLICATE || poll == IR_POLL_REARM) {
        ir_arm();
    }
}

/* MODE in IR mode cycles waveform -> IR Info -> IR History -> waveform. */
static void ir_advance_screen(void)
{
    g_ir_screen = (uint8_t)((g_ir_screen + 1U) % IR_SCREEN_COUNT);
    draw_ir_current_page(g_ir_screen == IR_SCREEN_WAVE);
    g_screen_state = 1U;
}

static void power_off_long_press(void)
{
    /* Stock event 37: blank display/backlight/PF6 immediately, wait for the
     * TEST long-release event, then release the PA8 power latch. */
    manual_stop();
    lcr_lcd_clear(0U);
    lcr_lcd_backlight(false);
    set_pf6(false);
    inputs_set_busy(true);
    input_clear_events();
    while (input_test_pressed()) {
        lcr_delay_ms(10U);
    }
    lcr_power_off();
}

static void start_measurement_cycle(void)
{
    g_busy = 1U;
    inputs_set_busy(true);
    g_idle_ticks = 0UL;
    g_auto_expired = 0U;
    g_state = (uint8_t)APP_STATE_BUSY_CHECK;
}

static void toggle_zener_mode(void)
{
    bool turning_on = !zener_enabled();
    if (turning_on) {
        g_measure.zener_flags |= 1U;
        set_pf6(true);
    } else {
        g_measure.zener_flags &= (uint8_t)~1U;
        set_pf6(false);
    }
    g_screen_state = 0U;
    g_idle_ticks = 0UL;
    g_auto_expired = 0U;
    if (turning_on) {
        /* Stock clears EXTI bit 11 when entering Zener mode. */
        ir_disable();
        g_ir_active = 0U;
    }
}

static void update_mode_and_screen(void)
{
    bool ir_switch = input_ir_switch_high();
    if (ir_switch || zener_enabled()) {
        manual_stop();
    }
    /* PC14 high selects IR mode: never keep Zener excitation active there. */
    if (ir_switch && zener_enabled()) {
        g_measure.zener_flags &= (uint8_t)~1U;
        set_pf6(false);
        g_screen_state = 0U;
    }
    bool want_ir = ir_switch;
    if (want_ir != (g_ir_active != 0U)) {
        g_ir_active = want_ir ? 1U : 0U;
        g_screen_state = 0U;
        if (!zener_enabled()) {
            g_idle_ticks = 0UL;
            g_auto_expired = 0U;
        }
        if (want_ir) {
            g_ir_screen = IR_SCREEN_WAVE;
            g_ir_has_last = 0U;
            ir_reset_info();
            ui_reset_ir_result_screen();
            ir_arm();
        } else {
            ir_disable();
            g_ir_screen = IR_SCREEN_WAVE;
        }
    }

    if (zener_enabled()) {
        if (g_ir_active != 0U) {
            ir_disable();
            g_ir_active = 0U;
        }
        if (g_screen_state == 0U) {
            render_identification_status(0U, 3U);
            g_screen_state = 1U;
        }
    } else if (g_ir_active != 0U) {
        if (g_screen_state == 0U) {
            ui_reset_ir_result_screen();
            render_identification_status(0U, 2U);
            g_screen_state = 1U;
        }
        ir_handle_poll();
    } else {
        if (g_screen_state == 0U) {
            if (manual_mode_active()) {
                manual_request_redraw();
            } else {
                render_identification_status(0U, 1U);
            }
            g_screen_state = 1U;
        }
    }
}

static void enter_low_power(void)
{
    manual_stop();
    g_low_power = 1U;
    g_low_seconds = OPENLCR_LOW_BATTERY_SECONDS;
    menu_flush_settings();
    g_menu_active = 0U;
    inputs_set_busy(true);
    input_clear_events();
    g_bat_last_tick = board_tick_5ms();
    ui_draw_low_power_screen(g_low_seconds);
}

static void handle_low_power(uint32_t now)
{
    if (input_test_pressed()) {
        lcr_delay_ms(1500U);
        lcr_power_off();
    }
    if ((uint32_t)(now - g_bat_last_tick) >= BATTERY_PERIOD_TICKS) {
        g_bat_last_tick = now;
        if (g_low_seconds > 0U) {
            --g_low_seconds;
        }
        ui_update_low_power_seconds(g_low_seconds);
        if (g_low_seconds == 0U) {
            lcr_delay_ms(100U);
            lcr_power_off();
        }
    }
}

/* Enter the flat Tools overlay from the normal idle/result screen.  Opening
 * the overlay turns off Zener excitation and disarms IR capture; on exit the
 * normal mode screen is redrawn from the current switch state. */
static void enter_menu(void)
{
    manual_stop();
    if (zener_enabled()) {
        g_measure.zener_flags &= (uint8_t)~1U;
        set_pf6(false);
    }
    if (g_ir_active != 0U) {
        ir_disable();
        g_ir_active = 0U;
    }
    g_ir_screen = IR_SCREEN_WAVE;
    g_menu_active = 1U;
    g_menu_switch_state = input_ir_switch_high() ? 1U : 0U;
    g_idle_ticks = 0UL;
    g_auto_expired = 0U;
    menu_open();
}

static void state_idle(uint8_t event)
{
    bool start_measure = false;
    bool ir_screen_step = false;

    if (event == INPUT_EVENT_MODE_LONG) {
        enter_menu();
        return;
    }
    if (event == INPUT_EVENT_TEST_SHORT) {
        if (zener_enabled()) {
            start_measure = true;
        } else if (input_ir_switch_high()) {
            if (g_ir_screen == IR_SCREEN_HISTORY) {
                ir_reset_info();
                g_ir_has_last = 0U;
                draw_ir_current_page(false);
            }
        } else if (manual_mode_active()) {
            g_idle_ticks = 0UL;
            g_auto_expired = 0U;
            manual_toggle_hold();
        } else {
            start_measure = true;
        }
    } else if (event == INPUT_EVENT_MODE_SHORT) {
        if (manual_mode_active()) {
            (void)manual_handle_mode_short();
        } else if (input_ir_switch_high()) {
            /* Handled after update_mode_and_screen so IR is active first. */
            ir_screen_step = true;
        } else {
            toggle_zener_mode();
        }
    }

    update_mode_and_screen();
    if (ir_screen_step) {
        ir_advance_screen();
    }

    if (start_measure) {
        start_measurement_cycle();
        return;
    }
    if (g_auto_expired != 0U) {
        manual_stop();
        lcr_power_off();
    }
}

static void state_busy_check(void)
{
    if (g_busy == 0U) {
        g_state = (uint8_t)APP_STATE_IDLE;
        return;
    }
    if (zener_enabled()) {
        g_state = (uint8_t)APP_STATE_ZENER_MEASURE;
        render_identification_status(0U, 4U);
        GPIOB_BSRR = (1UL << 3); /* PB3 relay/frontend active for measurement */
        measure_reset_all_results();
    } else if (input_ir_switch_high()) {
        g_busy = 0U;
        inputs_set_busy(false);
        g_state = (uint8_t)APP_STATE_IDLE;
    } else {
        g_state = (uint8_t)APP_STATE_MEASURE;
        render_identification_status(0U, 4U);
        GPIOB_BSRR = (1UL << 3); /* PB3 relay/frontend active for measurement */
        measure_reset_all_results();
    }
}

static void state_measure(void)
{
    if (g_measure.class_id == 0U) {
        measure_component_scan();
    }
    g_state = (uint8_t)APP_STATE_DISPATCH;
}

static void state_zener_measure(void)
{
    if (g_busy != 0U) {
        /* Zener sample count is compile-time configurable (stock default 10). */
        g_measure.sample_count = (uint8_t)OPENLCR_ZENER_SAMPLES;
        zener_sample_and_scale();
        g_measure.sample_count = 10U;
    }
    g_state = (uint8_t)APP_STATE_DISPATCH;
}

static void state_dispatch(void)
{
    measure_dispatch_acquire();
    measure_dispatch_render();
    if (settings_const()->buzzer_on != 0U) {
        lcr_beep_schedule(100U);
    }
    g_auto_expired = 0U;
    g_idle_ticks = 0UL;
    g_bat_last_tick = board_tick_5ms();
    g_busy = 0U;
    inputs_set_busy(false);
    g_state = (uint8_t)APP_STATE_IDLE;
    GPIOB_BRR = (1UL << 3); /* stock 0x0800BD2A: PB3 low after result dispatch */
}

int main(void)
{
    settings_reset_defaults();
    lcr_init();
    lcr_lcd_init(1); /* clears GRAM black; backlight stays off until splash drawn */
    inputs_init();
    adc_init_safe();
    calibration_load_read_only();
    (void)storage_load_settings(); /* keep factory defaults if absent/corrupt */
    ir_init_hw();
    ir_disable();
    measure_reset_all_results();
    GPIOB_BRR = (1UL << 3); /* idle PB3 low after state initialization */
    g_measure.zener_flags = 0U;
    g_measure.zener_value = 0U;
    g_measure.sample_count = 10U;
    g_measure.class_id = 0U;

    g_menu_active = 0U;

    g_state = (uint8_t)APP_STATE_IDLE;
    g_busy = 0U;
    g_screen_state = 0U;
    g_ir_active = 0U;
#if OPENLCR_FEATURE_PC_LINK
    g_pc_mode = 0U;
    g_pc_function = PC_FUNCTION_NONE;
#endif
    g_idle_ticks = 0UL;
    g_auto_expired = 0U;
    g_low_power = 0U;
    g_low_seconds = OPENLCR_LOW_BATTERY_SECONDS;

    board_irq_enable();
    draw_boot_splash();
    set_pf6(false);
    if (!g_cal_valid) {
        inputs_set_busy(true);
        input_clear_events();
        (void)run_calibration_flow();
        inputs_set_busy(false);
        input_clear_events();
    }
#if OPENLCR_FEATURE_SERIAL_DIAG
    lcr_uart_puts(OPENLCR_VERSION_STRING " C firmware\r\n");
#endif

    g_bat_last_tick = board_tick_5ms();
    uint32_t last_tick = g_bat_last_tick;

    for (;;) {
        lcr_delay_ms(5U);
        uint32_t now = board_tick_5ms();
        uint32_t delta = (uint32_t)(now - last_tick);
        last_tick = now;

        inputs_tick_5ms();
#if OPENLCR_FEATURE_PC_LINK
        if (g_pc_mode != 0U) {
            uint8_t pc_exit = 0U;
            for (;;) {
                uint8_t pc_event = input_pop_event();
                if (pc_event == 0U) {
                    break;
                }
                if (pc_event == INPUT_EVENT_TEST_LONG) {
                    pc_exit = 1U;
                }
            }
            if (pc_exit != 0U) {
                pc_mode_exit();
                continue;
            }
            if (pc_link_service() != 0U) {
                pc_mode_exit();
                continue;
            }
            if (manual_mode_active()) {
                manual_service(now);
            }
            if (g_pc_function == PC_FUNCTION_IR) {
                pc_service_ir();
            }
            continue;
        }
#endif
        if (input_mode_pressed() || input_test_pressed()) {
            g_idle_ticks = 0UL;
            g_auto_expired = 0U;
        }

        /* Auto-power-off idle tick accounting (runtime setting; 0 = off).
         * The timer applies consistently everywhere; select Off or a longer
         * preset for extended sessions in any mode. */
        if (delta != 0UL) {
            uint32_t auto_ticks = settings_auto_off_ticks();
            if (auto_ticks == 0UL) {
                g_idle_ticks = 0UL;
                g_auto_expired = 0U;
            } else if (g_auto_expired == 0U) {
                g_idle_ticks += delta;
                if (g_idle_ticks >= auto_ticks) {
                    g_auto_expired = 1U;
                }
            }
        }

        if (g_low_power != 0U) {
            handle_low_power(now);
            continue;
        }

        if ((uint32_t)(now - g_bat_last_tick) >= BATTERY_PERIOD_TICKS) {
            g_bat_last_tick = now;
            uint16_t scaled = adc_average_scaled(LCR_ADC_CH_BATTERY, 12U, 10U);
            uint32_t bval = (uint32_t)scaled * 2UL;
            if (bval != 0UL && bval <= 3300UL) {
                if (++g_bat_low_count >= 2U) {
                    g_bat_low_count = 0U;
                    enter_low_power();
                    continue;
                }
            } else {
                g_bat_low_count = 0U;
            }
        }

        uint8_t event = input_pop_event();
        if (event != 0U) {
            g_idle_ticks = 0UL;
            g_auto_expired = 0U;
        }
        if (event == INPUT_EVENT_TEST_LONG && g_menu_active == 0U) {
            menu_flush_settings();
            power_off_long_press();
        }
        if (g_menu_active != 0U) {
            /* A deliberate IR/transistor switch flip leaves the menu and
             * goes straight to that mode. */
            if ((input_ir_switch_high() ? 1U : 0U) != g_menu_switch_state) {
                menu_flush_settings();
                g_menu_active = 0U;
                g_screen_state = 0U;
                g_idle_ticks = 0UL;
                g_auto_expired = 0U;
                g_bat_last_tick = board_tick_5ms();
                continue;
            }
            if (event != 0U) {
                g_idle_ticks = 0UL;
                g_auto_expired = 0U;
                menu_result_t result = menu_handle_event(event);
                if (result != MENU_RESULT_CONTINUE) {
                    menu_flush_settings();
                    g_menu_active = 0U;
                    g_screen_state = 0U;
                    if (result == MENU_RESULT_RECALIBRATE) {
                        inputs_set_busy(true);
                        input_clear_events();
                        (void)run_calibration_flow();
                        inputs_set_busy(false);
                        input_clear_events();
                        g_idle_ticks = 0UL;
                        g_auto_expired = 0U;
                        g_bat_last_tick = board_tick_5ms();
                    } else if (result == MENU_RESULT_OPEN) {
                        manual_start(menu_open_mode());
                    } else if (result == MENU_RESULT_PC) {
#if OPENLCR_FEATURE_PC_LINK
                        pc_mode_enter();
#endif
                        continue;
                    }
                }
            }
            menu_tick_5ms();
            if (g_auto_expired != 0U) {
                menu_flush_settings();
                manual_stop();
                lcr_power_off();
            }
            continue;
        }

        switch ((app_state_t)g_state) {
        case APP_STATE_IDLE:
            state_idle(event);
            break;
        case APP_STATE_BUSY_CHECK:
            state_busy_check();
            break;
        case APP_STATE_MEASURE:
            state_measure();
            break;
        case APP_STATE_ZENER_MEASURE:
            state_zener_measure();
            break;
        case APP_STATE_DISPATCH:
            state_dispatch();
            break;
        default:
            g_state = (uint8_t)APP_STATE_IDLE;
            break;
        }

        if (g_menu_active == 0U)
        {
            if (g_state == (uint8_t)APP_STATE_IDLE && !zener_enabled()
                && !input_ir_switch_high() && manual_mode_active()) {
                manual_service(now);
            }
        }
    }
}
