ENTRY(rta7_hook_entry)
SECTIONS {
    . = 0x10230c00;
    .text : {
        *(.text.entry)
        *(.text*)
        *(.rodata*)
    }
    /DISCARD/ : { *(.ARM.exidx*) *(.comment*) *(.note*) }
}
