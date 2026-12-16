# Linux programs that draw without X

Investigation (2026-12-16): which there are, how they draw, and what
`bin/linux` (`LinuxPrograms.md`) would need. Nothing of it is built.

## How such programs draw

| Way | What the program does | Who uses it |
|---|---|---|
| **A. `/dev/fb0`, written** | `open`, `ioctl(FBIOGET_VSCREENINFO)` for size and pixel layout, then `lseek` and `write` a whole picture each frame | fbdoom |
| **B. `/dev/fb0`, mapped** | the same, `FBIOGET_FSCREENINFO` (bytes per row, size), then `mmap` with `MAP_SHARED` and plain writes to memory | ffmpeg (`-f fbdev`), fbv, doomgeneric, mplayer (`-vo fbdev`), links2 and netsurf-fb, fbterm |
| **C. DRM/KMS** | `/dev/dri/card0`: ask for outputs and modes, make a "dumb buffer", `mmap` it, show it, flip | mpv (`--vo=drm`), SDL2 without X |
| **D. Text** | coloured characters and escape sequences | mpv (`--vo=tct`), libcaca (mplayer `-vo caca`) |

Keys come apart from the picture: a terminal switched to raw key codes
(`KDSKBMODE` with `K_MEDIUMRAW`: each press and release, fbdoom), or
`/dev/input/event*` (doomgeneric, SDL2).

The difference that matters is A against B: with `write` the program says when
a picture is done. With `mmap` it just writes, and nobody is told.

## Tried

Built here as static 32-bit programs, the kind `bin/linux` loads
(`Output/ports/gfxstudy`):

- **fbdoom** (github.com/maximevince/fbDOOM, `NOSDL=1`): 2.7MB. Way A. Not run:
  it stops without `/dev/fb0`. Needs a WAD file (`freedoom` is free to
  distribute; about 20MB packed).
- **ffmpeg 4.4.5** (`--disable-pthreads`, a few decoders): 4.8MB. **It runs on
  QOS as it is**: 4 s of MPEG-4 of 640x360 decoded to 32-bit pixels, the same
  MD5 as on Linux, in QEMU and on the E-350. There 0.74 s for the 100 frames
  including its start, 0.38 s without the conversion to 32 bits: over five
  times as fast as they play. It asks for two calls that aren't there and
  goes on without: `getrusage` (77), `pselect6` (308). Its `fbdev` output isn't
  in this build: its `configure` didn't find `linux/fb.h` for 32 bits.

ffmpeg 7 and later always use threads, so 4.4 to 6 is what fits until
`bin/linux` has threads.

## What is missing

| For | Needed | Where |
|---|---|---|
| all | a picture of a program's own that `channels` shows while its terminal is shown: pixels copied from the program (`Graphics.md`, "Programs: buffers", option a), scaled or centred | a module, `radeon` and `bochsvga` already give the picture |
| A, B | `/dev/fb0`: the two `ioctl`s, `write` at a position | `bin/linux` |
| B | `mmap` of it: memory of the program's own that is shown regularly. When? at its system calls (ffmpeg and the like sleep between frames), at most 50 times a second; or pages shared with the module (`Graphics.md`, option b), then no copy by the program is needed | `bin/linux`, or the kernel |
| keys in games | press and release (`KDSKBMODE`, or `/dev/input`): QOS's keyboard events have both (`keyboard::KEY_DOWN`, `KEY_UP`) | `bin/linux`; the terminal must not take them too |
| ffmpeg in time with the clock | `pselect6`, `getrusage` | `bin/linux`, small |
| Ubuntu's own programs (`fbi`, `mplayer`, `links2`, `mpv`) | shared libraries and position-independent programs, mostly also threads: 5 to 60 packages each | `bin/linux`, large |
| C | a good part of DRM's `ioctl`s | `bin/linux`, large; only for mpv and SDL2 |
| D | 256 or more colours per cell (`Ncurses.md`) | `channels` |
| sound | nothing plays sound yet | |

## In order of difficulty

1. **A test program of our own**, static: draws a pattern in `/dev/fb0`, once
   with `write` and once with `mmap`; it runs on Linux's text console too, to
   compare.
2. **fbdoom**: way A, one `write` a frame; first its demo, which plays by
   itself, then the keys.
3. **fbv**: one picture, way B, but shown once; needs libpng and libjpeg built
   static.
4. **ffmpeg `-f fbdev`**: way B, video. Fast enough on the E-350 in small
   sizes; 1280x768 hasn't been tried.
5. **mplayer**, built static without threads: video with keys. Not tried.
6. **mpv, SDL2 programs, Ubuntu's packages**: shared libraries and threads
   first.

## Open questions

- Where the picture goes: the whole screen while the program's terminal is
  shown, centred, or scaled up (fbdoom scales itself).
- Copied at each frame, or shared pages.
- Whether `/dev/fb0` is only `bin/linux`'s, or also for QOS programs through
  libposix (ported programs would profit the same way).
