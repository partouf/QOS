// Sound effects and music to /dev/dsp (OSS), without SDL or threads: each
// I_UpdateSound adds what is needed to stay AHEAD samples in front of what
// is heard. The music is i_oplmusic.c's, played on an emulated OPL2
// (dbopl.c); the OPL_ functions it calls are here.
//
// GPL version 2 or later, as the rest. From Chocolate Doom's i_sdlsound.c
// and opl_sdl.c.

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/soundcard.h>
#include <unistd.h>

#include "dbopl.h"
#include "opl.h"
#include "opl_queue.h"

#include "doomtype.h"
#include "i_sound.h"
#include "m_misc.h"
#include "w_wad.h"
#include "z_zone.h"

#define RATE 48000
#define AHEAD (RATE / 12)	// 83 ms
#define SLICE 256		// samples mixed at a time
#define CHANNELS 16
#define MUSIC_GAIN 4		// a Sound Blaster amplified the OPL too: as it comes it is far below the effects
#define PAIR 4			// bytes of a sample, left and right

// ---- /dev/dsp

static int dsp = -1;
static int users;		// effects, music
static int started;
static int gaps;		// how often it had run out

static boolean OpenDsp(void)
{
    int format = AFMT_S16_LE, channels = 2, rate = RATE;

    if (dsp == -1)
    {
        dsp = open("/dev/dsp", O_WRONLY);
        if (dsp == -1)
        {
            fprintf(stderr, "No sound: /dev/dsp: %s\n", strerror(errno));
            return false;
        }
        if (ioctl(dsp, SNDCTL_DSP_SETFMT, &format) == -1 || format != AFMT_S16_LE
         || ioctl(dsp, SNDCTL_DSP_CHANNELS, &channels) == -1 || channels != 2
         || ioctl(dsp, SNDCTL_DSP_SPEED, &rate) == -1 || rate != RATE)
        {
            fprintf(stderr, "No sound: /dev/dsp doesn't play 16 bits, stereo, %d Hz\n", RATE);
            close(dsp);
            dsp = -1;
            return false;
        }
    }
    ++users;
    return true;
}

static void CloseDsp(void)
{
    if (dsp != -1 && --users == 0)
    {
        close(dsp);
        dsp = -1;
        fprintf(stderr, "Sound: ran out %d times\n", gaps);
    }
}

// ---- The OPL2

static opl_callback_queue_t *callbacks;
static Chip chip;
static boolean has_music;
static int paused;
static uint64_t now, pause_offset;	// in samples times OPL_SECOND, so that nothing is rounded off

opl_init_result_t OPL_Init(unsigned int port_base)
{
    if (!OpenDsp())
    {
        return OPL_INIT_NONE;
    }
    callbacks = OPL_Queue_Create();
    DBOPL_InitTables();
    Chip__Chip(&chip);
    Chip__Setup(&chip, RATE);
    has_music = true;
    return OPL_INIT_OPL2;
}

void OPL_Shutdown(void)
{
    has_music = false;
    OPL_Queue_Destroy(callbacks);
    CloseDsp();
}

void OPL_SetSampleRate(unsigned int rate) {}
void OPL_WriteRegister(int reg, int value) { Chip__WriteReg(&chip, reg, value); }

void OPL_InitRegisters(int opl3)
{
    int r;

    // as Doom does, also where there are no registers
    for (r = OPL_REGS_LEVEL; r <= OPL_REGS_LEVEL + OPL_NUM_OPERATORS; ++r)
        OPL_WriteRegister(r, 0x3f);
    for (r = OPL_REGS_ATTACK; r <= OPL_REGS_WAVEFORM + OPL_NUM_OPERATORS; ++r)
        OPL_WriteRegister(r, 0x00);
    for (r = 1; r < OPL_REGS_LEVEL; ++r)
        OPL_WriteRegister(r, 0x00);
    OPL_WriteRegister(OPL_REG_WAVEFORM_ENABLE, 0x20);
    OPL_WriteRegister(OPL_REG_FM_MODE, 0x40);
}

static uint64_t MusicTime(void) { return (now - pause_offset) / RATE; }	// microseconds

void OPL_SetCallback(uint64_t us, opl_callback_t callback, void *data)
{
    OPL_Queue_Push(callbacks, callback, data, MusicTime() + us);
}

void OPL_AdjustCallbacks(float factor) { OPL_Queue_AdjustCallbacks(callbacks, MusicTime(), factor); }
void OPL_ClearCallbacks(void) { OPL_Queue_Clear(callbacks); }
void OPL_Lock(void) {}		// one thread
void OPL_Unlock(void) {}
void OPL_SetPaused(int is_paused) { paused = is_paused; }

static void AddMusic(int *mixed, int count)
{
    static Bit32s made[SLICE];

    while (count > 0)
    {
        opl_callback_t callback;
        void *data;
        int part = count, i;

        while (!paused && !OPL_Queue_IsEmpty(callbacks) && OPL_Queue_Peek(callbacks) <= MusicTime()
            && OPL_Queue_Pop(callbacks, &callback, &data))
        {
            callback(data);
        }
        if (!paused && !OPL_Queue_IsEmpty(callbacks))
        {
            uint64_t until = ((OPL_Queue_Peek(callbacks) - MusicTime()) * RATE + OPL_SECOND - 1) / OPL_SECOND;
            if (until < 1) until = 1;
            if (until < (uint64_t) part) part = until;
        }
        Chip__GenerateBlock2(&chip, part, made);
        for (i = 0; i < part; ++i)
        {
            mixed[i * 2] += made[i] * MUSIC_GAIN;
            mixed[i * 2 + 1] += made[i] * MUSIC_GAIN;
        }
        now += part * OPL_SECOND;
        if (paused) pause_offset += part * OPL_SECOND;
        mixed += part * 2;
        count -= part;
    }
}

// ---- Effects

typedef struct
{
    const byte *samples;	// 8 bits, unsigned; NULL: silent
    unsigned int length;
    unsigned int at, part;	// which, and how far to the next in 1/65536
    unsigned int step;		// 65536 times its rate over RATE
    int left, right;		// 0 to 254
} channel_t;

static channel_t channels[CHANNELS];
static boolean has_effects, use_prefix;

static void AddEffects(int *mixed, int count)
{
    int c, i;

    for (c = 0; c < CHANNELS; ++c)
    {
        channel_t *one = &channels[c];

        for (i = 0; i < count && one->samples != NULL; ++i)
        {
            int from = one->samples[one->at] - 128;
            int to = one->at + 1 < one->length ? one->samples[one->at + 1] - 128 : 0;
            int sample = from * 256 + (((to - from) * (int) (one->part >> 4)) >> 4);	// of 16 bits

            mixed[i * 2] += sample * one->left / 255;
            mixed[i * 2 + 1] += sample * one->right / 255;
            one->part += one->step;
            one->at += one->part >> 16;
            one->part &= 0xFFFF;
            if (one->at >= one->length) one->samples = NULL;
        }
    }
}

// ---- Both

static void Update(void)
{
    int waiting = 0, needed;

    if (dsp == -1 || ioctl(dsp, SNDCTL_DSP_GETODELAY, &waiting) == -1)
    {
        return;
    }
    if (started && waiting == 0) ++gaps;
    for (needed = AHEAD - waiting / PAIR; needed > 0; needed -= SLICE)
    {
        int mixed[SLICE * 2] = {0}, i;
        short out[SLICE * 2];

        if (has_effects) AddEffects(mixed, SLICE);
        if (has_music) AddMusic(mixed, SLICE);
        for (i = 0; i < SLICE * 2; ++i)
        {
            out[i] = mixed[i] > 32767 ? 32767 : mixed[i] < -32768 ? -32768 : mixed[i];
        }
        if (write(dsp, out, sizeof out) != sizeof out)
        {
            fprintf(stderr, "Sound stops: /dev/dsp: %s\n", strerror(errno));
            close(dsp);
            dsp = -1;
            return;
        }
        started = 1;
    }
}

// For i_oplmusic.c's module, without effects
void I_OSS_Poll(void)
{
    if (!has_effects) Update();
}

static boolean Init(boolean use_sfx_prefix)
{
    use_prefix = use_sfx_prefix;
    has_effects = OpenDsp();
    return has_effects;
}

static void Shutdown(void)
{
    has_effects = false;
    CloseDsp();
}

static int GetSfxLumpNum(sfxinfo_t *sfx)
{
    char name[16];

    if (sfx->link != NULL) sfx = sfx->link;
    snprintf(name, sizeof name, use_prefix ? "ds%s" : "%s", sfx->name);
    return W_GetNumForName(name);
}

static void UpdateSoundParams(int channel, int vol, int sep)
{
    if (channel < 0 || channel >= CHANNELS) return;
    channels[channel].left = (254 - sep) * vol / 127;
    channels[channel].right = sep * vol / 127;
}

static int StartSound(sfxinfo_t *sfx, int channel, int vol, int sep)
{
    const byte *data;
    unsigned int size, length, rate;

    if (channel < 0 || channel >= CHANNELS) return -1;
    size = W_LumpLength(sfx->lumpnum);
    data = W_CacheLumpNum(sfx->lumpnum, PU_STATIC);	// stays: there are few
    // 3, the rate, the number of samples with 16 of padding on both sides
    if (size < 8 || data[0] != 3 || data[1] != 0) return -1;
    rate = data[2] | data[3] << 8;
    length = data[4] | data[5] << 8 | data[6] << 16 | (unsigned int) data[7] << 24;
    if (length > size - 8 || length <= 48 || rate == 0) return -1;

    channels[channel] = (channel_t) {data + 8 + 16, length - 32, 0, 0, (unsigned int) ((uint64_t) rate * 65536 / RATE), 0, 0};
    UpdateSoundParams(channel, vol, sep);
    return channel;
}

static void StopSound(int channel)
{
    if (channel >= 0 && channel < CHANNELS) channels[channel].samples = NULL;
}

static boolean SoundIsPlaying(int channel)
{
    return channel >= 0 && channel < CHANNELS && channels[channel].samples != NULL;
}

static snddevice_t devices[] = {SNDDEVICE_SB, SNDDEVICE_PAS, SNDDEVICE_GUS, SNDDEVICE_WAVEBLASTER, SNDDEVICE_SOUNDCANVAS, SNDDEVICE_AWE32};

sound_module_t sound_oss_module =
{
    devices, sizeof devices / sizeof *devices,
    Init, Shutdown, GetSfxLumpNum, Update, UpdateSoundParams, StartSound, StopSound, SoundIsPlaying, NULL,
};
