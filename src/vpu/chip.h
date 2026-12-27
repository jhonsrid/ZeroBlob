// SPDX-License-Identifier: GPL-2.0-or-later
/* What was written into this chip when the board was made. */
#ifndef CHIP_H
#define CHIP_H

#include <stdbool.h>
#include <stdint.h>

uint32_t chip_serial(void);             /* 0 if it can't be read */
/* If the serial number can't be read, why? The status before and after a read, which bits differ between its
 * two copies, and the revision as it was read. */
#define CHIP_FAULT  4
bool chip_fault(uint32_t why[CHIP_FAULT]);
uint32_t chip_revision(void);           /* the board's; a Zero 1.3's if it can't be read */
uint32_t chip_revision_more(void);      /* newer boards say more about themselves; 0 on others */
uint32_t chip_customer_otp(uint32_t row);

#endif
