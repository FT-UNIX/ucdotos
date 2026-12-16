// SPDX-License-Identifier: GPL-2.0-or-later
/* Candidate "tlsf" (make MALLOC=tlsf): boundary tags and a two-level index of free blocks.
 * Neither malloc() nor free() walks a list. See tools/bench/alloc/README. */
#include "fl_tlsf.h"
#include "plain.h"
