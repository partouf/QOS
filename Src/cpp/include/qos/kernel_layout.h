#pragma once

// QKernel's section boundaries, defined by Src/Root/qkernel.ld. Only their
// addresses mean something: use them as &__text_start etc. (arrays, so the
// name is the address).

extern "C" {
extern char __text_start[];	// .text: code, read + execute
extern char __text_end[];
extern char __rodata_start[];	// .rodata: read only (page aligned)
extern char __rodata_end[];
extern char __data_start[];	// .data + .bss: read + write (page aligned)
extern char __bss_start[];
extern char __bss_end[];
}
