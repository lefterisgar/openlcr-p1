/* Flat Tools overlay opened by holding MODE/ZENER while idle.
 *
 * Implemented entries in order: Measurements submenu (Continuity / Live R /
 * DHT / Potentiometer, transient manual functions with no On/Off state),
 * PC Mode, Calibration (status and recalibrate action), Threshold
 * (5/10/50/100 Ω), Buzzer, Auto-off, Diagnostics, Restore defaults and
 * About.
 *
 * Controls:
 *   list / Measurements : TEST short = OK/edit/open, ZENER short = next item,
 *           ZENER long = continuous next while held,
 *           TEST long = leave menu to home from Tools / back to Tools from
 *           submenu or detail pages (hold TEST again at home to power off)
 *   detail        : TEST short = OK/back (calibration: recalibrate;
 *                   confirm: yes), ZENER short/long = back/no,
 *                   TEST long = back to list
 * Opening disables Zener/PF6 and IR; flipping the PC14 IR/transistor switch
 * exits the menu to that mode, and selecting a manual-function entry while
 * PC14 is high also returns directly to IR instead of starting it.
 * Settings are saved once before leaving.
 */
#ifndef OPENLCR_C_MENU_H
#define OPENLCR_C_MENU_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    MENU_RESULT_CONTINUE = 0,
    MENU_RESULT_EXIT = 1,
    MENU_RESULT_RECALIBRATE = 2,
    MENU_RESULT_OPEN = 3,
    MENU_RESULT_PC = 4
} menu_result_t;

/* Start the menu on a fresh list page. */
void menu_open(void);

/* Consume one input event and return the next menu action for the caller. */
menu_result_t menu_handle_event(uint8_t event);

/* Manual mode requested by the last MENU_RESULT_OPEN result. */
uint8_t menu_open_mode(void);

/* Called once per 5 ms main-loop tick while the menu is open.  Drives the
 * ZENER-hold continuous list scrolling. */
void menu_tick_5ms(void);

/* Persist pending settings changes (no-op when nothing changed).  Called on
 * menu exit and by main before power-off/auto-off/low-battery paths. */
void menu_flush_settings(void);

#endif /* OPENLCR_C_MENU_H */
