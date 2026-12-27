// SPDX-License-Identifier: GPL-2.0-only
/*
 * The sequence is from Linux: drivers/gpu/drm/vc4/vc4_hdmi.c and vc4_crtc.c. The timing
 * registers it writes come out the same as Broadcom's firmware's, for 720p and 1080p.
 *
 *   memory -> scaler -> pixel valve 2 (timing) -> HDMI encoder -> PHY -> screen
 */
#include "hdmi.h"
#include "clocks.h"
#include "hw.h"

#define PV_CONTROL          0x7E807000
#define   PV_CONTROL_EN         (1u << 0)
#define   PV_CONTROL_FIFO_CLR   (1u << 1)
#define   PV_CONTROL_CLK_HDMI   (1u << 2)
#define   PV_CONTROL_WAIT_HSTART (1u << 12)
#define   PV_CONTROL_UNDERFLOW  (1u << 13)
#define   PV_CONTROL_CLR_AT_START (1u << 14)
#define   PV_CONTROL_FIFO_LEVEL(n) ((uint32_t)(n) << 15)
#define PV_V_CONTROL        0x7E807004
#define   PV_V_CONTROL_VIDEN    (1u << 0)
#define   PV_V_CONTROL_CONTINUOUS (1u << 1)
#define PV_VSYNCD_EVEN      0x7E807008
#define PV_HORZA            0x7E80700C
#define PV_HORZB            0x7E807010
#define PV_VERTA            0x7E807014
#define PV_VERTB            0x7E807018

#define PV_HACT_ACT         0x7E807030

#define HD_M_CTL            0x7E80800C
#define   M_CTL_ENABLE          (1u << 0)
#define   M_CTL_SW_RST          (1u << 2)
#define HD_VID_CTL          0x7E808038
#define   VID_CTL_ENABLE        (1u << 31)
#define   VID_CTL_UNDERFLOW     (1u << 30)
#define   VID_CTL_FRAME_RESET   (1u << 29)
#define   VID_CTL_VSYNC_LOW     (1u << 28)
#define   VID_CTL_HSYNC_LOW     (1u << 27)
#define   VID_CTL_CLRRGB        (1u << 23)
#define   VID_CTL_BLANKPIX      (1u << 18)
#define   VID_CTL_BLANK_INSERT  (1u << 16)
#define HD_CSC_CTL          0x7E808040
#define   CSC_CTL_ORDER_BGR     (1u << 5)
#define   CSC_CTL_CUSTOM        (3u << 2)
#define   CSC_CTL_RGB2YCC       (1u << 1)
#define   CSC_CTL_ENABLE        (1u << 0)
#define HD_CSC_12_11        0x7E808044      /* and five more after it */

#define HDMI_SW_RESET       0x7E902004
#define HDMI_FIFO_CTL       0x7E90205C
#define   FIFO_CTL_MASTER       (1u << 0)
#define   FIFO_CTL_RECENTER     (1u << 6)
#define   FIFO_CTL_RECENTER_DONE (1u << 14)
#define   FIFO_CTL_WRITABLE     0xEFFFu
#define HDMI_RAM_PACKET_CONFIG 0x7E9020A0
#define   RAM_PACKET_ENABLE     (1u << 16)
#define HDMI_RAM_PACKET_STATUS 0x7E9020A4
#define HDMI_SCHEDULER      0x7E9020C0
#define   SCHEDULER_MODE_HDMI   (1u << 0)
#define   SCHEDULER_HDMI_ACTIVE (1u << 1)
#define   SCHEDULER_IGNORE_VSYNC_PREDICTS (1u << 5)
#define   SCHEDULER_MANUAL_FORMAT (1u << 15)
#define HDMI_HORZA          0x7E9020C4
#define   HORZA_HPOS            (1u << 13)
#define   HORZA_VPOS            (1u << 14)
#define HDMI_HORZB          0x7E9020C8
#define HDMI_VERTA0         0x7E9020CC
#define HDMI_VERTB0         0x7E9020D0
#define HDMI_VERTA1         0x7E9020D4
#define HDMI_VERTB1         0x7E9020D8
#define HDMI_MISC_CONTROL   0x7E9020E4
#define   MISC_PIXEL_REPEAT     (3u << 4)
#define HDMI_PHY_RESET      0x7E9022C0
#define HDMI_PHY_CTL_0      0x7E9022C4
#define   PHY_RNG_PWRDN         (1u << 25)  /* its random numbers, which sound needs */
#define HDMI_PACKET(id)     (0x7E902400u + (id) * 0x24)
#define   PACKET_WORDS          9
#define   PACKET_CONTROL        0           /* the slot for the "general control packet" */
#define   PACKET_AVI            2           /* the picture's infoframe */

#define A2W_HDMI_CTL0       0x7E102080      /* the PHY's drive settings; and 1 to 3 after it */
#define A2W_PASSWORD        0x5A000000u

/* --- the pixel valve --- */

static void pixel_valve_reset(void)
{
    reg_clear(PV_CONTROL, PV_CONTROL_EN);   /* it must be off to be flushed */
    reg_set(PV_CONTROL, PV_CONTROL_FIFO_CLR);
}

static void pixel_valve_setup(const struct video_mode *m)
{
    pixel_valve_reset();
    reg_write(PV_HORZA, (uint32_t)m->h_back << 16 | m->h_sync);
    reg_write(PV_HORZB, (uint32_t)m->h_front << 16 | m->width);
    reg_write(PV_HACT_ACT, m->width);
    reg_write(PV_V_CONTROL, PV_V_CONTROL_CONTINUOUS);
    reg_write(PV_VSYNCD_EVEN, 0);
    reg_write(PV_VERTA, (uint32_t)m->v_back << 16 | m->v_sync);
    reg_write(PV_VERTB, (uint32_t)m->v_front << 16 | m->height);
    /* The level at which it stops asking for pixels: 64 bytes, less 6 pixels on their way
     * from the scaler, less 1, which Linux found to avoid a rare hang. */
    reg_write(PV_CONTROL, PV_CONTROL_FIFO_CLR | PV_CONTROL_FIFO_LEVEL(64 - 3 * 6 - 1) |
                          PV_CONTROL_CLR_AT_START | PV_CONTROL_UNDERFLOW |
                          PV_CONTROL_WAIT_HSTART | PV_CONTROL_CLK_HDMI);
    reg_set(PV_CONTROL, PV_CONTROL_EN);
}

/* --- the encoder --- */

/* How long the resets and enables below get to take effect, in microseconds. With none, and the core faster than
 * 250 MHz, the GPU's processor usually stopped for ever at its next read of one of these registers. With it only
 * after M_CTL_ENABLE, it still did after about 1 start in 350; with all of them, never in 3120 (at 400 MHz). */
#define SETTLE_US           10

static void encoder_reset(void)
{
    reg_write(HD_M_CTL, M_CTL_SW_RST);
    wait_us(SETTLE_US);
    reg_write(HD_M_CTL, 0);
    wait_us(SETTLE_US);
    reg_write(HD_M_CTL, M_CTL_ENABLE);
    wait_us(SETTLE_US);
    reg_write(HDMI_SW_RESET, 3);            /* the core, and format detection */
    wait_us(SETTLE_US);
    reg_write(HDMI_SW_RESET, 0);
    wait_us(SETTLE_US);
}

void hdmi_phy_drive(void)
{
    /* What Broadcom's firmware has, for 720p and 1080p alike. */
    static const uint32_t drive[4] = { 0x430218, 0x010C00, 0x180086, 0x000040 };
    for (int i = 3; i >= 0; i--)
        reg_write(A2W_HDMI_CTL0 + (uint32_t)i * 4, A2W_PASSWORD | drive[i]);
}

static void phy_setup(void)
{
    hdmi_phy_drive();
    reg_write(HDMI_PHY_RESET, 0xFu << 16);
    wait_us(SETTLE_US);
    reg_write(HDMI_PHY_RESET, 0);
    wait_us(SETTLE_US);
    reg_clear(HDMI_PHY_CTL_0, PHY_RNG_PWRDN);
}

static void encoder_timing(const struct video_mode *m)
{
    uint32_t verta = (uint32_t)m->v_sync << 20 | (uint32_t)m->v_front << 13 | m->height;
    reg_write(HDMI_HORZA, (m->h_positive ? HORZA_HPOS : 0) |
                          (m->v_positive ? HORZA_VPOS : 0) | m->width);
    reg_write(HDMI_HORZB, (uint32_t)m->h_back << 20 | (uint32_t)m->h_sync << 10 | m->h_front);
    reg_write(HDMI_VERTA0, verta);
    reg_write(HDMI_VERTA1, verta);
    reg_write(HDMI_VERTB0, m->v_back);
    reg_write(HDMI_VERTB1, m->v_back);
    reg_clear(HDMI_MISC_CONTROL, MISC_PIXEL_REPEAT);
}

struct hdmi_format hdmi_format;

/* Screens take TV modes (those with a number, but for 1) to have black at 16 and white at 235. */
static bool limited(const struct video_mode *m)
{
    return hdmi_format.colours ? hdmi_format.colours == HDMI_COLOURS_LIMITED : m->vic > 1 && !hdmi_format.dvi;
}

static void encoder_colours(const struct video_mode *m)
{
    static const uint32_t squeeze[6] = {
        0x00000000, 0x010006E0, 0x06E00000, 0x01000000, 0x000006E0, 0x01000000,
    };
    uint32_t ctl = CSC_CTL_ORDER_BGR;
    if (limited(m)) {
        ctl |= CSC_CTL_ENABLE | CSC_CTL_RGB2YCC | CSC_CTL_CUSTOM;
        for (uint32_t i = 0; i < 6; i++)
            reg_write(HD_CSC_12_11 + i * 4, squeeze[i]);
    }
    reg_write(HD_CSC_CTL, ctl);
}

static bool send_packet(uint32_t id, const uint32_t words[PACKET_WORDS])
{
    reg_clear(HDMI_RAM_PACKET_CONFIG, 1u << id);
    bool ok = reg_wait(HDMI_RAM_PACKET_STATUS, 1u << id, 0, 100000);
    for (uint32_t i = 0; i < PACKET_WORDS; i++)
        reg_write(HDMI_PACKET(id) + i * 4, words[i]);
    reg_set(HDMI_RAM_PACKET_CONFIG, 1u << id);
    ok = reg_wait(HDMI_RAM_PACKET_STATUS, 1u << id, 1u << id, 100000) && ok;
    if (!ok)
        fw_log("hdmi: packet %u isn't being sent (status %08x)\n", (unsigned)id,
               (unsigned)reg_read(HDMI_RAM_PACKET_STATUS));
    return ok;
}

static bool send_infoframes(const struct video_mode *m)
{
    /* Packets are stored 7 bytes to every two words: 3, then 4. */
    uint32_t type = 0x82, version = 2, length = 13;
    uint32_t b1 = 0x10;                         /* RGB; the picture's shape is given */
    /* Modes 720 across don't have square pixels, so there it depends on the number. */
    uint32_t shape = m->vic == 2 || m->vic == 17 ? 0x10 : m->vic == 3 || m->vic == 18 ? 0x20 : m->width * 9u == m->height * 16u ? 0x20 : m->width * 3u == m->height * 4u ? 0x10 : 0;
    uint32_t b2 = 0x08 | shape | (!m->vic ? 0 : m->height >= 720 ? 0x80 : 0x40);     /* HD colours, or SD */
    /* If it's not what the screen would expect of this mode, it's told. */
    uint32_t b3 = !hdmi_format.colours ? 0 : hdmi_format.colours == HDMI_COLOURS_LIMITED ? 0x04 : 0x08;
    uint32_t sum = type + version + length + b1 + b2 + b3 + m->vic;
    uint32_t checksum = (0x100 - (sum & 0xFF)) & 0xFF;
    const uint32_t avi[PACKET_WORDS] = {
        type | version << 8 | length << 16, checksum | b1 << 8 | b2 << 16 | b3 << 24, m->vic,
    };
    /* "Clear AVMUTE": show the picture and play the sound. */
    const uint32_t control[PACKET_WORDS] = { 3, 0x10, 0, 0x10, 0, 0x10, 0, 0x10, 0 };
    bool ok = send_packet(PACKET_AVI, avi);
    return send_packet(PACKET_CONTROL, control) && ok;
}

/* The FIFO between the pixel and HDMI clocks: put the reader and writer half its size apart. */
static bool recenter_fifo(void)
{
    uint32_t v = reg_read(HDMI_FIFO_CTL) & FIFO_CTL_WRITABLE;
    for (int i = 0; i < 2; i++) {
        reg_write(HDMI_FIFO_CTL, v & ~FIFO_CTL_RECENTER);
        reg_write(HDMI_FIFO_CTL, v | FIFO_CTL_RECENTER);
        if (i == 0)
            wait_us(1000);
    }
    if (reg_wait(HDMI_FIFO_CTL, FIFO_CTL_RECENTER_DONE, FIFO_CTL_RECENTER_DONE, 10000))
        return true;
    fw_log("hdmi: the FIFO didn't recenter (%08x)\n", (unsigned)reg_read(HDMI_FIFO_CTL));
    return false;
}

/* --- all of it --- */

void hdmi_blank(bool blank)
{
    if (blank)
        reg_set(HD_VID_CTL, VID_CTL_BLANKPIX);
    else
        reg_clear(HD_VID_CTL, VID_CTL_BLANKPIX);
}

void hdmi_off(enum hdmi_depth depth)
{
    if (!hsm_running() || !hdmi_powered()) {    /* can't use its registers, nor need to */
        pixel_valve_reset();
        scaler_off();
        pixel_clock_off();
        hdmi_power_off();
        hsm_off();
        return;
    }
    reg_clear(PV_V_CONTROL, PV_V_CONTROL_VIDEN);
    wait_us(20000);                             /* let the frame finish */
    reg_write(HDMI_RAM_PACKET_CONFIG, RAM_PACKET_ENABLE);
    reg_set(HD_VID_CTL, VID_CTL_CLRRGB);
    wait_us(1000);
    reg_clear(HD_VID_CTL, VID_CTL_ENABLE);
    pixel_valve_reset();
    scaler_off();
    reg_set(HD_VID_CTL, VID_CTL_BLANKPIX);
    if (depth >= HDMI_PIXEL_CLOCK)
        pixel_clock_off();
    if (depth >= HDMI_POWER) {
        hdmi_power_off();
        hsm_off();                              /* no HDMI registers from here on */
    }
}

bool hdmi_on(enum hdmi_depth depth, const struct video_mode *m, const struct surface *s)
{
    /* The clocks first: without them the registers may not answer at all. */
    if (m->pixel_khz + m->pixel_khz / 100 > HSM_KHZ) {
        fw_log("hdmi: %s is too fast\n", m->name);
        return false;
    }
    if (depth >= HDMI_POWER) {
        if (!hsm_on())
            return false;
        hdmi_power_on();
    }
    if (depth >= HDMI_PIXEL_CLOCK && !pixel_clock_on(m->pixel_khz * 1000))
        return false;
    encoder_reset();
    phy_setup();

    scaler_on(s, m->width, m->height);
    reg_set(HDMI_SCHEDULER, SCHEDULER_MANUAL_FORMAT | SCHEDULER_IGNORE_VSYNC_PREDICTS);
    encoder_timing(m);
    pixel_valve_setup(m);
    encoder_colours(m);
    reg_write(HDMI_FIFO_CTL, FIFO_CTL_MASTER);
    reg_set(PV_V_CONTROL, PV_V_CONTROL_VIDEN);

    reg_write(HD_VID_CTL, VID_CTL_ENABLE | VID_CTL_UNDERFLOW | VID_CTL_FRAME_RESET |
                          VID_CTL_CLRRGB | VID_CTL_BLANK_INSERT |
                          (m->v_positive ? 0 : VID_CTL_VSYNC_LOW) |
                          (m->h_positive ? 0 : VID_CTL_HSYNC_LOW));
    if (hdmi_format.dvi) {
        reg_clear(HDMI_RAM_PACKET_CONFIG, RAM_PACKET_ENABLE);
        reg_clear(HDMI_SCHEDULER, SCHEDULER_MODE_HDMI);
        bool stopped = reg_wait(HDMI_SCHEDULER, SCHEDULER_HDMI_ACTIVE, 0, 1000000);
        if (!stopped)
            fw_log("hdmi: DVI mode didn't start (scheduler %08x)\n", (unsigned)reg_read(HDMI_SCHEDULER));
        return recenter_fifo() && stopped;
    }
    reg_set(HDMI_RAM_PACKET_CONFIG, RAM_PACKET_ENABLE);
    reg_set(HDMI_SCHEDULER, SCHEDULER_MODE_HDMI);
    bool ok = reg_wait(HDMI_SCHEDULER, SCHEDULER_HDMI_ACTIVE, SCHEDULER_HDMI_ACTIVE, 1000000);
    if (!ok)
        fw_log("hdmi: HDMI mode didn't start (scheduler %08x)\n",
               (unsigned)reg_read(HDMI_SCHEDULER));
    ok = send_infoframes(m) && ok;
    return recenter_fifo() && ok;
}
