/* Compact PC-link v2 frame codec: CRC-8/ATM and bounded streaming parser. */
#include "pc_codec.h"

#include "crc.h"

uint8_t pc_frame_encode(uint8_t *out, uint8_t seq, uint8_t cmd,
                        const uint8_t *payload, uint8_t payload_len)
{
    if (payload_len > PC_MAX_PAYLOAD) {
        return 0U;
    }
    out[0] = 0xA5U;
    out[1] = 0x5AU;
    out[2] = payload_len;
    out[3] = seq;
    out[4] = cmd;
    for (uint8_t i = 0U; i < payload_len; ++i) {
        out[5U + i] = payload[i];
    }
    uint8_t total = (uint8_t)(6U + payload_len);
    out[total - 1U] = crc8_bytes(&out[2], (uint8_t)(3U + payload_len));
    return total;
}

void pc_parser_reset(pc_parser_t *parser)
{
    parser->count = 0U;
    parser->consumed = 0U;
}

static void drop_leading(pc_parser_t *parser, uint8_t n)
{
    if (n == 0U) {
        return;
    }
    for (uint8_t i = n; i < parser->count; ++i) {
        parser->buf[i - n] = parser->buf[i];
    }
    parser->count = (uint8_t)(parser->count - n);
}

uint8_t pc_parser_feed(pc_parser_t *parser, uint8_t byte,
                       uint8_t *seq, uint8_t *cmd,
                       const uint8_t **payload, uint8_t *payload_len)
{
    if (parser->consumed != 0U) {
        drop_leading(parser, parser->consumed);
        parser->consumed = 0U;
    }
    if (parser->count >= PC_MAX_FRAME) {
        drop_leading(parser, 1U);
    }
    parser->buf[parser->count++] = byte;

    for (;;) {
        uint8_t count = parser->count;
        if (count < 2U) {
            return 0U;
        }
        if (parser->buf[0] != 0xA5U || parser->buf[1] != 0x5AU) {
            /* Find the next sync pair, keeping a trailing A5 candidate. */
            uint8_t i = 0U;
            while (i + 1U < count
                   && !(parser->buf[i] == 0xA5U
                        && parser->buf[i + 1U] == 0x5AU)) {
                ++i;
            }
            if (i + 1U >= count) {
                if (parser->buf[count - 1U] == 0xA5U) {
                    parser->buf[0] = 0xA5U;
                    parser->count = 1U;
                } else {
                    parser->count = 0U;
                }
                return 0U;
            }
            drop_leading(parser, i);
            continue;
        }
        if (count < 3U) {
            return 0U;
        }
        uint8_t len = parser->buf[2];
        if (len > PC_MAX_PAYLOAD) {
            drop_leading(parser, 1U);
            continue;
        }
        uint8_t total = (uint8_t)(6U + len);
        if (count < total) {
            return 0U;
        }
        if (crc8_bytes(&parser->buf[2], (uint8_t)(3U + len))
            != parser->buf[total - 1U]) {
            drop_leading(parser, 1U);
            continue;
        }
        *seq = parser->buf[3];
        *cmd = parser->buf[4];
        *payload = &parser->buf[5];
        *payload_len = len;
        if (count == total) {
            parser->count = 0U;
        } else {
            parser->consumed = total;
        }
        return 1U;
    }
}
