/* Flash persistence for calibration and user settings.
 *
 * The application occupies 0x08001800-0x0800FE00. The final 512-byte page
 * at 0x0800FE00-0x08010000 holds one CRC-8 protected record containing the
 * 16-byte calibration payload and the 8-byte settings payload; the rest of
 * the page remains erased (0xFF).
 */
#ifndef OPENLCR_C_STORAGE_H
#define OPENLCR_C_STORAGE_H

#include <stdbool.h>
#include <stdint.h>

#define STORAGE_PAGE_ADDR   0x0800FE00UL
#define STORAGE_RECORD_MAGIC 0x4F4C4350UL /* "PCLO" (little-endian) */

/* Read the calibration payload into the required 16-byte output buffer from
 * the persistence record. Returns false when the record is missing, corrupt
 * or has an unexpected format. */
bool storage_read_calibration(uint8_t payload[16]);

/* Load persisted settings from the persistence record into RAM. Returns
 * false when the record is missing/corrupt; the caller keeps defaults. */
bool storage_load_settings(void);

/* Erase the entire final persistence page, removing calibration and settings. */
bool storage_erase_page(void);

/* Erase the persistence page and write the current calibration payload and
 * settings as one CRC-8 protected record, then verify the programmed words.
 * Requires a valid calibration payload in RAM. */
bool storage_save_all(void);

#endif /* OPENLCR_C_STORAGE_H */
