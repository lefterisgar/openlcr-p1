/* OpenLCR-P1 C firmware linker script.
 * Application starts at 0x08001800 and ends below the persistence page at
 * 0x0800FE00, which is outside the FLASH memory region, so any overflow is a
 * link error. The proven SRAM window ends at 0x200018C8 (downward-growing
 * stack).
 */
OUTPUT_FORMAT("elf32-littlearm")
OUTPUT_ARCH(arm)
ENTRY(reset_handler)

MEMORY
{
    FLASH (rx) : ORIGIN = 0x08001800, LENGTH = 0x0000E600
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 0x000018C8
}

SECTIONS
{
    .vectors : ALIGN(4)
    {
        KEEP(*(.vectors))
    } > FLASH

    .text : ALIGN(4)
    {
        *(.text*)
        *(.rodata*)
        *(.glue_7)
        *(.glue_7t)
        *(.v4_bx)
    } > FLASH

    .data : ALIGN(4)
    {
        __data_start = .;
        *(.data*)
        __data_end = .;
    } > RAM AT > FLASH
    /* .data is always empty (asserted below), so nothing is copied from here.
     * This keeps images byte-identical to LLD's former raw binary output. */
    __data_load = __data_start;
    /* The raw binary image built by tools/builder.py cannot represent a separate
     * RAM VMA .data segment; all writable statics must be zero-initialized
     * (they live in .bss and are cleared by startup). */
    ASSERT(__data_end == __data_start,
           "initialized .data is not supported; use zero-initialized .bss")

    .bss (NOLOAD) : ALIGN(4)
    {
        __bss_start = .;
        *(.bss*)
        *(COMMON)
        __bss_end = .;
    } > RAM

    ASSERT(__bss_end <= 0x200018C8, "SRAM exceeds proven MSP top")

    /DISCARD/ :
    {
        *(.ARM.exidx*)
        *(.ARM.extab*)
        *(.comment*)
        *(.note*)
    }
}
