/* Measurement helpers, calibration/diagnostics and result dispatch. */
#ifndef OPENLCR_C_MEASURE_EXTRA_H
#define OPENLCR_C_MEASURE_EXTRA_H

#include <stdbool.h>
#include <stdint.h>
#include "ir.h"

void pin_check_diagnostics(void);

uint32_t class3_ir_value_helper(uint8_t role_a, uint8_t role_b);
uint16_t class3_cap_value_helper(uint8_t role_a, uint8_t role_b);

void acquire_esr(uint8_t role_a, uint8_t role_b);
void acquire_voltage_loss(uint8_t role_a, uint8_t role_b);
void zener_sample_and_scale(void);
bool timed_inductance_candidate(uint8_t role_r0, uint8_t role_r1);

/* Dispatch: acquisition/post-processing first, then LCD rendering.  A PC link
 * can call only measure_dispatch_acquire() and serialize g_measure. */
void measure_dispatch_acquire(void);
void measure_dispatch_render(void);

/* Additional screens used by application main loop. */
void render_identification_status(uint8_t status, uint8_t detail);
void render_zener_result(void);
void ui_invalidate_cache(void);
void ui_draw_header(const char *title);
void ui_draw_text_centered(uint8_t y, const char *s, uint16_t fg);
void ui_draw_startup_screen(void);
void ui_draw_pc_mode_screen(void);
void ui_draw_ir_result(const ir_decoded_t *decoded, bool full_reset);
void ui_draw_ir_info(const ir_info_t *info);
void ui_draw_ir_history(const ir_history_t *history);
void ui_draw_dht_background(uint8_t type, uint8_t detected,
                             uint8_t vdd, uint8_t data, uint8_t gnd);
void ui_draw_resistance_backdrop(uint8_t mode, uint8_t valid,
                                 uint8_t role_a, uint8_t role_b);
void ui_draw_pot_backdrop(uint8_t mapped, uint8_t wiper,
                          uint8_t end_a, uint8_t end_b);
void ui_draw_manual_info_backdrop(const char *title, const char *hint);
void ui_reset_ir_result_screen(void);
void ui_draw_calibration_status(const char *text);
void ui_draw_low_power_screen(uint8_t seconds);
void ui_update_low_power_seconds(uint8_t seconds);


#endif /* OPENLCR_C_MEASURE_EXTRA_H */
