////////////////////////////////////////////////////////////////////////////////
// ps3gpuscene.h -- Postal-PS3 (patch 23): the scene drawn by the RSX.
//
// With Options > Display > Renderer: GPU, CScene::Render doesn't paint the
// view into the 8 bit screen: it records a list of sprites (textures of the
// game's images, kept from frame to frame) and clears the view to the key
// index. At presentation the RSX draws the list, then the 8 bit screen goes
// over it with the key pixels left out: what the game draws over the view
// afterwards (score, messages, menus) stays on top. See ps3gpuscene.cpp.
////////////////////////////////////////////////////////////////////////////////
#ifndef PS3GPUSCENE_H
#define PS3GPUSCENE_H

#ifdef PLATFORM_PS3

#include "RSPiX.h"

// The index the view is cleared to (and left out of the 8 bit screen).
#define PS3_GPU_SCENE_KEY	0

// Is this frame's scene going to the RSX? (the option is on, the RSX is up
// and pimDst is the screen).
bool Ps3GpuScene_Want(RImage* pimDst);

// A frame's scene: the view (screen pixels) and the hood it is of.
void Ps3GpuScene_Begin(const void* pvHood, int16_t sViewX, int16_t sViewY,
	int16_t sViewW, int16_t sViewH);
void Ps3GpuScene_End(void);

// A 2D sprite at sX, sY (screen pixels): index 0 is a hole, or pimAlpha
// gives the coverage (fire, explosions); sAlpha < 255 is translucent.
void Ps3GpuScene_Sprite(RImage* pim, RImage* pimAlpha, int16_t sX, int16_t sY,
	int16_t sAlpha);

// A wall the xrayee is behind: the part under the X-ray mask (at sAlphaX,
// sAlphaY of the wall) lets what is behind it show, as g_alphaBlit.
void Ps3GpuScene_SpriteXRay(RImage* pimWall, int16_t sX, int16_t sY,
	RImage* pimXRay, int16_t sAlphaX, int16_t sAlphaY);

// A piece drawn by the CPU this frame (a 3D character out of the clip
// buffer): sW x sH indexes at pu8 (lPitch a row), 0 a hole.
void Ps3GpuScene_Piece(const U8* pu8, int32_t lPitch, int16_t sW, int16_t sH,
	int16_t sX, int16_t sY);

// The game painted into an image (a body into the background): its
// texture again where it changed.
void Ps3GpuScene_Dirty(RImage* pim, int16_t sX, int16_t sY, int16_t sW, int16_t sH);

// Patch 26, the 3D on the RSX. A new 3D tree (a sprite without parent):
// its own depth, cleared in the Z buffer's rect (screen pixels).
void Ps3GpuScene_Tree(int16_t sX, int16_t sY, int16_t sW, int16_t sH);
// A 3D sprite's triangles: the points already through the pipeline
// (RPipeLine::ms_pPts), 3 indexes and a color per triangle, the light
// table (NULL: no fog, the color as is, back faces culled), the screen
// position of point (0, 0) and the rect it may draw in.
void Ps3GpuScene_Mesh(const RP3d* ppts, int32_t lNumPts, const uint16_t* pTris, int16_t sNumTris,
	const U8* pColors, int16_t sNumColors, const RAlpha* plight, int16_t sFogOffset,
	int16_t sOffX, int16_t sOffY, int16_t sClipX, int16_t sClipY, int16_t sClipW, int16_t sClipH);

// Out of the level: nothing more to show, the textures go.
void Ps3GpuScene_Drop(void);

// Before a menu's color fade (PalTranOn): the scene once by the CPU into
// the 8 bit screen, the RSX's off until the game renders again. pfnSnap
// renders the scene (play.cpp sets it while a level plays, NULL after).
void Ps3GpuScene_SetSnap(void (*pfnSnap)(void));
void Ps3GpuScene_Flatten(void);

#endif	// PLATFORM_PS3

#endif	// PS3GPUSCENE_H
