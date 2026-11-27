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
//  - 3D characters are still drawn by the CPU, each into the clip buffer
//    (CScene::Render3D's indirect way): that piece goes as a texture of
//    this frame, in its place among the sprites.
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
	U8*			pData;				// as when made: another one means another image
	U8*			pAlphaData;
	int16_t		sW, sH;
	int16_t		sType;
	std::vector<Tile>	tiles;
	uint32_t	ulLastUsed;
	RImage*		pimBmp;				// decompressed copy, made for the X-ray only
	};

struct Item
	{
	gpu_tex_t*	ptex;
	float			x, y, w, h;
	float			u0, v0, u1, v1;
	uint32_t	rgba;
	int			blend;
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
	}

static void FreeTransient(void)
	{
	for (size_t i = 0; i < ms_transient.size(); i++)
		GPU_TexFree(ms_transient[i]);
	ms_transient.clear();
	}

static void ClearCache(void)
	{
	for (Cache::iterator i = ms_cache.begin(); i != ms_cache.end(); i++)
		FreeEntry(i->second);
	ms_cache.clear();
	}

// The image as BMP8: itself, or a decompressed copy in imOut.
static bool AsBmp8(RImage* pim, RImage& imOut, const U8** ppu8, int32_t* plPitch)
	{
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
	return true;
	}

static bool MakeEntry(Entry& e)
	{
	RImage		imBmp, imAlpha;
	const U8*	pu8;
	const U8*	pu8A	= NULL;
	int32_t		lPitch, lAPitch	= 0;

	if (!AsBmp8(e.pim, imBmp, &pu8, &lPitch))
		return false;
	if (e.pimAlpha != NULL && !AsBmp8(e.pimAlpha, imAlpha, &pu8A, &lAPitch))
		return false;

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
				if (sX + t.sW > e.pimAlpha->m_sWidth || sY + t.sH > e.pimAlpha->m_sHeight)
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

static Entry* GetEntry(RImage* pim, RImage* pimAlpha)
	{
	if (pim == NULL || pim->m_pData == NULL || pim->m_sWidth <= 0 || pim->m_sHeight <= 0)
		return NULL;

	Entry&	e	= ms_cache[Key(pim, pimAlpha)];
	if (e.pim == pim && e.pData == pim->m_pData && e.sW == pim->m_sWidth && e.sH == pim->m_sHeight
		&& e.sType == (int16_t)pim->m_type
		&& (pimAlpha == NULL || e.pAlphaData == pimAlpha->m_pData)
		&& !e.tiles.empty())
		{
		e.ulLastUsed	= ms_ulFrame;
		return &e;
		}

	// New, or the image changed under the same pointer.
	FreeEntry(e);
	e.pim			= pim;
	e.pimAlpha	= pimAlpha;
	e.pData		= pim->m_pData;
	e.pAlphaData	= pimAlpha ? pimAlpha->m_pData : NULL;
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
	Item	it	= { ptex, x, y, w, h, u0, v0, u1, v1, rgba, blend };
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

	GPU_Begin2D(wx, wy, ww, wh, ms_sViewX, ms_sViewY, ms_sViewW, ms_sViewH);
	for (size_t i = 0; i < ms_items.size(); i++)
		{
		const Item&	it	= ms_items[i];
		GPU_DrawSprite(it.ptex, it.x, it.y, it.w, it.h, it.u0, it.v0, it.u1, it.v1, it.rgba, it.blend);
		}
	GPU_End2D();
	return 1;
	}

bool Ps3GpuScene_Want(RImage* pimDst)
	{
	if (g_GameSettings.m_sPs3Renderer == 0 || !GPU_Ready() || pimDst == NULL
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
		ps3_logf("[gpu scene] %u sprites, %u of them this frame's, %u images as textures, "
			"%u of %u KB of texture memory in use",
			(unsigned)ms_items.size(), (unsigned)ms_transient.size(), (unsigned)ms_cache.size(),
			GPU_TexMemUsed() >> 10, GPU_TexMemTotal() >> 10);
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

	// The wall's indexes (a copy kept for an FSPR8 wall).
	const U8*	pu8;
	int32_t		lPitch;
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
			if (!AsBmp8(pimWall, *pe->pimBmp, &pu8Tmp, &lTmp))
				{
				delete pe->pimBmp;
				pe->pimBmp	= NULL;
				PushPart(pe, 0, 0, pe->sW, pe->sH, sX, sY, solid, GPU_BLEND_NONE);
				return;
				}
			}
		pu8		= pe->pimBmp->m_pData;
		lPitch	= pe->pimBmp->m_lPitch;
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
		const U8*	pWall	= pu8 + (y0 + y) * lPitch + x0;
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

void Ps3GpuScene_Drop(void)
	{
	FreeTransient();
	ms_items.clear();
	ms_bValid	= false;
	ClearCache();
	ms_pvHood	= NULL;
	}

#endif	// PLATFORM_PS3
