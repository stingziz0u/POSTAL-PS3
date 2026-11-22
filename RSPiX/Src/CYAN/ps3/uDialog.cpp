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
//
//	uDialog.cpp -- PS3: cajas de mensaje y dialogos de archivo.
//
//	No hay ventanas: cada rspMsgBox() se registra entero en el log y se
//	contesta solo con la opcion que deja seguir jugando (OK, Ignore, Yes) o,
//	si la unica alternativa es reintentar para siempre, Cancel. Los
//	dialogos de abrir/guardar archivo son del editor de niveles, que en la
//	PS3 no esta: devuelven error como en la version de Unix.
//
////////////////////////////////////////////////////////////////////////////////

#include <stdio.h>
#include <stdarg.h>

#include "Blue.h"
#include "../cyan.h"
#include "ps3_log.h"

extern int16_t rspMsgBox(	// Returns RSP_MB_RET_*.
	uint16_t usFlags,		// MB_BUT/ICO_* flags specifying buttons and icons.
	char *pszTitle,		// Title for box.
	char *pszFrmt,			// Format for string.
	...)
	{
	char szOutput[2048];
	va_list varp;
	va_start(varp, pszFrmt);
	vsnprintf(szOutput, sizeof (szOutput), pszFrmt, varp);
	va_end(varp);

	int16_t sRes;
	const char* pszAnswer;
	switch (usFlags & RSP_MB_BUT_MASK)
		{
		case RSP_MB_BUT_OK:					sRes = RSP_MB_RET_OK;		pszAnswer = "OK";		break;
		case RSP_MB_BUT_OKCANCEL:			sRes = RSP_MB_RET_OK;		pszAnswer = "OK";		break;
		case RSP_MB_BUT_ABORTRETRYIGNORE:	sRes = RSP_MB_RET_IGNORE;	pszAnswer = "Ignore";	break;
		case RSP_MB_BUT_YESNOCANCEL:		sRes = RSP_MB_RET_YES;		pszAnswer = "Yes";		break;
		case RSP_MB_BUT_YESNO:				sRes = RSP_MB_RET_YES;		pszAnswer = "Yes";		break;
		case RSP_MB_BUT_RETRYCANCEL:		sRes = RSP_MB_RET_CANCEL;	pszAnswer = "Cancel";	break;
		default:							sRes = RSP_MB_RET_OK;		pszAnswer = "OK";		break;
		}

	ps3_logf("[msgbox] \"%s\": %s -> %s", pszTitle ? pszTitle : "", szOutput, pszAnswer);
	return sRes;
	}

extern int16_t rspOpenBox(								// Returns 0 if successfull, non-zero otherwise
	const char* pszBoxTitle,							// In:  Title of box
	const char*	pszDefaultPath,						// In:  Default directory and file
	char* pszSelectedFile,								// Out: File that user selected
	int16_t sSelectedFileBufSize,						// In:  Size of buffer pointed to by pszSelectedFile
	const char*	pszFilter /*= NULL*/)				// In:  Filename filter or NULL for none
	{
	ps3_logf("[dialog] rspOpenBox(\"%s\") no existe en PS3", pszBoxTitle ? pszBoxTitle : "");
	return -1;
	}

extern int16_t rspSaveBox(			// Returns 0 on success.
	const char* pszBoxTitle,				// In:  Title of box.
	const char*	pszDefFileName,			// In:  Default filename.
	char* pszChosenFileName,		// Out: User's choice.
	int16_t sStrSize,					// In:  Amount of memory pointed to by pszChosenFileName.
	const char*	pszFilter /*= NULL*/)	// In:  If not NULL, '.' delimited extension based filename
	{
	ps3_logf("[dialog] rspSaveBox(\"%s\") no existe en PS3", pszBoxTitle ? pszBoxTitle : "");
	return -1;
	}

extern void rspSetCursor(
	int16_t sCursorID)						// In:  ID of built-in cursor (use RSP_CURSOR_* macros)
	{
	}

//////////////////////////////////////////////////////////////////////////////
// EOF
//////////////////////////////////////////////////////////////////////////////
