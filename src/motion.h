#ifndef FREN_MOTION_H
#define FREN_MOTION_H

#include <windows.h>
#include <stdbool.h>

/* UI motion tokens and tweens. Zero-initialised tweens rest at 0. */
#define MOTION_FADE_IN_MS    150
#define MOTION_FADE_OUT_MS   100
#define MOTION_OPEN_MS       250   /* dropdown grows */
#define MOTION_CLOSE_MS      150   /* dropdown shrinks */
#define MOTION_SECTION_OPEN_MS  300   /* a section of the list unfolds, the other one folds */
#define MOTION_SECTION_CLOSE_MS 200   /* back to both */
#define MOTION_SELECT_MS     250   /* highlight slide */
#define MOTION_PAGE_MS       250   /* a settings page slides in */
#define MOTION_ICON_SWAP_MS  250
#define MOTION_BROWSE_MS     120   /* next/previous match */
#define MOTION_TEXT_SWAP_MS  300   /* old text out, new text in: half each */
#define MOTION_PROGRESS_MS   400   /* progress bar catches up */
#define MOTION_HOVER_IN_MS   120
#define MOTION_HOVER_OUT_MS  200
#define MOTION_TOGGLE_MS     350
#define MOTION_TOGGLE_LAG_MS  30   /* the knob's back edge starts this much later: it stretches */
#define MOTION_PRESS_MS       80
#define MOTION_RELEASE_MS    150

typedef struct {
    float from, to;
    DWORD start, dur;
} MotionTween;

float motion_ease_out(float t);      /* cubic-bezier(0.22, 1, 0.36, 1) */
float motion_ease_in_out(float t);   /* cubic-bezier(0.42, 0, 0.58, 1) */
/* A toggle knob's way across: a little past the end, then back (transitions.dev "Toggle"). */
float motion_toggle(float t);
float motion_progress(DWORD start, DWORD dur, DWORD now);   /* linear 0..1 */
float motion_value(const MotionTween *tw, DWORD now);       /* eased out */
bool  motion_done(const MotionTween *tw, DWORD now);
/* Retargets from wherever the tween currently is, so interruptions don't jump. */
void  motion_to(MotionTween *tw, float to, DWORD now, DWORD dur);
/* ms, or 0 when Windows "Animation effects" is off. */
DWORD motion_duration(DWORD ms);

#endif /* FREN_MOTION_H */
