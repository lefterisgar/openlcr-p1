/* Compact binary PC-link v1 handlers and UART transport, active only while
 * the explicit PC Mode session runs. */
#include "config.h"

#if OPENLCR_FEATURE_PC_LINK

#include "pc_link.h"

#include "adc.h"
#include "board.h"
#include "calibration.h"
#include "crc.h"
#include "inputs.h"
#include "ir.h"
#include "manual.h"
#include "measure.h"
#include "pc_codec.h"
#include "settings.h"
#include "storage.h"

#define CMD_PING        0x00U
#define CMD_HELLO       0x01U
#define CMD_STATUS_GET  0x02U
#define CMD_SESSION_END 0x03U
#define CMD_DIAG_GET    0x04U
#define CMD_CAL_GET     0x05U
#define CMD_SETTINGS_GET 0x06U
#define CMD_SETTINGS_SET 0x07U
#define CMD_FUNCTION_START 0x10U
#define CMD_FUNCTION_STOP  0x11U
#define CMD_RESULT_GET     0x12U
#define CMD_MANUAL_GET     0x20U
#define CMD_MANUAL_HOLD    0x21U
#define CMD_IR_GET         0x28U
#define CMD_IR_HISTORY_GET 0x29U
#define CMD_IR_RESET       0x2AU
#define CMD_READ_CHUNK     0x40U

#define CAPABILITIES_V1 0x00000FFFU
#define ENGINE_LAYOUT_V1 1U
#define REGION_ENGINE_RAW 0x01U

_Static_assert(sizeof(measure_state_t) == 236U,
               "ENGINE_LAYOUT_V1 RAW schema requires a 236-byte measure_state_t");
_Static_assert(sizeof(ir_decoded_t) == 20U
               && __builtin_offsetof(ir_decoded_t, protocol) == 0U
               && __builtin_offsetof(ir_decoded_t, address) == 8U
               && __builtin_offsetof(ir_decoded_t, command) == 10U
               && __builtin_offsetof(ir_decoded_t, lead_mark) == 12U
               && __builtin_offsetof(ir_decoded_t, bit_space) == 18U,
               "IR_GET captures ir_decoded_t fields in documented wire order");

static pc_parser_t g_parser;
static uint8_t g_tx[PC_MAX_FRAME];
static uint8_t g_session_end;
static uint32_t g_result_seq;
static uint8_t g_result[32]; /* compact result packets are at most 28 bytes */
static uint8_t g_result_len;

static uint8_t *put_bytes(uint8_t *p, const void *src, uint8_t n)
{
    const uint8_t *s = (const uint8_t *)src;
    for (uint8_t i = 0U; i < n; ++i) {
        p[i] = s[i];
    }
    return &p[n];
}

__attribute__((noinline)) static uint8_t fail(uint8_t *out, uint8_t status)
{
    out[0] = status;
    return 1U;
}

static uint8_t *put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffU);
    p[1] = (uint8_t)(v >> 8);
    return p + 2;
}

__attribute__((noinline)) static uint8_t *put32(uint8_t *p, uint32_t v)
{
    p = put16(p, (uint16_t)(v & 0xffffU));
    return put16(p, (uint16_t)(v >> 16));
}

static uint8_t handle_ping(uint8_t *out)
{
    return fail(out, PC_STATUS_OK);
}

static uint8_t handle_hello(const uint8_t *req, uint8_t *out)
{
    if (req[0] != 1U) {
        return fail(out, PC_STATUS_VERSION_UNSUPPORTED);
    }
    uint8_t *p = out;
    *p++ = PC_STATUS_OK;
    *p++ = 'O';
    *p++ = 'L';
    *p++ = 'C';
    *p++ = 'R';
    *p++ = 1U;  /* protocol_major */
    *p++ = (uint8_t)OPENLCR_VERSION_MAJOR;
    *p++ = (uint8_t)OPENLCR_VERSION_MINOR;
    *p++ = (uint8_t)OPENLCR_VERSION_PATCH;
    *p++ = PC_MAX_PAYLOAD;
    p = put32(p, CAPABILITIES_V1);
    p = put16(p, ENGINE_LAYOUT_V1);
    p = put16(p, (uint16_t)sizeof(measure_state_t));
    return (uint8_t)(p - out);
}

static uint8_t handle_status_get(uint8_t *out)
{
    uint8_t fn = pc_link_app_get_function();
    uint8_t flags = 0x01U; /* pc_mode */
    if (g_result_len != 0U) {
        flags |= 0x04U;
    }
    if (manual_hold_active()) {
        flags |= 0x08U;
    }
    if (g_cal_valid) {
        flags |= 0x20U;
    }
    if (fn == PC_FUNCTION_IR && ir_capture_active()) {
        flags |= 0x40U;
    }
    out[0] = PC_STATUS_OK;
    out[1] = 0U; /* app_state: PC mode services synchronous, observable idle */
    out[2] = fn;
    out[3] = flags;
    (void)put32(&out[4], board_tick_5ms() * 5UL);
    return 8U;
}

static uint8_t handle_diag_get(uint8_t *out)
{
    uint16_t scaled = adc_average_scaled(LCR_ADC_CH_BATTERY, 12U, 10U);
    uint32_t battery_mv = (uint32_t)scaled * 2UL;
    uint8_t flags = 0U;
    if (g_cal_valid) {
        flags |= 0x01U;
    }
    if (calibration_timing_nonzero()) {
        flags |= 0x02U;
    }
    /* Low-battery supervision is disabled while connected in PC Mode. */
    if (input_ir_switch_high()) {
        flags |= 0x08U;
    }
    uint8_t *p = out;
    *p++ = PC_STATUS_OK;
    p = put16(p, (uint16_t)((battery_mv > 0xffffUL) ? 0xffffUL : battery_mv));
    p = put16(p, adc_get_scale());
    *p++ = g_cal_payload[6];
    *p++ = g_cal_payload[7];
    *p++ = g_cal_payload[8];
    *p++ = 0U; /* low_seconds: inactive in PC Mode */
    *p++ = flags;
    return (uint8_t)(p - out);
}

static uint8_t handle_cal_get(uint8_t *out)
{
    uint8_t flags = 0U;
    if (g_cal_valid) {
        flags |= 0x01U;
    }
    if (calibration_timing_nonzero()) {
        flags |= 0x02U;
    }
    out[0] = PC_STATUS_OK;
    out[1] = flags;
    (void)put_bytes(&out[2], g_cal_payload, 16U);
    return 18U;
}

static uint8_t handle_settings_get(uint8_t *out)
{
    out[0] = PC_STATUS_OK;
    if (!settings_serialize(&out[1])) {
        return fail(out, PC_STATUS_INTERNAL);
    }
    return (uint8_t)(1U + SETTINGS_PAYLOAD_SIZE);
}

static uint8_t handle_settings_set(const uint8_t *req, uint8_t *out)
{
    if (!settings_deserialize(req)) {
        return fail(out, PC_STATUS_BAD_ARG);
    }
    uint8_t stored = storage_save_all() ? 1U : 0U;
    out[0] = PC_STATUS_OK;
    out[1] = stored;
    if (!settings_serialize(&out[2])) {
        return fail(out, PC_STATUS_INTERNAL);
    }
    return (uint8_t)(2U + SETTINGS_PAYLOAD_SIZE);
}

static uint8_t handle_function_start(const uint8_t *req, uint8_t *out)
{
    uint8_t fn = req[0];
    if (fn < PC_FUNCTION_COMPONENT || fn > PC_FUNCTION_IR) {
        return fail(out, PC_STATUS_BAD_ARG);
    }
    if (fn == PC_FUNCTION_COMPONENT || fn == PC_FUNCTION_ZENER) {
        g_result_len = 0U;
    }
    out[0] = pc_link_app_function_start(fn);
    return 1U;
}

static uint8_t handle_function_stop(uint8_t *out)
{
    out[0] = pc_link_app_function_stop();
    return 1U;
}

static uint8_t handle_result_get(uint8_t *out)
{
    if (g_result_len == 0U) {
        return fail(out, PC_STATUS_NO_DATA);
    }
    (void)put_bytes(out, g_result, g_result_len);
    return g_result_len;
}

static uint8_t handle_manual_get(uint8_t *out)
{
    uint8_t fn = pc_link_app_get_function();
    if (fn < PC_FUNCTION_CONTINUITY || fn > PC_FUNCTION_DHT) {
        return fail(out, PC_STATUS_BAD_STATE);
    }
    uint8_t *p = out;
    *p++ = PC_STATUS_OK;
    *p++ = fn;
    uint8_t n = manual_pc_payload(fn, p);
    if (n == 0U) {
        return fail(out, PC_STATUS_BAD_STATE);
    }
    return (uint8_t)(2U + n);
}

static uint8_t handle_manual_hold(const uint8_t *req, uint8_t *out)
{
    uint8_t fn = pc_link_app_get_function();
    if (fn < PC_FUNCTION_CONTINUITY || fn > PC_FUNCTION_DHT) {
        return fail(out, PC_STATUS_BAD_STATE);
    }
    if (req[0] > 1U) {
        return fail(out, PC_STATUS_BAD_ARG);
    }
    if (!manual_pc_set_hold(req[0])) {
        return fail(out, PC_STATUS_BAD_STATE);
    }
    return fail(out, PC_STATUS_OK);
}

static uint8_t handle_ir_get(uint8_t *out)
{
    if (pc_link_app_get_function() != PC_FUNCTION_IR) {
        return fail(out, PC_STATUS_BAD_STATE);
    }
    ir_info_t info;
    ir_get_info(&info);
    ir_decoded_t last;
    for (uint8_t i = 0U; i < (uint8_t)sizeof(last); ++i) {
        ((uint8_t *)&last)[i] = 0U;
    }
    bool have = ir_get_last(&last);
    uint8_t flags = 0U;
    if (have) {
        flags |= 0x01U;
    }
    if (ir_capture_active()) {
        flags |= 0x02U;
    }
    if (info.have != 0U) {
        flags |= 0x04U;
    }
    uint8_t *p = out;
    *p++ = PC_STATUS_OK;
    *p++ = flags;
    /* ir_decoded_t is already in the documented little-endian wire order. */
    p = put_bytes(p, &last, (uint8_t)sizeof(last));
    p = put32(p, info.frames);
    p = put32(p, info.errors);
    return (uint8_t)(p - out);
}

static uint8_t handle_ir_history(uint8_t *out)
{
    if (pc_link_app_get_function() != PC_FUNCTION_IR) {
        return fail(out, PC_STATUS_BAD_STATE);
    }
    ir_history_t history;
    ir_get_history(&history);
    out[0] = PC_STATUS_OK;
    out[1] = history.count;
    (void)put_bytes(&out[2], history.entries,
                    (uint8_t)sizeof(history.entries));
    return 27U;
}

static uint8_t handle_ir_reset(uint8_t *out)
{
    if (pc_link_app_get_function() != PC_FUNCTION_IR) {
        return fail(out, PC_STATUS_BAD_STATE);
    }
    ir_reset_info();
    ir_arm();
    return fail(out, PC_STATUS_OK);
}

static uint8_t handle_read_chunk(const uint8_t *req, uint8_t *out)
{
    uint8_t region = req[0];
    uint16_t offset = (uint16_t)(req[1] | ((uint16_t)req[2] << 8));
    uint8_t req_len = req[3];
    if (req_len < 1U || req_len > 56U) {
        return fail(out, PC_STATUS_BAD_ARG);
    }
    if (region != REGION_ENGINE_RAW || offset >= sizeof(measure_state_t)) {
        return fail(out, PC_STATUS_BAD_ARG);
    }
    uint16_t remaining = (uint16_t)(sizeof(measure_state_t) - offset);
    uint8_t actual = (req_len < remaining) ? req_len : (uint8_t)remaining;
    uint8_t *p = out;
    *p++ = PC_STATUS_OK;
    *p++ = REGION_ENGINE_RAW;
    p = put16(p, offset);
    p = put16(p, (uint16_t)sizeof(measure_state_t));
    *p++ = actual;
    p = put_bytes(p, &((const uint8_t *)&g_measure)[offset], actual);
    return (uint8_t)(p - out);
}

static const uint8_t kReqLens[0x41] = {
    [0x00] = 1U, [0x01] = 2U, [0x02] = 1U, [0x03] = 1U,
    [0x04] = 1U, [0x05] = 1U, [0x06] = 1U, [0x07] = 9U,
    [0x10] = 2U, [0x11] = 1U, [0x12] = 1U,
    [0x20] = 1U, [0x21] = 2U,
    [0x28] = 1U, [0x29] = 1U, [0x2A] = 1U,
    [0x40] = 5U,
};

static uint8_t handle_request(uint8_t cmd, const uint8_t *req, uint8_t *out)
{
    switch (cmd) {
    case CMD_PING: return handle_ping(out);
    case CMD_HELLO: return handle_hello(req, out);
    case CMD_STATUS_GET: return handle_status_get(out);
    case CMD_SESSION_END:
        out[0] = PC_STATUS_OK;
        g_session_end = 1U;
        return 1U;
    case CMD_DIAG_GET: return handle_diag_get(out);
    case CMD_CAL_GET: return handle_cal_get(out);
    case CMD_SETTINGS_GET: return handle_settings_get(out);
    case CMD_SETTINGS_SET: return handle_settings_set(req, out);
    case CMD_FUNCTION_START: return handle_function_start(req, out);
    case CMD_FUNCTION_STOP: return handle_function_stop(out);
    case CMD_RESULT_GET: return handle_result_get(out);
    case CMD_MANUAL_GET: return handle_manual_get(out);
    case CMD_MANUAL_HOLD: return handle_manual_hold(req, out);
    case CMD_IR_GET: return handle_ir_get(out);
    case CMD_IR_HISTORY_GET: return handle_ir_history(out);
    case CMD_IR_RESET: return handle_ir_reset(out);
    case CMD_READ_CHUNK: return handle_read_chunk(req, out);
    default:
        return fail(out, PC_STATUS_UNSUPPORTED_CMD);
    }
}

void pc_link_begin(void)
{
    g_session_end = 0U;
    g_parser.count = 0U;
    g_parser.consumed = 0U;
}

void pc_link_end(void)
{
    g_parser.count = 0U;
    g_parser.consumed = 0U;
}

uint8_t pc_link_service(void)
{
    for (uint16_t i = 0U; i < 128U; ++i) {
        int16_t c = lcr_uart_getc();
        if (c < 0) {
            return 0U;
        }
        uint8_t seq = 0U, cmd = 0U, plen = 0U;
        const uint8_t *payload = 0;
        if (!pc_parser_feed(&g_parser, (uint8_t)c, &seq, &cmd,
                            &payload, &plen)) {
            continue;
        }
        g_tx[0] = 0xA5U;
        g_tx[1] = 0x5AU;
        g_tx[3] = seq;
        g_tx[4] = (uint8_t)(0x80U | cmd);
        uint8_t rlen;
        if (cmd > 0x40U || kReqLens[cmd] == 0U) {
            g_tx[5] = PC_STATUS_UNSUPPORTED_CMD;
            rlen = 1U;
        } else if (plen != (uint8_t)(kReqLens[cmd] - 1U)) {
            g_tx[5] = PC_STATUS_BAD_PAYLOAD;
            rlen = 1U;
        } else {
            rlen = handle_request(cmd, payload, &g_tx[5]);
        }
        g_tx[2] = rlen;
        g_tx[5U + rlen] = crc8_bytes(&g_tx[2], (uint8_t)(3U + rlen));
        uint8_t n = (uint8_t)(6U + rlen);
        for (uint8_t j = 0U; j < n; ++j) {
            lcr_uart_putc((char)g_tx[j]);
        }
        if (g_session_end != 0U) {
            return 1U;
        }
    }
    return 0U;
}

static uint8_t map_dispatch(dispatch_kind_t kind)
{
    switch (kind) {
    case DISPATCH_INDUCTOR: return 0x01U;
    case DISPATCH_RESISTANCE: return 0x02U;
    case DISPATCH_DUAL_RESISTANCE: return 0x03U;
    case DISPATCH_DIODE: return 0x04U;
    case DISPATCH_DUAL_DIODE: return 0x05U;
    case DISPATCH_NPN: return 0x06U;
    case DISPATCH_PNP: return 0x07U;
    case DISPATCH_JFET_N: return 0x08U;
    case DISPATCH_JFET_P: return 0x09U;
    case DISPATCH_MOSFET_N: return 0x0AU;
    case DISPATCH_MOSFET_P: return 0x0BU;
    case DISPATCH_IGBT_N: return 0x0CU;
    case DISPATCH_IGBT_P: return 0x0DU;
    case DISPATCH_SCR: return 0x0EU;
    case DISPATCH_TRIAC: return 0x0FU;
    case DISPATCH_CAPACITOR: return 0x10U;
    case DISPATCH_ZENER: return 0x11U;
    case DISPATCH_UNKNOWN:
    case DISPATCH_MEASURING:
    default:
        return 0x00U;
    }
}

/* Field descriptors for direct g_measure compact-result serialization:
 * offset (u8) and byte length (u8) pairs, terminated by a zero offset.
 * Little-endian ARM fields are copied verbatim; shorter widths crop a
 * wider source field to its low bytes. */
#define MO(f) ((uint8_t)__builtin_offsetof(measure_state_t, f))
static const uint8_t kSpecs[] = {
    /* INDUCTOR: rl_value[0], ind_value, rl_flag[0], role0, role1 */
    MO(rl_value), 4, MO(ind_value), 4, MO(rl_flag), 1,
        MO(rl_role_r0), 1, MO(rl_role_r1), 1, 0,
    /* RESISTANCE */
    MO(rl_value), 4, MO(rl_flag), 1, MO(rl_role_r0), 1,
        MO(rl_role_r1), 1, 0,
    /* DIODE */
    MO(diode_role8), 1, MO(diode_role9), 1, MO(diode_value), 2,
        MO(dispatch_arg0), 2, MO(dispatch_arg1), 2, 0,
    /* NPN */
    MO(roles754), 3, MO(res754), 4, MO(res754) + 8, 4,
        MO(res754) + 4, 4, 0,
    /* PNP */
    MO(roles770), 3, MO(res770), 4, MO(res770) + 8, 4,
        MO(res770) + 4, 4, 0,
    /* JFET_N */
    MO(roles754), 3, MO(res754) + 8, 4, MO(res754) + 20, 4,
        MO(res754) + 12, 4, MO(res754) + 4, 4, 0,
    /* JFET_P */
    MO(roles770), 3, MO(res770) + 8, 4, MO(res770) + 20, 4,
        MO(res770) + 12, 4, MO(res770) + 4, 4, 0,
    /* MOSFET_N */
    MO(roles754), 3, MO(res754) + 20, 4, MO(cg_value), 2,
        MO(res754) + 4, 2, MO(diode_value), 2, 0,
    /* MOSFET_P */
    MO(roles770), 3, MO(res770) + 20, 4, MO(cg_value), 2,
        MO(res770) + 4, 2, MO(diode_value), 2, 0,
    /* IGBT_N */
    MO(roles754), 3, MO(res754) + 20, 4, MO(cg_value), 2,
        MO(diode_value), 2, 0,
    /* IGBT_P */
    MO(roles770), 3, MO(res770) + 20, 4, MO(cg_value), 2,
        MO(diode_value), 2, 0,
    /* SCR / TRIAC */
    MO(roles754), 3, MO(res754) + 4, 2, 0,
    /* CAPACITOR (loss appended separately) */
    MO(timing_role_r0), 1, MO(timing_role_r1), 1, MO(cg_value), 4,
        MO(timing_exponent), 1, MO(esr_centiohm), 2, 0,
    /* ZENER */
    MO(zener_value), 2, MO(zener_flags), 1, 0,
};
#undef MO

static const uint8_t kSpecOffsets[19] = {
    0, 0, 1, 12, 0, 21, 0, 32, 41, 50, 61, 72, 83, 94, 103, 112, 112, 117, 128
};

static uint8_t *put_measure_fields(uint8_t *p, const uint8_t *spec)
{
    while (spec[0] != 0U) {
        p = put_bytes(p, &((const uint8_t *)&g_measure)[spec[0]], spec[1]);
        spec += 2;
    }
    return p;
}

void pc_link_latch_result(void)
{
    ++g_result_seq;
    uint8_t *p = g_result;
    *p++ = PC_STATUS_OK;
    p = put32(p, g_result_seq);
    dispatch_kind_t kind = (dispatch_kind_t)g_measure.dispatch_kind;
    *p++ = map_dispatch(kind);
    if (kind == DISPATCH_DUAL_RESISTANCE) {
        *p++ = 3U;
        for (uint8_t i = 0U; i < 3U; ++i) {
            *p++ = g_measure.rl_role_r0[i];
            *p++ = g_measure.rl_role_r1[i];
            *p++ = g_measure.rl_flag[i];
            p = put32(p, g_measure.rl_value[i]);
        }
    } else if (kind == DISPATCH_DUAL_DIODE) {
        uint8_t *count_pos = p++;
        uint8_t count = 0U;
        uint8_t emitted = 0U;
        for (uint8_t i = 0U; i < 3U; ++i) {
            if (g_measure.diode_value[i] == 0U) {
                continue;
            }
            ++count;
            if (emitted < 2U) {
                *p++ = (uint8_t)g_measure.diode_role8[i];
                *p++ = (uint8_t)g_measure.diode_role9[i];
                p = put16(p, g_measure.diode_value[i]);
                ++emitted;
            }
        }
        while (emitted < 2U) {
            *p++ = 0U;
            *p++ = 0U;
            p = put16(p, 0U);
            ++emitted;
        }
        *count_pos = count;
    } else if ((uint8_t)kind < (uint8_t)(sizeof(kSpecOffsets))) {
        uint8_t offset = kSpecOffsets[(uint8_t)kind];
        if (offset != 0U) {
            p = put_measure_fields(p, &kSpecs[offset - 1U]);
            if (kind == DISPATCH_CAPACITOR) {
                uint8_t loss = g_measure.loss_percent;
                if (loss > 250U) {
                    loss = 250U;
                }
                *p++ = loss;
            }
        }
    }
    g_result_len = (uint8_t)(p - g_result);
}

#endif /* OPENLCR_FEATURE_PC_LINK */
