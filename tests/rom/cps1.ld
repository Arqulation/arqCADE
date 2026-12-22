SECTIONS {
	. = 0;
	.text : { *(.vectors) *(.text*) *(.rodata*) *(.data*) }
	. = 0xFF0000;
	.bss (NOLOAD) : { *(.bss*) *(COMMON) }
	/DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
