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
///////////////////////////////////////////////////////////////////////////////
//
//	Bjoy.cpp -- PS3: el DualShock 3 como el "game controller" de SDL.
//
//	La version de 2015 maneja menus y juego (twin-stick) con la API de
//	game controller de SDL2: botones A/B/X/Y, Back, Start, sticks, gatillos.
//	Aca se arma exactamente el mismo estado desde ioPad (ps3_pad.c), asi el
//	resto del motor no se entera:
//
//	    A = Cruz       B = Circulo    X = Cuadrado   Y = Triangulo
//	    Back = Select  Start = Start  L3/R3          LB = L1   RB = R1
//	    LT = L2        RT = R2        cruceta = DPAD
//
//	(Guide no existe: el boton PS lo maneja el sistema.)
//
//	El jugador 1 siempre tiene el control: ps3_pad.c toma el primer mando
//	conectado y, si se apaga y vuelve (aunque caiga en otro puerto), lo
//	vuelve a tomar.
//
//////////////////////////////////////////////////////////////////////////////

#include <string.h>
#include <math.h>

#include "Blue.h"
#include "ps3_pad.h"

//////////////////////////////////////////////////////////////////////////////
// Macros.
//////////////////////////////////////////////////////////////////////////////
#define NUM_JOYSTICKS	2

// For simplicity of CHECK_AXIS_* macros, define RSP macros that match the
// rest of the axes' naming convention.
#define RSP_JOY_R_POS	RSP_JOY_W_POS
#define RSP_JOY_R_NEG	RSP_JOY_W_NEG

// Middle area of joystick that's ignored (igual que en SDL).
#define MID_THRESHOLD_PERCENT	((float)20)	// In % (e.g., 25 would be 25%).

#define SET(p, val)	(p ? *p = val : val)

#define PS3_PI	3.14159265358979323846

//////////////////////////////////////////////////////////////////////////////
// Types.
//////////////////////////////////////////////////////////////////////////////
typedef struct
	{
	U32	u32Buttons;
	U32	u32Axes;
#if defined(ALLOW_TWINSTICK)
	int16_t axis_MoveUpDown, axis_MoveLeftRight, axis_FireUpDown, axis_FireLeftRight;
#endif
	} JoyState;

//////////////////////////////////////////////////////////////////////////////
// Variables.
//////////////////////////////////////////////////////////////////////////////
static JoyState		ms_ajsCurr[NUM_JOYSTICKS];		// Current joystick state.
static JoyState		ms_ajsPrev[NUM_JOYSTICKS];		// Previous joystick state.

//////////////////////////////////////////////////////////////////////////////
// Funciones.
//////////////////////////////////////////////////////////////////////////////

extern void Joy_Init(void)
	{
	memset(ms_ajsCurr, 0, sizeof(ms_ajsCurr));
	memset(ms_ajsPrev, 0, sizeof(ms_ajsPrev));
	// ioPadInit lo hace rspInitBlue() (Bmain.cpp) antes que esto.
	}

// Stick crudo de la PS3 (0..255, 128 centro) al rango de SDL (-32768..32767,
// Y positivo hacia abajo, igual que en el DualShock).
static inline int16_t StickToSdl(int iRaw)
	{
	int v = (iRaw - 128) * 256;
	if (v > 32767) v = 32767;
	if (v < -32768) v = -32768;
	return (int16_t)v;
	}

static void calcAxis(int16_t val, U32 *bits, const U32 posbit, const U32 negbit)
	{
	const int16_t deadzone = (int16_t) (32767.0f * (MID_THRESHOLD_PERCENT / 100.0f));
	if ((val < 0) && ((-val) > deadzone))
		*bits |= negbit;
	else if ((val > 0) && (val > deadzone))
		*bits |= posbit;
	}

#if defined(ALLOW_TWINSTICK)

// Twin-stick (Postal-PS3). Cambios respecto de la version de SDL, que en
// el DualShock 3 se notaban jugando:
//
//  - Zona muerta RADIAL por stick (la de SDL miraba cada eje por separado:
//    con un eje en el centro exacto, el otro tenia que pasar el 25% solo).
//    Fuera de la zona, la magnitud se reescala a 0..1, asi el empuje suave
//    camina despacio en vez de arrancar al 25%.
//  - El angulo se calcula SIEMPRE que el stick esta fuera de la zona. El
//    original solo lo calculaba si el eje X no era cero ("//!! FIXME"); con
//    X justo en el centro (el DS3 da 128 exacto muy seguido) el angulo
//    quedaba en 0 = derecha: empujar abajo caminaba a la derecha, y el stick
//    derecho apuntando arriba/abajo disparaba a la derecha.

#define PS3_MOVE_DEADZONE	0.20	// fraccion del recorrido
#define PS3_AIM_DEADZONE	0.25

static double ms_dMoveMag = 0.0;		// 0..1 ya reescalada
static double ms_dMoveAngle = 0.0;
static double ms_dAimMag = 0.0;
static double ms_dAimAngle = 0.0;

static inline double GetStickAngle(double dX, double dY)	// Y positivo = abajo
	{
	// Grados como los espera dude.cpp: 0 = derecha, 90 = arriba.
	return atan2(-dY, dX) * 180.0 / PS3_PI;
	}

// Lee un stick crudo (0..255) y deja magnitud reescalada y angulo.
static void ReadStick(int iRawX, int iRawY, double dDeadzone,
	double* pdMag, double* pdAngle, int16_t* psX, int16_t* psY)
	{
	double dX = (iRawX - 128) / 127.0;
	double dY = (iRawY - 128) / 127.0;
	if (dX > 1.0) dX = 1.0;
	if (dX < -1.0) dX = -1.0;
	if (dY > 1.0) dY = 1.0;
	if (dY < -1.0) dY = -1.0;

	// Los sticks del DS3 no dan un circulo: cada eje satura (0 o 255) bastante
	// antes del borde, asi que empujado a fondo el punto cae en un cuadrado.
	// Cerca de las diagonales los dos ejes quedan al maximo y todo da 45: se
	// siente como 8 direcciones. Cuadrado -> circulo (mapeo de Fong): no toca
	// el centro, saca la "pegada" a las diagonales y deja la magnitud en 0..1.
	{
	double dCx = dX * sqrt(1.0 - dY * dY * 0.5);
	double dCy = dY * sqrt(1.0 - dX * dX * 0.5);
	dX = dCx;
	dY = dCy;
	}

	double dMag = sqrt(dX * dX + dY * dY);
	if (dMag <= dDeadzone)
		{
		*pdMag = 0.0;
		*psX = *psY = 0;
		return;
		}

	double dScaled = (dMag - dDeadzone) / (1.0 - dDeadzone);
	if (dScaled > 1.0) dScaled = 1.0;	// las diagonales del DS3 pasan de 1

	*pdMag = dScaled;
	*pdAngle = GetStickAngle(dX, dY);
	// Para quien todavia mire los ejes (rango de SDL), en la direccion real.
	*psX = (int16_t)(dX / dMag * dScaled * 32767.0);
	*psY = (int16_t)(dY / dMag * dScaled * 32767.0);
	}

static void GetAxesNew(int16_t* out_axis_MoveUpDown, int16_t* out_axis_MoveLeftRight,
	int16_t* out_axis_FireUpDown, int16_t* out_axis_FireLeftRight)
	{
	ReadStick(PS3_Pad_RawLeftX(), PS3_Pad_RawLeftY(), PS3_MOVE_DEADZONE,
		&ms_dMoveMag, &ms_dMoveAngle, out_axis_MoveLeftRight, out_axis_MoveUpDown);
	ReadStick(PS3_Pad_RawRightX(), PS3_Pad_RawRightY(), PS3_AIM_DEADZONE,
		&ms_dAimMag, &ms_dAimAngle, out_axis_FireLeftRight, out_axis_FireUpDown);
	}

extern void GetDudeVelocity(double* d_Velocity, double* d_Angle)
	{
	*d_Velocity = ms_dMoveMag;
	*d_Angle = (ms_dMoveMag > 0.0) ? ms_dMoveAngle : 0.0;
	}

extern bool GetDudeFireAngle(double* d_Angle)
	{
	if (ms_dAimMag <= 0.0)
		return false;

	*d_Angle = ms_dAimAngle;
	return true;
	}

#endif // ALLOW_TWINSTICK

static inline void calcButton(u16 u16Pad, u16 u16Mask, U32 *bits, const U32 posbit)
	{
	if (u16Pad & u16Mask)
		*bits |= posbit;
	}

extern void rspUpdateJoy(int16_t sJoy)
	{
	if (sJoy < 0 || sJoy >= NUM_JOYSTICKS)
		return;

	memcpy(&ms_ajsPrev[sJoy], &ms_ajsCurr[sJoy], sizeof (JoyState));
	memset(&ms_ajsCurr[sJoy], 0, sizeof (JoyState));

	// Solo hay un jugador local: el joystick 1 queda siempre en reposo.
	if (sJoy != 0)
		return;

	// Como SDL_GameControllerUpdate(): leer el mando ahora.
	PS3_Pad_Frame();
	if (!PS3_Pad_Connected())
		{
#if defined(ALLOW_TWINSTICK)
		// Sin mando, el personaje se queda quieto (no sigue con el ultimo
		// empuje).
		ms_dMoveMag = ms_dAimMag = 0.0;
#endif
		return;
		}

#if defined(ALLOW_TWINSTICK)
	GetAxesNew(&ms_ajsCurr[sJoy].axis_MoveUpDown, &ms_ajsCurr[sJoy].axis_MoveLeftRight,
		&ms_ajsCurr[sJoy].axis_FireUpDown, &ms_ajsCurr[sJoy].axis_FireLeftRight);
#endif

	calcAxis(StickToSdl(PS3_Pad_RawLeftX()), &ms_ajsCurr[sJoy].u32Axes, RSP_JOY_X_POS, RSP_JOY_X_NEG);
	calcAxis(StickToSdl(PS3_Pad_RawLeftY()), &ms_ajsCurr[sJoy].u32Axes, RSP_JOY_Y_POS, RSP_JOY_Y_NEG);
	calcAxis(StickToSdl(PS3_Pad_RawRightX()), &ms_ajsCurr[sJoy].u32Axes, RSP_JOY_Z_POS, RSP_JOY_Z_NEG);
	calcAxis(StickToSdl(PS3_Pad_RawRightY()), &ms_ajsCurr[sJoy].u32Axes, RSP_JOY_W_POS, RSP_JOY_W_NEG);

	const u16 u16Pad = PS3_Pad_Buttons();
	U32* pu32 = &ms_ajsCurr[sJoy].u32Buttons;
	calcButton(u16Pad, PAD_CROSS,    pu32, RSP_JOY_BUT_1);	// A
	calcButton(u16Pad, PAD_CIRCLE,   pu32, RSP_JOY_BUT_2);	// B
	calcButton(u16Pad, PAD_SQUARE,   pu32, RSP_JOY_BUT_3);	// X
	calcButton(u16Pad, PAD_TRIANGLE, pu32, RSP_JOY_BUT_4);	// Y
	calcButton(u16Pad, PAD_SELECT,   pu32, RSP_JOY_BUT_5);	// Back
	// RSP_JOY_BUT_6 = Guide: no existe en la PS3.
	calcButton(u16Pad, PAD_START,    pu32, RSP_JOY_BUT_7);	// Start
	calcButton(u16Pad, PAD_L3,       pu32, RSP_JOY_BUT_8);	// stick izquierdo
	calcButton(u16Pad, PAD_R3,       pu32, RSP_JOY_BUT_9);	// stick derecho
	calcButton(u16Pad, PAD_L1,       pu32, RSP_JOY_BUT_10);	// LB
	calcButton(u16Pad, PAD_R1,       pu32, RSP_JOY_BUT_11);	// RB
	calcButton(u16Pad, PAD_UP,       pu32, RSP_JOY_BUT_12);
	calcButton(u16Pad, PAD_DOWN,     pu32, RSP_JOY_BUT_13);
	calcButton(u16Pad, PAD_LEFT,     pu32, RSP_JOY_BUT_14);
	calcButton(u16Pad, PAD_RIGHT,    pu32, RSP_JOY_BUT_15);
	calcButton(u16Pad, PAD_L2,       pu32, RSP_JOY_BUT_16);	// LT
	calcButton(u16Pad, PAD_R2,       pu32, RSP_JOY_BUT_17);	// RT
	}

extern void rspGetJoyState(
	int16_t sJoy,						// In:  Joystick to query.
	U32*	pu32Buttons,			// Out: Buttons that are down, if not NULL.
	U32*	pu32Axes /*= NULL*/)	// Out: Directions that are specificed, if not NULL.
	{
	if (sJoy < 0 || sJoy >= NUM_JOYSTICKS)
		{
		SET(pu32Buttons, 0);
		SET(pu32Axes, 0);
		return;
		}
	SET(pu32Buttons,	ms_ajsCurr[sJoy].u32Buttons);
	SET(pu32Axes,		ms_ajsCurr[sJoy].u32Axes);
	}

extern void rspGetJoyPrevState(
	int16_t sJoy,						// In:  Joystick to query.
	U32*	pu32Buttons,			// Out: Buttons that are down, if not NULL.
	U32*	pu32Axes /*= NULL*/)	// Out: Directions that are specificed, if not NULL.
	{
	if (sJoy < 0 || sJoy >= NUM_JOYSTICKS)
		{
		SET(pu32Buttons, 0);
		SET(pu32Axes, 0);
		return;
		}
	SET(pu32Buttons,	ms_ajsPrev[sJoy].u32Buttons);
	SET(pu32Axes,		ms_ajsPrev[sJoy].u32Axes);
	}

extern int16_t MouseBitfieldToIndex(U32 bitfield)
{
	// Also clunky
	int16_t result;
	if (bitfield & 0x0001)
		result = 1;
	else if (bitfield & 0x0002)
		result = 2;
	else if (bitfield & 0x0004)
		result = 3;
	else if (bitfield & 0x0008)
		result = 4;
	else if (bitfield & 0x0010)
		result = 5;
	else if (bitfield & 0x0020)
		result = 6;
	else if (bitfield & 0x0040)
		result = 7;
	else
		result = 0;

	if (bitfield != 0 || result != 0)
		TRACE("MouseBitfieldToIndex(%i) = %i\n", bitfield, result);

	return result;
}
extern int16_t JoyBitfieldToIndex(U32 bitfield)
{
	// Clunky.
	int16_t result;
	if (bitfield & RSP_JOY_BUT_1)
		result = 1;
	else if (bitfield & RSP_JOY_BUT_2)
		result = 2;
	else if (bitfield & RSP_JOY_BUT_3)
		result = 3;
	else if (bitfield & RSP_JOY_BUT_4)
		result = 4;
	else if (bitfield & RSP_JOY_BUT_5)
		result = 5;
	else if (bitfield & RSP_JOY_BUT_6)
		result = 6;
	else if (bitfield & RSP_JOY_BUT_7)
		result = 7;
	else if (bitfield & RSP_JOY_BUT_8)
		result = 8;
	else if (bitfield & RSP_JOY_BUT_9)
		result = 9;
	else if (bitfield & RSP_JOY_BUT_10)
		result = 10;
	else if (bitfield & RSP_JOY_BUT_11)
		result = 11;
	else if (bitfield & RSP_JOY_BUT_12)
		result = 12;
	else if (bitfield & RSP_JOY_BUT_13)
		result = 13;
	else if (bitfield & RSP_JOY_BUT_14)
		result = 14;
	else if (bitfield & RSP_JOY_BUT_15)
		result = 15;
	else if (bitfield & RSP_JOY_BUT_16)
		result = 16;
	else if (bitfield & RSP_JOY_BUT_17)
		result = 17;
	else if (bitfield & RSP_JOY_BUT_18)
		result = 18;
	else
		// Default
		result = 0;

	if (bitfield != 0 || result != 0)
		TRACE("JoyBitfieldToIndex(%i) = %i\n", bitfield, result);

	return result;
}

extern U32 MouseIndexToBitfield(int16_t index)
{
	// Still clunky
	U32 result;
	if (index == 1)
		result = 0x1;
	else if (index == 2)
		result = 0x2;
	else if (index == 3)
		result = 0x4;
	else if (index == 4)
		result = 0x8;
	else if (index == 5)
		result = 0x10;
	else if (index == 6)
		result = 0x20;
	else if (index == 7)
		result = 0x40;
	else
		result = 0;

	if (index != 0 || result != 0)
		TRACE("MouseIndexToBitfield(%i) = %i\n", index, result);

	return result;
}

extern U32 JoyIndexToBitfield(int16_t index)
{
	// Also clunky.
	U32 result;
	switch (index)
	{
		case 1:
			result = RSP_JOY_BUT_1;
			break;
		case 2:
			result = RSP_JOY_BUT_2;
			break;
		case 3:
			result = RSP_JOY_BUT_3;
			break;
		case 4:
			result = RSP_JOY_BUT_4;
			break;
		case 5:
			result = RSP_JOY_BUT_5;
			break;
		case 6:
			result = RSP_JOY_BUT_6;
			break;
		case 7:
			result = RSP_JOY_BUT_7;
			break;
		case 8:
			result = RSP_JOY_BUT_8;
			break;
		case 9:
			result = RSP_JOY_BUT_9;
			break;
		case 10:
			result = RSP_JOY_BUT_10;
			break;
		case 11:
			result = RSP_JOY_BUT_11;
			break;
		case 12:
			result = RSP_JOY_BUT_12;
			break;
		case 13:
			result = RSP_JOY_BUT_13;
			break;
		case 14:
			result = RSP_JOY_BUT_14;
			break;
		case 15:
			result = RSP_JOY_BUT_15;
			break;
		case 16:
			result = RSP_JOY_BUT_16;
			break;
		case 17:
			result = RSP_JOY_BUT_17;
			break;
		case 18:
			result = RSP_JOY_BUT_18;
			break;
		default:
			result = 0;
			break;
	}

	if (index != 0 || result != 0)
		printf("JoyIndexToBitfield(%i) = %i\n", index, result);

	return result;
}

//////////////////////////////////////////////////////////////////////////////
// EOF
//////////////////////////////////////////////////////////////////////////////
