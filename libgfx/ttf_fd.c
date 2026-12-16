// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * ttf_fd.c - prototype: open a font by file descriptor or by path.
 *
 * The outlines stay in the file. A glyph costs one pread when it is first
 * rasterized at a size. The descriptor stays open for the life of the font,
 * so removing or renaming the file changes nothing for a font already open.
 * A file that is cut short or rewritten in place is not detected: a read
 * past its new end fails and that glyph comes out empty with its advance;
 * rewritten bytes are parsed with the same bounds checks as any outline.
 */
#include "ttf.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static int fd_read(void *ctx, unsigned off, void *buf, unsigned n)
{
    int fd = (int)(long)ctx;
    unsigned got = 0;
    while (got < n) {
        long r = (long)pread(fd, (char *)buf + got, n - got, (off_t)(off + got));
        if (r <= 0) return -1;
        got += (unsigned)r;
    }
    return (int)got;
}

static void fd_close(void *ctx) { close((int)(long)ctx); }

int ttf_open_fd(ttf_font *f, int fd)
{
    struct stat st;
    if (fd < 0) return TTF_ERR_ARG;
    if (fstat(fd, &st) != 0 || st.st_size < 12 || st.st_size > 0x7fffffff) {
        close(fd);
        if (f) memset(f, 0, sizeof *f);
        return TTF_ERR_FORMAT;
    }
    return ttf_open_io(f, fd_read, fd_close, (void *)(long)fd, (unsigned)st.st_size);
}

int ttf_file_whole(void)
{
    static int mode = -1;
    if (mode < 0) {
        const char *e = getenv("UCOS_FONT");
        char line[300];
        int fd, n = 0;
        mode = e && !strcmp(e, "whole");
        if (!mode && (fd = open("/proc/cmdline", O_RDONLY | O_CLOEXEC)) >= 0) {
            n = (int)read(fd, line, sizeof line - 1);
            close(fd);
            line[n > 0 ? n : 0] = 0;
            if (strstr(line, "ucos.font=whole")) mode = 1;
        }
    }
    return mode;
}

int ttf_open_file(ttf_font *f, const char *path)
{
    int fd, r;
    if (!f || !path) return TTF_ERR_ARG;
    memset(f, 0, sizeof *f);
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return TTF_ERR_FORMAT;
    if (ttf_file_whole()) {
        struct stat st;
        unsigned char *d = 0;
        unsigned len = 0;
        if (fstat(fd, &st) == 0 && st.st_size >= 12 && st.st_size <= 0x7fffffff && (d = malloc((size_t)st.st_size + 1))) {
            len = (unsigned)st.st_size;
            unsigned got = 0;
            while (got < len) {
                long k = (long)read(fd, d + got, len - got);
                if (k <= 0) break;
                got += (unsigned)k;
            }
            if (got != len) { free(d); d = 0; }
        }
        close(fd);
        if (!d) return TTF_ERR_FORMAT;
        r = ttf_open(f, d, len);
        if (r != 0) { free(d); memset(f, 0, sizeof *f); return r; }
        f->owned = d;
        return 0;
    }
    return ttf_open_fd(f, fd);
}
