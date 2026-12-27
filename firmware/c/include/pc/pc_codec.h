/* Bounded PC-link v2 frame codec shared by firmware and host tests. */
#ifndef OPENLCR_C_PC_CODEC_H
#define OPENLCR_C_PC_CODEC_H

#include <stdbool.h>
#include <stdint.h>

#define PC_MAX_PAYLOAD 64U
#define PC_MAX_FRAME   70U /* 5 header bytes + 64-byte payload + CRC */

/* Encode a complete request/response frame into out (capacity >= 70; required).
 * payload may be NULL only when payload_len is 0. Returns the frame length
 * (6 + payload_len), or 0 if payload_len > 64. */
uint8_t pc_frame_encode(uint8_t *out, uint8_t seq, uint8_t cmd,
                        const uint8_t *payload, uint8_t payload_len);

/* Incremental sync/length/CRC scanner.  Feed one byte at a time.  Returns 1
 * when a valid frame has been received; all output pointers are required and
 * receive the values from the parser's buffer (valid until the next feed).
 * Malformed length or bad CRC frames are silently discarded and the scanner
 * resyncs on A5 5A. */
typedef struct {
    uint8_t buf[PC_MAX_FRAME];
    uint8_t count;
    uint8_t consumed; /* valid frame bytes at front, dropped next feed */
} pc_parser_t;

void pc_parser_reset(pc_parser_t *parser);
uint8_t pc_parser_feed(pc_parser_t *parser, uint8_t byte,
                       uint8_t *seq, uint8_t *cmd,
                       const uint8_t **payload, uint8_t *payload_len);

#endif /* OPENLCR_C_PC_CODEC_H */
