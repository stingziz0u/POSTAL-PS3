/* ps3_debug.h -- rastro de crash del build de desarrollo (PS3_DEBUG=1).
 *
 * Postal-PS3. Mismo esquema que CrispyCell (i_ps3debug.c, 3.201): en la
 * PS3 un crash del hilo del juego no tiene handler, pero el main thread
 * sigue vivo en sysThreadJoin y puede volcar al log:
 *   - crumbs: anillo de 128 {tag, valor, frame, direccion} en memoria;
 *   - ftrace: -finstrument-functions en el codigo del juego, anillo de
 *     262144 entradas/salidas del hilo del juego; el volcado reconstruye las
 *     llamadas abiertas (= el stack al morir);
 *   - watchdog: si no se dibuja un frame en 20 s, vuelca igual (cuelgue).
 * make -C ps3 crash LOG=... le pone nombre a las direcciones.
 *
 * Sin PS3_DEBUG todo esto no compila a nada.
 */

#ifndef PS3_DEBUG_H
#define PS3_DEBUG_H

#ifdef __cplusplus
extern "C" {
#endif

#ifdef PS3_DEBUG

void PS3_Crumb(const char *tag, int val);
void PS3_Debug_ThreadStart(unsigned stack_size);
void PS3_Debug_Frame(void);
void PS3_Debug_Dump(const char *why);

#define PS3_CRUMB(tag, val)  PS3_Crumb((tag), (int) (val))

#else

#define PS3_CRUMB(tag, val)  ((void) 0)
static inline void PS3_Debug_ThreadStart(unsigned stack_size) { (void) stack_size; }
static inline void PS3_Debug_Frame(void) { }
static inline void PS3_Debug_Dump(const char *why) { (void) why; }

#endif

/* Memoria libre del proceso en KB (busqueda con sysMemContainerCreate) y
 * lo que tiene tomado malloc. Para el log, siempre disponible. */
int PS3_FreeUserMemKB(void);
int PS3_MallocUsedKB(void);

#ifdef __cplusplus
}
#endif

#endif /* PS3_DEBUG_H */
