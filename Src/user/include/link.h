#pragma once
/* <link.h> for programs: dl_iterate_phdr and the ELF types it hands out
   (<elf.h>), as on Linux, enough for GCC's unwinder (the port libstdcxx:
   libgcc_eh.a), which finds a program's unwind tables (PT_GNU_EH_FRAME)
   through it.
   QOS's dl_iterate_phdr (Src/user/runtime/dl_iterate_phdr.cpp) reports the
   program itself; shared libraries are not reported yet. C and C++. */
#include <elf.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ElfW(type) Elf32_##type

struct dl_phdr_info {
	Elf32_Addr dlpi_addr;		/* the load base: 0 for the program */
	const char *dlpi_name;
	const Elf32_Phdr *dlpi_phdr;	/* valid for as long as the program runs */
	Elf32_Half dlpi_phnum;
	unsigned long long dlpi_adds;	/* objects loaded and unloaded: constant, */
	unsigned long long dlpi_subs;	/* QOS has no dlopen */
};

/* Calls callback for each loaded object until it returns non-zero; returns
   what it returned last */
int dl_iterate_phdr(int (*callback)(struct dl_phdr_info *info, size_t size, void *data), void *data);

#ifdef __cplusplus
}
#endif
