/* Transient manual functions: Continuity, Live R, Potentiometer, DHT11/DHT22
 * and Dallas 1-Wire temperature sensors. They are opened from Tools →
 * Measurements, active only until stopped or until the Tools menu, IR switch
 * or low-power path takes over, and are never stored in settings. Short
 * MODE/ZENER never enters Zener mode while a manual function is active;
 * Potentiometer, DHT and 1-Wire use it to toggle their Info page, while
 * Continuity/Live R ignore it. All run only while idle in component mode
 * (PC14 low, Zener off). */
#ifndef OPENLCR_C_MANUAL_H
#define OPENLCR_C_MANUAL_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    MANUAL_MODE_NONE = 0,
    MANUAL_MODE_CONTINUITY = 1,
    MANUAL_MODE_LIVE_R = 2,
    MANUAL_MODE_POT = 3,
    MANUAL_MODE_DHT = 4,
    MANUAL_MODE_ONEWIRE = 5
} manual_mode_t;

/* Open a manual function directly; replaces any active function. */
void manual_start(uint8_t mode);

/* True while a manual function is open. */
bool manual_mode_active(void);

/* Active manual mode, or MANUAL_MODE_NONE when stopped. */
uint8_t manual_active_mode(void);

/* Called once per main-loop tick when a function is active, idle and in
 * component mode.  Manages periodic measurement, PB3 relay hold, buzzer tone
 * (continuity) and drawing. */
void manual_service(uint32_t now_ticks_5ms);

/* TEST short in manual mode toggles Hold/Resume. */
void manual_toggle_hold(void);

/* Release PB3 (if held by manual mode), stop continuity tone and power the
 * sensor off. Safe to call repeatedly. */
void manual_stop(void);

/* Force a screen redraw on next service (used when returning from menu). */
void manual_request_redraw(void);
/* Short ZENER press in an active manual mode: Potentiometer, DHT and 1-Wire
 * toggle their info page and return true when consumed; Continuity/Live R
 * return false. */
bool manual_handle_mode_short(void);

/* PC-link mode: suppress all LCD updates and the continuity result tone
 * while keeping the existing acquisition state machine running. */
void manual_set_pc_mode(bool on);

/* Idempotent hold control for MANUAL_HOLD.  Returns false when no manual
 * function is active. */
bool manual_pc_set_hold(uint8_t hold);
bool manual_hold_active(void);

/* Serialize the function-specific body after [status] for the active manual
 * function (PC function IDs 3..6 and 8). Returns bytes written, or 0 when no
 * matching manual function is active. */
uint8_t manual_pc_payload(uint8_t function, uint8_t *out);

#endif /* OPENLCR_C_MANUAL_H */
