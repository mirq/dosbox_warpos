/*
 *  Copyright (C) 2002-2020  The DOSBox Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

/* WarpOS sound output through AHI, for the mixer (src/hardware/mixer.cpp).
 * Single-threaded: WOS_Audio_Pump(), called from the emulator's main loop,
 * asks the mixer callback for more sound whenever less than one block is
 * queued, so the mixer needs no lock. */

#ifndef DOSBOX_WOS_AUDIO_H
#define DOSBOX_WOS_AUDIO_H

#ifdef __cplusplus
extern "C" {
#endif

/* Fills len bytes of 16-bit stereo, native (big-endian) samples. */
typedef void (*WOS_AudioCallback)(void *userdata, unsigned char *stream, unsigned long len);

/* 0 on success; got_freq/got_frames are the rate and block size in use. */
int WOS_Audio_Open(unsigned long freq, unsigned long frames, WOS_AudioCallback cb, void *userdata,
                   unsigned long *got_freq, unsigned long *got_frames);
void WOS_Audio_Close(void);
/* Paused: the pump queues nothing and what is queued plays out. */
void WOS_Audio_Pause(int paused);
/* Cheap when nothing is needed: one cache-line flush and a load. */
void WOS_Audio_Pump(void);

#ifdef __cplusplus
}
#endif

#endif
