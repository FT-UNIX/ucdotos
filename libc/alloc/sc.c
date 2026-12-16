// SPDX-License-Identifier: GPL-2.0-or-later
/* Candidate "sc" (make MALLOC=sc): size classes for blocks up to 256 bytes (slab.h) on top
 * of candidate "bt" (boundary tags, one list). See tools/bench/alloc/README. */
#define BT_NEED_ALIGNED
#include "fl_list.h"
#include "slab.h"
