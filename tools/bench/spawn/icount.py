#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Count the user-space instructions a command executes, with the processor's own counter
# (perf_event_open, no perf tool needed). Threads and child processes are included.
# An instruction count does not depend on what else the machine is doing the way a time does,
# so it can be taken on a busy laptop. It says how much work ran, not how long it took.
#
#   python3 -I tools/bench/spawn/icount.py [--out=FILE] -- COMMAND ARGS...
#
# Prints "instructions N seconds S exit E minflt F majflt F utime S stime S" on stderr (or appends
# it to FILE): page faults and processor seconds in user and system mode come from wait4. The
# command's own output goes where it would go anyway.
import ctypes, os, struct, sys, time

PERF_TYPE_HARDWARE, PERF_COUNT_HW_INSTRUCTIONS = 0, 1
DISABLED, INHERIT, EXCLUDE_KERNEL, EXCLUDE_HV, ENABLE_ON_EXEC = 1 << 0, 1 << 1, 1 << 5, 1 << 6, 1 << 12
SYS_perf_event_open = 298  # x86_64

def main():
    args = sys.argv[1:]
    out = None
    while args and args[0] != '--':
        if args[0].startswith('--out='): out = args[0][6:]
        args = args[1:]
    cmd = args[1:]
    if not cmd: sys.exit('usage: icount.py [--out=FILE] -- COMMAND ARGS...')
    go_r, go_w = os.pipe()
    pid = os.fork()
    if pid == 0:
        os.close(go_w); os.read(go_r, 1); os.close(go_r)  # wait until the counter is attached
        try: os.execvp(cmd[0], cmd)
        finally: os._exit(127)
    os.close(go_r)
    # struct perf_event_attr, first 64 bytes (PERF_ATTR_SIZE_VER0): type, size, config,
    # sample_period, sample_type, read_format, flags, wakeup_events, bp_type, bp_addr
    attr = struct.pack('IIQQQQQIIQ', PERF_TYPE_HARDWARE, 64, PERF_COUNT_HW_INSTRUCTIONS, 0, 0, 0,
                       DISABLED | INHERIT | EXCLUDE_KERNEL | EXCLUDE_HV | ENABLE_ON_EXEC, 0, 0, 0)
    libc = ctypes.CDLL(None, use_errno=True)
    libc.syscall.restype = ctypes.c_long
    fd = libc.syscall(ctypes.c_long(SYS_perf_event_open), ctypes.c_char_p(attr), ctypes.c_int(pid),
                      ctypes.c_int(-1), ctypes.c_int(-1), ctypes.c_ulong(0))
    if fd < 0:
        e = ctypes.get_errno(); os.kill(pid, 9); os.waitpid(pid, 0)
        sys.exit(f'perf_event_open failed: {os.strerror(e)}')
    t0 = time.monotonic()
    os.write(go_w, b'x'); os.close(go_w)
    _, status, ru = os.wait4(pid, 0)  # ru: the command with its threads and waited-for children
    secs = time.monotonic() - t0
    n = struct.unpack('Q', os.read(fd, 8))[0]
    line = (f'instructions {n} seconds {secs:.3f} exit {os.waitstatus_to_exitcode(status)}'
            f' minflt {ru.ru_minflt} majflt {ru.ru_majflt} utime {ru.ru_utime:.3f} stime {ru.ru_stime:.3f}\n')
    if out:
        with open(out, 'a') as f: f.write(line)
    else: sys.stderr.write(line)

main()
