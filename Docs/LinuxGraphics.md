# Linux programs that draw without X

Which there are, how they draw, and what `bin/linux` (`LinuxPrograms.md`)
needs for them (investigated 2026-12-16). Built since: ways A and B below:
**Doom runs, ffmpeg and mplayer play video**, in QEMU and on the E-350.

## Built: `/dev/fb0`

```
program -> write /dev/fb0 -> fs (device "fb0") -> display -> channels -> the card's picture
        -> ioctl          -> bin/linux (framebuffer.cpp) -> display::info
```

- **The module `display`** keeps a picture per program, as large as the screen,
  and shows it instead of the text of the program's terminal while that one
  is on the screen; it goes when the program ends. `display::write` puts pixels
  in, `display::show` says that they are a whole picture: it is then brought
  to the screen by the program's own core. A program that never says so has
  its changes shown from the boot processor's loop, perhaps half a picture.
- **No tearing**: `show` copies into the card's second, hidden picture and has
  the card show that one from its next frame on (`channels::draw_hidden`,
  `flip`; `radeon` and `bochsvga` have two). The program goes on at once; only
  if the flip before hasn't happened yet it rests until then: no program is
  shown faster than the screen's rate. `vsync off` in `etc/display.conf`, or
  `videoctl vsync off` (`display::set_vsync`) at any time, has every program's pictures copied
  straight into the one on the screen: at once, but they tear. Rows that
  changed in the picture before are copied too: the hidden one is one behind.
  `display::timings` tells how long it takes: on the E-350 2.5 ms for the
  whole 1280x768 (1,600 MB/s), of the 20 ms a frame lasts at its 50 Hz; in
  385 pictures of a film one had to wait.
- **`fs::add_device`**: a module adds a device to `/dev`; `fs` is loaded before
  all of them, so it can't call them by itself.
- **`bin/linux`**: the two `ioctl`s, and `show` after each `write` to it.
- **`mmap` of it** (way B) gives memory of the program's own, as large as two
  screens. mplayer draws in one half and says with `FBIOPAN_DISPLAY` that it
  is done; from the first time on only that shows a picture. Other programs
  don't tell when a picture is done. For them `bin/linux` looks at the system calls
  (`framebuffer::look`): what is in that memory goes to the screen before
  the program rests for 15 ms or more, or with no timeout (`nanosleep`,
  `pselect6`, `poll`, `epoll_wait`, ...: it waits for the next key, the next
  frame), at a shorter rest or when it asks for the screen's size (ffmpeg
  does before each picture) if 15 ms went by or the last copy was taken while
  it drew, and at other calls if 50 ms went by. All of it is copied each time. A program that draws and makes no system call
  isn't shown; pages shared with the module would do that too, but need
  QKernel.
- **`/dev/fb1`**, the G19's LCD (the module `g19`, `Docs/Usb.md`): the same
  for it, a table of two screens in `framebuffer.cpp`: 320x240, 16 bits a
  pixel (RGB565, red at bit 11), its own mapping; a mapped picture goes to
  it as one write of its device file, which sends a frame. ffmpeg plays on
  it (`-s 320x240 -pix_fmt rgb565le -f fbdev /dev/fb1`), 25 frames a second.
- **Virtual consoles** (`virtual_consoles.cpp`): the `VT_` ioctls a program
  that takes the screen asks first (links2 `-g`). QOS's terminals keep a
  program's picture and show it again when switched back to, so a
  `VT_PROCESS` mode is kept but never signalled, and `VT_WAITACTIVE` returns
  at once.
- **Keys** (`raw_keys.cpp`): `/dev/tty`, and the console's "medium raw" mode
  (`KDSKBMODE`): Linux's key codes for press and release, from QOS's keyboard
  events. What was typed is dropped at the end, else the shell gets it.

**links2 `-g`** (2026-12-21, the E-350): Ubuntu's `links2`, dynamic, in
`/data/linux/usr/bin`, browses in graphics on `/dev/fb0`
(`links2 -g -driver fb URL`; keys from the terminal, no mouse: no gpm).

`data/test/linux_fb` (`Src/user/fbtest`) is a small test. Doom:
github.com/maximevince/fbDOOM, built by `ports/fbdoom/build.sh` with sound
(`Sound.md`) and two changes in `i_system.c`: `I_Error`
ends with `exit(-1)` instead of `while (true) {}`, and opens no `zenity`
window. Its data: `doom1.wad` of Ubuntu's `doom-wad-shareware`. Run from `sh`:
`fbdoom -iwad /data/share/doom1.wad` (`-warp 1 1`: straight into
the first level). Left Ctrl fires, Backspace quits.

Programs on a shared core give way to each other themselves (QOS is an RTOS,
`Cooperative.md`), and Linux programs aren't written for that. One with an
endless loop, as Doom had after an error, keeps the core: on the E-350 also
from `probed` and `sshd`. So such loops are taken out when building it.

ffmpeg 4.4.5: `configure` checks for `linux/fb.h` only with another option on,
so `check_headers linux/fb.h` goes before its `if enabled v4l2_m2m`; then
`--disable-pthreads`, `--enable-outdev=fbdev`, the decoders wanted, `-m32
-static` (all of it: `Output/ports/gfxstudy/ffconf.sh`). From `sh`:

```
ffmpeg -re -i /data/test/mandel.avi -pix_fmt bgra -xoffset 213 -yoffset 144 -f fbdev /dev/fb0
```

8 s of MPEG-4 of 854x480 at 25 frames per second take 8.6 s on the E-350,
the start included, and 5.4 s of CPU time.

mplayer 1.5 (17MB; it brings ffmpeg 4.4) builds static without threads too:
`Output/ports/gfxstudy/mpconf.sh`, with `"ic"` changed to `"c"` in
`ffmpeg/libavcodec/x86/mathops.h` (newer assemblers refuse the other), and
empty functions for the network and thread calls it still links
(`mplayer_stubs.c`, in `EXTRALIBS` of `config.mak`). It needed `/dev/fb0` mapped
twice, and its terminal really set to every key at once (`TCSETS`). Space
pauses, the arrows seek, `q` quits:

```
mplayer -really-quiet -vo fbdev -geometry 50%:50% /data/test/mandel.avi
```

That clip takes 4.4 s of CPU time on the E-350 (ffmpeg: 5.4 s).

For the 64-bit image (whose `bin/linux` runs x86_64 Linux programs,
`LinuxPrograms.md`) the same programs are built 64-bit: `QOS_64=1
ports/fbdoom/build.sh` (`Output/ports/fbdoom64/fbdoom`), and
`Output/ports/gfxstudy/build64.sh`, which copies the 32-bit trees to
`src64/` and configures them with `ffconf64.sh` and `mpconf64.sh`
(`ffmpeg64`, `mplayer64`). mplayer needs `--enable-runtime-cpudetection`
there: otherwise its `configure` builds for this machine (`-march=native`),
with AVX, which QOS doesn't switch on and the E-350 hasn't. In QEMU: ffmpeg
and mplayer play `mandel.avi`, Doom's `-timedemo demo1` runs to its end; on
the E-350 Doom and mplayer work from its console.

For the E-350 only (`QOS_CPU=e350`, as for QOS's own programs, `Build.md`:
`-march=btver1 -mtune=btver1`): `QOS_64=1 QOS_CPU=e350 ports/fbdoom/build.sh`
(`Output/ports/fbdoom64-e350`) and `QOS_CPU=e350 Output/ports/gfxstudy/build64.sh`
(`src64-e350/`, `ffmpeg64-e350`, `mplayer64-e350`; mplayer's own
`-march=x86-64` comes before it, so it wins). All of them with QOS's
compiler, gcc 16.2 (`${CXX%g++}gcc`, with the build machine's static glibc),
not the system's `gcc`: Doom needs `-std=gnu17` with it (C23's `false` is a
keyword), mplayer `-fpermissive` (incompatible pointers are errors since
gcc 14). The E-350 runs these since 2026-12-19. Measured there with `sh`'s
`time`, decoding `mandel.avi`, the same in every run: ffmpeg (`-f null -`)
1.06 s of CPU time instead of 1.10 s generic (gcc 13.3), mplayer
(`-vo null -nosound`) 1.21 s instead of 1.22 s.
Over the whole width (`-vf scale=1280:720`; `-fs` only centres it here) 3 s of
it take 3.3 s of CPU time instead of 1.75: about all the E-350 has.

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

- **fbdoom**: 2.7MB. Way A. Runs (above).
- **ffmpeg 4.4.5** (`--disable-pthreads`, a few decoders): 4.8MB. **It runs on
  QOS as it is**: 4 s of MPEG-4 of 640x360 decoded to 32-bit pixels, the same
  MD5 as on Linux, in QEMU and on the E-350. There 0.74 s for the 100 frames
  including its start, 0.38 s without the conversion to 32 bits: over five
  times as fast as they play. It asks for two calls that aren't there and
  goes on without: `getrusage` (77), `pselect6` (308). Both are
  there since, and its `fbdev` output (above).

ffmpeg 7 and later always use threads, so 4.4 to 6 was what fitted;
`bin/linux` has threads since 2026-12-19 (a later ffmpeg wasn't tried).

## What is missing

| For | Needed | Where |
|---|---|---|
| keys for doomgeneric, SDL2 | `/dev/input/event*` | `bin/linux` |
| Ubuntu's own programs (`fbi`, `mplayer`, `links2`, `mpv`) | shared libraries, position-independent programs and threads: there since (`LinuxPrograms.md`, "Dynamic programs", "Threads"); 5 to 60 packages each on `/data/linux` | the data partition |
| C | a good part of DRM's `ioctl`s | `bin/linux`, large; only for mpv and SDL2 |
| D | 256 or more colours per cell (`Ncurses.md`) | `channels` |
| sound | built: `/dev/dsp` (`Sound.md`) | |

## In order of difficulty

1. **A test program of our own**: done, with `write`.
2. **fbdoom**: done.
3. **fbv**: one picture, way B, but shown once; needs libpng and libjpeg built
   static.
4. **ffmpeg `-f fbdev`**: done.
5. **mplayer**: done.
6. **mpv, SDL2 programs, Ubuntu's packages**: shared libraries and threads,
   which they needed first, are there.

## Open questions

- QOS programs can open and write `/dev/fb0` through libposix; whether
  libposix gets its `ioctl`s and `mmap` too (ported programs would profit the
  same way).
