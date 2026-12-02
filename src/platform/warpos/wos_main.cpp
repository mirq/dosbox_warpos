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

/* Native WarpOS frontend, replacing src/gui/sdlmain.cpp: main(), the GFX_*
 * interface and event handling, without SDL. The screen is a 15/16-bit RTG
 * screen (wos_video.c): DOSBox renders into a picture in main memory and
 * GFX_EndUpdate copies the changed rows to the card under one bitmap lock.
 * Keys go through wos_mapper.cpp, sound through wos_audio.c. Every PPC->68k
 * OS call costs milliseconds, so nothing here makes one per emulated tick.
 *
 * The [sdl] config section keeps its name and options so that existing
 * dosbox.conf files still parse; fullresolution, sensitivity and
 * waitonerror are used, the rest is accepted and ignored. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <string>
#include <vector>

#include "dosbox.h"
#include "video.h"
#include "mouse.h"
#include "pic.h"
#include "timer.h"
#include "setup.h"
#include "support.h"
#include "mapper.h"
#include "vga.h"
#include "keyboard.h"
#include "cpu.h"
#include "cross.h"
#include "control.h"
#include "render.h"

#include "wos_video.h"
#include "wos_prof.h"

#define MAPPERFILE "mapper-" VERSION ".map"

void MAPPER_HandleRawKey(int code, bool pressed, unsigned qual);	/* wos_mapper.cpp */
void CPU_Dynrec_SetDirectJcc(bool on);
void CPU_Dynrec_SetStats(bool jit_stats, bool fpu_stats, bool mem_stats, bool mem_fast,
                         bool mem_write_fast, bool link_stats, bool direct_links);	/* core_dynrec.cpp */
bool MAPPER_RawKeyIsPause(int code);

static struct {
	bool active;		/* GFX_Start/GFX_Stop */
	bool updating;
	bool wait_on_error;
	struct {
		Bitu width, height;	/* fullresolution, 0 = smallest */
	} full;
	struct {
		Bitu width, height;	/* DOSBox's picture */
		GFX_CallBack_t callback;
	} draw;
	struct {
		int x, y, w, h;		/* the picture on the screen */
	} clip;
	struct {
		int xsensitivity, ysensitivity;
	} mouse;
	Bit8u *pic;
	Bitu pitch;
	Bitu pic_size;
	WOS_VideoFormat fmt;
	int ranges[2 * 1024];
} wos;

bool mouselocked;	/* video.h; the mouse is never captured here */
bool startup_state_numlock = false;
bool startup_state_capslock = false;

Bitu WOS_GFX_MapRGB(Bit8u red,Bit8u green,Bit8u blue) {
	const Bitu r = wos.fmt.bgr ? blue : red;
	const Bitu b = wos.fmt.bgr ? red : blue;
	if (wos.fmt.bits == 15) return ((r >> 3) << 10) | ((green >> 3) << 5) | (b >> 3);
	return ((r >> 3) << 11) | ((green >> 2) << 5) | (b >> 3);
}

void GFX_SetTitle(Bit32s /*cycles*/,int /*frameskip*/,bool /*paused*/) {
	/* No title bar on the screen. */
}

void GFX_ShowMsg(char const* format,...) {
	char buf[512];
	va_list msg;
	va_start(msg,format);
	vsnprintf(buf,sizeof(buf),format,msg);
	va_end(msg);
	buf[sizeof(buf) - 1] = '\0';
	puts(buf);
	fflush(stdout);	/* the log is the record of a crash or hang */
}

Bitu GFX_GetBestMode(Bitu flags) {
	/* The depth of the screen GFX_SetSize will open. */
	const int bits = WOS_Video_ProbeBits();
	flags &= ~GFX_LOVE_8;
	if (bits == 15 && (flags & GFX_CAN_15)) flags &= ~(GFX_CAN_8|GFX_CAN_16|GFX_CAN_32);
	else if (flags & GFX_CAN_16) flags &= ~(GFX_CAN_8|GFX_CAN_15|GFX_CAN_32);
	return flags | GFX_CAN_RANDOM;
}

void GFX_Stop() {
	if (wos.updating) GFX_EndUpdate(0);
	wos.active = false;
}

void GFX_Start() {
	wos.active = true;
}

void GFX_ResetScreen(void) {
	GFX_Stop();
	if (wos.draw.callback) (wos.draw.callback)(GFX_CallBackReset);
	GFX_Start();
	CPU_Reset_AutoAdjust();
}

Bitu GFX_SetSize(Bitu width,Bitu height,Bitu flags,double /*scalex*/,double /*scaley*/,GFX_CallBack_t callback) {
	if (wos.updating) GFX_EndUpdate(0);
	wos.draw.width = width;
	wos.draw.height = height;
	wos.draw.callback = callback;
	/* fullresolution, when set, is the smallest screen (320x240 suits a
	 * 320x200 game with scaler=none: a quarter of the bytes to copy).
	 * Otherwise 640x480 at least: a 640x400 RTG mode left an undrawn band on
	 * the test monitor. */
	int w = (int)width, h = (int)height;
	if (wos.full.width && wos.full.height) {
		if (w < (int)wos.full.width) w = (int)wos.full.width;
		if (h < (int)wos.full.height) h = (int)wos.full.height;
	} else {
		if (w < 640) w = 640;
		if (h < 480) h = 480;
	}
	if (WOS_Video_Open(w,h,&wos.fmt) != 0)
		E_Exit("Could not open a %dx%d screen: %s",w,h,WOS_Video_Error());
	LOG_MSG("WOS: picture %dx%d on a %dx%d %d-bit screen",(int)width,(int)height,
	        WOS_Video_Width(),WOS_Video_Height(),wos.fmt.bits);
	const Bitu retFlags = (wos.fmt.bits == 16) ? GFX_CAN_16 : GFX_CAN_15;
	if (!(flags & retFlags))
		E_Exit("The renderer cannot draw the screen's %d-bit format",wos.fmt.bits);
	wos.clip.w = (int)width;
	wos.clip.h = (int)height;
	wos.clip.x = ((WOS_Video_Width() - (int)width) / 2) & ~1;	/* 4-byte aligned rows */
	wos.clip.y = (WOS_Video_Height() - (int)height) / 2;
	wos.pitch = (width * 2 + 3) & ~3;
	const Bitu size = wos.pitch * height;
	if (size > wos.pic_size) {
		free(wos.pic);
		wos.pic = (Bit8u *)malloc(size);
		if (!wos.pic) E_Exit("Out of memory for a %dx%d picture",(int)width,(int)height);
		wos.pic_size = size;
	}
	memset(wos.pic,0,size);
	WOS_Video_Clear();
	GFX_Start();
	return retFlags;
}

void GFX_TearDown(void) {
	if (wos.updating) GFX_EndUpdate(0);
}

static bool StartUpdate(Bit8u * & pixels,Bitu & pitch) {
	if (!wos.active || wos.updating) return false;
	pixels = wos.pic;
	pitch = wos.pitch;
	wos.updating = true;
	return true;
}

static void EndUpdate(const Bit16u *changedLines) {
	if (!wos.updating) return;
	wos.updating = false;
	if (!changedLines) return;
	/* changedLines alternates unchanged/changed row counts; copy only the
	 * changed rows, all under one bitmap lock. */
	Bitu y = 0, index = 0;
	int nranges = 0;
	while (y < wos.draw.height && nranges < 1024) {
		if ((index & 1) && changedLines[index]) {
			wos.ranges[nranges * 2] = (int)y;
			wos.ranges[nranges * 2 + 1] = changedLines[index];
			nranges++;
		}
		y += changedLines[index];
		index++;
	}
	WOS_Video_Present(wos.pic,(int)wos.pitch,wos.clip.w,wos.clip.x,wos.clip.y,wos.ranges,nranges);
}

bool GFX_StartUpdate(Bit8u * & pixels,Bitu & pitch) {
	WOS_PROF_BEGIN(WOS_PROF_STARTUPD);
	const bool r = StartUpdate(pixels,pitch);
	WOS_PROF_END(WOS_PROF_STARTUPD);
	return r;
}

void GFX_EndUpdate(const Bit16u *changedLines) {
	WOS_PROF_BEGIN(WOS_PROF_ENDUPD);
	EndUpdate(changedLines);
	WOS_PROF_END(WOS_PROF_ENDUPD);
	if (changedLines && wos_prof_on > 0) wos_prof_frames++;
}

void GFX_SetPalette(Bitu /*start*/,Bitu /*count*/,GFX_PalEntry * /*entries*/) {
	/* 15/16-bit output only: the renderer converts palettes itself. */
}

void GFX_SwitchFullScreen(void) {
	/* always full screen */
}

void GFX_GetSize(int &width, int &height, bool &fullscreen) {
	width = (int)wos.draw.width;
	height = (int)wos.draw.height;
	fullscreen = true;
}

void GFX_LosingFocus(void) {
	MAPPER_LosingFocus();
}

/* Absolute mouse: the hidden Intuition pointer is clamped to DOSBox's own
 * screen, and wos_video.c reads its position from memory (relative motion
 * would need an IDCMP message, two 68k calls, per move). */
void GFX_CaptureMouse(void) {
	mouselocked = false;
}

void Mouse_AutoLock(bool /*enable*/) {
}

static void HandleMouseMotion(int x,int y) {
	static int last_x = -1, last_y = -1;
	const float dx = (last_x < 0) ? 0.0f : (float)(x - last_x);
	const float dy = (last_y < 0) ? 0.0f : (float)(y - last_y);
	last_x = x;
	last_y = y;
	if (wos.clip.w < 2 || wos.clip.h < 2) return;
	Mouse_CursorMoved(dx*wos.mouse.xsensitivity/100.0f,
	                  dy*wos.mouse.ysensitivity/100.0f,
	                  (float)(x-wos.clip.x)/(wos.clip.w-1)*wos.mouse.xsensitivity/100.0f,
	                  (float)(y-wos.clip.y)/(wos.clip.h-1)*wos.mouse.ysensitivity/100.0f,
	                  false);
}

static void HandleMouseButton(int button,bool pressed) {
	const Bit8u b = (button == 1) ? 0 : (button == 3) ? 1 : 2;	/* left, right, middle */
	if (pressed) Mouse_ButtonPressed(b);
	else Mouse_ButtonReleased(b);
}

/* The window's events; returns false on a quit request. */
static bool DispatchEvents(void) {
	WOS_VideoEvent ev;
	WOS_Video_Poll();
	while (WOS_Video_NextEvent(&ev)) {
		switch (ev.type) {
		case WOS_EV_KEY:
			MAPPER_HandleRawKey(ev.code,ev.down != 0,ev.qual);
			break;
		case WOS_EV_MOTION:
			HandleMouseMotion(ev.dx,ev.dy);
			break;
		case WOS_EV_BUTTON:
			HandleMouseButton(ev.code,ev.down != 0);
			break;
		case WOS_EV_QUIT:
			return false;
		}
	}
	return true;
}

void GFX_Events() {
	if (!DispatchEvents()) DOSBOX_Quit();
}

/* Alt+Pause: wait for Pause, polling the window at 50 Hz. */
static void PauseDOSBox(bool pressed) {
	if (!pressed) return;
	KEYBOARD_ClrBuffer();
	WOS_VideoEvent ev;
	WOS_Video_Poll();
	while (WOS_Video_NextEvent(&ev)) {}	/* drop the Alt+Pause itself */
	for (;;) {
		WOS_Delay(20);
		WOS_Video_Poll();
		while (WOS_Video_NextEvent(&ev)) {
			if (ev.type == WOS_EV_QUIT) DOSBOX_Quit();
			if (ev.type == WOS_EV_KEY && ev.down && MAPPER_RawKeyIsPause(ev.code)) return;
		}
	}
}

extern "C" void WOS_PCProf_Key(void);	/* wos_pcprof.c */
static void PCProfKey(bool pressed) {
	if (pressed) WOS_PCProf_Key();
}

static void KillSwitch(bool pressed) {
	if (pressed) DOSBOX_Quit();
}

void restart_program(std::vector<std::string> & /*parameters*/) {
	E_Exit("Restarting is not supported on WarpOS");
}

static void GUI_ShutDown(Section * /*sec*/) {
	GFX_Stop();
	if (wos.draw.callback) (wos.draw.callback)(GFX_CallBackStop);
}

static void GUI_StartUp(Section * sec) {
	sec->AddDestroyFunction(&GUI_ShutDown);
	Section_prop * section=static_cast<Section_prop *>(sec);
	wos.active = false;
	wos.updating = false;
	wos.wait_on_error = section->Get_bool("waitonerror");

	wos.full.width = wos.full.height = 0;
	const char* fullresolution = section->Get_string("fullresolution");
	if (fullresolution && *fullresolution) {
		char res[100];
		safe_strncpy(res,fullresolution,sizeof(res));
		lowcase(res);
		char* x = strchr(res,'x');
		if (x && strcmp(res,"original") && strcmp(res,"desktop")) {
			*x = 0;
			wos.full.width = (Bitu)atoi(res);
			wos.full.height = (Bitu)atoi(x + 1);
		}
	}

	Prop_multival* p3 = section->Get_multival("sensitivity");
	wos.mouse.xsensitivity = p3->GetSection()->Get_int("xsens");
	wos.mouse.ysensitivity = p3->GetSection()->Get_int("ysens");
	mouselocked = false;

	/* The screen opens with the first GFX_SetSize. */
	atexit(WOS_Video_Close);

	MAPPER_AddHandler(KillSwitch,MK_f9,MMOD1,"shutdown","ShutDown");
	MAPPER_AddHandler(PCProfKey,MK_f10,MMOD1,"pcprof","PC sampler");
	MAPPER_AddHandler(PauseDOSBox,MK_pause,MMOD2,"pause","Pause");
}

void Config_Add_SDL() {
	Section_prop * sdl_sec=control->AddSection_prop("sdl",&GUI_StartUp);
	sdl_sec->AddInitFunction(&MAPPER_StartUp);
	Prop_bool* Pbool;
	Prop_string* Pstring;
	Prop_int* Pint;
	Prop_multival* Pmulti;

	Pbool = sdl_sec->Add_bool("fullscreen",Property::Changeable::Always,true);
	Pbool->Set_help("Ignored on WarpOS: DOSBox always opens its own screen.");

	Pbool = sdl_sec->Add_bool("fulldouble",Property::Changeable::Always,false);
	Pbool->Set_help("Ignored on WarpOS.");

	Pstring = sdl_sec->Add_string("fullresolution",Property::Changeable::Always,"original");
	Pstring->Set_help("Size of DOSBox's screen: original (the smallest 15/16-bit RTG mode of at least\n"
	                  "640x480 that fits the picture) or a fixed size (e.g. 800x600).");

	Pstring = sdl_sec->Add_string("windowresolution",Property::Changeable::Always,"original");
	Pstring->Set_help("Ignored on WarpOS.");

	const char* outputs[] = { "surface", "overlay", "overlay2", 0 };
	Pstring = sdl_sec->Add_string("output",Property::Changeable::Always,"surface");
	Pstring->Set_help("Ignored on WarpOS: the picture is copied to the RTG screen.");
	Pstring->Set_values(outputs);

	Pbool = sdl_sec->Add_bool("autolock",Property::Changeable::Always,true);
	Pbool->Set_help("Ignored on WarpOS: the mouse follows the screen pointer.");

	Pmulti = sdl_sec->Add_multi("sensitivity",Property::Changeable::Always, ",");
	Pmulti->Set_help("Mouse sensitivity. The optional second parameter specifies vertical sensitivity (e.g. 100,-50).");
	Pmulti->SetValue("100");
	Pint = Pmulti->GetSection()->Add_int("xsens",Property::Changeable::Always,100);
	Pint->SetMinMax(-1000,1000);
	Pint = Pmulti->GetSection()->Add_int("ysens",Property::Changeable::Always,100);
	Pint->SetMinMax(-1000,1000);

	Pbool = sdl_sec->Add_bool("waitonerror",Property::Changeable::Always, true);
	Pbool->Set_help("Wait before closing the console if dosbox has an error.");

	Pmulti = sdl_sec->Add_multi("priority", Property::Changeable::Always, ",");
	Pmulti->SetValue("higher,normal");
	Pmulti->Set_help("Ignored on WarpOS.");
	const char* actt[] = { "lowest", "lower", "normal", "higher", "highest", "pause", 0};
	Pstring = Pmulti->GetSection()->Add_string("active",Property::Changeable::Always,"higher");
	Pstring->Set_values(actt);
	const char* inactt[] = { "lowest", "lower", "normal", "higher", "highest", "pause", 0};
	Pstring = Pmulti->GetSection()->Add_string("inactive",Property::Changeable::Always,"normal");
	Pstring->Set_values(inactt);

	Pstring = sdl_sec->Add_path("mapperfile",Property::Changeable::Always,MAPPERFILE);
	Pstring->Set_help("Ignored on WarpOS: the key bindings are fixed (see README).");

	Pbool = sdl_sec->Add_bool("usescancodes",Property::Changeable::Always,true);
	Pbool->Set_help("Ignored on WarpOS: Amiga raw keys are used.");
}

static void ShowExitError(const char * error) {
	GFX_ShowMsg("Exit to error: %s",error);
	fflush(NULL);
}

int main(int argc, char* argv[]) {
	{
	/* Constructed before setjmp so that their destructors (which shut the
	 * sections down) still run after a longjmp from E_Exit or a quit. */
	CommandLine com_line(argc,argv);
	Config myconf(&com_line);
	control=&myconf;
	if (setjmp(dosbox_exit_jmp) == 0) {
		dosbox_exit_armed = true;
		Config_Add_SDL();
		DOSBOX_Init();

		if (control->cmdline->FindExist("-version") ||
		    control->cmdline->FindExist("--version") ) {
			printf("\nDOSBox version %s, copyright 2002-2019 DOSBox Team.\n\n",VERSION);
			printf("DOSBox comes with ABSOLUTELY NO WARRANTY.  This is free software,\n");
			printf("and you are welcome to redistribute it under certain conditions;\n");
			printf("please read the COPYING file thoroughly before doing so.\n\n");
			dosbox_exit_armed = false;
			return 0;
		}

		LOG_MSG("DOSBox version %s",VERSION);
		LOG_MSG("Copyright 2002-2019 DOSBox Team, published under GNU GPL.");
		LOG_MSG("---");

		/* Parse configuration files: -conf switches, else PROGDIR:/current
		 * dosbox.conf, else the user level file. */
		std::string config_file, config_path;
		Cross::GetPlatformConfigDir(config_path);
		while (control->cmdline->FindString("-conf",config_file,true)) {
			if (!control->ParseConfigFile(config_file.c_str()) &&
			    !control->ParseConfigFile((config_path + config_file).c_str()))
				LOG_MSG("CONFIG: Can't open specified config file: %s",config_file.c_str());
		}
		if (!control->configfiles.size()) control->ParseConfigFile("dosbox.conf");
		if (!control->configfiles.size()) {
			config_file.clear();
			Cross::GetPlatformConfigName(config_file);
			control->ParseConfigFile((config_path + config_file).c_str());
		}
		if (!control->configfiles.size())
			LOG_MSG("CONFIG: Using default settings. Create a configfile to change them");

#if C_DYNREC
		/* The PPC dynrec's inline TLB read/write paths and direct block
		 * links (from the MorphOS port) are off unless a frontend switches
		 * them on; WOS_DYNREC_FAST=0 leaves them off. Before control->Init,
		 * which builds the code cache. */
		const char *fast = getenv("WOS_DYNREC_FAST");
		const bool on = !(fast && fast[0] == '0');
		/* WOS_DYNREC_STATS=1: the core's counters, one line per profiler
		 * line (WOS_PROF); they cost a little. */
		const char *st = getenv("WOS_DYNREC_STATS");
		const bool stats = st && st[0] == '1';
		/* WOS_DYNREC_FPUSTATS=1: x87 counters in the translated code. */
		const char *fs = getenv("WOS_DYNREC_FPUSTATS");
		const bool fstats = fs && fs[0] == '1';
		CPU_Dynrec_SetStats(stats,fstats,stats,on,on,stats,on);
		/* WOS_DYNREC_JCC=0: every Jcc through the lazy-flags helpers. */
		const char *jc = getenv("WOS_DYNREC_JCC");
		CPU_Dynrec_SetDirectJcc(!(jc && jc[0] == '0'));
		LOG_MSG("DYNREC: fast memory paths and direct links %s",on ? "on" : "off");
#endif
		control->Init();
		MAPPER_Init();
		control->StartUp();
		dosbox_exit_armed = false;
	} else if (dosbox_exit_error) {
		ShowExitError(dosbox_exit_error);
	}
	}
	return 0;
}
