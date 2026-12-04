/*
 * Linker script for the ARM MPS2 board with the AN385 image (Cortex-M3),
 * as emulated by QEMU (-machine mps2-an385).
 *
 * "FLASH" is really SSRAM1, which QEMU loads the image into. It's treated as
 * read-only so the layout matches a real chip.
 */

ENTRY(Reset_Handler)

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x00000000, LENGTH = 4M
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 4M
}

/* Main stack, growing down from the top of RAM. */
_min_stack_size = 0x2000;   /* 8 KiB */

SECTIONS
{
    /* Must be at address 0. KEEP() because nothing references it. */
    .isr_vector ORIGIN(FLASH) :
    {
        KEEP(*(.isr_vector))
    } > FLASH

    .text :
    {
        . = ALIGN(4);
        *(.text*)
        *(.rodata*)
        . = ALIGN(4);
    } > FLASH

    /* Unwind tables, only used by libgcc. */
    .ARM.exidx :
    {
        __exidx_start = .;
        *(.ARM.exidx* .gnu.linkonce.armexidx.*)
        __exidx_end = .;
    } > FLASH

    /* Runs from RAM, stored in flash. Reset_Handler copies it over at boot. */
    _sidata = LOADADDR(.data);

    .data :
    {
        . = ALIGN(4);
        _sdata = .;
        *(.data*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT > FLASH

    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        _sbss = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > RAM

    /* Outside .bss, so it survives a reset (see reset.c). */
    .noinit (NOLOAD) :
    {
        . = ALIGN(4);
        *(.noinit*)
        . = ALIGN(4);
    } > RAM

    /* Reserve stack space so the link fails if RAM is too small. */
    ._stack (NOLOAD) :
    {
        . = ALIGN(8);
        . = . + _min_stack_size;
        . = ALIGN(8);
    } > RAM

    /* Initial SP at the top of RAM, 8-byte aligned for the AAPCS. */
    _estack = ORIGIN(RAM) + LENGTH(RAM);

    /DISCARD/ :
    {
        *(.ARM.attributes)
    }
}
