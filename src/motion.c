#include "motion.h"

static float bez(float a, float b, float s)
{
    float u = 1.0f - s;
    return 3.0f * u * u * s * a + 3.0f * u * s * s * b + s * s * s;
}

/* y at x = t on a CSS cubic-bezier. x(s) is monotonic, so bisect for s. */
static float cubic_bezier(float x1, float y1, float x2, float y2, float t)
{
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    float lo = 0.0f, hi = 1.0f;
    for (int i = 0; i < 20; i++) {
        float mid = (lo + hi) * 0.5f;
        if (bez(x1, x2, mid) < t) lo = mid; else hi = mid;
    }
    return bez(y1, y2, (lo + hi) * 0.5f);
}

float motion_ease_out(float t)    { return cubic_bezier(0.22f, 1.0f, 0.36f, 1.0f, t); }
float motion_ease_in_out(float t) { return cubic_bezier(0.42f, 0.0f, 0.58f, 1.0f, t); }

float motion_toggle(float t)
{
    const float over = 1.0f / 14.66f;   /* 1px past a 14.66px travel */
    if (t < 0.55f) return (1.0f + over) * cubic_bezier(0.34f, 1.35f, 0.64f, 1.0f, t / 0.55f);
    if (t < 0.8f)  return 1.0f + over * (1.0f - cubic_bezier(0.34f, 1.35f, 0.64f, 1.0f, (t - 0.55f) / 0.25f));
    return 1.0f;
}

float motion_progress(DWORD start, DWORD dur, DWORD now)
{
    DWORD elapsed = now - start;   /* unsigned: survives the tick wrapping */
    return elapsed >= dur ? 1.0f : (float)elapsed / (float)dur;
}

float motion_value(const MotionTween *tw, DWORD now)
{
    float t = motion_progress(tw->start, tw->dur, now);
    if (t >= 1.0f) return tw->to;
    return tw->from + (tw->to - tw->from) * motion_ease_out(t);
}

bool motion_done(const MotionTween *tw, DWORD now)
{
    return motion_progress(tw->start, tw->dur, now) >= 1.0f;
}

void motion_to(MotionTween *tw, float to, DWORD now, DWORD dur)
{
    tw->from  = motion_value(tw, now);
    tw->to    = to;
    tw->start = now;
    tw->dur   = dur;
}

DWORD motion_duration(DWORD ms)
{
    BOOL on = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
    return on ? ms : 0;
}
