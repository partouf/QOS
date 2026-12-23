# GNU Make

GNU Make 4.4.1 as `data/bin/make` (285KB), a native QOS program on picolibc and libposix, not run through `bin/linux`. The recipe is `ports/make.sh` (the configure options there, each with its reason), its one patch `ports/make/qos.patch`.

## Building and installing

```
QOS_64=1 ./ports.sh --programs make      # Output/x86_64/make.prt
QOS_64=1 tools/make_test_disk.sh         # onto a test disk's data partition, bin/make
tools/probe.py HOST --put Output/x86_64/make.prt data/bin/make --executable   # onto the E-350
```

Needs nothing from the other ports. `data/bin` is in `$PATH`, so `make` works from the shell.

## How it runs recipes

A recipe line with any of the shell's special characters (`>`, `&&`, `;`, quotes, `$`, ...) or one of POSIX's shell builtins goes to `$(SHELL) -c LINE`, `/bin/sh -c LINE` (QOS's `sh`, which takes `;`, `&&`, `||`, `|`, redirections and quotes). A plain line (`cp a b`) is started directly, the program looked for in `$PATH`. So `false`, `true` and `sleep`, which are `sh` builtins and no programs on QOS, are not found on a line of their own (status 127): write `sh -c false`, or `exit 1`. Both ways go through `posix_spawn` (`Docs/StartingPrograms.md`), on a shared core, and make waits with `waitpid`.

## What works

Tested in QEMU (64-bit, a test disk, files in `/data/mk`):

- targets with prerequisites, rebuilt only when out of date, and `Nothing to be done` the second time;
- variables, automatic variables (`$@`, `$<`), pattern rules (`%.o: %.c`), functions (`$(wildcard)`, `$(patsubst)`, `$(words)`), `$(shell ls)`;
- `make -n`; `make -k`;
- a failing command: `make: *** [Makefile:15: fail] Error 1`, and make itself ends with 2; `exit 3` in a recipe is `Error 3`;
- `$(MAKE) -C sub` (recursive make: `make[1]: Entering directory '/data/mk/sub'`), the caller's directory unchanged afterwards;
- `-j2`, `-j4`: jobs run side by side (four `echo start && sleep 1 && echo end` jobs all start before the first ends), with make's output to the terminal or a file.

## Times

make compares modification times, so it needs them:

- **The FAT32 data partition (`/data`):** `fs` reads the FAT times (`fs::modified`) and writes the time of a change when a file is written, so a rewritten prerequisite (`echo x > in.txt`) makes its targets out of date. FAT keeps them to 2 seconds. QOS's `touch` only makes missing files: it sets no time on a file that is there (`fs` has no call for that), so `touch in.txt` does not make `make` rebuild.
- **The QOS volume (`/`, `bin`, `etc`, ...):** keeps no times: every file has the same (0), so a target that exists is never older than its prerequisites, and make rebuilds only what is missing. Work in `/data`.
- FAT stores local time and QOS reads it as UTC: files copied onto the partition with `mcopy` on a machine in another time zone are in the future to QOS (make: "Clock skew detected"); copy with `TZ=UTC0`.

## Limits

- **No job server** (`--disable-job-server`): it waits for a token in `read()` on a pipe until `SIGCHLD` (or `SIGALRM`) breaks the wait, and QOS sends no signals. `-jN` still runs N jobs, counted by make itself; a recursive make doesn't share them with its caller.
- **No `-O`/`--output-sync` yet:** its output lock (`fcntl`'s `F_SETLKW`) is there now (libposix on `fs`'s lock table, `UserPrograms.md`), but it gives jobs a temporary file as output, which `posix_spawn` refuses (a program's `/tmp` is its own): that part is still missing.
- **No `load`, Guile or translations.**
- **A job can be reported failed when it wasn't** (seldom, with `-j`): QKernel keeps a finished program's exit code only until its entry in the list of programs is taken for a new program (the oldest finished one first, before the list grows, `Docs/StartingPrograms.md`). When many short programs start and end together, a `sh` most likely asks `STATUS` for its `echo` after that, gets `NO_PROGRAM` and ends with 1, without a message (what the code allows; not yet confirmed with a trace). With `&&` the rest of the line is then skipped. Seen with four `sh -c 'echo start && sleep 1 && echo end'` started at once without make too (`Output/ports/make/t/sp.c`), in about one boot of three.
