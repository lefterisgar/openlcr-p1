/* Flash persistence for calibration and settings on the final flash page.
 *
 * The application occupies 0x08001800-0x0800FE00 and the last 512-byte page
 * at 0x0800FE00-0x08010000 holds one CRC-8 protected record. The USB update
 * carrier leaves that page erased (0xFF), so a freshly flashed image starts
 * uncalibrated and asks once for open-socket calibration.
 *
 * Record layout at 0x0800FE00 (48 bytes, rest of page left 0xFF):
 *   0x00 u32 magic
 *   0x04 u32 version (4)
 *   0x08 u32 payload length (32)
 *   0x0C 16-byte calibration payload
 *   0x1C 8-byte settings payload
 *   0x24 8 reserved zero bytes
 *   0x2C u8  CRC-8/ATM over bytes 0x00..0x2B
 *   0x2D 3 reserved zero bytes
 *
 * Settings payload at 0x1C:
 *   buzzer_on, auto_off_code, continuity_code, 0, 0, 0, 0, 0
 */
#include "storage.h"

#include "calibration.h"
#include "config.h"
#include "crc.h"
#include "regs.h"
#include "settings.h"

#define FLASH_CTRL_BASE 0x40022000UL
#define FLASH_KEY_REG   REG32(FLASH_CTRL_BASE + 0x04UL)
#define FLASH_SR_REG    REG32(FLASH_CTRL_BASE + 0x0CUL)
#define FLASH_CR_REG    REG32(FLASH_CTRL_BASE + 0x10UL)
#define FLASH_AR_REG    REG32(FLASH_CTRL_BASE + 0x14UL)

#define FLASH_KEY1 0x45670123UL
#define FLASH_KEY2 0xCDEF89ABUL
#define FLASH_SR_CLEAR_FLAGS 0x34UL
#define FLASH_CR_PG   0x0001UL
#define FLASH_CR_PER  0x0002UL
#define FLASH_CR_STRT 0x0040UL
#define FLASH_CR_LOCK 0x0080UL

#define APP_BASE 0x08001800UL
#define PERSIST_PAGE_ADDR STORAGE_PAGE_ADDR
#define PERSIST_PAGE_END  0x08010000UL
#define RECORD_MAGIC STORAGE_RECORD_MAGIC
#define RECORD_VERSION 4UL
#define RECORD_PAYLOAD_LEN 32UL
#define RECORD_SIZE 48UL
#define RECORD_CRC_OFFSET 44UL
#define RECORD_WORDS (RECORD_SIZE / 4UL)
#define CAL_PAYLOAD_OFFSET 12UL
#define SETTINGS_PAYLOAD_OFFSET 28UL

_Static_assert((RECORD_SIZE % 4UL) == 0UL, "persistence record must be word aligned");
_Static_assert(RECORD_CRC_OFFSET == 44UL, "CRC offset must match the record layout");
_Static_assert(PERSIST_PAGE_ADDR >= APP_BASE, "persistence page must follow the application");
_Static_assert(PERSIST_PAGE_ADDR + 0x200UL <= PERSIST_PAGE_END,
               "persistence page must fit in flash");
_Static_assert(RECORD_SIZE <= 0x200UL, "persistence record must fit in one flash page");

static void put_word(uint8_t *out, uint32_t offset, uint32_t word)
{
    out[offset + 0U] = (uint8_t)(word & 0xffUL);
    out[offset + 1U] = (uint8_t)((word >> 8) & 0xffUL);
    out[offset + 2U] = (uint8_t)((word >> 16) & 0xffUL);
    out[offset + 3U] = (uint8_t)((word >> 24) & 0xffUL);
}

static uint32_t load_word(const volatile uint8_t *base, uint32_t offset)
{
    const volatile uint8_t *p = base + offset;
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24)
         | 0UL;
}

static uint8_t flash_status(void)
{
    uint32_t status = FLASH_SR_REG;
    if ((status & 0x01UL) != 0UL) {
        return 1U;
    }
    if ((status & 0x04UL) != 0UL) {
        return 2U;
    }
    if ((status & 0x10UL) != 0UL) {
        return 3U;
    }
    return 4U;
}

static uint8_t flash_wait_ready(uint32_t timeout)
{
    uint8_t status = flash_status();
    while (status == 1U && timeout != 0UL) {
        --timeout;
        status = flash_status();
    }
    return (status == 1U) ? 6U : status;
}

static void flash_clear_flags(void)
{
    FLASH_SR_REG = FLASH_SR_REG | FLASH_SR_CLEAR_FLAGS;
}

static void flash_unlock(void)
{
    FLASH_KEY_REG = FLASH_KEY1;
    FLASH_KEY_REG = FLASH_KEY2;
}

static void flash_lock(void)
{
    FLASH_CR_REG |= FLASH_CR_LOCK;
}

static bool flash_erase_persist_page(void)
{
    flash_clear_flags();
    if (flash_wait_ready(0x000b0000UL) != 4U) {
        return false;
    }
    FLASH_CR_REG |= FLASH_CR_PER;
    FLASH_AR_REG = PERSIST_PAGE_ADDR;
    FLASH_CR_REG |= FLASH_CR_STRT;
    bool ok = (flash_wait_ready(0x000b0000UL) == 4U);
    FLASH_CR_REG = FLASH_CR_REG & 0x3ffdUL;
    return ok;
}

static bool flash_program_word(uint32_t address, uint32_t word)
{
    flash_clear_flags();
    if (flash_wait_ready(0x00002000UL) != 4U) {
        return false;
    }
    FLASH_CR_REG |= FLASH_CR_PG;
    *(volatile uint32_t *)(uintptr_t)address = word;
    bool ok = (flash_wait_ready(0x00002000UL) == 4U);
    FLASH_CR_REG = FLASH_CR_REG & 0x3ffeUL;
    return ok;
}

static bool load_record_bytes(uint8_t out[RECORD_SIZE])
{
    const volatile uint8_t *record =
        (const volatile uint8_t *)(uintptr_t)PERSIST_PAGE_ADDR;
    for (uint32_t i = 0U; i < RECORD_SIZE; ++i) {
        out[i] = record[i];
    }
    const volatile uint8_t *raw = (const volatile uint8_t *)out;
    if (load_word(raw, 0UL) != RECORD_MAGIC
        || load_word(raw, 4UL) != RECORD_VERSION
        || load_word(raw, 8UL) != RECORD_PAYLOAD_LEN) {
        return false;
    }
    if (out[RECORD_CRC_OFFSET]
            != crc8_bytes(out, (uint8_t)RECORD_CRC_OFFSET)
        || out[RECORD_CRC_OFFSET + 1U] != 0U
        || out[RECORD_CRC_OFFSET + 2U] != 0U
        || out[RECORD_CRC_OFFSET + 3U] != 0U) {
        return false;
    }
    return true;
}

bool storage_read_calibration(uint8_t payload[16])
{
    uint8_t raw[RECORD_SIZE];
    if (!load_record_bytes(raw)) {
        return false;
    }
    for (uint32_t i = 0U; i < 16UL; ++i) {
        payload[i] = raw[CAL_PAYLOAD_OFFSET + i];
    }
    return true;
}

bool storage_load_settings(void)
{
    uint8_t raw[RECORD_SIZE];
    if (!load_record_bytes(raw)) {
        return false;
    }
    return settings_deserialize(&raw[SETTINGS_PAYLOAD_OFFSET]);
}

bool storage_erase_page(void)
{
    flash_unlock();
    bool ok = flash_erase_persist_page();
    flash_lock();
    return ok;
}

bool storage_save_all(void)
{
    if (!g_cal_valid) {
        return false;
    }

    uint8_t settings_payload[SETTINGS_PAYLOAD_SIZE];
    if (!settings_serialize(settings_payload)) {
        return false;
    }

    uint8_t raw[RECORD_SIZE];
    for (uint32_t i = 0U; i < RECORD_SIZE; ++i) {
        raw[i] = 0U;
    }
    put_word(raw, 0UL, RECORD_MAGIC);
    put_word(raw, 4UL, RECORD_VERSION);
    put_word(raw, 8UL, RECORD_PAYLOAD_LEN);
    for (uint32_t i = 0U; i < 16UL; ++i) {
        raw[CAL_PAYLOAD_OFFSET + i] = g_cal_payload[i];
    }
    for (uint32_t i = 0U; i < SETTINGS_PAYLOAD_SIZE; ++i) {
        raw[SETTINGS_PAYLOAD_OFFSET + i] = settings_payload[i];
    }
    raw[RECORD_CRC_OFFSET] = crc8_bytes(raw, (uint8_t)RECORD_CRC_OFFSET);

    uint32_t words[RECORD_WORDS];
    for (uint32_t w = 0U; w < RECORD_WORDS; ++w) {
        words[w] = (uint32_t)raw[w * 4UL]
                 | ((uint32_t)raw[w * 4UL + 1UL] << 8)
                 | ((uint32_t)raw[w * 4UL + 2UL] << 16)
                 | ((uint32_t)raw[w * 4UL + 3UL] << 24);
    }

    flash_unlock();
    if (!flash_erase_persist_page()) {
        flash_lock();
        return false;
    }
    bool ok = true;
    for (uint32_t i = 0UL; i < RECORD_WORDS && ok; ++i) {
        ok = flash_program_word(PERSIST_PAGE_ADDR + i * 4UL, words[i]);
    }
    flash_lock();
    if (!ok) {
        return false;
    }

    const volatile uint8_t *check =
        (const volatile uint8_t *)(uintptr_t)PERSIST_PAGE_ADDR;
    for (uint32_t i = 0UL; i < RECORD_WORDS; ++i) {
        if (load_word(check, i * 4UL) != words[i]) {
            return false;
        }
    }
    return true;
}
