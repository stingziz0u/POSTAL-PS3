/* ps3_prof.h -- tiempo por etapa del frame, al log cada 10 s (patch 15).
 *
 * Postal-PS3. Para saber donde se va el frame antes de mover trabajo a los
 * SPU: la logica (CRealm::Update), el dibujo de la escena (sprites 2D, los
 * con alfa aparte, y los personajes 3D), la presentacion y la mezcla de
 * audio (en su hilo). El timebase de la PPU (79.8 MHz), casi gratis.
 */

#ifndef PS3_PROF_H
#define PS3_PROF_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum
{
	PS3_PROF_UPDATE,	/* CRealm::Update: la logica de todas las cosas */
	PS3_PROF_SCENE,		/* CScene::Render: todo el dibujo de la escena */
	PS3_PROF_2D,		/* sprites 2D (el barrio incluido) */
	PS3_PROF_ALPHA,		/* de esos, los blits con alfa y el rayo X */
	PS3_PROF_3D,		/* personajes 3D: en la PPU, o armar el trabajo del SPU */
	PS3_PROF_PRESENT,	/* rspPresentFrame: el cuadro a la RSX */
	PS3_PROF_AUDIO,		/* la mezcla, en el hilo de audio */
	PS3_PROF_SPUWAIT,	/* la escena esperando a los SPU del 3D (patch 16) */
	PS3_PROF_BAND,		/* el segundo hilo dibujando su franja del 2D (patch 17) */
	PS3_PROF_BANDWAIT,	/* el hilo del juego esperando que termine la franja */
	PS3_PROF_WAIT1,		/* el hilo del juego esperando a un SPU antes de un sprite 2D (patch 22) */
	PS3_PROF_WAIT2,		/* lo mismo, el segundo hilo */
	PS3_PROF_COUNT
};

extern uint64_t g_au64Ps3Prof[PS3_PROF_COUNT];
extern uint32_t g_au32Ps3ProfN[PS3_PROF_COUNT];

static inline uint64_t PS3_ProfNow(void)
{
	uint64_t t;
	__asm__ volatile("mftb %0" : "=r"(t));
	return t;
}

static inline void PS3_ProfAdd(int iWhat, uint64_t u64Start)
{
	g_au64Ps3Prof[iWhat] += PS3_ProfNow() - u64Start;
	g_au32Ps3ProfN[iWhat]++;
}

/* Una vez por frame (rspPresentFrame): cada 10 s, una linea al log. */
void PS3_ProfFrame(void);

#ifdef __cplusplus
}
#endif

#endif /* PS3_PROF_H */
