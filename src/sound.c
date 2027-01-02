#include "sound.h"
#include "resource.h"
#include <mmsystem.h>

#pragma comment(lib, "winmm.lib")

static HINSTANCE     g_inst    = NULL;
static bool          g_enabled = true;
static HANDLE        g_wake    = NULL;
static volatile LONG g_pending = 0;   /* SoundId + 1 of the latest request, 0 = none */

/* Fixed SoundId -> RCDATA resource id table (index by SoundId). */
static const int SOUND_RES[SOUND_COUNT] = {
    IDR_SND_TICK, IDR_SND_LAUNCH, IDR_SND_OPEN, IDR_SND_CLICK
};

static const void *g_wav[SOUND_COUNT];   /* module resource memory, valid for the process */

static DWORD WINAPI sound_proc(LPVOID unused)
{
    (void)unused;
    for (;;) {
        WaitForSingleObject(g_wake, INFINITE);
        LONG id = InterlockedExchange(&g_pending, 0) - 1;
        if (id < 0 || !g_wav[id]) continue;
        /* SND_MEMORY: play the in-memory WAV image (module resource memory is valid
         * for the life of the process, so the async buffer stays alive).
         * SND_ASYNC: a new call interrupts the prior sound (desired — rapid ticks
         * retrigger cleanly). SND_NODEFAULT: no Windows ding if a resource is missing. */
        PlaySoundW((LPCWSTR)g_wav[id], g_inst, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
    }
}

void sound_init(HINSTANCE inst)
{
    if (g_inst) return;
    g_inst = inst;
    for (int i = 0; i < SOUND_COUNT; i++) {
        HRSRC hres = FindResourceW(inst, MAKEINTRESOURCEW(SOUND_RES[i]), RT_RCDATA);
        HGLOBAL hmem = hres ? LoadResource(inst, hres) : NULL;
        g_wav[i] = hmem ? LockResource(hmem) : NULL;
    }
    /* Even an async PlaySoundW can stall its caller for milliseconds (more when the audio
     * device wakes up), so the UI thread only hands the id over. */
    g_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    HANDLE t = g_wake ? CreateThread(NULL, 0, sound_proc, NULL, 0, NULL) : NULL;
    if (t) CloseHandle(t);
    else if (g_wake) {
        CloseHandle(g_wake);
        g_wake = NULL;
    }
}

void sound_set_enabled(bool enabled) { g_enabled = enabled; }

void sound_play(SoundId id)
{
    if (!g_enabled || !g_wake) return;
    if (id < 0 || id >= SOUND_COUNT) return;
    /* Latest wins: a newer sound would interrupt this one within a blip anyway. */
    InterlockedExchange(&g_pending, (LONG)id + 1);
    SetEvent(g_wake);
}
