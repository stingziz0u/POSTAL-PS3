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
//	Bmain.cpp -- PS3: arranque, loop del sistema y apagado.
//
//	El main() del juego (main.cpp) se compila como postal_main() y corre en
//	un hilo propio con 4 MB de stack: el hilo primario de la PS3 tiene el
//	que dice SYS_PROCESS_PARAM (1 MB) y el motor es de 1997, con arrays
//	grandes en el stack (mismo patron que Doom64-PS3).
//
//	Antes de arrancar el juego:
//	  - log en el USRDIR (primera linea: el patch level);
//	  - callback de sysutil, bombeado en cada rspDoSystem() (3.9): sin el,
//	    salir con el boton PS reinicia la consola;
//	  - pad y RSX;
//	  - si faltan los datos del juego, una pantalla que dice que copiar y
//	    donde, y vuelta al XMB con X (3.17).
//
////////////////////////////////////////////////////////////////////////////////

#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include <ppu-types.h>
#include <sys/thread.h>
#include <sys/process.h>
#include <sysutil/sysutil.h>

#include "BLUE/Blue.h"

#include "ps3_log.h"
#include "ps3_pad.h"
#include "ps3_gpu.h"
#include "ps3_font.h"
#include "ps3_debug.h"
#include "ps3_spu3d.h"
#include "ps3_band.h"
#include <sys/systime.h>

// El loader lee esta seccion del ELF para el stack del hilo primario (3.18).
SYS_PROCESS_PARAM(1001, 0x100000);

#define GAME_STACK_SIZE		(4 * 1024 * 1024)

static int16_t ms_sQuit = 0;
static volatile int ms_iExitGame = 0;		// el XMB pidio salir
static volatile int ms_iExiting = 0;		// patch 32: alguien ya esta apagando todo
static volatile int ms_iSysQuit = 0;		// patch 32: que termine el hilo del sistema
static int ms_iSysThreadOk = 0;				// patch 32: SysThread corre (si no, rspDoSystem bombea)

void (*g_pfnPS3SaveOnExit)(void) = NULL;	// game.cpp: guardar POSTAL.INI

extern void Disp_Init(void);
extern void Key_Init(void);
extern void Joy_Init(void);
extern void Time_Init(void);
extern void PS3_Sound_Shutdown(void);

// Lo que hace el GPU en ps3_gpu.c va al log del juego.
extern "C" void PS3_GPU_Log(const char *fmt, ...)
	{
	char buf[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	ps3_log(buf);
	}

//////////////////////////////////////////////////////////////////////////////
// sysutil (3.9).
//////////////////////////////////////////////////////////////////////////////

static void SysutilCallback(u64 status, u64 param, void* userdata)
	{
	(void)param;
	(void)userdata;

	switch (status)
		{
		case SYSUTIL_EXIT_GAME:
			// Lo atiende rspDoSystem() en el hilo del juego, al volver de
			// este callback (ver ExitFromXmb).
			ps3_log("[sysutil] SYSUTIL_EXIT_GAME: saliendo");
			ms_iExitGame = 1;
			ms_sQuit = 1;
			break;

		case SYSUTIL_DRAW_BEGIN:
		case SYSUTIL_DRAW_END:
			// 0x121 / 0x131: el overlay del XMB. Ignorar.
			break;

		default:
			break;
		}
	}

//////////////////////////////////////////////////////////////////////////////
// Pantalla de texto (datos faltantes): 640x480 en 32 bits por el GPU.
//////////////////////////////////////////////////////////////////////////////

#define TXT_W		640
#define TXT_H		480

static void TxtRect(u32* pu32, int x, int y, int w, int h, u32 c)
	{
	int i, j;
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > TXT_W) w = TXT_W - x;
	if (y + h > TXT_H) h = TXT_H - y;
	for (j = 0; j < h; j++)
		for (i = 0; i < w; i++)
			pu32[(y + j) * TXT_W + x + i] = c;
	}

static void TxtString(u32* pu32, int x, int y, const char* psz, u32 c)
	{
	for (; *psz; psz++, x += 8)
		{
		unsigned ch = (unsigned char)*psz;
		int gy, gx;
		if (ch < 32 || ch > 126) ch = '?';
		for (gy = 0; gy < 16; gy++)
			{
			unsigned bits = ps3_font8x16[ch - 32][gy];
			for (gx = 0; gx < 8; gx++)
				if (bits & (0x80u >> gx))
					TxtRect(pu32, x + gx, y + gy, 1, 1, c);
			}
		}
	}

static void ShowTextScreen(const char* pszTitle, const char* const* ppszLines, int iLines)
	{
	static u32 au32Img[TXT_W * TXT_H];
	int i, y;

	TxtRect(au32Img, 0, 0, TXT_W, TXT_H, 0xff000000);
	y = 80;
	TxtString(au32Img, (TXT_W - (int)strlen(pszTitle) * 8) / 2, y, pszTitle, 0xffd02020);
	y += 48;
	for (i = 0; i < iLines; i++)
		{
		if (ppszLines[i])
			TxtString(au32Img, 40, y, ppszLines[i], 0xffe0e0e0);
		y += 24;
		}

	GPU_SetScreen(TXT_W, TXT_H, 4, 3);
	GPU_SetFit(90);
	GPU_SetFilter2D(1);
	GPU_BeginFrame();
	GPU_DrawScreen32(au32Img);
	GPU_EndFrame();
	}

// Muestra el aviso hasta que se apriete X (20 s como maximo) o se salga
// desde el XMB. Se redibuja cada frame: con triple buffer, lo que se dibuja
// una sola vez queda en un buffer y los otros dos quedan viejos (3.54).
static void ErrorScreen(const char* const* ppszLines, int iLines)
	{
	int iFrames = 0;
	int iArmed = 0;		// X tiene que soltarse primero (3.42)

	while (!ms_iExitGame && iFrames < 60 * 20)
		{
		sysUtilCheckCallback();
		PS3_Pad_Frame();
		u16 u16Btn = PS3_Pad_Buttons();
		if (!(u16Btn & PAD_CROSS))
			iArmed = 1;
		else if (iArmed)
			break;

		ShowTextScreen("POSTAL", ppszLines, iLines);
		iFrames++;
		}
	}

//////////////////////////////////////////////////////////////////////////////
// La configuracion sobrevive a las actualizaciones (patch 16): el PKG trae
// POSTAL.DEF (la de fabrica) y no POSTAL.INI, asi que instalar una version
// nueva no pisa la del usuario. Si no hay POSTAL.INI (primera vez, o se
// borro para volver a la de fabrica), se copia POSTAL.DEF.
//////////////////////////////////////////////////////////////////////////////
static void EnsureIni(void)
	{
	struct stat st;
	if (stat(PS3_USRDIR "/POSTAL.INI", &st) == 0)
		{
		ps3_log("[ini] POSTAL.INI del usuario: se conserva");
		return;
		}

	FILE* pfIn = fopen(PS3_USRDIR "/POSTAL.DEF", "rb");
	if (pfIn == NULL)
		{
		ps3_log("[ini] no hay POSTAL.INI ni POSTAL.DEF");
		return;
		}
	FILE* pfOut = fopen(PS3_USRDIR "/POSTAL.INI", "wb");
	if (pfOut == NULL)
		{
		fclose(pfIn);
		ps3_log("[ini] no se pudo crear POSTAL.INI");
		return;
		}
	char acBuf[4096];
	size_t n;
	while ((n = fread(acBuf, 1, sizeof(acBuf), pfIn)) > 0)
		fwrite(acBuf, 1, n, pfOut);
	fclose(pfOut);
	fclose(pfIn);
	ps3_log("[ini] POSTAL.INI nuevo, copiado de POSTAL.DEF (la de fabrica)");
	}

static int DataPresent(void)
	{
	struct stat st;
	static const char* apszNeeded[] =
		{
		PS3_USRDIR "/POSTAL.INI",
		PS3_USRDIR "/res/game/game.sak",
		PS3_USRDIR "/res/shell/shell.sak",
		PS3_USRDIR "/res/cutscene/abstract.bmp",
		PS3_USRDIR "/title/logo2.bmp",
		};
	int i, iOk = 1;

	for (i = 0; i < (int)(sizeof(apszNeeded) / sizeof(apszNeeded[0])); i++)
		{
		if (stat(apszNeeded[i], &st) != 0)
			{
			ps3_logf("[datos] FALTA %s", apszNeeded[i]);
			iOk = 0;
			}
		else
			{
			ps3_logf("[datos] ok %s (%ld bytes)", apszNeeded[i], (long)st.st_size);
			}
		}

	return iOk;
	}

//////////////////////////////////////////////////////////////////////////////
// API de RSPiX.
//////////////////////////////////////////////////////////////////////////////

int16_t rspInitBlue(void)
	{
	ps3_log("[blue] rspInitBlue");

	// Pad y RSX ya los levanto main() (pantalla de error); los dos son
	// idempotentes.
	if (GPU_Init() != 0)
		{
		ps3_log("[blue] FATAL: GPU_Init fallo");
		return -1;
		}

	// Los personajes 3D en los SPU (patch 16); si no, en la PPU.
	PS3_Spu3D_Init();

	Time_Init();
	Disp_Init();
	Key_Init();
	Joy_Init();

	return 0;
	}

void rspKillBlue(void)
	{
	ps3_log("[blue] rspKillBlue: apagando audio, video y pad");

	// Orden: primero el hilo de audio (llama al motor), despues el RSX
	// (3.64: salir sin apagarlo cuelga la consola entera), despues el pad.
	PS3_Band_Stop();
	PS3_Sound_Shutdown();
	PS3_Spu3D_Shutdown();
	GPU_Shutdown();
	PS3_Pad_Shutdown();
	}

//////////////////////////////////////////////////////////////////////////////
// Salida desde el XMB.
//
// Esperar a que el motor salga solo no sirve: en plena partida el loop no
// mira rspGetQuitStatus(), el juego seguia corriendo y a los segundos el
// sistema mataba el proceso con el RSX y el audio activos, y la consola se
// reiniciaba (3.64). Asi que se sale en el momento, desde el hilo del juego
// (no hay otro codigo del motor corriendo en paralelo): se guarda la
// configuracion, se apagan audio, RSX y pad en ese orden, y se termina el
// proceso con sysProcessExit, sin destructores estaticos ni la salida de la
// libc con hilos vivos (3.220).
//////////////////////////////////////////////////////////////////////////////
//
// Patch 32: el XMB se atiende en un hilo propio (SysThread), no solo en
// rspDoSystem(). Si el pedido llegaba mientras el juego cargaba un nivel
// (segundos sin pasar por rspDoSystem), recien se veia al terminar la
// carga, y para entonces el sistema ya estaba cerrando el proceso con el
// RSX y el audio activos: la consola se congelaba. Ahora el hilo del juego
// sale como siempre en su proxima vuelta, y si en 1 s no paso por ahi, sale
// el hilo del sistema; el del juego, si vuelve a rspDoSystem, se queda ahi.
//////////////////////////////////////////////////////////////////////////////
static void ExitFromXmb(int iFromSys)
	{
	if (__sync_lock_test_and_set(&ms_iExiting, 1))
		{
		// Ya sale el otro hilo: este no toca nada mas.
		for (;;)
			usleep(100000);
		}

	ps3_logf("[main] salida desde el XMB (%s): guardo la configuracion y apago",
		iFromSys ? "el juego no la atendio en 1 s, salgo desde el hilo del sistema" : "hilo del juego");
	if (g_pfnPS3SaveOnExit != NULL)
		g_pfnPS3SaveOnExit();

	// El segundo hilo del 2D espera su semaforo: desde el hilo del juego se
	// lo termina (desde el otro podria estar dibujando).
	if (!iFromSys)
		PS3_Band_Stop();
	sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0);

	PS3_Sound_Shutdown();
	PS3_Spu3D_Shutdown();
	GPU_Shutdown();
	PS3_Pad_Shutdown();
	ps3_log("[main] fin (XMB)");
	ps3_log_shutdown();
	sysProcessExit(0);
	}

extern void rspDoSystem(void)
	{
	if (ms_iExiting)
		ExitFromXmb(0);	// la salida ya la hace el hilo del sistema: aca se queda

	rspPresentFrame();

	// La cola de sysutil la bombea SysThread (patch 32); si no se pudo
	// crear, aca como antes (3.9). El hilo del juego sale aca si el XMB lo
	// pidio.
	if (!ms_iSysThreadOk)
		sysUtilCheckCallback();
	if (ms_iExitGame)
		ExitFromXmb(0);
	}

// Patch 32: bombea sysutil cada 20 ms pase lo que pase en el juego (3.9) y,
// si el XMB pidio salir y el hilo del juego no lo atendio en 1 s, sale.
static void SysThread(void* arg)
	{
	(void)arg;
	u64	u64Asked	= 0;
	while (!ms_iSysQuit)
		{
		if (!ms_iExiting)
			sysUtilCheckCallback();
		if (ms_iExitGame && !ms_iExiting)
			{
			u64	u64Now	= sysGetSystemTime();	// us
			if (u64Asked == 0)
				u64Asked	= u64Now;
			else if (u64Now - u64Asked > 1000000)	// 1 s
				ExitFromXmb(1);
			}
		usleep(20000);
		}
	sysThreadExit(0);
	}

extern void rspSetDoSystemMode(	// Returns nothing.
	int16_t sCooperativeLevel)		// In:  One of the RSP_DOSYSTEM_* macros
	{
	(void)sCooperativeLevel;
	}

extern int16_t rspGetQuitStatus(void)				// Returns TRUE if quit detected, FALSE otherwise
	{
	return ms_sQuit;
	}

extern void rspSetQuitStatus(
	int16_t sStatus)										// In:  New status
	{
	// Si el XMB pidio salir, el motor no puede "cancelarlo" (TexEdit, por
	// ejemplo, lo vuelve a 0): hay que salir igual.
	if (ms_iExitGame && sStatus == 0)
		return;
	ms_sQuit = sStatus;
	}

extern int _argc;
extern char **_argv;

extern int rspCommandLine(const char *cmd)
	{
	for (int i = 1; i < _argc; i++)
		{
		const char *arg = _argv[i];
		if (*arg == '-') arg++;
		if (*arg == '-') arg++;
		if (strcasecmp(cmd, arg) == 0)
			return i;
		}
	return 0;
	}

extern void rspPlatformInit(void)
	{
	// Todo lo de la plataforma ya lo hizo main() (abajo).
	}

//////////////////////////////////////////////////////////////////////////////
// Punto de entrada.
//////////////////////////////////////////////////////////////////////////////

extern int postal_main(int argc, char** argv);	// main.cpp

static int ms_argc = 0;
static char** ms_argv = NULL;
static int ms_iGameResult = 0;
static volatile int ms_iGameReturned = 0;	// postal_main volvio por su camino

static void GameThread(void* pArg)
	{
	(void)pArg;
	PS3_Debug_ThreadStart(GAME_STACK_SIZE);
	ps3_logf("[main] hilo del juego: entrando a postal_main (libre %d KB, malloc %d KB)",
		PS3_FreeUserMemKB(), PS3_MallocUsedKB());
	ms_iGameResult = postal_main(ms_argc, ms_argv);
	ms_iGameReturned = 1;
	ps3_logf("[main] postal_main volvio (%d)", ms_iGameResult);
	sysThreadExit(0);
	}

int main(int argc, char** argv)
	{
	ps3_log_init();
	ps3_logf("[main] argc=%d argv[0]=%s", argc, (argc > 0 && argv && argv[0]) ? argv[0] : "(null)");
#if defined(PS3_TEST)
	ps3_log("[main] BUILD DE PRUEBA (PS3_TEST): Dude invencible, todas las armas con municion infinita, armas de un tiro, L3 = nivel siguiente");
#endif

	sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, SysutilCallback, NULL);

	if (PS3_Pad_Init() != 0)
		ps3_log("[main] ioPadInit fallo: sin mando");

	if (GPU_Init() != 0)
		{
		ps3_log("[main] FATAL: GPU_Init fallo, vuelvo al XMB");
		PS3_Pad_Shutdown();
		ps3_log_shutdown();
		sysProcessExit(0);
		}

	EnsureIni();

	if (!DataPresent())
		{
		static const char* apszLines[] =
			{
			"The game data was not found.",
			"",
			"Copy the \"res\" and \"title\" folders of your POSTAL",
			"install (Steam: POSTAL, the free version, or POSTAL",
			"Classic) to:",
			"  /dev_hdd0/game/" PS3_APPID "/USRDIR/",
			"",
			"Details: put an empty logs.txt in USRDIR,",
			"run it again and see USRDIR/postal_log.txt",
			"",
			"Press X to go back to the XMB.",
			};
		ErrorScreen(apszLines, (int)(sizeof(apszLines) / sizeof(apszLines[0])));
		GPU_Shutdown();
		PS3_Pad_Shutdown();
		ps3_log("[main] sin datos: vuelvo al XMB");
		ps3_log_shutdown();
		sysProcessExit(0);
		}

	// El juego en su propio hilo, con un stack grande (ver arriba).
	static char szArg0[] = PS3_USRDIR "/EBOOT.BIN";
	static char* apszArgv[] = { szArg0, NULL };
	ms_argc = 1;
	ms_argv = apszArgv;

	// Patch 32: el hilo que atiende el XMB (prioridad mas alta que el juego:
	// duerme casi siempre, pero tiene que correr aunque el juego no suelte).
	sys_ppu_thread_t tidSys;
	if (sysThreadCreate(&tidSys, SysThread, NULL, 900, 64 * 1024,
		THREAD_JOINABLE, (char*)"postalsys") == 0)
		ms_iSysThreadOk	= 1;
	else
		ps3_log("[main] no se pudo crear el hilo del sistema: el XMB se atiende en el juego");

	sys_ppu_thread_t tid;
	u64 u64Exit = 0;
	if (sysThreadCreate(&tid, GameThread, NULL, 1000, GAME_STACK_SIZE,
		THREAD_JOINABLE, (char*)"postal") != 0)
		{
		ps3_log("[main] FATAL: no se pudo crear el hilo del juego");
		GPU_Shutdown();
		PS3_Pad_Shutdown();
		ps3_log_shutdown();
		sysProcessExit(0);
		}

	s32 sJoin = sysThreadJoin(tid, &u64Exit);

	if (ms_iSysThreadOk)
		{
		u64 u64SysExit = 0;
		ms_iSysQuit	= 1;
		sysThreadJoin(tidSys, &u64SysExit);
		ms_iSysThreadOk	= 0;
		}
	sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0);

	// En la PS3 un crash del hilo del juego no mata el proceso: el join
	// vuelve y el main thread puede dejar el rastro en el log (3.201).
	if (!ms_iGameReturned)
		{
		ps3_logf("[main] EL HILO DEL JUEGO MURIO (join=%d, exit=0x%llx)",
			(int)sJoin, (unsigned long long)u64Exit);
		PS3_Debug_Dump("murio el hilo del juego");
		}

	// rspKillBlue() ya apago todo si el juego salio por su camino; si no
	// (error de arranque antes de rspInitBlue), se apaga aca. Todo es
	// idempotente.
	PS3_Sound_Shutdown();
	PS3_Spu3D_Shutdown();
	GPU_Shutdown();
	PS3_Pad_Shutdown();

	ps3_log("[main] fin");
	ps3_log_shutdown();

	// Sin la salida de la libc (destructores estaticos del juego, stdio) con
	// lo que haya quedado vivo: directo al XMB (3.220).
	sysProcessExit(0);
	return 0;
	}

//////////////////////////////////////////////////////////////////////////////
// EOF
//////////////////////////////////////////////////////////////////////////////
