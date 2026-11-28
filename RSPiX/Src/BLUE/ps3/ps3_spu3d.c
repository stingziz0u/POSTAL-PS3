/* ps3_spu3d.c -- los personajes 3D en los SPU (patch 16), lado de la PPU.
 *
 * SPU3D_NSPU hilos de SPU (un grupo de un hilo cada uno) con el programa de
 * ps3/spu/spu3d.c, cada uno con su anillo de trabajos.
 *
 * Orden: la escena se pinta de atras para adelante, asi que un trabajo en
 * vuelo no puede cruzarse con nada que se pinte despues sobre la misma zona.
 * Una grilla de celdas de 32x32 sobre la pantalla guarda, por SPU, el ultimo
 * trabajo que escribe en cada celda (su numero + 1). Un blit 2D espera solo
 * a los SPU con trabajos pendientes en sus celdas; un trabajo nuevo que pisa
 * la zona de otro va al mismo SPU (su cola ya los ordena) o espera.
 *
 * Arbol: el Z buffer vive en la LS del SPU; el padre (CLEARZ) elige SPU y
 * sus hijos (el arma) van al mismo.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <sys/stat.h>
#include <sys/spu.h>
#include <ppu-types.h>

#include "ps3_spu3d.h"
#include "ps3_log.h"
#include "ps3_prof.h"

#define SPU3D_NSPU	4
#define CELL		16	/* patch 19: celdas de 16 (antes 32), las lineas van alineadas a 16 */
#define LIGHTS		32	/* las de luz y, desde el patch 18, las de alfa (una por nivel) */

extern const uint8_t spu3d_elf[];

typedef struct Ctx
{
	Spu3dJob	ring[SPU3D_RING];
	uint8_t		extra[SPU3D_RING][512];	/* el mapa del alfa con mascara (patch 19) */
	Spu3dCtl	ctl;
	Spu3dStat	stat;
	uint32_t	head;
	sys_spu_group_t	group;
	sys_spu_thread_t	thread;
	uint32_t	lastDone, lastBusy, last3d, lastB3d, lastA, lastBA;
} __attribute__((aligned(128))) Ctx;

typedef struct Light
{
	uint8_t*	table;		/* 64 KB, alineada a 128 */
	uint8_t* const*	key;	/* RAlpha::m_pAlphas */
	uint8_t*	rows[256];	/* las filas del RAlpha que se copiaron */
	int			depth;
	uint32_t	id;
	uint32_t	used;
} Light;

static Ctx*		s_ctx[SPU3D_NSPU];
static int		s_n;			/* SPU andando */
static int		s_dead;
static sysSpuImage	s_img;
static const void*	s_video;

static int		s_active;
static uint32_t	s_dstEa;
static int		s_w, s_h, s_pitch;
static int		s_tree = -1;

static uint32_t*	s_grid;		/* [celda][SPU] */
static int		s_gw, s_gh;

static Light	s_light[LIGHTS];
static uint32_t	s_lightId = 1;
static uint32_t	s_lightClock;

static uint32_t	s_jobs;

/* los nombres de los atributos son punteros de 32 bits */
static void
SetPrxPtr(void* field, size_t size, const char* p)
{
	if (size == 4)
	{
		u32 ea = (u32)(uintptr_t)p;
		memcpy(field, &ea, 4);
	}
	else
	{
		u64 ea = (uintptr_t)p;
		memcpy(field, &ea, 8);
	}
}

static inline uint32_t
Done(int k)
{
	return ((volatile Spu3dStat*)&s_ctx[k]->stat)->done;
}

static void
Dead(int k, const char* what)
{
	ps3_logf("[spu3d] el SPU %d no responde (%s, hecho %u de %u): el 3D vuelve a la PPU",
		k, what, (unsigned)Done(k), (unsigned)s_ctx[k]->head);
	s_dead = 1;
	s_active = 0;
}

/* Hasta que el SPU k haya terminado v trabajos. */
static void
WaitSpu(int k, uint32_t v)
{
	uint64_t t0;
	if ((int32_t)(Done(k) - v) >= 0)
		return;
	t0 = PS3_ProfNow();
	__asm__ volatile("or 1,1,1");	/* esperando: prioridad baja (el otro hilo de la PPU dibuja) */
	while ((int32_t)(Done(k) - v) < 0)
	{
		if (PS3_ProfNow() - t0 > 79800000ull)	/* 1 s */
		{
			Dead(k, "espera");
			break;
		}
	}
	__asm__ volatile("or 2,2,2");
	__asm__ volatile("lwsync" ::: "memory");
	PS3_ProfAdd(PS3_PROF_SPUWAIT, t0);
}

int
PS3_Spu3D_Init(void)
{
	struct stat st;
	int k;
	s32 r;

	if (s_n > 0)
		return 0;
	if (ps3_log_on() && stat(PS3_USRDIR "/nospu3d.txt", &st) == 0)
	{
		ps3_log("[spu3d] USRDIR/nospu3d.txt: el 3D queda en la PPU");
		return -1;
	}

	sysSpuInitialize(6, 0);	/* si ya estaba, da error y no importa */
	r = sysSpuImageImport(&s_img, spu3d_elf, 0);
	if (r != 0)
	{
		ps3_logf("[spu3d] sysSpuImageImport fallo (%08x): el 3D queda en la PPU", (unsigned)r);
		return -1;
	}

	for (k = 0; k < SPU3D_NSPU; k++)
	{
		static const char* const apszName[SPU3D_NSPU] = { "spu3d0", "spu3d1", "spu3d2", "spu3d3" };
		const char* pszName = apszName[k];
		sysSpuThreadGroupAttribute gattr;
		sysSpuThreadAttribute tattr;
		sysSpuThreadArgument targ;
		Ctx* c = (Ctx*)memalign(128, sizeof(Ctx));

		if (c == NULL)
			break;
		memset(c, 0, sizeof(*c));

		memset(&gattr, 0, sizeof(gattr));
		gattr.nsize = strlen(pszName) + 1;
		SetPrxPtr(&gattr.name, sizeof(gattr.name), pszName);
		r = sysSpuThreadGroupCreate(&c->group, 1, 100, &gattr);
		if (r != 0)
		{
			ps3_logf("[spu3d] SPU %d: sysSpuThreadGroupCreate fallo (%08x)", k, (unsigned)r);
			free(c);
			break;
		}

		memset(&tattr, 0, sizeof(tattr));
		SetPrxPtr(&tattr.name, sizeof(tattr.name), pszName);
		tattr.nsize = strlen(pszName) + 1;
		tattr.option = SPU_THREAD_ATTR_NONE;
		memset(&targ, 0, sizeof(targ));
		targ.arg0 = (u64)(uintptr_t)c->ring;
		targ.arg1 = (u64)(uintptr_t)&c->ctl;
		targ.arg2 = (u64)(uintptr_t)&c->stat;
		r = sysSpuThreadInitialize(&c->thread, c->group, 0, &s_img, &tattr, &targ);
		if (r == 0)
			r = sysSpuThreadSetConfiguration(c->thread, SPU_SIGNAL1_OVERWRITE | SPU_SIGNAL2_OVERWRITE);
		if (r == 0)
			r = sysSpuThreadGroupStart(c->group);
		if (r != 0)
		{
			ps3_logf("[spu3d] SPU %d: no arranco (%08x)", k, (unsigned)r);
			sysSpuThreadGroupDestroy(c->group);
			free(c);
			break;
		}
		s_ctx[k] = c;
		s_n = k + 1;
	}

	if (s_n == 0)
	{
		sysSpuImageClose(&s_img);
		ps3_log("[spu3d] ningun SPU: el 3D queda en la PPU");
		return -1;
	}
	ps3_logf("[spu3d] %d SPU para los personajes 3D", s_n);
	return 0;
}

void
PS3_Spu3D_Shutdown(void)
{
	int k;
	if (s_n == 0)
		return;
	for (k = 0; k < s_n; k++)
	{
		u32 cause, status;
		uint64_t t0;
		Ctx* c = s_ctx[k];
		c->ctl.quit = 1;
		__asm__ volatile("sync" ::: "memory");
		sysSpuThreadWriteSignal(c->thread, 0, 1);
		/* el SPU avisa que sale (stat.sleeping = 2); si no, se lo termina:
		 * un join que no vuelve deja la consola colgada al salir al XMB */
		t0 = PS3_ProfNow();
		while (((volatile Spu3dStat*)&c->stat)->sleeping != 2 && PS3_ProfNow() - t0 < 16000000ull)	/* 200 ms */
			;
		if (((volatile Spu3dStat*)&c->stat)->sleeping == 2)
			sysSpuThreadGroupJoin(c->group, &cause, &status);
		else
		{
			ps3_logf("[spu3d] el SPU %d no salio: se termina", k);
			sysSpuThreadGroupTerminate(c->group, 0);
		}
		sysSpuThreadGroupDestroy(c->group);
	}
	sysSpuImageClose(&s_img);
	s_n = 0;
	s_active = 0;
	ps3_log("[spu3d] SPU detenidos");
}

void
PS3_Spu3D_SetVideoBuffer(const void* p)
{
	s_video = p;
}

int
PS3_Spu3D_Begin(uint8_t* pData, int iW, int iH, int iPitch)
{
	int gw, gh;
	s_active = 0;
	if (s_n == 0 || s_dead || pData == NULL || pData != s_video || iW <= 0 || iH <= 0 || iPitch < iW)
		return 0;

	gw = (iW + CELL - 1) / CELL;
	gh = (iH + CELL - 1) / CELL;
	if (s_grid == NULL || gw != s_gw || gh != s_gh)
	{
		free(s_grid);
		s_grid = (uint32_t*)calloc((size_t)gw * gh * SPU3D_NSPU, sizeof(uint32_t));
		if (s_grid == NULL)
			return 0;
		s_gw = gw;
		s_gh = gh;
		/* lo que habia en la grilla vieja ya esta hecho: Begin viene despues de End */
	}
	s_dstEa = (uint32_t)(uintptr_t)pData;
	s_w = iW;
	s_h = iH;
	s_pitch = iPitch;
	s_tree = -1;
	s_active = 1;
	return 1;
}

int
PS3_Spu3D_Active(void)
{
	return s_active;
}

void
PS3_Spu3D_WaitAll(void)
{
	int k;
	if (!s_active)
		return;
	for (k = 0; k < s_n && s_active; k++)
		WaitSpu(k, s_ctx[k]->head);
}

void
PS3_Spu3D_End(void)
{
	PS3_Spu3D_WaitAll();
	s_active = 0;
}

/* Celdas de [x0, x1) x [y0, y1) (ya recortado). */
#define FOR_CELLS(x0, y0, x1, y1, body) \
	do { int cx_, cy_; \
		for (cy_ = (y0) / CELL; cy_ <= ((y1) - 1) / CELL; cy_++) \
			for (cx_ = (x0) / CELL; cx_ <= ((x1) - 1) / CELL; cx_++) \
				{ uint32_t* cell_ = s_grid + (cy_ * s_gw + cx_) * SPU3D_NSPU; body } \
	} while (0)

static int
Clip(int* x0, int* y0, int* x1, int* y1)
{
	if (*x0 < 0) *x0 = 0;
	if (*y0 < 0) *y0 = 0;
	if (*x1 > s_w) *x1 = s_w;
	if (*y1 > s_h) *y1 = s_h;
	return *x0 < *x1 && *y0 < *y1;
}

static void
Need(int x0, int y0, int x1, int y1, uint32_t* need)
{
	if (!Clip(&x0, &y0, &x1, &y1))
		return;
	FOR_CELLS(x0, y0, x1, y1,
		{
		int k;
		for (k = 0; k < s_n; k++)
			if ((int32_t)(cell_[k] - need[k]) > 0)
				need[k] = cell_[k];
		});
}

static void
Mark(int x0, int y0, int x1, int y1, int k, uint32_t v)
{
	if (!Clip(&x0, &y0, &x1, &y1))
		return;
	FOR_CELLS(x0, y0, x1, y1, { cell_[k] = v; });
}

/* Lo que escribe un trabajo en la zona: las lineas van alineadas a 16, asi
 * que hasta 15 bytes de mas a cada lado; con un pitch que no es multiplo de
 * 16 eso cae en la linea de al lado. */
static void
Zone(int x, int y, int w, int h, void (*fn)(int, int, int, int, void*), void* arg)
{
	if (w <= 0 || h <= 0)
		return;
	if ((s_pitch & 15) == 0 && (s_dstEa & 15) == 0)
	{
		/* pantalla alineada y pitch multiplo de 16: cada linea empieza
		 * alineada, lo que se escribe de mas es justo hasta el multiplo de 16 */
		fn(x & ~15, y, (x + w + 15) & ~15, y + h, arg);
		return;
	}
	fn(x - 16, y, x + w + 16, y + h, arg);
	if (x + w + 16 > s_w)
		fn(0, y + 1, 16, y + h + 1, arg);
	if (x - 16 < 0)
		fn(s_w - 16, y - 1, s_w, y + h - 1, arg);
}

static void
ZoneNeed(int x0, int y0, int x1, int y1, void* arg)
{
	Need(x0, y0, x1, y1, (uint32_t*)arg);
}

typedef struct { int k; uint32_t v; } MarkArg;

static void
ZoneMark(int x0, int y0, int x1, int y1, void* arg)
{
	MarkArg* m = (MarkArg*)arg;
	Mark(x0, y0, x1, y1, m->k, m->v);
}

int
PS3_Spu3D_WaitRect(int x, int y, int w, int h)
{
	uint32_t need[SPU3D_NSPU], done[SPU3D_NSPU];
	int k, waited = 0;
	if (!s_active || w <= 0 || h <= 0)
		return 0;
	for (k = 0; k < s_n; k++)
		need[k] = done[k] = Done(k);
	Need(x, y, x + w, y + h, need);
	for (k = 0; k < s_n && s_active; k++)
		if ((int32_t)(need[k] - done[k]) > 0)
		{
			WaitSpu(k, need[k]);
			waited = 1;
		}
	return waited;
}

int
PS3_Spu3D_Busy(int x, int y, int w, int h)
{
	uint32_t need[SPU3D_NSPU], done[SPU3D_NSPU];
	int k;
	if (!s_active || w <= 0 || h <= 0)
		return 0;
	for (k = 0; k < s_n; k++)
		need[k] = done[k] = Done(k);
	Zone(x, y, w, h, ZoneNeed, need);
	for (k = 0; k < s_n; k++)
		if ((int32_t)(need[k] - done[k]) > 0)
			return 1;
	return 0;
}

void
PS3_Spu3D_Submit(const Spu3dJob* pJob, int x, int y, int w, int h)
{
	PS3_Spu3D_SubmitEx(pJob, x, y, w, h, NULL, 0);
}

void
PS3_Spu3D_SubmitEx(const Spu3dJob* pJob, int x, int y, int w, int h, const void* pExtra, int iExtra)
{
	uint32_t need[SPU3D_NSPU], done[SPU3D_NSPU];
	int k, j, pick = -1;
	Ctx* c;
	MarkArg ma;

	if (!s_active)
		return;

	for (j = 0; j < s_n; j++)
	{
		done[j] = Done(j);
		need[j] = done[j];
	}
	Zone(x, y, w, h, ZoneNeed, need);

	if (pJob->flags & SPU3D_F_ALPHA)
	{
		/* alfa (patch 18): no es de ningun arbol. El SPU con el que choca o,
		 * si no choca con nadie, el mas libre (patch 21: antes siempre el
		 * ultimo, y con mucho fuego ese SPU tenia toda la cola y la escena lo
		 * esperaba). Empate: el ultimo, el que menos 3D tiene. */
		for (j = 0; j < s_n; j++)
			if ((int32_t)(need[j] - done[j]) > 0)
			{
				pick = j;
				break;
			}
		if (pick < 0)
		{
			uint32_t best = 0xFFFFFFFFu;
			for (j = s_n - 1; j >= 0; j--)
			{
				uint32_t pend = s_ctx[j]->head - done[j];
				if (pend < best)
				{
					best = pend;
					pick = j;
				}
			}
		}
		k = pick;
	}
	else
	{
		if ((pJob->flags & SPU3D_F_CLEARZ) || s_tree < 0)
		{
			/* arbol nuevo: el SPU con el que choca (su cola ya ordena) o el mas
			 * libre, sin contar el del alfa si hay mas de uno */
			uint32_t best = 0xFFFFFFFFu;
			int n3d = s_n > 1 ? s_n - 1 : s_n;
			for (j = 0; j < s_n; j++)
				if ((int32_t)(need[j] - done[j]) > 0)
				{
					pick = j;
					break;
				}
			if (pick < 0)
				for (j = 0; j < n3d; j++)
				{
					uint32_t pend = s_ctx[j]->head - done[j];
					if (pend < best)
					{
						best = pend;
						pick = j;
					}
				}
			s_tree = pick;
		}
		k = s_tree;
	}

	for (j = 0; j < s_n && s_active; j++)
		if (j != k)
			WaitSpu(j, need[j]);

	c = s_ctx[k];
	if (s_active && c->head - done[k] >= SPU3D_RING)
		WaitSpu(k, c->head - SPU3D_RING + 1);
	if (!s_active)
		return;

	c->ring[c->head % SPU3D_RING] = *pJob;
	if (pExtra != NULL && iExtra > 0)
	{
		uint8_t* pSlot = c->extra[c->head % SPU3D_RING];
		memcpy(pSlot, pExtra, iExtra > 512 ? 512 : iExtra);
		c->ring[c->head % SPU3D_RING].meshEa = (uint32_t)(uintptr_t)pSlot;
	}
	__asm__ volatile("lwsync" ::: "memory");
	c->head++;
	c->ctl.head = c->head;
	__asm__ volatile("sync" ::: "memory");
	if (((volatile Spu3dStat*)&c->stat)->sleeping)
		sysSpuThreadWriteSignal(c->thread, 0, 1);

	ma.k = k;
	ma.v = c->head;
	Zone(x, y, w, h, ZoneMark, &ma);
	s_jobs++;
}

/*--------------------------------------------------------------------------
 * Tablas de luz
 *------------------------------------------------------------------------*/
int
PS3_Spu3D_Light(uint8_t* const* ppRows, int iDepth, uint32_t* pEa, uint32_t* pId)
{
	Light* l = NULL;
	int i, c, n;

	s_lightClock++;
	for (i = 0; i < LIGHTS; i++)
		if (s_light[i].table && s_light[i].key == ppRows && s_light[i].depth == iDepth
			&& s_light[i].rows[0] == ppRows[0] && s_light[i].rows[128] == ppRows[128]
			&& s_light[i].rows[255] == ppRows[255])
		{
			l = &s_light[i];
			break;
		}

	if (l == NULL)
	{
		/* la menos usada */
		l = &s_light[0];
		for (i = 1; i < LIGHTS; i++)
			if (s_light[i].used < l->used)
				l = &s_light[i];
		if (l->table == NULL)
		{
			l->table = (uint8_t*)memalign(128, 65536);
			if (l->table == NULL)
				return -1;
		}
		/* los trabajos en vuelo pueden estar leyendo la vieja */
		PS3_Spu3D_WaitAll();
		n = iDepth < 0 ? 0 : (iDepth > 256 ? 256 : iDepth);
		for (c = 0; c < 256; c++)
		{
			uint8_t* d = l->table + c * 256;
			const uint8_t* s = ppRows[c];
			if (s == NULL || n == 0)
				memset(d, 0, 256);
			else
			{
				memcpy(d, s, n);
				if (n < 256)
					memset(d + n, s[n - 1], 256 - n);
			}
		}
		memcpy(l->rows, ppRows, sizeof(l->rows));
		l->key = ppRows;
		l->depth = iDepth;
		l->id = ++s_lightId;
		ps3_logf("[spu3d] tabla de luz nueva (profundidad %d, id %u)", iDepth, (unsigned)l->id);
	}

	l->used = s_lightClock;
	*pEa = (uint32_t)(uintptr_t)l->table;
	*pId = l->id;
	return 0;
}

void
PS3_Spu3D_FlushLights(void)
{
	int i;
	PS3_Spu3D_WaitAll();
	for (i = 0; i < LIGHTS; i++)
	{
		memset(s_light[i].rows, 0, sizeof(s_light[i].rows));
		s_light[i].key = NULL;
		s_light[i].depth = -1;
	}
}

void
PS3_Spu3D_TakeStats2(uint32_t* pN3d, uint64_t* pB3d, uint32_t* pNA, uint64_t* pBA)
{
	int k;
	*pN3d = 0;
	*pB3d = 0;
	*pNA = 0;
	*pBA = 0;
	for (k = 0; k < s_n; k++)
	{
		volatile Spu3dStat* st = (volatile Spu3dStat*)&s_ctx[k]->stat;
		Ctx* c = s_ctx[k];
		uint32_t v;
		v = st->n3d;		*pN3d += v - c->last3d;	c->last3d = v;
		v = st->busy3d;	*pB3d += v - c->lastB3d;	c->lastB3d = v;
		v = st->nAlpha;	*pNA += v - c->lastA;	c->lastA = v;
		v = st->busyAlpha;	*pBA += v - c->lastBA;	c->lastBA = v;
	}
}

void
PS3_Spu3D_TakeStats(uint32_t* pJobs, uint64_t* pBusyTicks, int* piSpus, uint32_t* pSkipped)
{
	int k;
	uint64_t busy = 0;
	uint32_t skipped = 0;
	for (k = 0; k < s_n; k++)
	{
		volatile Spu3dStat* st = (volatile Spu3dStat*)&s_ctx[k]->stat;
		uint32_t b = st->busy;
		busy += b - s_ctx[k]->lastBusy;
		s_ctx[k]->lastBusy = b;
		skipped += st->skipped;
	}
	*pJobs = s_jobs;
	s_jobs = 0;
	*pBusyTicks = busy;
	*piSpus = s_n;
	*pSkipped = skipped;
}
