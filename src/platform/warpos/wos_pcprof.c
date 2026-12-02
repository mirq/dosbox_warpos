/*
 * wos_pcprof.c -- a sampling profiler on the 7410's performance monitor.
 *
 * SetEnv WOS_PCPROF <cycles> arms it; Ctrl+F10 (wos_main.cpp) or
 * SetEnv WOS_PCPROF_GO 1 (checked once a second) starts it.
 * PMC1 counts processor cycles from 0x80000000 - period; when it turns
 * negative the performance-monitor interrupt (MMCR0[PMXE], which the CPU
 * clears when it fires) hands the interrupted pc and lr to the handler,
 * which stores them and arms the next one. When the buffer is full,
 * WOS_PCProf_Poll (once a second, from the profiler) writes
 * Work:DOSBox/pcsamp.bin:
 *   "PCS1", count, run-time address of WOS_PCProf_Poll (to rebase against
 *   the warpelf's symbols), dynrec code-cache start and size,
 *   count x (pc, lr),
 * then the dynrec block map (CPU_Dynrec_WriteMap, core_dynrec.cpp).
 * Ported from WiiStation (WarpOS/wos_sys.c).
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>

#pragma pack(push,2)
#include <exec/types.h>
#include <powerpc/powerpc.h>
#include <powerpc/powerpc_protos.h>
#pragma pack(pop)

extern struct Library *PowerPCBase;

#define MTSPR(n, v) __asm__ volatile("mtspr " #n ",%0" : : "r"(v))
#define MFSPR(n) ({ uint32_t _v; __asm__ volatile("mfspr %0," #n : "=r"(_v)); _v; })

#define PCS_MAX 65536
static uint32_t s_pcs[PCS_MAX][2];
static volatile uint32_t s_pcs_n;
static uint32_t s_pcs_period;
static volatile int s_pcs_state;	/* 0 off, 1 sampling, 2 full, 3 written */
static APTR s_pcs_handler;
static volatile int s_pcs_start;	/* set by the hotkey */

void CPU_Dynrec_WriteMap(FILE *f, uint32_t *code_start, uint32_t *code_size);

static ULONG pcs_handler(struct EXCContext *ec)
{
	uint32_t n = s_pcs_n;
	if (s_pcs_state == 1) {
		if (n < PCS_MAX) {
			s_pcs[n][0] = ec->ec_UPC.ec_SRR0;
			s_pcs[n][1] = ec->ec_LR;
			s_pcs_n = n + 1;
		}
		if (n + 1 >= PCS_MAX)
			s_pcs_state = 2;
	}
	MTSPR(953, 0x80000000u - s_pcs_period);
	if (s_pcs_state == 1)
		MTSPR(952, (MFSPR(952) & ~0x1fc0u) | (1u << 6) | 0x04008000u);	/* PMC1 = cycles, PMXE | PMC1CE */
	else
		MTSPR(952, MFSPR(952) & ~0x04008000u);
	return EXCRETURN_ABORT;
}

void WOS_PCProf_Key(void)
{
	s_pcs_start = 1;
}

static void pcs_start(void)
{
	struct TagItem tags[] = {
		{ EXCATTR_CODE, (ULONG)pcs_handler },
		{ EXCATTR_DATA, 0 },
		{ EXCATTR_TASK, 0 },
		{ EXCATTR_EXCID, EXCF_PERFMON },
		{ EXCATTR_FLAGS, EXCF_GLOBAL | EXCF_LARGECONTEXT },
		{ EXCATTR_NAME, (ULONG)"DOSBox prof" },
		{ EXCATTR_PRI, 0 },
		{ TAG_END, 0 }
	};
	uint32_t old;
	s_pcs_handler = SetExcHandler(tags);
	if (!s_pcs_handler) {
		printf("PCPROF: no exception handler\n");
		s_pcs_state = 3;
		return;
	}
	printf("PCPROF: sampling every %lu cycles\n", (unsigned long)s_pcs_period);
	fflush(stdout);
	s_pcs_state = 1;
	old = Super();
	MTSPR(952, 0x80000000u);		/* freeze while setting up */
	MTSPR(953, 0x80000000u - s_pcs_period);
	MTSPR(952, (1u << 6) | 0x04008000u);	/* PMC1 = cycles, PMXE | PMC1CE, run */
	User(old);
}

static void pcs_write(void)
{
	uint32_t old = Super();
	MTSPR(952, MFSPR(952) & ~0x04008000u);
	User(old);
	RemExcHandler(s_pcs_handler);
	s_pcs_state = 3;

	FILE *f = fopen("Work:DOSBox/pcsamp.bin", "wb");
	if (!f) return;
	uint32_t hdr[5];
	hdr[0] = 0x50435331;
	hdr[1] = s_pcs_n;
	hdr[2] = (uint32_t)(uintptr_t)&WOS_PCProf_Key;
	hdr[3] = 0;
	hdr[4] = 0;
	long hdr_at = ftell(f);
	fwrite(hdr, 4, 5, f);
	fwrite(s_pcs, 8, s_pcs_n, f);
	CPU_Dynrec_WriteMap(f, &hdr[3], &hdr[4]);
	fseek(f, hdr_at, SEEK_SET);
	fwrite(hdr, 4, 5, f);
	fclose(f);
	printf("PCPROF: %lu samples in Work:DOSBox/pcsamp.bin (key fn %p)\n",
	       (unsigned long)s_pcs_n, (void *)&WOS_PCProf_Key);
	fflush(stdout);
}

void WOS_PCProf_Poll(void)
{
	static int init;
	if (!init) {
		const char *e = getenv("WOS_PCPROF");
		s_pcs_period = (e && *e) ? (uint32_t)strtoul(e, 0, 10) : 0;
		init = 1;
	}
	if (!s_pcs_period) return;
	if (s_pcs_state == 0 && !s_pcs_start) {
		const char *g = getenv("WOS_PCPROF_GO");
		if (g && *g == '1') s_pcs_start = 1;
	}
	if (s_pcs_state == 0 && s_pcs_start) pcs_start();
	else if (s_pcs_state == 2) pcs_write();
}
