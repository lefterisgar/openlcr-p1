/* Host-side tests for PC-link v2 handlers and compact result serialization. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "adc.h"
#include "calibration.h"
#include "config.h"
#include "crc.h"
#include "inputs.h"
#include "ir.h"
#include "manual.h"
#include "measure.h"
#include "pc_codec.h"
#include "pc_link.h"
#include "settings.h"
#include "storage.h"

/* Firmware globals normally owned by other modules. */
measure_state_t g_measure;
uint8_t g_cal_payload[16];
bool g_cal_valid;

/* Configurable stub state. */
static uint8_t app_fn;
static uint16_t stub_adc_scale = 4940U;
static uint16_t stub_battery_scaled = 2000U;
static bool stub_ir_capture;
static bool stub_ir_last_valid;
static bool stub_ir_switch;
static bool stub_storage_ok = true;
static bool stub_storage_called;
static uint8_t stub_manual_payload[60];
static uint8_t stub_manual_payload_len;
static bool stub_manual_hold;
static uint32_t stub_uptime_ticks = 123UL;
static uint8_t rx_buf[256];
static size_t rx_pos;
static size_t rx_len;
static uint8_t tx_buf[256];
static size_t tx_len;
static uint8_t next_seq;
static int failures;

static void check(bool ok, const char *name)
{
    if (!ok) {
        printf("FAIL: %s\n", name);
        ++failures;
    }
}

uint8_t pc_link_app_get_function(void) { return app_fn; }
uint8_t pc_link_app_function_start(uint8_t function)
{
    app_fn = function;
    return PC_STATUS_OK;
}
uint8_t pc_link_app_function_stop(void)
{
    app_fn = PC_FUNCTION_NONE;
    return PC_STATUS_OK;
}
uint16_t adc_get_scale(void) { return stub_adc_scale; }
uint16_t adc_average_scaled(uint8_t channel, uint8_t selector, uint8_t count)
{
    (void)channel; (void)selector; (void)count;
    return stub_battery_scaled;
}
uint32_t board_tick_5ms(void) { return stub_uptime_ticks; }
int16_t lcr_uart_getc(void)
{
    if (rx_pos >= rx_len) {
        return -1;
    }
    return (int16_t)rx_buf[rx_pos++];
}
void lcr_uart_putc(char c)
{
    if (tx_len < sizeof(tx_buf)) {
        tx_buf[tx_len++] = (uint8_t)c;
    }
}
bool input_ir_switch_high(void) { return stub_ir_switch; }
bool storage_save_all(void)
{
    stub_storage_called = true;
    return stub_storage_ok;
}
bool manual_hold_active(void) { return stub_manual_hold; }
bool manual_pc_set_hold(uint8_t hold)
{
    if (!((app_fn >= PC_FUNCTION_CONTINUITY && app_fn <= PC_FUNCTION_DHT)
          || app_fn == PC_FUNCTION_ONEWIRE)) {
        return false;
    }
    stub_manual_hold = hold != 0U;
    return true;
}
uint8_t manual_pc_payload(uint8_t function, uint8_t *out)
{
    if (!((function >= PC_FUNCTION_CONTINUITY && function <= PC_FUNCTION_DHT)
          || function == PC_FUNCTION_ONEWIRE)) {
        return 0U;
    }
    memcpy(out, stub_manual_payload, stub_manual_payload_len);
    return stub_manual_payload_len;
}
bool ir_capture_active(void) { return stub_ir_capture; }
void ir_get_info(ir_info_t *out)
{
    memset(out, 0, sizeof(*out));
    out->have = stub_ir_last_valid ? 1U : 0U;
    out->frames = 7UL;
    out->errors = 2UL;
}
bool ir_get_last(ir_decoded_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!stub_ir_last_valid) {
        return false;
    }
    out->protocol = IR_PROTO_NEC;
    out->bits = 32U;
    out->address = 0x1234U;
    out->command = 0x56U;
    return true;
}
void ir_get_history(ir_history_t *out)
{
    memset(out, 0, sizeof(*out));
    out->count = 1U;
    out->entries[0].protocol = (uint8_t)IR_PROTO_NEC;
    out->entries[0].address = 0x1234U;
    out->entries[0].command = 0x56U;
}
void ir_reset_info(void) { stub_ir_last_valid = false; }
void ir_arm(void) { stub_ir_capture = true; }

static uint8_t send_request(uint8_t cmd, const uint8_t *payload, uint8_t plen)
{
    uint8_t frame[PC_MAX_FRAME];
    uint8_t seq = next_seq++;
    uint8_t n = pc_frame_encode(frame, seq, cmd, payload, plen);
    check(n != 0U, "request frame encodes");
    memcpy(rx_buf, frame, n);
    rx_pos = 0U;
    rx_len = n;
    tx_len = 0U;
    return pc_link_service();
}

/* Validate and return payload length of the last response. */
static uint8_t response_payload(uint8_t expect_cmd)
{
    check(tx_len >= 6U, "response has frame header");
    if (tx_len < 6U) {
        return 0U;
    }
    check(tx_buf[0] == 0xA5U && tx_buf[1] == 0x5AU, "response sync bytes");
    uint8_t plen = tx_buf[2];
    check(tx_len == (size_t)(6U + plen), "response length matches header");
    check(tx_buf[4] == (uint8_t)(0x80U | expect_cmd), "response command echoed");
    check(crc8_bytes(&tx_buf[2], (uint8_t)(3U + plen)) == tx_buf[5U + plen],
          "response CRC valid");
    return plen;
}

struct result_case {
    dispatch_kind_t dispatch;
    uint8_t wire_kind;
    uint8_t packet_len;
};

static const struct result_case kResultCases[] = {
    {DISPATCH_UNKNOWN,         0x00U, 6U},
    {DISPATCH_MEASURING,       0x00U, 6U},
    {DISPATCH_INDUCTOR,        0x01U, 17U},
    {DISPATCH_RESISTANCE,      0x02U, 13U},
    {DISPATCH_DUAL_RESISTANCE, 0x03U, 28U},
    {DISPATCH_DIODE,           0x04U, 14U},
    {DISPATCH_DUAL_DIODE,      0x05U, 15U},
    {DISPATCH_NPN,             0x06U, 21U},
    {DISPATCH_PNP,             0x07U, 21U},
    {DISPATCH_JFET_N,          0x08U, 25U},
    {DISPATCH_JFET_P,          0x09U, 25U},
    {DISPATCH_MOSFET_N,        0x0AU, 19U},
    {DISPATCH_MOSFET_P,        0x0BU, 19U},
    {DISPATCH_IGBT_N,          0x0CU, 17U},
    {DISPATCH_IGBT_P,          0x0DU, 17U},
    {DISPATCH_SCR,             0x0EU, 11U},
    {DISPATCH_TRIAC,           0x0FU, 11U},
    {DISPATCH_CAPACITOR,       0x10U, 16U},
    {DISPATCH_ZENER,           0x11U, 9U},
};

int main(void)
{
    pc_link_begin();

    /* HELLO handshake and version/capability contract. */
    const uint8_t hello_req[1] = {2U};
    send_request(0x01U, hello_req, 1U);
    uint8_t plen = response_payload(0x01U);
    check(plen == 18U, "HELLO payload length");
    check(tx_buf[5] == PC_STATUS_OK, "HELLO status");
    check(memcmp(&tx_buf[6], "OLCR", 4U) == 0, "HELLO magic");
    check(tx_buf[10] == 2U, "HELLO protocol major");
    check(tx_buf[11] == OPENLCR_VERSION_MAJOR
          && tx_buf[12] == OPENLCR_VERSION_MINOR
          && tx_buf[13] == OPENLCR_VERSION_PATCH, "HELLO firmware version");
    check(tx_buf[14] == PC_MAX_PAYLOAD, "HELLO max payload");
    check(tx_buf[15] == 0xFFU && tx_buf[16] == 0x87U
          && tx_buf[17] == 0U && tx_buf[18] == 0U, "HELLO capabilities");
    check(tx_buf[19] == 1U && tx_buf[20] == 0U, "HELLO engine layout");
    check(tx_buf[21] == 236U && tx_buf[22] == 0U, "HELLO engine size");
    const uint8_t hello_v1[1] = {1U};
    send_request(0x01U, hello_v1, 1U);
    plen = response_payload(0x01U);
    check(plen == 1U && tx_buf[5] == PC_STATUS_VERSION_UNSUPPORTED,
          "HELLO rejects v1 major");

    /* STATUS_GET is idle/synchronous and never reports busy. */
    stub_ir_capture = false;
    g_cal_valid = true;
    send_request(0x02U, 0, 0U);
    plen = response_payload(0x02U);
    check(plen == 7U, "STATUS_GET payload length");
    check(tx_buf[5] == PC_STATUS_OK, "STATUS_GET status");
    check(tx_buf[6] == app_fn, "STATUS function");
    check(tx_buf[7] == 0U, "STATUS flags initially clear");
    uint32_t uptime = (uint32_t)tx_buf[8]
                    | ((uint32_t)tx_buf[9] << 8)
                    | ((uint32_t)tx_buf[10] << 16)
                    | ((uint32_t)tx_buf[11] << 24);
    check(uptime == 615UL, "STATUS uptime conversion");

    /* Function start/stop callbacks. */
    const uint8_t start_req[1] = {PC_FUNCTION_CONTINUITY};
    send_request(0x10U, start_req, 1U);
    plen = response_payload(0x10U);
    check(plen == 1U && tx_buf[5] == PC_STATUS_OK
          && app_fn == PC_FUNCTION_CONTINUITY, "FUNCTION_START callback");
    send_request(0x11U, 0, 0U);
    plen = response_payload(0x11U);
    check(plen == 1U && tx_buf[5] == PC_STATUS_OK
          && app_fn == PC_FUNCTION_NONE, "FUNCTION_STOP callback");
    const uint8_t start_ow[1] = {PC_FUNCTION_ONEWIRE};
    send_request(0x10U, start_ow, 1U);
    plen = response_payload(0x10U);
    check(plen == 1U && tx_buf[5] == PC_STATUS_OK
          && app_fn == PC_FUNCTION_ONEWIRE, "FUNCTION_START ONEWIRE callback");
    send_request(0x11U, 0, 0U);
    plen = response_payload(0x11U);
    check(plen == 1U && tx_buf[5] == PC_STATUS_OK
          && app_fn == PC_FUNCTION_NONE, "FUNCTION_STOP ONEWIRE");

    /* DIAG_GET combined diagnostics and read-only calibration fields. */
    for (uint8_t i = 0U; i < 16U; ++i) {
        g_cal_payload[i] = (uint8_t)(i + 1U);
    }
    g_cal_payload[6] = 2U;
    g_cal_payload[7] = 0U;
    g_cal_payload[8] = 4U;
    g_cal_valid = true;
    stub_ir_switch = false;
    send_request(0x04U, 0, 0U);
    plen = response_payload(0x04U);
    check(plen == 9U, "DIAG_GET payload length");
    check(tx_buf[5] == PC_STATUS_OK, "DIAG_GET status");
    check(tx_buf[6] == 0xA0U && tx_buf[7] == 0x0FU, "DIAG battery mV little endian");
    check(tx_buf[8] == 0x02U, "DIAG cal_record_valid flag set");
    check(tx_buf[9] == 0x4CU && tx_buf[10] == 0x13U, "DIAG adc scale");
    check(tx_buf[11] == 2U && tx_buf[12] == 0U && tx_buf[13] == 4U,
          "DIAG explicit timing bytes");
    stub_ir_switch = true;
    send_request(0x04U, 0, 0U);
    plen = response_payload(0x04U);
    check(plen == 9U && tx_buf[8] == 0x03U, "DIAG IR switch flag set");
    stub_ir_switch = false;
    g_cal_valid = false;
    send_request(0x04U, 0, 0U);
    plen = response_payload(0x04U);
    check(plen == 9U && tx_buf[8] == 0U, "DIAG cal_record_valid flag clear");
    send_request(0x05U, 0, 0U);
    plen = response_payload(0x05U);
    check(plen == 1U && tx_buf[5] == PC_STATUS_UNSUPPORTED_CMD,
          "reserved opcode 0x05 rejected");
    send_request(0x6FU, 0, 0U);
    plen = response_payload(0x6FU);
    check(plen == 1U && tx_buf[5] == PC_STATUS_UNSUPPORTED_CMD,
          "unknown in-range opcode 0x6f rejected");
    const uint8_t out_of_range[] = {0x70U, 0x7FU, 0x80U, 0xFFU};
    for (size_t i = 0U; i < sizeof(out_of_range); ++i) {
        check(send_request(out_of_range[i], 0, 0U) == 0U,
              "out-of-range opcode ignored");
        check(tx_len == 0U, "out-of-range opcode produces no response");
    }

    /* Settings named fields and error handling. */
    settings_reset_defaults();
    send_request(0x06U, 0, 0U);
    plen = response_payload(0x06U);
    check(plen == 4U && tx_buf[5] == PC_STATUS_OK
          && tx_buf[6] == 1U && tx_buf[7] == 1U && tx_buf[8] == 1U,
          "SETTINGS_GET defaults");
    const uint8_t settings_new[3] = {0U, 3U, 2U};
    stub_storage_called = false;
    send_request(0x07U, settings_new, 3U);
    plen = response_payload(0x07U);
    check(plen == 2U && tx_buf[5] == PC_STATUS_OK, "SETTINGS_SET OK");
    check(tx_buf[6] == 1U, "SETTINGS_SET stored flag only");
    check(stub_storage_called && stub_storage_ok, "SETTINGS_SET persists record");
    check(settings_const()->buzzer_on == 0U
          && settings_const()->auto_off_code == SETTINGS_AUTO_OFF_300S
          && settings_const()->continuity_code == SETTINGS_CONT_50OHM,
          "SETTINGS_SET updates RAM");
    const uint8_t settings_bad[3] = {0U, 1U, 4U};
    send_request(0x07U, settings_bad, 3U);
    plen = response_payload(0x07U);
    check(plen == 1U && tx_buf[5] == PC_STATUS_BAD_ARG,
          "SETTINGS_SET rejects out-of-range field");
    settings_reset_defaults();

    /* READ_CHUNK bounds and clamp behavior. */
    memset(&g_measure, 0, sizeof(g_measure));
    g_measure.acq_state = 0x5AU;
    const uint8_t read_one[4] = {1U, 0U, 0U, 1U};
    send_request(0x40U, read_one, 4U);
    plen = response_payload(0x40U);
    check(plen == 8U && tx_buf[5] == PC_STATUS_OK, "READ_CHUNK one byte");
    check(tx_buf[6] == 1U && tx_buf[7] == 0U && tx_buf[8] == 0U
          && tx_buf[9] == 236U && tx_buf[10] == 0U
          && tx_buf[11] == 1U && tx_buf[12] == 0x5AU, "READ_CHUNK header/data");
    const uint8_t read_tail[4] = {1U, 230U, 0U, 56U};
    send_request(0x40U, read_tail, 4U);
    plen = response_payload(0x40U);
    check(plen == 13U && tx_buf[11] == 6U, "READ_CHUNK clamps to remaining bytes");
    const uint8_t read_bad[4] = {1U, 0U, 1U, 1U};
    send_request(0x40U, read_bad, 4U);
    plen = response_payload(0x40U);
    check(plen == 1U && tx_buf[5] == PC_STATUS_BAD_ARG, "READ_CHUNK rejects offset end");

    /* Compact result lengths and kind mapping for every dispatch kind. */
    for (size_t i = 0U; i < sizeof(kResultCases) / sizeof(kResultCases[0]); ++i) {
        memset(&g_measure, 0, sizeof(g_measure));
        g_measure.dispatch_kind = (uint8_t)kResultCases[i].dispatch;
        pc_link_latch_result();
        send_request(0x12U, 0, 0U);
        plen = response_payload(0x12U);
        check(plen == kResultCases[i].packet_len, "RESULT_GET compact length");
        check(tx_buf[5] == PC_STATUS_OK, "RESULT_GET status");
        check(tx_buf[10] == kResultCases[i].wire_kind, "RESULT_GET kind mapping");
    }

    /* Representative result fields: INDUCTOR, CAPACITOR, DUAL_DIODE, ZENER. */
    memset(&g_measure, 0, sizeof(g_measure));
    g_measure.dispatch_kind = (uint8_t)DISPATCH_INDUCTOR;
    g_measure.rl_value[0] = 0x11223344UL;
    g_measure.ind_value = 0xAABBCCDDUL;
    g_measure.rl_flag[0] = 2U;
    g_measure.rl_role_r0[0] = 1U;
    g_measure.rl_role_r1[0] = 2U;
    pc_link_latch_result();
    send_request(0x12U, 0, 0U);
    plen = response_payload(0x12U);
    check(plen == 17U && tx_buf[11] == 0x44U && tx_buf[14] == 0x11U
          && tx_buf[15] == 0xDDU && tx_buf[18] == 0xAAU
          && tx_buf[19] == 2U && tx_buf[20] == 1U && tx_buf[21] == 2U,
          "INDUCTOR result fields");

    memset(&g_measure, 0, sizeof(g_measure));
    g_measure.dispatch_kind = (uint8_t)DISPATCH_CAPACITOR;
    g_measure.timing_role_r0 = 1UL;
    g_measure.timing_role_r1 = 2UL;
    g_measure.cg_value = 0x01020304UL;
    g_measure.timing_exponent = (uint8_t)-2;
    g_measure.esr_centiohm = 0x1122U;
    g_measure.loss_percent = 0xFFU;
    pc_link_latch_result();
    send_request(0x12U, 0, 0U);
    plen = response_payload(0x12U);
    check(plen == 16U && tx_buf[11] == 1U && tx_buf[12] == 2U
          && tx_buf[13] == 4U && tx_buf[16] == 1U
          && tx_buf[17] == 0xFEU && tx_buf[18] == 0x22U && tx_buf[19] == 0x11U
          && tx_buf[20] == 250U, "CAPACITOR result fields/cap");

    memset(&g_measure, 0, sizeof(g_measure));
    g_measure.dispatch_kind = (uint8_t)DISPATCH_DUAL_DIODE;
    g_measure.diode_value[0] = 0U;
    g_measure.diode_value[1] = 0x0123U;
    g_measure.diode_role8[1] = 1U;
    g_measure.diode_role9[1] = 2U;
    g_measure.diode_value[2] = 0x0456U;
    g_measure.diode_role8[2] = 0U;
    g_measure.diode_role9[2] = 1U;
    pc_link_latch_result();
    send_request(0x12U, 0, 0U);
    plen = response_payload(0x12U);
    check(plen == 15U && tx_buf[11] == 2U && tx_buf[12] == 1U
          && tx_buf[13] == 2U && tx_buf[14] == 0x23U && tx_buf[15] == 0x01U
          && tx_buf[16] == 0U && tx_buf[17] == 1U
          && tx_buf[18] == 0x56U && tx_buf[19] == 0x04U,
          "DUAL_DIODE count and entries");
    g_measure.diode_value[0] = 0x0011U;
    g_measure.diode_role8[0] = 2U;
    g_measure.diode_role9[0] = 0U;
    pc_link_latch_result();
    send_request(0x12U, 0, 0U);
    plen = response_payload(0x12U);
    check(plen == 15U && tx_buf[11] == 2U && tx_buf[12] == 2U
          && tx_buf[13] == 0U && tx_buf[14] == 0x11U
          && tx_buf[15] == 0x00U && tx_buf[16] == 1U
          && tx_buf[17] == 2U && tx_buf[18] == 0x23U
          && tx_buf[19] == 0x01U,
          "DUAL_DIODE caps count at two emitted entries");

    memset(&g_measure, 0, sizeof(g_measure));
    g_measure.dispatch_kind = (uint8_t)DISPATCH_ZENER;
    g_measure.zener_value = 0x1234U;
    g_measure.zener_flags = 3U;
    pc_link_latch_result();
    send_request(0x12U, 0, 0U);
    plen = response_payload(0x12U);
    check(plen == 9U && tx_buf[11] == 0x34U && tx_buf[12] == 0x12U
          && tx_buf[13] == 3U, "ZENER result fields");

    /* Manual getter/hold and IR getters. */
    app_fn = PC_FUNCTION_CONTINUITY;
    stub_manual_payload_len = 12U;
    for (uint8_t i = 0U; i < 12U; ++i) {
        stub_manual_payload[i] = (uint8_t)(0x20U + i);
    }
    send_request(0x20U, 0, 0U);
    plen = response_payload(0x20U);
    check(plen == 13U && tx_buf[5] == PC_STATUS_OK
          && memcmp(&tx_buf[6], stub_manual_payload, 12U) == 0,
          "MANUAL_GET payload");
    const uint8_t hold_req[1] = {1U};
    send_request(0x21U, hold_req, 1U);
    plen = response_payload(0x21U);
    check(plen == 1U && tx_buf[5] == PC_STATUS_OK && stub_manual_hold,
          "MANUAL_HOLD sets hold");
    app_fn = PC_FUNCTION_ONEWIRE;
    stub_manual_hold = false;
    send_request(0x20U, 0, 0U);
    plen = response_payload(0x20U);
    check(plen == 13U && tx_buf[5] == PC_STATUS_OK
          && memcmp(&tx_buf[6], stub_manual_payload, 12U) == 0,
          "MANUAL_GET ONEWIRE payload");
    send_request(0x21U, hold_req, 1U);
    plen = response_payload(0x21U);
    check(plen == 1U && tx_buf[5] == PC_STATUS_OK && stub_manual_hold,
          "MANUAL_HOLD ONEWIRE sets hold");

    app_fn = PC_FUNCTION_IR;
    stub_ir_last_valid = true;
    stub_ir_capture = true;
    send_request(0x28U, 0, 0U);
    plen = response_payload(0x28U);
    check(plen == 30U && tx_buf[5] == PC_STATUS_OK
          && tx_buf[6] == 0x07U, "IR_GET flags have/active/info");
    check(tx_buf[7] == (uint8_t)IR_PROTO_NEC && tx_buf[8] == 32U
          && tx_buf[9] == 0U && tx_buf[10] == 0U
          && tx_buf[15] == 0x34U && tx_buf[16] == 0x12U
          && tx_buf[17] == 0x56U && tx_buf[18] == 0U,
          "IR_GET decoded fields");
    check(tx_buf[27] == 7U && tx_buf[28] == 0U
          && tx_buf[31] == 2U && tx_buf[32] == 0U, "IR_GET counters");
    send_request(0x29U, 0, 0U);
    plen = response_payload(0x29U);
    check(plen == 27U && tx_buf[5] == PC_STATUS_OK && tx_buf[6] == 1U
          && tx_buf[7] == (uint8_t)IR_PROTO_NEC
          && tx_buf[8] == 0x34U && tx_buf[9] == 0x12U
          && tx_buf[10] == 0x56U && tx_buf[11] == 0U,
          "IR_HISTORY_GET entry");
    send_request(0x2AU, 0, 0U);
    plen = response_payload(0x2AU);
    check(plen == 1U && tx_buf[5] == PC_STATUS_OK, "IR_RESET OK");

    /* STATUS flags include result/manual/IR state. */
    stub_manual_hold = true;
    stub_ir_capture = true;
    app_fn = PC_FUNCTION_IR;
    send_request(0x02U, 0, 0U);
    plen = response_payload(0x02U);
    check(plen == 7U && tx_buf[6] == PC_FUNCTION_IR && tx_buf[7] == 0x07U,
          "STATUS flags result/hold/IR");

    /* SESSION_END acknowledges then reports exit. */
    check(send_request(0x03U, 0, 0U) == 1U, "SESSION_END returns exit");
    plen = response_payload(0x03U);
    check(plen == 1U && tx_buf[5] == PC_STATUS_OK, "SESSION_END acknowledged");
    pc_link_end();

    if (failures != 0) {
        printf("%d failures\n", failures);
        return 1;
    }
    printf("all PC-link tests passed\n");
    return 0;
}
