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
//	Bsound.cpp -- PS3: salida de audio por un puerto de libaudio.
//
//	El motor (RMix) funciona como con SDL: le da a la capa un callback que
//	llena un buffer con la mezcla en el formato pedido (22050 Hz, 16 bits,
//	mono con los datos de Steam), y la capa lo llama desde su hilo de audio.
//	rspLockSound()/rspUnlockSound() son el SDL_LockAudio() de antes.
//
//	El puerto de la PS3 es siempre 48000 Hz, estereo, float32 (3.7), en
//	bloques de 256 muestras. Este hilo pide la mezcla al motor de a pedazos,
//	la remuestrea (lineal, posicion de 64 bits: 3.40) y la escribe en los
//	bloques del puerto. Reglas del resumen de traspaso que se aplican:
//	  - un solo puerto (3.5) y el ritual completo, con audioPortStart (3.6);
//	  - en cada despertar se mira el bloque que suena y se llena hasta 4
//	    adelante, tambien en el timeout (3.41); prioridad 500 (< 1000);
//	  - el lock es "recursivo a mano" (duenio + profundidad) sobre un mutex
//	    simple: el recursivo de lv2 dio problemas (3.32);
//	  - al apagar no se destruye el mutex (3.8);
//	  - DC blocker en la salida (3.79).
//
////////////////////////////////////////////////////////////////////////////////

#include <string.h>

#include <sys/thread.h>
#include <sys/mutex.h>
#include <sys/event_queue.h>
#include <audio/audio.h>

#include "Blue.h"
#include "ps3_log.h"
#include "ps3_prof.h"

#define SET(ptr, val)		( ((ptr) != NULL) ? *(ptr) = (val) : 0)

#define OUT_RATE		48000
#define OUT_BLOCK		AUDIO_BLOCK_SAMPLES		// 256 muestras por bloque
#define BLOCKS_AHEAD	4
#define SRC_CHUNK		512						// muestras por pedido al motor

//////////////////////////////////////////////////////////////////////////////
// Lock "recursivo a mano" (3.32).
//////////////////////////////////////////////////////////////////////////////

static sys_mutex_t		ms_mtx;
static int				ms_iMtxOk = 0;
static volatile sys_ppu_thread_t ms_tOwner = 0;
static volatile int		ms_iDepth = 0;

static void SndLockInit(void)
	{
	if (ms_iMtxOk) return;
	sys_mutex_attr_t a;
	memset(&a, 0, sizeof(a));
	a.attr_protocol  = SYS_MUTEX_PROTOCOL_PRIO;
	a.attr_recursive = SYS_MUTEX_ATTR_NOT_RECURSIVE;
	a.attr_pshared   = SYS_MUTEX_ATTR_NOT_PSHARED;
	a.attr_adaptive  = SYS_MUTEX_ATTR_NOT_ADAPTIVE;
	strcpy(a.name, "pstsnd");
	ms_iMtxOk = (sysMutexCreate(&ms_mtx, &a) == 0);
	}

static void SndLock(void)
	{
	if (!ms_iMtxOk) return;
	sys_ppu_thread_t tSelf;
	sysThreadGetId(&tSelf);
	if (ms_iDepth > 0 && ms_tOwner == tSelf)
		{
		ms_iDepth++;
		return;
		}
	sysMutexLock(ms_mtx, 0);
	ms_tOwner = tSelf;
	ms_iDepth = 1;
	}

static void SndUnlock(void)
	{
	if (!ms_iMtxOk) return;
	sys_ppu_thread_t tSelf;
	sysThreadGetId(&tSelf);
	if (ms_iDepth <= 0 || ms_tOwner != tSelf)
		return;		// no es nuestro: no tocar
	if (--ms_iDepth == 0)
		{
		ms_tOwner = 0;
		sysMutexUnlock(ms_mtx);
		}
	}

//////////////////////////////////////////////////////////////////////////////
// Estado.
//////////////////////////////////////////////////////////////////////////////

// Modo pedido por el motor.
static RSP_SND_CALLBACK	ms_callback = NULL;		// NULL = silencio
static uint32_t			ms_ulUser = 0;
static int32_t			ms_lRate = 0;
static int32_t			ms_lBits = 0;
static int32_t			ms_lChannels = 0;
static int32_t			ms_lCurBufTime = 0;
static int32_t			ms_lMaxBufTime = 0;
static volatile int		ms_iPaused = 0;

// Puerto e hilo.
static u32					ms_u32Port = 0;
static audioPortConfig		ms_cfg;
static sys_event_queue_t	ms_queue;
static sys_ipc_key_t		ms_key;
static sys_ppu_thread_t		ms_tid;
static volatile int			ms_iQuit = 0;
static int					ms_iPortOk = 0;
static u64					ms_u64Last = 0;		// ultimo bloque escrito

// Remuestreo: pedazo actual del motor, ya en float.
static U8		ms_au8Raw[SRC_CHUNK * 2 * 2];	// lo que llena el callback
static float	ms_afSrcL[SRC_CHUNK + 1];		// +1: la muestra anterior
static float	ms_afSrcR[SRC_CHUNK + 1];
static int		ms_iSrcLen = 0;					// muestras validas (sin la +1)
static u64		ms_u64Pos = 0;					// posicion 32.32 dentro del pedazo
static u64		ms_u64Step = 0;					// (rate << 32) / 48000
static float	ms_fLastL = 0.0f, ms_fLastR = 0.0f;

// DC blocker (3.79).
static float	ms_fDcX1L = 0.0f, ms_fDcY1L = 0.0f, ms_fDcX1R = 0.0f, ms_fDcY1R = 0.0f;

static uint32_t	ms_ulUnderruns = 0;

//////////////////////////////////////////////////////////////////////////////
// Pide el proximo pedazo al motor (con el lock tomado por quien llama).
// Devuelve 0 si no hay mezcla (silencio).
//////////////////////////////////////////////////////////////////////////////

static int FetchChunk(void)
	{
	if (ms_callback == NULL || ms_iPaused || ms_lRate <= 0)
		return 0;

	const int iBytesPerSample = (ms_lBits == 8) ? 1 : 2;
	const int iFrameBytes = iBytesPerSample * ms_lChannels;
	const int32_t lSize = SRC_CHUNK * iFrameBytes;

	// Como la version de SDL: el buffer llega en cero y el motor mezcla encima.
	memset(ms_au8Raw, (ms_lBits == 8) ? 0x80 : 0, lSize);
	ms_callback(ms_au8Raw, lSize, 0, &ms_ulUser);

	// La muestra anterior queda adelante para interpolar entre pedazos.
	ms_afSrcL[0] = ms_fLastL;
	ms_afSrcR[0] = ms_fLastR;

	int i;
	if (ms_lBits == 8)
		{
		const U8* p = ms_au8Raw;
		for (i = 0; i < SRC_CHUNK; i++)
			{
			float l = ((int)p[0] - 128) * (1.0f / 128.0f);
			float r = (ms_lChannels == 2) ? ((int)p[1] - 128) * (1.0f / 128.0f) : l;
			ms_afSrcL[i + 1] = l;
			ms_afSrcR[i + 1] = r;
			p += iFrameBytes;
			}
		}
	else
		{
		// 16 bits en el orden nativo (big-endian): RMix mezcla en S16 nativo.
		const S16* p = (const S16*)ms_au8Raw;
		for (i = 0; i < SRC_CHUNK; i++)
			{
			float l = (float)p[0] * (1.0f / 32768.0f);
			float r = (ms_lChannels == 2) ? (float)p[1] * (1.0f / 32768.0f) : l;
			ms_afSrcL[i + 1] = l;
			ms_afSrcR[i + 1] = r;
			p += ms_lChannels;
			}
		}

	ms_fLastL = ms_afSrcL[SRC_CHUNK];
	ms_fLastR = ms_afSrcR[SRC_CHUNK];
	ms_iSrcLen = SRC_CHUNK;
	return 1;
	}

//////////////////////////////////////////////////////////////////////////////
// Llena un bloque del puerto (256 muestras estereo float).
//////////////////////////////////////////////////////////////////////////////

static void FillBlock(float* pfDst)
	{
	int i;
	uint64_t u64Ps3Prof = PS3_ProfNow();

	SndLock();

	int iHave = (ms_callback != NULL && !ms_iPaused && ms_u64Step != 0);

	for (i = 0; i < OUT_BLOCK; i++)
		{
		float l = 0.0f, r = 0.0f;

		if (iHave)
			{
			// Indice entero y fraccion de la posicion 32.32 en el pedazo.
			u64 u64Idx = ms_u64Pos >> 32;
			if ((int)u64Idx >= ms_iSrcLen)
				{
				if (!FetchChunk())
					{
					// Sin mezcla (modo cortado o en pausa): el proximo
					// arranca con un pedazo nuevo, no con el viejo.
					iHave = 0;
					ms_u64Pos = 0;
					ms_iSrcLen = 0;
					}
				else
					{
					ms_u64Pos -= ((u64)SRC_CHUNK << 32);
					if ((s64)ms_u64Pos < 0) ms_u64Pos = 0;
					u64Idx = ms_u64Pos >> 32;
					}
				}

			if (iHave)
				{
				float fFrac = (float)(uint32_t)(ms_u64Pos & 0xffffffffu) * (1.0f / 4294967296.0f);
				// afSrc[0] es la ultima muestra del pedazo anterior.
				float a = ms_afSrcL[u64Idx], b = ms_afSrcL[u64Idx + 1];
				l = a + (b - a) * fFrac;
				a = ms_afSrcR[u64Idx]; b = ms_afSrcR[u64Idx + 1];
				r = a + (b - a) * fFrac;
				ms_u64Pos += ms_u64Step;
				}
			}

		// DC blocker (3.79).
		float yl = l - ms_fDcX1L + 0.999f * ms_fDcY1L;
		ms_fDcX1L = l; ms_fDcY1L = yl;
		float yr = r - ms_fDcX1R + 0.999f * ms_fDcY1R;
		ms_fDcX1R = r; ms_fDcY1R = yr;

		pfDst[i * 2 + 0] = yl;
		pfDst[i * 2 + 1] = yr;
		}

	SndUnlock();
	PS3_ProfAdd(PS3_PROF_AUDIO, u64Ps3Prof);
	}

//////////////////////////////////////////////////////////////////////////////
// Hilo de audio (3.41).
//////////////////////////////////////////////////////////////////////////////

static void AudioThread(void* pArg)
	{
	sys_event_t ev;
	(void)pArg;

	while (!ms_iQuit)
		{
		// Timeout de 20 ms: tambien se llena si se perdio un aviso.
		sysEventQueueReceive(ms_queue, &ev, 20 * 1000);
		if (ms_iQuit) break;

		u64 u64Playing = *(volatile u64*)(u64)ms_cfg.readIndex;
		u64 u64N = ms_cfg.numBlocks;

		// Bloques en cola delante del que suena (el ring es circular).
		u64 u64Ahead = (ms_u64Last + u64N - u64Playing) % u64N;
		if (ms_u64Last == u64Playing || u64Ahead > BLOCKS_AHEAD)
			{
			// Resincronizar: el escritor quedo detras del lector.
			ms_u64Last = u64Playing;
			u64Ahead = 0;
			ms_ulUnderruns++;
			}

		while (u64Ahead < BLOCKS_AHEAD)
			{
			u64 u64Next = (ms_u64Last + 1) % u64N;
			float* pfDst = (float*)(u64)ms_cfg.audioDataStart
				+ u64Next * OUT_BLOCK * ms_cfg.channelCount;
			FillBlock(pfDst);
			ms_u64Last = u64Next;
			u64Ahead++;
			}
		}

	sysThreadExit(0);
	}

static int AudioStart(void)
	{
	if (ms_iPortOk) return 0;

	audioPortParam p;
	s32 r = audioInit();
	if (r != 0)
		{
		ps3_logf("[snd] audioInit fallo (%d)", (int)r);
		return -1;
		}

	memset(&p, 0, sizeof(p));
	p.numChannels = AUDIO_PORT_2CH;
	p.numBlocks   = AUDIO_BLOCK_16;
	p.attrib      = 0;
	p.level       = 1.0f;
	r = audioPortOpen(&p, &ms_u32Port);
	if (r != 0)
		{
		ps3_logf("[snd] audioPortOpen fallo (%d)", (int)r);
		audioQuit();
		return -1;
		}

	audioGetPortConfig(ms_u32Port, &ms_cfg);
	audioCreateNotifyEventQueue(&ms_queue, &ms_key);
	audioSetNotifyEventQueue(ms_key);
	sysEventQueueDrain(ms_queue);
	memset((void*)(u64)ms_cfg.audioDataStart, 0, ms_cfg.portSize);
	audioPortStart(ms_u32Port);
	ms_u64Last = *(volatile u64*)(u64)ms_cfg.readIndex;
	ms_iPortOk = 1;

	ms_iQuit = 0;
	if (sysThreadCreate(&ms_tid, AudioThread, NULL, 500, 64 * 1024, THREAD_JOINABLE, (char*)"pstsnd") != 0)
		{
		ps3_logf("[snd] no se pudo crear el hilo de audio");
		audioPortStop(ms_u32Port);
		audioRemoveNotifyEventQueue(ms_key);
		audioPortClose(ms_u32Port);
		sysEventQueueDestroy(ms_queue, 0);
		audioQuit();
		ms_iPortOk = 0;
		return -1;
		}

	ps3_logf("[snd] puerto %u listo: %u bloques, %u canales, %d Hz",
		(unsigned)ms_u32Port, (unsigned)ms_cfg.numBlocks, (unsigned)ms_cfg.channelCount, OUT_RATE);
	return 0;
	}

// Lo llama rspKillBlue() (Bmain.cpp) al salir: una sola vez.
extern void PS3_Sound_Shutdown(void)
	{
	u64 u64Rv;
	if (!ms_iPortOk) return;

	SndLock();
	ms_callback = NULL;
	SndUnlock();

	ms_iQuit = 1;
	sysThreadJoin(ms_tid, &u64Rv);
	audioPortStop(ms_u32Port);
	audioRemoveNotifyEventQueue(ms_key);
	audioPortClose(ms_u32Port);
	sysEventQueueDestroy(ms_queue, 0);
	audioQuit();
	ms_iPortOk = 0;
	ps3_logf("[snd] audio cerrado (%u resincronizaciones)", (unsigned)ms_ulUnderruns);
	// el mutex NO se destruye (3.8)
	}

//////////////////////////////////////////////////////////////////////////////
// API de RSPiX.
//////////////////////////////////////////////////////////////////////////////

extern int16_t rspSetSoundOutMode(				// Returns 0 if successfull, non-zero otherwise
	int32_t lSampleRate,								// In:  Sample rate
	int32_t lBitsPerSample,							// In:  Bits per sample
	int32_t lChannels,								// In:  Channels (mono = 1, stereo = 2)
	int32_t lCurBufferTime,							// In:  Current buffer time (in ms.)
	int32_t lMaxBufferTime,							// In:  Maximum buffer time (in ms.)
	RSP_SND_CALLBACK callback,					// In:  Callback function
	uint32_t ulUser)									// In:  User-defined value to pass to callback
	{
	ps3_logf("[snd] rspSetSoundOutMode(%d Hz, %d bits, %d canales, buffer %d/%d ms)",
		(int)lSampleRate, (int)lBitsPerSample, (int)lChannels,
		(int)lCurBufferTime, (int)lMaxBufferTime);

	if ((lChannels < 1) || (lChannels > 2))
		{
		TRACE("rspSetSoundOutMode(): Must be 1 or 2 channels.\n");
		return BLU_ERR_NOT_SUPPORTED;
		}

	if (lBitsPerSample != 8 && lBitsPerSample != 16)
		{
		TRACE("rspSetSoundOutMode(): Format must be 8 or 16 bit.\n");
		return BLU_ERR_NOT_SUPPORTED;
		}

	if (lSampleRate < 4000 || lSampleRate > OUT_RATE)
		{
		TRACE("rspSetSoundOutMode(): Unsupported rate.\n");
		return BLU_ERR_NOT_SUPPORTED;
		}

	if (rspCommandLine("nosound"))
		return BLU_ERR_NO_DEVICE;

	SndLockInit();

	if (AudioStart() != 0)
		return BLU_ERR_NO_DEVICE;

	SndLock();
	ms_lRate = lSampleRate;
	ms_lBits = lBitsPerSample;
	ms_lChannels = lChannels;
	ms_lCurBufTime = lCurBufferTime;
	ms_lMaxBufTime = lMaxBufferTime;
	ms_ulUser = ulUser;
	ms_u64Step = ((u64)lSampleRate << 32) / OUT_RATE;
	ms_u64Pos = 0;
	ms_iSrcLen = 0;			// el primer bloque pide un pedazo nuevo
	ms_fLastL = ms_fLastR = 0.0f;
	ms_iPaused = 0;
	ms_callback = callback;
	SndUnlock();

	return 0;
	}

extern int16_t rspGetSoundOutMode(				// Returns 0 if successfull, non-zero otherwise
	int32_t* plSampleRate,							// Out: Sample rate or -1 (unless NULL)
	int32_t* plBitsPerSample,				// Out: Bits per sample or -1 (unless NULL)
	int32_t* plChannels,					// Out: Channels (mono=1, stereo=2) or -1 (unless NULL)
	int32_t* plCurBufferTime,				// Out: Current buffer time or -1 (unless NULL)
	int32_t* plMaxBufferTime)			// Out: Maximum buffer time or -1 (unless NULL)
	{
	SET(plSampleRate, ms_lRate);
	SET(plBitsPerSample, ms_lBits);
	SET(plChannels, ms_lChannels);
	SET(plCurBufferTime, ms_lCurBufTime);
	SET(plMaxBufferTime, ms_lMaxBufTime);
	return 0;
	}

extern void rspSetSoundOutBufferTime(
	int32_t lCurBufferTime)						// In:  New buffer time
	{
	ms_lCurBufTime = lCurBufferTime;
	}

extern void rspKillSoundOutMode(void)
	{
	// El puerto queda abierto (un solo duenio, 3.5): solo se corta la mezcla.
	SndLock();
	ms_callback = NULL;
	SndUnlock();
	}

extern int16_t rspClearSoundOut(void)		// Returns 0 on success, non-zero otherwise
	{
	return 0;
	}

extern int16_t rspPauseSoundOut(void)		// Returns 0 on success, non-zero otherwise
	{
	ms_iPaused = 1;
	return 0;
	}

extern int16_t rspResumeSoundOut(void)		// Returns 0 on success, non-zero otherwise
	{
	ms_iPaused = 0;
	return 0;
	}

extern int16_t rspIsSoundOutPaused(void)	// Returns TRUE if paused, FALSE otherwise
	{
	if (ms_callback == NULL)
		return TRUE;
	return ms_iPaused ? TRUE : FALSE;
	}

extern int32_t rspGetSoundOutPos(void)		// Returns sound output position in bytes
	{
	return 0;
	}

extern int32_t rspGetSoundOutTime(void)		// Returns sound output position in time
	{
	return 0;
	}

extern int32_t rspDoSound(void)
	{
	return 0;
	}

extern void rspLockSound(void)
	{
	SndLock();
	}

extern void rspUnlockSound(void)
	{
	SndUnlock();
	}

//////////////////////////////////////////////////////////////////////////////
// EOF
//////////////////////////////////////////////////////////////////////////////
