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
//	Btime.cpp -- PS3: tiempo con el reloj de sistema de lv2.
//
//	Igual que la version de SDL: milisegundos desde que arranco el juego
//	(SDL_GetTicks). sysGetSystemTime() devuelve microsegundos de 64 bits;
//	se resta la base de arranque para que los int32_t del motor no se den
//	vuelta (a los 24 dias, como en PC).
//
////////////////////////////////////////////////////////////////////////////////

#include <lv2/systime.h>

#include "Blue.h"

static u64 ms_u64Start = 0;			// microsegundos al arrancar
static u64 ms_u64MicroBase = 0;		// base de rspGetMicroseconds()

static inline u64 NowMicro(void)
	{
	if (ms_u64Start == 0)
		ms_u64Start = sysGetSystemTime();
	return sysGetSystemTime() - ms_u64Start;
	}

extern void Time_Init(void)
	{
	NowMicro();
	ms_u64MicroBase = NowMicro();
	}

extern int32_t rspGetMilliseconds(void)
	{
	return (int32_t) (NowMicro() / 1000);
	}

extern int32_t rspGetMicroseconds(	// Returns microseconds between now and
	int16_t sReset /*= FALSE*/)		// Set to TRUE to reset timer.
	{
	u64 u64Now = NowMicro();
	int32_t lTime = (int32_t) (u64Now - ms_u64MicroBase);
	if (sReset != FALSE)
		ms_u64MicroBase = u64Now;
	return lTime;
	}

extern S64 rspGetAppMicroseconds()
	{
	return (S64) NowMicro();
	}

//////////////////////////////////////////////////////////////////////////////
// EOF
//////////////////////////////////////////////////////////////////////////////
