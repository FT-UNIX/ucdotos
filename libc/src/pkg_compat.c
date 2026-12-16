// SPDX-License-Identifier: GPL-2.0-or-later
/* POSIX file calls the package manager needs that libc/src/arc_compat.c does
 * not already provide: thin wrappers over Linux's generic system call
 * numbers. The kernel may not implement them yet; then they fail with ENOSYS
 * and the caller decides what to do. Links, modes, owners and times are in
 * arc_compat.c. */
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>

int fsync(int fd) { return __sysret(__syscall1(SYS_fsync, fd)); }
int fdatasync(int fd) { return __sysret(__syscall1(SYS_fdatasync, fd)); }
mode_t umask(mode_t m) { long r = __syscall1(SYS_umask, m); return r < 0 ? 022 : (mode_t)r; }
