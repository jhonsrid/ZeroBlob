// SPDX-License-Identifier: GPL-2.0-or-later
/* From Linux: drivers/thermal/broadcom/bcm2835_thermal.c (by Martin Sperl), and the clock from
 * lk-overlay: platform/bcm28xx/temp. */
#include "temperature.h"
#include "hw.h"

#define PASSWORD        0x5A000000u
#define CM_TSENSCTL     0x7E1010E0
#define   CM_CRYSTAL        1u
#define   CM_ENABLE         (1u << 4)
#define   CM_BUSY           (1u << 7)
#define CM_TSENSDIV     0x7E1010E4

#define SENSOR_CONTROL  0x7E212000
#define   SENSOR_RUN        (1u << 1)       /* 0 holds it in reset */
#define   SENSOR_REFERENCE  (1u << 2)       /* 1184 mV */
#define   SENSOR_LIMIT(n)   ((uint32_t)(n) << 8)
#define   SENSOR_RESET_TIME (0xFEu << 18)
#define   SENSOR_REGULATOR  (1u << 26)
#define SENSOR_STATUS   0x7E212004
#define   SENSOR_VALUE      0x3FFu
#define   SENSOR_VALID      (1u << 10)

/* Each step is 0.538 degrees, down from 407. */
#define TOP             407000
#define STEP            538

static void start(void)
{
    reg_write(CM_TSENSCTL, PASSWORD | CM_CRYSTAL);
    reg_wait(CM_TSENSCTL, CM_BUSY, 0, 1000);
    reg_write(CM_TSENSDIV, PASSWORD | 5u << 12);        /* 3.84 MHz; it wants 1.92 to 5 */
    reg_write(CM_TSENSCTL, PASSWORD | CM_CRYSTAL | CM_ENABLE);

    uint32_t v = SENSOR_REFERENCE | SENSOR_REGULATOR | SENSOR_RESET_TIME |
                 SENSOR_LIMIT((TOP - 85000) / STEP);
    reg_write(SENSOR_CONTROL, v);
    reg_write(SENSOR_CONTROL, v | SENSOR_RUN);
}

bool temperature(uint32_t *millidegrees)
{
    if (!(reg_read(SENSOR_CONTROL) & SENSOR_RUN))
        start();
    if (!reg_wait(SENSOR_STATUS, SENSOR_VALID, SENSOR_VALID, 100000))
        return false;
    int32_t t = TOP - STEP * (int32_t)(reg_read(SENSOR_STATUS) & SENSOR_VALUE);
    *millidegrees = t < 0 ? 0 : (uint32_t)t;
    return true;
}
