/* QOS's own <stdio.h> for programs (found before the build machine's: it
 * comes first on the include path, like <filesystem> here). The functions
 * are in the static library libposix (Src/user/posix/, Output/libposix.a,
 * linked into every program; a program only gets what it uses). See
 * Docs/UserPrograms.md.
 *
 * FILE is opaque here (struct _IO_FILE: glibc's tag, so the glibc headers
 * that name FILE, such as <wchar.h>, agree; only the library defines it),
 * so nothing a compiler inlines can depend on its layout.
 *
 * Every function of C's <stdio.h> is declared, because libstdc++'s
 * <cstdio> and {fmt} name them all. Not all are there yet: calling one
 * that isn't fails at link time (undefined reference). There: fopen,
 * fclose, fflush, fread, fwrite, fgetc, getc, getchar, ungetc, fgets,
 * fputc, putc, putchar, fputs, puts, fseek, ftell, rewind, fgetpos,
 * fsetpos, feof, ferror, clearerr, setvbuf, setbuf, remove, perror.
 *
 * Paths are QOS paths ("etc/motd.txt"); a leading '/' is ignored.
 */
#ifndef _STDIO_H
#define _STDIO_H 1

#include <stdarg.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _IO_FILE FILE;
#define __FILE_defined 1	/* glibc's own typedef of FILE (bits/types/FILE.h): not again */

typedef struct {
	long long __position;
} fpos_t;

#define EOF (-1)
#define BUFSIZ 512
#define FOPEN_MAX 16
#define FILENAME_MAX 128
#define L_tmpnam 20
#define TMP_MAX 238328

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

#define _IOFBF 0
#define _IOLBF 1
#define _IONBF 2

extern FILE *stdin;
extern FILE *stdout;
extern FILE *stderr;
#define stdin stdin
#define stdout stdout
#define stderr stderr

/* Files */
FILE *fopen(const char *path, const char *mode);
FILE *freopen(const char *path, const char *mode, FILE *stream);
int fclose(FILE *stream);
int fflush(FILE *stream);
int setvbuf(FILE *stream, char *buffer, int mode, size_t size);
void setbuf(FILE *stream, char *buffer);
int remove(const char *path);
int rename(const char *from, const char *to);
FILE *tmpfile(void);
char *tmpnam(char *name);

/* Reading and writing */
size_t fread(void *data, size_t size, size_t count, FILE *stream);
size_t fwrite(const void *data, size_t size, size_t count, FILE *stream);
int fgetc(FILE *stream);
int getc(FILE *stream);
int getchar(void);
int ungetc(int c, FILE *stream);
char *fgets(char *line, int size, FILE *stream);
int fputc(int c, FILE *stream);
int putc(int c, FILE *stream);
int putchar(int c);
int fputs(const char *text, FILE *stream);
int puts(const char *text);

/* Position and state */
int fseek(FILE *stream, long offset, int whence);
long ftell(FILE *stream);
void rewind(FILE *stream);
int fgetpos(FILE *stream, fpos_t *position);
int fsetpos(FILE *stream, const fpos_t *position);
int feof(FILE *stream);
int ferror(FILE *stream);
void clearerr(FILE *stream);
void perror(const char *text);

/* Formatted (not there yet) */
int printf(const char *format, ...);
int fprintf(FILE *stream, const char *format, ...);
int sprintf(char *out, const char *format, ...);
int snprintf(char *out, size_t size, const char *format, ...);
int vprintf(const char *format, va_list arguments);
int vfprintf(FILE *stream, const char *format, va_list arguments);
int vsprintf(char *out, const char *format, va_list arguments);
int vsnprintf(char *out, size_t size, const char *format, va_list arguments);
int scanf(const char *format, ...);
int fscanf(FILE *stream, const char *format, ...);
int sscanf(const char *text, const char *format, ...);
int vscanf(const char *format, va_list arguments);
int vfscanf(FILE *stream, const char *format, va_list arguments);
int vsscanf(const char *text, const char *format, va_list arguments);

#ifdef __cplusplus
}
#endif

#endif /* _STDIO_H */
