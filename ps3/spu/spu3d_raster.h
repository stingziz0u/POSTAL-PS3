/* spu3d_raster.h -- DrawTri_ZColorFog / DrawTri_ZColor de RSPiX
 * (GREEN/3D/render.cpp) para el SPU (patch 16).
 *
 * El mismo punto fijo 16.16, el mismo orden de puntos, las mismas pendientes
 * y el mismo recorrido por lineas: da los mismos pixeles que la PPU. Lo que
 * cambia:
 *  - Las divisiones por la altura (el SPU no divide enteros) van con un
 *    reciproco exacto: q = floor(n * M / 2^(31 + l)) da el cociente exacto
 *    para n < 2^31 y d <= 2^l (Granlund-Montgomery).
 *  - Cada linea se recorta al Z buffer (y al buffer de recorte): en la PPU un
 *    triangulo fuera de la esfera escribiria fuera del Z buffer.
 *  - El indice de luz (fog) se recorta a 0..255 en lugar de leer fuera de la
 *    fila del RAlpha.
 *  - El z de los puntos no tiene la parte fraccionaria basura de la pila
 *    (RRenderPt32 sin inicializar en render.cpp): sub-unidad, no se ve.
 *
 * Se incluye en el programa del SPU y en la prueba del host (tools/), que lo
 * compara pixel a pixel con render.cpp.
 */

#ifndef SPU3D_RASTER_H
#define SPU3D_RASTER_H

#include <stdint.h>

typedef struct R3Pt
{
	float x, y, z;
} R3Pt;

/* Estado del destino, lo arma el que llama antes de rasterizar. */
static int16_t*	r3_zbuf;		/* Z buffer, pitch R3_ZP */
static int		r3_zp;			/* pitch del Z buffer en int16 */
static uint8_t*	r3_row[SPU3D_MAX_Z];	/* pixel z x = 0 de cada linea z y; NULL = no dibujar */
static int		r3_zh;			/* lineas */
static int		r3_xlo, r3_xhi;	/* z x validos: [xlo, xhi) */
static int		r3_offX, r3_offY;	/* sOffsetX/Y: z = render + off */
static int		r3_fogOffset;
static uint32_t	r3_oneOver[1280];	/* RInitNum::OneOver */
static uint32_t	r3_magic[2048];
static uint8_t	r3_shift[2048];

static void
R3_InitTables(void)
{
	int i;
	r3_oneOver[0] = 2147483647u;
	r3_oneOver[1] = 65535u;
	for (i = 2; i < 1280; i++)
		r3_oneOver[i] = (uint32_t)(65536 / i);
	for (i = 2; i < 2048; i++)
	{
		int l = 0;
		while ((1 << l) < i)
			l++;
		r3_magic[i] = (uint32_t)((((uint64_t)1 << (31 + l)) + (uint64_t)i - 1) / (uint64_t)i);
		r3_shift[i] = (uint8_t)(l - 1);
	}
}

/* floor(n * m / 2^32) con productos de 16 x 16 (n < 2^31). */
static inline uint32_t
R3_MulHi(uint32_t n, uint32_t m)
{
	uint32_t nh = n >> 16, nl = n & 0xFFFF;
	uint32_t mh = m >> 16, ml = m & 0xFFFF;
	uint32_t a = nl * ml;
	uint32_t u = nh * ml + (a >> 16);
	uint32_t v = nl * mh + (u & 0xFFFF);
	return nh * mh + (u >> 16) + (v >> 16);
}

/* a / d de C (trunca hacia cero). */
static inline int32_t
R3_Div(int32_t a, int32_t d)
{
	if ((uint32_t)(d - 2) < 2046u && a != (int32_t)0x80000000)
	{
		uint32_t n = a < 0 ? (uint32_t)(-a) : (uint32_t)a;
		uint32_t q = R3_MulHi(n, r3_magic[d]) >> r3_shift[d];
		return a < 0 ? -(int32_t)q : (int32_t)q;
	}
	if (d == 1)
		return a;
	if (d == 0)
		return 0;	/* no pasa: render.cpp no divide por 0 */
	return a / d;
}

/* fzinc de una linea: (z_fin - z_ini) * OneOver[xdel], como uint32. */
static inline int32_t
R3_ZInc(int dz, int xdel)
{
	uint32_t oo = (xdel >= 0 && xdel < 1280) ? r3_oneOver[xdel] : (uint32_t)(65536 / xdel);
	return (int32_t)((uint32_t)dz * oo);
}

#define R3_MOD(v)	((int16_t)((int32_t)(v) >> 16))
/* REAL -> int16 -> parte entera de un 16.16 (como .mod = int16_t(p->x)) */
#define R3_FIX(f)	((int32_t)((uint32_t)(uint16_t)(int16_t)(int32_t)(f) << 16))
#define R3_HI(m)	((int32_t)((uint32_t)(int32_t)(m) << 16))

/* Una linea: los pixeles x = xa..xb (relativos al punto 1) de la linea zy,
 * con z fz al principio y fzinc por pixel. */
static inline void
R3_Span(int zy, int basex, int xa, int xb, int32_t fz, int32_t fzinc,
	const uint8_t* fog, uint8_t flat)
{
	int zx0, n, i;
	int16_t* z;
	uint8_t* c;

	if ((unsigned)zy >= (unsigned)r3_zh)
		return;
	c = r3_row[zy];
	if (c == 0)
		return;
	n = xb - xa + 1;
	if (n <= 0)
		return;
	zx0 = basex + xa;
	if (zx0 < r3_xlo)
	{
		int d = r3_xlo - zx0;
		fz = (int32_t)((uint32_t)fz + (uint32_t)d * (uint32_t)fzinc);
		n -= d;
		zx0 = r3_xlo;
	}
	if (zx0 + n > r3_xhi)
		n = r3_xhi - zx0;
	if (n <= 0)
		return;

	z = r3_zbuf + zy * r3_zp + zx0;
	c += zx0;
	if (fog)
	{
		for (i = 0; i < n; i++)
		{
			int16_t m = R3_MOD(fz);
			int16_t old = z[i];
			int idx = r3_fogOffset + (int8_t)(m >> 8);
			uint8_t col, oldc = c[i];
			idx = idx < 0 ? 0 : (idx > 255 ? 255 : idx);
			col = fog[idx];
			z[i] = m > old ? m : old;
			c[i] = m > old ? col : oldc;
			fz = (int32_t)((uint32_t)fz + (uint32_t)fzinc);
		}
	}
	else
	{
		for (i = 0; i < n; i++)
		{
			int16_t m = R3_MOD(fz);
			int16_t old = z[i];
			uint8_t oldc = c[i];
			z[i] = m > old ? m : old;
			c[i] = m > old ? flat : oldc;
			fz = (int32_t)((uint32_t)fz + (uint32_t)fzinc);
		}
	}
}

typedef struct R3V
{
	int32_t x;	/* 16.16, frac = 1/2 */
	int16_t y;
	int32_t z;	/* 16.16, frac = 0 */
} R3V;

#define R3_SWAP(a, b)	do { const R3V* t_ = (a); (a) = (b); (b) = t_; } while (0)

/* DrawTri_ZColorFog (fog != NULL: color = fog[...]) o DrawTri_ZColor. */
static void
R3_Tri(const R3Pt* p1, const R3Pt* p2, const R3Pt* p3, const uint8_t* fog, uint8_t flat)
{
	R3V pt1, pt2, pt3;
	const R3V *pv1 = &pt1, *pv2 = &pt2, *pv3 = &pt3;
	int16_t y2, y3, ybot, sBaseZ, xdel;
	int32_t fx1, fz1, fx2, fx3, fz2, fz3, fx2inc = 0, fz2inc = 0, fx3inc, fz3inc;
	int32_t x2, x3, z2, z3, fz, fzinc = 0;
	int basex, basey, y, k;

	pt1.x = R3_FIX(p1->x) | 32768;
	pt1.y = (int16_t)(int32_t)p1->y;
	pt1.z = R3_FIX(p1->z);
	pt2.x = R3_FIX(p2->x) | 32768;
	pt2.y = (int16_t)(int32_t)p2->y;
	pt2.z = R3_FIX(p2->z);
	pt3.x = R3_FIX(p3->x) | 32768;
	pt3.y = (int16_t)(int32_t)p3->y;
	pt3.z = R3_FIX(p3->z);

	if (pv1->y > pv2->y) R3_SWAP(pv1, pv2);
	if (pv1->y > pv3->y) R3_SWAP(pv1, pv3);
	if (pv2->y > pv3->y) R3_SWAP(pv2, pv3);

	y2 = (int16_t)(pv2->y - pv1->y);
	y3 = (int16_t)(pv3->y - pv1->y);
	ybot = (int16_t)(y3 - y2);

	if (y2 + y3 == 0)
		return;

	fx1 = pv1->x;
	fz1 = pv1->z;
	fx2 = pv2->x - fx1;
	fx3 = pv3->x - fx1;
	fz2 = pv2->z - fz1;
	fz3 = pv3->z - fz1;

	/* Triangulo de arriba plano */
	if (y2 == 0)
		{
		int32_t fx1inc, fz1inc, x1, z1;

		if (pv2->x < pv1->x) R3_SWAP(pv1, pv2);
		fx1 = pv1->x;
		fz1 = pv1->z;
		fx2 = pv2->x - fx1;
		fx3 = pv3->x - fx1;
		fz2 = pv2->z - fz1;
		fz3 = pv3->z - fz1;
		sBaseZ = R3_MOD(pv1->z);

		fx1inc = R3_Div(fx3, y3);
		fz1inc = R3_Div(fz3, y3);
		fx2inc = R3_Div(fx3 - fx2, y3);
		fz2inc = R3_Div(fz3 - fz2, y3);

		x1 = pv1->x & 0xFFFF;
		x2 = fx2;
		z1 = pv1->z & 0xFFFF;
		z2 = fz2;

		basex = R3_MOD(pv1->x) + r3_offX;
		basey = pv1->y + r3_offY;

		for (y = y3, k = 1; y; y--, k++)
			{
			x2 += fx2inc;
			x1 += fx1inc;
			z2 += fz2inc;
			z1 += fz1inc;

			fz = z1 + R3_HI(sBaseZ);
			xdel = (int16_t)(R3_MOD(x2) - R3_MOD(x1));
			if (xdel) fzinc = R3_ZInc(R3_MOD(z2) - R3_MOD(z1), xdel);
			R3_Span(basey + k, basex, R3_MOD(x1), R3_MOD(x2), fz, fzinc, fog, flat);
			}
		return;
		}

	if (y2) { fx2inc = R3_Div(fx2, y2); fz2inc = R3_Div(fz2, y2); }
	fx3inc = R3_Div(fx3, y3);
	fz3inc = R3_Div(fz3, y3);

	x2 = x3 = pv1->x & 0xFFFF;
	z2 = z3 = pv1->z & 0xFFFF;
	sBaseZ = R3_MOD(pv1->z);
	basex = R3_MOD(pv1->x) + r3_offX;
	basey = pv1->y + r3_offY;
	k = 1;

	if (fx2inc <= fx3inc)
		{
		for (y = y2; y; y--, k++)
			{
			x2 += fx2inc; x3 += fx3inc; z2 += fz2inc; z3 += fz3inc;
			fz = z2 + R3_HI(sBaseZ);
			xdel = (int16_t)(R3_MOD(x3) - R3_MOD(x2));
			if (xdel) fzinc = R3_ZInc(R3_MOD(z3) - R3_MOD(z2), xdel);
			R3_Span(basey + k, basex, R3_MOD(x2), R3_MOD(x3), fz, fzinc, fog, flat);
			}
		if (ybot)
			{
			fx2inc = R3_Div(fx3 - fx2, ybot);
			fz2inc = R3_Div(fz3 - fz2, ybot);
			for (y = ybot; y; y--, k++)
				{
				x2 += fx2inc; x3 += fx3inc; z2 += fz2inc; z3 += fz3inc;
				fz = z2 + R3_HI(sBaseZ);
				xdel = (int16_t)(R3_MOD(x3) - R3_MOD(x2));
				if (xdel) fzinc = R3_ZInc(R3_MOD(z3) - R3_MOD(z2), xdel);
				R3_Span(basey + k, basex, R3_MOD(x2), R3_MOD(x3), fz, fzinc, fog, flat);
				}
			}
		}
	else
		{
		for (y = y2; y; y--, k++)
			{
			x2 += fx2inc; x3 += fx3inc; z2 += fz2inc; z3 += fz3inc;
			fz = z3 + R3_HI(sBaseZ);
			xdel = (int16_t)(R3_MOD(x2) - R3_MOD(x3));
			if (xdel) fzinc = R3_ZInc(R3_MOD(z2) - R3_MOD(z3), xdel);
			R3_Span(basey + k, basex, R3_MOD(x3), R3_MOD(x2), fz, fzinc, fog, flat);
			}
		if (ybot)
			{
			fx2inc = R3_Div(fx3 - fx2, ybot);
			fz2inc = R3_Div(fz3 - fz2, ybot);
			for (y = ybot; y; y--, k++)
				{
				x2 += fx2inc; x3 += fx3inc; z2 += fz2inc; z3 += fz3inc;
				fz = z3 + R3_HI(sBaseZ);
				xdel = (int16_t)(R3_MOD(x2) - R3_MOD(x3));
				if (xdel) fzinc = R3_ZInc(R3_MOD(z2) - R3_MOD(z3), xdel);
				R3_Span(basey + k, basex, R3_MOD(x3), R3_MOD(x2), fz, fzinc, fog, flat);
				}
			}
		}
	}

#endif /* SPU3D_RASTER_H */
