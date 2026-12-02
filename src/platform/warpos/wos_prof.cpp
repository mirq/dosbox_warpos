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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dosbox.h"
#include "cpu.h"
#include "timer.h"
#include "wos_prof.h"

unsigned long long wos_prof_acc[WOS_PROF_COUNT];
unsigned long wos_prof_frames;
unsigned long wos_prof_ticks;
int wos_prof_on = -1;
extern "C" unsigned long wos_sig_ppc, wos_sig_68k;
void CPU_Dynrec_ProfLine(FILE *f);	/* core_dynrec.cpp */

static const char *const wos_prof_names[WOS_PROF_COUNT] = {
	"cpu", "pic", "events", "ticks", "sleep", "startupd", "endupd", "palette",
	"dyntrans", "dynnormal", "memslow"
};

extern "C" void WOS_PCProf_Poll(void);	/* wos_pcprof.c */

void WOS_Prof_Poll(void) {
	static Bit32u last_ms;
	static unsigned long long last_tb;
	if (wos_prof_on < 0) {
		const char *e = getenv("WOS_PROF");
		wos_prof_on = (e && e[0] == '1') ? 1 : 0;
		last_ms = GetTicks();
		last_tb = WOS_TimeBase();
		return;
	}
	if (!wos_prof_on) return;
	const Bit32u now_ms = GetTicks();
	if (now_ms - last_ms < 1000) return;
	WOS_PCProf_Poll();	/* needs WOS_PROF 1 */

	const unsigned long long now_tb = WOS_TimeBase();
	const double total = (double)(now_tb - last_tb);
	/* WOS_PROF_FILE, default T:dbprof.txt; a disk file survives a hang. */
	const char *path = getenv("WOS_PROF_FILE");
	FILE *f = fopen(path && *path ? path : "T:dbprof.txt", "a");
	if (f) {
		/* emu = emulated ms per real second (1000 = full speed); kcyc =
		 * thousands of emulated cycles per real second. */
		const double secs = (double)(now_ms - last_ms) / 1000.0;
		fprintf(f, "%lums tb=%.0f/s frames=%lu cycles=%ld emu=%.0f kcyc=%.0f |",
		        (unsigned long)(now_ms - last_ms),
		        total * 1000.0 / (double)(now_ms - last_ms),
		        wos_prof_frames, (long)CPU_CycleMax,
		        (double)wos_prof_ticks / secs,
		        (double)wos_prof_ticks * (double)CPU_CycleMax / secs / 1000.0);
		for (int i = 0; i < WOS_PROF_COUNT; i++)
			fprintf(f, " %s=%.1f%%", wos_prof_names[i], total > 0 ? 100.0 * (double)wos_prof_acc[i] / total : 0.0);
		fprintf(f, " sig=%lu/%lu\n", wos_sig_ppc, wos_sig_68k);
#if C_DYNREC
		CPU_Dynrec_ProfLine(f);
#endif
		fclose(f);
	}
	memset(wos_prof_acc, 0, sizeof(wos_prof_acc));
	wos_prof_frames = 0;
	wos_prof_ticks = 0;
	last_ms = now_ms;
	last_tb = WOS_TimeBase();
}
