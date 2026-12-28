/* Bit-banged DHT11/DHT22 and Dallas 1-Wire readers on socket pins 1/2/3.
 *
 * Each socket role has two drive pins and one sense pin:
 *   role 0 (pin 1): drive A PA4,  drive B PA5,  sense PA1
 *   role 1 (pin 2): drive A PA7,  drive B PB1,  sense PA3
 *   role 2 (pin 3): drive A PB2,  drive B PB10, sense PA6
 * The pinout is selected at runtime because 3-pin DHT and 1-Wire modules use
 * different VDD/DATA/GND orders; manual.c autodetects it across the six
 * permutations. Dallas 1-Wire shares the same frontend and SysTick helpers.
 */
#include "dht.h"
#include "onewire.h"

#include "board.h"
#include "probe.h"
#include "regs.h"

static const uint32_t kSenseMask[3] = {1UL << 1, 1UL << 3, 1UL << 6};

static const dht_pinout_t kCandidates[DHT_PINOUT_CANDIDATES] = {
    {0U, 1U, 2U}, /* pin1 VDD, pin2 DATA, pin3 GND */
    {1U, 2U, 0U}, /* pin1 GND, pin2 VDD,  pin3 DATA */
    {2U, 1U, 0U}, /* pin1 GND, pin2 DATA, pin3 VDD */
    {0U, 2U, 1U}, /* pin1 VDD, pin2 GND,  pin3 DATA */
    {1U, 0U, 2U}, /* pin1 DATA, pin2 VDD, pin3 GND */
    {2U, 0U, 1U}  /* pin1 DATA, pin2 GND, pin3 VDD */
};

static uint8_t g_vdd_role;
static uint8_t g_data_role;
static uint8_t g_gnd_role;
static uint8_t g_active;

static bool data_high(void)
{
    return (GPIOA_IDR & kSenseMask[g_data_role]) != 0UL;
}

static void data_drive_low(void)
{
    probe_drive(kProbeDriveA[g_data_role], false);
    probe_drive(kProbeDriveB[g_data_role], false);
    probe_drive(kProbeSense[g_data_role], false);
}

static void data_release(void)
{
    probe_configure_input_float(kProbeSense[g_data_role]);
    probe_configure_input_pullup(kProbeDriveA[g_data_role]);
    probe_configure_input_pullup(kProbeDriveB[g_data_role]);
}

/* Free-running SysTick at HCLK/8 (48 MHz / 8 = 6 MHz -> 6 ticks/us).  Only
 * used during one DHT read; lcr_delay_ms/lcd reconfigure SysTick as needed. */
static void dht_timer_start(void)
{
    SYSTICK_CTRL = 0;
    SYSTICK_LOAD = 0x00ffffffUL;
    SYSTICK_VAL = 0;
    (void)SYSTICK_CTRL;
    SYSTICK_CTRL = 1; /* ENABLE, CLKSOURCE=0 (external HCLK/8) */
}

static uint32_t dht_ticks(void)
{
    return (0x00ffffffUL - (SYSTICK_VAL & 0x00ffffffUL)) & 0x00ffffffUL;
}

static uint32_t dht_elapsed(uint32_t start)
{
    return (dht_ticks() - start) & 0x00ffffffUL;
}

/* Wait while the line equals `level`; success when it changes. */
static bool wait_while(bool level, uint32_t timeout_us)
{
    uint32_t start = dht_ticks();
    uint32_t limit = timeout_us * 6UL;
    while (data_high() == level) {
        if (dht_elapsed(start) > limit) {
            return false;
        }
    }
    return true;
}

bool dht_pinout_candidate(uint8_t index, dht_pinout_t *out)
{
    if (out == 0 || index >= DHT_PINOUT_CANDIDATES) {
        return false;
    }
    *out = kCandidates[index];
    return true;
}

bool dht_power_on(const dht_pinout_t *pinout)
{
    if (pinout == 0 || pinout->vdd > 2U || pinout->data > 2U || pinout->gnd > 2U
        || pinout->vdd == pinout->data || pinout->vdd == pinout->gnd
        || pinout->data == pinout->gnd) {
        return false;
    }
    g_vdd_role = pinout->vdd;
    g_data_role = pinout->data;
    g_gnd_role = pinout->gnd;

    probe_configure(0x1000U); /* start with every probe pin analog */
    /* Drive ALL THREE paths of the VDD and GND roles in parallel.  Each socket
     * role reaches its pin through frontend series resistors; using drive A,
     * drive B and the sense pin together lowers the source/sink impedance so
     * the DHT's mA supply pulse has the best chance of staying in regulation. */
    probe_drive(kProbeDriveA[g_vdd_role], true);
    probe_drive(kProbeDriveB[g_vdd_role], true);
    probe_drive(kProbeSense[g_vdd_role], true);
    probe_drive(kProbeDriveA[g_gnd_role], false);
    probe_drive(kProbeDriveB[g_gnd_role], false);
    probe_drive(kProbeSense[g_gnd_role], false);
    /* Release DATA: keep the ADC sense pin floating (no internal pull-up, so
     * it cannot fight the sensor pulling low through the frontend resistor)
     * and use the two drive pins as weak internal pull-ups instead. */
    data_release();
    g_active = 1U;
    return true;
}

void dht_power_off(void)
{
    /* Return all probe pins to analog to stop sourcing/sinking current. */
    probe_configure(0x1000U);
    g_active = 0U;
}

bool dht_read(uint8_t out[5], dht_status_t *status)
{
    if (out == 0 || status == 0) {
        return false;
    }
    *status = DHT_TIMEOUT;
    for (uint32_t i = 0U; i < 5U; ++i) {
        out[i] = 0U;
    }
    if (g_active == 0U) {
        return false;
    }

    /* Start signal: pull DATA low for >=18 ms using all three frontend paths
     * (strongest sink through the series resistors), then release the sense
     * pin floating and the two drive pins as weak pull-ups, and wait for the
     * 80 us low + 80 us high response. */
    data_drive_low();
    lcr_delay_ms(20U); /* DHT11 requires >=18 ms; DHT22 accepts this */
    data_release();
    dht_timer_start();

    if (!wait_while(true, 300U)) {       /* sensor should pull the line low */
        return false;
    }
    if (!wait_while(false, 200U)) {      /* 80 us low response */
        return false;
    }
    if (!wait_while(true, 200U)) {       /* 80 us high response */
        return false;
    }

    /* DHT bit high pulses are ~26-28 us (0) or ~70 us (1); classify at the
     * nominal ~60 us boundary (360 ticks at 6 MHz). */
    uint8_t bytes[5] = {0U, 0U, 0U, 0U, 0U};
    for (uint32_t i = 0U; i < 40U; ++i) {
        if (!wait_while(false, 200U)) {  /* wait until start of high pulse */
            return false;
        }
        uint32_t t0 = dht_ticks();
        if (!wait_while(true, 200U)) {   /* wait until end of high pulse */
            return false;
        }
        if (dht_elapsed(t0) > 360UL) {
            bytes[i / 8U] |= (uint8_t)(1U << (7U - (i % 8U)));
        }
    }

    for (uint32_t i = 0U; i < 5U; ++i) {
        out[i] = bytes[i];
    }
    if ((uint8_t)(bytes[0] + bytes[1] + bytes[2] + bytes[3]) != bytes[4]) {
        *status = DHT_CHECKSUM;
        return false;
    }
    *status = DHT_OK;
    return true;
}

/* -------------------- Dallas 1-Wire temperature -------------------- */

/* The external SysTick reference runs well below the nominal 6 MHz on this
 * board, while the core clock is 48 MHz.  Drive 1-Wire delays from the core
 * clock so reset/read/write slots stay inside the 1-Wire timing windows. */
static void ow_timer_start(void)
{
    SYSTICK_CTRL = 0;
    SYSTICK_LOAD = 0x00ffffffUL;
    SYSTICK_VAL = 0;
    (void)SYSTICK_CTRL;
    SYSTICK_CTRL = 5; /* ENABLE, CLKSOURCE=1 (core HCLK, 48 ticks/us) */
}

static void ow_delay_us(uint32_t us)
{
    uint32_t start = dht_ticks();
    uint32_t limit = us * 48UL;
    while (dht_elapsed(start) < limit) {
    }
}

/* Fast open-drain DATA access: pre-expanded MODER/PUPDR fields and pin masks
 * for the selected role's drive A/B pins (keep the sense pin as pulled-up
 * input). */
static const uint32_t kOwPullA[3] = {0x504UL, 0x4040UL, 0x1000UL};
static const uint32_t kOwPullB[3] = {0UL, 0x4UL, 0x100010UL};
static const uint32_t kOwOutA[3] = {0x500UL, 0x4000UL, 0UL};
static const uint32_t kOwOutB[3] = {0UL, 0x4UL, 0x100010UL};
static const uint16_t kOwPinA[3] = {0x30U, 0x80U, 0U};
static const uint16_t kOwPinB[3] = {0U, 0x02U, 0x404U};

static void ow_setup_pins(void)
{
    uint8_t role = g_data_role;
    uint16_t pa = kOwPinA[role];
    uint16_t pb = kOwPinB[role];
    uint32_t oa = kOwOutA[role];
    uint32_t ob = kOwOutB[role];
    GPIOA_BSRR = pa;
    GPIOB_BSRR = pb;
    GPIOA_OTYPER |= pa;
    GPIOB_OTYPER |= pb;
    GPIOA_PUPDR = (GPIOA_PUPDR & ~(kOwPullA[role] * 3UL)) | kOwPullA[role];
    GPIOB_PUPDR = (GPIOB_PUPDR & ~(kOwPullB[role] * 3UL)) | kOwPullB[role];
    GPIOA_MODER = (GPIOA_MODER & ~(oa * 3UL)) | oa;
    GPIOB_MODER = (GPIOB_MODER & ~(ob * 3UL)) | ob;
}

static void ow_line_low(void)
{
    uint8_t role = g_data_role;
    GPIOA_BRR = kOwPinA[role];
    GPIOB_BRR = kOwPinB[role];
}

static void ow_line_release(void)
{
    uint8_t role = g_data_role;
    GPIOA_BSRR = kOwPinA[role];
    GPIOB_BSRR = kOwPinB[role];
}

static bool ow_reset(void)
{
    ow_timer_start();
    ow_setup_pins();
    ow_line_low();
    ow_delay_us(480U);
    ow_line_release();
    ow_delay_us(480U);
    return data_high();
}

static bool ow_read_bit(void)
{
    ow_line_low();
    ow_delay_us(2U);
    ow_line_release();
    ow_delay_us(8U);
    bool bit = data_high();
    ow_delay_us(50U);
    return bit;
}

static void ow_write_bit(bool one)
{
    ow_line_low();
    if (one) {
        ow_delay_us(2U);
        ow_line_release();
        ow_delay_us(60U);
    } else {
        ow_delay_us(60U);
        ow_line_release();
        ow_delay_us(10U);
    }
}

static uint8_t ow_read_byte(void)
{
    uint8_t v = 0U;
    for (uint8_t i = 0U; i < 8U; ++i) {
        if (ow_read_bit()) {
            v |= (uint8_t)(1U << i);
        }
    }
    return v;
}

static void ow_write_byte(uint8_t v)
{
    for (uint8_t i = 0U; i < 8U; ++i) {
        ow_write_bit((v & 1U) != 0U);
        v >>= 1;
    }
}

bool onewire_probe(uint8_t rom[OW_ROM_SIZE])
{
    if (!ow_reset()) {
        return false;
    }
    ow_write_byte(0x33U); /* READ ROM (single device) */
    for (uint8_t i = 0U; i < OW_ROM_SIZE; ++i) {
        rom[i] = ow_read_byte();
    }
    return onewire_validate_rom(rom);
}

static bool ow_command(uint8_t cmd)
{
    if (!ow_reset()) {
        return false;
    }
    ow_write_byte(0xCCU); /* SKIP ROM (single device) */
    ow_write_byte(cmd);
    return true;
}

bool onewire_start_convert(void)
{
    return ow_command(0x44U); /* CONVERT T */
}

uint8_t onewire_read_scratchpad(uint8_t out[9])
{
    if (!ow_command(0xBEU)) { /* READ SCRATCHPAD */
        return 1U;
    }
    for (uint8_t i = 0U; i < 9U; ++i) {
        out[i] = ow_read_byte();
    }
    return (onewire_crc8(out, 8U) == out[8]) ? 0U : 2U;
}
