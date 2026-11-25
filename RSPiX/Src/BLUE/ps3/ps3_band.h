/* ps3_band.h -- el segundo hilo de hardware de la PPU dibuja la mitad de
 * abajo del 2D de la escena (patch 17).
 *
 * CScene::Render (scene.cpp) recorre la escena en los dos hilos a la vez: el
 * del juego dibuja el 2D de la franja de arriba y hace todo el 3D, las
 * lineas y los textos; el otro solo el 2D de la franja de abajo. Se ordenan
 * con dos contadores de sprites (ver scene.cpp). Aca estan el hilo, los
 * semaforos y la espera.
 */

#ifndef PS3_BAND_H
#define PS3_BAND_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Arranca el hilo (una vez); fn es lo que hace en cada cuadro. 0 = ok. */
int  PS3_Band_Start(void (*fn)(void));
void PS3_Band_Kick(void);	/* que dibuje su franja */
int  PS3_Band_Join(void);	/* esperar a que termine; 0 = no termino en 3 s */
void PS3_Band_Stop(void);

/* Hasta que *p >= v (con prioridad baja mientras espera, para no robarle al
 * otro hilo). 0 si pasaron 2 s (el otro hilo se colgo). */
int  PS3_Band_WaitProg(volatile int32_t* p, int32_t v);

#ifdef __cplusplus
}
#endif

#endif /* PS3_BAND_H */
