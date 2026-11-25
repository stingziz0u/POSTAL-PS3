/* ps3_spu3d.h -- los personajes 3D en los SPU (patch 16), lado de la PPU.
 *
 * CScene::Render abre y cierra (Begin/End); Render3D arma cada trabajo y lo
 * encola con Submit; antes de cada blit 2D, linea o texto se espera solo a
 * los trabajos en vuelo que tocan esa zona (WaitRect). Al cerrar la escena
 * no queda nada en vuelo. Sin SPU (o con USRDIR/nospu3d.txt) todo sigue en
 * la PPU como antes.
 */

#ifndef PS3_SPU3D_H
#define PS3_SPU3D_H

#include <stdint.h>
#include "ps3/spu/spu3d.h"

#ifdef __cplusplus
extern "C" {
#endif

int  PS3_Spu3D_Init(void);			/* 0 = hay SPU */
void PS3_Spu3D_Shutdown(void);
void PS3_Spu3D_SetVideoBuffer(const void* p);	/* Bdisp: la pantalla de 8 bits */

int  PS3_Spu3D_Begin(uint8_t* pData, int iW, int iH, int iPitch);	/* 1 = activo */
void PS3_Spu3D_End(void);
int  PS3_Spu3D_Active(void);

/* Antes de tocar [x, x + w) x [y, y + h) de la pantalla. */
/* Devuelve 1 si tuvo que esperar a algun SPU. */
int  PS3_Spu3D_WaitRect(int x, int y, int w, int h);
/* 1 si hay trabajos en vuelo que tocan esa zona (patch 22). */
int  PS3_Spu3D_Busy(int x, int y, int w, int h);
void PS3_Spu3D_WaitAll(void);

/* La tabla de luz de un RAlpha (256 filas sueltas) en una copia contigua.
 * 0 = ok. */
int  PS3_Spu3D_Light(uint8_t* const* ppRows, int iDepth, uint32_t* pEa, uint32_t* pId);
void PS3_Spu3D_FlushLights(void);	/* barrio nuevo */

/* Encola un trabajo. (x, y, w, h): la zona de pantalla que escribe (puede
 * ser vacia). SPU3D_F_CLEARZ = arbol nuevo; sin el, va al SPU del arbol. */
void PS3_Spu3D_Submit(const Spu3dJob* pJob, int x, int y, int w, int h);
/* Con datos de mas (hasta 512 bytes, quedan en el anillo; su direccion va en
 * meshEa): el mapa del alfa con mascara (patch 19). */
void PS3_Spu3D_SubmitEx(const Spu3dJob* pJob, int x, int y, int w, int h, const void* pExtra, int iExtra);

/* Para el [perf]: desde la llamada anterior. */
void PS3_Spu3D_TakeStats(uint32_t* pJobs, uint64_t* pBusyTicks, int* piSpus, uint32_t* pSkipped);
/* Trabajos de 3D y de alfa y sus ticks de SPU, desde la llamada anterior. */
void PS3_Spu3D_TakeStats2(uint32_t* pN3d, uint64_t* pB3d, uint32_t* pNA, uint64_t* pBA);

#ifdef __cplusplus
}
#endif

#endif /* PS3_SPU3D_H */
