#pragma once
/* <dlfcn.h> for programs: dladdr (QOS has no dlopen: QKernel loads a
   program's shared libraries before it starts). dladdr
   (Src/user/runtime/dladdr.cpp) knows the program's own code: for an
   address there it gives the program's path and where it was loaded, no
   symbol (dli_sname and dli_saddr are null; the symbol table is only in
   the file); shared libraries are not known yet. C and C++. */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	const char *dli_fname;	/* the file the address is in: "bin/ls" */
	void *dli_fbase;	/* where that file was loaded */
	const char *dli_sname;	/* the nearest symbol: always null */
	void *dli_saddr;	/* its address: always null */
} Dl_info;

/* Fills info for address; non-zero if found, 0 if not */
int dladdr(const void *address, Dl_info *info);

/* No loading at run time: dlopen fails (dlerror says why) and dlsym finds
   nothing, also with RTLD_DEFAULT (Src/user/runtime/dladdr.cpp). The
   constants are Linux's, for code that names them. */
#define RTLD_LAZY 0x1
#define RTLD_NOW 0x2
#define RTLD_GLOBAL 0x100
#define RTLD_LOCAL 0
#define RTLD_DEFAULT ((void *)0)
#define RTLD_NEXT ((void *)-1)

void *dlopen(const char *path, int mode);
void *dlsym(void *__restrict handle, const char *__restrict name);
int dlclose(void *handle);
char *dlerror(void);

#ifdef __cplusplus
}
#endif
