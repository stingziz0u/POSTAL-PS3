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
// Organ.cpp
// 
// History:
//		08/05/97 JRD	Started.  Linked in with SampleMaster.h
//
//		08/05/97	JMI	Now calls PurgeSamples() when done playing with the organ.
//							Converted to rspGetKeyStatusArray().
//
//		08/17/97	JMI	The second time you entered the organ, it would exit 
//							right away.
//							Also, now, when you choose 'Back', it goes back.  It
//							used to merely check for the escape key in order to 
//							exit.  Now it actually pumps the menu input so any normal
//							means of exiting a menu will work for this menu as well.
//							This provides a little better user feedback.
//							Also, took out aborting of sounds on exit.  Seemed to
//							abrupt or something.
//
//		08/21/97	JMI	Changed call to Update() to UpdateSystem().
//
//////////////////////////////////////////////////////////////////////////////
//
// Allows a player to play with his organ
//
//////////////////////////////////////////////////////////////////////////////

#include "RSPiX.h"
#ifdef PATHS_IN_INCLUDES
	#include "WishPiX/ResourceManager/resmgr.h"
#else
	#include "resmgr.h"
#endif
#include "SampleMaster.h"
#include "game.h"
#include "update.h"
#include "organ.h"
#include "input.h"

#include <ctype.h>
#include <stdlib.h>

#define OR_BANK_KEY		RSP_SK_TAB

// Set by callback or within PlayWithMyOrgan() to quit.
static int16_t	ms_sContinue;

#if defined(PLATFORM_PS3)
//////////////////////////////////////////////////////////////////////////////
// Sound test con el DS3 (Postal-PS3).
//
// El original toca un sonido por tecla (0-9, A-Z) y cambia de banco con TAB:
// sin teclado no se puede usar. Aca se recorren los sonidos de a uno:
//   Izquierda/Derecha     sonido anterior/siguiente (mantener = repetir)
//   Arriba/Abajo, L1/R1   10 para atras/adelante
//   X                     tocar   Cuadrado: cortar   Triangulo: al azar
//   Circulo/Start/Select  salir
// Las dos lineas de arriba del menu (numero y nombre del archivo) se
// reescriben en el lugar: el menu las crea con el ancho de estos buffers.
//////////////////////////////////////////////////////////////////////////////

#define PS3_ORGAN_LINE_LEN	30

// Llenos de espacios: el ancho del texto del menu sale de aca (menus.cpp).
char g_szPs3OrganLine1[PS3_ORGAN_LINE_LEN + 1]	= "                              ";
char g_szPs3OrganLine2[PS3_ORGAN_LINE_LEN + 1]	= "                              ";

#define PS3_ORGAN_ITEM_LINE1	1
#define PS3_ORGAN_ITEM_LINE2	2

#define PS3_ORGAN_REPEAT_DELAY	350	// ms hasta que empieza a repetir
#define PS3_ORGAN_REPEAT_RATE		70		// ms entre repeticiones

static void Ps3OrganSetLine(int16_t sItem, const char* pszText)
	{
	RGuiItem*	pguiBox	= GetCurrentMenuBox();
	if (pguiBox == NULL)
		return;
	RGuiItem*	pgui	= pguiBox->GetItemFromId(sItem);
	if (pgui == NULL)
		return;

	char	szLine[PS3_ORGAN_LINE_LEN + 1];
	strncpy(szLine, pszText, PS3_ORGAN_LINE_LEN);
	szLine[PS3_ORGAN_LINE_LEN] = '\0';
	pgui->SetText("%s", szLine);
	pgui->Compose();
	}

static void Ps3OrganShow(int16_t sCur, int16_t sNumSounds)
	{
	char	szText[64];
	snprintf(szText, sizeof(szText), "SOUND %d OF %d", sCur + 1, sNumSounds);
	Ps3OrganSetLine(PS3_ORGAN_ITEM_LINE1, szText);

	// Solo el nombre del archivo, en mayusculas (la fuente del menu).
	const char*	pszId	= CSoundCatalogue::ms_ppsmNameList[sCur]->pszId;
	const char*	pszName	= pszId ? pszId : "";
	const char*	pszSlash;
	if ((pszSlash = strrchr(pszName, '/')) != NULL)		pszName = pszSlash + 1;
	if ((pszSlash = strrchr(pszName, '\\')) != NULL)	pszName = pszSlash + 1;
	int16_t	i;
	for (i = 0; pszName[i] != '\0' && pszName[i] != '.' && i < (int16_t)sizeof(szText) - 1; i++)
		szText[i] = (char)toupper((unsigned char)pszName[i]);
	szText[i] = '\0';
	Ps3OrganSetLine(PS3_ORGAN_ITEM_LINE2, szText);

	DoMenuOutput(g_pimScreenBuf);
	rspUpdateDisplay();
	}

void	PlayWithMyOrgan()
	{
	int16_t sNumSounds = CSoundCatalogue::NumSounds();
	if (sNumSounds <= 0)
		return;

	static int16_t	sCur	= 0;	// Se acuerda del ultimo entre visitas.
	if (sCur >= sNumSounds)
		sCur = 0;

	SampleMasterID*	psmLast	= NULL;	// para cortar el que suena
	SampleMaster::SoundInstance	siLast	= 0;
	int16_t	sHeldDir		= 0;
	int32_t	lNextRepeat	= 0;

	ms_sContinue = 1;
	RInputEvent	ie;
	XInputState	xis;

	// Que la X con la que se entro no toque un sonido.
	GetXInputState(&xis);
	Ps3OrganShow(sCur, sNumSounds);

	while (ms_sContinue)
		{
		UpdateSystem();

		GetXInputState(&xis);
		U32	u32Buttons = 0, u32Axes = 0;
		rspGetJoyState(0, &u32Buttons, &u32Axes);

		int16_t	sMove	= 0;

		// Pasos de a 1, con repeticion si se mantiene.
		int16_t	sDir	= 0;
		if ((u32Buttons & RSP_JOY_BUT_15) || (u32Axes & RSP_JOY_X_POS))
			sDir = 1;
		else if ((u32Buttons & RSP_JOY_BUT_14) || (u32Axes & RSP_JOY_X_NEG))
			sDir = -1;

		int32_t	lNow	= rspGetMilliseconds();
		if (sDir == 0)
			sHeldDir = 0;
		else if (sDir != sHeldDir)
			{
			sHeldDir		= sDir;
			sMove			= sDir;
			lNextRepeat	= lNow + PS3_ORGAN_REPEAT_DELAY;
			}
		else if (lNow >= lNextRepeat)
			{
			sMove			= sDir;
			lNextRepeat	= lNow + PS3_ORGAN_REPEAT_RATE;
			}

		// Saltos de a 10.
		if (xis.ButtonState[11] == XInputState::Press || xis.ButtonState[13] == XInputState::Press
			|| xis.AxisState[XINPUT_AXIS_MENUDOWN] == XInputState::Press)
			sMove = 10;
		if (xis.ButtonState[10] == XInputState::Press || xis.ButtonState[12] == XInputState::Press
			|| xis.AxisState[XINPUT_AXIS_MENUUP] == XInputState::Press)
			sMove = -10;

		bool	bPlay	= false;
		if (xis.ButtonState[4] == XInputState::Press)		// Triangulo: al azar
			{
			sCur	= (int16_t)(rand() % sNumSounds);
			bPlay	= true;
			}
		else if (sMove != 0)
			{
			sCur	= (int16_t)((sCur + sMove) % sNumSounds);
			if (sCur < 0)
				sCur += sNumSounds;
			}

		if (sMove != 0 || bPlay)
			Ps3OrganShow(sCur, sNumSounds);

		if (xis.ButtonState[1] == XInputState::Press)		// X: tocar
			bPlay = true;

		if (xis.ButtonState[3] == XInputState::Press)		// Cuadrado: cortar
			{
			AbortAllSamples();
			siLast = 0;
			}

		if (bPlay)
			{
			if (siLast != 0)
				AbortSample(siLast);
			psmLast	= CSoundCatalogue::ms_ppsmNameList[sCur];
			PlaySample(*psmLast, SampleMaster::Unspecified, 255, &siLast);
			}

		// Salir: el menu vuelve atras con su item de cancelar (ESC).
		ie.type	= RInputEvent::None;
		rspGetNextInputEvent(&ie);
		if (xis.ButtonState[2] == XInputState::Press || xis.ButtonState[5] == XInputState::Press
			|| xis.ButtonState[7] == XInputState::Press)
			{
			ie.type	= RInputEvent::Key;
			ie.lKey	= 27;
			ie.sUsed	= FALSE;
			}

		// Sin el mando: X elegiria "EXIT" (ver arriba). El teclado sigue igual.
		DoMenuInput(&ie, 0);

		if (rspGetQuitStatus() )
			{
			ms_sContinue = 0;
			}
		}

	AbortAllSamples();

	// Purge all samples so we increase memory overhead.
	PurgeSamples();

	rspClearAllInputEvents();
	}

#else	// !PLATFORM_PS3

void	PlayWithMyOrgan()
	{
	// only allow certain keys to be active:
	char	acValidKeys[] = "1234567890QWERTYUIOPASDFGHJKLZXCVBNM";
	int16_t	sNumValid = strlen(acValidKeys);
	int16_t sNumSounds = CSoundCatalogue::NumSounds();
	int16_t sNumBanks = (sNumSounds + sNumValid - 1) / sNumValid;

	int16_t sCurBank = 0;
	ms_sContinue = 1;

	U8*	pau8KeyStatus	= rspGetKeyStatusArray();
	RInputEvent	ie;

	// Clear status array.
	memset(pau8KeyStatus, 0, 128);

	// Let's play some noise!
	while (ms_sContinue)
		{
		int16_t i;

		UpdateSystem();

		for (i=0;i<sNumValid;i++)
			{
			if ( pau8KeyStatus[acValidKeys[i]] )
				{
				// he just pressed this key - play the note:
				// Play sample CSoundCatalogue::ms_ppcNameList[
				// i + sNumValid * sCurBank if this isn't bigger
				// than sNumSounds
				int16_t sCurSample = (sNumValid * sCurBank + i) % sNumSounds;
				if (sCurSample < sNumSounds)
					{
					// Play the sample
					PlaySample(
						*CSoundCatalogue::ms_ppsmNameList[sCurSample],
						SampleMaster::Unspecified,
						255);	// initial volume
					}

				// Clear key.
				pau8KeyStatus[acValidKeys[i]]	= 0;
				}
			}

		if (pau8KeyStatus[OR_BANK_KEY]) // switch banks:
			{
			sCurBank++;
			if (sCurBank > sNumBanks)
				{
				sCurBank = 0;
				}

			// Clear key.
			pau8KeyStatus[OR_BANK_KEY]	= 0;
			}

		
		// Get the next input event, if any.
		ie.type	= RInputEvent::None;
		rspGetNextInputEvent(&ie);

		// Process menu input (cancel or choice keys).
		DoMenuInput(&ie, 1);
		// Do menu output (probably none most of the time in this case).
		// ....maybe not necessary since there's
//		DoMenuOutput(g_pimScreenBuf);

		// Draw newest state of menu....maybe not necessary since there's
		// only one option.
//		rspUpdateDisplay();

		if (rspGetQuitStatus() )
			{
			ms_sContinue = 0;
			}
		}

	// End playing samples.
//	AbortAllSamples();

	// Loop until done (if not they won't purge).
//	while (IsSamplePlaying() == true)
		{
//		Update();
		}

	// Purge all samples so we increase memory overhead.
	PurgeSamples();

	rspClearAllInputEvents();
	}

#endif	// PLATFORM_PS3

//////////////////////////////////////////////////////////////////////////////
// Choice callback from menu.
//////////////////////////////////////////////////////////////////////////////
extern bool Organ_MenuChoice(	// Returns true to accept choice, false to deny.
	Menu*	/*pmenuCurrent*/,		// Current menu.
	int16_t	sMenuItem)				// Item chosen.
	{
	if (sMenuItem >= 0)
		{
		ms_sContinue	= FALSE;
		}

	// Audible Feedback.
	if (sMenuItem == -1)
		PlaySample(g_smidMenuItemChange, SampleMaster::UserFeedBack);
	else
		PlaySample(g_smidMenuItemSelect, SampleMaster::UserFeedBack);

	// I'm sure that choice'll be fine.
	return true;
	}

//////////////////////////////////////////////////////////////////////////////
// EOF
//////////////////////////////////////////////////////////////////////////////
