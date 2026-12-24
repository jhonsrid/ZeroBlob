// SPDX-License-Identifier: GPL-2.0-only
/*
 * The method is from Linux: drivers/clk/bcm/clk-bcm2835.c, drivers/pmdomain/bcm/
 * bcm2835-power.c; and for starting the PLL, which Linux leaves partly to the firmware, from
 * lk-overlay: platform/bcm28xx/pll/pll_control.c. The values it arrives at are the ones Broadcom's firmware leaves in the
 * registers (captured with RPIZeroMonitor's regdump).
 */
#include "clocks.h"
#include "hw.h"

#define PASSWORD            0x5A000000u     /* in the top byte of every write to these blocks */

#define PM_HDMI             0x7E100058
#define   PM_HDMI_RSTDR         (1u << 19)
#define   PM_HDMI_LDOPD         (1u << 1)
#define   PM_HDMI_CTRLEN        (1u << 0)

#define CM_HSMCTL           0x7E101088
#define CM_HSMDIV           0x7E10108C
#define   CM_SRC_PLLD_PER       6u          /* 500 MHz */
#define   CM_ENABLE             (1u << 4)
#define   CM_GATE               (1u << 6)
#define   CM_BUSY               (1u << 7)
#define   CM_FRAC               (1u << 9)
#define   HSM_DIVIDER           0x30E0u     /* 3.0547 (12 fraction bits, the top 8 used) */

#define CM_PLLH             0x7E101110
#define   CM_PLLH_LOADPIX       (1u << 0)
#define   CM_PLL_ANARST         (1u << 8)
#define CM_LOCK             0x7E101114
#define   CM_LOCK_PLLH          (1u << 12)

#define A2W_PLLH_DIG0       0x7E102060      /* and 1 to 3 after it */
#define   DIG2_START            0xA8u
#define   DIG3_START            0x42u
#define A2W_PLLH_ANA0       0x7E102070      /* and 1 to 3 after it */
#define A2W_PLLH_CTRL       0x7E102160
#define   PLL_CTRL_PDIV_1       0x1000u
#define   PLL_CTRL_PWRDN        (1u << 16)
#define   PLL_CTRL_PRSTN        (1u << 17)  /* 0 holds the digital half in reset */
#define A2W_PLLH_FRAC       0x7E102260
#define A2W_XOSC_CTRL       0x7E102190
#define   XOSC_CTRL_PLLC        (1u << 0)   /* (Linux and Broadcom's firmware use this for PLLH) */
#define A2W_PLLH_PIX        0x7E102560
#define   PLL_CHANNEL_DISABLE   (1u << 8)

#define XOSC_HZ             19200000u
#define VCO_MIN_HZ          600000000u
#define VCO_MAX_HZ          1750000000u        /* above this it needs a prescaler, not done here */

/* Read, change, and write back with the password (which reads as something else). */
static void update(uint32_t reg, uint32_t clear, uint32_t set)
{
    reg_write(reg, PASSWORD | (((reg_read(reg) & ~clear) | set) & 0xFFFFFF));
}

void hdmi_power_on(void)
{
    update(PM_HDMI, 0, PM_HDMI_RSTDR);
    update(PM_HDMI, 0, PM_HDMI_CTRLEN);
    update(PM_HDMI, PM_HDMI_LDOPD, 0);
    wait_us(200);
    update(PM_HDMI, PM_HDMI_RSTDR, 0);
}

void hdmi_power_off(void)
{
    update(PM_HDMI, 0, PM_HDMI_LDOPD);
    update(PM_HDMI, PM_HDMI_CTRLEN, 0);
}

void hsm_off(void)
{
    update(CM_HSMCTL, CM_ENABLE, 0);
    if (!reg_wait(CM_HSMCTL, CM_BUSY, 0, 1000))
        fw_log("clocks: HSM didn't stop (%08x)\n", (unsigned)reg_read(CM_HSMCTL));
}

bool hsm_running(void) { return reg_read(CM_HSMCTL) & CM_BUSY; }

bool hdmi_powered(void)
{
    return (reg_read(PM_HDMI) & (PM_HDMI_CTRLEN | PM_HDMI_LDOPD)) == PM_HDMI_CTRLEN;
}

bool hsm_on(void)
{
    hsm_off();                              /* the source and divider can't change while it runs */
    reg_write(CM_HSMDIV, PASSWORD | HSM_DIVIDER);
    reg_write(CM_HSMCTL, PASSWORD | CM_FRAC | CM_SRC_PLLD_PER);
    update(CM_HSMCTL, 0, CM_ENABLE | CM_GATE);
    if (!reg_wait(CM_HSMCTL, CM_BUSY, CM_BUSY, 1000)) {
        fw_log("clocks: HSM didn't start (%08x)\n", (unsigned)reg_read(CM_HSMCTL));
        return false;
    }
    return true;
}

/* Bring the PLL's digital half out of reset, once the analogue half has locked. */
static void pll_start_digital(void)
{
    /* As they were the first time: this leaves DIG3 changed. */
    static uint32_t dig[4];
    static bool known;
    for (uint32_t i = 0; i < 4 && !known; i++)
        dig[i] = reg_read(A2W_PLLH_DIG0 + i * 4) & 0xFFFFFF;
    known = true;
    fw_log("clocks: PLLH DIG was %06x %06x %06x %06x\n", (unsigned)dig[0], (unsigned)dig[1],
           (unsigned)dig[2], (unsigned)dig[3]);

    reg_write(A2W_PLLH_DIG0 + 12, PASSWORD | dig[3]);
    reg_write(A2W_PLLH_DIG0 + 8, PASSWORD | (dig[2] & ~DIG2_START));
    reg_write(A2W_PLLH_DIG0 + 4, PASSWORD | dig[1]);
    reg_write(A2W_PLLH_DIG0, PASSWORD | dig[0]);
    update(A2W_PLLH_CTRL, 0, PLL_CTRL_PRSTN);
    reg_write(A2W_PLLH_DIG0 + 12, PASSWORD | dig[3] | DIG3_START);
    reg_write(A2W_PLLH_DIG0 + 8, PASSWORD | dig[2]);
    reg_write(A2W_PLLH_DIG0 + 4, PASSWORD | dig[1]);
    reg_write(A2W_PLLH_DIG0, PASSWORD | dig[0]);
}

bool pixel_clock_on(uint32_t hz)
{
    if (!hz || hz > VCO_MAX_HZ / 10) {
        fw_log("clocks: can't make a pixel clock of %u Hz\n", (unsigned)hz);
        return false;
    }
    /* crystal * multiplier = VCO; VCO / divider / 10 = pixel clock */
    uint32_t divider = 1;
    while (hz * 10 * divider < VCO_MIN_HZ)
        divider++;
    uint32_t vco = hz * 10 * divider;
    uint32_t multiplier = (uint32_t)(((uint64_t)vco << 20) / XOSC_HZ);     /* 20 fraction bits */

    pixel_clock_off();
    update(A2W_XOSC_CTRL, 0, XOSC_CTRL_PLLC);

    /* Loop filter: KA = 2, KI = 2, KP = 6, and no prescaler. Written from 3 down to 0, which
     * sends them to the PLL together. */
    reg_write(A2W_PLLH_ANA0 + 12, PASSWORD);
    reg_write(A2W_PLLH_ANA0 + 8, PASSWORD);
    reg_write(A2W_PLLH_ANA0 + 4, PASSWORD | 6u << 1);
    reg_write(A2W_PLLH_ANA0, PASSWORD | 2u << 22 | 2u << 19);

    reg_write(A2W_PLLH_FRAC, PASSWORD | (multiplier & 0xFFFFF));
    reg_write(A2W_PLLH_CTRL, PASSWORD | multiplier >> 20 | PLL_CTRL_PDIV_1);    /* powered */

    uint32_t lock_before = reg_read(CM_LOCK), start = now_us();
    update(CM_PLLH, CM_PLL_ANARST, 0);
    if (!reg_wait(CM_LOCK, CM_LOCK_PLLH, CM_LOCK_PLLH, 100000)) {
        fw_log("clocks: PLLH didn't lock (lock %08x, control %08x)\n",
               (unsigned)reg_read(CM_LOCK), (unsigned)reg_read(A2W_PLLH_CTRL));
        return false;
    }
    fw_log("clocks: PLLH locked in %u us (locks before: %08x)\n", (unsigned)(now_us() - start),
           (unsigned)lock_before);
    pll_start_digital();

    reg_write(A2W_PLLH_PIX, PASSWORD | divider);        /* also enables this output */
    update(CM_PLLH, 0, CM_PLLH_LOADPIX);
    update(CM_PLLH, CM_PLLH_LOADPIX, 0);
    return true;
}

void pixel_clock_off(void)
{
    update(CM_PLLH, CM_PLLH_LOADPIX, 0);
    update(A2W_PLLH_PIX, 0, PLL_CHANNEL_DISABLE);
    reg_write(CM_PLLH, PASSWORD | CM_PLL_ANARST);
    reg_write(A2W_PLLH_CTRL, PASSWORD | PLL_CTRL_PWRDN);    /* and PRSTN off */
}
