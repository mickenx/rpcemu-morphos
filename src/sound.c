/*
  RPCEmu - An Acorn system emulator

  Copyright (C) 2005-2010 Sarah Walker

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 2 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program; if not, write to the Free Software
  Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

/* Sound emulation */
#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "rpcemu.h"
#include "mem.h"
#include "iomd.h"
#include "vidc20.h"

#include "sound.h"

uint32_t soundaddr[4];
static uint32_t samplefreq = 41666;
int soundinited, soundlatch, soundcount;

/* Must be even, and at least the 2048 samples of the longest sound DMA buffer.
   Larger values delay the sound more, smaller ones make gaps more likely. */
#define BUFFERLENSAMPLES (2048)
#define START_BUFFERS (3) /**< Buffers to fill before starting to play, at most 3 */
#define BUFFERLENBYTES (BUFFERLENSAMPLES * 2)
static int16_t bigsoundbuffer[4][BUFFERLENSAMPLES]; /**< Temp store, used to buffer
                                                      data between the emulated sound
                                                       and platform */
static int bigsoundpos = 0;
static int bigsoundbufferhead = 0; // sound buffer being written to
static int bigsoundbuffertail = 0; // sound buffer being read from


/**
 * Called on program startup to initialise the sound system
 */
void
sound_init(void)
{
	/* Call the platform code to create a thread for handing sound updates */
	sound_thread_start();

	/* Call the platform specific code to start the audio playing */
	plt_sound_init(BUFFERLENBYTES);
}

/**
 * Called when the user turns the sound on via the GUI
 */
void
sound_restart(void)
{
	assert(config.soundenabled);

	/* Pass the call on to the platform specific code */
	plt_sound_restart();
}

/**
 * Called when the user turns the sound off via the GUI
 */
void
sound_pause(void)
{
	assert(!config.soundenabled);

	/* Pass the call on to the platform specific code */
	plt_sound_pause();
}

/**
 * Called when the VIDC registers controlling
 * sample frequency have changed
 *
 * @param newsamplefreq Sample frequency in Hz (e.g. 44100)
 */
void
sound_samplefreq_change(int newsamplefreq)
{
	if((uint32_t) newsamplefreq != samplefreq) {
		int i;
		/* to prevent queued data being played at the wrong frequency
		   blank it */
		for(i = 0; i < 4; i++) {
			memset(bigsoundbuffer[i], 0, BUFFERLENBYTES);
		}

		samplefreq = (uint32_t) newsamplefreq;
	}
}

/**
 * Copy data from the emulated sound data into a temp store.
 * Also generates sound interrupts.
 *
 * Called from gentimerirq (iomd.c)
 * @thread emulator
 */
void
sound_irq_update(void)
{
	const int sound_16bit = vidc_sound_16bit();
        uint32_t page,start,end,temp;
        int offset = (iomd.sndstat & IOMD_DMA_STATUS_BUFFER) << 1;
        int len;
        unsigned int c;

        // If bigsoundbufferhead is 1 less than bigsoundbuffertail, then
        // the buffer list is full.
        if (((bigsoundbufferhead + 1) & 3) == bigsoundbuffertail)
        {
                soundcount += 4000;
                return;
        }
        page  = soundaddr[offset] & 0xFFFFF000;
        start = soundaddr[offset] & 0xFF0;
        end   = (soundaddr[offset + 1] & 0xFF0) + 16;
        len   = (end - start) >> 2;
        soundlatch = (int) (((float) len / (float) samplefreq) * 2000000.0f);
        if (soundlatch < 4000) {
                /* Can't be faster than the 500 Hz this is called at */
                soundlatch = 4000;
        }

        iomd.irqdma.status |= IOMD_IRQDMA_SOUND_0;
        updateirqs();

        iomd.sndstat |= (IOMD_DMA_STATUS_INTERRUPT | IOMD_DMA_STATUS_OVERRUN);
        iomd.sndstat ^= IOMD_DMA_STATUS_BUFFER; /* Swap between buffer A and B */

        for (c = start; c < end; c += 4)
        {
                /* 8-bit (VIDC10 compatible) sound isn't supported, and
                   would be loud noise if played as 16-bit */
                temp = sound_16bit ? mem_phys_read32(page + c) : 0;
                bigsoundbuffer[bigsoundbufferhead][bigsoundpos++] = (temp & 0xFFFF); //^0x8000;
                bigsoundbuffer[bigsoundbufferhead][bigsoundpos++] = (temp >> 16); //&0x8000;
                if (bigsoundpos >= (BUFFERLENSAMPLES))
                {
                        bigsoundbufferhead++;
                        bigsoundbufferhead &= 3; /* if (bigsoundbufferhead > 3) { bigsoundbufferhead = 0; } */
                        bigsoundpos = 0;
                        sound_thread_wakeup();
                }
        }
}

/**
 * Copy data from the temp store into the platform specific output sound buffer.
 *
 * Called from gentimerirq (iomd.c), and when there is a new buffer.
 * @thread emulator
 */
void
sound_buffer_update(void)
{
	/* Start with some buffers in reserve, to have no gaps if we are delayed */
	if (((bigsoundbufferhead - bigsoundbuffertail) & 3) < START_BUFFERS && plt_sound_idle()) {
		return;
	}

	while (bigsoundbuffertail != bigsoundbufferhead) {
		if(plt_sound_buffer_free() >= (BUFFERLENBYTES)) {
			if (config.soundenabled) {
				plt_sound_buffer_play(samplefreq, (const char *) bigsoundbuffer[bigsoundbuffertail], BUFFERLENBYTES);  // write one buffer
			}

			bigsoundbuffertail++;
			bigsoundbuffertail &= 3; /* if (bigsoundbuffertail > 3) { bigsoundbuffertail = 0; } */
		} else {
			/* Still playing previous block of data, no need to fill it up yet */
			break;
		}
	}
}

