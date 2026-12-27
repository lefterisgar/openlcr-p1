/* CRC-8/ATM helper shared by frames and persistence records. */
#ifndef OPENLCR_C_CRC_H
#define OPENLCR_C_CRC_H

#include <stdint.h>

/* Polynomial 0x07, init 0x00, no reflection, no xor-out. */
uint8_t crc8_bytes(const uint8_t *data, uint8_t length);

#endif /* OPENLCR_C_CRC_H */
