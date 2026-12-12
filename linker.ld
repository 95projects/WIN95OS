/*
 * Win95OS Kernel Linker Script
 *
 * ELF64 Output. Virtuelle Adressen ab 0xFFFFFFFF80000000.
 * Physische Adressen (LMA) ab 0 — so ist die Datei klein
 * und der Bootloader kopiert ab Offset 0.
 */

ENTRY(_start)
OUTPUT_FORMAT(elf64-x86-64)

SECTIONS {
    . = 0xFFFFFFFF80000000;

    .text ALIGN(4096) : AT(ADDR(.text) - 0xFFFFFFFF80000000) {
        kernel/entry.o(.text)
        *(.text)
        *(.text.*)
    }

    .rodata ALIGN(4096) : AT(ADDR(.rodata) - 0xFFFFFFFF80000000) {
        *(.rodata)
        *(.rodata.*)
    }

    .data ALIGN(4096) : AT(ADDR(.data) - 0xFFFFFFFF80000000) {
        __wmidreg_start = .;
        KEEP(*(.wmidreg))
        __wmidreg_end = .;
        *(.data)
        *(.data.*)
    }

    .bss ALIGN(4096) : AT(ADDR(.bss) - 0xFFFFFFFF80000000) {
        *(COMMON)
        *(.bss)
        *(.bss.*)
    }

    . = ALIGN(4096);
    _kernel_end = .;

    /DISCARD/ : {
        *(.comment)
        *(.note.*)
        *(.eh_frame*)
        *(.got)
        *(.got.plt)
        *(.rela.*)
        *(.dynamic)
        *(.dynsym)
        *(.dynstr)
        *(.gnu.hash)
        *(.plt)
    }
}
