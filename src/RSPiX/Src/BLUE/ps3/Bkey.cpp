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
//	Bkey.cpp -- PS3: teclado.
//
//	No hay teclado: todo el juego se maneja con el mando (los menus de la
//	version de 2015 ya leen el game controller, ver Bjoy.cpp). Se mantiene
//	la misma cola de eventos y el mismo array de estado que la version de
//	SDL, vacios, y PS3_Key_Inject() para que la capa de plataforma pueda
//	meter una tecla si alguna pantalla resulta que solo escucha teclado.
//
////////////////////////////////////////////////////////////////////////////////

#include <string.h>

#include "BLUE/Blue.h"
#include "ORANGE/CDT/QUEUE.H"

//////////////////////////////////////////////////////////////////////////////
// Macros.
//////////////////////////////////////////////////////////////////////////////

#define MAX_EVENTS	256

#define SET(ptr, val)		( ((ptr) != NULL) ? *(ptr) = (val) : 0 )
#define INC_N_WRAP(i, max)	(i = (i + 1) % max)

//////////////////////////////////////////////////////////////////////////////
// Types / variables.
//////////////////////////////////////////////////////////////////////////////

static bool ms_bKeyRepeat = false;
static U8 keystates[128];
static U8 ms_au8KeyStatus[128];

typedef struct
	{
	int32_t	lKey;
	int32_t	lTime;
	} RSP_SK_EVENT, *PRSP_SK_EVENT;

static RSP_SK_EVENT	ms_akeEvents[MAX_EVENTS];
static RQueue<RSP_SK_EVENT, MAX_EVENTS>	ms_qkeEvents;

//////////////////////////////////////////////////////////////////////////////
// Inyeccion de teclas (misma logica que Key_Event() de la version de SDL).
//
//	u8Key: RSP_SK_* (estado y rspScanKeys); lKey: lo que recibe rspGetKey()
//	(RSP_GK_* si la tecla tiene uno, si no el mismo RSP_SK_*).
//////////////////////////////////////////////////////////////////////////////

extern void PS3_Key_Inject(U8 u8Key, int32_t lKey, int iPushed)
	{
	if (u8Key == 0 || u8Key >= sizeof(ms_au8KeyStatus))
		return;

	U8* pu8KeyStatus = &ms_au8KeyStatus[u8Key];

	if (iPushed)
		{
		if (ms_qkeEvents.IsFull() == FALSE)
			{
			static int16_t sEventIndex = 0;
			PRSP_SK_EVENT pkeEvent = ms_akeEvents + INC_N_WRAP(sEventIndex, MAX_EVENTS);
			pkeEvent->lTime = rspGetMilliseconds();
			pkeEvent->lKey = lKey ? lKey : u8Key;
			ms_qkeEvents.EnQ(pkeEvent);
			}

		// Odd = pressed, even = released; + 2 por cada repeticion.
		if (((*pu8KeyStatus) & 1) == 0)
			*pu8KeyStatus += 1;
		else
			*pu8KeyStatus += 2;
		}
	else
		{
		if (((*pu8KeyStatus) & 1) == 1)
			*pu8KeyStatus += 1;
		}

	keystates[u8Key] = iPushed ? 1 : 0;
	}

//////////////////////////////////////////////////////////////////////////////
// API de RSPiX.
//////////////////////////////////////////////////////////////////////////////

extern void rspClearKeyEvents(void)
	{
	while (!ms_qkeEvents.IsEmpty())
		ms_qkeEvents.DeQ();
	}

extern void rspScanKeys(
	uint8_t* pucKeys)	// Array of 128 unsigned chars is returned here.
	{
	memcpy(pucKeys, keystates, sizeof (keystates));
	}

extern int16_t rspGetKey(			// Returns 1 if a key was available; 0 if not.
	int32_t* plKey,					// Key info returned here (or 0 if no key available)
	int32_t* plTime /*= NULL*/)	// Key's time stamp returned here (unless NULL)
	{
	int16_t	sRes	= 0;	// Assume no key.

	PRSP_SK_EVENT	pkeEvent	= ms_qkeEvents.DeQ();
	if (pkeEvent != NULL)
		{
		SET(plKey,	pkeEvent->lKey);
		SET(plTime,	pkeEvent->lTime);
		sRes	= 1;
		}
	else
		{
		SET(plKey, 0);
		SET(plTime, 0L);
		}

	return sRes;
	}

extern int16_t rspIsKey(void)		// Returns 1 if a key is available; 0 if not.
	{
	return (ms_qkeEvents.IsEmpty() == FALSE) ? 1 : 0;
	}

extern void Key_Init(void)
	{
	memset(ms_au8KeyStatus, '\0', sizeof (ms_au8KeyStatus));
	memset(keystates, '\0', sizeof (keystates));
	rspClearKeyEvents();
	}

U8* rspGetKeyStatusArray(void)	// Returns a ptr to the key status array.
	{
	return ms_au8KeyStatus;
	}

extern void rspSetQuitStatusFlags(	// Returns nothing.
	int32_t	lKeyFlags)						// In:  New keyflags (RSP_GKF_*).
	{
	}

extern int32_t rspGetToggleKeyStates(void)	// Returns toggle key state flags.
	{
	return 0;
	}

extern void rspKeyRepeat(int bEnable)
	{
	ms_bKeyRepeat = (bEnable != 0);
	}

//////////////////////////////////////////////////////////////////////////////
// EOF
//////////////////////////////////////////////////////////////////////////////
