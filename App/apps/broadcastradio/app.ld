/* Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
 * Derived in part from Armel F4HWN's paged overlay link scripts.
 *
 * Broadcast Radio paged overlay: a resident root (shared Si4732 driver, BK1080
 * wrappers, display and key loop) plus the FM and AM leaves swapped into the
 * window. Leaf .data/.bss stay in the root region so leaf state persists. */
APP_VMA       = DEFINED(APP_VMA) ? APP_VMA : 0x20000280;
APP_LENGTH    = 0x1000;
LEAF_WIN_SIZE = DEFINED(LEAF_WIN_SIZE) ? LEAF_WIN_SIZE : 0xA00;
LEAF_WIN_VMA  = APP_VMA + APP_LENGTH - LEAF_WIN_SIZE;

ENTRY(app_main)

MEMORY { APP (rwx) : ORIGIN = APP_VMA, LENGTH = APP_LENGTH }

SECTIONS {
    .app APP_VMA : {
        KEEP(*(.text.entry))
        EXCLUDE_FILE(*leaf*.o) *(.text .text.*)
        EXCLUDE_FILE(*leaf*.o) *(.rodata .rodata.*)
        . = ALIGN(4);
        *(.data .data.*)
        . = ALIGN(4);
        *(.bss .bss.* COMMON)
        . = ALIGN(4);
    } > APP

    __app_end = .;
    ASSERT(__app_end <= LEAF_WIN_VMA, "Broadcast Radio root overlaps the leaf window")
    ASSERT(LEAF_WIN_SIZE % 4 == 0, "LEAF_WIN_SIZE must be a multiple of 4")

    OVERLAY LEAF_WIN_VMA : NOCROSSREFS {
        .leaf0 { *leaf0.o(.text .text.* .rodata .rodata.*) }
        .leaf1 { *leaf1.o(.text .text.* .rodata .rodata.*) }
        .leaf2 { *leaf2.o(.text .text.* .rodata .rodata.*) }
        .leaf3 { *leaf3.o(.text .text.* .rodata .rodata.*) }
    } > APP

    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.eh_frame*) *(.comment) *(.note.*) }
}
