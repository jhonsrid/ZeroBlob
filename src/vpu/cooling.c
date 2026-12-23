// SPDX-License-Identifier: GPL-2.0-only
#include "cooling.h"
#include "arm.h"
#include "hw.h"
#include "temperature.h"

#define THROTTLED_NOW   (1u << 2)
#define THROTTLED_EVER  (1u << 18)

static bool hot, ever;

void cooling_check(void)
{
    static uint32_t last;
    if (now_us() - last < 1000000)
        return;
    last = now_us();

    uint32_t t;
    bool was = hot;
    if (temperature(&t))                /* if the sensor stops answering, stay as we are */
        hot = t >= COOLING_HOT || (hot && t > COOLING_COOL);
    if (hot != was)
        fw_log("cooling: %u thousandths of a degree, %s\n", (unsigned)t, hot ? "slower" : "full speed");
    if (hot != arm_is_slow())
        arm_slow(hot);
    ever = ever || hot;
}

uint32_t cooling_flags(void)
{
    return (arm_is_slow() ? THROTTLED_NOW : 0) | (ever ? THROTTLED_EVER : 0);
}
