/* Host-side tests for pure C firmware logic (NEC decoder + divide-by-10). */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "dht_decode.h"
#include "crc.h"
#include "ir_decode.h"
#include "math.h"
#include "nec_decode.h"
#include "onewire.h"
#include "pc_codec.h"
#include "settings.h"
#include "ui_text.h"

typedef struct {
    uint16_t lead0;
    uint16_t lead1;
    uint16_t burst;
    uint16_t zero_space;
    uint16_t one_space;
    uint16_t trailing;
} frame_shape_t;

static const frame_shape_t kShape = {0, 9000, 562, 562, 1687, 562};

static void build_frame(uint16_t intervals[68], const uint8_t bytes[4],
                        const frame_shape_t *shape)
{
    for (int i = 0; i < 68; ++i) {
        intervals[i] = 0;
    }
    intervals[0] = shape->lead0;
    intervals[1] = shape->lead1;
    intervals[2] = 4500;
    int index = 3;
    for (int b = 0; b < 4; ++b) {
        for (int bit = 0; bit < 8; ++bit) {
            intervals[index++] = shape->burst;
            intervals[index++] = (bytes[b] & (1u << bit)) ? shape->one_space : shape->zero_space;
        }
    }
    intervals[index++] = shape->trailing;
    (void)index;
}

static int failures = 0;
static uint8_t build_nec_like(uint16_t *iv, const uint8_t bytes[4],
                              uint16_t lead_mark, uint16_t lead_space,
                              uint16_t mark, uint16_t zero_space,
                              uint16_t one_space, uint16_t trailing)
{
    uint8_t n = 0U;
    iv[n++] = 0U;
    iv[n++] = lead_mark;
    iv[n++] = lead_space;
    for (int b = 0; b < 4; ++b) {
        for (int bit = 0; bit < 8; ++bit) {
            iv[n++] = mark;
            iv[n++] = (bytes[b] & (1u << bit)) ? one_space : zero_space;
        }
    }
    iv[n++] = trailing;
    return n;
}

static uint8_t build_sony(uint16_t *iv, uint8_t bits, uint16_t command, uint16_t address)
{
    uint32_t stream = (uint32_t)(command & 0x7fU)
                    | ((uint32_t)address << 7);
    uint8_t n = 0U;
    iv[n++] = 0U;
    iv[n++] = 2400U;
    iv[n++] = 600U;
    for (uint8_t i = 0U; i < bits; ++i) {
        iv[n++] = 600U;
        iv[n++] = ((stream >> i) & 1UL) ? 1200U : 600U;
    }
    return n;
}

static uint8_t build_rc6(uint16_t *iv, uint8_t address, uint8_t command)
{
    uint32_t value = (1UL << 20) | (1UL << 16)
                   | ((uint32_t)address << 8) | (uint32_t)command;
    uint8_t levels[42];
    uint8_t li = 0U;
    for (int bit = 20; bit >= 0; --bit) {
        if (((value >> (uint32_t)bit) & 1UL) != 0UL) {
            levels[li++] = 1U;
            levels[li++] = 0U;
        } else {
            levels[li++] = 0U;
            levels[li++] = 1U;
        }
    }
    uint8_t n = 0U;
    iv[n++] = 0U;
    iv[n++] = 2664U; /* 6T leader mark */
    iv[n++] = 888U;  /* 2T leader space */
    uint8_t pos = 0U;
    while (pos < 42U) {
        uint8_t level = levels[pos];
        uint8_t run = 0U;
        while (pos < 42U && levels[pos] == level) {
            ++run;
            ++pos;
        }
        iv[n++] = (uint16_t)(run * 444U);
    }
    return n;
}

static uint8_t build_rc5(uint16_t *iv, uint8_t toggle, uint8_t address, uint8_t command)
{
    uint16_t value = (uint16_t)((1UL << 13) | (1UL << 12)
                    | ((uint32_t)(toggle & 1U) << 11)
                    | ((uint32_t)(address & 0x1fU) << 6)
                    | (uint32_t)(command & 0x3fU));
    uint8_t levels[28];
    uint8_t li = 0U;
    for (int i = 13; i >= 0; --i) {
        if (((value >> i) & 1U) != 0U) {
            levels[li++] = 1U;
            levels[li++] = 0U;
        } else {
            levels[li++] = 0U;
            levels[li++] = 1U;
        }
    }
    uint8_t n = 0U;
    iv[n++] = 0U;
    uint8_t pos = 0U;
    while (pos < 28U) {
        uint8_t level = levels[pos];
        uint8_t run = 0U;
        while (pos < 28U && levels[pos] == level) {
            ++run;
            ++pos;
        }
        iv[n++] = (uint16_t)(run * 889U);
    }
    return n;
}


static void check(bool condition, const char *name)
{
    if (!condition) {
        printf("FAIL: %s\n", name);
        ++failures;
    }
}

static void expect_decode(const uint16_t intervals[68], const uint8_t expected[4],
                          bool should_succeed, const char *name)
{
    uint8_t out[4] = {0xaa, 0xaa, 0xaa, 0xaa};
    bool ok = nec_decode_frame(intervals, out);
    check(ok == should_succeed, name);
    if (ok) {
        check(memcmp(out, expected, 4) == 0, name);
    }
}

int main(void)
{
    uint16_t intervals[68];
    uint8_t bytes[4] = {0x12, 0xed, 0x34, 0xcb};
    uint8_t expected[4] = {0x12, 0xed, 0x34, 0xcb};
    build_frame(intervals, bytes, &kShape);
    expect_decode(intervals, expected, true, "valid NEC frame");
    check(intervals[67] == 562, "trailing stop burst stored at index 67");

    /* Stock lead alternative: first edge missed -> i1 in [4000,5000]. */
    frame_shape_t shape = kShape;
    shape.lead1 = 4500;
    shape.trailing = 1; /* ignored by decoder */
    build_frame(intervals, bytes, &shape);
    expect_decode(intervals, expected, true, "alternate lead [4000,5000]");

    shape.lead1 = 8000;
    build_frame(intervals, bytes, &shape);
    expect_decode(intervals, expected, true, "long lead boundary 8000 + i2=4500");

    shape.lead1 = 12000;
    build_frame(intervals, bytes, &shape);
    expect_decode(intervals, expected, true, "long lead >10000 + i2=4500");

    shape.lead1 = 7999;
    build_frame(intervals, bytes, &shape);
    expect_decode(intervals, NULL, false, "reject lead 7999");

    shape = kShape;
    shape.lead1 = 5001;
    build_frame(intervals, bytes, &shape);
    intervals[2] = 4500;
    expect_decode(intervals, NULL, false, "reject lead 5001");

    shape.lead1 = 3999;
    build_frame(intervals, bytes, &shape);
    intervals[2] = 4500;
    expect_decode(intervals, NULL, false, "reject lead 3999");

    shape.lead1 = 8000;
    build_frame(intervals, bytes, &shape);
    intervals[2] = 3999;
    expect_decode(intervals, NULL, false, "reject long lead space 3999");
    intervals[2] = 5001;
    expect_decode(intervals, NULL, false, "reject long lead space 5001");

    /* Threshold boundaries for bit burst/space. */
    shape = kShape;
    shape.burst = 410;
    build_frame(intervals, bytes, &shape);
    expect_decode(intervals, expected, true, "burst lower bound 410");
    shape.burst = 710;
    build_frame(intervals, bytes, &shape);
    expect_decode(intervals, expected, true, "burst upper bound 710");
    shape.burst = 409;
    build_frame(intervals, bytes, &shape);
    expect_decode(intervals, NULL, false, "reject burst 409");
    shape.burst = 711;
    build_frame(intervals, bytes, &shape);
    expect_decode(intervals, NULL, false, "reject burst 711");

    shape = kShape;
    shape.zero_space = 410;
    shape.one_space = 1530;
    build_frame(intervals, bytes, &shape);
    expect_decode(intervals, expected, true, "space lower bounds 410/1530");
    shape.zero_space = 710;
    shape.one_space = 1830;
    build_frame(intervals, bytes, &shape);
    expect_decode(intervals, expected, true, "space upper bounds 710/1830");
    shape.zero_space = 711;
    shape.one_space = 1687;
    build_frame(intervals, bytes, &shape);
    expect_decode(intervals, NULL, false, "reject zero space 711");
    shape.zero_space = 562;
    shape.one_space = 1529;
    build_frame(intervals, bytes, &shape);
    expect_decode(intervals, NULL, false, "reject one space 1529");
    shape.one_space = 1831;
    build_frame(intervals, bytes, &shape);
    expect_decode(intervals, NULL, false, "reject one space 1831");

    /* All-zero/all-one bytes verify LSB-first bit packing on every bit. */
    uint8_t extremes[4] = {0x00, 0xff, 0x01, 0x80};
    build_frame(intervals, extremes, &kShape);
    expect_decode(intervals, extremes, true, "LSB-first all-zero/all-one pattern");

    /* Multi-protocol IR decoder (NEC, NEC repeat, Samsung, Sony, RC5). */
    {
        uint16_t iv[IR_MAX_INTERVALS];
        ir_decoded_t dec;
        uint8_t nec_bytes[4] = {0x12, 0xed, 0x34, 0xcb};
        uint8_t n = build_nec_like(iv, nec_bytes, 9000U, 4500U, 562U, 562U, 1687U, 562U);
        check(ir_decode_frame(iv, n, &dec), "IR NEC decode");
        check(dec.protocol == IR_PROTO_NEC && dec.bits == 32U && dec.repeat == 0U,
              "IR NEC fields");
        check(dec.data[0] == 0x12 && dec.data[1] == 0xed && dec.data[2] == 0x34 && dec.data[3] == 0xcb,
              "IR NEC payload");
        check(dec.address == 0x12edU && dec.command == 0x34cbU, "IR NEC addr/cmd");

        /* Tolerant NEC: off-spec timing should still decode. */
        uint8_t nbytes[4] = {0x34, 0x12, 0xab, 0xcd};
        uint8_t nn = build_nec_like(iv, nbytes, 7600U, 3600U, 780U, 800U, 2080U, 700U);
        check(ir_decode_frame(iv, nn, &dec), "IR NEC tolerant decode");
        check(dec.protocol == IR_PROTO_NEC && dec.data[0] == 0x34U && dec.data[3] == 0xcdU,
              "IR NEC tolerant payload");

        /* NEC repeat: 9000 mark, 2250 space, 562 trailing mark. */
        uint16_t rep[4] = {0U, 9000U, 2250U, 562U};
        check(ir_decode_frame(rep, 4U, &dec), "IR NEC repeat decode");
        check(dec.protocol == IR_PROTO_NEC_REPEAT && dec.repeat == 1U && dec.bits == 0U,
              "IR NEC repeat fields");
        uint16_t bad_rep[4] = {0U, 9000U, 1200U, 562U};
        check(!ir_decode_frame(bad_rep, 4U, &dec), "IR NEC repeat reject space");

        /* Samsung 32-bit with address/command complements. */
        uint8_t sam_bytes[4] = {0x07, 0xf8, 0x02, 0xfd};
        n = build_nec_like(iv, sam_bytes, 4500U, 4500U, 560U, 560U, 1690U, 560U);
        check(ir_decode_frame(iv, n, &dec), "IR Samsung decode");
        check(dec.protocol == IR_PROTO_SAMSUNG && dec.bits == 32U,
              "IR Samsung fields");
        check(dec.address == 0x07U && dec.command == 0x02U, "IR Samsung addr/cmd");
        uint8_t sam_bad[4] = {0x07, 0x00, 0x02, 0xfd};
        n = build_nec_like(iv, sam_bad, 4500U, 4500U, 560U, 560U, 1690U, 560U);
        check(!ir_decode_frame(iv, n, &dec), "IR Samsung reject bad complement");

        /* Sony SIRC 12/15/20-bit. */
        n = build_sony(iv, 12U, 0x45U, 0x13U);
        check(ir_decode_frame(iv, n, &dec), "IR Sony12 decode");
        check(dec.protocol == IR_PROTO_SONY12 && dec.bits == 12U
              && dec.command == 0x45U && dec.address == 0x13U, "IR Sony12 fields");
        n = build_sony(iv, 15U, 0x2aU, 0xa5U);
        check(ir_decode_frame(iv, n, &dec), "IR Sony15 decode");
        check(dec.protocol == IR_PROTO_SONY15 && dec.bits == 15U
              && dec.command == 0x2aU && dec.address == 0xa5U, "IR Sony15 fields");
        n = build_sony(iv, 20U, 0x7fU, 0x1abcU);
        check(ir_decode_frame(iv, n, &dec), "IR Sony20 decode");
        check(dec.protocol == IR_PROTO_SONY20 && dec.bits == 20U
              && dec.command == 0x7fU && dec.address == 0x1abcU, "IR Sony20 fields");
        n = build_sony(iv, 13U, 0x45U, 0x13U);
        check(!ir_decode_frame(iv, n, &dec), "IR Sony reject 13-bit frame");

        /* RC5 14-bit biphase (start bits 11, toggle, 5-bit addr, 6-bit cmd). */
        n = build_rc5(iv, 1U, 0x15U, 0x2aU);
        check(ir_decode_frame(iv, n, &dec), "IR RC5 decode");
        check(dec.protocol == IR_PROTO_RC5 && dec.bits == 14U && dec.toggle == 1U
              && dec.address == 0x15U && dec.command == 0x2aU, "IR RC5 fields");
        iv[0] = 0U; iv[1] = 250U; iv[2] = 250U;
        check(!ir_decode_frame(iv, n, &dec), "IR RC5 reject bad timing");

        /* RC6 mode 0: 21 bi-phase bits after 6T/2T leader. */
        n = build_rc6(iv, 0x12U, 0x34U);
        check(ir_decode_frame(iv, n, &dec), "IR RC6 decode");
        check(dec.protocol == IR_PROTO_RC6 && dec.bits == 21U
              && dec.address == 0x12U && dec.command == 0x34U, "IR RC6 fields");
        n = build_rc6(iv, 0xffU, 0x00U);
        check(ir_decode_frame(iv, n, &dec), "IR RC6 decode extremes");
        check(dec.address == 0xffU && dec.command == 0x00U, "IR RC6 extreme data");
        iv[2] = 200U;
        check(!ir_decode_frame(iv, n, &dec), "IR RC6 reject bad leader");
        /* A normal Sony frame must still be classified as Sony, not RC6. */
        n = build_sony(iv, 12U, 0x45U, 0x13U);
        check(ir_decode_frame(iv, n, &dec) && dec.protocol == IR_PROTO_SONY12,
              "IR Sony unaffected by RC6 ordering");
    }

    /* Dallas 1-Wire ROM validation, serial formatting and temperature. */
    {
        uint8_t rom_good[8] = {0x28U, 0x12U, 0x34U, 0x56U,
                               0x78U, 0x9AU, 0xBCU, 0x1EU};
        check(onewire_crc8(rom_good, 7U) == 0x1EU, "1-Wire ROM CRC-8");
        check(onewire_validate_rom(rom_good), "1-Wire valid DS18B20 ROM");
        check(onewire_family_supported(OW_FAMILY_DS1820)
              && onewire_family_supported(OW_FAMILY_DS1822)
              && onewire_family_supported(OW_FAMILY_DS18B20)
              && onewire_family_supported(OW_FAMILY_DS1825),
              "1-Wire supported temperature families");
        check(!onewire_family_supported(0x01U)
              && !onewire_family_supported(0x99U),
              "1-Wire reject unsupported families");
        uint8_t rom_bad_crc[8] = {0x28U, 0x12U, 0x34U, 0x56U,
                                  0x78U, 0x9AU, 0xBCU, 0x1FU};
        check(!onewire_validate_rom(rom_bad_crc), "1-Wire reject bad ROM CRC");
        uint8_t rom_bad_family[8] = {0x01U, 0x12U, 0x34U, 0x56U,
                                     0x78U, 0x9AU, 0xBCU, 0U};
        rom_bad_family[7] = onewire_crc8(rom_bad_family, 7U);
        check(!onewire_validate_rom(rom_bad_family),
              "1-Wire reject unsupported family with valid CRC");
        char serial[13];
        onewire_format_serial(rom_good, serial);
        check(strcmp(serial, "123456789ABC") == 0,
              "1-Wire serial formatted uppercase hex");
        check(strcmp(onewire_model_name(OW_FAMILY_DS18B20), "DS18B20") == 0
              && strcmp(onewire_model_name(OW_FAMILY_DS1822), "DS1822") == 0
              && strcmp(onewire_model_name(OW_FAMILY_DS1820), "DS18S20") == 0
              && strcmp(onewire_model_name(OW_FAMILY_DS1825), "DS1825") == 0
              && strcmp(onewire_model_name(0U), "1-Wire") == 0,
              "1-Wire model names");

        uint8_t d18b20[9] = {0x90U, 0x01U, 0, 0, 0, 0, 0, 0, 0};
        check(onewire_temperature_raw(OW_FAMILY_DS18B20, d18b20) == 400,
              "DS18B20 +25.00 C raw");
        uint8_t d18b20neg[9] = {0x6FU, 0xFFU, 0, 0, 0, 0, 0, 0, 0};
        check(onewire_temperature_raw(OW_FAMILY_DS18B20, d18b20neg) == -145,
              "DS18B20 -9.0625 C raw");
        uint8_t d18s20[9] = {0x32U, 0x00U, 0, 0, 0, 0, 0, 0, 0};
        check(onewire_temperature_raw(OW_FAMILY_DS1820, d18s20) == 400,
              "DS18S20 +25.0 C raw");
    }

    /* DHT11/DHT22 automatic type detection and decoding. */
    {
        uint8_t d11[5] = {45U, 0U, 23U, 0U, 68U};
        check(dht_detect_type(d11) == DHT_TYPE_DHT11, "DHT11 type detect");
        check(dht_humidity_tenths(DHT_TYPE_DHT11, d11) == 450U, "DHT11 humidity");
        check(dht_temperature_tenths(DHT_TYPE_DHT11, d11) == 230, "DHT11 temperature");
        uint8_t d11wide[5] = {45U, 15U, 23U, 12U, 95U};
        check(dht_detect_type(d11wide) == DHT_TYPE_DHT11, "DHT11 wide fractional detect");
        uint8_t d22[5] = {0x01U, 0xF4U, 0x00U, 0xEAU, 0xD3U};
        check(dht_detect_type(d22) == DHT_TYPE_DHT22, "DHT22 type detect");
        check(dht_humidity_tenths(DHT_TYPE_DHT22, d22) == 500U, "DHT22 humidity");
        check(dht_temperature_tenths(DHT_TYPE_DHT22, d22) == 234, "DHT22 temperature");
        uint8_t d22neg[5] = {0x01U, 0xF4U, 0x80U, 0x69U, 0xE2U};
        check(dht_detect_type(d22neg) == DHT_TYPE_DHT22, "DHT22 negative detect");
        check(dht_temperature_tenths(DHT_TYPE_DHT22, d22neg) == -105, "DHT22 negative temperature");
        uint8_t d22max[5] = {0x03U, 0xE8U, 0x03U, 0x20U};
        check(dht_detect_type(d22max) == DHT_TYPE_DHT22, "DHT22 boundary detect");
        check(dht_humidity_tenths(DHT_TYPE_DHT22, d22max) == 1000U, "DHT22 100% humidity");
        check(dht_temperature_tenths(DHT_TYPE_DHT22, d22max) == 800, "DHT22 max temperature");
        uint8_t bad1[5] = {0x65U, 0x00U, 0x00U, 0x00U};
        check(dht_detect_type(bad1) == DHT_TYPE_UNKNOWN, "DHT reject humidity >100%");
        uint8_t bad2[5] = {0x03U, 0xFFU, 0xFFU, 0xFFU};
        check(dht_detect_type(bad2) == DHT_TYPE_UNKNOWN, "DHT reject out-of-range frame");
    }

    /* Freestanding 32/64-bit math helpers used by the full measurement engine. */
    check(udiv32(123456789UL, 1000UL) == 123456UL, "udiv32");
    check(urem32(123456789UL, 1000UL) == 789UL, "urem32");
    uint32_t div_rem = 0U;
    check(udivmod32(0x80000001UL, 0UL, &div_rem) == 0xFFFFFFFFUL,
          "udivmod32 divisor 0 quotient");
    check(div_rem == 0x80000001UL, "udivmod32 divisor 0 remainder");
    check(udiv32(123456789UL, 0UL) == 0xFFFFFFFFUL, "udiv32 divisor 0");
    check(urem32(123456789UL, 0UL) == 123456789UL, "urem32 divisor 0");
    check(lmul64(0x12345678ULL, 0x9abcdef0ULL) == 0x12345678ULL * 0x9abcdef0ULL, "lmul64");
    check(udiv64_32(0x123456789abcULL, 1000000UL) == (uint32_t)(0x123456789abcULL / 1000000ULL),
          "udiv64_32");

    /* ASCII text-cell helpers for the English-only UI. */
    check(ui_text_cells("OpenLCR") == 7U, "ASCII text cells");
    check(ui_text_cells("") == 0U, "empty text cells");
    check(ui_text_cells("TEST:OK ZENER:Next") == 18U, "max hint cells");

    /* Runtime settings validation and serialization. */
    settings_reset_defaults();
    check(settings_const()->buzzer_on == 1U, "settings default buzzer on");
    check(settings_const()->auto_off_code == SETTINGS_AUTO_OFF_60S, "settings default auto-off 60s");
    check(settings_const()->continuity_code == SETTINGS_CONT_10OHM, "settings default continuity 10 ohm");
    check(settings_continuity_ohms() == 10U, "settings continuity ohms 10");
    check(settings_auto_off_ticks() == 12000UL, "settings auto-off ticks 60s");
    settings_toggle_buzzer();
    settings_step_auto_off();
    settings_step_continuity();
    check(settings_const()->buzzer_on == 0U, "settings buzzer toggles off");
    check(settings_const()->auto_off_code == SETTINGS_AUTO_OFF_120S, "settings auto-off steps to 120s");
    check(settings_auto_off_ticks() == 24000UL, "settings auto-off ticks 120s");
    check(settings_continuity_ohms() == 50U, "settings continuity steps to 50 ohm");
    settings_step_auto_off();
    check(settings_const()->auto_off_code == SETTINGS_AUTO_OFF_300S, "settings auto-off steps to 300s");
    check(settings_auto_off_ticks() == 60000UL, "settings auto-off ticks 300s");
    settings_step_auto_off();
    check(settings_const()->auto_off_code == SETTINGS_AUTO_OFF_OFF, "settings auto-off steps to Off");
    check(settings_auto_off_ticks() == 0UL, "settings auto-off can be disabled");
    for (uint32_t i = 0U; i < (uint32_t)SETTINGS_CONT_COUNT; ++i) {
        settings_step_continuity();
    }
    check(settings_continuity_ohms() == 50U, "settings continuity wraps");
    uint8_t blob[SETTINGS_PAYLOAD_SIZE] = {0};
    check(settings_serialize(blob), "settings serialize");
    check(blob[0] == 0U && blob[1] == SETTINGS_AUTO_OFF_OFF && blob[2] == SETTINGS_CONT_50OHM
          && blob[3] == 0U && blob[4] == 0U && blob[5] == 0U
          && blob[6] == 0U && blob[7] == 0U,
          "settings serialized bytes");
    settings_reset_defaults();
    check(settings_deserialize(blob), "settings deserialize");
    check(settings_const()->buzzer_on == 0U && settings_const()->auto_off_code == SETTINGS_AUTO_OFF_OFF
          && settings_continuity_ohms() == 50U,
          "settings deserialized values");
    uint8_t bad_settings[SETTINGS_PAYLOAD_SIZE] = {2U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    check(!settings_deserialize(bad_settings), "settings reject invalid buzzer value");
    bad_settings[0] = 0U; bad_settings[1] = SETTINGS_AUTO_OFF_COUNT;
    check(!settings_deserialize(bad_settings), "settings reject invalid auto-off value");
    bad_settings[1] = 0U; bad_settings[2] = (uint8_t)SETTINGS_CONT_COUNT;
    check(!settings_deserialize(bad_settings), "settings reject invalid continuity value");
    bad_settings[2] = 0U; bad_settings[3] = 1U;
    check(!settings_deserialize(bad_settings), "settings reject nonzero reserved byte");
    bad_settings[3] = 0U; bad_settings[7] = 1U;
    check(!settings_deserialize(bad_settings), "settings reject trailing reserved byte");
    settings_reset_defaults();

    /* PC-link frame codec: CRC-8/ATM check vector, example frames, parser. */
    {
        const uint8_t vector[9] = {'1','2','3','4','5','6','7','8','9'};
        check(crc8_bytes(vector, 9U) == 0xF4U, "PC CRC check vector");
        uint8_t frame[PC_MAX_FRAME];
        uint8_t n = pc_frame_encode(frame, 0U, 0x00U, NULL, 0U);
        check(n == 6U && frame[0] == 0xA5U && frame[1] == 0x5AU
              && frame[2] == 0U && frame[3] == 0U && frame[4] == 0U
              && frame[5] == 0x00U, "PC PING request frame");
        const uint8_t ping_ok_payload[1] = {0x00U};
        n = pc_frame_encode(frame, 0U, 0x80U, ping_ok_payload, 1U);
        check(n == 7U && frame[0] == 0xA5U && frame[1] == 0x5AU
              && frame[2] == 1U && frame[3] == 0U && frame[4] == 0x80U
              && frame[5] == 0x00U && frame[6] == 0xA0U, "PC PING OK frame");
        const uint8_t hello_req[1] = {2U};
        n = pc_frame_encode(frame, 0U, 0x01U, hello_req, 1U);
        check(n == 7U && frame[3] == 0U && frame[4] == 1U
              && frame[5] == 2U && frame[6] == 0x0DU, "PC HELLO request frame");
        const uint8_t bad_payload[2] = {0x02U, 0x00U};
        n = pc_frame_encode(frame, 0x12U, 0xB0U, bad_payload, 1U);
        check(n == 7U && frame[6] == 0x23U, "PC UNSUPPORTED response frame");
        check(pc_frame_encode(frame, 0U, 0U, NULL, 65U) == 0U,
              "PC frame rejects oversize payload");

        pc_parser_t parser;
        pc_parser_reset(&parser);
        uint8_t seq = 0U, cmd = 0U, plen = 0U;
        const uint8_t *payload = NULL;
        uint8_t got = 0U;
        /* Noise plus incomplete frame stays silent. */
        const uint8_t noise[4] = {0x00U, 0xA5U, 0x11U, 0x5AU};
        for (int i = 0; i < 4; ++i) {
            got |= pc_parser_feed(&parser, noise[i], &seq, &cmd, &payload, &plen);
        }
        check(got == 0U, "PC parser ignores noise/incomplete frame");
        n = pc_frame_encode(frame, 0x12U, 0x30U, NULL, 0U);
        for (uint8_t i = 0U; i < n; ++i) {
            got = pc_parser_feed(&parser, frame[i], &seq, &cmd, &payload, &plen);
        }
        check(got == 1U && seq == 0x12U && cmd == 0x30U && plen == 0U,
              "PC parser accepts valid frame after noise");

        /* Bad CRC is dropped, then the following valid frame is decoded. */
        n = pc_frame_encode(frame, 1U, 0U, NULL, 0U);
        frame[n - 1U] ^= 0xFFU;
        got = 0U;
        for (uint8_t i = 0U; i < n; ++i) {
            got |= pc_parser_feed(&parser, frame[i], &seq, &cmd, &payload, &plen);
        }
        check(got == 0U, "PC parser rejects bad CRC");
        n = pc_frame_encode(frame, 2U, 0U, NULL, 0U);
        got = 0U;
        for (uint8_t i = 0U; i < n; ++i) {
            got = pc_parser_feed(&parser, frame[i], &seq, &cmd, &payload, &plen);
        }
        check(got == 1U && seq == 2U && cmd == 0U, "PC parser resyncs after CRC error");

        /* Oversize LEN is discarded and a valid frame embedded in payload bytes
         * is still found by rescanning. */
        const uint8_t oversize[3] = {0xA5U, 0x5AU, 65U};
        for (int i = 0; i < 3; ++i) {
            got |= pc_parser_feed(&parser, oversize[i], &seq, &cmd, &payload, &plen);
        }
        n = pc_frame_encode(frame, 7U, 0U, NULL, 0U);
        got = 0U;
        for (uint8_t i = 0U; i < n; ++i) {
            got = pc_parser_feed(&parser, frame[i], &seq, &cmd, &payload, &plen);
        }
        check(got == 1U && seq == 7U && cmd == 0U, "PC parser recovers from oversize LEN");

        /* Maximum-size payload round-trips through the streaming parser. */
        uint8_t big_payload[PC_MAX_PAYLOAD];
        for (uint8_t i = 0U; i < PC_MAX_PAYLOAD; ++i) {
            big_payload[i] = (uint8_t)(i * 3U + 1U);
        }
        n = pc_frame_encode(frame, 0x55U, 0x40U, big_payload, PC_MAX_PAYLOAD);
        check(n == PC_MAX_FRAME, "PC max-size frame length");
        got = 0U;
        for (uint8_t i = 0U; i < n; ++i) {
            got = pc_parser_feed(&parser, frame[i], &seq, &cmd, &payload, &plen);
        }
        check(got == 1U && seq == 0x55U && cmd == 0x40U && plen == PC_MAX_PAYLOAD
              && memcmp(payload, big_payload, PC_MAX_PAYLOAD) == 0,
              "PC parser accepts 64-byte payload");

        /* Bad outer frame containing two valid frames: both must resync. */
        uint8_t inner1[PC_MAX_FRAME];
        uint8_t inner2[PC_MAX_FRAME];
        const uint8_t inner_payload[4] = {0xDEU, 0xADU, 0xBEU, 0xEFU};
        uint8_t n1 = pc_frame_encode(inner1, 0x21U, 0x40U, inner_payload, 4U);
        uint8_t n2 = pc_frame_encode(inner2, 0x22U, 0x00U, NULL, 0U);
        uint8_t outer_payload[16];
        for (uint8_t i = 0U; i < n1; ++i) {
            outer_payload[i] = inner1[i];
        }
        for (uint8_t i = 0U; i < n2; ++i) {
            outer_payload[n1 + i] = inner2[i];
        }
        uint8_t outer[PC_MAX_FRAME];
        uint8_t on = pc_frame_encode(outer, 0x33U, 0x00U, outer_payload,
                                     (uint8_t)(n1 + n2));
        outer[on - 1U] ^= 0xFFU;
        got = 0U;
        for (uint8_t i = 0U; i < on; ++i) {
            uint8_t r = pc_parser_feed(&parser, outer[i], &seq, &cmd,
                                       &payload, &plen);
            if (r) {
                ++got;
            }
        }
        check(got == 1U && seq == 0x21U && cmd == 0x40U && plen == 4U
              && memcmp(payload, inner_payload, 4U) == 0,
              "PC parser finds first embedded valid frame with payload");
        got = 0U;
        for (uint8_t i = 0U; i < 2U; ++i) {
            uint8_t r = pc_parser_feed(&parser, 0x00U, &seq, &cmd,
                                       &payload, &plen);
            if (r) {
                ++got;
            }
        }
        check(got == 1U && seq == 0x22U && cmd == 0x00U,
              "PC parser preserves trailing embedded frame");
    }

    if (failures != 0) {
        printf("%d failures\n", failures);
        return 1;
    }
    printf("all C core tests passed\n");
    return 0;
}
