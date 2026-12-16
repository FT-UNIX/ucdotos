// SPDX-License-Identifier: GPL-2.0-or-later
/* Candidate "bt" (make MALLOC=bt): boundary tags and one doubly linked list of free blocks.
 * The smallest change that takes the list walk out of free(). See tools/bench/alloc/README. */
#include "fl_list.h"
#include "plain.h"
