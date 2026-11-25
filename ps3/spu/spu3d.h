/* spu3d.h -- los personajes 3D en los SPU (patch 16): lo que comparten la
 * PPU (RSPiX/Src/BLUE/ps3/ps3_spu3d.c) y el programa del SPU (spu3d.c).
 *
 * Cada SPU es un servidor de trabajos con su anillo en la memoria principal.
 * Un trabajo es un CScene::Render3D: transformar el mar de puntos, limpiar el
 * Z buffer si empieza un arbol (el padre), rasterizar la malla con el mismo
 * codigo de punto fijo de RSPiX (render.cpp) y dejar los pixeles en la
 * pantalla de 8 bits, directo o por el buffer de recorte + rspBlitT.
 *
 * La PPU escribe el trabajo, sube ctl.head y, si el SPU duerme, le manda la
 * senial 1. El SPU deja en stat.done cuantos termino (sus puts ya hechos).
 */

#ifndef SPU3D_H
#define SPU3D_H

#include <stdint.h>

#define SPU3D_MAX_Z		144	/* lado del Z buffer: 90 * escala 3D del barrio (1.6) */
#define SPU3D_MAX_PTS	2048	/* el pipeline de la PPU tiene lugar para 1000 */
#define SPU3D_RING		64	/* trabajos en vuelo por SPU */

#define SPU3D_F_CLEARZ		1	/* arbol nuevo: Z buffer a ZB_MIN_Z antes */
#define SPU3D_F_DRAW		2	/* rasterizar (si no, solo el clear) */
#define SPU3D_F_FOG			4	/* luz por profundidad (3DLighting = 1) */
#define SPU3D_F_INDIRECT	8	/* parcialmente afuera: buffer de recorte + blit */
#define SPU3D_F_ALPHA		16	/* patch 18: rspAlphaBlitT (fuego, humo), no es 3D */
#define SPU3D_F_OPAQUE		32	/* con ALPHA: el nivel es opaco (rspBlitT transparente 0) */
#define SPU3D_F_MASKED		64	/* con ALPHA: rspGeneralAlphaBlit, mascara por pixel (patch 19) */

/* Un trabajo ALPHA usa los mismos campos asi:
 *   sopEa, numPts	la imagen de origen (BMP8) y su pitch
 *   lightEa, lightId	la tabla del nivel (256 filas de 256, contigua)
 *   dstEa, dstPitch	la pantalla
 *   sx, sy		desde donde se lee el origen (ya recortado)
 *   bx, by, bw, bh	adonde va en la pantalla (ya recortado)
 * y con MASKED (patch 19):
 *   texEa, numTex	la fila 0 de la mascara (ya recortada) y su pitch
 *   meshEa		512 bytes: mapa[256] (valor de mascara -> tabla, 0xFE
 *			nada, 0xFF copiar) y hasta 32 tablas (ea, id)
 *   numTris		cuantas tablas */

typedef struct Spu3dJob
{
	float		m[12];		/* pantalla * vista * objeto, 3 filas de 4 */
	uint32_t	flags;
	uint32_t	sopEa, numPts;	/* RP3d (x, y, z, w) */
	uint32_t	meshEa, numTris;	/* 3 uint16 por triangulo */
	uint32_t	texEa, numTex;	/* un indice de color por triangulo */
	uint32_t	lightEa, lightId;	/* 256 filas de 256 (copia contigua del RAlpha) */
	uint32_t	dstEa, dstPitch;	/* pixel (0, 0) de la pantalla */
	int16_t		zw, zh;		/* Z buffer y buffer de recorte */
	int16_t		fogOffset, pad;
	int16_t		offX, offY;	/* sOffsetX/Y de RPipeLine::Render */
	int16_t		rx, ry;		/* la imagen donde cae Z (0, 0): pantalla o recorte */
	int16_t		x0, y0, x1, y1;	/* directo: la zona de la pantalla que se lee y escribe */
	int16_t		sx, sy, bx, by, bw, bh;	/* indirecto: el rspBlitT ya recortado */
} Spu3dJob;	/* 128 bytes */

typedef struct Spu3dCtl		/* la escribe la PPU */
{
	uint32_t	head;		/* trabajos encolados */
	uint32_t	quit;
	uint32_t	pad[30];
} Spu3dCtl;

typedef struct Spu3dStat	/* la escribe el SPU (los primeros 32 bytes) */
{
	uint32_t	done;		/* trabajos terminados */
	uint32_t	sleeping;	/* 1: esperando la senial; 2: termino (salir) */
	uint32_t	busy;		/* ticks del decrementador trabajando */
	uint32_t	skipped;	/* triangulos con indices fuera del mar de puntos */
	uint32_t	n3d, busy3d;	/* trabajos de 3D y sus ticks (patch 19) */
	uint32_t	nAlpha, busyAlpha;	/* trabajos de alfa y sus ticks */
	uint32_t	pad[24];
} Spu3dStat;

#endif /* SPU3D_H */
