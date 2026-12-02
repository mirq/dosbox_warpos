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

/* WarpOS clock for DOSBox's GetTicks() and its idle waits, from
 * GetSysTimePPC (a PPC-native call, no 68k context switch). */

#ifndef DOSBOX_WOS_TIME_H
#define DOSBOX_WOS_TIME_H

#ifdef __cplusplus
extern "C" {
#endif

/* Microseconds since the first call. */
unsigned long long WOS_GetMicroseconds(void);

/* Milliseconds since the first call. */
unsigned long WOS_GetTicks(void);

/* Waits ms milliseconds by polling the clock: WaitTime() wakes on a coarse
 * scheduler tick and oversleeps by up to 16 ms, which the emulator's 1 ms
 * pacing cannot take. */
void WOS_Delay(unsigned long ms);

#ifdef __cplusplus
}
#endif

#endif
