////////////////////////////////////////////////////////////////////////////////
// ps3gpuscene.cpp -- Postal-PS3 (patch 23): the scene drawn by the RSX.
//
// CScene::Render, with the GPU renderer, calls in here instead of blitting:
//
//  - Every image the scene shows (the background, the buildings' layers,
//    the 2D animations) becomes a texture of palette indexes the first
//    time, kept while it is used (cache by image; out after a minute
//    unused, all of it when the level ends). FSPR8 images are decompressed
//    once for it. Images over 1024 pixels go as tiles of 1024.
//  - Translucent sprites (smoke) blend with their alpha level; alpha-masked
//    ones (fire, explosions) with their mask as per-pixel alpha. The RSX
//    blends real colors instead of Postal's palette tables: it looks a bit
//    different, smoother.
//  - The X-ray (a wall in front of the Dude) is the wall in pieces: around
//    the mask as it is, under it a texture of this frame with the mask as
//    alpha.
//  - 3D characters (patch 26): the CPU transforms their points as always
//    (the game needs them); their triangles are drawn by the RSX, in their
//    place among the sprites, as RSPiX's DrawTri_ZColorFog: each pixel
//    takes its index from the light table (a 256 x 256 texture per RAlpha)
//    by its depth. Each 3D tree (a character and what it carries) has its
//    own depth, cleared in its Z buffer's rect before it, as the CPU
//    clears its Z buffer.
//  - The bodies the game paints into the background (DeadRender3D) update
//    the part of its texture they touch.
//
// The list of the last frame stays: the pause menu, which doesn't redraw
// the scene, still has it under it. At presentation (Bdisp.cpp) the RSX
// draws the list into the view, then the 8 bit screen over it with the
// key index left out.
////////////////////////////////////////////////////////////////////////////////
#ifdef PLATFORM_PS3

#include "RSPiX.h"
#include "ps3gpuscene.h"
#include "game.h"
#include "ps3_gpu.h"
#include "ps3_log.h"

#include <map>
#include <vector>
#include <string.h>
#include <sys/systime.h>

// Bdisp.cpp
extern U8*	PS3_Display_Buffer(void);
extern int	(*g_pfnPS3GpuScene)(int sx, int sy, int sw, int sh, int dx, int dy, int dw, int dh);

#define TILE				1024		// bigger images go in tiles of this size
#define UNUSED_FRAMES	1800		// a texture not drawn for this long goes

namespace
{

struct Tile
	{
	gpu_tex_t*	ptex;
	int16_t		sX, sY, sW, sH;	// in the image
	};

struct Entry
	{
	RImage*		pim;
	RImage*		pimAlpha;
	const void*	pData;				// as when made: another one means another image
	const void*	pAlphaData;
	int16_t		sW, sH;
	int16_t		sType;
	std::vector<Tile>	tiles;
	uint32_t	ulLastUsed;
	RImage*		pimBmp;				// decompressed copy, made for the X-ray only
	std::vector<U8>	vCov;			// and its coverage (an FSPR8's holes)
	};

enum { ITEM_SPRITE, ITEM_MESH, ITEM_TREE };

struct Item
	{
	gpu_tex_t*	ptex;
	float			x, y, w, h;		// ITEM_TREE: the rect to clear
	float			u0, v0, u1, v1;
	uint32_t	rgba;
	int			blend;
	int			kind;					// ITEM_*
	uint32_t	mesh;					// ITEM_MESH: index in ms_meshes
	};

// A 3D sprite's triangles (patch 26).
struct Mesh
	{
	uint32_t	pt0, nPts;			// in ms_pts (4 each: screen x, y, clip z, z)
	uint32_t	tri0, nTris;		// in ms_tris (3 each) and ms_cols (1 each)
	gpu_tex_t*	plight;			// its light table
	float			fog;				// fog offset
	float			ox, oy;			// screen = point + this
	int16_t		cx, cy, cw, ch;	// only drawn here
	bool			cull;				// no fog: RPipeLine::NotCulled
	};

// A light table (RAlpha) as a texture: row = color, column = light index.
struct Light
	{
	gpu_tex_t*	ptex;
	const U8*	rows[3];			// rows 0, 128 and 255 when made
	int16_t		sDepth;
	};

typedef std::pair<RImage*, RImage*>	Key;
typedef std::map<Key, Entry>			Cache;

Cache							ms_cache;
std::vector<Item>			ms_items;			// the last frame's scene
std::vector<gpu_tex_t*>	ms_transient;		// its textures of one frame
int16_t						ms_sViewX, ms_sViewY, ms_sViewW, ms_sViewH;
const void*					ms_pvHood;
bool							ms_bValid;			// there is a scene to show
uint32_t					ms_ulFrame;
uint32_t					ms_ulTexBytes;
bool							ms_bHooked;
bool							ms_bSoftware;		// a frame for the CPU (Ps3GpuScene_Flatten)
std::vector<Mesh>			ms_meshes;			// this frame's 3D (patch 26)
std::vector<float>		ms_pts;
std::vector<uint16_t>	ms_tris;
std::vector<U8>			ms_cols;
std::map<const RAlpha*, Light>	ms_lights;
gpu_tex_t*					ms_pFlat;			// no fog: row c is all c
uint32_t					ms_ulTris;			// triangles drawn (the log)
uint64_t					ms_ullReplayUs;	// presentation's time (the log, patch 27)
uint64_t					ms_ullMeshUs;		// of it, the 3D's vertices
uint32_t					ms_ulReplays;
void							(*ms_pfnSnap)(void);	// renders the scene again (play.cpp)

}	// namespace

static void FreeEntry(Entry& e)
	{
	for (size_t i = 0; i < e.tiles.size(); i++)
		GPU_TexFree(e.tiles[i].ptex);
	e.tiles.clear();
	if (e.pimBmp != NULL)
		{
		delete e.pimBmp;
		e.pimBmp = NULL;
		}
	e.vCov.clear();
	}

static void FreeTransient(void)
	{
	for (size_t i = 0; i < ms_transient.size(); i++)
		GPU_TexFree(ms_transient[i]);
	ms_transient.clear();
	}

static void ClearLights(void)
	{
	for (std::map<const RAlpha*, Light>::iterator i = ms_lights.begin(); i != ms_lights.end(); i++)
		GPU_TexFree(i->second.ptex);
	ms_lights.clear();
	}

static void ClearCache(void)
	{
	for (Cache::iterator i = ms_cache.begin(); i != ms_cache.end(); i++)
		FreeEntry(i->second);
	ms_cache.clear();
	ClearLights();
	}

static void ClearMeshes(void)
	{
	ms_meshes.clear();
	ms_pts.clear();
	ms_tris.clear();
	ms_cols.clear();
	}

// The light table as a texture, made once (again if its rows changed). As
// the SPU's copy: rows shorter than 256 go on with their last entry.
static gpu_tex_t* LightTex(const RAlpha* plight)
	{
	if (plight == NULL)
		{
		if (ms_pFlat == NULL)
			{
			std::vector<U8>	v(65536);
			for (int c = 0; c < 256; c++)
				memset(&v[c * 256], c, 256);
			ms_pFlat	= GPU_TexCreate8(256, 256, &v[0], 256, NULL, 0, -1);
			}
		return ms_pFlat;
		}

	Light&	l	= ms_lights[plight];
	if (l.ptex != NULL && l.sDepth == plight->m_sAlphaDepth && l.rows[0] == plight->m_pAlphas[0]
		&& l.rows[1] == plight->m_pAlphas[128] && l.rows[2] == plight->m_pAlphas[255])
		return l.ptex;

	if (l.ptex != NULL)
		GPU_TexFree(l.ptex);
	std::vector<U8>	v(65536);
	int	n	= plight->m_sAlphaDepth < 0 ? 0 : (plight->m_sAlphaDepth > 256 ? 256 : plight->m_sAlphaDepth);
	for (int c = 0; c < 256; c++)
		{
		U8*			d	= &v[c * 256];
		const U8*	r	= plight->m_pAlphas[c];
		if (r == NULL || n == 0)
			continue;
		memcpy(d, r, n);
		if (n < 256)
			memset(d + n, r[n - 1], 256 - n);
		}
	l.ptex	= GPU_TexCreate8(256, 256, &v[0], 256, NULL, 0, -1);
	l.rows[0]	= plight->m_pAlphas[0];
	l.rows[1]	= plight->m_pAlphas[128];
	l.rows[2]	= plight->m_pAlphas[255];
	l.sDepth	= plight->m_sAlphaDepth;
	ps3_logf("[gpu scene] light table as a texture (depth %d, %u in use)",
		(int)plight->m_sAlphaDepth, (unsigned)ms_lights.size());
	return l.ptex;
	}

// RSPiX's int16_t(x) (toward zero) without going through an integer: on
// the PPU each float -> int -> float is two load-hit-store stalls (the
// value goes to memory and back), and the 3D did three per vertex
// (patch 27). Exact while |x| < 2^22.
// (c + 0.5) / 256 for each color: an int -> float is a load-hit-store too.
static float	ms_afRow[256];

static inline float TruncF(float x)
	{
	const float	M	= 12582912.0f;	// 1.5 * 2^23
	float	a	= x < 0.0f ? -x : x;
	float	r	= (a + M) - M;			// to the nearest
	if (r > a)
		r	-= 1.0f;
	return x < 0.0f ? -r : r;
	}

// Its vertices straight into the RSX's ring, as DrawTri_ZColorFog places
// them: x and y cut to whole pixels (x at the pixel's middle, a row is
// the one below y), z cut too. Depth: Postal's bigger z is nearer. The
// points come ready (Ps3GpuScene_Mesh): here only copies.
static void DrawMesh(const Mesh& m)
	{
	unsigned	off;
	gpu_vert_t*	pv	= GPU_TrisAlloc((int)m.nTris * 3, &off);
	if (pv == NULL)
		return;

	const float*		P	= &ms_pts[(size_t)m.pt0 * 4];
	const uint16_t*	T	= &ms_tris[(size_t)m.tri0 * 3];
	const U8*			C	= &ms_cols[m.tri0];
	int					n	= 0;
	for (uint32_t t = 0; t < m.nTris; t++, T += 3)
		{
		if (T[0] >= m.nPts || T[1] >= m.nPts || T[2] >= m.nPts)
			continue;
		const float*	a	= P + T[0] * 4;
		const float*	b	= P + T[1] * 4;
		const float*	c	= P + T[2] * 4;
		if (m.cull && ((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])) >= 0.0f)
			continue;
		const float	row	= ms_afRow[C[t]];
		const float*	abc[3]	= { a, b, c };
		for (int k = 0; k < 3; k++, n++)
			{
			const float*	p	= abc[k];
			pv[n].x		= p[0];
			pv[n].y		= p[1];
			pv[n].z		= p[2];
			pv[n].w		= 1.0f;
			pv[n].u		= p[3];
			pv[n].v		= row;
			pv[n].light	= m.fog;
			pv[n].maxrow	= 0.0f;
			pv[n].color	= 0xffffffffu;
			}
		}
	if (n < 3)
		return;

	gpu_draw_t	d;
	memset(&d, 0, sizeof(d));
	d.tex				= m.plight;
	d.prog			= GPU_PROG_TRI3D;
	d.blend			= GPU_BLEND_NONE;
	d.depth_test	= 1;
	d.depth_write	= 1;
	d.color_write	= 1;
	d.stencil		= GPU_STENCIL_OFF;
	GPU_Scissor2D(m.cx, m.cy, m.cw, m.ch);
	GPU_TrisDraw(&d, off, n);
	GPU_Scissor2D(0, 0, 0, 0);
	ms_ulTris	+= (uint32_t)(n / 3);
	}

// The image as BMP8: itself, or a decompressed copy in imOut. A BMP8's
// holes are index 0 (rspBlitT(0)); a compressed one (FSPR8) has its own,
// and an index 0 in it is a pixel like any other (black outlines: trees,
// buildings). For it, pvCov gets the coverage (0 a hole, 255 a pixel),
// width x height: it is blitted twice, over 0 and over 255, and a hole is
// what kept both (patch 24; before, its index 0 was a hole too).
static bool AsBmp8(RImage* pim, RImage& imOut, const U8** ppu8, int32_t* plPitch,
	std::vector<U8>* pvCov)
	{
	if (pvCov != NULL)
		pvCov->clear();

	if (pim->m_type == RImage::BMP8)
		{
		*ppu8		= pim->m_pData;
		*plPitch	= pim->m_lPitch;
		return true;
		}

	if (imOut.CreateImage(pim->m_sWidth, pim->m_sHeight, RImage::BMP8) != 0)
		return false;
	memset(imOut.m_pData, 0, imOut.m_lPitch * imOut.m_sHeight);
	if (rspBlit(pim, &imOut, 0, 0) != 0)
		return false;
	*ppu8		= imOut.m_pData;
	*plPitch	= imOut.m_lPitch;

	if (pvCov != NULL)
		{
		RImage	imOver;
		if (imOver.CreateImage(pim->m_sWidth, pim->m_sHeight, RImage::BMP8) != 0)
			return false;
		memset(imOver.m_pData, 255, imOver.m_lPitch * imOver.m_sHeight);
		if (rspBlit(pim, &imOver, 0, 0) != 0)
			return false;
		int16_t	sW	= pim->m_sWidth, sH = pim->m_sHeight;
		pvCov->resize((size_t)sW * sH);
		for (int16_t y = 0; y < sH; y++)
			{
			const U8*	p0	= imOut.m_pData + y * imOut.m_lPitch;
			const U8*	p1	= imOver.m_pData + y * imOver.m_lPitch;
			U8*			pc	= &(*pvCov)[(size_t)y * sW];
			for (int16_t x = 0; x < sW; x++)
				pc[x]	= (p0[x] == 0 && p1[x] == 255) ? 0 : 255;
			}
		}
	return true;
	}

static bool MakeEntry(Entry& e)
	{
	RImage		imBmp, imAlpha;
	const U8*	pu8;
	const U8*	pu8A	= NULL;
	int32_t		lPitch, lAPitch	= 0;
	std::vector<U8>	vCov;

	// The coverage of a compressed image is its own (not its index 0),
	// unless a mask gives it (fire, explosions).
	if (!AsBmp8(e.pim, imBmp, &pu8, &lPitch, e.pimAlpha == NULL ? &vCov : NULL))
		return false;
	if (e.pimAlpha != NULL && !AsBmp8(e.pimAlpha, imAlpha, &pu8A, &lAPitch, NULL))
		return false;
	if (!vCov.empty())
		{
		pu8A		= &vCov[0];
		lAPitch	= e.sW;
		}

	for (int16_t sY = 0; sY < e.sH; sY += TILE)
		{
		for (int16_t sX = 0; sX < e.sW; sX += TILE)
			{
			Tile	t;
			t.sX	= sX;
			t.sY	= sY;
			t.sW	= MIN((int16_t)TILE, (int16_t)(e.sW - sX));
			t.sH	= MIN((int16_t)TILE, (int16_t)(e.sH - sY));
			// The mask can be smaller than the image (Render2D clips to both).
			const U8*	pu8TA	= NULL;
			if (pu8A != NULL)
				{
				if (e.pimAlpha != NULL
					&& (sX + t.sW > e.pimAlpha->m_sWidth || sY + t.sH > e.pimAlpha->m_sHeight))
					return false;
				pu8TA	= pu8A + sY * lAPitch + sX;
				}
			t.ptex	= GPU_TexCreate8(t.sW, t.sH, pu8 + sY * lPitch + sX, lPitch,
				pu8TA, lAPitch, pu8TA ? -1 : PS3_GPU_SCENE_KEY);
			if (t.ptex == NULL)
				return false;
			ms_ulTexBytes	+= (uint32_t)t.sW * t.sH * 4;
			e.tiles.push_back(t);
			}
		}
	return true;
	}

// An image's data: a compressed one (FSPR8) has none in m_pData, its
// lines are in m_pSpecial (patch 25: before, those were skipped, and the
// trees, the houses and every building layer weren't drawn).
static const void* ImageData(const RImage* pim)
	{
	if (pim == NULL)
		return NULL;
	return (pim->m_type == RImage::BMP8) ? (const void*)pim->m_pData : (const void*)pim->m_pSpecial;
	}

static Entry* GetEntry(RImage* pim, RImage* pimAlpha)
	{
	if (ImageData(pim) == NULL || pim->m_sWidth <= 0 || pim->m_sHeight <= 0)
		return NULL;
	if (pimAlpha != NULL && ImageData(pimAlpha) == NULL)
		return NULL;

	Entry&	e	= ms_cache[Key(pim, pimAlpha)];
	if (e.pim == pim && e.pData == ImageData(pim) && e.sW == pim->m_sWidth && e.sH == pim->m_sHeight
		&& e.sType == (int16_t)pim->m_type
		&& (pimAlpha == NULL || e.pAlphaData == ImageData(pimAlpha))
		&& !e.tiles.empty())
		{
		e.ulLastUsed	= ms_ulFrame;
		return &e;
		}

	// New, or the image changed under the same pointer.
	FreeEntry(e);
	e.pim			= pim;
	e.pimAlpha	= pimAlpha;
	e.pData		= ImageData(pim);
	e.pAlphaData	= ImageData(pimAlpha);
	e.sW			= pim->m_sWidth;
	e.sH			= pim->m_sHeight;
	e.sType		= (int16_t)pim->m_type;
	e.ulLastUsed	= ms_ulFrame;
	e.pimBmp		= NULL;
	if (!MakeEntry(e))
		{
		static int iLogged;
		if (iLogged++ < 10)
			ps3_logf("[gpu scene] no texture for a %dx%d image (type %d)", e.sW, e.sH, e.sType);
		FreeEntry(e);
		ms_cache.erase(Key(pim, pimAlpha));
		return NULL;
		}
	return &e;
	}

static void Push(gpu_tex_t* ptex, float x, float y, float w, float h,
	float u0, float v0, float u1, float v1, uint32_t rgba, int blend)
	{
	Item	it	= { ptex, x, y, w, h, u0, v0, u1, v1, rgba, blend, ITEM_SPRITE, 0 };
	ms_items.push_back(it);
	}

// The part (sSX, sSY, sSW, sSH) of an entry's image, at sX, sY.
static void PushPart(Entry* pe, int16_t sSX, int16_t sSY, int16_t sSW, int16_t sSH,
	int16_t sX, int16_t sY, uint32_t rgba, int blend)
	{
	if (sSW <= 0 || sSH <= 0)
		return;
	for (size_t i = 0; i < pe->tiles.size(); i++)
		{
		const Tile&	t	= pe->tiles[i];
		int16_t	x0	= MAX(sSX, t.sX);
		int16_t	y0	= MAX(sSY, t.sY);
		int16_t	x1	= MIN((int16_t)(sSX + sSW), (int16_t)(t.sX + t.sW));
		int16_t	y1	= MIN((int16_t)(sSY + sSH), (int16_t)(t.sY + t.sH));
		if (x1 <= x0 || y1 <= y0)
			continue;
		Push(t.ptex, sX + x0, sY + y0, x1 - x0, y1 - y0,
			x0 - t.sX, y0 - t.sY, x1 - t.sX, y1 - t.sY, rgba, blend);
		}
	}

// Presentation (Bdisp.cpp): the engine-pixel rect (sx, sy, sw, sh) of the
// screen is shown in the screen rect (dx, dy, dw, dh). Non-zero if the
// scene was drawn (the screen then goes with the key left out).
static int Replay(int sx, int sy, int sw, int sh, int dx, int dy, int dw, int dh)
	{
	// Back to software in the menu: nothing of the RSX's under the screen.
	if (g_GameSettings.m_sPs3Renderer == 0)
		{
		if (ms_bValid)
			Ps3GpuScene_Drop();
		return 0;
		}

	if (!ms_bValid || ms_items.empty() || sw <= 0 || sh <= 0)
		return 0;

	float	fkx	= (float)dw / sw;
	float	fky	= (float)dh / sh;
	int	wx	= dx + (int)((ms_sViewX - sx) * fkx + 0.5f);
	int	wy	= dy + (int)((ms_sViewY - sy) * fky + 0.5f);
	int	ww	= (int)(ms_sViewW * fkx + 0.5f);
	int	wh	= (int)(ms_sViewH * fky + 0.5f);

	uint64_t	ullT0	= sysGetSystemTime();
	GPU_Begin2D(wx, wy, ww, wh, ms_sViewX, ms_sViewY, ms_sViewW, ms_sViewH);
	ms_ulTris	= 0;
	for (size_t i = 0; i < ms_items.size(); i++)
		{
		const Item&	it	= ms_items[i];
		if (it.kind == ITEM_MESH)
			{
			uint64_t	ullM	= sysGetSystemTime();
			DrawMesh(ms_meshes[it.mesh]);
			ms_ullMeshUs	+= sysGetSystemTime() - ullM;
			}
		else if (it.kind == ITEM_TREE)
			GPU_ClearDepth2D((int)it.x, (int)it.y, (int)it.w, (int)it.h);
		else
			GPU_DrawSprite(it.ptex, it.x, it.y, it.w, it.h, it.u0, it.v0, it.u1, it.v1, it.rgba, it.blend);
		}
	GPU_End2D();
	ms_ullReplayUs	+= sysGetSystemTime() - ullT0;
	ms_ulReplays++;
	return 1;
	}

bool Ps3GpuScene_Want(RImage* pimDst)
	{
	if (g_GameSettings.m_sPs3Renderer == 0 || ms_bSoftware || !GPU_Ready() || pimDst == NULL
		|| pimDst->m_pData == NULL || pimDst->m_pData != PS3_Display_Buffer())
		return false;

	if (!ms_bHooked)
		{
		g_pfnPS3GpuScene	= Replay;
		ms_bHooked			= true;
		}
	return true;
	}

void Ps3GpuScene_Begin(const void* pvHood, int16_t sViewX, int16_t sViewY,
	int16_t sViewW, int16_t sViewH)
	{
	// Another level: the old images are gone, their addresses come again.
	if (pvHood != ms_pvHood)
		{
		ClearCache();
		ms_pvHood	= pvHood;
		ps3_logf("[gpu scene] new hood: the scene goes to the RSX (view %dx%d at %d,%d)",
			sViewW, sViewH, sViewX, sViewY);
		}

	ms_ulFrame++;
	FreeTransient();
	ms_items.clear();
	ClearMeshes();
	ms_sViewX	= sViewX;
	ms_sViewY	= sViewY;
	ms_sViewW	= sViewW;
	ms_sViewH	= sViewH;
	ms_bValid	= true;
	}

void Ps3GpuScene_End(void)
	{
	// Now and then, the textures not drawn for a while go.
	if ((ms_ulFrame & 127) == 0)
		{
		for (Cache::iterator i = ms_cache.begin(); i != ms_cache.end(); )
			{
			if (ms_ulFrame - i->second.ulLastUsed > UNUSED_FRAMES)
				{
				FreeEntry(i->second);
				ms_cache.erase(i++);
				}
			else
				i++;
			}
		}

	if ((ms_ulFrame % 600) == 1)
		{
		ps3_logf("[gpu scene] %u sprites, %u of them this frame's, %u images as textures, "
			"%u of %u KB of texture memory in use",
			(unsigned)ms_items.size(), (unsigned)ms_transient.size(), (unsigned)ms_cache.size(),
			GPU_TexMemUsed() >> 10, GPU_TexMemTotal() >> 10);
		ps3_logf("[gpu scene] 3D on the RSX: %u meshes this frame, %u triangles drawn at the last presentation",
			(unsigned)ms_meshes.size(), (unsigned)ms_ulTris);
		if (ms_ulReplays > 0)
			ps3_logf("[gpu scene] the scene to the RSX takes %.2f ms a frame (PPU), %.2f of it the 3D's vertices",
				ms_ullReplayUs / 1000.0 / ms_ulReplays, ms_ullMeshUs / 1000.0 / ms_ulReplays);
		ms_ullReplayUs	= 0;
		ms_ullMeshUs	= 0;
		ms_ulReplays	= 0;
		}
	}

void Ps3GpuScene_Sprite(RImage* pim, RImage* pimAlpha, int16_t sX, int16_t sY, int16_t sAlpha)
	{
	Entry*	pe	= GetEntry(pim, pimAlpha);
	if (pe == NULL)
		return;
	if (sAlpha <= 0)
		return;
	if (sAlpha > 255)
		sAlpha	= 255;
	int	blend	= (sAlpha < 255 || pimAlpha != NULL) ? GPU_BLEND_ALPHA : GPU_BLEND_NONE;
	PushPart(pe, 0, 0, pe->sW, pe->sH, sX, sY, GPU_RGBA(255, 255, 255, sAlpha), blend);
	}

void Ps3GpuScene_SpriteXRay(RImage* pimWall, int16_t sX, int16_t sY,
	RImage* pimXRay, int16_t sAlphaX, int16_t sAlphaY)
	{
	Entry*	pe	= GetEntry(pimWall, NULL);
	if (pe == NULL)
		return;

	// Where the mask falls on the wall.
	int16_t	x0	= MAX((int16_t)0, sAlphaX);
	int16_t	y0	= MAX((int16_t)0, sAlphaY);
	int16_t	x1	= MIN(pe->sW, (int16_t)(sAlphaX + pimXRay->m_sWidth));
	int16_t	y1	= MIN(pe->sH, (int16_t)(sAlphaY + pimXRay->m_sHeight));
	const uint32_t	solid	= GPU_RGBA(255, 255, 255, 255);
	if (x1 <= x0 || y1 <= y0 || pimXRay->m_type != RImage::BMP8)
		{
		PushPart(pe, 0, 0, pe->sW, pe->sH, sX, sY, solid, GPU_BLEND_NONE);
		return;
		}

	// The wall's indexes (a copy kept for an FSPR8 wall, with its coverage).
	const U8*	pu8;
	int32_t		lPitch;
	const U8*	pu8Cov	= NULL;
	if (pimWall->m_type == RImage::BMP8)
		{
		pu8		= pimWall->m_pData;
		lPitch	= pimWall->m_lPitch;
		}
	else
		{
		if (pe->pimBmp == NULL)
			{
			pe->pimBmp	= new RImage;
			const U8*	pu8Tmp;
			int32_t		lTmp;
			if (!AsBmp8(pimWall, *pe->pimBmp, &pu8Tmp, &lTmp, &pe->vCov))
				{
				delete pe->pimBmp;
				pe->pimBmp	= NULL;
				PushPart(pe, 0, 0, pe->sW, pe->sH, sX, sY, solid, GPU_BLEND_NONE);
				return;
				}
			}
		pu8		= pe->pimBmp->m_pData;
		lPitch	= pe->pimBmp->m_lPitch;
		if (!pe->vCov.empty())
			pu8Cov	= &pe->vCov[0];
		}

	// Around the mask: the wall as it is.
	PushPart(pe, 0, 0, pe->sW, y0, sX, sY, solid, GPU_BLEND_NONE);
	PushPart(pe, 0, y1, pe->sW, pe->sH - y1, sX, sY, solid, GPU_BLEND_NONE);
	PushPart(pe, 0, y0, x0, y1 - y0, sX, sY, solid, GPU_BLEND_NONE);
	PushPart(pe, x1, y0, pe->sW - x1, y1 - y0, sX, sY, solid, GPU_BLEND_NONE);

	// Under it: the wall with the mask as its alpha (g_alphaBlit: the mask's
	// level where there is wall).
	int16_t	sW	= x1 - x0, sH = y1 - y0;
	static std::vector<U8>	vAlpha;
	vAlpha.resize((size_t)sW * sH);
	for (int16_t y = 0; y < sH; y++)
		{
		const U8*	pWall	= pu8Cov ? pu8Cov + (size_t)(y0 + y) * pe->sW + x0
										: pu8 + (y0 + y) * lPitch + x0;
		const U8*	pMask	= pimXRay->m_pData + (y0 + y - sAlphaY) * pimXRay->m_lPitch + (x0 - sAlphaX);
		U8*			pA		= &vAlpha[(size_t)y * sW];
		for (int16_t x = 0; x < sW; x++)
			pA[x]	= pWall[x] ? pMask[x] : 0;
		}
	gpu_tex_t*	ptex	= GPU_TexCreate8(sW, sH, pu8 + y0 * lPitch + x0, lPitch, &vAlpha[0], sW, -1);
	if (ptex == NULL)
		return;
	ms_transient.push_back(ptex);
	Push(ptex, sX + x0, sY + y0, sW, sH, 0, 0, sW, sH, solid, GPU_BLEND_ALPHA);
	}

void Ps3GpuScene_Piece(const U8* pu8, int32_t lPitch, int16_t sW, int16_t sH,
	int16_t sX, int16_t sY)
	{
	if (pu8 == NULL || sW <= 0 || sH <= 0)
		return;
	gpu_tex_t*	ptex	= GPU_TexCreate8(sW, sH, pu8, lPitch, NULL, 0, PS3_GPU_SCENE_KEY);
	if (ptex == NULL)
		return;
	ms_transient.push_back(ptex);
	Push(ptex, sX, sY, sW, sH, 0, 0, sW, sH, GPU_RGBA(255, 255, 255, 255), GPU_BLEND_NONE);
	}

void Ps3GpuScene_Tree(int16_t sX, int16_t sY, int16_t sW, int16_t sH)
	{
	if (sW <= 0 || sH <= 0)
		return;
	Item	it	= { NULL, (float)sX, (float)sY, (float)sW, (float)sH, 0, 0, 0, 0, 0, 0, ITEM_TREE, 0 };
	ms_items.push_back(it);
	}

void Ps3GpuScene_Mesh(const RP3d* ppts, int32_t lNumPts, const uint16_t* pTris, int16_t sNumTris,
	const U8* pColors, int16_t sNumColors, const RAlpha* plight, int16_t sFogOffset,
	int16_t sOffX, int16_t sOffY, int16_t sClipX, int16_t sClipY, int16_t sClipW, int16_t sClipH)
	{
	if (ppts == NULL || lNumPts <= 0 || pTris == NULL || sNumTris <= 0 || sClipW <= 0 || sClipH <= 0)
		return;
	gpu_tex_t*	ptex	= LightTex(plight);
	if (ptex == NULL)
		return;
	if (ms_afRow[255] == 0.0f)
		for (int c = 0; c < 256; c++)
			ms_afRow[c]	= (c + 0.5f) / 256.0f;

	Mesh	m;
	m.pt0		= (uint32_t)(ms_pts.size() / 4);
	m.nPts	= (uint32_t)lNumPts;
	m.tri0	= (uint32_t)ms_cols.size();
	m.nTris	= (uint32_t)sNumTris;
	m.plight	= ptex;
	m.fog		= (float)sFogOffset;
	m.ox		= (float)sOffX;
	m.oy		= (float)sOffY;
	m.cx		= sClipX;
	m.cy		= sClipY;
	m.cw		= sClipW;
	m.ch		= sClipH;
	m.cull	= (plight == NULL);

	// Each point once, ready for its vertices (a point is in ~6 triangles).
	size_t	p	= ms_pts.size();
	ms_pts.resize(p + (size_t)lNumPts * 4);
	float*	pf	= &ms_pts[p];
	for (int32_t i = 0; i < lNumPts; i++, pf += 4)
		{
		float	z	= TruncF(ppts[i].z);
		pf[0]	= m.ox + TruncF(ppts[i].x) + 0.5f;
		pf[1]	= m.oy + TruncF(ppts[i].y) + 1.0f;
		pf[2]	= (32767.5f - z) / 32768.0f - 1.0f;
		pf[3]	= z;
		}
	ms_tris.insert(ms_tris.end(), pTris, pTris + (size_t)sNumTris * 3);
	size_t	c	= ms_cols.size();
	ms_cols.resize(c + (size_t)sNumTris, 0);	// a triangle past the colors: 0, as on the SPU
	if (pColors != NULL && sNumColors > 0)
		memcpy(&ms_cols[c], pColors, (size_t)MIN(sNumColors, sNumTris));

	Item	it	= { NULL, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, ITEM_MESH, (uint32_t)ms_meshes.size() };
	ms_meshes.push_back(m);
	ms_items.push_back(it);
	}

void Ps3GpuScene_Dirty(RImage* pim, int16_t sX, int16_t sY, int16_t sW, int16_t sH)
	{
	for (Cache::iterator i = ms_cache.lower_bound(Key(pim, (RImage*)NULL));
		i != ms_cache.end() && i->first.first == pim; )
		{
		Entry&	e	= i->second;
		// Only a BMP8 without mask is updated in place; anything else is
		// made again when it is next drawn.
		if (e.pim != pim || pim->m_type != RImage::BMP8 || e.pimAlpha != NULL || e.pData != pim->m_pData)
			{
			FreeEntry(e);
			ms_cache.erase(i++);
			continue;
			}
		for (size_t t = 0; t < e.tiles.size(); t++)
			{
			const Tile&	tl	= e.tiles[t];
			int16_t	x0	= MAX(sX, tl.sX);
			int16_t	y0	= MAX(sY, tl.sY);
			int16_t	x1	= MIN((int16_t)(sX + sW), (int16_t)(tl.sX + tl.sW));
			int16_t	y1	= MIN((int16_t)(sY + sH), (int16_t)(tl.sY + tl.sH));
			if (x1 <= x0 || y1 <= y0)
				continue;
			GPU_TexUpdate8(tl.ptex, x0 - tl.sX, y0 - tl.sY, x1 - x0, y1 - y0,
				pim->m_pData + y0 * pim->m_lPitch + x0, pim->m_lPitch, PS3_GPU_SCENE_KEY);
			}
		i++;
		}
	}

void Ps3GpuScene_SetSnap(void (*pfnSnap)(void))
	{
	ms_pfnSnap	= pfnSnap;
	}

// A menu's color fade (MenuTrans: PalTranOn) works on the 8 bit screen:
// it moves its pixels to other indexes and changes the palette. The RSX's
// scene isn't in it, and drawn with the faded palette its indexes were
// other colors (the pause's background). The scene is rendered once more
// by the CPU into the screen, as the software renderer does, and isn't
// drawn by the RSX until the game renders again (patch 24).
void Ps3GpuScene_Flatten(void)
	{
	if (!ms_bValid || ms_pfnSnap == NULL)
		return;

	ms_bSoftware	= true;
	ms_pfnSnap();
	ms_bSoftware	= false;
	ms_bValid		= false;
	ps3_logf("[gpu scene] a menu over the game: the scene in the 8 bit screen (CPU) until it plays again");
	}

void Ps3GpuScene_Drop(void)
	{
	FreeTransient();
	ms_items.clear();
	ClearMeshes();
	ms_bValid	= false;
	ClearCache();
	if (ms_pFlat != NULL)
		{
		GPU_TexFree(ms_pFlat);
		ms_pFlat	= NULL;
		}
	ms_pvHood	= NULL;
	}

#endif	// PLATFORM_PS3
