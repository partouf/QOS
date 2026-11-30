/*
 * QCore stage 2 layout (linked by compile.sh)
 *
 * The flat binary made from this (objcopy -O binary) holds .text, .rodata
 * and .data back to back, starting at 0x0A00 where stage 1 jumps to it.
 * .rodata and .data run at their own addresses from 0x2000 on: the entry
 * code in corestg2.asm copies them there from their load addresses, and
 * clears .bss at 0x3000, using the symbols defined below.
 *
 * .rodata + .data come from the image, which compile.sh limits to 2048
 * bytes, so they always end before .bss at 0x3000.
 */
OUTPUT_FORMAT(elf32-i386)
OUTPUT_ARCH(i386)
ENTRY(_start)

SECTIONS
{
	. = 0x0A00;
	.text : {
		KEEP(*(.entry))		/* must be first: stage 1 jumps to 0x0A00 */
		*(.text .text.*)
	}

	/*
	 * Explicit load addresses: without AT(), ld picks and aligns the
	 * load address of .data itself, which left a gap after .rodata.
	 */
	.rodata 0x2000 : AT(LOADADDR(.text) + SIZEOF(.text)) {
		*(.rodata .rodata.*)
	}
	.data : AT(LOADADDR(.rodata) + SIZEOF(.rodata)) {
		*(.data .data.*)
	}

	__rodata_start = ADDR(.rodata);
	__rodata_load  = LOADADDR(.rodata);
	__rodata_size  = SIZEOF(.rodata);
	__data_start   = ADDR(.data);
	__data_load    = LOADADDR(.data);
	__data_size    = SIZEOF(.data);

	.bss 0x3000 (NOLOAD) : {
		__bss_start = .;
		*(.bss .bss.* COMMON)
		__bss_end = .;
	}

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
