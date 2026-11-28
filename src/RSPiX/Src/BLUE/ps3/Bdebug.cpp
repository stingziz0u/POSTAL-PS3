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
//	Bdebug.cpp -- PS3: TRACE() y ASSERT() al log del USRDIR.
//
//	No hay consola en la PS3: lo unico que queda de un arranque es el log.
//	TRACE() va ahi (con tope de lineas, ver ps3_log.c). Un ASSERT() que falla
//	se registra con archivo y linea y el juego sigue, como en la version de PC
//	publicada (que se compilo sin asserts).
//
////////////////////////////////////////////////////////////////////////////////

#include <stdio.h>
#include <stdarg.h>
#include <string.h>

#include "BLUE/Blue.h"
#include "ps3_log.h"

#define PS3_ASSERT_MAX	200		// asserts distintos que se registran

char* Debug_FileName(char* pszPath)
	{
	char *p;
	for (p = pszPath + (strlen(pszPath) - 1); p > pszPath && *p != '/'; p--);
	if (*p == '/')
		p++;
	return p;
	}

static int ms_iTraceOff = 0;	// se alcanzo el tope: no formatear mas

void rspTrace(char *frmt, ... )
	{
	static char szOutput[1024];
	static int16_t	sSem	= 0;

	if (ms_iTraceOff)
		return;

	if (++sSem == 1)
		{
		va_list varp;
		va_start(varp, frmt);
		vsnprintf(szOutput, sizeof(szOutput), frmt, varp);
		va_end(varp);
		if (!ps3_log_trace(szOutput))
			ms_iTraceOff = 1;	// tope: ni formatear los proximos
		}
	sSem--;
	}

// Llamado por ASSERT() cuando la condicion es falsa (UnixBlue.h).
int16_t rspAssert(	// Returns result.
	char* pszFile,			// Source file.
	int16_t sLine,			// Source line.
	char* pszExpr)		// String representing expression.
	{
	// Cada assert distinto una sola vez: uno dentro de un loop de dibujo
	// llenaria el log (y el disco) en segundos.
	static struct { const char* pszFile; int16_t sLine; } aSeen[PS3_ASSERT_MAX];
	static int iSeen = 0;
	int i;

	for (i = 0; i < iSeen; i++)
		{
		if (aSeen[i].sLine == sLine && aSeen[i].pszFile == pszFile)
			return 0;
		}
	if (iSeen < PS3_ASSERT_MAX)
		{
		aSeen[iSeen].pszFile = pszFile;
		aSeen[iSeen].sLine = sLine;
		iSeen++;
		ps3_logf("[assert] %s(%d): ASSERT(%s) fallo (el juego sigue)",
			Debug_FileName(pszFile), (int)sLine, pszExpr);
		}
	return 0;
	}

// Para Bmain.cpp: apagar los TRACE si molestan (no se usa por ahora).
void PS3_TraceEnable(int iOn)
	{
	ms_iTraceOff = iOn ? 0 : 1;
	}

//////////////////////////////////////////////////////////////////////////////
// EOF
//////////////////////////////////////////////////////////////////////////////
