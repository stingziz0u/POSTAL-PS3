/* ps3_log.h -- log a archivo en el USRDIR: la unica fuente de diagnostico
 * en la PS3 (un error es pantalla negra y vuelta al XMB, sin mensaje).
 *
 * Postal-PS3. Mismo patron que Doom64-PS3 (ps3_log.c): una linea por vez,
 * fflush en cada una, mutex porque escriben el juego y el hilo de audio.
 */

#ifndef PS3_LOG_H
#define PS3_LOG_H

#ifndef PS3_APPID
#define PS3_APPID "POSTALPS3"
#endif

/* Datos del juego, configuracion, partidas y log: todo en el USRDIR. */
#define PS3_USRDIR      "/dev_hdd0/game/" PS3_APPID "/USRDIR"
#define PS3_LOG_FILE    PS3_USRDIR "/postal_log.txt"

#ifdef __cplusplus
extern "C" {
#endif

void ps3_log_init(void);   /* only with USRDIR/logs.txt */
int  ps3_log_on(void);      /* logs.txt was there: logs, debug and test toggles */
void ps3_log(const char *msg);
void ps3_logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void ps3_log_shutdown(void);

/* rspTrace()/TRACE() del motor: arma lineas (los TRACE vienen en pedazos)
 * y corta despues de PS3_TRACE_MAX lineas para no llenar el disco. */
int  ps3_log_trace(const char *text);   /* 0 = se alcanzo el tope */

#ifdef __cplusplus
}
#endif

#endif /* PS3_LOG_H */
