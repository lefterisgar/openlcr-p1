/* Dallas/Maxim 1-Wire temperature sensor helpers on the shared 3-pin frontend. */
#ifndef OPENLCR_C_ONEWIRE_H
#define OPENLCR_C_ONEWIRE_H

#include <stdbool.h>
#include <stdint.h>

#define OW_ROM_SIZE    8U
#define OW_SERIAL_SIZE 6U

#define OW_FAMILY_DS1820  0x10U /* DS18S20 / DS1820 */
#define OW_FAMILY_DS1822  0x22U
#define OW_FAMILY_DS18B20 0x28U
#define OW_FAMILY_DS1825  0x3BU
#define OW_TYPE_FLAG      0x80U
#define OW_FAMILY_MASK    0x7FU

/* Dallas/Maxim CRC-8 (reflected polynomial 0x8C). */
uint8_t onewire_crc8(const uint8_t *data, uint8_t len);

/* Display name for a supported family, or "1-Wire" for an unknown family. */
const char *onewire_model_name(uint8_t family);

/* True for the temperature families implemented by this firmware. */
bool onewire_family_supported(uint8_t family);

/* Validate an 8-byte ROM: CRC-8 over bytes 0..6 and supported family. */
bool onewire_validate_rom(const uint8_t rom[OW_ROM_SIZE]);

/* Format ROM serial bytes 1..6 as 12 uppercase hex characters plus NUL. */
void onewire_format_serial(const uint8_t rom[OW_ROM_SIZE], char out[13]);

/* Probe a single device: reset, READ ROM into rom[8], CRC-8 and family check. */
bool onewire_probe(uint8_t rom[OW_ROM_SIZE]);

/* Start a temperature conversion (SKIP ROM + CONVERT T). */
bool onewire_start_convert(void);

/* Read the 9-byte scratchpad and verify its CRC.
 * Returns 0 ok, 1 no response, 2 CRC error (raw bytes still copied). */
uint8_t onewire_read_scratchpad(uint8_t out[9]);

/* Convert a scratchpad temperature register to signed 1/16 C fixed point. */
static inline int16_t onewire_temperature_raw(uint8_t family,
                                              const uint8_t scratch[9])
{
    int16_t raw = (int16_t)(((uint16_t)scratch[1] << 8) | scratch[0]);
    if (family == OW_FAMILY_DS1820) {
        raw = (int16_t)((uint16_t)raw << 3);
    }
    return raw;
}

#endif /* OPENLCR_C_ONEWIRE_H */
