/* ps3_log.c -- log a archivo (ver ps3_log.h).
 *
 * Se abre lo antes posible (primera linea de main) y se hace fflush en cada
 * linea: un crash no tiene que llevarse la ultima, que es justamente la que
 * dice donde se murio. Modo "w": cada arranque empieza de cero (un log en
 * modo append crece para siempre, 3.44).
 */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>

#include <sys/mutex.h>

#include "ps3_log.h"

#ifndef PS3_PATCHLEVEL
#define PS3_PATCHLEVEL 0
#endif
#ifndef PS3_VERSION
#define PS3_VERSION "dev"
#endif

#define PS3_TRACE_MAX   4000    /* lineas de TRACE() del motor */

static FILE *s_log = NULL;

/* Varios hilos escriben (juego, audio): una linea a la vez. No recursivo:
 * ps3_log nunca se llama a si mismo con el lock tomado (3.32). */
static sys_mutex_t s_lmtx;
static int s_lmtx_ok = 0;

static void log_lock_init(void)
{
    sys_mutex_attr_t a;
    memset(&a, 0, sizeof(a));
    a.attr_protocol  = SYS_MUTEX_PROTOCOL_PRIO;
    a.attr_recursive = SYS_MUTEX_ATTR_NOT_RECURSIVE;
    a.attr_pshared   = SYS_MUTEX_ATTR_NOT_PSHARED;
    a.attr_adaptive  = SYS_MUTEX_ATTR_NOT_ADAPTIVE;
    strcpy(a.name, "pstlog");
    s_lmtx_ok = (sysMutexCreate(&s_lmtx, &a) == 0);
}

/* Con timeout: si el hilo del juego murio con el lock tomado, el main
 * thread igual tiene que poder escribir (se escribe sin lock). */
#define LOG_LOCK()   int log_locked_ = (s_lmtx_ok && sysMutexLock(s_lmtx, 500 * 1000) == 0)
#define LOG_UNLOCK() do { if (log_locked_) sysMutexUnlock(s_lmtx); } while (0)

void ps3_log_init(void)
{
    FILE *on;

    if (s_log) return;

    /* Patch 24: only with USRDIR/logs.txt (any content, even empty), as
     * the other ports. Without it nothing is written to the HDD, and the
     * test toggles (nospu3d.txt, autonext.txt...) aren't read either. */
    on = fopen(PS3_USRDIR "/logs.txt", "r");
    if (!on) return;
    fclose(on);

    log_lock_init();

    /* Vaciar y reabrir en modo "a": el volcado de un crash (ps3_debug.c)
     * escribe con su propio FILE, y lo que venga despues va al final en
     * vez de pisarlo. */
    s_log = fopen(PS3_LOG_FILE, "w");
    if (s_log) {
        fclose(s_log);
        s_log = fopen(PS3_LOG_FILE, "a");
    }

    /* Si el USRDIR fallara no hay nada mas que hacer: se sigue sin log. */
    if (s_log) {
        fprintf(s_log, "=== Postal-PS3 %s, patch %d (%s %s) ===\n",
                PS3_VERSION, (int)PS3_PATCHLEVEL, __DATE__, __TIME__);
        fflush(s_log);
    }
}

int ps3_log_on(void)
{
    return s_log != NULL;
}

static void log_write_locked(const char *msg)
{
    fputs(msg, s_log);
    fputc('\n', s_log);
    fflush(s_log);   /* obligatorio: sin esto un crash se lleva la ultima linea */
}

void ps3_log(const char *msg)
{
    if (!s_log) return;
    LOG_LOCK();
    log_write_locked(msg);
    LOG_UNLOCK();
}

void ps3_logf(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    ps3_log(buf);
}

/* Los TRACE() del motor llegan en pedazos: "archivo(linea):" y despues el
 * texto, que casi siempre termina en '\n'. Se juntan hasta el salto. */
static char s_trace_line[1024];
static size_t s_trace_len = 0;
static int s_trace_lines = 0;

int ps3_log_trace(const char *text)
{
    int more;
    if (!s_log || !text) return 1;
    LOG_LOCK();
    if (s_trace_lines >= PS3_TRACE_MAX) { LOG_UNLOCK(); return 0; }

    for (; *text; text++) {
        char c = *text;
        if (c == '\r') continue;
        if (c == '\n' || s_trace_len >= sizeof(s_trace_line) - 1) {
            s_trace_line[s_trace_len] = '\0';
            if (s_trace_len > 0) {
                fputs("[trace] ", s_log);
                log_write_locked(s_trace_line);
                if (++s_trace_lines == PS3_TRACE_MAX)
                    log_write_locked("[trace] (limite de lineas: no se registran mas TRACE)");
            }
            s_trace_len = 0;
            if (s_trace_lines >= PS3_TRACE_MAX) break;
            if (c == '\n') continue;
        }
        s_trace_line[s_trace_len++] = c;
    }
    more = (s_trace_lines < PS3_TRACE_MAX);
    LOG_UNLOCK();
    return more;
}

void ps3_log_shutdown(void)
{
    if (!s_log) return;
    ps3_log("=== fin ===");
    LOG_LOCK();
    fclose(s_log);
    s_log = NULL;
    LOG_UNLOCK();
    /* el mutex no se destruye: otro hilo puede estar por usarlo (3.8) */
}
