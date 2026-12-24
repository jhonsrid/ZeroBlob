// SPDX-License-Identifier: GPL-2.0-only
/*
 * From Linux: drivers/gpu/drm/vc4/vc4_plane.c (the display list) and vc4_hvs.c. The channel's
 * settings are those of Broadcom's firmware.
 */
#include "scaler.h"
#include "hw.h"

#define HVS                 0x7E400000u
#define HVS_DISPCTRL        HVS
#define HVS_DISPECTRL       (HVS + 0x0C)
#define HVS_DISPEOLN        (HVS + 0x18)
#define HVS_DISPCTRL0       (HVS + 0x40)
#define HVS_DISPBASE0       (HVS + 0x4C)
#define HVS_DISPBASE1       (HVS + 0x5C)
#define HVS_DISPCTRL2       (HVS + 0x60)
#define HVS_DISPBASE2       (HVS + 0x6C)
#define HVS_DISPLIST1       (HVS + 0x24)    /* where the channel's list starts, in words */
#define HVS_DISPCTRL1       (HVS + 0x50)
#define   DISPCTRL_ENABLE       (1u << 31)
#define   DISPCTRL_RESET        (1u << 30)
#define HVS_DISPBKGND1      (HVS + 0x54)
#define   DISPBKGND_FILL        (1u << 24)  /* black where there's no picture */
#define HVS_DISPSTAT1       (HVS + 0x58)
#define HVS_LISTS           (HVS + 0x2000)
/* Whose turn it is to use memory: 4 bits for when the scaler is about to run out of finished lines (see
 * scaler_init), and 4 for the rest of the time. It starts as 0, behind everything else; arm.c gives the
 * ARM 5 to 10. From Broadcom's system_arbiter_ctrl.h. */
#define SYSAC_HVSM_PRIORITY 0x7E009008
#define   URGENT_FIRST          0xF0u

/* Our places in the list memory (4096 words); Broadcom's firmware uses 0x664 and up. */
#define LISTS_AT            0x040u      /* two, used in turn, LIST_SPACE apart */
#define LIST_SPACE          0x020u      /* the longest is 23 */
#define KERNEL_AT           0x080u

#define CTL0_END            (1u << 31)
#define CTL0_VALID          (1u << 30)
#define CTL0_SIZE(n)        ((uint32_t)(n) << 24)
#define CTL0_ORDER_XRGB     (2u << 13)
#define CTL0_EXPAND_ROUND   (3u << 11)
#define CTL0_SCALING(n)     ((uint32_t)(n) << 8 | (uint32_t)(n) << 5)   /* both channels */
#define CTL0_UNITY          (1u << 4)
#define CTL0_FORMAT_RGB565  4u
#define CTL0_ORDER_ABGR     (3u << 13)
#define CTL0_FORMAT_RGBA8888 7u
#define POS2_ALPHA_FIXED    (1u << 30)
#define PPF_AGC             (1u << 30)
#define WRITTEN_BY_HVS      0xC0C0C0C0u

enum scaling { NONE, PPF /* a filter: up, or down a little */, TPZ /* averaging: down */ };

static enum scaling choose_scaling(uint32_t from, uint32_t to)
{
    return from == to ? NONE : 3 * to >= 2 * from ? PPF : TPZ;
}

/* The CTL0 code for each pair, by [across][down]. */
static const uint8_t scaling_code[3][3] = {
    [NONE] = { 0, 5, 6 }, [PPF] = { 4, 0, 2 }, [TPZ] = { 7, 1, 3 },
};

static uint32_t list_at = LISTS_AT, list_len;

static void put(uint32_t v) { reg_write(HVS_LISTS + (list_at + list_len++) * 4, v); }

static void put_scaling(enum scaling how, uint32_t from, uint32_t to)
{
    if (how == PPF) {
        /* Start half a pixel in: the phase has 6 fraction bits, plus a sign. Half of what
         * rounding the scale loses over the whole width is added to it. */
        uint32_t scale = ((from << 16) / to) & ~1u;
        uint32_t lost = ((from << 16) - to * scale) >> 10;
        put(PPF_AGC | scale << 8 | ((lost / 2 - 32) & 0x7F));
    } else if (how == TPZ) {
        uint32_t scale = (from << 16) / to;
        put(scale << 8);
        put((0xFFFFFFFFu / scale) & 0xFFFF);
    }
}

/* The filter for PPF: Mitchell-Netravali with B = C = 1/3. It's symmetrical, so the second
 * half is the first backwards. */
static void load_filter(void)
{
    static const uint32_t half[6] = {
        0x07EBFC00, 0x07E3EDF8, 0x004805FD, 0x01DCA432, 0x0355769B, 0x0001C6E3,
    };
    for (uint32_t i = 0; i < 11; i++)
        reg_write(HVS_LISTS + (KERNEL_AT + i) * 4, half[i < 6 ? i : 10 - i]);
}

void scaler_init(void)
{
    /* The values are those of Broadcom's firmware, without the interrupts. The bases share out
     * the memory for finished lines: 3 lines of 2048 or more each. */
    reg_write(SYSAC_HVSM_PRIORITY, URGENT_FIRST);
    reg_write(HVS_DISPCTRL, 0);
    reg_write(HVS_DISPCTRL, 0x9A0C0000);        /* on; what's urgent; no DSI output */
    reg_write(HVS_DISPECTRL, 0x71BF0000);
    reg_write(HVS_DISPEOLN, 0x00010600);
    reg_write(HVS_DISPCTRL0, DISPCTRL_RESET);
    reg_write(HVS_DISPCTRL0, 0);
    reg_write(HVS_DISPCTRL2, DISPCTRL_RESET);
    reg_write(HVS_DISPCTRL2, 0);
    reg_write(HVS_DISPBASE2, 0x07FF0000);
    reg_write(HVS_DISPBASE1, 0x3C8F0800);
    reg_write(HVS_DISPBASE0, 0x50FF3C90);
}

/* Write the list for a surface, in the space that isn't in use. */
static void write_list(const struct surface *s, uint32_t screen_width, uint32_t screen_height)
{
    enum scaling across = choose_scaling(s->width, screen_width);
    enum scaling down = choose_scaling(s->height, screen_height);
    bool unity = across == NONE && down == NONE;

    list_at = LISTS_AT + (list_at == LISTS_AT ? LIST_SPACE : 0);
    list_len = 1;                           /* the first word, last: it has the length */
    put(0xFFu << 24);                       /* opaque, at 0, 0 */
    if (!unity)
        put(screen_height << 16 | screen_width);
    put(POS2_ALPHA_FIXED | s->height << 16 | s->width);
    put(WRITTEN_BY_HVS);
    put(s->address);
    put(WRITTEN_BY_HVS);
    put(s->pitch);
    if (down != NONE)
        put(0);                             /* its line memory: all ours, from the start */
    put_scaling(across, s->width, screen_width);
    put_scaling(down, s->height, screen_height);
    if (down != NONE)
        put(WRITTEN_BY_HVS);
    if (across == PPF || down == PPF)
        for (int i = 0; i < 4; i++)
            put(KERNEL_AT);
    uint32_t len = list_len;
    put(CTL0_END);
    reg_write(HVS_LISTS + list_at * 4,
              CTL0_VALID | CTL0_SIZE(len) | CTL0_EXPAND_ROUND |
              CTL0_SCALING(scaling_code[across][down]) | (unity ? CTL0_UNITY : 0) |
              (s->depth == 32 ? CTL0_ORDER_ABGR | CTL0_FORMAT_RGBA8888
                              : CTL0_ORDER_XRGB | CTL0_FORMAT_RGB565));
}

void scaler_change(const struct surface *s, uint32_t screen_width, uint32_t screen_height)
{
    write_list(s, screen_width, screen_height);
    reg_write(HVS_DISPLIST1, list_at);
}

void scaler_on(const struct surface *s, uint32_t screen_width, uint32_t screen_height)
{
    load_filter();
    scaler_change(s, screen_width, screen_height);
    reg_write(HVS_DISPCTRL1, 0);
    reg_write(HVS_DISPCTRL1, DISPCTRL_RESET);
    reg_write(HVS_DISPCTRL1, 0);
    reg_write(HVS_DISPBKGND1, DISPBKGND_FILL);
    reg_write(HVS_DISPCTRL1, DISPCTRL_ENABLE | screen_width << 12 | screen_height);
}

void scaler_off(void)
{
    reg_write(HVS_DISPCTRL1, DISPCTRL_RESET);
    reg_write(HVS_DISPCTRL1, 0);
}

uint32_t scaler_frame_count(void) { return reg_read(HVS_DISPSTAT1) >> 12 & 0x3F; }
