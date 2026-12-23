// SPDX-License-Identifier: GPL-2.0-only
/*
 * The registers are in Broadcom's l2_cache_ctrl.h and vpu_l1_cache_ctrl.h. The order and values
 * are those of Broadcom's own code as it leaves the L2 for the next stage, according to
 * https://github.com/rusty-pi/nuboot (src/cache.rs) and rusty-pi/pimu, which traced it on a Pi 4.
 */
#include "cache.h"
#include "hw.h"

#define L2_CONTROL      0x7EE01000
#define   L2_FLUSH          (1u << 2)
#define   L2_FLUSH_MODE(n)  ((uint32_t)(n) << 3)
#define L2_FLUSH_START  0x7EE01004
#define L2_FLUSH_END    0x7EE01008
#define L1D_CONTROL     0x7EE02100
#define   L1D_FLUSH         (3u << 1)       /* both processors' */
#define L1D_FLUSH_START 0x7EE02104
#define L1D_FLUSH_END   0x7EE02108

bool cache_flush(void)
{
    reg_write(L1D_FLUSH_START, 0);
    reg_write(L1D_FLUSH_END, 0x3FFFFFE0);
    reg_write(L1D_CONTROL, L1D_FLUSH);
    bool good = reg_wait(L1D_CONTROL, L1D_FLUSH, 0, 100000);
    reg_write(L2_FLUSH_START, 0);
    reg_write(L2_FLUSH_END, 0x0FFFFFE0);
    reg_write(L2_CONTROL, L2_FLUSH | L2_FLUSH_MODE(2));
    good = reg_wait(L2_CONTROL, L2_FLUSH, 0, 100000) && good;
    if (!good)
        fw_log("cache: the flush didn't finish (%08x, %08x)\n", (unsigned)reg_read(L1D_CONTROL),
               (unsigned)reg_read(L2_CONTROL));
    return good;
}
