// SPDX-License-Identifier: GPL-2.0-only
/*
 * The I2C controller is "BSC" in the BCM2835 manual. Number 2 has only HDMI's wires. The layout
 * of the EDID is from VESA's E-EDID and CEA-861.
 */
#include "edid.h"
#include "clocks.h"
#include "core.h"
#include "hw.h"

#define BSC_CONTROL     0x7E805000
#define   C_ENABLE          (1u << 15)
#define   C_START           (1u << 7)
#define   C_CLEAR           (1u << 4)
#define   C_READ            (1u << 0)
#define BSC_STATUS      0x7E805004
#define   S_TIMEOUT         (1u << 9)
#define   S_NO_ANSWER       (1u << 8)
#define   S_HAS_DATA        (1u << 5)
#define   S_DONE            (1u << 1)
#define BSC_LENGTH      0x7E805008
#define BSC_ADDRESS     0x7E80500C
#define BSC_FIFO        0x7E805010
#define BSC_DIVIDER     0x7E805014
#define BSC_DELAY       0x7E805018

#define EDID_ADDRESS    0x50u
#define I2C_HZ          100000u

static void begin(uint32_t length)
{
    reg_write(BSC_CONTROL, C_ENABLE | C_CLEAR);
    reg_write(BSC_STATUS, S_TIMEOUT | S_NO_ANSWER | S_DONE);
    reg_write(BSC_ADDRESS, EDID_ADDRESS);
    reg_write(BSC_LENGTH, length);
}

static bool read_block(uint8_t *to, uint8_t from)
{
    begin(1);
    reg_write(BSC_FIFO, from);
    reg_write(BSC_CONTROL, C_ENABLE | C_START);
    if (!reg_wait(BSC_STATUS, S_DONE, S_DONE, 10000) ||
        reg_read(BSC_STATUS) & (S_TIMEOUT | S_NO_ANSWER))
        return false;

    begin(EDID_BLOCK);
    reg_write(BSC_CONTROL, C_ENABLE | C_START | C_READ);
    uint8_t sum = 0;
    for (uint32_t i = 0; i < EDID_BLOCK; i++) {
        if (!reg_wait(BSC_STATUS, S_HAS_DATA, S_HAS_DATA, 10000) ||
            reg_read(BSC_STATUS) & (S_TIMEOUT | S_NO_ANSWER))
            return false;
        to[i] = (uint8_t)reg_read(BSC_FIFO);
        sum = (uint8_t)(sum + to[i]);
    }
    return sum == 0;
}

static bool read_block_retrying(uint8_t *to, uint8_t from)
{
    for (int i = 0; i < 3; i++) {
        if (read_block(to, from))
            return true;
        wait_us(10000);
    }
    return false;
}

static bool has_header(const uint8_t *e)
{
    for (int i = 0; i < 8; i++)
        if (e[i] != (i == 0 || i == 7 ? 0x00 : 0xFF))
            return false;
    return true;
}

unsigned edid_read(uint8_t edid[2 * EDID_BLOCK])
{
    const uint32_t divider = core_hz / I2C_HZ;
    reg_write(BSC_CONTROL, 0);
    reg_write(BSC_DIVIDER, divider);
    reg_write(BSC_DELAY, (divider / 16) << 16 | divider / 4);

    unsigned blocks = 0;
    if (read_block_retrying(edid, 0) && has_header(edid)) {
        blocks = 1;
        if (edid[126] && read_block_retrying(edid + EDID_BLOCK, EDID_BLOCK))
            blocks = 2;
    }
    fw_log("edid: %u blocks (status %08x)\n", blocks, (unsigned)reg_read(BSC_STATUS));
    reg_write(BSC_CONTROL, C_CLEAR);
    return blocks;
}

unsigned edid_check(const uint8_t *e, uint32_t length)
{
    unsigned blocks = 0;
    while (blocks < 2 && (blocks + 1) * EDID_BLOCK <= length) {
        uint8_t sum = 0;
        for (uint32_t i = 0; i < EDID_BLOCK; i++)
            sum = (uint8_t)(sum + e[blocks * EDID_BLOCK + i]);
        if (sum || !has_header(e) || (blocks && !e[126]))
            break;
        blocks++;
    }
    return blocks;
}

void edid_name(const uint8_t *e, unsigned blocks, char name[EDID_NAME])
{
    uint32_t n = 0, maker = blocks ? (uint32_t)e[8] << 8 | e[9] : 0;
    for (int shift = 10; blocks && shift >= 0; shift -= 5)
        name[n++] = (char)('A' - 1 + (maker >> shift & 0x1F));
    for (unsigned at = 54; blocks && at <= 108; at += 18) {
        const uint8_t *d = e + at;
        if (d[0] || d[1] || d[3] != 0xFC)       /* only the one with its name */
            continue;
        name[n++] = '-';
        uint32_t end = n;
        for (int i = 5; i < 18 && d[i] != '\n'; i++) {
            name[n++] = d[i] == ' ' ? '_' : (char)d[i];
            if (d[i] != ' ')
                end = n;
        }
        n = end;                                /* without spaces after it */
        break;
    }
    name[n] = 0;
}

/* --- choosing --- */

uint32_t edid_most_khz = HSM_KHZ;

static bool usable(const struct video_mode *m)
{
    if (m->pixel_khz > edid_most_khz)
        return false;
    uint32_t total = (uint32_t)(m->width + m->h_front + m->h_sync + m->h_back) *
                     (uint32_t)(m->height + m->v_front + m->v_sync + m->v_back);
    if (m->width < 640 || m->width > 1920 || m->width & 1 || m->height < 400 || m->height > 1200)
        return false;
    if (m->pixel_khz < 25000 || m->pixel_khz + m->pixel_khz / 100 > HSM_KHZ)
        return false;
    /* What fits in the registers. */
    if (!m->h_sync || !m->v_sync || !m->h_front || !m->v_front || !m->v_back ||
        m->h_back > 511 || m->h_front > 511 || m->h_sync > 511 || m->v_sync > 31 ||
        m->v_front > 127 || m->v_back > 255)
        return false;
    uint32_t hz = m->pixel_khz * 1000 / total;
    return hz >= 49 && hz <= 61;
}

/* An 18-byte "detailed timing". False if it's something else, or interlaced. */
static bool detailed(const uint8_t *d, struct video_mode *m)
{
    uint32_t khz = (uint32_t)(d[0] | d[1] << 8) * 10;
    if (!khz || d[17] & 0x80)
        return false;
    uint32_t h_blank = d[3] | (d[4] & 0x0Fu) << 8, v_blank = d[6] | (d[7] & 0x0Fu) << 8;
    uint32_t h_front = d[8] | (d[11] & 0xC0u) << 2, h_sync = d[9] | (d[11] & 0x30u) << 4;
    uint32_t v_front = d[10] >> 4 | (d[11] & 0x0Cu) << 2, v_sync = (d[10] & 0xF) | (d[11] & 3u) << 4;
    if (h_blank < h_front + h_sync || v_blank < v_front + v_sync)
        return false;
    bool separate = (d[17] & 0x18) == 0x18;
    *m = (struct video_mode){
        .name = "the screen's own", .pixel_khz = khz,
        .width = (uint16_t)(d[2] | (d[4] & 0xF0) << 4), .h_front = (uint16_t)h_front,
        .h_sync = (uint16_t)h_sync, .h_back = (uint16_t)(h_blank - h_front - h_sync),
        .height = (uint16_t)(d[5] | (d[7] & 0xF0) << 4), .v_front = (uint16_t)v_front,
        .v_sync = (uint16_t)v_sync, .v_back = (uint16_t)(v_blank - v_front - v_sync),
        .h_positive = separate && d[17] & 2, .v_positive = separate && d[17] & 4,
    };
    return true;
}

static struct video_mode own;           /* if it's not one of ours */
static const struct video_mode *best;

static void offer(const struct video_mode *m)
{
    if (!usable(m) || (best && (uint32_t)m->width * m->height <= (uint32_t)best->width * best->height))
        return;
    /* If it's the same as one of ours, that has its number too. */
    for (unsigned i = 0; i < video_mode_count; i++) {
        const struct video_mode *v = &video_modes[i];
        if (v->width == m->width && v->height == m->height && v->h_sync == m->h_sync &&
            v->h_front == m->h_front && v->h_back == m->h_back && v->v_back == m->v_back &&
            v->pixel_khz / 100 == m->pixel_khz / 100) {
            best = v;
            return;
        }
    }
    own = *m;
    best = &own;
}

static void offer_ours(uint32_t width, uint32_t height)
{
    for (unsigned i = 0; i < video_mode_count; i++)
        if (video_modes[i].width == width && video_modes[i].height == height)
            offer(&video_modes[i]);
}

const struct video_mode *edid_choose(const uint8_t *edid, unsigned blocks)
{
    struct video_mode m;
    best = 0;
    if (!blocks)
        return 0;
    if (detailed(edid + 54, &m))            /* the first is the one it prefers */
        offer(&m);
    if (best)
        return best;

    /* TV modes, by number: 16 is 1080p and 4 is 720p, both at 60 Hz. */
    const uint8_t *extra = edid + EDID_BLOCK;
    if (blocks > 1 && extra[0] == 2) {
        unsigned end = extra[2] < 127 ? extra[2] : 127;
        for (unsigned at = 4; at < end; at += 1 + (extra[at] & 0x1Fu))
            if (extra[at] >> 5 == 2)
                for (unsigned i = 1; i <= (extra[at] & 0x1Fu) && at + i < end; i++) {
                    uint8_t v = extra[at + i];
                    if (v > 128 && v <= 192)
                        v &= 0x7F;          /* the top bit says that it's a native mode */
                    if (v == 16)
                        offer_ours(1920, 1080);
                    if (v == 4)
                        offer_ours(1280, 720);
                }
        for (unsigned at = extra[2]; at >= 4 && at + 18 <= 127; at += 18)
            if (detailed(extra + at, &m))
                offer(&m);
    }
    for (unsigned at = 72; at <= 108; at += 18)
        if (detailed(edid + at, &m))
            offer(&m);
    /* Standard timings: a width, a shape and a rate. */
    for (unsigned at = 38; at < 54; at += 2) {
        if (edid[at] <= 1 || edid[at + 1] & 0x3F)       /* unused, or not 60 Hz */
            continue;
        uint32_t w = (edid[at] + 31u) * 8, shape = edid[at + 1] >> 6;
        static const uint8_t across[4] = { 16, 4, 5, 16 }, down[4] = { 10, 3, 4, 9 };
        offer_ours(w, w * down[shape] / across[shape]);
    }
    if (edid[36] & 0x08)
        offer_ours(1024, 768);
    if (edid[35] & 0x01)
        offer_ours(800, 600);
    offer_ours(640, 480);                   /* every screen has this one */
    return best;
}
