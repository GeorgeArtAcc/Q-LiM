/* Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE) */
/*
 * 2.3 macOS, first step: plugins play (their sound, parameters, presets), but their own windows are not shown yet
 * (that needs an NSView - a later step). The timers and descriptors that CLAP / VST3 plugins ask for still work:
 * plugwin_poll() runs them every frame, like on Linux.
 */
#ifndef __APPLE__
#define _POSIX_C_SOURCE 200809L
#endif
#include "../plugwin.h"
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

bool plugwin_available(void) { return false; }
void *plugwin_display(void) { return NULL; }
PlugWin *plugwin_create(const char *title, int w, int h) { (void)title; (void)w; (void)h; return NULL; }
void plugwin_show(PlugWin *w) { (void)w; }
void plugwin_raise(PlugWin *w) { (void)w; }
unsigned long plugwin_xid(PlugWin *w) { (void)w; return 0; }
void plugwin_resize(PlugWin *w, int width, int height) { (void)w; (void)width; (void)height; }
bool plugwin_close_requested(PlugWin *w) { (void)w; return true; }
void plugwin_request_close(PlugWin *w) { (void)w; }
void plugwin_set_external(PlugWin *w, void (*raise)(void *ud), void *ud) { (void)w; (void)raise; (void)ud; }
const char *plugwin_title(PlugWin *w) { (void)w; return ""; }
void plugwin_set_main_xid(unsigned long xid) { (void)xid; }
unsigned long plugwin_main_xid(void) { return 0; }
void plugwin_destroy(PlugWin *w) { (void)w; }
bool plugwin_child_size(PlugWin *w, int *width, int *height) { (void)w; (void)width; (void)height; return false; }

/* ---------------- descriptors and timers (the plugins' own event loop) ---------------- */
#define MAXFD 32
#define MAXTM 64
static struct { int fd; PlugFdCb cb; void *ud; } g_fd[MAXFD];
static int g_nfd;
static struct { unsigned id, period; double next; PlugTimerCb cb; void *ud; } g_tm[MAXTM];
static int g_ntm;
static unsigned g_tid;

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

void plugwin_add_fd(int fd, PlugFdCb cb, void *ud)
{
    if (g_nfd < MAXFD) { g_fd[g_nfd].fd = fd; g_fd[g_nfd].cb = cb; g_fd[g_nfd].ud = ud; g_nfd++; }
}
void plugwin_remove_fd(int fd, void *ud)
{
    for (int i = 0; i < g_nfd; ++i) if (g_fd[i].fd == fd && g_fd[i].ud == ud) { g_fd[i] = g_fd[--g_nfd]; return; }
}
void plugwin_remove_fds_of(void *ud)
{
    for (int i = 0; i < g_nfd;) { if (g_fd[i].ud == ud) g_fd[i] = g_fd[--g_nfd]; else ++i; }
}
unsigned plugwin_add_timer(unsigned period_ms, PlugTimerCb cb, void *ud)
{
    if (g_ntm >= MAXTM || !cb) return 0;
    if (period_ms < 1) period_ms = 1;
    unsigned id = ++g_tid; if (!id) id = ++g_tid;
    g_tm[g_ntm].id = id; g_tm[g_ntm].period = period_ms; g_tm[g_ntm].next = now_ms() + period_ms;
    g_tm[g_ntm].cb = cb; g_tm[g_ntm].ud = ud; g_ntm++;
    return id;
}
void plugwin_remove_timer(unsigned id)
{
    for (int i = 0; i < g_ntm; ++i) if (g_tm[i].id == id) { g_tm[i] = g_tm[--g_ntm]; return; }
}
void plugwin_remove_timers_of(void *ud)
{
    for (int i = 0; i < g_ntm;) { if (g_tm[i].ud == ud) g_tm[i] = g_tm[--g_ntm]; else ++i; }
}

void plugwin_poll(void)
{
    if (g_nfd > 0) {
        struct pollfd p[MAXFD];
        int n = g_nfd;
        for (int i = 0; i < n; ++i) { p[i].fd = g_fd[i].fd; p[i].events = POLLIN; p[i].revents = 0; }
        if (poll(p, (nfds_t)n, 0) > 0)
            for (int i = 0; i < n && i < g_nfd; ++i)
                if (p[i].revents & (POLLIN | POLLHUP)) g_fd[i].cb(g_fd[i].ud, g_fd[i].fd);
    }
    double t = now_ms();
    for (int i = 0; i < g_ntm; ++i)
        if (t >= g_tm[i].next) {
            g_tm[i].next = t + g_tm[i].period;
            unsigned id = g_tm[i].id;
            g_tm[i].cb(g_tm[i].ud, id);          /* (may remove timers: the loop checks g_ntm each time) */
        }
}
