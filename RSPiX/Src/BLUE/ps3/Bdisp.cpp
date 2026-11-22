////////////////////////////////////////////////////////////////////////////////
//
// Copyright 2016 RWS Inc, All Rights Reserved
//
// This program is free software; you can redistribute it and/or modify
// it under the terms of version 2 of the GNU General Public License as published by
// the Free Software Foundation
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License along
// with this program; if not, write to the Free Software Foundation, Inc.,
// 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
//
////////////////////////////////////////////////////////////////////////////////
//
//	Bdisp.cpp -- PS3: video por el RSX.
//
//	El juego dibuja siempre en un buffer de 8 bits de 640x480 (el "video
//	buffer" de RSPiX) y rspPresentFrame() lo manda a la pantalla. En la
//	version de SDL eso era convertir por la paleta a ARGB y subirlo como
//	textura; aca lo hace ps3_gpu.c (el mismo modulo de CrispyCell, ROTT-PS3 y
//	ECellWolf): el buffer pasa por la paleta a una imagen en la memoria del
//	RSX y la unidad 3D la escala a la salida de 720p, en 4:3 y centrada.
//
//	Lo demas (lista de modos, paleta, mapas, locks) es la logica de la
//	version de Unix sin cambios de comportamiento, incluidas sus rarezas
//	(rspLockPaletteEntries bloquea solo la primera entrada; rspGetVideoMode
//	devuelve ancho y alto del dispositivo cruzados): asi se veia el juego en
//	Linux y nada del motor depende de que esten bien.
//
////////////////////////////////////////////////////////////////////////////////

#include <string.h>

#include "Blue.h"
#include "ORANGE/CDT/slist.h"

#include "ps3_gpu.h"
#include "ps3_log.h"
#include "ps3_debug.h"

//////////////////////////////////////////////////////////////////////////////
// Module specific macros.
//////////////////////////////////////////////////////////////////////////////

#define SET(ptr, val)		( ((ptr) != NULL) ? *(ptr) = (val) : 0)

// Porcion de la TV que usa la imagen (overscan), como CrispyCell.
#define PS3_SCREEN_FIT		90

//////////////////////////////////////////////////////////////////////////////
// Module specific typedefs.
//////////////////////////////////////////////////////////////////////////////

typedef struct		// Stores information on usable video modes.
	{
	int16_t				sWidth;
	int16_t				sHeight;
	int16_t				sColorDepth;
	int16_t				sPages;
	} VIDEO_MODE, *PVIDEO_MODE;

//////////////////////////////////////////////////////////////////////////////
// Module specific (static) variables.
//////////////////////////////////////////////////////////////////////////////

static RSList<VIDEO_MODE, int16_t>	slvmModes;	// List of available video modes.

static int FramebufferWidth = 0;
static int FramebufferHeight = 0;
static U8 *PalettedTexturePointer = NULL;		// el buffer de 8 bits del juego

// Paleta de la aplicacion: r, g, b por entrada. Separada (no un uint32
// ARGB como en SDL) para no depender del orden de bytes: el PPU es
// big-endian y la union de la version de SDL asumia little-endian.
static U8					apeRed[256];
static U8					apeGreen[256];
static U8					apeBlue[256];
static int					ms_iPalDirty = 1;		// hay que mandarla al RSX

static U8					au8MapRed[256];			// Map of red intensities to hardware
static U8					au8MapGreen[256];			// Map of green intensities to hardware
static U8					au8MapBlue[256];			// Map of blue intensities to hardware

static int16_t				asPalEntryLocks[256];	// TRUE, if an indexed entry is locked.

//////////////////////////////////////////////////////////////////////////////
// Clipping (sin cambios respecto de la version de Unix).
//////////////////////////////////////////////////////////////////////////////

extern int16_t Clip(	// Returns non-zero if image entirely clipped out.
	int16_t*	px,		// Rectangle to be clipped.
	int16_t*	py,
	int16_t*	pw,
	int16_t*	ph,
	int16_t		sx,		// Bounding rectangle.
	int16_t		sy,
	int16_t		sw,
	int16_t		sh)
	{
	if (*px < sx)
		{
		TRACE("Clip(): x too small.\n");
		*pw -= sx - *px;
		*px = sx;
		}

	if (*py < sy)
		{
		TRACE("Clip(): y too small.\n");
		*ph -= sy - *py;
		*py = sy;
		}

	if (*px + *pw > sw)
		{
		TRACE("Clip(): Width or x too large.\n");
		*pw -= ((*px + *pw) - sw);
		}

	if (*py + *ph > sh)
		{
		TRACE("Clip(): Height or y too large.\n");
		*ph -= ((*py + *ph) - sh);
		}

	return (int16_t)(*pw > 0 && *ph > 0 ? 0 : -1);
	}

extern int16_t ClipQuiet(	// Returns non-zero if image entirely clipped out.
	int16_t*	px,			// Rectangle to be clipped.
	int16_t*	py,
	int16_t*	pw,
	int16_t*	ph,
	int16_t		sx,			// Bounding rectangle.
	int16_t		sy,
	int16_t		sw,
	int16_t		sh)
	{
	if (*px < sx)
		{
		*pw -= sx - *px;
		*px = sx;
		}

	if (*py < sy)
		{
		*ph -= sy - *py;
		*py = sy;
		}

	if (*px + *pw > sw)
		{
		*pw -= ((*px + *pw) - sw);
		}

	if (*py + *ph > sh)
		{
		*ph -= ((*py + *ph) - sh);
		}

	return (int16_t)(*pw > 0 && *ph > 0 ? 0 : -1);
	}

extern int16_t ClipQuiet(	// Returns non-zero if image entirely clipped out.
	int32_t* px,				// Rectangle to be clipped.
	int32_t* py,
	int32_t*	pw,
	int32_t*	ph,
	int32_t	sx,			// Bounding rectangle.
	int32_t	sy,
	int32_t	sw,
	int32_t	sh)
	{
	int16_t	sX	= (int16_t)(*px);
	int16_t sY	= (int16_t)(*py);
	int16_t	sW	= (int16_t)(*pw);
	int16_t	sH	= (int16_t)(*ph);
	int16_t	sRes	= ClipQuiet(&sX, &sY, &sW, &sH,
									(int16_t)sx, (int16_t)sy, (int16_t)sw, (int16_t)sh);
	*px	= sX;
	*py	= sY;
	*pw	= sW;
	*ph	= sH;
	return sRes;
	}

//////////////////////////////////////////////////////////////////////////////
// Init y modos.
//////////////////////////////////////////////////////////////////////////////

int16_t CompareModes(PVIDEO_MODE pvm1, PVIDEO_MODE pvm2);

extern void Disp_Init(void)	// Returns nothing.
	{
	int16_t i;
	for (i = 0; i < 256; i++)
		{
		au8MapRed[i]	= i;
		au8MapGreen[i]	= i;
		au8MapBlue[i]	= i;
		apeRed[i] = apeGreen[i] = apeBlue[i] = 0;
		asPalEntryLocks[i] = FALSE;
		}

	// Never ever ever unlock these.
	asPalEntryLocks[0]	= TRUE;
	asPalEntryLocks[255]	= TRUE;

	slvmModes.SetCompareFunc(CompareModes);
	}

extern void rspSetApplicationName(
	char* pszName)								// In: Application name
	{
	ps3_logf("[video] aplicacion: %s", pszName ? pszName : "(null)");
	}

extern int16_t CompareModes(	// Returns as described above.
		PVIDEO_MODE	pvm1,		// First video mode to compare.
		PVIDEO_MODE	pvm2)		// Second video mode to compare.
	{
	int16_t	sRes	= 1;	// Assume *pvm1 > *pvm2.

	if (pvm1->sColorDepth == pvm2->sColorDepth)
		{
		if (pvm1->sWidth == pvm2->sWidth)
			{
			if (pvm1->sHeight == pvm2->sHeight)
				{
				if (pvm1->sPages == pvm2->sPages)
					sRes = 0;
				else if (pvm1->sPages < pvm2->sPages)
					sRes = -1;
				}
			else if (pvm1->sHeight < pvm2->sHeight)
				sRes = -1;
			}
		else if (pvm1->sWidth < pvm2->sWidth)
			sRes = -1;
		}
	else if (pvm1->sColorDepth < pvm2->sColorDepth)
		sRes = -1;

	return sRes;
	}

extern int16_t rspSuggestVideoMode(		// Returns 0 if successfull, non-zero otherwise
	int16_t		sDepth,							// In:  Required depth
	int16_t		sWidth,							// In:  Requested width
	int16_t		sHeight,							// In:  Requested height
	int16_t		sPages,							// In:  Required pages
	int16_t		sScaling,						// In:  Requested scaling
	int16_t*	psDeviceWidth /*= NULL*/,	// Out: Suggested device width (unless NULL)
	int16_t*	psDeviceHeight /*= NULL*/,	// Out: Suggested device height (unless NULL)
	int16_t*	psScaling /*= NULL*/)		// Out: Suggested scaling (unless NULL)
	{
	int16_t	sRes	= 0;	// Assume success.

	rspQueryVideoModeReset();

	int16_t	sModeWidth;
	int16_t	sModeHeight;
	int16_t sModeColorDepth;
	int16_t	sModePages;
	int16_t sBestModeWidth		= 16380;
	int16_t	sBestModeHeight	= 16380;
	int16_t	sModeFound			= FALSE;

	while (rspQueryVideoMode(&sModeColorDepth, &sModeWidth, &sModeHeight, &sModePages) == 0)
		{
		if (sModeColorDepth == sDepth && sPages == sModePages)
			{
			if (sWidth <= sModeWidth && sHeight <= sModeHeight)
				{
				float	fFactorOld	= ((float)sBestModeWidth	* (float)sBestModeHeight)
										/ ((float)sWidth				* (float)sHeight);
				float	fFactorNew	= ((float)sModeWidth			* (float)sModeHeight)
										/ ((float)sWidth				* (float)sHeight);
				if (fFactorNew < fFactorOld)
					{
					sBestModeWidth		= sModeWidth;
					sBestModeHeight	= sModeHeight;
					sModeFound			= TRUE;
					}
				}
			}
		}

	if (sModeFound != FALSE)
		{
		if (psScaling != NULL)
			{
			if (sScaling != FALSE)
				{
				if (sWidth * 2 <= sBestModeWidth
					&& sHeight * 2 <= sBestModeHeight)
					{
					sBestModeWidth		/= 2;
					sBestModeHeight	/= 2;
					}
				else
					{
					*psScaling	= FALSE;
					}
				}
			}

		SET(psDeviceWidth, sBestModeWidth);
		SET(psDeviceHeight, sBestModeHeight);
		}
	else
		{
		sRes	= 1;
		}

	return sRes;
	}

extern int16_t rspGetVideoMode(
	int16_t*	psDeviceDepth,				// Hardware display color depth returned here
	int16_t*	psDeviceWidth,				// Hardware display width returned here
	int16_t*	psDeviceHeight,			// Hardware display height returned here
	int16_t*	psDevicePages,				// Hardware display back buffers returned here
	int16_t*	psWidth,						// Display area width returned here
	int16_t*	psHeight,					// Display area height returned here
	int16_t*	psPages/*= NULL*/,			// Number of pages (1 to n) returned here
	int16_t*	psPixelScaling/*= NULL*/)	// Pixel scaling in effect (1) or not (0)
	{
	SET(psPixelScaling, 0);
	SET(psDevicePages, 0);
	SET(psPages, 1);
	SET(psWidth, FramebufferWidth);
	SET(psHeight, FramebufferHeight);
	SET(psDeviceDepth, 8);
	// Cruzados a proposito: asi esta en la version de Unix (ver arriba).
	SET(psDeviceHeight, FramebufferWidth);
	SET(psDeviceWidth, FramebufferHeight);
	return 0;
	}

extern void rspQueryVideoModeReset(void)
	{
	static bool enumerated = false;
	if (!enumerated)
		{
		// Un solo modo: el juego siempre es 640x480 en 8 bits; el RSX lo
		// escala a la salida (720p).
		PVIDEO_MODE pvm = new VIDEO_MODE;
		pvm->sWidth = 640;
		pvm->sHeight = 480;
		pvm->sColorDepth = 8;
		pvm->sPages = 1;
		slvmModes.Insert(pvm);
		enumerated = true;
		}

	slvmModes.GetHead();
	}

extern int16_t rspQueryVideoMode(			// Returns 0 for each valid mode, then non-zero thereafter
	int16_t* psColorDepth,						// Color depth (8, 15, 16, 24, 32)
	int16_t* psWidth /*= NULL*/,				// Width returned here
	int16_t* psHeight /*= NULL*/,			// Height returned here
	int16_t* psPages /*= NULL*/)				// Number of video pages possible.
	{
	int16_t	sRes	= 0;	// Assume success.
	PVIDEO_MODE	pvm	= slvmModes.GetCurrent();
	if (pvm != NULL)
		{
		SET(psColorDepth,	pvm->sColorDepth);
		SET(psWidth,			pvm->sWidth);
		SET(psHeight,			pvm->sHeight);
		SET(psPages,			pvm->sPages);
		slvmModes.GetNext();
		}
	else
		{
		sRes = 1;
		}

	return sRes;
	}

extern int16_t rspSetVideoMode(	// Returns 0 if successfull, non-zero otherwise
	int16_t	sDeviceDepth,			// Specify required device video depth here.
	int16_t	sDeviceWidth,			// Specify required device resolution width here.
	int16_t	sDeviceHeight,			// Specify required device resolution height here.
	int16_t sWidth,					// Specify width of display area on screen.
	int16_t sHeight,					// Specify height of display area on screen.
	int16_t	sPages /*= 1*/,		// Specify number of video pages.
	int16_t	sPixelDoubling	/*= FALSE*/)	// Scale pixels by 2 (no se usa en PS3).
	{
	ps3_logf("[video] rspSetVideoMode(%d, %d, %d, %d, %d, %d, %d)",
		sDeviceDepth, sDeviceWidth, sDeviceHeight, sWidth, sHeight, sPages, sPixelDoubling);

	if (sDeviceDepth != 8 || sWidth <= 0 || sHeight <= 0 || sWidth > 1280 || sHeight > 960)
		{
		ps3_logf("[video] modo no soportado");
		return -1;
		}

	if (sPixelDoubling)
		{
		ps3_logf("[video] pixel doubling no soportado");
		return -1;
		}

	// El RSX ya lo levanto rspInitBlue() (hace falta antes, para la pantalla
	// de error si faltan los datos). GPU_Init es idempotente.
	if (GPU_Init() != 0)
		{
		ps3_logf("[video] FATAL: GPU_Init fallo");
		return -1;
		}

	// Un modo nuevo con otro tamanio: el buffer viejo no sirve.
	if (PalettedTexturePointer != NULL
		&& (FramebufferWidth != sWidth || FramebufferHeight != sHeight))
		{
		delete [] PalettedTexturePointer;
		PalettedTexturePointer = NULL;
		}

	FramebufferWidth = sWidth;
	FramebufferHeight = sHeight;

	if (PalettedTexturePointer == NULL)
		PalettedTexturePointer = new U8[FramebufferWidth * FramebufferHeight];
	memset(PalettedTexturePointer, 0, FramebufferWidth * FramebufferHeight);

	// 640x480 se ve 4:3, centrado dentro del area segura de la TV.
	GPU_SetScreen(FramebufferWidth, FramebufferHeight, 4, 3);
	GPU_SetFit(PS3_SCREEN_FIT);
	GPU_SetFilter2D(1);		// 640 -> 960 no es entero: bilineal
	GPU_SetPerfLog(1);		// fps en el log cada 10 segundos

	ms_iPalDirty = 1;

	ps3_logf("[video] modo listo: %dx%d en 8 bits -> %dx%d", FramebufferWidth,
		FramebufferHeight, GPU_Width(), GPU_Height());
	return 0;
	}

extern void rspKillVideoMode(void)
	{
	// El RSX se apaga en rspKillBlue() (Bmain.cpp), una sola vez.
	}

extern void rspKillVideoBuffer(void)
	{
	}

extern void rspUpdateDisplayRects(void)
	{
	}

extern void rspCacheDirtyRect(
	int16_t sX,					// x coord of upper-left corner of area to update
	int16_t sY,					// y coord of upper-left corner of area to update
	int16_t sWidth,				// Width of area to update
	int16_t sHeight)				// Height of area to update
	{
	}

//////////////////////////////////////////////////////////////////////////////
// Presentacion: lo llama rspDoSystem() (Bmain.cpp), como en SDL.
//////////////////////////////////////////////////////////////////////////////

extern void rspPresentFrame(void)
	{
	if (PalettedTexturePointer == NULL || !GPU_Ready())
		return;

	if (ms_iPalDirty)
		{
		U8 au8Rgb[768];
		int i;
		for (i = 0; i < 256; i++)
			{
			au8Rgb[i * 3 + 0] = apeRed[i];
			au8Rgb[i * 3 + 1] = apeGreen[i];
			au8Rgb[i * 3 + 2] = apeBlue[i];
			}
		GPU_SetPalette(au8Rgb);
		ms_iPalDirty = 0;
		}

	GPU_BeginFrame();
	GPU_DrawScreen(PalettedTexturePointer, -1, 0, 0, 0, 0);
	GPU_EndFrame();

	PS3_Debug_Frame();
	}

extern void rspUpdateDisplay(void)
	{
	}

extern void rspUpdateDisplay(
	int16_t sX,					// x coord of upper-left corner of area to update
	int16_t sY,					// y coord of upper-left corner of area to update
	int16_t sWidth,				// Width of area to update
	int16_t sHeight)				// Height of area to update
	{
	}

//////////////////////////////////////////////////////////////////////////////
// Acceso al buffer.
//////////////////////////////////////////////////////////////////////////////

extern int16_t rspLockVideoPage(	// Returns 0 if screen memory could be locked.
	void**	ppvMemory,				// Pointer to display memory returned here.
	int32_t*		plPitch)					// Pitch of display memory returned here.
	{
	return 1;
	}

extern void rspUnlockVideoPage(void)	// Returns nothing.
	{
	}

extern int16_t rspLockVideoFlipPage(	// Returns 0 if flip screen memory could be
	void**	ppvMemory,				// Pointer to flip screen memory returned here.
	int32_t*		plPitch)					// Pitch of flip screen memory returned here.
	{
	return -1;
	}

extern void rspUnlockVideoFlipPage(void)	// Returns nothing.
	{
	}

extern int16_t rspLockVideoBuffer(	// Returns 0 if system buffer could be locked.
	void**	ppvBuffer,					// Pointer to system buffer returned here.
	int32_t*		plPitch)						// Pitch of system buffer returned here.
	{
	if (PalettedTexturePointer == NULL)
		return -1;

	*ppvBuffer = PalettedTexturePointer;
	*plPitch = FramebufferWidth;
	return 0;
	}

extern void rspUnlockVideoBuffer(void)	// Returns nothing.
	{
	}

extern int16_t rspAllowPageFlip(void)	// Returns 0 on success.
	{
	return 0;
	}

//////////////////////////////////////////////////////////////////////////////
// Paleta.
//////////////////////////////////////////////////////////////////////////////

extern void rspSetPaletteEntries(
	int16_t sStartIndex,			// Palette entry to start copying to (has no effect on source!)
	int16_t sCount,					// Number of palette entries to do
	uint8_t* pucRed,		// Pointer to first red component to copy from
	uint8_t* pucGreen,	// Pointer to first green component to copy from
	uint8_t* pucBlue,		// Pointer to first blue component to copy from
	int32_t lIncBytes)				// Number of bytes by which to increment pointers after each copy
	{
	int16_t sIndex = sStartIndex;

	while (sCount-- > 0)
		{
		if (sIndex >= 0 && sIndex < 256 && asPalEntryLocks[sIndex] == 0)
			{
			apeRed[sIndex]		= *pucRed;
			apeGreen[sIndex]	= *pucGreen;
			apeBlue[sIndex]	= *pucBlue;
			}
		sIndex++;
		pucRed		+= lIncBytes;
		pucGreen		+= lIncBytes;
		pucBlue		+= lIncBytes;
		}

	ms_iPalDirty = 1;
	}

void rspSetPaletteEntry(
	int16_t sEntry,				// Palette entry (0 to 255)
	uint8_t ucRed,				// Red component (0 to 255)
	uint8_t ucGreen,				// Green component (0 to 255)
	uint8_t ucBlue)				// Blue component (0 to 255)
	{
	ASSERT(sEntry >= 0 && sEntry < 256);
	if (sEntry >= 0 && sEntry < 256 && asPalEntryLocks[sEntry] == 0)
		{
		apeRed[sEntry]		= ucRed;
		apeGreen[sEntry]	= ucGreen;
		apeBlue[sEntry]	= ucBlue;
		ms_iPalDirty = 1;
		}
	}

void rspGetPaletteEntry(
	int16_t sEntry,				// Palette entry (0 to 255)
	int16_t* psRed,				// Red component (0 to 255) returned if not NULL.
	int16_t* psGreen,			// Green component (0 to 255) returned if not NULL.
	int16_t* psBlue)				// Blue component (0 to 255) returned if not NULL.
	{
	ASSERT(sEntry >= 0 && sEntry < 256);
	SET(psRed,		apeRed[sEntry]);
	SET(psGreen,	apeGreen[sEntry]);
	SET(psBlue,		apeBlue[sEntry]);
	}

extern void rspGetPaletteEntries(
	int16_t sStartIndex,			// Palette entry to start copying from
	int16_t sCount,					// Number of palette entries to do
	uint8_t* pucRed,		// Pointer to first red component to copy to
	uint8_t* pucGreen,	// Pointer to first green component to copy to
	uint8_t* pucBlue,		// Pointer to first blue component to copy to
	int32_t lIncBytes)				// Number of bytes by which to increment pointers after each copy
	{
	int16_t sIndex = sStartIndex;

	while (sCount-- > 0)
		{
		if (sIndex >= 0 && sIndex < 256)
			{
			*pucRed		= apeRed[sIndex];
			*pucGreen	= apeGreen[sIndex];
			*pucBlue		= apeBlue[sIndex];
			}
		sIndex++;
		pucRed		+= lIncBytes;
		pucGreen		+= lIncBytes;
		pucBlue		+= lIncBytes;
		}
	}

extern void rspUpdatePalette(void)
	{
	// La paleta se manda al RSX en el proximo rspPresentFrame().
	}

extern void rspSetPaletteMaps(
	int16_t sStartIndex,			// Map entry to start copying to (has no effect on source!)
	int16_t sCount,					// Number of map entries to do
	uint8_t* pucRed,		// Pointer to first red component to copy from
	uint8_t* pucGreen,	// Pointer to first green component to copy from
	uint8_t* pucBlue,		// Pointer to first blue component to copy from
	int32_t lIncBytes)				// Number of bytes by which to increment pointers after each copy
	{
	uint8_t*	pucDstRed	= &(au8MapRed[sStartIndex]);
	uint8_t*	pucDstGreen	= &(au8MapGreen[sStartIndex]);
	uint8_t*	pucDstBlue	= &(au8MapBlue[sStartIndex]);

	while (sCount-- > 0)
		{
		*pucDstRed++		= *pucRed;
		*pucDstGreen++		= *pucGreen;
		*pucDstBlue++		= *pucBlue;
		pucRed				+= lIncBytes;
		pucGreen				+= lIncBytes;
		pucBlue				+= lIncBytes;
		}
	}

extern void rspGetPaletteMaps(
	int16_t sStartIndex,			// Map entry to start copying from (has no effect on dest!)
	int16_t sCount,					// Number of map entries to do
	uint8_t* pucRed,		// Pointer to first red component to copy to
	uint8_t* pucGreen,	// Pointer to first green component to copy to
	uint8_t* pucBlue,		// Pointer to first blue component to copy to
	int32_t lIncBytes)				// Number of bytes by which to increment pointers after each copy
	{
	uint8_t*	pucSrcRed	= &(au8MapRed[sStartIndex]);
	uint8_t*	pucSrcGreen	= &(au8MapGreen[sStartIndex]);
	uint8_t*	pucSrcBlue	= &(au8MapBlue[sStartIndex]);

	while (sCount-- > 0)
		{
		*pucRed		= *pucSrcRed++;
		*pucGreen	= *pucSrcGreen++;
		*pucBlue		= *pucSrcBlue++;
		pucRed				+= lIncBytes;
		pucGreen				+= lIncBytes;
		pucBlue				+= lIncBytes;
		}
	}

extern void rspLockPaletteEntries(
	int16_t	sStartIndex,			// Palette entry at which to start locking.
	int16_t	sCount)					// Number of palette entries to lock.
	{
	// Igual que en Unix: bloquea solo la primera (ver arriba).
	int16_t*	psLock	= &(asPalEntryLocks[sStartIndex]);
	while (sCount-- > 0)
		{
		*psLock	= TRUE;
		}
	}

extern void rspUnlockPaletteEntries(
	int16_t	sStartIndex,			// Palette entry at which to start locking.
	int16_t	sCount)					// Number of palette entries to lock.
	{
	int16_t*	psLock	= &(asPalEntryLocks[sStartIndex]);
	while (sCount-- > 0)
		{
		*psLock	= FALSE;
		}

	// Never ever ever unlock these.
	asPalEntryLocks[0]	= TRUE;
	asPalEntryLocks[255]	= TRUE;
	}

//////////////////////////////////////////////////////////////////////////////
// Background / foreground (el XMB por encima del juego no lo pausa).
//////////////////////////////////////////////////////////////////////////////

extern void rspSetBackgroundCallback(	// Returns nothing.
	void (BackgroundCall)(void))			// Callback when app processing becomes
	{
	}

extern void rspSetForegroundCallback(	// Returns nothing.
	void (ForegroundCall)(void))			// Callback when app processing becomes
	{
	}

extern int16_t rspIsBackground(void)			// Returns TRUE if in background, FALSE otherwise
	{
	return FALSE;
	}

//////////////////////////////////////////////////////////////////////////////
// EOF
//////////////////////////////////////////////////////////////////////////////
