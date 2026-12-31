# Ending a program from ftasklist

The goal: in `bin/ftasklist`, choose a program and end it there, as F9 or `k` does in htop, without leaving
the page for `kill`.

**A plan (2026-12-31), nothing built.** Read from the code, nothing run. What is the user's to choose is under
"Open choices"; steps 1 and 2 are the same whichever way those go.

## What is there now

**`ftasklist`** (`Src/user/ftasklist/ftasklist.cpp`, one file; FTXUI's `dom` and `screen`, not its `component`,
so no ready-made menu or dialog):

- **Drawing:** a page is made every SECONDS (2) from a new sample (`main`, line 370) into an FTXUI grid and written
  over the last one. `as_text` (293) writes only the characters: colours, bold and reverse are lost, the table
  head's `bold` (266) too.
- **Keys:** the terminal in raw mode (`channels::set_mode`, 366), looked at 10 times a second
  (`wait_or_end`, 334). `is_asked_to_end` (317) knows `q`, Ctrl+C and Esc alone; everything else is dropped, arrows and
  F-keys included. A sequence that comes in two pieces (possible over a network) can look like Esc alone.
- **No selection, no scrolling.** With too little room the ended programs go first, then the last ones become
  "and N more" (233-263): those can't be reached. The room is the rows less the processors less 7 (234), at least 1. The
  rows for threads (258) aren't counted in it, so with many threads the page's end is cut off.
- **Terminals:** the size is asked for every page (`channels::size`, 70), so the screen, an SSH session and a telnet
  or `netterm` one go the same way; the keys arrive as an xterm's everywhere
  (`Src/modules/channels/key_sequences.cpp`: F9 is `ESC [ 20 ~`, arrows `ESC [ A`). On the machine itself
  Alt+F1 to Alt+F8 show a terminal; F9 is free. Without a terminal (`ssh HOST ftasklist` without `-t`) it ends with 1 (353).

**`kill`** (`Src/user/kill/kill.cpp:50`) asks QKernel with the system call `END` (`qos::runtime::end`), answered at
once with `ENDING`, `NO_PROGRAM` or `NOT_ALLOWED`.

**Who may end what:** `may_end`, `Src/cpp/kernel/programs/detail/program_table.cpp:89`. One of:

1. the asking program started it, or started a program it descends from (`is_started_from`, 76);
2. the asking program has clearance 0 to 2, and the other one the same clearance or a less privileged one.

The user (uid) isn't looked at, nor the session or terminal. That is why `sudo kill` was needed at clearance 5: rule 2
doesn't hold, and rule 1 is about **the asking program itself**, which is `kill`, not the shell. `kill` starts nothing,
so at clearance 3 to 9 it is refused for every other program, those of its own shell too.
`kill`'s own text and `Docs/Sudo.md` ("may end the programs its own session started") say otherwise.
**The same holds for `ftasklist`:** calling `END` from it is refused for everything it shows, unless it runs with
clearance 2 or lower.

**What ends with it** (`programs::end`, `Src/cpp/kernel/programs/run_program.cpp:168`): the program and every program
started from it, copies (`fork`) too, at any depth, each with exit code 137.

- The chain goes through running programs only: what an already ended one had started isn't reached.
- In ring 3 a program ends at once, in a call when that returns: "ending" can last, for one that waits for a key.
- Ending the shell `ftasklist` was started from ends `ftasklist` as well. Ending the last shell of a user ends all that
  user's programs (`sudod`, `identities.cpp:78`).

**`sudo kill`** (`Src/user/sudod/commands.cpp:156`): nothing is started; `sudod` (clearance 2) calls `END` itself. It
refuses a program more privileged than the clearance granted (181). Without `-c` that is the most the key may grant;
`-c` takes 2 to 9, so a program of clearance 0 or 1 (`sbin/update`) can't be ended this way at all.

**`sudo` from a full-screen program:** `sudo` asks for the passphrase itself on its terminal, in raw mode without echo
(`Src/user/sudo/passphrase.cpp:15`), three tries, Ctrl+C gives up. If its input isn't a terminal, the first
line is the passphrase, one try. `sudod` relays the output, `sudo` writes it to its own. When a program
that set the terminal's modes ends, they go back to the defaults (`Src/modules/channels/input.cpp`): after `sudo`,
`ftasklist` has to set its own again. Unlocking the key takes about 0.6 s, a refusal a second more.

## What it could look like

The question in the bottom rows, the selected row in reverse; `>` as well, so it shows without attributes:

     ftasklist                      up 1:02:11   48.0 C   3105 of 3560 MB free
    ----------------------------------------------------------------------------
    CPU 0 kernel   ###                                                    4.1%
    CPU 1 shared   #########                                             12.9%
    ----------------------------------------------------------------------------
     Number | CPU | CPU % | Memory  | Command
         12 | 1   | 0.0   | 212K    | bin/sh
         31 | 1   | 0.3   | 1480K   |   └ ftasklist
    >    40 | 2   | 99.8  | 91204K  |   └ bin/linux /data/linux/bin/ffmpeg a.mkv
         41 | 3   | 71.0  | 90112K  |       └ bin/linux ... (fork)
    ----------------------------------------------------------------------------
    End 40 ffmpeg and 1 program started from it?  y: yes   n, Esc: no

Otherwise the last row holds the keys (`Up/Down choose  F9 end  q quit`) or the last answer
(`40: ending`, `40: no such program`, `8: has clearance 1: can't be ended with sudo`).

## What has to change

| Part | Change |
|---|---|
| `ftasklist`: keys | bytes to keys in a file of its own (`keys.cpp`): Up, Down, PgUp, PgDn, Home, End, F9, Enter, letters, Esc; an unfinished sequence kept for the next look, Esc counted only when nothing follows |
| `ftasklist`: list | the selected program kept by number (numbers are never reused), scrolled so that it stays visible; thread rows counted, never selected; one row for the keys and answers |
| `ftasklist`: drawing | a key redraws at once from the last sample (a new one after 0.1 s would make CPU % jump); `as_text` writes reverse (`CSI 7 m`, which `channels` has) |
| `ftasklist`: ending | the question, then the way chosen below, then the answer; "ending" shown until `STATUS` says it ended |
| `Docs/Sudo.md`, `kill.cpp` | the sentence about "its own session" corrected, or made true (choice 1, B or C) |

None of this touches QKernel or an interface. `programs::clearance`, `programs::user` and `programs::origin` are
open to programs already. Only choices marked **QKernel** or **protocol** below do.

## The steps

Each tested in QEMU with the 64-bit image, `ftasklist` typed with `KEYS`, looked at in the screenshot.

1. **Keys, selection, scrolling.** Test: Down three times and PgDn, the right row marked; `SMP=2` and `SMP=6`; more programs
   than rows (`sleep`-like test programs), the last one reached; q, Esc and Ctrl+C still end it. Over SSH into QEMU
   (`ssh -t`): arrows, a small window (80x12), resized while it runs. The key reader as a host test
   (`tools/tests`): sequences whole and cut in two.
2. **The question and the direct way:** `END`, and its answer in the last row. Test: `ftasklist` with clearance 2 on a
   terminal, started by `sbin/probed` (`sudo -c 2 ftasklist` won't do: its output is no terminal): a program and its
   child ended, exit code 137, both shown as ended; "no" ends nothing; a program that ended during the question gives
   "no such program". From clearance 5: the refusal and its reason.
3. **The user's own programs and those of others** (choice 1). Test: logged in with clearance 5, a Linux program with a
   copy started on another terminal, ended from `ftasklist`; another user's program; one of clearance 2 (`sshd` has 5,
   `sudod` 2) and `update` (1). With `sudo`: right, wrong and no passphrase (Ctrl+C), `sudod` not running; afterwards
   the page whole, keys not echoed, `q` working, and the passphrase neither on the screen nor in `serial.log`.
4. **The documents:** the head of `ftasklist.cpp`, `Docs/Sudo.md`, `Docs/StartingPrograms.md` (which also still has
   `ftasklist` on terminal 7; `mods/startup` no longer starts it).

## Open choices

**1. What to do when `ftasklist` itself may not end it** (today: nearly always). These can be combined, such as C for
one's own programs and B for the rest.

| | How | For | Against |
|---|---|---|---|
| A. refuse | the last row says why, and the command: `sudo kill 40` | smallest; no passphrase near `ftasklist` | the goal isn't met at clearance 3 to 9: one still leaves for `sudo kill` |
| B1. `sudo` on the terminal | the page cleared, `/sbin/sudo -c N kill 40` started with `ftasklist`'s streams, then the page again | `sudo` unchanged, the passphrase stays in its process, three tries | the list is gone meanwhile; `ftasklist` must not read keys then, and sets its modes again; a passphrase for every program ended |
| B2. asked in the page | `ftasklist` asks, starts `sudo` with a stream as its input and catches its output | the list stays, answers in the last row | the passphrase passes through `ftasklist` and a stream of `fs`; one try per start |
| B3. `sudo`'s code in `ftasklist` | the key unlocked and the challenge signed in `ftasklist` | as B2, without the stream; the key could stay unlocked for a next one | libssh and OpenSSL in `ftasklist`; the private key in a second program |
| C1. a user may end their own: **QKernel** | a third rule in `may_end`: the same uid, not 0, and a clearance no more privileged than the caller's | no passphrase; plain `kill` and Linux's `kill` work too | changes a rule of the kernel; the uid decides something for the first time; `LIMITS` follows the same rule (`may_act_on`), so a user's programs could change each other's limits |
| C2. the same rule in `sudod`: **protocol** | a new request, without a challenge, as the ones in `user_requests.cpp`: `sudod` compares uids and calls `END` | QKernel unchanged; `kill` could ask it too | needs `sudod` running; a second place that decides who may end what; Linux's `kill` stays as it is |

For B, N can be the program's own clearance (the least that is enough; 2 to 9) or left out (the most the key may
grant). For C: programs run by `sudo` have uid 0, as have the system's (`sshd`, `wayland`), so they still need A or B.
A rule by session wouldn't work with what QKernel keeps: every login is started by `sudod`, so all are one family.

**2. The key:** F9 (htop's; some terminal programs on a client keep F-keys for themselves), `k` (top's, htop's "up" in vi
habits), Del, or several of them.

**3. Asking first:**

- always, y/n: one key more, and nothing ended by a slip;
- only when more than one program ends, or it is a shell or `ftasklist`'s own ancestor: fewer questions, less
  predictable;
- never: fastest; the selection may have just moved under one's finger (it follows the program, not the row, so
  only one's own key moves it);
- with B, the passphrase could count as the answer.

**4. One program, or with all it started:**

- with all, as `END` does now: nothing to build; the question gives the number;
- one alone, as an extra: **QKernel** and **interface**, a flag or a second call beside `END`, and `kill` and `sudod`'s
  `kill` with an option for it. What it started runs on, at the top of the tree.

**5. `ftasklist` itself and the shell above it:** allowed like any other (the terminal is back at a login), named in the
question ("this ends ftasklist too"), or refused.

**6. The selection:** always there (a marked row from the start), or only after the first arrow (the page looks as
it does now until then).

**7. After ending:** the selection stays on the ended program for the 10 seconds it is shown, or moves to the next
one that runs.
