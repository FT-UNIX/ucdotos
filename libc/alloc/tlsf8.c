// SPDX-License-Identifier: GPL-2.0-or-later
/* Candidate "tlsf8" (make MALLOC=tlsf8): "tlsf" with pointers aligned to 8 bytes instead
 * of 16, to measure what the alignment costs in memory. See tools/bench/alloc/README. */
#define ALIGN 8u
#include "fl_tlsf.h"
#include "plain.h"
