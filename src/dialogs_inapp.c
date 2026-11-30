/* Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE) */
/* 2.3 Ubuntu Touch: the Open / Save / folder / name windows, drawn by Q-LiM itself (zenity does not exist there).
 * They are called where zenity was (in the middle of a frame) and wait like it did: GfxModalBegin shows the frame
 * so far, the window gets its own frames, GfxModalEnd starts the interrupted frame again. Made for a finger: big
 * rows, a slide scrolls the list, a tap opens. Built only for Ubuntu Touch (QLIM_UBUNTU_TOUCH). */
#ifdef QLIM_UBUNTU_TOUCH
#include "dialogs_inapp.h"
#include "ui.h"
#include "ui_internal.h"
#include "theme.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <math.h>

enum { M_OPEN, M_SAVE, M_FOLDER, M_TEXT };
typedef struct { char name[256]; int dir; } Ent;
typedef struct {
    int mode;
    const char *title, *prompt;
    char dir[1024];
    char exts[8][16]; int nexts;              /* "limproject", "wav" ... (none = every file) */
    Ent *e; int n, cap;
    int sel;                                  /* the tapped file (Open) */
    float scroll;
    char name[256];                           /* Save / name */
    int confirm;                              /* Save: the file exists - a second tap replaces it */
    /* the finger on the list */
    int press; float py0, ps0; int moved;
} Dlg;

static void parse_exts(Dlg *d, const char *filter)
{
    d->nexts = 0;
    if (!filter) return;
    const char *p = filter;
    while (*p && d->nexts < 8) {
        const char *dot = strstr(p, "*.");
        if (!dot) break;
        dot += 2;
        int k = 0;
        while (dot[k] && dot[k] != ';' && dot[k] != ' ' && dot[k] != ',' && dot[k] != ')' && k < 15) {
            d->exts[d->nexts][k] = dot[k]; k++;
        }
        d->exts[d->nexts][k] = 0;
        if (k > 0 && strcmp(d->exts[d->nexts], "*") != 0) d->nexts++;
        p = dot + k;
    }
}
static int ext_ok(const Dlg *d, const char *name)
{
    if (d->nexts == 0) return 1;
    const char *dot = strrchr(name, '.');
    if (!dot) return 0;
    for (int i = 0; i < d->nexts; ++i) if (strcasecmp(dot + 1, d->exts[i]) == 0) return 1;
    return 0;
}
static int ent_cmp(const void *a, const void *b)
{
    const Ent *x = a, *y = b;
    if (x->dir != y->dir) return y->dir - x->dir;
    return strcasecmp(x->name, y->name);
}
static void load_dir(Dlg *d)
{
    d->n = 0; d->sel = -1; d->scroll = 0.0f; d->confirm = 0;
    DIR *D = opendir(d->dir);
    if (!D) return;
    struct dirent *de;
    while ((de = readdir(D)) != NULL) {
        if (de->d_name[0] == '.') continue;                      /* hidden files, "." and ".." */
        char p[1400]; struct stat st;
        snprintf(p, sizeof p, "%s/%s", d->dir, de->d_name);
        if (stat(p, &st) != 0) continue;
        int isdir = S_ISDIR(st.st_mode);
        if (!isdir && (d->mode == M_FOLDER || !ext_ok(d, de->d_name))) continue;
        if (d->n == d->cap) {
            int nc = d->cap ? d->cap * 2 : 128;
            Ent *ne = realloc(d->e, sizeof *ne * (size_t)nc);
            if (!ne) break;
            d->e = ne; d->cap = nc;
        }
        snprintf(d->e[d->n].name, sizeof d->e[d->n].name, "%s", de->d_name);
        d->e[d->n].dir = isdir;
        d->n++;
    }
    closedir(D);
    qsort(d->e, (size_t)d->n, sizeof *d->e, ent_cmp);
}
static void go(Dlg *d, const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) return;
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", path);
    size_t L = strlen(tmp);
    while (L > 1 && tmp[L - 1] == '/') tmp[--L] = 0;
    snprintf(d->dir, sizeof d->dir, "%s", tmp);
    load_dir(d);
}
static void go_up(Dlg *d)
{
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", d->dir);
    char *sl = strrchr(tmp, '/');
    if (!sl) return;
    if (sl == tmp) tmp[1] = 0; else *sl = 0;
    go(d, tmp);
}

/* a button: true when the finger (mouse) is lifted on it */
static bool btn(Rectangle r, const char *label, bool primary, bool enabled)
{
    Vector2 m = GetMousePosition();
    bool hov = enabled && CheckCollisionPointRec(m, r);
    Color bg = primary ? (enabled ? g_theme.selection : g_theme.panel_bg2) : (hov ? g_theme.cell_hover : g_theme.panel_bg2);
    DrawRectangleRounded(r, R_CELL, bg);
    DrawRectangleRoundedLines(r, R_CELL, 1, primary ? bg : g_theme.grid_line);
    Color tc = primary ? (enabled ? g_theme.bg : g_theme.text_dim) : g_theme.text;
    int tw = ui_text_w(label, 17);
    ui_text(label, (int)(r.x + (r.width - (float)tw) * 0.5f), (int)(r.y + (r.height - 17.0f) * 0.5f), 17, tc);
    return hov && IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
}
static void folder_icon(float x, float y, Color c)
{
    DrawRectangleRounded((Rectangle){ x, y + 2, 10, 5 }, 1.5f, c);
    DrawRectangleRounded((Rectangle){ x, y + 5, 22, 15 }, 2.5f, c);
}
static void file_icon(float x, float y, Color c)
{
    DrawRectangleRounded((Rectangle){ x + 3, y, 16, 21 }, 2.0f, c);
    DrawRectangle((int)x + 7, (int)y + 8, 8, 2, g_theme.bg);
    DrawRectangle((int)x + 7, (int)y + 12, 8, 2, g_theme.bg);
}
static int g_kick_new;                    /* a new window: ask for the on-screen keyboard once */
static void text_field(Rectangle r, char *buf, int cap)
{
    DrawRectangleRounded(r, R_SMALL, g_theme.bg);
    DrawRectangleRoundedLines(r, R_SMALL, 1, g_theme.selection);
    if (g_kick_new || (IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && CheckCollisionPointRec(GetMousePosition(), r))) {
        GfxTextInputKick((int)r.x, (int)r.y, (int)r.width, (int)r.height);   /* the on-screen keyboard */
        g_kick_new = 0;
    }
    int ch;
    while ((ch = GetCharPressed()) > 0) {
        size_t L = strlen(buf);
        if (ch < 32 || ch == '/') continue;
        if (ch < 128) { if ((int)L + 1 < cap) { buf[L] = (char)ch; buf[L + 1] = 0; } }
        else {                                               /* UTF-8 */
            char u[4]; int k;
            if (ch < 0x800) { u[0] = (char)(0xC0 | (ch >> 6)); u[1] = (char)(0x80 | (ch & 0x3F)); k = 2; }
            else if (ch < 0x10000) { u[0] = (char)(0xE0 | (ch >> 12)); u[1] = (char)(0x80 | ((ch >> 6) & 0x3F)); u[2] = (char)(0x80 | (ch & 0x3F)); k = 3; }
            else { u[0] = (char)(0xF0 | (ch >> 18)); u[1] = (char)(0x80 | ((ch >> 12) & 0x3F)); u[2] = (char)(0x80 | ((ch >> 6) & 0x3F)); u[3] = (char)(0x80 | (ch & 0x3F)); k = 4; }
            if ((int)L + k < cap) { memcpy(buf + L, u, (size_t)k); buf[L + k] = 0; }
        }
    }
    if (IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) utf8_chop_last(buf);
    BeginScissorMode((int)r.x + 4, (int)r.y, (int)r.width - 8, (int)r.height);
    int tw = ui_text_w(buf, 18);
    float tx = r.x + 12;
    if ((float)tw > r.width - 30) tx = r.x + r.width - 18 - (float)tw;
    ui_text(buf, (int)tx, (int)(r.y + (r.height - 18) * 0.5f), 18, g_theme.text);
    if (((int)(GetTime() * 2.0)) % 2 == 0)
        DrawRectangle((int)(tx + (float)tw + 2), (int)(r.y + 10), 2, (int)(r.height - 20), g_theme.text);
    EndScissorMode();
}

/* one frame of the window; -1 = still open, 0 = OK, 1 = cancelled */
static int frame(Dlg *d, char *out, int out_size)
{
    const float W = (float)GetScreenWidth(), H = (float)GetScreenHeight();
    const float hh = 56, pad = 12, rowh = 48;
    DrawRectangle(0, 0, (int)W, (int)hh, g_theme.panel_bg);
    DrawRectangle(0, (int)hh - 1, (int)W, 1, g_theme.grid_line);
    ui_text(d->title ? d->title : "Q-LiM", (int)pad + 4, (int)((hh - 21) * 0.5f), 21, g_theme.text);
    if (btn((Rectangle){ W - 130 - pad, 8, 130, hh - 16 }, "Cancel", false, true) || IsKeyPressed(KEY_ESCAPE)) return 1;

    if (d->mode == M_TEXT) {                                   /* just a name */
        float y = hh + 40;
        if (d->prompt) { ui_text(d->prompt, (int)pad + 8, (int)y, 18, g_theme.text_dim); y += 40; }
        float fw = W - 2 * pad - 160;
        if (fw > 720) fw = 720;
        text_field((Rectangle){ pad + 8, y, fw, 50 }, d->name, (int)sizeof d->name);
        bool ok = d->name[0] != 0;
        if (btn((Rectangle){ pad + 8 + fw + 12, y, 130, 50 }, "OK", true, ok) || (ok && (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER)))) {
            snprintf(out, (size_t)out_size, "%s", d->name);
            return 0;
        }
        return -1;
    }

    /* the path, Up */
    float y2 = hh + 8;
    if (btn((Rectangle){ pad, y2, 96, 44 }, "Up", false, strcmp(d->dir, "/") != 0)) go_up(d);
    BeginScissorMode((int)(pad + 108), (int)y2, (int)(W - pad * 2 - 108), 44);
    {
        int tw = ui_text_w(d->dir, 17);
        float tx = pad + 112, avail = W - pad * 2 - 116;
        if ((float)tw > avail) tx = pad + 112 + avail - (float)tw;   /* the end of a long path */
        ui_text(d->dir, (int)tx, (int)(y2 + 13), 17, g_theme.text_dim);
    }
    EndScissorMode();

    /* the places on the left */
    const float lw = W > 900 ? 210.0f : 150.0f;
    float ly = y2 + 56;
    const char *home = getenv("HOME");
    if (!home || !home[0]) home = "/";
    struct { const char *label, *sub; } pl[] = {
        { "Home", "" }, { "Music", "/Music" }, { "Projects", "/qlim/Projects" }, { "Documents", "/Documents" },
        { "Downloads", "/Downloads" }, { "SD card", NULL },
    };
    for (int i = 0; i < 6; ++i) {
        char p[1100];
        if (pl[i].sub) snprintf(p, sizeof p, "%s%s", home, pl[i].sub);
        else {
            const char *u = getenv("USER");
            snprintf(p, sizeof p, "/media/%s", u && u[0] ? u : "phablet");
        }
        struct stat st;
        if (stat(p, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        Rectangle r = { pad, ly, lw - pad, 46 };
        bool on = strcmp(d->dir, p) == 0;
        Vector2 m = GetMousePosition();
        bool hov = CheckCollisionPointRec(m, r);
        DrawRectangleRounded(r, R_CELL, on ? g_theme.cell_hover : (hov ? g_theme.panel_bg2 : g_theme.bg));
        if (on) DrawRectangleRounded((Rectangle){ r.x, r.y + 10, 4, r.height - 20 }, 2, g_theme.selection);
        folder_icon(r.x + 14, r.y + 12, on ? g_theme.selection : g_theme.text_dim);
        ui_text(pl[i].label, (int)(r.x + 46), (int)(r.y + 14), 17, on ? g_theme.text : g_theme.text_dim);
        if (hov && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) go(d, p);
        ly += 52;
    }

    /* the bottom: the name and the main button */
    const float bh = 70;
    float by = H - bh;
    DrawRectangle(0, (int)by, (int)W, (int)bh, g_theme.panel_bg);
    DrawRectangle(0, (int)by, (int)W, 1, g_theme.grid_line);
    int done = -1;
    if (d->mode == M_SAVE) {
        float fw = W - lw - 2 * pad - 170;
        ui_text("Name", (int)pad + 4, (int)(by + 24), 17, g_theme.text_dim);
        text_field((Rectangle){ lw, by + 10, fw, 50 }, d->name, (int)sizeof d->name);
        char full[1400];
        snprintf(full, sizeof full, "%s/%s", strcmp(d->dir, "/") == 0 ? "" : d->dir, d->name);
        if (d->nexts > 0 && !ext_ok(d, d->name)) { strncat(full, ".", sizeof full - strlen(full) - 1); strncat(full, d->exts[0], sizeof full - strlen(full) - 1); }
        struct stat st;
        bool exists = d->name[0] && stat(full, &st) == 0;
        if (!exists) d->confirm = 0;
        const char *lab = exists ? (d->confirm ? "Replace!" : "Replace?") : "Save";
        bool ok = d->name[0] != 0;
        if (btn((Rectangle){ W - 160 - pad, by + 10, 160, 50 }, lab, true, ok) || (ok && (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER)))) {
            if (exists && !d->confirm) d->confirm = 1;
            else { snprintf(out, (size_t)out_size, "%s", full); done = 0; }
        }
    } else if (d->mode == M_FOLDER) {
        ui_text("The folder shown now is chosen", (int)lw, (int)(by + 24), 17, g_theme.text_dim);
        if (btn((Rectangle){ W - 220 - pad, by + 10, 220, 50 }, "Use this folder", true, true)) {
            snprintf(out, (size_t)out_size, "%s", d->dir); done = 0;
        }
    } else {
        const char *pick = d->sel >= 0 && d->sel < d->n ? d->e[d->sel].name : NULL;
        ui_text(pick ? pick : "Tap a file", (int)lw, (int)(by + 24), 17, pick ? g_theme.text : g_theme.text_dim);
        if (btn((Rectangle){ W - 160 - pad, by + 10, 160, 50 }, "Open", true, pick != NULL)) {
            snprintf(out, (size_t)out_size, "%s/%s", strcmp(d->dir, "/") == 0 ? "" : d->dir, pick); done = 0;
        }
    }
    if (done >= 0) return done;

    /* the list: a slide scrolls it, a tap opens a folder / picks a file */
    Rectangle L = { lw + 4, y2 + 56, W - lw - pad - 4, by - (y2 + 56) - 6 };
    float content = (float)d->n * rowh, maxs = content - L.height;
    if (maxs < 0) maxs = 0;
    Vector2 m = GetMousePosition();
    bool in = CheckCollisionPointRec(m, L);
    if (in) d->scroll -= GetMouseWheelMove() * rowh * 2.0f;
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && in) { d->press = 1; d->py0 = m.y; d->ps0 = d->scroll; d->moved = 0; }
    if (d->press && IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
        if (fabsf(m.y - d->py0) > 10.0f) d->moved = 1;
        if (d->moved) d->scroll = d->ps0 - (m.y - d->py0);
    }
    if (d->scroll > maxs) d->scroll = maxs;
    if (d->scroll < 0) d->scroll = 0;
    int tapped = -1;
    if (d->press && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
        if (!d->moved && in) {
            int i = (int)((m.y - L.y + d->scroll) / rowh);
            if (i >= 0 && i < d->n) tapped = i;
        }
        d->press = 0;
    }
    BeginScissorMode((int)L.x, (int)L.y, (int)L.width, (int)L.height);
    int first = (int)(d->scroll / rowh);
    for (int i = first; i < d->n; ++i) {
        float ry = L.y + (float)i * rowh - d->scroll;
        if (ry > L.y + L.height) break;
        Rectangle r = { L.x, ry + 2, L.width - 10, rowh - 4 };
        bool on = i == d->sel;
        DrawRectangleRounded(r, R_CELL, on ? g_theme.cell_hover : g_theme.panel_bg2);
        if (d->e[i].dir) folder_icon(r.x + 14, r.y + 11, g_theme.selection);
        else file_icon(r.x + 14, r.y + 10, on ? g_theme.selection : g_theme.text_dim);
        ui_text(d->e[i].name, (int)(r.x + 50), (int)(r.y + (r.height - 18) * 0.5f), 18, g_theme.text);
    }
    if (d->n == 0) ui_text(d->mode == M_FOLDER ? "No folders here" : "Nothing to open here", (int)L.x + 16, (int)L.y + 16, 17, g_theme.text_dim);
    EndScissorMode();
    if (maxs > 0) {                                            /* where the list is */
        float bar = L.height * L.height / content;
        if (bar < 30) bar = 30;
        DrawRectangleRounded((Rectangle){ L.x + L.width - 6, L.y + (L.height - bar) * d->scroll / maxs, 4, bar }, 2, g_theme.text_dim);
    }
    if (tapped >= 0) {
        if (d->e[tapped].dir) {
            char p[1400];
            snprintf(p, sizeof p, "%s/%s", strcmp(d->dir, "/") == 0 ? "" : d->dir, d->e[tapped].name);
            go(d, p);
        } else if (d->mode == M_SAVE) {
            snprintf(d->name, sizeof d->name, "%s", d->e[tapped].name);
        } else if (d->mode == M_OPEN) {
            if (d->sel == tapped) {                              /* a second tap opens */
                snprintf(out, (size_t)out_size, "%s/%s", strcmp(d->dir, "/") == 0 ? "" : d->dir, d->e[tapped].name);
                return 0;
            }
            d->sel = tapped;
        }
    }
    return -1;
}

static int run(Dlg *d, char *out, int out_size)
{
    g_kick_new = 1;
    GfxModalBegin();
    int rc = -1;
    while (rc < 0) {
        if (WindowShouldClose()) { rc = 1; break; }
        BeginDrawing();
        ClearBackground(g_theme.bg);
        rc = frame(d, out, out_size);
        EndDrawing();
    }
    /* the finger is lifted and two calm frames go by: the main window must not see that tap */
    for (int k = 0; k < 200 && !WindowShouldClose(); ++k) {
        BeginDrawing(); ClearBackground(g_theme.bg); EndDrawing();
        if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT) && k >= 1) break;
    }
    free(d->e);
    GfxModalEnd();
    return rc;
}
static void start_in(Dlg *d, const char *start)
{
    struct stat st;
    if (start && start[0] && stat(start, &st) == 0 && S_ISDIR(st.st_mode)) { go(d, start); return; }
    const char *home = getenv("HOME");
    go(d, home && home[0] ? home : "/");
}

int qw_dlg_open_file(const char *title, const char *start_dir, const char *filter_name, const char *filter_ext,
                     char *out, int out_size)
{
    (void)filter_name;
    Dlg d; memset(&d, 0, sizeof d);
    d.mode = M_OPEN; d.title = title;
    parse_exts(&d, filter_ext);
    start_in(&d, start_dir);
    return run(&d, out, out_size);
}
int qw_dlg_save_file(const char *title, const char *start_path, const char *filter_name, const char *filter_ext,
                     char *out, int out_size)
{
    (void)filter_name;
    Dlg d; memset(&d, 0, sizeof d);
    d.mode = M_SAVE; d.title = title;
    parse_exts(&d, filter_ext);
    char dir[1024] = "";
    if (start_path) {
        snprintf(dir, sizeof dir, "%s", start_path);
        char *sl = strrchr(dir, '/');
        if (sl) { snprintf(d.name, sizeof d.name, "%s", sl + 1); if (sl == dir) dir[1] = 0; else *sl = 0; }
        else { snprintf(d.name, sizeof d.name, "%s", dir); dir[0] = 0; }
    }
    if (d.nexts > 0) {                                         /* "Untitled.limproject" -> "Untitled" (added back on Save) */
        char *dot = strrchr(d.name, '.');
        if (dot && dot != d.name && strcasecmp(dot + 1, d.exts[0]) == 0) *dot = 0;
    }
    start_in(&d, dir);
    return run(&d, out, out_size);
}
int qw_dlg_folder(const char *title, const char *start_dir, char *out, int out_size)
{
    Dlg d; memset(&d, 0, sizeof d);
    d.mode = M_FOLDER; d.title = title;
    start_in(&d, start_dir);
    return run(&d, out, out_size);
}
int qw_dlg_text(const char *title, const char *prompt, const char *initial, char *out, int out_size)
{
    Dlg d; memset(&d, 0, sizeof d);
    d.mode = M_TEXT; d.title = title; d.prompt = prompt;
    snprintf(d.name, sizeof d.name, "%s", initial ? initial : "");
    return run(&d, out, out_size);
}
#else
typedef int qlim_dialogs_inapp_unused;   /* (only the Ubuntu Touch build has these windows) */
#endif
