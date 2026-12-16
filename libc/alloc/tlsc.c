// SPDX-License-Identifier: GPL-2.0-or-later
/* Candidate "tlsc" (make MALLOC=tlsc): size classes for blocks up to 256 bytes (slab.h) on
 * top of candidate "tlsf" (boundary tags, two-level index). See tools/bench/alloc/README. */
#define BT_NEED_ALIGNED
#include "fl_tlsf.h"
#include "slab.h"
