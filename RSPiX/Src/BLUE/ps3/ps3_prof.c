/* ps3_prof.c -- ver ps3_prof.h. */

#include <string.h>
#include <sys/systime.h>
#include "ps3_prof.h"
#include "ps3_spu3d.h"
#include "ps3_log.h"

uint64_t g_au64Ps3Prof[PS3_PROF_COUNT];
uint32_t g_au32Ps3ProfN[PS3_PROF_COUNT];

static uint64_t ms_u64Start;
static uint32_t ms_u32Frames;

/* ms por frame de la etapa, en decimas */
static unsigned PerFrame(int iWhat, double dTicksPerMs)
{
	return (unsigned)(g_au64Ps3Prof[iWhat] / dTicksPerMs / ms_u32Frames * 10.0 + 0.5);
}

void PS3_ProfFrame(void)
{
	uint64_t u64Now = PS3_ProfNow();
	double dTicksPerMs, dMs;

	if (ms_u64Start == 0)
	{
		ms_u64Start = u64Now;
		memset(g_au64Ps3Prof, 0, sizeof(g_au64Ps3Prof));
		memset(g_au32Ps3ProfN, 0, sizeof(g_au32Ps3ProfN));
		return;
	}

	ms_u32Frames++;
	dTicksPerMs = sysGetTimebaseFrequency() / 1000.0;
	dMs = (u64Now - ms_u64Start) / dTicksPerMs;

	if (dMs < 10000.0)
		return;

	/* solo si hubo juego (en los menues no hay Update) */
	if (g_au32Ps3ProfN[PS3_PROF_UPDATE] > 0)
	{
		unsigned uFps = (unsigned)(ms_u32Frames * 10000.0 / dMs + 0.5);
		unsigned uFrame = (unsigned)(dMs * 10.0 / ms_u32Frames + 0.5);
		unsigned uUpd = PerFrame(PS3_PROF_UPDATE, dTicksPerMs);
		unsigned uScene = PerFrame(PS3_PROF_SCENE, dTicksPerMs);
		unsigned u2D = PerFrame(PS3_PROF_2D, dTicksPerMs);
		unsigned uAlpha = PerFrame(PS3_PROF_ALPHA, dTicksPerMs);
		unsigned u3D = PerFrame(PS3_PROF_3D, dTicksPerMs);
		unsigned uPres = PerFrame(PS3_PROF_PRESENT, dTicksPerMs);
		unsigned uAudio = PerFrame(PS3_PROF_AUDIO, dTicksPerMs);
		unsigned uKnown = uUpd + uScene + uPres;
		unsigned uRest = uFrame > uKnown ? uFrame - uKnown : 0;

		ps3_logf("[perf] %u.%u fps, frame %u.%u ms: logica %u.%u, escena %u.%u "
			"(2D %u.%u, de eso alfa %u.%u; 3D %u.%u, %u por frame), presentar %u.%u, "
			"resto %u.%u; audio %u.%u (otro hilo)",
			uFps / 10, uFps % 10, uFrame / 10, uFrame % 10, uUpd / 10, uUpd % 10,
			uScene / 10, uScene % 10, u2D / 10, u2D % 10, uAlpha / 10, uAlpha % 10,
			u3D / 10, u3D % 10, g_au32Ps3ProfN[PS3_PROF_3D] / ms_u32Frames,
			uPres / 10, uPres % 10, uRest / 10, uRest % 10, uAudio / 10, uAudio % 10);
		{
			uint32_t u32Jobs, u32Skipped;
			uint64_t u64Busy;
			int iSpus;
			PS3_Spu3D_TakeStats(&u32Jobs, &u64Busy, &iSpus, &u32Skipped);
			if (g_au32Ps3ProfN[PS3_PROF_BAND] > 0)
			{
				unsigned uBand = PerFrame(PS3_PROF_BAND, dTicksPerMs);
				unsigned uBandWait = PerFrame(PS3_PROF_BANDWAIT, dTicksPerMs);
				ps3_logf("[perf] 2D en dos hilos: el segundo %u.%u ms por frame (su franja), "
					"el del juego esperandolo al final %u.%u ms",
					uBand / 10, uBand % 10, uBandWait / 10, uBandWait % 10);
			}
			if (iSpus > 0)
			{
				unsigned uWait = PerFrame(PS3_PROF_SPUWAIT, dTicksPerMs);
				/* el decrementador del SPU va al timebase */
				unsigned uBusy = (unsigned)(u64Busy / dTicksPerMs * 1000.0 / dMs / iSpus + 0.5);
				ps3_logf("[perf] 3D en %d SPU: %u trabajos por frame, SPU ocupados %u.%u%%, "
					"la escena esperandolos %u.%u ms%s",
					iSpus, (unsigned)(u32Jobs / ms_u32Frames), uBusy / 10, uBusy % 10,
					uWait / 10, uWait % 10, u32Skipped ? " (hay triangulos salteados)" : "");
				{
					unsigned uW1 = PerFrame(PS3_PROF_WAIT1, dTicksPerMs);
					unsigned uW2 = PerFrame(PS3_PROF_WAIT2, dTicksPerMs);
					ps3_logf("[perf] sprites 2D que esperaron a un SPU: hilo del juego %u por frame (%u.%u ms), "
						"segundo hilo %u por frame (%u.%u ms)",
						(unsigned)(g_au32Ps3ProfN[PS3_PROF_WAIT1] / ms_u32Frames), uW1 / 10, uW1 % 10,
						(unsigned)(g_au32Ps3ProfN[PS3_PROF_WAIT2] / ms_u32Frames), uW2 / 10, uW2 % 10);
				}
				{
					uint32_t u32N3, u32NA;
					uint64_t u64B3, u64BA;
					double dTicksPerUs = dTicksPerMs / 1000.0;
					PS3_Spu3D_TakeStats2(&u32N3, &u64B3, &u32NA, &u64BA);
					ps3_logf("[perf] SPU por trabajo: 3D %u us (%u por frame), alfa %u us (%u por frame)",
						u32N3 ? (unsigned)(u64B3 / dTicksPerUs / u32N3 + 0.5) : 0, (unsigned)(u32N3 / ms_u32Frames),
						u32NA ? (unsigned)(u64BA / dTicksPerUs / u32NA + 0.5) : 0, (unsigned)(u32NA / ms_u32Frames));
				}
			}
		}
	}
	else
	{
		uint32_t u32Jobs, u32Skipped;
		uint64_t u64Busy;
		int iSpus;
		PS3_Spu3D_TakeStats(&u32Jobs, &u64Busy, &iSpus, &u32Skipped);
		{
			uint32_t u32N3, u32NA;
			uint64_t u64B3, u64BA;
			PS3_Spu3D_TakeStats2(&u32N3, &u64B3, &u32NA, &u64BA);
		}
	}

	ms_u64Start = u64Now;
	ms_u32Frames = 0;
	memset(g_au64Ps3Prof, 0, sizeof(g_au64Ps3Prof));
	memset(g_au32Ps3ProfN, 0, sizeof(g_au32Ps3ProfN));
}
