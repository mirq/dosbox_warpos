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

/* Native WarpOS key mapper, replacing src/gui/sdl_mapper.cpp: Amiga raw keys
 * go straight to the emulated keyboard, and the hotkeys DOSBox registers with
 * MAPPER_AddHandler work as with the SDL mapper's default bindings (mod1 =
 * Ctrl, mod2 = Alt; a key whose handler's modifiers are all held runs the
 * handler and is not passed to DOS). The bindings are fixed: there is no
 * mapper editor and no mapper file. No joystick support yet. */

#include <string.h>

#include "dosbox.h"
#include "keyboard.h"
#include "mapper.h"
#include "setup.h"
#include "video.h"

#define RAW_COUNT 0x80
#define QUAL_CONTROL 0x0008	/* IEQUALIFIER_CONTROL */
#define QUAL_ALT     0x0030	/* IEQUALIFIER_LALT | IEQUALIFIER_RALT */

bool autofire = false;	/* joystick.cpp */

/* Amiga raw key -> PC key. 0x4B and 0x5F (Help) stand in for F11 and F12,
 * which Amiga keyboards lack; 0x6D-0x6F, 0x70/0x71 are the PC-style keys of
 * later Amiga keyboards. */
static const KBD_KEYS rawkeys[RAW_COUNT] = {
	/* 0x00 */ KBD_grave, KBD_1, KBD_2, KBD_3, KBD_4, KBD_5, KBD_6, KBD_7,
	/* 0x08 */ KBD_8, KBD_9, KBD_0, KBD_minus, KBD_equals, KBD_backslash, KBD_NONE, KBD_kp0,
	/* 0x10 */ KBD_q, KBD_w, KBD_e, KBD_r, KBD_t, KBD_y, KBD_u, KBD_i,
	/* 0x18 */ KBD_o, KBD_p, KBD_leftbracket, KBD_rightbracket, KBD_NONE, KBD_kp1, KBD_kp2, KBD_kp3,
	/* 0x20 */ KBD_a, KBD_s, KBD_d, KBD_f, KBD_g, KBD_h, KBD_j, KBD_k,
	/* 0x28 */ KBD_l, KBD_semicolon, KBD_quote, KBD_backslash, KBD_NONE, KBD_kp4, KBD_kp5, KBD_kp6,
	/* 0x30 */ KBD_extra_lt_gt, KBD_z, KBD_x, KBD_c, KBD_v, KBD_b, KBD_n, KBD_m,
	/* 0x38 */ KBD_comma, KBD_period, KBD_slash, KBD_NONE, KBD_kpperiod, KBD_kp7, KBD_kp8, KBD_kp9,
	/* 0x40 */ KBD_space, KBD_backspace, KBD_tab, KBD_kpenter, KBD_enter, KBD_esc, KBD_delete, KBD_insert,
	/* 0x48 */ KBD_pageup, KBD_pagedown, KBD_kpminus, KBD_f11, KBD_up, KBD_down, KBD_right, KBD_left,
	/* 0x50 */ KBD_f1, KBD_f2, KBD_f3, KBD_f4, KBD_f5, KBD_f6, KBD_f7, KBD_f8,
	/* 0x58 */ KBD_f9, KBD_f10, KBD_numlock, KBD_scrolllock, KBD_kpdivide, KBD_kpmultiply, KBD_kpplus, KBD_f12,
	/* 0x60 */ KBD_leftshift, KBD_rightshift, KBD_capslock, KBD_leftctrl, KBD_leftalt, KBD_rightalt, KBD_NONE, KBD_NONE,
	/* 0x68 */ KBD_NONE, KBD_NONE, KBD_NONE, KBD_NONE, KBD_NONE, KBD_printscreen, KBD_pause, KBD_f12,
	/* 0x70 */ KBD_home, KBD_end, KBD_NONE, KBD_NONE, KBD_NONE, KBD_NONE, KBD_NONE, KBD_NONE,
	/* 0x78 */ KBD_NONE, KBD_NONE, KBD_NONE, KBD_NONE, KBD_NONE, KBD_NONE, KBD_NONE, KBD_NONE
};

#define RAW_CAPSLOCK 0x62

/* The raw keys a MapKeys hotkey can be pressed with. */
static bool mapkey_matches(MapKeys key, int raw) {
	switch (key) {
	case MK_f1: case MK_f2: case MK_f3: case MK_f4: case MK_f5:
	case MK_f6: case MK_f7: case MK_f8: case MK_f9: case MK_f10:
		return raw == 0x50 + (key - MK_f1);
	case MK_f11: return raw == 0x4B;
	case MK_f12: return raw == 0x5F || raw == 0x6F;
	case MK_return: return raw == 0x44;
	case MK_kpminus: return raw == 0x4A;
	case MK_scrolllock: return raw == 0x5B;
	case MK_printscreen: return raw == 0x6D;
	case MK_pause: return raw == 0x6E;
	case MK_home: return raw == 0x70;
	}
	return false;
}

struct Hotkey {
	MAPPER_Handler *handler;
	MapKeys key;
	Bitu mods;
};

#define MAX_HOTKEYS 64
static Hotkey hotkeys[MAX_HOTKEYS];
static int nhotkeys;

static MAPPER_Handler *held_handler[RAW_COUNT];	/* the hotkey a held key ran */
static bool held_key[RAW_COUNT];				/* passed to DOS and still down */

void MAPPER_AddHandler(MAPPER_Handler * handler,MapKeys key,Bitu mods,char const * const /*eventname*/,char const * const /*buttonname*/) {
	for (int i = 0; i < nhotkeys; i++)
		if (hotkeys[i].handler == handler) return;	/* registered again on a restart */
	if (nhotkeys == MAX_HOTKEYS) return;
	hotkeys[nhotkeys].handler = handler;
	hotkeys[nhotkeys].key = key;
	hotkeys[nhotkeys].mods = mods;
	nhotkeys++;
}

bool MAPPER_RawKeyIsPause(int code) {
	return mapkey_matches(MK_pause, code & 0x7f);
}

/* From wos_main.cpp: one IDCMP_RAWKEY (no repeats). */
void MAPPER_HandleRawKey(int code, bool pressed, unsigned qual) {
	const int raw = code & 0x7f;
	if (pressed) {
		Bitu held = 0;
		if (qual & QUAL_CONTROL) held |= MMOD1;
		if (qual & QUAL_ALT) held |= MMOD2;
		/* The hotkey with the most modifiers, all held, wins. */
		Hotkey *best = 0;
		for (int i = 0; i < nhotkeys; i++) {
			Hotkey &h = hotkeys[i];
			if ((h.mods & held) != h.mods || !mapkey_matches(h.key, raw)) continue;
			if (!best || h.mods > best->mods) best = &h;
		}
		if (best && best->mods) {
			held_handler[raw] = best->handler;
			best->handler(true);	/* may not return (shutdown) */
			return;
		}
	} else if (held_handler[raw]) {
		MAPPER_Handler *h = held_handler[raw];
		held_handler[raw] = 0;
		h(false);
		return;
	}
	const KBD_KEYS k = rawkeys[raw];
	if (k == KBD_NONE) return;
	if (raw == RAW_CAPSLOCK) {
		/* The Amiga Caps Lock key latches: down when it switches on, up
		 * when it switches off. A PC sees a full press for each. */
		KEYBOARD_AddKey(k, true);
		KEYBOARD_AddKey(k, false);
		return;
	}
	held_key[raw] = pressed;
	KEYBOARD_AddKey(k, pressed);
}

void MAPPER_LosingFocus(void) {
	for (int raw = 0; raw < RAW_COUNT; raw++) {
		if (held_key[raw]) {
			held_key[raw] = false;
			KEYBOARD_AddKey(rawkeys[raw], false);
		}
		if (held_handler[raw]) {
			MAPPER_Handler *h = held_handler[raw];
			held_handler[raw] = 0;
			h(false);
		}
	}
}

void MAPPER_Run(bool /*pressed*/) {
}

void MAPPER_RunInternal() {
	LOG_MSG("MAPPER: the key mapper editor is not available on WarpOS");
}

void MAPPER_Init(void) {
}

void MAPPER_StartUp(Section * /*sec*/) {
}

void MAPPER_UpdateJoysticks(void) {
}
