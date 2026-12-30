// SPDX-License-Identifier: GPL-2.0-or-later
/* Shared kernel/user ABI. Linux-shaped: numbers follow Linux's generic table
 * (include/uapi/asm-generic/unistd.h), the one every new Linux port uses. */
#ifndef ABI_H
#define ABI_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef signed char s8;
typedef short s16;
typedef int s32;
typedef long long s64;
typedef unsigned long usize;
typedef long ssize;

/* --- syscall numbers (Linux generic) --- */
#define SYS_getcwd 17
#define SYS_dup 23
#define SYS_dup3 24
#define SYS_fcntl 25
#define SYS_ioctl 29
#define SYS_mkdirat 34
#define SYS_unlinkat 35
#define SYS_utimensat 88
#define SYS_ftruncate 46
#define SYS_chdir 49
#define SYS_openat 56
#define SYS_close 57
#define SYS_pipe2 59
#define SYS_getdents64 61
#define SYS_lseek 62
#define SYS_read 63
#define SYS_write 64
#define SYS_pread64 67
#define SYS_pwrite64 68
#define SYS_ppoll 73
#define SYS_newfstatat 79
#define SYS_fstat 80
#define SYS_exit 93
#define SYS_exit_group 94
#define SYS_nanosleep 101
#define SYS_clock_gettime 113
#define SYS_sched_yield 124
#define SYS_kill 129
#define SYS_uname 160
#define SYS_getpid 172
#define SYS_getppid 173
#define SYS_getuid 174
#define SYS_sysinfo 179
#define SYS_socket 198
#define SYS_bind 200
#define SYS_listen 201
#define SYS_accept 202
#define SYS_connect 203
#define SYS_wait4 260
#define SYS_getrandom 278
/* --- private calls: Linux has no spawn syscall and passes argv on the stack --- */
#define SYS_spawn 500    /* (path, argv, envp, fdmap[3] or 0) -> pid */
#define SYS_getargs 501  /* (buf, cap) -> bytes: argc, envc, then NUL-terminated strings */
#define SYS_procinfo 502 /* (index, struct procinfo*) -> 0, or -ESRCH past the end */
#define SYS_intr 503     /* () -> 1 if Ctrl-C was pressed for this process since the last call (and clears it), else 0 */

/* kernel -> user: "sleep until woken, then retry the call" (Linux's ERESTARTSYS) */
#define ERESTARTSYS 512

/* --- errno (Linux values) --- */
#define EPERM 1
#define ENOENT 2
#define ESRCH 3
#define EINTR 4
#define EIO 5
#define ENOEXEC 8
#define EBADF 9
#define ECHILD 10
#define EAGAIN 11
#define ENOMEM 12
#define EACCES 13
#define EFAULT 14
#define EEXIST 17
#define ENOTDIR 20
#define EISDIR 21
#define EINVAL 22
#define ENFILE 23
#define EMFILE 24
#define ENOTTY 25
#define ENOSPC 28
#define ESPIPE 29
#define EPIPE 32
#define ERANGE 34
#define ENAMETOOLONG 36
#define ENOSYS 38
#define ENOTEMPTY 39
#define ENOTSOCK 88
#define EADDRINUSE 98
#define ECONNREFUSED 111

/* --- open flags (Linux generic) --- */
#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR 2
#define O_ACCMODE 3
#define O_CREAT 0100
#define O_EXCL 0200
#define O_TRUNC 01000
#define O_APPEND 02000
#define O_NONBLOCK 04000
#define O_DIRECTORY 0200000
#define O_CLOEXEC 02000000
#define AT_FDCWD (-100)
#define AT_REMOVEDIR 0x200
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

/* --- file types --- */
#define S_IFMT 0170000
#define S_IFSOCK 0140000
#define S_IFREG 0100000
#define S_IFDIR 0040000
#define S_IFCHR 0020000
#define S_IFIFO 0010000
#define DT_FIFO 1
#define DT_CHR 2
#define DT_DIR 4
#define DT_REG 8
#define DT_SOCK 12

struct stat {
  u64 st_dev, st_ino;
  u32 st_mode, st_nlink, st_uid, st_gid;
  u64 st_rdev;
  s64 st_size;
  s32 st_blksize;
  s64 st_blocks;
  s64 st_atime, st_mtime, st_ctime;
};
struct dirent64 {
  u64 d_ino;
  s64 d_off;
  u16 d_reclen;
  u8 d_type;
  char d_name[];
};
struct timespec {
  s64 tv_sec;
  long tv_nsec;
};
struct utsname {
  char sysname[65], nodename[65], release[65], version[65], machine[65], domainname[65];
};
struct pollfd {
  int fd;
  short events, revents;
};
#define POLLIN 1
#define POLLOUT 4
#define POLLERR 8
#define POLLHUP 16
struct procinfo {
  int pid, ppid, state; /* state: 1 running, 2 zombie, 3 sleeping (blocked in a system call) */
  u32 mem_pages; /* 64 KiB wasm pages */
  u64 syscalls;
  char name[32];
  u64 cpu_us; /* time spent running, in microseconds */
};
/* --- terminals (Linux values and layouts) --- */
#define TCGETS 0x5401
#define TCSETS 0x5402
#define TCSETSW 0x5403
#define TCSETSF 0x5404
#define TIOCGWINSZ 0x5413
#define TIOCSWINSZ 0x5414
#define TIOCGPTN 0x80045430 /* pty master: get the number N of /dev/pts/N */
#define NCCS 19
struct termios {
  u32 c_iflag, c_oflag, c_cflag, c_lflag;
  u8 c_line;
  u8 c_cc[NCCS];
};
struct winsize {
  u16 ws_row, ws_col, ws_xpixel, ws_ypixel;
};
#define VINTR 0
#define VQUIT 1
#define VERASE 2
#define VKILL 3
#define VEOF 4
#define VTIME 5
#define VMIN 6
#define ICRNL 0x100
#define OPOST 0x1
#define ONLCR 0x4
#define ISIG 0x1
#define ICANON 0x2
#define ECHO 0x8
#define ECHOE 0x10
#define ECHOK 0x20
#define ECHONL 0x40
#define IEXTEN 0x8000
struct sysinfo {
  long uptime;
  unsigned long loads[3], totalram, freeram, sharedram, bufferram, totalswap, freeswap;
  u16 procs, pad;
  unsigned long totalhigh, freehigh;
  u32 mem_unit;
  char _f[8];
};
#define SYS_renameat 38
/* job control, minimal: a tty has one foreground process group; Ctrl-C kills it */
#define SYS_setpgid 154
#define SYS_getpgid 155
#define SYS_setsid 157
#define TIOCGPGRP 0x540F
#define TIOCSPGRP 0x5410
#define SIGINT 2
#define SIGKILL 9
#define SIGSEGV 11
#define SIGTERM 15

#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#define CLOCK_PROCESS_CPUTIME_ID 2 /* time this process has spent running */
#define WNOHANG 1

/* --- processes and signals (added for fork, exec and signal delivery) --- */
#define SYS_execve 221
#define SYS_setitimer 103
#define SYS_getitimer 102
#define SYS_tgkill 131
#define SYS_rt_sigsuspend 133
#define SYS_rt_sigaction 134
#define SYS_rt_sigprocmask 135
#define SYS_rt_sigpending 136
#define SYS_pclone 504  /* (flags = 0) -> child pid; clones the caller: memory, exported globals, descriptors.
                         * The child starts at the program's export __fork_child. See ARCHITECTURE.md 5. */
#define SYS_pmigrate 506 /* (ranges, n, flags = 0): move the caller into a fresh memory holding only these ranges
                          * (u32 start, u32 length pairs); same pid. Never returns on success: the new instance
                          * starts at the export __migrate_resume. See ARCHITECTURE.md 5. */
#define SYS_sigtake 505 /* (struct sigtake *) -> next signal to run a handler for (its bit is cleared), or 0 */
#define WUNTRACED 2
#define E2BIG 7
#define WCONTINUED 8
/* rt_sigaction's structure, Linux generic layout on a 32-bit machine (sigsetsize must be 8) */
struct k_sigaction {
  u32 handler; /* 0 = SIG_DFL, 1 = SIG_IGN, else a function pointer of the program */
  u32 flags;
  u32 restorer;
  u32 pad;
  u64 mask;    /* bit n-1 = signal n */
};
/* what SYS_sigtake reports: the handler to call and the mask to restore after it */
struct sigtake {
  u32 handler, flags;
  u64 oldmask;
  s32 signo, code, pid, status; /* code: Linux's si_code: 0 kill, 0x80 kernel, CLD_* for SIGCHLD */
};
struct k_itimerval {
  s64 interval_sec;
  long interval_usec;
  s64 value_sec;
  long value_usec;
};
#define SIGHUP 1
#define SIGQUIT 3
#define SIGPIPE 13
#define SIGALRM 14
#define SIGCHLD 17
#define SIGCONT 18
#define SIGSTOP 19
#define SIGTSTP 20
#define SIGTTIN 21
#define SIGTTOU 22
#define SIGWINCH 28
#define VSUSP 10
#define SA_NOCLDSTOP 1
#define SA_NOCLDWAIT 2
#define SA_SIGINFO 4
#define SA_RESTART 0x10000000
#define SA_NODEFER 0x40000000
#define SA_RESETHAND 0x80000000

#endif
