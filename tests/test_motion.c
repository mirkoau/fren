#include <math.h>
#include <stdio.h>
#include "motion.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("  FAIL %s:%d %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)
#define CLOSE_TO(a, b) (fabsf((a) - (b)) < 0.01f)

int test_motion_run(void)
{
    failures = 0;

    CHECK(motion_ease_out(0.0f) == 0.0f);
    CHECK(motion_ease_out(1.0f) == 1.0f);
    CHECK(motion_ease_out(0.5f) > 0.9f);
    CHECK(CLOSE_TO(motion_ease_in_out(0.5f), 0.5f));

    /* a toggle knob overshoots, but never into the end of its track (3px on a 16px travel) */
    float peak = 0.0f;
    for (int i = 0; i <= 350; i++) peak = fmaxf(peak, motion_toggle(i / 350.0f));
    CHECK(motion_toggle(-0.1f) == 0.0f && motion_toggle(0.0f) == 0.0f && motion_toggle(1.0f) == 1.0f);
    CHECK(peak > 1.05f && peak < 1.0f + 3.0f / 16.0f);

    CHECK(motion_progress(100, 200, 200) == 0.5f);
    CHECK(motion_progress(100, 0, 100) == 1.0f);
    CHECK(motion_progress(0xFFFFFFF0u, 32, 0) == 0.5f);   /* tick wrap */

    MotionTween tw = {0};
    CHECK(motion_value(&tw, 5000) == 0.0f);
    motion_to(&tw, 100.0f, 1000, 200);
    CHECK(motion_value(&tw, 1000) == 0.0f);
    CHECK(motion_value(&tw, 1200) == 100.0f);
    CHECK(motion_done(&tw, 1200) && !motion_done(&tw, 1199));

    /* retarget mid-flight starts where it was */
    float mid = motion_value(&tw, 1050);
    motion_to(&tw, 0.0f, 1050, 200);
    CHECK(CLOSE_TO(motion_value(&tw, 1050), mid));
    CHECK(motion_value(&tw, 1250) == 0.0f);

    printf("[motion] %d failures\n", failures);
    return failures;
}
