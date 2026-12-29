# A daemon for the G19's LCD

Built (2026-12-20). A small daemon that owns the G19's LCD (`/dev/fb1`, the
module `g19`, `Usb.md`) and its keys, with two modes:

- **Text:** a terminal of 40x15 characters (8x16, the screen's font,
  `channels::font_rows`) on which other programs can show things.
- **Media:** a menu of folders and files, moved through with the LCD's
  arrow keys; OK on a film switches the main screen to it and starts
  mplayer with it there.

What was built comes first; after it the plan from before: what it needs, the
steps, and the choices with their options.

## Built (2026-12-20)

The user said to go ahead with the suggested option of each choice:

1. `usb::listen(device, endpoint, handler, argument)`: a claimed device's
   interrupt IN endpoint, each report to a function of the claimer, called
   from usb's event handling (interrupts off: short).
2. `g19` publishes the keys on its own topic, `g19.keys` (open to
   programs: `g19::KEYS_TOPIC`, `KEY_DOWN`/`KEY_UP`, `g19::Key`). Checked on
   the E-350: the LCD keys are byte 0 of 0x81's reports, up 0x80, down 0x40,
   left 0x20, right 0x10, OK 0x08, menu 0x04, back 0x02, settings 0x01
   (byte 1 always 0x80); report 2 on 0x83 has G1-G8 in byte 1, G9-G12 in
   bits 0-3 of byte 2 and M1, M2, M3, MR in bits 4-7 (byte 3 always 0x40).
   0x83 also sends report 3, the G-keys as the keyboard keys F1-F12 (HID
   usages 0x3A-0x45): ignored.
3. Text mode: the local socket `g19d`; lines end with `\n`, the last 500
   kept; `jot -d LINE...` sends there.
4. The menu key switches modes; text mode first. A third mode came later,
   **sound**: what `audioctl` shows, the volume and mute (`hdaudio`), with a
   bar; only shown (the keyboard's special keys and `audioctl` change them,
   the user's choice), redrawn when they change. Menu goes text, media, sound, text, also while a film plays.
5. The menu starts at `data/movies` (or the daemon's argument), folders first,
   then the films by extension (`.avi`, `.divx`, `.mp4`, `.mkv`, ...), sorted by name; 15 rows (a title, 14
   entries).
6. A film plays on the main screen: mplayer (`-vo fbdev`) through
   `bin/linux`, on g19d's terminal, 6 (Alt+F7), which `channels::show`
   brings onto the screen (`channels::shown`, now open to clearances 0 to 2,
   says which to bring back). The film as large as fits on the screen, its
   shape kept (`-vf dsize=W:H:0,scale=0:0 -sws 1`, the size from
   `display::info`): on the E-350 a film of 624x352 becomes 1280x722, which
   mplayer scales at some 36 pictures a second. With `-framedrop`: when
   others take the shared core's time (a copy over SMB), pictures it is
   late with are skipped and the sound stays in step (`videoctl vsync off`
   didn't help there). The LCD says "Playing".
7. The back key ends mplayer (`qos::runtime::end`); the rest from the
   keyboard. **OK zooms** in and out: zoomed, the film covers the screen
   and what sticks out is cut off (`-vf dsize=W:H:1,scale=0:0,crop=W:H`),
   which takes the black borders some rips have inside the picture away.
   mplayer can't change its filters while it plays, so `g19d` asks where it
   is and starts it again there (`-ss`): mplayer reads commands from a
   stream (`-input file=/streams/g19d-commands-N`; libposix opens a stream
   by its path as a Linux named pipe, `FsLayers.md`) and answers on another
   that is its standard output (`streams/g19d-answers-N`, `-msglevel
   global=4`: `-really-quiet` silences the answers too); its error output
   and input stay on terminal 6, so `display` still ties its picture to
   that terminal (the first of out, err, in that is one) and the keyboard
   still reaches it. A number for each start: the streams of the mplayer
   before stay until `fs` has seen it end. The zoom stays for the next
   film. While it plays the menu key still switches: the media mode is
   the page about the film then, the text mode as always; when the film
   ends, the mode stays as it was.
8. `sbin/g19d` with clearance 2, on the shared core, started by `mods/startup` on
   terminal 6 instead of Lua (the user's choice); without the LCD it ends
   with 1. It waits on its mailbox (the keys) at most 0.1 s, then looks at
   the socket and the player.

Code: `Src/user/g19d/` (`panel`: rows of text on the LCD, `text_mode`,
`media_mode`, `player`, `g19d.cpp`: the loop). Not done: the G- and M-keys
have no use yet; programs that write `/dev/fb1` themselves are drawn over
at g19d's next redraw.

## What there is, and what is missing

From before it was built: the keys (`usb::listen`, `g19.keys`) are there now.

| Needed | There | Missing |
|---|---|---|
| Drawing on the panel | `/dev/fb1` (a whole picture per write, about 10 ms), the font (`channels::font_rows`), `jot`'s drawing code | |
| The LCD's keys | the endpoint (interrupt IN 0x81, 2 bytes, a bit per key: `Usb.md`) | interrupt IN for claimed devices in `usb`; the keys as events from `g19` |
| The G/M keys (for switching modes, perhaps) | endpoint 0x83 | the same, plus reading its report descriptor (97 bytes) |
| Listing folders | `std::filesystem` (read-only listing), `fs::entry` | |
| Starting mplayer | `qos::runtime::run` with `bin/linux` and `data/bin/mplayer -vo fbdev` (as `photos` does), `status` to see it end | |
| Bringing its terminal onto the screen | `channels::show` (clearances 0 to 2) | |

So the one real prerequisite was the keys: `usb` gets interrupt IN for
claimed devices, and `g19` turns the reports into key events. Everything
else is a program on what exists.

## Steps

1. **Keys in `usb`:** starting an interrupt IN endpoint of a claimed
   device, its reports handed to the claiming module (open choice 1).
2. **Keys in `g19`:** each report compared with the one before, key down/up
   published as events (open choice 2). Tested with a small listener, or
   `probed`.
3. **The daemon, text mode:** draws its lines on the panel, redraws only on
   a change; programs reach it (open choice 3).
4. **Media mode:** the listing, the highlighted row, entering and leaving
   folders, starting mplayer, coming back when it ends (open choices 4 to 7).
5. **Started at boot** by `mods/startup` (open choice 8).

## Open choices

### 1. How `usb` hands over the reports

- **A function of the claiming module, called per report** from the timer
  tick `usb` already polls on (its address passed as a number, as
  `fs::add_device` takes the write function). Interrupts are off there:
  short work only, which comparing two reports is.
- **`usb` keeps them, the module asks:** needs something in `g19` that keeps
  asking; more code for the same.

### 2. How the keys reach programs

- **A topic of their own** (`g19.keys`): key numbers for the LCD keys,
  G1-G12, M1-M3, MR. Nothing else uses those numbers.
- **Through `keyboard::special_changed`** (`keyboard.special`, as volume and
  play): `hotkeys` sees them at once, but the G-keys have no number on USB's
  consumer page, so made-up ones that may clash.
- Either way, **who acts on them** while a film plays: the daemon, `hotkeys`
  (`etc/hotkeys.conf`), or both (the daemon the LCD keys, `hotkeys` the G-keys).

### 3. Text mode: how other programs show things

- **A local socket** (`fs::listen`, `Docs/FsLayers.md`): programs connect and
  send lines; the daemon keeps the last ones and scrolls with up and down.
  `jot` could become such a client. Plain text only, no escape sequences.
- **A remote terminal** (`channels::open_remote(40, 15)`, a pseudo-terminal):
  programs started on it write as on any terminal (`sh` could run there);
  the daemon reads the bytes with `take_remote` and draws them. That needs
  an interpreter of the terminal's escape sequences (at least `\r\n`,
  clearing, the cursor), and other programs only reach it by being started
  on it.
- **Both:** the socket for short messages, the remote terminal for a program
  run there.
- `/dev/fb1` itself stays open to everyone: a program that writes there
  directly (`jot` as it is now) is drawn over at the daemon's next redraw.
  Whether the daemon should hold back while someone else writes is a
  question of its own.

### 4. Switching between the modes

- **One of the LCD keys** (the menu or the settings key) toggles.
- **The M-keys:** M1 text, M2 media (their LEDs show which: feature report 5).
- **The default at boot:** text or media.

### 5. The menu

- **Where it starts:** a fixed folder (`/data/media`, a line in a config
  file such as `etc/g19d.conf`), `/card`, `/usb`, or a list of those as its
  top level.
- **What is listed:** folders, then files with the extensions mplayer
  plays (`.avi`, `.mp4`, `.mkv`, `.mpg`, ...), or every file.
- **Size of the letters:** 15 rows at scale 1, 7 at scale 2 (names cut to
  40 or 20 characters, or scrolled sideways while highlighted).
- **Keys:** up and down move, OK or right enters a folder or plays, cancel or
  left goes up a folder.

### 6. Where the film plays

- **On the main screen** (as described): mplayer with `-vo fbdev` on
  `/dev/fb0`, through the module `display`, which shows a program's picture
  while its terminal is on the screen. mplayer runs on the daemon's own
  terminal (as `photos` does), and the daemon brings that terminal onto
  the screen with `channels::show`, and the one that was there back
  afterwards.
- **On the LCD itself** (`-vo fbdev` on `/dev/fb1`, `-vf scale=320:240`,
  `rgb565`): possible since `fb1` exists, small.
- Meanwhile the LCD: a "now playing" page (name, time).

### 7. Controlling mplayer while it plays

mplayer takes its keys from its terminal (the keyboard, `raw_keys.cpp`):
with its terminal on the screen, the normal keyboard works (space pauses,
`q` ends, arrows seek). For the LCD's keys too:

- **Only stop:** cancel ends mplayer (the system call `END`); the rest from
  the keyboard.
- **mplayer's slave mode** (`-slave -input file=PATH`): commands written
  to a file or pipe it reads (`pause`, `seek 10`, `quit`); whether
  `bin/linux` gives it a pipe it can read so needs checking.
- **Typing into its terminal:** there is a call for that on a remote
  terminal (`type_remote`) but not on a local one, and a remote terminal
  isn't on the screen, so its picture wouldn't be shown either. Would need
  something new in `channels`.

### 8. Where it runs

- **A daemon in `sbin`** started by `mods/startup` on the shared core, in
  clearance 2 (for `channels::show`; clearance 5 can't), resting between keys (it
  waits on the key events, never spins). mplayer gets a core of its own
  (`run` with sharing as `photos` asks) or the shared one.
- **Its name:** `g19d`, `lcdd`, or another.
