/*
 * QKernel layout (linked by compile.sh)
 *
 * Loaded by stage 2 as a flat binary (objcopy -O binary) to 0x100000 and
 * run there: .text, .rodata and .data run where they are loaded. .bss
 * follows and takes no bytes in the file; the entry code in qkernel.asm
 * clears it.
 */
OUTPUT_FORMAT(elf32-i386)
OUTPUT_ARCH(i386)
ENTRY(_start)

SECTIONS
{
	. = 0x100000;
	.text : {
		*(.entry)		/* must be first: stage 2 jumps to 0x100000 */
		*(.text .text.*)
	}
	.rodata : { *(.rodata .rodata.*) }
	.data : { *(.data .data.*) }

	.bss (NOLOAD) : {
		__bss_start = .;
		*(.bss .bss.* COMMON)
		__bss_end = .;
	}

	/DISCARD/ : { *(.note.*) *(.comment) *(.eh_frame) }
}
