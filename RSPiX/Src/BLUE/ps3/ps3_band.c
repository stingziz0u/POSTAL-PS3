/* ps3_band.c -- ver ps3_band.h. */

#include <string.h>
#include <sys/thread.h>
#include <sys/sem.h>
#include <ppu-types.h>

#include "ps3_band.h"
#include "ps3_log.h"
#include "ps3_prof.h"

static void (*s_fn)(void);
static sys_ppu_thread_t s_tid;
static sys_sem_t s_semGo, s_semDone;
static volatile int s_quit;
static int s_ok;

static void
BandThread(void* arg)
{
	(void)arg;
	for (;;)
	{
		sysSemWait(s_semGo, 0);
		if (s_quit)
			break;
		s_fn();
		sysSemPost(s_semDone, 1);
	}
	sysSemPost(s_semDone, 1);
	sysThreadExit(0);
}

static int
NewSem(sys_sem_t* p, const char* name)
{
	sys_sem_attr_t attr;
	memset(&attr, 0, sizeof(attr));
	attr.attr_protocol = SYS_SEM_ATTR_PROTOCOL;
	attr.attr_pshared = SYS_SEM_ATTR_PSHARED;
	strncpy(attr.name, name, sizeof(attr.name));
	return sysSemCreate(p, &attr, 0, 1);
}

int
PS3_Band_Start(void (*fn)(void))
{
	s32 r;
	if (s_ok)
		return 0;
	s_fn = fn;
	if (NewSem(&s_semGo, "band_go") != 0 || NewSem(&s_semDone, "band_ok") != 0)
	{
		ps3_log("[2d] no se pudieron crear los semaforos: el 2D queda en un hilo");
		return -1;
	}
	/* misma prioridad que el hilo del juego: cada uno en su hilo de hardware */
	r = sysThreadCreate(&s_tid, BandThread, NULL, 1000, 256 * 1024, THREAD_JOINABLE, (char*)"postal2d");
	if (r != 0)
	{
		ps3_logf("[2d] no se pudo crear el hilo (%d): el 2D queda en un hilo", (int)r);
		return -1;
	}
	s_ok = 1;
	ps3_log("[2d] segundo hilo de la PPU: la franja de abajo del 2D");
	return 0;
}

void
PS3_Band_Kick(void)
{
	__asm__ volatile("sync" ::: "memory");
	sysSemPost(s_semGo, 1);
}

int
PS3_Band_Join(void)
{
	uint64_t t0 = PS3_ProfNow();
	s32 r = sysSemWait(s_semDone, 3 * 1000 * 1000);
	__asm__ volatile("lwsync" ::: "memory");
	PS3_ProfAdd(PS3_PROF_BANDWAIT, t0);
	if (r != 0)
	{
		ps3_logf("[2d] el segundo hilo no termino su franja (%08x): el 2D vuelve a un hilo", (unsigned)r);
		return 0;
	}
	return 1;
}

void
PS3_Band_Stop(void)
{
	u64 ret;
	if (!s_ok)
		return;
	s_quit = 1;
	sysSemPost(s_semGo, 1);
	sysThreadJoin(s_tid, &ret);
	s_ok = 0;
}

int
PS3_Band_WaitProg(volatile int32_t* p, int32_t v)
{
	uint64_t t0;
	int ok = 1;
	if (*p >= v)
	{
		__asm__ volatile("lwsync" ::: "memory");
		return 1;
	}
	t0 = PS3_ProfNow();
	__asm__ volatile("or 1,1,1");	/* prioridad baja del hilo de hardware */
	while (*p < v)
	{
		if (PS3_ProfNow() - t0 > 2ull * 79800000ull)
		{
			ok = 0;
			break;
		}
	}
	__asm__ volatile("or 2,2,2");	/* prioridad normal */
	__asm__ volatile("lwsync" ::: "memory");
	return ok;
}
