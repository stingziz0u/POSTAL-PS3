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

// Igual que GetAxesNew() de la version de SDL: deadzone radial por stick.
static void GetAxesNew(int16_t* out_axis_MoveUpDown, int16_t* out_axis_MoveLeftRight,
	int16_t* out_axis_FireUpDown, int16_t* out_axis_FireLeftRight)
	{
#define DEADZONE_PERCENT 25.f
	const int16_t deadzone = (int16_t)(32767.0f * (DEADZONE_PERCENT / 100.0f));

	int16_t axis_MoveUpDown = StickToSdl(PS3_Pad_RawLeftY());
	int16_t axis_MoveLeftRight = StickToSdl(PS3_Pad_RawLeftX());
	int16_t axis_FireUpDown = StickToSdl(PS3_Pad_RawRightY());
	int16_t axis_FireLeftRight = StickToSdl(PS3_Pad_RawRightX());

	if (axis_MoveUpDown < deadzone && axis_MoveUpDown > -deadzone && axis_MoveLeftRight < deadzone && axis_MoveLeftRight > -deadzone)
		{
		axis_MoveUpDown = 0;
		axis_MoveLeftRight = 0;
		}

	if (axis_FireUpDown < deadzone && axis_FireUpDown > -deadzone && axis_FireLeftRight < deadzone && axis_FireLeftRight > -deadzone)
		{
		axis_FireUpDown = 0;
		axis_FireLeftRight = 0;
		}

	if (out_axis_MoveUpDown) *out_axis_MoveUpDown = axis_MoveUpDown;
	if (out_axis_MoveLeftRight) *out_axis_MoveLeftRight = axis_MoveLeftRight;
	if (out_axis_FireUpDown) *out_axis_FireUpDown = axis_FireUpDown;
	if (out_axis_FireLeftRight) *out_axis_FireLeftRight = axis_FireLeftRight;
	}

static inline double GetStickAngle(int32_t axis_X, int32_t axis_Y)
	{
	double d_Angle = 0.f;
	if (axis_X != 0)
		{
		d_Angle = atan((double)-axis_Y / (double)axis_X) * 180.f / PS3_PI;
		if (axis_X < 0)
			d_Angle -= 180.f;
		}
	else if (axis_Y < 0)
		d_Angle = 90.f;
	else if (axis_Y > 0)
		d_Angle = -90.f;
	else
		d_Angle = 0;

	return d_Angle;
	}

extern void GetDudeVelocity(double* d_Velocity, double* d_Angle)
	{
	int16_t axis_MoveUpDown = ms_ajsCurr[0].axis_MoveUpDown;
	int16_t axis_MoveLeftRight = ms_ajsCurr[0].axis_MoveLeftRight;

	*d_Velocity = sqrt(pow(axis_MoveUpDown, 2) + pow(axis_MoveLeftRight, 2)) / 32768.f;
	if (axis_MoveLeftRight != 0)
		*d_Angle = GetStickAngle(axis_MoveLeftRight, axis_MoveUpDown);
	else
		*d_Angle = 0.f; //!! FIXME (igual que en la version de SDL)
	}

extern bool GetDudeFireAngle(double* d_Angle)
	{
	int16_t axis_FireUpDown = ms_ajsCurr[0].axis_FireUpDown;
	int16_t axis_FireLeftRight = ms_ajsCurr[0].axis_FireLeftRight;

	if (axis_FireLeftRight != 0)
		*d_Angle = GetStickAngle(axis_FireLeftRight, axis_FireUpDown);
	else if (axis_FireUpDown != 0)
		*d_Angle = 0.f; //!! FIXME (igual que en la version de SDL)
	else
		return false;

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
		return;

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
