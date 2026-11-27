/* Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE) */
/* 2.3: the few things Linux and macOS do differently (Windows has src/win/compat.h).
 *   qlim_self_exe()  - the program's own file (Linux: /proc/self/exe; macOS: _NSGetExecutablePath). Like readlink():
 *                      no 0 at the end, returns the length or -1.
 *   qlim_pipe2()     - pipe2() (macOS has none: pipe + fcntl).
 *   QLIM_OPEN_CMD    - the command that opens a link / a folder in the system's own program. */
#ifndef QLIM_PLAT_H
#define QLIM_PLAT_H
#ifndef _WIN32
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <stdint.h>
static inline ssize_t qlim_self_exe(char *buf, size_t n)
{
    char tmp[4096];
    uint32_t sz = (uint32_t)sizeof tmp;
    if (_NSGetExecutablePath(tmp, &sz) != 0) return -1;
    char *r = realpath(tmp, NULL);
    if (!r) return -1;
    size_t l = strlen(r);
    if (l >= n) { free(r); return -1; }
    memcpy(buf, r, l);
    free(r);
    return (ssize_t)l;
}
static inline int qlim_pipe2(int fd[2], int flags)
{
    if (pipe(fd) != 0) return -1;
    if (flags & O_CLOEXEC) { fcntl(fd[0], F_SETFD, FD_CLOEXEC); fcntl(fd[1], F_SETFD, FD_CLOEXEC); }
    if (flags & O_NONBLOCK) { fcntl(fd[0], F_SETFL, O_NONBLOCK); fcntl(fd[1], F_SETFL, O_NONBLOCK); }
    return 0;
}
#define QLIM_OPEN_CMD "open"
#else
extern ssize_t readlink(const char *restrict path, char *restrict buf, size_t len);   /* (also without _POSIX_C_SOURCE) */
static inline ssize_t qlim_self_exe(char *buf, size_t n) { return readlink("/proc/self/exe", buf, n); }
#define qlim_pipe2 pipe2
#define QLIM_OPEN_CMD "xdg-open"
#endif
#endif
#endif
