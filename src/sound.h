#ifndef FREN_SOUND_H
#define FREN_SOUND_H

#include <windows.h>
#include <stdbool.h>

typedef enum {
    SOUND_TICK = 0,   /* selection / hover movement */
    SOUND_LAUNCH,     /* launch a result */
    SOUND_OPEN,       /* launcher shown */
    SOUND_CLICK,      /* settings commit action */
    SOUND_COUNT
} SoundId;

void sound_init(HINSTANCE inst);      /* cache module instance for resource loading */
void sound_set_enabled(bool enabled); /* gate; driven by config.sound_effects */
void sound_play(SoundId id);          /* async; no-op if disabled or id out of range */

#endif /* FREN_SOUND_H */
