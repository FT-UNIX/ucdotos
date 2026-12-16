// SPDX-License-Identifier: GPL-2.0-or-later
/* POSIX file calls the package manager needs: thin wrappers over Linux's
 * generic system call numbers. The kernel may not implement them yet; then
 * they fail with ENOSYS and the caller decides what to do. */
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>

int fsync(int fd) { return __sysret(__syscall1(SYS_fsync, fd)); }
int fdatasync(int fd) { return __sysret(__syscall1(SYS_fdatasync, fd)); }
int fchmod(int fd, mode_t mode) { return __sysret(__syscall2(SYS_fchmod, fd, mode)); }
int chmod(const char *path, mode_t mode) { return __sysret(__syscall4(SYS_fchmodat, AT_FDCWD, path, mode, 0)); }
int fchown(int fd, uid_t u, gid_t g) { return __sysret(__syscall3(SYS_fchown, fd, u, g)); }
int chown(const char *path, uid_t u, gid_t g) { return __sysret(__syscall6(SYS_fchownat, AT_FDCWD, (long)path, u, g, 0, 0)); }
int lchown(const char *path, uid_t u, gid_t g) { return __sysret(__syscall6(SYS_fchownat, AT_FDCWD, (long)path, u, g, AT_SYMLINK_NOFOLLOW, 0)); }
int symlink(const char *target, const char *path) { return __sysret(__syscall3(SYS_symlinkat, target, AT_FDCWD, path)); }
ssize_t readlink(const char *path, char *buf, size_t n) { return __sysret(__syscall4(SYS_readlinkat, AT_FDCWD, path, buf, n)); }
int link(const char *from, const char *to) { return __sysret(__syscall6(SYS_linkat, AT_FDCWD, (long)from, AT_FDCWD, (long)to, 0, 0)); }
int utimensat(int dirfd, const char *path, const struct timespec ts[2], int flags) {
  return __sysret(__syscall4(SYS_utimensat, dirfd, path, ts, flags));
}
int futimens(int fd, const struct timespec ts[2]) { return __sysret(__syscall4(SYS_utimensat, fd, 0, ts, 0)); }
mode_t umask(mode_t m) { long r = __syscall1(SYS_umask, m); return r < 0 ? 022 : (mode_t)r; }
