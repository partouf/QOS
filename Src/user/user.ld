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
 * Programs start at 0x400000, the start of the user range (qos/kernel/paging.h).
 *
 * Calls to module exports (linked against a module's import library,
 * compile.sh) go through the PLT (in .text) and a GOT slot with an
 * R_386_JUMP_SLOT relocation. The loader writes the symbol's trampoline
 * address into each slot before it makes the read-only segments
 * read-only, so the GOT and everything the loader reads (.dynamic,
 * .dynsym, .dynstr, .rel.*) live in the rodata segment: once the program
 * runs, it can't redirect its own calls. PT_DYNAMIC points the loader at
 * .dynamic.
 */
OUTPUT_FORMAT(elf32-i386)
OUTPUT_ARCH(i386)
ENTRY(_start)

PHDRS
{
	code   PT_LOAD FLAGS(5);	/* R X */
	rodata PT_LOAD FLAGS(4);	/* R   */
	data   PT_LOAD FLAGS(6);	/* R W */
	dynamic PT_DYNAMIC;
}

SECTIONS
{
	. = 0x400000;
	.text : { *(.text .text.*) } :code

	. = ALIGN(4096);
	.rodata : { *(.rodata .rodata.*) } :rodata
	.dynsym : { *(.dynsym) } :rodata
	.dynstr : { *(.dynstr) } :rodata
	.hash : { *(.hash) } :rodata
	.rel.dyn : { *(.rel.dyn .rel.plt) } :rodata
	.dynamic : { *(.dynamic) } :rodata :dynamic
	.got : { *(.got) *(.got.plt) } :rodata

	/* Global constructors, run by _start (Src/user/runtime/crt0.cpp) in
	   this order; read-only, nothing writes them. Sorted by priority
	   (__attribute__((init_priority(N))), .init_array.N), then the rest. */
	.preinit_array : {
		__preinit_array_start = .;
		KEEP(*(.preinit_array))
		__preinit_array_end = .;
	} :rodata
	.init_array : {
		__init_array_start = .;
		KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
		KEEP(*(.init_array))
		__init_array_end = .;
	} :rodata
	/* Global destructors and the like (__attribute__((destructor))), run
	   back to front by the C library's exit (picolibc's __libc_fini_array).
	   Last, so first: picolibc's runner of the atexit handlers and the
	   destructors of static objects (.fini_array_onexit). */
	.fini_array : {
		__fini_array_start = .;
		KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*)))
		KEEP(*(.fini_array))
		KEEP(*(.fini_array_onexit))
		__fini_array_end = .;
	} :rodata

	. = ALIGN(4096);
	.data : { *(.data .data.*) } :data
	.bss : { *(.bss .bss.* COMMON) } :data

	/* .ctors is the old form (run back to front); g++ doesn't use it */
	.ctors : {
		__ctors_start = .;
		KEEP(*(.ctors .ctors.*))
		__ctors_end = .;
	}
	ASSERT(__ctors_end == __ctors_start, ".ctors isn't supported, only .init_array")

	/DISCARD/ : { *(.note.*) *(.comment) *(.eh_frame) }
}
