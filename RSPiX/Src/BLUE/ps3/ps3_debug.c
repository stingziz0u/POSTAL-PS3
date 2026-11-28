/* ps3_debug.c -- rastro de crash (ver ps3_debug.h).
 *
 * Postal-PS3. Adaptado de CrispyCell (src/i_ps3debug.c). Nada de esto se
 * instrumenta a si mismo (no_instrument_function).
 */

#include <stdio.h>
#include <stdint.h>
#include <malloc.h>

#include <sys/thread.h>
#include <sys/systime.h>
#include <sys/memory.h>
#include <lv2/systime.h>

#include "ps3_log.h"
#include "ps3_debug.h"

#define NO_TRACE __attribute__((no_instrument_function))

/*--------------------------------------------------------------------------
 * Memoria (siempre disponible)
 *------------------------------------------------------------------------*/

int NO_TRACE PS3_FreeUserMemKB(void)
{
    /* El mayor contenedor que lv2 deja crear = memoria libre del proceso
     * (granularidad de 1 MB). Busqueda binaria entre 0 y 256 MB. */
    unsigned lo = 0, hi = 256;

    while (lo < hi)
    {
        unsigned mid = (lo + hi + 1) / 2;
        sys_mem_container_t c;

        if (sysMemContainerCreate(&c, (size_t) mid * 1024 * 1024) == 0)
        {
            sysMemContainerDestroy(c);
            lo = mid;
        }
        else
        {
            hi = mid - 1;
        }
    }
    return (int) lo * 1024;
}

int NO_TRACE PS3_MallocUsedKB(void)
{
    struct mallinfo mi = mallinfo();
    return (int) (mi.uordblks / 1024);
}

#ifdef PS3_DEBUG

#define NCRUMBS     128
#define NFTRACE     262144      /* potencia de dos (1 MB) */
#define WATCHDOG_S  20

typedef struct
{
    const char *tag;
    int         val;
    int         frame;
    void       *where;
} crumb_t;

static crumb_t      crumbs[NCRUMBS];
static unsigned     crumb_n;

static unsigned     ftrace[NFTRACE];
static unsigned     ftrace_n;
static uintptr_t    stack_lo, stack_hi;     /* stack del hilo del juego */

static int          frames, beat_frames;
static u64          beat_time;
static volatile int dumped;
static volatile int watched_frames;

static void NO_TRACE Watchdog(void *arg)
{
    int last = -1, still = 0;

    (void) arg;
    for (;;)
    {
        sysUsleep(1000 * 1000);
        if (dumped)
            break;
        /* los frames empiezan a contar cuando el juego dibuja */
        if (watched_frames == 0 || watched_frames != last)
        {
            last = watched_frames;
            still = 0;
            continue;
        }
        if (++still == WATCHDOG_S)
        {
            ps3_logf("[debug] watchdog: %d s sin dibujar un frame, vuelco el rastro",
                     WATCHDOG_S);
            PS3_Debug_Dump("no se dibujo un frame en 20 s (cuelgue)");
            break;
        }
    }
    sysThreadExit(0);
}

void NO_TRACE __attribute__((noinline)) PS3_Crumb(const char *tag, int val)
{
    crumb_t *c = &crumbs[crumb_n++ % NCRUMBS];

    c->tag = tag;
    c->val = val;
    c->frame = frames;
    c->where = __builtin_return_address(0);
}

/* Lo primero del hilo del juego: solo se registran sus llamadas (el hilo
 * de audio corre parte del mismo codigo, el mezclador). */
void NO_TRACE PS3_Debug_ThreadStart(unsigned stack_size)
{
    char here;
    sys_ppu_thread_t tid;
    s32 rc;

    stack_hi = (uintptr_t) &here + 4096;
    stack_lo = stack_hi - stack_size;

    /* without USRDIR/logs.txt there is nowhere to dump to */
    if (!ps3_log_on())
        return;

    ps3_log("[debug] build de desarrollo: crumbs y ftrace activos");

    rc = sysThreadCreate(&tid, Watchdog, NULL, 1500, 64 * 1024, 0,
                         (char *) "pstwatch");
    ps3_logf("[debug] watchdog: rc=%d (vuelca despues de %d s sin frame)",
             (int) rc, WATCHDOG_S);
}

static inline int NO_TRACE OnGameThread(void)
{
    uintptr_t sp = (uintptr_t) __builtin_frame_address(0);
    return sp > stack_lo && sp < stack_hi;
}

void NO_TRACE __cyg_profile_func_enter(void *fn, void *site);
void NO_TRACE __cyg_profile_func_exit(void *fn, void *site);

void NO_TRACE __cyg_profile_func_enter(void *fn, void *site)
{
    (void) site;
    if (OnGameThread())
        ftrace[ftrace_n++ & (NFTRACE - 1)] = (unsigned) (uintptr_t) fn;
}

void NO_TRACE __cyg_profile_func_exit(void *fn, void *site)
{
    (void) site;
    if (OnGameThread())
        ftrace[ftrace_n++ & (NFTRACE - 1)] = (unsigned) (uintptr_t) fn | 1;
}

/* Una vez por frame (rspPresentFrame): el latido. */
void NO_TRACE PS3_Debug_Frame(void)
{
    u64 now = sysGetSystemTime();

    frames++;
    watched_frames = frames;
    if (beat_time == 0)
    {
        beat_time = now;
        beat_frames = frames;
        return;
    }
    if (now - beat_time >= 30ull * 1000 * 1000)
    {
        int f = frames - beat_frames;
        int ms = (int) ((now - beat_time) / 1000);

        ps3_logf("[hb] frame %d: %d.%d fps en %d s, libre %d KB, malloc %d KB",
                 frames, f * 1000 / ms, (f * 10000 / ms) % 10, ms / 1000,
                 PS3_FreeUserMemKB(), PS3_MallocUsedKB());
        beat_time = now;
        beat_frames = frames;
    }
}

/* Vuelca el rastro al log: desde el main thread cuando murio el hilo del
 * juego, o desde el watchdog. Un solo fopen en modo "a", sin el mutex del
 * log (el hilo muerto puede haberlo dejado tomado). */
void NO_TRACE PS3_Debug_Dump(const char *why)
{
    static unsigned stack[256];
    FILE *f;
    unsigned n, first, i, depth = 0, lost = 0;

    if (dumped++ || !ps3_log_on())
        return;

    f = fopen(PS3_LOG_FILE, "a");
    if (f == NULL)
        return;

    fprintf(f, "[crash] %s, frame %d, %u crumbs, %u eventos de ftrace\n",
            why, frames, crumb_n, ftrace_n);
    fprintf(f, "[crash] memoria: libre %d KB, malloc %d KB\n",
            PS3_FreeUserMemKB(), PS3_MallocUsedKB());

    /* crumbs, del mas viejo al mas nuevo */
    n = crumb_n < NCRUMBS ? crumb_n : NCRUMBS;
    for (i = crumb_n - n; i != crumb_n; i++)
    {
        const crumb_t *c = &crumbs[i % NCRUMBS];
        fprintf(f, "[crumb] frame %d %s %d @%08x\n", c->frame,
                c->tag ? c->tag : "?", c->val,
                (unsigned) (uintptr_t) c->where);
    }

    /* llamadas que siguen abiertas al final del anillo */
    n = ftrace_n < NFTRACE ? ftrace_n : NFTRACE;
    first = ftrace_n - n;
    for (i = first; i != ftrace_n; i++)
    {
        unsigned e = ftrace[i & (NFTRACE - 1)];

        if ((e & 1) == 0)
        {
            if (depth < 256)
                stack[depth++] = e;
            else
                lost++;
        }
        else
        {
            unsigned fn = e & ~1u;
            int k;

            for (k = (int) depth - 1; k >= 0 && stack[k] != fn; k--)
            {
            }
            if (k >= 0)
                depth = (unsigned) k;
            else
                lost++;
        }
    }
    fprintf(f, "[stack] %u llamadas abiertas al final (la de afuera primero), "
               "%u vuelven a llamadores mas viejos que el rastro\n", depth, lost);
    for (i = 0; i < depth; i++)
        fprintf(f, "[stack] %u %08x\n", i, stack[i]);

    /* los ultimos eventos crudos, 8 por linea: impar = salida */
    n = ftrace_n < 256 ? ftrace_n : 256;
    for (i = 0; i < n; i++)
    {
        if (i % 8 == 0)
            fprintf(f, "%s[ftrace]", i ? "\n" : "");
        fprintf(f, " %08x", ftrace[(ftrace_n - n + i) & (NFTRACE - 1)]);
    }
    if (n > 0)
        fprintf(f, "\n");

    fprintf(f, "[crash] fin\n");
    fclose(f);
}

#endif /* PS3_DEBUG */
