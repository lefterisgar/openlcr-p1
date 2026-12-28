#include "onewire.h"
#include "ui_text.h"

uint8_t onewire_crc8(const uint8_t *data, uint8_t len)
{
    uint8_t crc = 0U;
    for (uint8_t i = 0U; i < len; ++i) {
        uint8_t in = data[i];
        for (uint8_t b = 0U; b < 8U; ++b) {
            bool mix = ((crc ^ in) & 1U) != 0U;
            crc >>= 1;
            if (mix) {
                crc ^= 0x8CU;
            }
            in >>= 1;
        }
    }
    return crc;
}

typedef struct {
    uint8_t family;
    char name[8];
} ow_model_t;

static const ow_model_t kOwModels[] = {
    {OW_FAMILY_DS1820, "DS18S20"},
    {OW_FAMILY_DS1822, "DS1822"},
    {OW_FAMILY_DS18B20, "DS18B20"},
    {OW_FAMILY_DS1825, "DS1825"},
};

const char *onewire_model_name(uint8_t family)
{
    family &= OW_FAMILY_MASK;
    for (uint8_t i = 0U; i < sizeof(kOwModels) / sizeof(kOwModels[0]); ++i) {
        if (kOwModels[i].family == family) {
            return kOwModels[i].name;
        }
    }
    return "1-Wire";
}

bool onewire_family_supported(uint8_t family)
{
    /* Recognized model names start with 'D'; the fallback starts with '1'. */
    return onewire_model_name(family)[0] != '1';
}

bool onewire_validate_rom(const uint8_t rom[OW_ROM_SIZE])
{
    return onewire_family_supported(rom[0])
        && onewire_crc8(rom, 7U) == rom[7];
}

void onewire_format_serial(const uint8_t rom[OW_ROM_SIZE], char out[13])
{
    (void)ui_format_hex(out, &rom[1], OW_SERIAL_SIZE);
}
