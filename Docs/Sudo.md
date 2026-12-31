# sudo

Running a command with a clearance of more privilege than the caller's
(`Docs/FileSys.txt`: clearances 0 to 9, lower is more), authorised by a private
key that only its holder can unlock. No passwords are stored anywhere: the
system keeps public keys, the caller keeps a private key encrypted with a
passphrase, and only the right passphrase unlocks it.


## Logging in

`bin/login` needs no privilege: it sends name and password (`LOGIN`), and
`sudod` (`Src/user/sudod/logins.cpp`) does the rest:

- **The password** against the hash in `etc/passwd`. A wrong name, a wrong
  password, a user without a password and root all get the same answer after
  the same work, a second later.
- **The terminal** is the one the asking program's input really is
  (`channels::input_of`), so nobody gets a shell onto someone else's. Only the
  machine's own (0 to 7); over the network, "Logging in over SSH" below.
- **The shell** (`etc/passwd`'s) starts with the user's uid and groups
  (`run_as`), the clearance of `userenv::login_clearance`, and an environment of
  its own: `sudod`'s with `HOME`, `SHELL`, `USER` and `LOGNAME`, in the home
  directory (`/` if there is none).
- **Its end:** when the shell ends, or `login` does, and the user has no other
  shell from a login, every program that still runs with that uid ends.

**The first user** (the user's choice, 2026-12-30): while no user but root
has a password, `login` asks for a new name and password, and `sudod` makes
that user (`FIRST_LOGIN`; one that `useradd` made without a password gets this
one) with a home, and logs it in. `sudod` decides whether that is so, from
`etc/passwd` itself, and doesn't when it can't read it. So whoever is first at
the machine's terminals gets a user: of clearance 5, without a `sudo` key.

Checked (2026-12-30, QEMU, typed): logging in and out, a wrong password and
then the right one, root refused; the first user made, the two passwords not
the same, the name `nobody` refused.

## Logging in over SSH

`ssh anna@HOST` gives anna's shell, with her uid, groups, clearance and home;
`ssh anna@HOST COMMAND`, `scp` and `sftp` run as her too (the user's choices,
2026-12-30). Her public keys are in `/users/anna.pub`, in the format of
OpenSSH's `authorized_keys`, which `sudod` writes:

    sudokey --ssh anna FILE     FILE's keys instead of those there; asks her password
    sudokey --ssh anna none     no login over SSH

`etc/ssh_allow`, whose keys fitted any name, isn't read any more. A name of
more than 8 characters has no place for keys (12 characters for a file).

`sshd` keeps clearance 5 and starts nothing itself. It sends `sudod` what the
client's key signed (RFC 4252: the connection's identifier, the name, the
key), the signature, and what is wanted (`SSH_LOGIN`; `ssh_logins.cpp`):

- `sudod` checks the signature itself against `/users/NAME.pub`, so `sshd`'s
  word isn't enough, nor another program's: only a running `sbin/sshd` may ask.
- each connection's signature counts once. What `sudod` can't know is that the
  identifier is new: a signature it never saw (from before a restart, or that
  another server got from the same key) would do, but only from inside `sshd`.
- a terminal has to be one `sshd` made (`channels::owns_remote`); QKernel's
  `RUN` lets daemons start programs on those.
- a command's input and output go through `sudod`, as `sudo`'s do; `TAKEN`
  keeps the input on its way small. `scp` and `sftp` run `sshd --sftp` as the
  user, libssh's SFTP server on its standard streams.

libssh doesn't hand a signature on, nor write SFTP to anything but a channel:
`sshd` puts itself between with the linker's `--wrap` (`signed_logins.cpp`,
`sftp_server.cpp`), and `libssh_internals.h` declares what the headers leave
out. Check these at a new version of the port.

Alternatives that weren't taken: name and password in a file encrypted with the
key (a client's key only signs, it opens nothing for the server; a key on the
machine could be read by every program), and `sshd` with clearance 2.

Checked (2026-12-30, QEMU, OpenSSH's client): commands with input and exit
codes, a shell, a terminal, `scp` of 3 MB both ways, `sftp`, two at once, a
client that leaves; refused: another key, users without keys, root, and by
`sudod` (with an `sshd` made to cheat) a changed signature, another name, a
terminal that isn't `sshd`'s, a signature used twice. `sftp`'s `rename` isn't
there (libssh's server).

## Users' own keys and passwords

`sudod` also changes these (the user's choice, 2026-12-30: `sudod` extended,
no daemon of its own), asked over its socket without a challenge
(`Src/user/sudod/user_requests.cpp`, `protocol.h`):

| Request | From | Who may |
|---|---|---|
| a user's password (`etc/passwd`) | `bin/passwd NAME` | the user, with the current password; clearance 3 or lower |
| a user's key, `/users/NAME.key` | `sbin/sudokey -u NAME [-n]` | the same |
| what that key may grant (`etc/sudo_allow`) | `sbin/sudokey --allow NAME CLEARANCE\|none` | clearance 3 or lower, and never more privilege than its own |

- **The user** is the uid QKernel keeps for the asking program
  (`programs::user`). The uid alone isn't enough: until there is a login every
  program has uid 0. After a wrong password the answer waits a second.
- **`/users`** is a directory on the QOS volume, made with the first key. Its
  files require clearance 2: only `sudod` changes them. A name has 12
  characters there, so only a user of at most 8 can have a key; 25 at most.
- **Always encrypted:** `sudod` refuses a key without a passphrase. Every
  program can read the file (the user's choice for now), so its passphrase has to
  hold. The same goes for the hash in `etc/passwd`.
- **A new key isn't allowed anything**, also when it replaces one that was
  (`-n`, a forgotten passphrase): its line `... user:NAME` goes, and an
  administrator allows it again. Another passphrase (`sudokey -u` for a key
  that is there) leaves key and line as they are.
- **`sudo` without `-k`** takes `/users/NAME.key` of the user it runs as if there
  is one, allowed or not, else `/etc/sudo_key`.
- **The command runs with uid 0**, `sudod`'s own, not the caller's (kept so by the
  user, 2026-12-30, until there is a reason to change it). uid 0 gives no
  rights: the clearance does.

Checked (2026-12-30, QEMU): each of these, and refused: a wrong password,
another user's key and an allowance from clearance 4, an allowance of 2 from
clearance 3, `rm /users/anna.key` from 4, `sudo` with a replaced key. The texts:
`tools/tests/run.sh sudod`.

## The choices (the user's)

- **A daemon grants, not a flag on a file.** QKernel lets a program start
  others only in its own clearance or a higher number (`qos/abi/run.h`). So
  `sbin/sudod`, started by `mods/startup` as a daemon (clearance 2,
  `programs::CLEARANCE_DAEMONS`), starts the command; it can grant clearances 2 to
  9, never 0 or 1. The console shell runs with clearance 4, SSH logins with clearance 5
  (`sbin/sshd`): both may ask.
- **Keys, not passwords:** OpenSSH's private key format (`ssh-keygen -t
  ed25519`, protected by a passphrase: bcrypt KDF, aes256-ctr). The
  passphrase never leaves `sbin/sudo`: it unlocks the key in its own
  process and signs a challenge with it. `sbin/sudod` only ever sees a
  signature.
- **The key list is `etc/sudo_allow`,** used only while the file itself is of
  clearance 2 or lower (its `fs::Entry::clearance`): only a daemon can have put a
  key there. A file of clearance 3 or more is ignored, and so is a missing one
  that someone of less privilege creates later.
- **The system makes its own key at installation** (`sbin/sudokey`, run by
  the install CD before the installer), with a short random passphrase shown
  once, on a terminal of its own; it can be changed later to a longer one
  (`sudokey`, where the key is).

## Using it

    sudo [-c CLEARANCE] [-k KEYFILE] COMMAND [ARGUMENTS...]

COMMAND is a program, run with its arguments exactly as given: no shell in
between (the user's choice: a shell would be a second way in, through its
parsing and through whoever may change `bin/sh`'s file). A bare name is
looked for in `/sbin`, `/bin`, then `/data/bin` (the user's choice,
2026-12-23: packages are there, `Docs/Packages.md`; the system's own
directories first, so nothing in `/data/bin`, which anyone may fill, stands
in for one of their programs), links followed as `sh` follows them; never
in the caller's `$PATH` (a fixed list, as Linux's `secure_path`: what runs
in the caller's session can't change which program `sudo X` finds); anything
else needs its path, relative to the caller's working directory or from
`/`. A shell builtin (`id`, `cd`) isn't a program: `sudo sh -c id` names the
shell explicitly. Otherwise the program is started as `sh` starts one
(`Src/user/sh/programs.cpp`): the words arrive as the calling shell made
them (quotes, variables and redirections are its work, before `sudo`); a
script whose first line is `#!INTERPRETER` runs through that interpreter
(the script's path first, then the arguments; an interpreter that is itself
a script is refused); a program QKernel calls a Linux program
(`run::Result::LINUX_PROGRAM`, 32-bit ones) runs through `bin/linux`; and a
command that can't be run ends `sudo` with `sh`'s exit codes: 127 not found
(no such file, or a bare name in none of these directories), 126 found but not
runnable (not executable, not a program), with the reason on its errors. Without
`-g`, the clearance is the most the key may grant. KEYFILE is
`/etc/sudo_key` by default (the system's key). `sudo` is in `sbin/`, which
sh's initial `PATH` has after `/bin` (`Src/modules/userenv`).

The passphrase is asked on the terminal without echo (raw mode without
`MODE_ECHO`, Backspace kept, Ctrl+C gives up; three tries). When the standard
input is not a terminal (a file, a pipe: scripts and tests), its first line
is the passphrase and the rest goes to the command:

    sudo -c 3 id < passphrase.txt

The command's output and errors come out of `sudo`'s, what comes into `sudo`
goes to the command, and the command's exit code is `sudo`'s; 1 when
refused or failed, 2 for wrong arguments.

## The key list

`etc/sudo_allow`, one line per key: the clearance it may grant (2 to 9), then
the public key as in OpenSSH's `authorized_keys`; lines starting with `#`
are comments:

    # clearance, then the public key
    3 ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAI... admin@laptop

A key that may grant 3 may also ask for 4 to 9, not for 2.

**A key of your own:** make it on any machine with OpenSSH,
`ssh-keygen -t ed25519 -f sudo_key` (give it a passphrase), copy
`sudo_key` onto QOS (anywhere: it is encrypted; `-k` names it), and add the
line `3 ` + the contents of `sudo_key.pub` to `etc/sudo_allow` as a daemon:
from the build machine with `qosfs IMAGE put -g 2 FILE etc/sudo_allow`, or
on the machine from a program of clearance 2 or lower (`tools/probe.py`'s
`qos.run`, or `sudo -c 2` with a key that may grant 2).

## The system's key: sbin/sudokey

    sudokey [-c CLEARANCE] [-t TERMINAL] [-k KEYFILE]

Only for daemons (clearances 0 to 2). Makes a new Ed25519 key pair and a random
passphrase: three groups of four characters from 32 that can't be taken for
one another (A-Z without I and O, 2-9), 60 bits, from the module
`randomness`. The private key goes into KEYFILE (`/etc/sudo_key`) encrypted
with that passphrase; its public key is added to `etc/sudo_allow` (made if
missing, clearance 2) as one that may grant CLEARANCE (3). It refuses when KEYFILE is
there already, or when `etc/sudo_allow` is of a clearance sudod wouldn't use.

The passphrase is shown only on terminal TERMINAL (default 1, Alt+F2),
which is brought onto the screen, and stays there until the next restart.
**Never on terminal 0:** what is written there also goes to COM1 and into
the boot log in memory (`debug::print`, `debug::read_log`, read by `dmesg`).
Terminal 0 only gets "its passphrase is on terminal 1 (Alt+F2)". The text
reaches the terminal through `bin/cat` started on it, its input a stream of
`fs` (`fs::STREAMS`) that only sudokey's family sees.

**The install CD** that asks (`INSTALL=ask`, `Docs/Installer.md`) runs sudokey from
the installer, on terminal 1, where the passphrase is shown. The one without
questions (`tools/make_survey_disk.sh INSTALL=1`) runs
`/sbin/sudokey` in its survey script before the installer, so the key is in
the volume in memory that the installer copies onto the disk. The script
runs with clearance 1 there (the installer's raw disk calls, `Docs/Signing.md`),
so it starts sudokey with `place clearance 2 /sbin/sudokey`: `etc/sudo_allow`
is made of clearance 2, as on a machine where a daemon makes the key.

**More rounds than ssh-keygen.** The key file is readable by everyone (QOS
files are), so a short passphrase must be expensive to guess offline.
libssh's export always takes 16 bcrypt rounds (`pki_container_openssh.c`),
OpenSSH's default; sudokey writes the container itself
(`Src/user/sudokey/openssh_key.cpp`, from OpenSSH's `PROTOCOL.key`): libssh
exports the key unencrypted into memory, sudokey takes its private section,
pads it to AES's block, and encrypts it with aes256-ctr (OpenSSL's EVP)
under a key from libssh's own `bcrypt_pbkdf` with `ROUNDS` = 64 and a
random salt. One unlock takes about 0.6 s in QEMU with KVM (0.4 s for
`ssh-keygen -y` on the build machine); `ssh-keygen` and libssh read the file
as any other.

**Changing the passphrase:** `sudokey [-k KEYFILE]`, where a key is already, asks for the old one
and the new one twice (at least 10 characters), unlocks the key with the old
one and writes it again encrypted with the new one, with the same rounds.
The key pair stays, and so does `etc/sudo_allow`. The key file is of the
clearance the key grants (3), so it can be rewritten in that clearance: a caller of
less privilege (the console, clearance 4) has it done through sudo, which
`sudokey` starts itself (`sudo -c 3 -k KEYFILE /sbin/sudokey --store
KEYFILE`, the old passphrase and the new file on sudo's standard input),
so the passphrases are typed only once, without echo. That the key file
can be replaced by clearance 3 grants nothing: only the public keys in
`etc/sudo_allow` (clearance 2) count, and a replaced file only fails to unlock.

## The process

From typing `sudo -c 3 COMMAND` to the command's output: the passphrase
and the private key stay in sudo's own process, sudod only ever sees a
signature.

```mermaid
sequenceDiagram
    actor User
    participant sudo as sudo (caller's clearance, e.g. 5)
    participant key as /etc/sudo_key (encrypted, clearance 3)
    participant sudod as sbin/sudod (clearance 2)
    participant allow as etc/sudo_allow (clearance 2)
    participant cmd as COMMAND (granted clearance)

    User->>sudo: sudo -c 3 COMMAND
    sudo->>User: passphrase? (no echo)
    User->>sudo: passphrase
    sudo->>key: read the file
    Note over sudo: bcrypt (64 rounds, ~0.6 s) + AES-256-CTR:<br/>unlock the Ed25519 private key
    opt wrong passphrase: sudo ends here
        sudo->>User: wrong passphrase (exit 1)
    end
    sudo->>sudod: REQUEST: clearance 3, working directory, the command's words
    Note over sudod: 32 random bytes (randomness::fill),<br/>kept for this request only
    sudod->>sudo: CHALLENGE
    Note over sudo: sshsig_sign(prefix + challenge + request,<br/>namespace "qos-sudo", SHA-512)
    sudo->>sudod: SIGNATURE
    Note over sudod: the challenge is dropped: never valid again
    sudod->>allow: status: of clearance 2 or lower? then read it
    Note over sudod: sshsig_verify gives the signer's public key,<br/>looked up in the list: may it grant clearance 3?
    alt not listed, bad signature, clearance too high, list of the wrong clearance
        sudod->>sudo: REFUSED, why (after 1 s; closed after 3)
        sudo->>User: sudo: refused: why
    else granted
        Note over sudod: COMMAND: a bare name in /sbin, /bin or /data/bin,<br/>else its path; an executable file?
        sudod->>cmd: RUN COMMAND ARGUMENTS with clearance 3,<br/>its streams sudod's own
        sudod->>sudo: STARTED: clearance 3
        loop while the command runs
            User->>sudo: typed input
            sudo->>sudod: INPUT
            sudod->>cmd: into its input stream
            cmd->>sudod: output, errors
            sudod->>sudo: OUTPUT, ERRORS
            sudo->>User: on its own output and errors
        end
        cmd->>sudod: ends (exit code)
        sudod->>sudo: EXIT, the exit code
        sudo->>User: exits with that code
    end
```

What sudod checks before it starts anything, in order:

```mermaid
flowchart TD
    A[SIGNATURE arrives] --> B{a challenge was sent<br/>for this request?}
    B -- no --> R[REFUSED]
    B -- yes --> C[drop the challenge]
    C --> D{etc/sudo_allow exists,<br/>of clearance 2 or lower?}
    D -- no --> R
    D -- yes --> E{the same file, clearance and size<br/>after reading it?}
    E -- no --> R
    E -- yes --> F{sshsig_verify: a valid signature<br/>over prefix + challenge + request?}
    F -- no --> R
    F -- yes --> G{the signer's public key<br/>in the list?}
    G -- no --> R
    G -- yes --> H{the clearance asked for<br/>no higher than the key may grant?}
    H -- no --> R
    H -- yes --> P{COMMAND an executable file:<br/>a bare name in /sbin, /bin or /data/bin, else its path?}
    P -- no --> R
    P -- yes --> S[RUN COMMAND ARGUMENTS in that clearance,<br/>no shell: STARTED]
    R --> T[answer after 1 s;<br/>3 refusals: connection closed]
```

## The protocol

Over the local socket `sudod` (`fs::listen`, `fs::open_socket`,
`qos/modules/fs.h`), in frames: a kind (one byte), a length (four bytes,
least significant first) and the bytes (`Src/user/sudod/protocol.h`).

    sudo  -> REQUEST    clearance (0xFF: the most the key may grant), working directory, the command's words (each ending with a 0 byte)
    sudod -> CHALLENGE  32 random bytes (randomness::fill)
    sudo  -> SIGNATURE  sshsig_sign("qos-sudo request\0" + challenge + request, namespace "qos-sudo", SHA-512)
    sudod -> STARTED    the granted clearance; or REFUSED, why; or NOT_STARTED, sh's exit code (126/127) and why
    sudo  -> INPUT ..., INPUT_END
    sudod -> OUTPUT ..., ERRORS ..., EXIT (the exit code)

- The signature covers the challenge and the whole request (clearance,
  directory, command), so it can't be moved to another request, and a
  challenge is used once (dropped when a signature comes, whatever comes of
  it): no replays.
- sudod checks it with libssh's `sshsig_verify`, which gives the signer's
  public key, then looks that key up in `etc/sudo_allow` (`ssh_key_cmp`).
- A refusal is answered no sooner than a second after the signature came;
  after three refusals the connection is closed.
- sudod logs every grant and refusal on its output (terminal 0): the
  caller's program number and clearance, the key's comment, the clearance, the
  command. It never sees the passphrase.
- A frame is at most `fs::SOCKET_BUFFER` bytes.

The command is the program itself with its arguments (no shell), in the granted clearance, in an environment
group of its own (`userenv::offer`: sudod's variables, the caller's working
directory).

## Its standard streams

The command's streams must reach the caller, who may be on the console (a
terminal 0-7) or in an SSH session (a remote terminal of sshd's). What QOS
offers:

- **A terminal by number** (`run::Request::terminal`): a clearance-2 program may
  name terminals 0 to 7 (since 2026-12-30, for logins over SSH, remote ones
  too; when this was chosen, only their maker could). And sudod would have to trust the
  caller's word for which terminal is its own.
- **Passing descriptors** (`fs::send_passing`) passes local sockets,
  listeners and memory tokens, not a program's standard streams.
- **Relaying** through the socket: works for every caller.

sudod relays. It makes three streams of `fs` (`streams/sudo-P-N-in`, `-out`,
`-err`), holds its own end of each (`fs::hold`), starts the command with
them as its standard streams, and removes their names: the streams then live
as long as their ends. What the command writes, sudod reads and sends as
OUTPUT and ERRORS; INPUT goes into the input stream; INPUT_END lets go of
sudod's writing end, so the command reads the end. The exit code is sent
once the command and everything that could still write to its streams have
ended. If the caller goes away, sudod ends the command. sudo writes OUTPUT
to its own output and ERRORS to its errors; a terminal's typed lines
(`channels::available`) or a file's or pipe's bytes become INPUT.

What it gives up: the command's streams are not a terminal (a full-screen
program, or one that asks whether it has a terminal, sees a pipe); sudod
waits on the streams by looking at them every 10 ms while a command runs
(`fs::wait_sockets` waits for sockets, not streams); a running command takes
three of `fs::MOST_STREAMS` and three of `fs::MOST_HOLDS`.

## sudo kill (2026-12-24)

`sbin/kill NUMBER...` ends programs (QKernel's `END`: with every program
started from them, exit code 137). Alone, at clearance 3 to 9, it is refused
for every other program: QKernel lets a program end only what it started
itself, and `kill` starts nothing. `bin/ftasklist` runs `sudo kill` for a
program chosen in its list (`Docs/TasklistKill.md`). `sudo kill NUMBER...` isn't started as a
program in the granted clearance (clearance 3 may not end other families'
programs; only daemons may): `sbin/sudod`, a daemon, ends them itself,
only those running in the granted clearance or a less privileged one
(`programs::clearance`, opened to programs for this), and answers with
`kill`'s words and exit code (`Command::kill`, `commands.cpp`). Tested:
`kill` of another session's program refused ("sudo kill N"), `sudo kill` of
it ending, `sudo kill` of `sudod` (clearance 2, with a key for 3) refused
("has clearance 2, beyond what the key grants").

## Tests

Made on the build machine in `Output/ports/sudo/` (`setup.sh` makes
`test.img` from `Output/qos64.img` with the keys, `run.sh 'LINE'...` boots
it and runs each line with `bin/sh -c` through probed with clearance 4, or
`CLEARANCE=N`). With a key made by `ssh-keygen -t ed25519 -N 'test passphrase'`
listed for clearance 3:

| Run (clearance 4 unless said) | Result |
|---|---|
| `sudo -c 3 -k /etc/tk id < pw_ok` | `clearance=3`, exit 0 |
| the same from clearance 5 (sshd's) | `clearance=3` |
| without `-g` | `clearance=3` (the key's most) |
| wrong passphrase | `sudo: wrong passphrase`, exit 1, sudod not asked |
| a key not listed | refused: the key isn't listed |
| `-g 2` with a key for 3 | refused: may grant clearance 3 at most, not 2 |
| `etc/sudo_allow` of clearance 4 | refused: not 2 or lower: not used |
| `cat` with input after the passphrase | the input comes back |
| `ls /nothere` | its error on sudo's errors, exit code 1 |
| typed into the console's sh (clearance 4, `KEYS`) | the passphrase not echoed, `clearance=3`, the prompt back |

sudokey, run with clearance 2: `etc/sudo_key` of clearance 3, `etc/sudo_allow` of
clearance 2 with the public key, the passphrase on terminal 1 (a screenshot)
and nowhere in `serial.log`; `ssh-keygen -y -P PASSPHRASE -f` reads the key
on the host (aes256-ctr, bcrypt, 64 rounds); `sudo -c 3 id` with it gives
`clearance=3`. `sudokey` (changing) from clearance 4 (through sudo): the new passphrase
unlocks it (on QOS and with `ssh-keygen -y`), the old one no more, the
public key is the same. The install CD
(`ISO=... INSTALL=1 PAUSE=0 tools/make_survey_disk.sh`) runs sudokey before
the installer and shows the passphrase on terminal 1 only.

## Open

- The programs in `sbin/` (sudo, sudod, sshd, ...) are files of clearance 4, as
  the build puts every program: a program of clearance 4 could replace
  `sbin/sudo` (and catch passphrases) or `sbin/sudod` (which runs as a
  daemon at the next boot). Making the system's programs clearance 2 or lower
  is a choice of its own.
- Rewriting the key file is a truncate and a write, not a rename over the old
  file: an interruption between them loses the key (make it again with
  sudokey as a daemon).
- No terminal for the command (above); no per-key limits to commands.
