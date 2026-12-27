/* Persistent calibration record access and stock calibration primitives.
 * Calibration and settings share the CRC-8 protected record on the final
 * flash page at 0x0800FE00.
 */
#ifndef OPENLCR_C_CALIBRATION_H
#define OPENLCR_C_CALIBRATION_H

#include <stdbool.h>
#include <stdint.h>

extern uint8_t g_cal_payload[16];
extern bool g_cal_valid;

/* True when any of the three timed-probe calibration offsets is nonzero. */
static inline bool calibration_timing_nonzero(void)
{
    return (uint8_t)(g_cal_payload[6] | g_cal_payload[7] | g_cal_payload[8])
           != 0U;
}

bool calibration_load_read_only(void);
uint8_t calibration_short_state(void);
/* Fill the working payload with stock uncalibrated defaults (scale 4940,
 * zero timing offsets) and restore the live ADC scale to that default. */
void calibration_apply_defaults(void);
/* Compute one plausible ADC-scale reference and apply it; returns false for
 * out-of-range readings without changing live state. */
bool calibration_calibrate_adc_scale(uint8_t sample_count);
uint8_t calibration_calibrate_timed_probe_path(uint8_t role_a, uint8_t role_b);
/* Complete open-probe calibration: ADC scale + all three timed probe paths.
 * Restores defaults and returns false if any step produces an implausible
 * value.  Caller must verify all probes are open first. */
bool calibration_run_open_calibration(uint8_t sample_count);
bool calibration_save_safe_record(void);

#endif /* OPENLCR_C_CALIBRATION_H */
