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

/* AHI output as OpenSWOS's audio_wos.c and the Quake ports do it: one
 * dynamic sample, a ring that AHI loops for ever on one channel, and an
 * AHIET_CHANNELINFO hook (68k code, AHI calls it on its own side) that leaves
 * the play offset in memory. The PPC writes ahead of it and writes the cache
 * lines back (dcbf: the 68k does not snoop the PPC's data cache), so playing
 * sound costs no 68k call at all once it is running. */

#include <string.h>

#pragma pack(push,2)
#include <exec/types.h>
#include <exec/memory.h>
#include <utility/hooks.h>
#include <proto/exec.h>
#include <devices/ahi.h>
#include <proto/ahi.h>
#pragma pack(pop)

#include "wos_audio.h"

/* The hook, as 68k code: hook->h_Data = info->ahieci_Offset[0]; return 0;
 *   movem.l a2,-(sp); movea.l a0,a2; move.l 12(a1),d0; move.l d0,16(a2);
 *   moveq #0,d0; movea.l (sp)+,a2; rts */
static unsigned short hook_code[] = {
	0x48e7, 0x0020, 0x2448, 0x2029, 0x000c, 0x2540, 0x0010, 0x7000, 0x245f, 0x4e75
};

#pragma pack(push,2)
struct ChannelInfo {
	struct AHIEffChannelInfo cinfo;
	ULONG x[1];		/* ahieci_Offset[] for the one channel */
};
#pragma pack(pop)

#define RING_FRAMES 16384	/* 0.74 s at 22,050 Hz; a power of two */
#define FRAME_BYTES 4		/* 16-bit stereo */
#define CHUNK_FRAMES 256	/* asked from the mixer at a time */

struct Library *AHIBase;
static struct MsgPort *port;
static struct AHIRequest *req;
static int dev_open;
static struct AHIAudioCtrl *ctrl;
static int sound_loaded;
static int effect_on;
static struct ChannelInfo info;
static struct Hook hook;
static short *ring;
static unsigned long write_pos;	/* frames written, ever; & (RING_FRAMES-1) indexes */
static unsigned long lead;		/* frames to keep queued */
static WOS_AudioCallback callback;
static void *cb_data;
static int is_open, paused;
static short chunk[CHUNK_FRAMES * 2];

static void flush_range(const void *addr, unsigned long len) {
	unsigned long p = (unsigned long)addr & ~31UL;
	const unsigned long end = (unsigned long)addr + len;
	for (; p < end; p += 32)
		__asm__ __volatile__("dcbf 0,%0" : : "r"(p) : "memory");
	__asm__ __volatile__("sync" : : : "memory");
}

/* Where AHI is playing, in frames into the ring. */
static unsigned long play_frame(void) {
	flush_range(&hook.h_Data, sizeof(hook.h_Data));
	return (unsigned long)*(void * volatile *)&hook.h_Data & (RING_FRAMES - 1);
}

/* Frames written and not yet played. A writer that fell behind (the emulator
 * stalled longer than the ring) restarts one lead ahead of the player. */
static unsigned long ahead(void) {
	const unsigned long p = play_frame(), w = write_pos & (RING_FRAMES - 1);
	unsigned long d = (w - p) & (RING_FRAMES - 1);
	if (d > RING_FRAMES / 2) {
		write_pos = (write_pos & ~(unsigned long)(RING_FRAMES - 1)) + ((p + lead / 2) & (RING_FRAMES - 1));
		d = lead / 2;
	}
	return d;
}

static void queue(const short *pcm, unsigned long frames) {
	const unsigned long w = write_pos & (RING_FRAMES - 1);
	unsigned long first = RING_FRAMES - w;
	if (first > frames) first = frames;
	memcpy(ring + w * 2, pcm, first * FRAME_BYTES);
	flush_range(ring + w * 2, first * FRAME_BYTES);
	if (frames > first) {
		memcpy(ring, pcm + first * 2, (frames - first) * FRAME_BYTES);
		flush_range(ring, (frames - first) * FRAME_BYTES);
	}
	write_pos += frames;
}

void WOS_Audio_Pump(void) {
	unsigned long have;
	if (!is_open || paused) return;
	have = ahead();
	while (have < lead) {
		unsigned long n = lead - have;
		if (n > CHUNK_FRAMES) n = CHUNK_FRAMES;
		callback(cb_data, (unsigned char *)chunk, n * FRAME_BYTES);
		queue(chunk, n);
		have += n;
	}
}

void WOS_Audio_Pause(int on) {
	paused = on;
}

void WOS_Audio_Close(void) {
	if (ctrl) {
		if (effect_on) {
			info.cinfo.ahie_Effect = AHIET_CHANNELINFO | AHIET_CANCEL;
			AHI_SetEffect(&info, ctrl);
			effect_on = 0;
		}
		AHI_ControlAudio(ctrl, AHIC_Play, FALSE, TAG_END);
		if (sound_loaded) {
			AHI_UnloadSound(0, ctrl);
			sound_loaded = 0;
		}
		AHI_FreeAudio(ctrl);
		ctrl = NULL;
	}
	if (ring) {
		FreeVec(ring);
		ring = NULL;
	}
	if (dev_open) {
		CloseDevice((struct IORequest *)req);
		dev_open = 0;
	}
	if (req) {
		DeleteIORequest((struct IORequest *)req);
		req = NULL;
	}
	if (port) {
		DeleteMsgPort(port);
		port = NULL;
	}
	AHIBase = NULL;
	is_open = 0;
}

int WOS_Audio_Open(unsigned long freq, unsigned long frames, WOS_AudioCallback cb, void *userdata,
                   unsigned long *got_freq, unsigned long *got_frames) {
	struct AHISampleInfo sample;
	if (freq < 8000 || freq > 48000) freq = 22050;
	/* The mixer's block size is the lead kept queued: that much latency, and
	 * that much slack for a slow emulated frame. */
	if (frames < 512) frames = 512;
	if (frames > RING_FRAMES / 4) frames = RING_FRAMES / 4;

	if (!(port = CreateMsgPort())) goto fail;
	if (!(req = (struct AHIRequest *)CreateIORequest(port, sizeof(struct AHIRequest)))) goto fail;
	req->ahir_Version = 4;
	if (OpenDevice((CONST_STRPTR)AHINAME, AHI_NO_UNIT, (struct IORequest *)req, 0) != 0) goto fail;
	dev_open = 1;
	AHIBase = (struct Library *)req->ahir_Std.io_Device;
	ctrl = AHI_AllocAudio(AHIA_AudioID, AHI_DEFAULT_ID,
	                      AHIA_MixFreq, (ULONG)freq,
	                      AHIA_Channels, 1,
	                      AHIA_Sounds, 1,
	                      TAG_END);
	if (!ctrl) goto fail;
	ring = (short *)AllocVec(RING_FRAMES * FRAME_BYTES, MEMF_PUBLIC | MEMF_CLEAR);
	if (!ring) goto fail;
	flush_range(ring, RING_FRAMES * FRAME_BYTES);
	sample.ahisi_Type = AHIST_S16S;
	sample.ahisi_Address = ring;
	sample.ahisi_Length = RING_FRAMES;
	if (AHI_LoadSound(0, AHIST_DYNAMICSAMPLE, &sample, ctrl) != 0) goto fail;
	sound_loaded = 1;
	if (AHI_ControlAudio(ctrl, AHIC_Play, TRUE, TAG_END) != 0) goto fail;

	hook.h_Entry = (HOOKFUNC)hook_code;
	hook.h_Data = 0;
	info.cinfo.ahie_Effect = AHIET_CHANNELINFO;
	info.cinfo.ahieci_Func = &hook;
	info.cinfo.ahieci_Channels = 1;
	flush_range(hook_code, sizeof(hook_code));
	flush_range(&hook, sizeof(hook));
	flush_range(&info, sizeof(info));
	AHI_Play(ctrl,
	         AHIP_BeginChannel, 0,
	         AHIP_Freq, (ULONG)freq,
	         AHIP_Vol, 0x10000,
	         AHIP_Pan, 0x8000,
	         AHIP_Sound, 0,
	         AHIP_EndChannel, 0,
	         TAG_END);
	AHI_SetEffect(&info, ctrl);
	effect_on = 1;

	callback = cb;
	cb_data = userdata;
	lead = frames;
	write_pos = lead / 2;	/* start half a lead ahead of the player */
	paused = 1;
	is_open = 1;
	*got_freq = freq;
	*got_frames = frames;
	return 0;
fail:
	WOS_Audio_Close();
	return -1;
}
