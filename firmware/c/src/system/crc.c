/* CRC-8/ATM: polynomial 0x07, init 0x00, no reflection or xor-out. */
#include "crc.h"

#include <stdbool.h>

uint8_t crc8_bytes(const uint8_t *data, uint8_t length)
{
    uint8_t crc = 0U;
    for (uint8_t i = 0U; i < length; ++i) {
        crc ^= data[i];
        for (uint8_t bit = 0U; bit < 8U; ++bit) {
            bool high = (crc & 0x80U) != 0U;
            crc = (uint8_t)(crc << 1);
            if (high) {
                crc ^= 0x07U;
            }
        }
    }
    return crc;
}
