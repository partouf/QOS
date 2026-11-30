/*
 * Layout of a user program (linked by compile.sh)
 *
 * QKernel loads the ELF file into a new address space (qos::program::load):
 * every PT_LOAD segment at its address, with the permissions of its flags.
 * Like QKernel, three page-aligned segments, so every page has the
 * permissions of the one segment it belongs to:
 *   code      .text           read + execute
 *   rodata    .rodata         read only
 *   data      .data + .bss    read + write (.bss zeroed by the loader)
 * Programs start at 0x400000, the start of the user range (qos/paging.h).
 */
OUTPUT_FORMAT(elf32-i386)
OUTPUT_ARCH(i386)
ENTRY(_start)

PHDRS
{
	code   PT_LOAD FLAGS(5);	/* R X */
	rodata PT_LOAD FLAGS(4);	/* R   */
	data   PT_LOAD FLAGS(6);	/* R W */
}

SECTIONS
{
	. = 0x400000;
	.text : { *(.text .text.*) } :code

	. = ALIGN(4096);
	.rodata : { *(.rodata .rodata.*) } :rodata

	. = ALIGN(4096);
	.data : { *(.data .data.*) } :data
	.bss : { *(.bss .bss.* COMMON) } :data

	/* nothing runs global constructors (see Src/Root/qkernel.ld) */
	.init_array : {
		__init_array_start = .;
		KEEP(*(.init_array .init_array.* .ctors .ctors.*))
		__init_array_end = .;
	}
	ASSERT(__init_array_end == __init_array_start,
		"global constructors are not supported: make the object constant-initialised")

	/DISCARD/ : { *(.note.*) *(.comment) *(.eh_frame) }
}
