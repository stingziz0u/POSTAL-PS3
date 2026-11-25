/* spu3d.c -- programa del SPU: los personajes 3D de Postal (patch 16).
 *
 * argumentos: 1 = anillo de Spu3dJob, 2 = Spu3dCtl, 3 = Spu3dStat (spu3d.h).
 *
 * Por trabajo, en orden:
 *  - CLEARZ: el Z buffer (en la LS, persiste entre trabajos: los hijos de un
 *    personaje, el arma, usan el Z del padre y van al mismo SPU).
 *  - DRAW: pide la zona de la pantalla (directo), transforma el mar de puntos
 *    como RPipeLine::Transform, rasteriza la malla por tandas con su color
 *    (o su fila de luz) y devuelve la zona. Indirecto: al buffer de recorte
 *    de la LS, despues el rspBlitT (transparente 0) a la pantalla y el
 *    recorte a 0 de nuevo (RPipeLine::ClearClipBuffer).
 * Los pixeles van y vienen por lineas alineadas a 16: los bytes de mas se
 * escriben con lo mismo que se leyo; la PPU no deja que nadie toque esa
 * zona mientras el trabajo esta en vuelo (ps3_spu3d.c, la grilla).
 */

#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>
#include <string.h>

#include "spu3d.h"
#include "spu3d_raster.h"

#define TAG_JOB		1
#define TAG_DST		2
#define TAG_IN		3
#define TAG_LIGHT	4
#define TAG_STAT	5

#define ZP			SPU3D_MAX_Z			/* pitch del Z buffer (int16) */
#define CP			SPU3D_MAX_Z			/* pitch del buffer de recorte */
#define TP			176					/* pitch de la zona de pantalla: 144 + 2 * 16 */
#define PT_CHUNK	256
#define TRI_CHUNK	512

static Spu3dJob job __attribute__((aligned(128)));
static uint32_t ctlBuf[32] __attribute__((aligned(128)));
static uint32_t statBuf[8] __attribute__((aligned(16)));

static int16_t zbuf[SPU3D_MAX_Z * ZP] __attribute__((aligned(128)));
static uint8_t clip[SPU3D_MAX_Z * CP] __attribute__((aligned(128)));
static uint8_t tile[SPU3D_MAX_Z * TP] __attribute__((aligned(128)));
static uint8_t light[256][256] __attribute__((aligned(128)));
static uint32_t lightTag[256];
static R3Pt pts[SPU3D_MAX_PTS];
static uint8_t raw[PT_CHUNK * 16 + 32] __attribute__((aligned(128)));
static uint8_t meshBuf[TRI_CHUNK * 6 + 32] __attribute__((aligned(128)));
static uint8_t texBuf[TRI_CHUNK + 32] __attribute__((aligned(128)));

static uint64_t ringEa, ctlEa, statEa;
static uint32_t skipped;
/* light[256][256] es una cache de filas: la fila c es la fila c de la tabla
 * lightTag[c] (una de luz para el 3D o una de alfa, los ids no se repiten). */
static uint8_t extra[512] __attribute__((aligned(128)));	/* alfa con mascara: mapa + tablas */
static uint32_t n3d, nAlpha, busy3d, busyAlpha;

static void
waitTag(uint32_t tag)
{
	mfc_write_tag_mask(1 << tag);
	mfc_read_tag_status_all();
}

/* [ea, ea + size) a la LS, alineado: devuelve donde quedo ea. size <= 16 KB - 32 */
static uint8_t*
getAligned(uint8_t* ls, uint32_t ea, uint32_t size, uint32_t tag)
{
	uint32_t a = ea & ~15u;
	uint32_t n = (ea + size + 15 - a) & ~15u;
	mfc_get(ls, a, n, tag, 0, 0);
	return ls + (ea - a);
}

static void
putStat(void)
{
	mfc_put(statBuf, statEa, 32, TAG_STAT, 0, 0);
	waitTag(TAG_STAT);
}

/* Linea zy de la pantalla (directo): su pixel z x = 0 en la LS. */
static uint32_t
dstRowEa(int zy, int zx)
{
	return job.dstEa + (uint32_t)((int32_t)(job.ry + zy) * (int32_t)job.dstPitch + job.rx + zx);
}

static void
dstRows(int put)
{
	int zx0 = job.x0 - job.rx, zx1 = job.x1 - job.rx;
	int zy0 = job.y0 - job.ry, zy1 = job.y1 - job.ry;
	int zy;
	if (zx0 < 0) zx0 = 0;
	if (zx1 > job.zw) zx1 = job.zw;
	if (zy0 < 0) zy0 = 0;
	if (zy1 > job.zh) zy1 = job.zh;
	if (zx0 >= zx1 || zy0 >= zy1)
		return;
	for (zy = zy0; zy < zy1; zy++)
	{
		uint32_t ea = dstRowEa(zy, zx0);
		uint32_t a = ea & ~15u;
		uint32_t e = (dstRowEa(zy, zx1) + 15) & ~15u;
		uint8_t* ls = r3_row[zy] + zx0 - (ea - a);
		if (put)
			mfc_put(ls, a, e - a, TAG_DST, 0, 0);
		else
			mfc_get(ls, a, e - a, TAG_DST, 0, 0);
	}
}

static void
clearZ(void)
{
	vector signed short v = spu_splats((short)-32768);
	vector signed short* p = (vector signed short*)zbuf;
	int n = (job.zh * ZP) / 8, i;
	for (i = 0; i < n; i++)
		p[i] = v;
}

static void
clearClip(void)
{
	vector unsigned char v = spu_splats((unsigned char)0);
	vector unsigned char* p = (vector unsigned char*)clip;
	int n = (job.zh * CP) / 16, i;
	for (i = 0; i < n; i++)
		p[i] = v;
}

static void
transform(void)
{
	uint32_t i, j, n = job.numPts;
	const float* m = job.m;
	for (i = 0; i < n; i += PT_CHUNK)
	{
		uint32_t c = n - i > PT_CHUNK ? PT_CHUNK : n - i;
		const uint8_t* src = getAligned(raw, job.sopEa + i * 16, c * 16, TAG_IN);
		waitTag(TAG_IN);
		for (j = 0; j < c; j++)
		{
			const float* v = (const float*)(src + j * 16);
			float x = v[0], y = v[1], z = v[2], w = v[3];
			R3Pt* o = &pts[i + j];
			o->x = x * m[0] + y * m[1] + z * m[2] + w * m[3];
			o->y = x * m[4] + y * m[5] + z * m[6] + w * m[7];
			o->z = x * m[8] + y * m[9] + z * m[10] + w * m[11];
		}
	}
}

static void
raster(void)
{
	uint32_t t, i, n = job.numTris;
	int fog = (job.flags & SPU3D_F_FOG) != 0;
	for (t = 0; t < n; t += TRI_CHUNK)
	{
		uint32_t c = n - t > TRI_CHUNK ? TRI_CHUNK : n - t;
		uint32_t ct = 0;
		const uint8_t* mesh = getAligned(meshBuf, job.meshEa + t * 6, c * 6, TAG_IN);
		const uint8_t* tex = texBuf;
		if (t < job.numTex)
		{
			ct = job.numTex - t > c ? c : job.numTex - t;
			tex = getAligned(texBuf, job.texEa + t, ct, TAG_IN);
		}
		waitTag(TAG_IN);

		if (fog)
		{
			int need = 0;
			for (i = 0; i < c; i++)
			{
				uint32_t col = i < ct ? tex[i] : 0;
				if (lightTag[col] != job.lightId)
				{
					lightTag[col] = job.lightId;
					mfc_get(light[col], job.lightEa + col * 256, 256, TAG_LIGHT, 0, 0);
					need = 1;
				}
			}
			if (need)
				waitTag(TAG_LIGHT);
		}

		for (i = 0; i < c; i++)
		{
			const uint16_t* tri = (const uint16_t*)(mesh + i * 6);
			uint32_t v1 = tri[0], v2 = tri[1], v3 = tri[2];
			uint8_t col = i < ct ? tex[i] : 0;
			const R3Pt *p1, *p2, *p3;
			if (v1 >= job.numPts || v2 >= job.numPts || v3 >= job.numPts)
			{
				skipped++;
				continue;
			}
			p1 = &pts[v1];
			p2 = &pts[v2];
			p3 = &pts[v3];
			if (fog)
				R3_Tri(p1, p2, p3, light[col], 0);
			else
			{
				/* RPipeLine::NotCulled */
				float ax = p2->x - p1->x, ay = p2->y - p1->y;
				float bx = p3->x - p1->x, by = p3->y - p1->y;
				if (ax * by - ay * bx >= 0)
					continue;
				R3_Tri(p1, p2, p3, 0, col);
			}
		}
	}
}

/* rspBlitT(0, recorte, pantalla, sx, sy, bx, by, bw, bh): ya recortado a la
 * pantalla; la fuente fuera del recorte cuenta como transparente. */
static void
blitClip(void)
{
	int j, i;
	if (job.bw <= 0 || job.bh <= 0)
		return;
	for (j = 0; j < job.bh; j++)
	{
		uint32_t ea = job.dstEa + (uint32_t)((int32_t)(job.by + j) * (int32_t)job.dstPitch + job.bx);
		uint32_t a = ea & ~15u;
		uint32_t e = (ea + job.bw + 15) & ~15u;
		mfc_get(tile + j * TP, a, e - a, TAG_DST, 0, 0);
	}
	waitTag(TAG_DST);
	for (j = 0; j < job.bh; j++)
	{
		uint32_t ea = job.dstEa + (uint32_t)((int32_t)(job.by + j) * (int32_t)job.dstPitch + job.bx);
		uint8_t* d = tile + j * TP + (ea & 15);
		int sy = job.sy + j;
		if ((unsigned)sy >= (unsigned)job.zh)
			continue;
		for (i = 0; i < job.bw; i++)
		{
			int sx = job.sx + i;
			uint8_t s = (unsigned)sx < (unsigned)job.zw ? clip[sy * CP + sx] : 0;
			d[i] = s ? s : d[i];
		}
	}
	for (j = 0; j < job.bh; j++)
	{
		uint32_t ea = job.dstEa + (uint32_t)((int32_t)(job.by + j) * (int32_t)job.dstPitch + job.bx);
		uint32_t a = ea & ~15u;
		uint32_t e = (ea + job.bw + 15) & ~15u;
		mfc_put(tile + j * TP, a, e - a, TAG_DST, 0, 0);
	}
}

/* El alfa (patch 18/19): rspAlphaBlitT (sombras, humo) y rspGeneralAlphaBlit
 * (fuego, explosiones: mascara por pixel). Por tiras de hasta 112 x 72: el
 * origen en clip[] (filas 0..71), la mascara en clip[] (72..143) y la
 * pantalla en tile[]. Las filas de tabla que hacen falta (una por color de
 * origen) se traen a la cache light[]; con mascara, una pasada por tabla. */
#define ACOLS	112
#define AROWS	72
#define A_SKIP	0xFE
#define A_COPY	0xFF

/* Trae las filas (tabla id/ea) de los colores marcados en want[]. */
static void
needRows(const uint8_t* want, uint32_t ea, uint32_t id)
{
	int c, any = 0;
	for (c = 0; c < 256; c++)
		if (want[c] && lightTag[c] != id)
		{
			lightTag[c] = id;
			mfc_get(light[c], ea + c * 256, 256, TAG_LIGHT, 0, 0);
			any = 1;
		}
	if (any)
		waitTag(TAG_LIGHT);
}

/* Con mascara (patch 21): antes era una pasada por tabla (hasta 32) sobre
 * toda la tira, ~1 ms por trabajo con mucho fuego. Ahora cada par (tabla,
 * color de origen) que aparece recibe una fila de light[] (hasta A_NSLOT por
 * vuelta), todas se piden de una y se aplican en una pasada; si no entran,
 * otra vuelta con los pixeles que quedaron. Cada pixel usa una sola tabla,
 * asi que el orden no cambia el resultado. code[] y slot[][] van en pts[]
 * (solo lo usa el 3D dentro de su trabajo). */
#define A_NSLOT	253
#define A_PEND	0xFD
#define A_NONE	0xFF

static void
maskedStrip(int rows, int cols, int y0, int x0, const uint8_t* map,
	const uint32_t* tabs, int ntab)
{
	uint8_t* code = (uint8_t*)pts;					/* [AROWS * ACOLS] */
	uint8_t (*slot)[256] = (uint8_t (*)[256])((uint8_t*)pts + 8192);	/* [32][256] */
	int i, j, s, ns, pend, any = 0;

#define SROW(j)	(clip + (j) * CP + ((job.sopEa + (uint32_t)((job.sy + y0 + (j)) * (int32_t)job.numPts + job.sx + x0)) & 15))
#define DROW(j)	(tile + (j) * TP + ((job.dstEa + (uint32_t)((job.by + y0 + (j)) * (int32_t)job.dstPitch + job.bx + x0)) & 15))
#define MROW(j)	(clip + (AROWS + (j)) * CP + ((job.texEa + (uint32_t)((y0 + (j)) * (int32_t)job.numTex + x0)) & 15))

	/* lo opaco se copia; lo que mezcla queda pendiente */
	for (j = 0; j < rows; j++)
	{
		const uint8_t* ps = SROW(j);
		const uint8_t* pm = MROW(j);
		uint8_t* pd = DROW(j);
		uint8_t* pc = code + j * ACOLS;
		for (i = 0; i < cols; i++)
		{
			uint8_t t = map[pm[i]];
			if (t == A_COPY)
			{
				pd[i] = ps[i];
				pc[i] = A_SKIP;
			}
			else if (t < ntab)
			{
				pc[i] = A_PEND;
				any = 1;
			}
			else
				pc[i] = A_SKIP;
		}
	}
	if (!any)
		goto out;

	do
	{
		memset(slot, A_NONE, 32 * 256);
		ns = 0;
		pend = 0;
		for (j = 0; j < rows; j++)
		{
			const uint8_t* ps = SROW(j);
			const uint8_t* pm = MROW(j);
			uint8_t* pc = code + j * ACOLS;
			for (i = 0; i < cols; i++)
			{
				uint8_t t, c;
				if (pc[i] != A_PEND)
					continue;
				t = map[pm[i]];
				c = ps[i];
				s = slot[t][c];
				if (s == A_NONE)
				{
					if (ns >= A_NSLOT)
					{
						pend = 1;
						continue;
					}
					s = ns++;
					slot[t][c] = (uint8_t)s;
					lightTag[s] = 0;	/* la fila ya no es la de la cache */
					mfc_get(light[s], tabs[t * 2] + (uint32_t)c * 256, 256, TAG_LIGHT, 0, 0);
				}
				pc[i] = (uint8_t)s;
			}
		}
		waitTag(TAG_LIGHT);
		for (j = 0; j < rows; j++)
		{
			uint8_t* pd = DROW(j);
			uint8_t* pc = code + j * ACOLS;
			for (i = 0; i < cols; i++)
			{
				s = pc[i];
				if (s < A_NSLOT)
				{
					pd[i] = light[s][pd[i]];
					pc[i] = A_SKIP;
				}
			}
		}
	} while (pend);
out:
	;
#undef SROW
#undef DROW
#undef MROW
}

static void
alphaJob(void)
{
	int x0, y0, j, i;
	int opaque = (job.flags & SPU3D_F_OPAQUE) != 0;
	int masked = (job.flags & SPU3D_F_MASKED) != 0;
	const uint8_t* map = extra;
	const uint32_t* tabs = (const uint32_t*)(extra + 256);	/* ea, id por tabla */
	int ntab = 0;
	uint8_t want[256];

	if (job.bw <= 0 || job.bh <= 0)
		return;
	if (masked)
	{
		mfc_get(extra, job.meshEa, 512, TAG_IN, 0, 0);
		waitTag(TAG_IN);
		ntab = job.numTris > 32 ? 32 : (int)job.numTris;
	}

	for (y0 = 0; y0 < job.bh; y0 += AROWS)
	{
		int rows = job.bh - y0 > AROWS ? AROWS : job.bh - y0;
		for (x0 = 0; x0 < job.bw; x0 += ACOLS)
		{
			int cols = job.bw - x0 > ACOLS ? ACOLS : job.bw - x0;
			for (j = 0; j < rows; j++)
			{
				uint32_t sea = job.sopEa + (uint32_t)((job.sy + y0 + j) * (int32_t)job.numPts + job.sx + x0);
				uint32_t dea = job.dstEa + (uint32_t)((job.by + y0 + j) * (int32_t)job.dstPitch + job.bx + x0);
				uint32_t sa = sea & ~15u, se = (sea + cols + 15) & ~15u;
				uint32_t da = dea & ~15u, de = (dea + cols + 15) & ~15u;
				mfc_get(clip + j * CP, sa, se - sa, TAG_IN, 0, 0);
				mfc_get(tile + j * TP, da, de - da, TAG_DST, 0, 0);
				if (masked)
				{
					uint32_t mea = job.texEa + (uint32_t)((y0 + j) * (int32_t)job.numTex + x0);
					uint32_t ma = mea & ~15u, me = (mea + cols + 15) & ~15u;
					mfc_get(clip + (AROWS + j) * CP, ma, me - ma, TAG_IN, 0, 0);
				}
			}
			waitTag(TAG_IN);
			waitTag(TAG_DST);

#define SROW(j)	(clip + (j) * CP + ((job.sopEa + (uint32_t)((job.sy + y0 + (j)) * (int32_t)job.numPts + job.sx + x0)) & 15))
#define DROW(j)	(tile + (j) * TP + ((job.dstEa + (uint32_t)((job.by + y0 + (j)) * (int32_t)job.dstPitch + job.bx + x0)) & 15))
#define MROW(j)	(clip + (AROWS + (j)) * CP + ((job.texEa + (uint32_t)((y0 + (j)) * (int32_t)job.numTex + x0)) & 15))

			if (masked)
				maskedStrip(rows, cols, y0, x0, map, tabs, ntab);
			else if (opaque)
			{
				for (j = 0; j < rows; j++)
				{
					const uint8_t* ps = SROW(j);
					uint8_t* pd = DROW(j);
					for (i = 0; i < cols; i++)
					{
						uint8_t c = ps[i];
						pd[i] = c ? c : pd[i];
					}
				}
			}
			else
			{
				memset(want, 0, sizeof(want));
				for (j = 0; j < rows; j++)
				{
					const uint8_t* ps = SROW(j);
					for (i = 0; i < cols; i++)
						want[ps[i]] = 1;
				}
				want[0] = 0;
				needRows(want, job.lightEa, job.lightId);
				for (j = 0; j < rows; j++)
				{
					const uint8_t* ps = SROW(j);
					uint8_t* pd = DROW(j);
					for (i = 0; i < cols; i++)
					{
						uint8_t c = ps[i];
						uint8_t d = pd[i];
						uint8_t b = light[c][d];
						pd[i] = c ? b : d;
					}
				}
			}
#undef SROW
#undef DROW
#undef MROW

			for (j = 0; j < rows; j++)
			{
				uint32_t dea = job.dstEa + (uint32_t)((job.by + y0 + j) * (int32_t)job.dstPitch + job.bx + x0);
				uint32_t da = dea & ~15u, de = (dea + cols + 15) & ~15u;
				mfc_put(tile + j * TP, da, de - da, TAG_DST, 0, 0);
			}
			waitTag(TAG_DST);
		}
	}
	/* el recorte queda en 0 para el 3D indirecto */
	{
		vector unsigned char v = spu_splats((unsigned char)0);
		vector unsigned char* p = (vector unsigned char*)clip;
		int n = (SPU3D_MAX_Z * CP) / 16;
		for (i = 0; i < n; i++)
			p[i] = v;
	}
}

static void
process(void)
{
	int zy;

	if (job.flags & SPU3D_F_ALPHA)
	{
		alphaJob();
		return;
	}

	if (job.zw <= 0 || job.zw > SPU3D_MAX_Z || job.zh <= 0 || job.zh > SPU3D_MAX_Z)
		return;
	if (job.flags & SPU3D_F_CLEARZ)
		clearZ();
	if (!(job.flags & SPU3D_F_DRAW) || job.numPts == 0 || job.numPts > SPU3D_MAX_PTS)
		return;

	r3_zbuf = zbuf;
	r3_zp = ZP;
	r3_zh = job.zh;
	r3_offX = job.offX;
	r3_offY = job.offY;
	r3_fogOffset = job.fogOffset;

	if (job.flags & SPU3D_F_INDIRECT)
	{
		/* el recorte es zw x zh; Z (0, 0) cae en (rx, ry) */
		for (zy = 0; zy < job.zh; zy++)
		{
			int cy = zy + job.ry;
			r3_row[zy] = (unsigned)cy < (unsigned)job.zh ? clip + cy * CP + job.rx : 0;
		}
		r3_xlo = job.rx < 0 ? -job.rx : 0;
		r3_xhi = job.zw - (job.rx > 0 ? job.rx : 0);
	}
	else
	{
		for (zy = 0; zy < job.zh; zy++)
			r3_row[zy] = tile + zy * TP + (dstRowEa(zy, 0) & 15);
		r3_xlo = 0;
		r3_xhi = job.zw;
		dstRows(0);
	}

	transform();
	waitTag(TAG_DST);
	raster();

	if (job.flags & SPU3D_F_INDIRECT)
	{
		blitClip();
		clearClip();
	}
	else
		dstRows(1);
	waitTag(TAG_DST);
}

/* Hay trabajo? (lee ctl) */
static uint32_t
readHead(void)
{
	mfc_get(ctlBuf, ctlEa, 128, TAG_JOB, 0, 0);
	waitTag(TAG_JOB);
	return ctlBuf[0];
}

/* ~3 us sin depender del decrementador */
static void
delay(void)
{
	volatile int i;
	for (i = 0; i < 1000; i++)
		;
}

int
main(uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
	uint32_t done = 0, head = 0, busy = 0;
	(void)arg4;
	ringEa = arg1;
	ctlEa = arg2;
	statEa = arg3;

	R3_InitTables();
	memset(lightTag, 0, sizeof(lightTag));
	spu_writech(SPU_WrDec, 0xFFFFFFFFu);

	memset(statBuf, 0, sizeof(statBuf));
	putStat();

	for (;;)
	{
		if (head == done)
		{
			/* esperar: ~2 ms mirando, despues dormir hasta la senial */
			uint32_t polls = 0;
			for (;;)
			{
				head = readHead();
				if (ctlBuf[1] || head != done)
					break;
				if (++polls > 600)
				{
					statBuf[1] = 1;
					putStat();
					head = readHead();
					if (ctlBuf[1] || head != done)
					{
						statBuf[1] = 0;
						putStat();
						break;
					}
					spu_read_signal1();
					statBuf[1] = 0;
					putStat();
					polls = 0;
					continue;
				}
				delay();
			}
			if (ctlBuf[1])
				break;
			continue;
		}

		{
			uint32_t t0 = spu_readch(SPU_RdDec), dt;
			mfc_get(&job, ringEa + (done % SPU3D_RING) * sizeof(Spu3dJob), sizeof(Spu3dJob), TAG_JOB, 0, 0);
			waitTag(TAG_JOB);
			process();
			dt = t0 - spu_readch(SPU_RdDec);
			busy += dt;
			if (job.flags & SPU3D_F_ALPHA)
			{
				nAlpha++;
				busyAlpha += dt;
			}
			else
			{
				n3d++;
				busy3d += dt;
			}
		}
		done++;
		statBuf[0] = done;
		statBuf[2] = busy;
		statBuf[3] = skipped;
		statBuf[4] = n3d;
		statBuf[5] = busy3d;
		statBuf[6] = nAlpha;
		statBuf[7] = busyAlpha;
		putStat();
	}
	/* que la PPU sepa que salio, y salir como hilo de SPU (con return solo,
	 * el grupo no termina y sysSpuThreadGroupJoin no vuelve: la consola se
	 * reiniciaba al salir al XMB, patch 17) */
	statBuf[1] = 2;
	putStat();
	spu_thread_exit(0);
	return 0;
}
