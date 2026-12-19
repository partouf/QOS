/*
 * QKernel layout (linked by compile.sh)
 *
 * Loaded by stage 2 as a flat binary (objcopy -O binary) to 0x100000 and
 * run there: everything runs where it is loaded.
 *
 * Three segments, each starting on a new 4KB page, so that paging can
 * give every page the permissions of the one segment it belongs to:
 *   code      .text           read + execute
 *   rodata    .rodata         read only
 *   data      .data + .bss    read + write
 * The gaps up to the next page boundary are padding in the file. .bss
 * takes no bytes in the file; the entry code in qkernel.asm clears it.
 *
 * Symbols for the kernel (qos/kernel/kernel_layout.h): __text_start/__text_end,
 * __rodata_start/__rodata_end, __data_start, __bss_start/__bss_end.
 */
/* elf32-i386, or elf64-x86-64 for the 64-bit image: from ld -m (build_lib.sh) */
ENTRY(_start)

PHDRS
{
	code   PT_LOAD FLAGS(5);	/* R X */
	rodata PT_LOAD FLAGS(4);	/* R   */
	data   PT_LOAD FLAGS(6);	/* R W */
}

SECTIONS
{
	. = 0x100000;
	__text_start = .;
	.text : {
		KEEP(*(.entry))		/* must be first: stage 2 jumps to 0x100000 */
		*(.text .text.*)
	} :code
	__text_end = .;

	. = ALIGN(4096);
	__rodata_start = .;
	.rodata : { *(.rodata .rodata.*) } :rodata
	__rodata_end = .;

	. = ALIGN(4096);
	__data_start = .;
	.data : { *(.data .data.*) } :data

	.bss (NOLOAD) : {
		__bss_start = .;
		*(.bss .bss.* COMMON)
		__bss_end = .;
	} :data
	ASSERT(__bss_end <= 0x200000, "QKernel ends above 2MB, where stage 2 loads the boot files (FILES_ADDRESS)")

	/*
	 * Global constructors would end up here, but nothing runs them: a
	 * global object that isn't constant-initialised stays zero. Make such
	 * objects constexpr-constructible (e.g. give every member an
	 * initialiser) instead.
	 */
	.init_array : {
		__init_array_start = .;
		KEEP(*(.init_array .init_array.* .ctors .ctors.*))	/* or --gc-sections drops them silently */
		__init_array_end = .;
	}
	ASSERT(__init_array_end == __init_array_start,
		"global constructors are not supported: make the object constant-initialised")

	/DISCARD/ : { *(.note.*) *(.comment) *(.eh_frame) }
}
