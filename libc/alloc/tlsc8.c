// SPDX-License-Identifier: GPL-2.0-or-later
/* Candidate "tlsc8" (make MALLOC=tlsc8): "tlsc" with pointers aligned to 8 bytes instead
 * of 16 (size classes every 8 bytes), to measure what the alignment costs in memory. */
#define ALIGN 8u
#define BT_NEED_ALIGNED
#include "fl_tlsf.h"
#include "slab.h"
