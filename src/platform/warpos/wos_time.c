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

#pragma pack(push,2)
#include <exec/types.h>
#include <devices/timer.h>
#include <powerpc/powerpc_protos.h>
#pragma pack(pop)

#include "wos_time.h"

extern struct Library *PowerPCBase;

static unsigned long long now_us(void) {
	struct timeval tv;
	GetSysTimePPC(&tv);
	return (unsigned long long)tv.tv_secs * 1000000ULL + tv.tv_micro;
}

static unsigned long long start_us;

unsigned long long WOS_GetMicroseconds(void) {
	if (!start_us) start_us = now_us();
	return now_us() - start_us;
}

unsigned long WOS_GetTicks(void) {
	if (!start_us) start_us = now_us();
	return (unsigned long)((now_us() - start_us) / 1000ULL);
}

void WOS_Delay(unsigned long ms) {
	const unsigned long long end = now_us() + (unsigned long long)ms * 1000ULL;
	while (now_us() < end) {}
}
