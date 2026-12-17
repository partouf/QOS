# Sound

Built since 2026-12-16, measured in QEMU, heard on the E-350's TV over HDMI.

## The module `hdaudio`

Intel's HD Audio controllers (`Src/modules/hdaudio/`, interface
`qos/modules/hdaudio.h`): the board's own sound and a GPU's, for HDMI, are the
same to it. Samples are 16 bits, stereo, 48 kHz: `hdaudio::write(output,
samples)` takes what fits (about a third of a second waits at most),
`hdaudio::waiting` says how much isn't played yet. One program at a time plays
on an output.

| File | What |
|---|---|
| `controller.cpp` | reset, commands to the sound chip (a ring each for commands and answers), one stream of samples |
| `codec.cpp` | the sound chip: a net of widgets; from every pin that is wired a way to a converter, switched and loud |
| `outputs.cpp` | the buffer the controller goes round in all the time: 64KB; what it has played is made silent, so without new samples there is silence |

No interrupts: the boot processor's loop looks at least every 10 ms. Some of
these controllers don't look into the processor's caches, so what is shared is
flushed (`sync`).

In QEMU: `-audiodev wav,id=a,path=FILE -device intel-hda -device
hda-output,audiodev=a` records what is played. A tone of 440 Hz for 2 s comes
out as 440.0 Hz, 2.00 s, without gaps.

## HDMI (`radeon`, `hdmi.cpp`)

The controller alone isn't heard: the GPU has to send the samples along with
the picture. The E-350's firmware uses the cable as DVI, which has no sound.
`radeon::sound_on` (Linux's `evergreen_hdmi.c`, for "DCE 4.1"):

1. the sound's clock as a share of the picture's (48000/74250 for 720p);
2. the packets: the sound's clock for the receiver (cycles and samples), what
   the picture is ("AVI InfoFrame"), the channels;
3. the card's sound controller enabled (`0x5E78`);
4. the output from DVI to HDMI: bits 12 to 14 of `0x7000` (plus the output's
   offset) from 2 to 3, and `0x720C` from 1 to 0. Linux has the card's BIOS do
   this; the two registers are from its table 4 (`DIGxEncoderControl`),
   disassembled.

`radeon::sound_off` goes back to DVI. The signal must be one of
`hdmi_packets.h` (720p, 1080p, 576p, 480p).

On the E-350: `1002:1314`, codec `1002AA01`, HDMI; `1002:4383`, codec
`10EC0888` (Realtek ALC888), three jacks.

## Which output, and Linux programs

`hdaudio::CHOSEN` is the output programs play on: the jacks, or after
`hdaudio::choose` another one. `sound hdmi` in `etc/display.conf` switches HDMI
sound on at boot and chooses it (the module `startup`); without such a card
the jacks stay chosen.

**The volume** (`hdaudio::set_volume`, 0 to 100, and `set_muted`; open to
programs; the keyboard's keys through the module `hotkeys`, `audioctl`) is for all that is
played. HDMI has none in the sound chip, so the samples are multiplied: by the
square of the volume, as 50 then sounds about half as loud. What waits in the
buffer is kept as it was written too, and done again when the volume changes,
so it is heard at once instead of after a third of a second; only the last
4 KB (21 ms) before the controller stays. It is 100 after each boot. Checked in
QEMU with a recorded tone (11007 high at 100, 2751 at 50, 440 at 20), heard on
the E-350.

**`/dev/dsp`** (OSS) for Linux programs is all in `bin/linux` (`sound.cpp`): the
`SNDCTL_DSP_` calls for rate, format (8 or 16 bits), channels, room and
delay; `write` waits until all is taken. Other rates are changed to 48 kHz,
straight lines between the samples, with whole numbers only. `RESET` drops
nothing: at most a third of a second plays on. There is no `/dev/mixer`.

mplayer (`LinuxGraphics.md`) plays with sound and keeps the picture with it: the
clip of 854x480 with MP3, three times 8 s, takes 25.2 s on the E-350, 13.6 s
of it CPU time.

Doom (`ports/fbdoom/`) has effects and music. fbDOOM had its sound drivers taken
out; `i_sound_oss.c` mixes the effects and the music, without threads: at every
round of the game it fills `/dev/dsp` up to 83 ms ahead. The music is the
score in `doom1.wad`, played by Chocolate Doom's `i_oplmusic.c` on its emulated
OPL2, the AdLib's chip (`dbopl.c`). It is made four times as loud: as it comes
from the emulator it can't be heard next to the effects. Heard on the
E-350.
