#include "sound.h"
#include "resource.h"
#include <mmsystem.h>

#pragma comment(lib, "winmm.lib")

static HINSTANCE g_inst    = NULL;
static bool      g_enabled = true;

/* Fixed SoundId -> RCDATA resource id table (index by SoundId). */
static const int SOUND_RES[SOUND_COUNT] = {
    IDR_SND_TICK, IDR_SND_LAUNCH, IDR_SND_OPEN, IDR_SND_CLICK
};

void sound_init(HINSTANCE inst) { g_inst = inst; }

void sound_set_enabled(bool enabled) { g_enabled = enabled; }

void sound_play(SoundId id)
{
    if (!g_enabled || !g_inst) return;
    if (id < 0 || id >= SOUND_COUNT) return;

    HRSRC hres = FindResourceW(g_inst, MAKEINTRESOURCEW(SOUND_RES[id]), RT_RCDATA);
    if (!hres) return;
    HGLOBAL hmem = LoadResource(g_inst, hres);
    if (!hmem) return;
    const void *wav = LockResource(hmem);
    if (!wav) return;

    /* SND_MEMORY: play the in-memory WAV image (module resource memory is valid
     * for the life of the process, so the async buffer stays alive).
     * SND_ASYNC: a new call interrupts the prior sound (desired — rapid ticks
     * retrigger cleanly). SND_NODEFAULT: no Windows ding if a resource is missing. */
    PlaySoundW((LPCWSTR)wav, g_inst, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}
