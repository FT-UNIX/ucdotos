# SPDX-License-Identifier: GPL-2.0-or-later
# Prototype (SEG=1, not for main): the end of this process's region of the shared memory.
# The host gives it as an imported constant global; C cannot read a wasm global, so this
# function does.
	.globaltype	__seg_end, i32, immutable
	.import_module	__seg_end, env
	.import_name	__seg_end, __seg_end
	.text
	.globl	__seg_heap_end
	.type	__seg_heap_end,@function
__seg_heap_end:
	.functype	__seg_heap_end () -> (i32)
	global.get	__seg_end
	end_function
