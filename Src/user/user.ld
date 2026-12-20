/*
 * Layout of a user program
 *
 * QKernel loads the ELF file into a new address space (qos::program::load):
 * every PT_LOAD segment at its address, with the permissions of its flags.
 * Like QKernel, three page-aligned segments, so every page has the
 * permissions of the one segment it belongs to:
 *   code      .text           read + execute
 *   rodata    .rodata         read only
 *   data      .data + .bss    read + write (.bss zeroed by the loader)
 * Programs start at 0x400000, the start of the user range in the 32-bit
 * image (qos/kernel/paging.h: 64-bit programs may use from 0x10000), or where -Wl,-Ttext-segment=ADDRESS says (bin/linux in the
 * 64-bit image: x86_64 Linux programs are at 0x400000).
 *
 * Calls to module exports (linked against a module's import library)
 * go through the PLT (in .text) and a GOT slot with an
 * R_386_JUMP_SLOT relocation (R_X86_64_JUMP_SLOT in a 64-bit program). The loader writes the symbol's trampoline
 * address into each slot before it makes the read-only segments
 * read-only, so the GOT and everything the loader reads (.dynamic,
 * .dynsym, .dynstr, .rel.*) live in the rodata segment: once the program
 * runs, it can't redirect its own calls. PT_DYNAMIC points the loader at
 * .dynamic.
 *
 * .note.qos says that the file is a QOS program (PT_NOTE).
 *
 * Thread-local storage (thread_local, __thread; variant II):
 * .tdata and .tbss are the template of each thread's block, in the data
 * segment and described by PT_TLS (QKernel ignores it). The runtime makes
 * a block per thread from it and points GS at it (thread_storage.cpp);
 * the compiler reaches a variable as gs:[offset] (64-bit: FS, fs:[offset]).
 *
 * Unwind tables, for programs with exceptions (the port libstdcxx,
 * Docs/UserPrograms.md): .eh_frame (how to undo each function's frame),
 * .eh_frame_hdr (a sorted index into it, made by ld --eh-frame-hdr, found
 * through PT_GNU_EH_FRAME and dl_iterate_phdr, Src/user/runtime) and
 * .gcc_except_table (where the catch blocks and cleanups are), all
 * read-only. Code built without exceptions has almost none.
 */
/* elf32-i386, or elf64-x86-64 for the 64-bit image (Docs/LongMode.md):
   from ld -m (the compilers' specs, tools/make_toolchain.sh) */
ENTRY(_start)

PHDRS
{
	code   PT_LOAD FLAGS(5);	/* R X */
	rodata PT_LOAD FLAGS(4);	/* R   */
	data   PT_LOAD FLAGS(6);	/* R W */
	dynamic PT_DYNAMIC;
	eh_frame_hdr PT_GNU_EH_FRAME;
	note   PT_NOTE;
	tls    PT_TLS;
}

SECTIONS
{
	. = SEGMENT_START("text-segment", 0x400000);
	.text : {
		__code_start = .;
		*(.text .text.*)
		__code_end = .;
	} :code

	. = ALIGN(4096);
	.rodata : { *(.rodata .rodata.*) } :rodata
	/* This is a QOS program: qos/abi/program_note.h (a note: the sizes of
	   the owner and of what follows it, the type, the owner "QOS", then
	   syscall::VERSION); QKernel runs no program without it */
	. = ALIGN(4);
	.note.qos (TYPE = SHT_NOTE) : {
		LONG(4) LONG(4) LONG(1)
		BYTE(0x51) BYTE(0x4F) BYTE(0x53) BYTE(0)
		LONG(1)
	} :rodata :note
	.dynsym : { *(.dynsym) } :rodata
	.dynstr : { *(.dynstr) } :rodata
	.hash : { *(.hash) } :rodata
	.rel.dyn : { *(.rel.dyn .rel.plt) } :rodata
	.rela.dyn : { *(.rela.dyn .rela.plt) } :rodata	/* 64-bit: relocations with an addend */
	.dynamic : { *(.dynamic) } :rodata :dynamic
	.got : { *(.got) *(.got.plt) } :rodata
	.gcc_except_table : { *(.gcc_except_table .gcc_except_table.*) } :rodata
	.eh_frame_hdr : {
		__eh_frame_hdr_start = .;
		*(.eh_frame_hdr)
		__eh_frame_hdr_end = .;
	} :rodata :eh_frame_hdr
	.eh_frame : { KEEP(*(.eh_frame)) *(.eh_frame.*) } :rodata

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
	.tdata : {
		__tdata_start = .;
		*(.tdata .tdata.*)
		__tdata_end = .;
	} :data :tls
	.tbss : {
		*(.tbss .tbss.*)
		__tbss_end = .;
	} :data :tls
	__tls_align = MAX(ALIGNOF(.tdata), ALIGNOF(.tbss));
	.data : { *(.data .data.*) } :data
	.bss : { *(.bss .bss.* COMMON) } :data

	/* .ctors is the old form (run back to front); g++ doesn't use it */
	.ctors : {
		__ctors_start = .;
		KEEP(*(.ctors .ctors.*))
		__ctors_end = .;
	}
	ASSERT(__ctors_end == __ctors_start, ".ctors isn't supported, only .init_array")

	/DISCARD/ : { *(.note.*) *(.comment) }
}
