/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * MSX sound effects + the Hurrian Hymn on the General Instrument AY-3-8910 PSG
 * (address latch port 0xA0, data port 0xA1). Same API as the Adam's SN76489
 * player (src/adam/sound.h), which the shared TMS9918 layer (src/adam/main.c)
 * calls.
 *
 * The AY's 1.789773 MHz clock divided by 16*n gives the same pitch as the
 * SN76489's 3.579545 MHz / 32*n, so the period values carry over unchanged.
 * Volume runs the other way: 15 = loudest, 0 = silent.
 *
 * Register 7 (the mixer) also sets the direction of the AY's two I/O ports. On
 * the MSX port A (joystick in) must stay an input and port B (joystick select,
 * kana LED) an output, so bits 7..6 are always written as 1,0.
 */
#include <stdint.h>
#include <stdlib.h>     /* outp() */

#include "ur.h"
#include "sound.h"
#include "music.h"          /* the Hurrian Hymn melody data (shared) */

#define AY_ADDR 0xA0
#define AY_DATA 0xA1

#define MIX_IO   0x80       /* port A in, port B out */
#define MIX_NONE (MIX_IO | 0x3F)

/* Periods shared with the Adam's sfx (bigger n = lower pitch). */
#define N_C5  428u
#define N_E5  339u
#define N_G5  285u
#define N_C6  214u
#define N_A5  254u
#define N_C4  854u
#define N_LOW 600u

static void ay(unsigned char reg, unsigned char val)
{
    outp(AY_ADDR, reg);
    outp(AY_DATA, val);
}

/* Tone on channel A: 12-bit period n at volume vol (0-15). */
static void ay_tone(unsigned int n, unsigned char vol)
{
    ay(0, (unsigned char)(n & 0xFF));
    ay(1, (unsigned char)((n >> 8) & 0x0F));
    ay(8, vol);
    ay(7, (unsigned char)(MIX_NONE & ~0x01));   /* tone A on, all else off */
}

/* Noise on channel C: noise period p (1-31) at volume vol. */
static void ay_noise(unsigned char p, unsigned char vol)
{
    ay(6, p);
    ay(10, vol);
    ay(7, (unsigned char)(MIX_NONE & ~0x20));   /* noise C on, all else off */
}

void snd_silence(void)
{
    ay(8, 0); ay(9, 0); ay(10, 0);
    ay(7, MIX_NONE);
}

/* Crude busy-wait; `dur` units of ~12ms on a 3.58MHz Z80 (approximate). */
static void hold(unsigned char dur)
{
    volatile unsigned int i;
    unsigned char j;
    for (j = 0; j < dur; j++)
        for (i = 0; i < 7000u; i++) { /* spin */ }
}

static void note(unsigned int n, unsigned char dur)
{
    ay_tone(n, 12);
    hold(dur);
    ay(8, 0);
}

void sfx_roll(void)        /* dice rattle: a couple of white-noise bursts */
{
    unsigned char k;
    for (k = 0; k < 3; k++) {
        ay_noise(16, 11); hold(3);
        ay(10, 0);        hold(2);
    }
    snd_silence();
}

void sfx_move(void)        { note(N_G5, 3); }

void sfx_capture(void)     /* downward "whomp" + a noise thud */
{
    ay_tone(N_G5, 12); hold(3);
    ay_tone(N_LOW, 12); hold(4);
    ay_tone(N_C4, 11); hold(5);
    ay(8, 0);
    ay_noise(28, 9); hold(4); snd_silence();
}

void sfx_rosette(void)     { note(N_G5, 3); note(N_C6, 5); }

void sfx_score(void)       { note(N_C5, 4); note(N_E5, 4); note(N_G5, 6); }

void sfx_win(void)
{
    note(N_C5, 5); note(N_E5, 5); note(N_G5, 5); note(N_C6, 12);
    snd_silence();
}

void sfx_for_result(const ur_move_result *r)
{
    if      (r->won)      sfx_win();
    else if (r->captured) sfx_capture();
    else if (r->scored)   sfx_score();
    else if (r->rosette)  sfx_rosette();
    else                  sfx_move();
}

/* ---- title music: the Hurrian Hymn (B4..A5, n = 111860 / Hz) ------------- */
static const unsigned int hymn_ay[11] = {
    226, 214, 202, 190, 180, 170, 160, 151, 143, 135, 127
};

static void mdelay(unsigned int units)
{
    volatile unsigned int i;
    unsigned int j;
    for (j = 0; j < units; j++)
        for (i = 0; i < 240u; i++) { /* spin */ }
}

#define MSX_MUS_EIGHTH 28u

/* Wait `units` x ~10 ms. If `stop` is given it is polled every ~40 ms and the
 * wait ends early (returning 1) as soon as it returns nonzero. */
static unsigned char mdelay_until(unsigned int units, unsigned char (*stop)(void))
{
    unsigned int k = 0;
    while (units) {
        mdelay(1u);
        units--;
        if (stop && ++k == 4u) { k = 0; if (stop()) return 1; }
    }
    return 0;
}

/* Public ~10 ms-unit delay (see sound.h): the calibrated music timing. */
void adam_delay(unsigned int units) { mdelay(units); }

/* Same entry point the Adam layer calls (see src/adam/sound.h). */
unsigned char adam_music_note_until(unsigned char midi, unsigned char eighths,
                                    unsigned char (*stop)(void))
{
    unsigned int units = (unsigned int)eighths * MSX_MUS_EIGHTH;
    unsigned char hit;
    if (midi == MUSIC_REST) { snd_silence(); return mdelay_until(units, stop); }
    ay_tone(hymn_ay[midi - music_note_lo], 12);
    hit = mdelay_until(units - 6u, stop);
    ay(8, 0);
    if (hit) return 1;
    mdelay(6u);
    return 0;
}

void adam_music_note(unsigned char midi, unsigned char eighths)
{
    adam_music_note_until(midi, eighths, 0);
}
