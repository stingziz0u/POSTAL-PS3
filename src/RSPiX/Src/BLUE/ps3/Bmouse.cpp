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
//	Bmouse.cpp -- PS3: mouse.
//
//	No hay mouse (el POSTAL.INI del PKG trae UseMouse = 0). Mismas funciones
//	que la version de SDL, siempre "sin movimiento y sin botones", con la
//	cola de eventos vacia y el nivel del cursor contado igual que antes.
//
////////////////////////////////////////////////////////////////////////////////

#include "BLUE/Blue.h"

#define SET(ptr, val)		( ((ptr) != NULL) ? *(ptr) = (val) : 0)

static int16_t ms_sCursorShowLevel = 0;

int16_t mMouseDoubleClickX = 0;
int16_t mMouseDoubleClickY = 0;

extern void rspGetMouse(
		int16_t* psX,				// Current x position is returned here (unless NULL)
		int16_t* psY,				// Current y position is returned here (unless NULL)
		int16_t* psButton)		// Current button status is returned here (unless NULL)
	{
	SET(psX, 0);
	SET(psY, 0);
	SET(psButton, 0);
	}

extern void rspSetMouse(
		int16_t sX,				// New x position.
		int16_t sY)				// New y position.
	{
	}

extern int16_t rspGetLastMouseEvent(	// Returns 0 if no event was available, non-zero otherwise
	int16_t*	psX,						// Event's X position is returned here (unless NULL)
	int16_t*	psY,						// Event's Y position is returned here (unless NULL)
	int16_t*	psButton,				// Event's button status is returned here (unless NULL)
	int32_t*		plTime,					// Event's time stamp returned here (unless NULL)
	int16_t*	psType /*= NULL*/)	// Event's type (as per OS) is returned here (unless NULL)
	{
	return FALSE;
	}

extern int16_t rspGetMouseEvent(	// Returns 0 if no event was available, non-zero otherwise
	int16_t*	psX,						// Event's X position is returned here (unless NULL)
	int16_t*	psY,						// Event's Y position is returned here (unless NULL)
	int16_t*	psButton,				// Event's button status is returned here (unless NULL)
	int32_t*		plTime,					// Event's time stamp returned here (unless NULL)
	int16_t*	psType /*= NULL*/)	// Event's type (as per OS) is returned here (unless NULL)
	{
	return FALSE;
	}

extern void rspClearMouseEvents(void)
	{
	}

extern void rspHideMouseCursor(void)
	{
	--ms_sCursorShowLevel;
	}

extern void rspShowMouseCursor(void)
	{
	++ms_sCursorShowLevel;
	}

extern void rspShieldMouseCursor(void)
	{
	}

extern void rspUnshieldMouseCursor(void)
	{
	}

int16_t rspGetMouseCursorShowLevel(void)	// Returns current mouse cursor show level
	{
	return ms_sCursorShowLevel;
	}

void rspSetMouseCursorShowLevel(	// Returns nothing.
	int16_t sNewShowLevel)				// In:  New mouse cursor show level
	{
	ms_sCursorShowLevel = sNewShowLevel;
	}

//////////////////////////////////////////////////////////////////////////////
// EOF
//////////////////////////////////////////////////////////////////////////////
